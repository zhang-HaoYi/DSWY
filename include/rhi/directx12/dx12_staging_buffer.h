#pragma once

#include "../resources.h"
#include "../types.h"
#include "../buffer_pool.h"
#include "dx12_utils.h"
#include "../../message/print.hpp"
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <memory>
#include <cstring>
#include <cstdint>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>
#include <map>
#include <mutex>

namespace rhi {
namespace directx12 {

    using namespace Microsoft::WRL;

    enum class staging_buffer_type {
        upload,          // DEFAULT + UPLOAD（仅上传）
        readback,        // DEFAULT + READBACK（仅读回）
        bidirectional,   // DEFAULT + UPLOAD + READBACK（自包含，兼容旧路径/测试）
        device           // 仅 DEFAULT 显存（计算/存储 buffer 的 DX 原生形态，不内置暂存）
    };

    struct staging_buffer_desc {
        size_t size = 0;
        buffer_type type = buffer_type::storage;
        buffer_usage usage = buffer_usage::storage_buffer;
        staging_buffer_type staging_type = staging_buffer_type::bidirectional;
    };

    class dx12_staging_buffer : public buffer {
    public:
        dx12_staging_buffer(ID3D12Device* device, const staging_buffer_desc& desc)
            : m_device(device), m_size(desc.size), m_type(desc.type), 
              m_staging_type(desc.staging_type), m_mapped_data(nullptr) {
            
            print(MES::_log, "<DX12_Staging_Buffer> 创建暂存缓冲区: 大小=" + std::to_string(desc.size));

            create_resources();
        }

        ~dx12_staging_buffer() override {
            if (m_mapped_data) {
                unmap();
            }
            print(MES::_log, "<DX12_Staging_Buffer> 销毁暂存缓冲区");
        }

        void* map() override {
            if (m_mapped_data) {
                return m_mapped_data;
            }

            // 仅 DEFAULT 的计算/存储 buffer 不内置暂存，无可映射内存，返回空
            if (m_staging_type == staging_buffer_type::device) {
                return nullptr;
            }

            if (m_staging_type == staging_buffer_type::readback) {
                if (m_readback_buffer) {
                    D3D12_RANGE range = { 0, m_size };
                    HRESULT hr = m_readback_buffer->Map(0, &range, &m_mapped_data);
                    if (FAILED(hr)) {
                        throw rhi_error("映射READBACK缓冲区失败");
                    }
                }
            } else {
                if (m_upload_buffer) {
                    D3D12_RANGE range = { 0, 0 };
                    HRESULT hr = m_upload_buffer->Map(0, &range, &m_mapped_data);
                    if (FAILED(hr)) {
                        throw rhi_error("映射UPLOAD缓冲区失败");
                    }
                }
            }

            return m_mapped_data;
        }

        void unmap() override {
            if (!m_mapped_data) {
                return;
            }

            if (m_staging_type == staging_buffer_type::readback) {
                if (m_readback_buffer) {
                    D3D12_RANGE range = { 0, m_size };
                    m_readback_buffer->Unmap(0, &range);
                }
            } else {
                if (m_upload_buffer) {
                    D3D12_RANGE range = { 0, 0 };
                    m_upload_buffer->Unmap(0, &range);
                }
            }
            m_mapped_data = nullptr;
        }

        size_t get_size() const override {
            return m_size;
        }

        buffer_type get_type() const override {
            return m_type;
        }

        ID3D12Resource* get_gpu_buffer() const {
            return m_gpu_buffer.Get();
        }

        ID3D12Resource* get_upload_buffer() const {
            return m_upload_buffer.Get();
        }

        ID3D12Resource* get_readback_buffer() const {
            return m_readback_buffer.Get();
        }

        D3D12_GPU_VIRTUAL_ADDRESS get_gpu_address() const {
            return m_gpu_buffer ? m_gpu_buffer->GetGPUVirtualAddress() : 0;
        }

        void upload_to_gpu(ID3D12GraphicsCommandList* cmd_list) {
            if (!m_upload_buffer || !m_gpu_buffer) {
                return;
            }

            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = m_gpu_buffer.Get();
            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
            barrier.Transition.Subresource = 0;
            cmd_list->ResourceBarrier(1, &barrier);

            cmd_list->CopyBufferRegion(m_gpu_buffer.Get(), 0, 
                                        m_upload_buffer.Get(), 0, m_size);

            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            cmd_list->ResourceBarrier(1, &barrier);

            print(MES::_log, "<DX12_Staging_Buffer> 上传数据到GPU");
        }

        void download_from_gpu(ID3D12GraphicsCommandList* cmd_list) {
            if (!m_readback_buffer || !m_gpu_buffer) {
                return;
            }

            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = m_gpu_buffer.Get();
            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
            barrier.Transition.Subresource = 0;
            cmd_list->ResourceBarrier(1, &barrier);

            cmd_list->CopyBufferRegion(m_readback_buffer.Get(), 0,
                                        m_gpu_buffer.Get(), 0, m_size);

            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            cmd_list->ResourceBarrier(1, &barrier);

            print(MES::_log, "<DX12_Staging_Buffer> 从GPU下载数据");
        }

        void uav_barrier(ID3D12GraphicsCommandList* cmd_list) {
            if (!m_gpu_buffer) {
                return;
            }

            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            barrier.UAV.pResource = m_gpu_buffer.Get();
            cmd_list->ResourceBarrier(1, &barrier);
        }

        // ===== L2-A：COPY 队列专用无屏障变体 =====
        // DX12 规范：COPY 命令列表（D3D12_COMMAND_LIST_TYPE_COPY）禁止录制
        // D3D12_RESOURCE_BARRIER_TYPE_TRANSITION 资源状态转换屏障（只允许 ALIASING/UAV）。
        // 若在 COPY 列表内做 UA→COPY_DEST/SOURCE 状态转换，驱动会移除设备（DEVICE_REMOVED）。
        // 正确做法（就繁原则封装的官方「注水上传」模式）：状态转换由 DIRECT/COMPUTE 队列
        // 负责（见 dx12_device 的 transition_upload / transition_readback），COPY 队列只搬运数据。
        // 本变体【不录制任何 TRANSITION 屏障】，仅录制 CopyBufferRegion，前提是调用方已保证
        // m_gpu_buffer 处于 COPY_DEST（上传）/ COPY_SOURCE（读回）状态。
        void upload_to_gpu_copy_only(ID3D12GraphicsCommandList* cmd_list) {
            if (!m_upload_buffer || !m_gpu_buffer) return;
            cmd_list->CopyBufferRegion(m_gpu_buffer.Get(), 0,
                                       m_upload_buffer.Get(), 0, m_size);
        }

        void download_from_gpu_copy_only(ID3D12GraphicsCommandList* cmd_list) {
            if (!m_readback_buffer || !m_gpu_buffer) return;
            cmd_list->CopyBufferRegion(m_readback_buffer.Get(), 0,
                                       m_gpu_buffer.Get(), 0, m_size);
        }

        // ===== 独立暂存池搬运（计算 buffer 为 device 角色，不含内置暂存）=====
        // 上传：把外部 UPLOAD 暂存（转移池持有）拷入本 DEFAULT 计算 buffer。
        // 前提：m_gpu_buffer 已由 DIRECT 队列转 COPY_DEST。
        void copy_from_upload(ID3D12GraphicsCommandList* cmd_list, ID3D12Resource* up) {
            if (!m_gpu_buffer || !up) return;
            cmd_list->CopyBufferRegion(m_gpu_buffer.Get(), 0, up, 0, m_size);
        }

        // 读回：把本 DEFAULT 计算 buffer 拷入外部 READBACK 暂存（转移池持有）。
        // 前提：m_gpu_buffer 已由 DIRECT 队列转 COPY_SOURCE。
        void copy_to_readback(ID3D12GraphicsCommandList* cmd_list, ID3D12Resource* rb) {
            if (!m_gpu_buffer || !rb) return;
            cmd_list->CopyBufferRegion(rb, 0, m_gpu_buffer.Get(), 0, m_size);
        }

        // ===== L2-A：显式状态转换（由 DIRECT/COMPUTE 队列执行）=====
        // 供上传/读回前把 m_gpu_buffer 从 UNORDERED_ACCESS 转到可复制状态。
        void transition_upload(ID3D12GraphicsCommandList* cmd_list) {
            if (!m_gpu_buffer) return;
            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = m_gpu_buffer.Get();
            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
            barrier.Transition.Subresource = 0;
            cmd_list->ResourceBarrier(1, &barrier);
        }

        void transition_readback(ID3D12GraphicsCommandList* cmd_list) {
            if (!m_gpu_buffer) return;
            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = m_gpu_buffer.Get();
            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
            barrier.Transition.Subresource = 0;
            cmd_list->ResourceBarrier(1, &barrier);
        }

        // 上传传输完成后把 m_gpu_buffer 从 COPY_DEST 转回 UNORDERED_ACCESS（DIRECT/COMPUTE 队列执行）
        void transition_back_uav_from_copy_dest(ID3D12GraphicsCommandList* cmd_list) {
            if (!m_gpu_buffer) return;
            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = m_gpu_buffer.Get();
            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            barrier.Transition.Subresource = 0;
            cmd_list->ResourceBarrier(1, &barrier);
        }

        // 读回传输完成后把 m_gpu_buffer 从 COPY_SOURCE 转回 UNORDERED_ACCESS（DIRECT/COMPUTE 队列执行）
        void transition_back_uav_from_copy_source(ID3D12GraphicsCommandList* cmd_list) {
            if (!m_gpu_buffer) return;
            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = m_gpu_buffer.Get();
            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            barrier.Transition.Subresource = 0;
            cmd_list->ResourceBarrier(1, &barrier);
        }

        void transition_to_uav(ID3D12GraphicsCommandList* cmd_list) {
            if (!m_gpu_buffer) {
                return;
            }

            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = m_gpu_buffer.Get();
            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            barrier.Transition.Subresource = 0;
            cmd_list->ResourceBarrier(1, &barrier);
        }

        void transition_from_uav(ID3D12GraphicsCommandList* cmd_list, D3D12_RESOURCE_STATES target_state) {
            if (!m_gpu_buffer) {
                return;
            }

            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = m_gpu_buffer.Get();
            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            barrier.Transition.StateAfter = target_state;
            barrier.Transition.Subresource = 0;
            cmd_list->ResourceBarrier(1, &barrier);
        }

        staging_buffer_type get_staging_type() const {
            return m_staging_type;
        }

        bool readback_data(void* dst, size_t size, size_t offset = 0) override {
            if (!dst || size == 0) return false;
            if (offset + size > m_size) return false;
            
            // 使用 readback 缓冲区映射读取
            if (!m_readback_buffer) return false;
            
            D3D12_RANGE range = { offset, offset + size };
            void* mapped = nullptr;
            HRESULT hr = m_readback_buffer->Map(0, &range, &mapped);
            if (FAILED(hr) || !mapped) return false;
            
            memcpy(dst, static_cast<uint8_t*>(mapped) + offset, size);
            
            D3D12_RANGE empty_range = { 0, 0 };
            m_readback_buffer->Unmap(0, &empty_range);
            return true;
        }

        bool has_upload_buffer() const {
            return m_upload_buffer != nullptr;
        }

        bool has_readback_buffer() const {
            return m_readback_buffer != nullptr;
        }

    private:
        void create_resources() {
            D3D12_HEAP_PROPERTIES default_heap = {};
            default_heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            default_heap.CreationNodeMask = 1;
            default_heap.VisibleNodeMask = 1;

            D3D12_RESOURCE_DESC gpu_desc = {};
            gpu_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            gpu_desc.Alignment = 0;
            gpu_desc.Width = m_size;
            gpu_desc.Height = 1;
            gpu_desc.DepthOrArraySize = 1;
            gpu_desc.MipLevels = 1;
            gpu_desc.Format = DXGI_FORMAT_UNKNOWN;
            gpu_desc.SampleDesc.Count = 1;
            gpu_desc.SampleDesc.Quality = 0;
            gpu_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            gpu_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

            // D3D12：buffer 实际恒以 COMMON 创建，InitialState 对 buffer 被忽略；
            // 传 COMMON 与真实状态一致，消除调试层「Ignoring InitialState … UNORDERED_ACCESS」提示。
            HRESULT hr = m_device->CreateCommittedResource(
                &default_heap, D3D12_HEAP_FLAG_NONE,
                &gpu_desc, D3D12_RESOURCE_STATE_COMMON,
                nullptr, IID_PPV_ARGS(&m_gpu_buffer)
            );
            dx12_utils::check_hresult(hr, "创建GPU缓冲区");

            if (m_staging_type == staging_buffer_type::upload || 
                m_staging_type == staging_buffer_type::bidirectional) {
                create_upload_buffer();
            }

            if (m_staging_type == staging_buffer_type::readback || 
                m_staging_type == staging_buffer_type::bidirectional) {
                create_readback_buffer();
            }
        }

        void create_upload_buffer() {
            D3D12_HEAP_PROPERTIES upload_heap = {};
            upload_heap.Type = D3D12_HEAP_TYPE_UPLOAD;
            upload_heap.CreationNodeMask = 1;
            upload_heap.VisibleNodeMask = 1;

            D3D12_RESOURCE_DESC upload_desc = {};
            upload_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            upload_desc.Alignment = 0;
            upload_desc.Width = m_size;
            upload_desc.Height = 1;
            upload_desc.DepthOrArraySize = 1;
            upload_desc.MipLevels = 1;
            upload_desc.Format = DXGI_FORMAT_UNKNOWN;
            upload_desc.SampleDesc.Count = 1;
            upload_desc.SampleDesc.Quality = 0;
            upload_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            upload_desc.Flags = D3D12_RESOURCE_FLAG_NONE;

            HRESULT hr = m_device->CreateCommittedResource(
                &upload_heap, D3D12_HEAP_FLAG_NONE,
                &upload_desc, D3D12_RESOURCE_STATE_GENERIC_READ,
                nullptr, IID_PPV_ARGS(&m_upload_buffer)
            );
            dx12_utils::check_hresult(hr, "创建UPLOAD缓冲区");
        }

        void create_readback_buffer() {
            D3D12_HEAP_PROPERTIES readback_heap = {};
            readback_heap.Type = D3D12_HEAP_TYPE_READBACK;
            readback_heap.CreationNodeMask = 1;
            readback_heap.VisibleNodeMask = 1;

            D3D12_RESOURCE_DESC readback_desc = {};
            readback_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            readback_desc.Alignment = 0;
            readback_desc.Width = m_size;
            readback_desc.Height = 1;
            readback_desc.DepthOrArraySize = 1;
            readback_desc.MipLevels = 1;
            readback_desc.Format = DXGI_FORMAT_UNKNOWN;
            readback_desc.SampleDesc.Count = 1;
            readback_desc.SampleDesc.Quality = 0;
            readback_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            readback_desc.Flags = D3D12_RESOURCE_FLAG_NONE;

            HRESULT hr = m_device->CreateCommittedResource(
                &readback_heap, D3D12_HEAP_FLAG_NONE,
                &readback_desc, D3D12_RESOURCE_STATE_COPY_DEST,
                nullptr, IID_PPV_ARGS(&m_readback_buffer)
            );
            dx12_utils::check_hresult(hr, "创建READBACK缓冲区");
        }

        ID3D12Device* m_device;
        size_t m_size;
        buffer_type m_type;
        staging_buffer_type m_staging_type;
        void* m_mapped_data;

        ComPtr<ID3D12Resource> m_gpu_buffer;
        ComPtr<ID3D12Resource> m_upload_buffer;
        ComPtr<ID3D12Resource> m_readback_buffer;
    };

    class dx12_staging_buffer_pool {
    public:
        dx12_staging_buffer_pool(ID3D12Device* device, size_t default_size = 1024 * 1024)
            : m_device(device), m_default_size(default_size) {
            print(MES::_log, "<DX12_Staging_Buffer_Pool> 创建暂存缓冲区池");
        }

        ~dx12_staging_buffer_pool() {
            print(MES::_log, "<DX12_Staging_Buffer_Pool> 销毁暂存缓冲区池");
        }

        std::shared_ptr<dx12_staging_buffer> allocate(size_t size, 
                                                       staging_buffer_type type = staging_buffer_type::bidirectional) {
            staging_buffer_desc desc;
            desc.size = size;
            desc.staging_type = type;

            auto buffer = std::make_shared<dx12_staging_buffer>(m_device, desc);
            m_buffers.push_back(buffer);

            return buffer;
        }

        void reset() {
            m_buffers.clear();
            print(MES::_log, "<DX12_Staging_Buffer_Pool> 重置缓冲区池");
        }

        size_t get_buffer_count() const {
            return m_buffers.size();
        }

        size_t get_total_memory() const {
            size_t total = 0;
            for (const auto& buf : m_buffers) {
                total += buf->get_size();
            }
            return total;
        }

    private:
        ID3D12Device* m_device;
        size_t m_default_size;
        std::vector<std::shared_ptr<dx12_staging_buffer>> m_buffers;
    };

    // DX12 显存缓冲池（rhi::buffer_pool 接口实现）
    //
    // 设计要点（使用 DX12 原生机制，不照搬 GL 的分桶/LRU/溢出卸载/代次标记）：
    //   - 精确尺寸分组：空闲表按「缓冲字节数（4 字节对齐）」分组，同尺寸请求
    //     稳定复用、跨尺寸不互借（无 2 幂取整分桶；D3D12 缓冲宽度要求 4 字节对齐）
    //   - 延迟退役：release 不立即销毁，而是进入 pending 队列并标记当前提交序号；
    //     retire_until(submit_seq) 由调用方在 GPU 提交确认完成后调用（dispatcher
    //     联动，与 GL 一致），把 release_seq <= submit_seq 的缓冲退回空闲表可复用。
    //     GPU 完成确认的精确手段（ID3D12Fence::GetCompletedValue / wait_for_gpu）
    //     在调用方，池本身不持有 fence，不重复设计。
    //   - COM 生命周期：缓冲对象由池以裸指针持有，销毁时由 dx12_staging_buffer
    //     析构释放 ID3D12Resource（ComPtr 引用计数）；池销毁物理回收全部缓冲
    //   - 归还路径挂在 shared_ptr<rhi::buffer> 自定义删除器上：gpu_tensor 析构
    //     （最后引用释放）即自动回池，无需显式调用 release
    class dx12_buffer_pool : public rhi::buffer_pool,
                             public std::enable_shared_from_this<dx12_buffer_pool> {
    public:
        explicit dx12_buffer_pool(ID3D12Device* device)
            : m_device(device) {
            print(MES::_inf, "<DX12_Buffer_Pool> 创建DX12显存缓冲池");
        }

        ~dx12_buffer_pool() override {
            // 池销毁：物理回收全部未归还缓冲（dx12_staging_buffer 析构释放 COM 资源）
            for (auto& [key, list] : m_free) {
                for (dx12_staging_buffer* b : list) delete b;
            }
            for (auto& e : m_pending) delete e.buf;
            m_free.clear();
            m_pending.clear();
            print(MES::_inf, "<DX12_Buffer_Pool> 销毁DX12显存缓冲池");
        }

        // ---- rhi::buffer_pool 接口实现 ----

        AI::network::gpu::gpu_tensor acquire(size_t size_bytes) override {
            AI::network::gpu::gpu_tensor t;
            t.element_count = size_bytes / sizeof(float);
            t.host_data.resize(t.element_count, 0.0f);

            dx12_staging_buffer* raw = obtain_raw(size_bytes);
            if (!raw) {
                // 显存分配失败：返回空 buffer 并显式告警，不得静默继续
                print(MES::_war, "<DX12_Buffer_Pool> acquire 失败：{} 字节显存分配失败，返回空 buffer",
                      size_bytes);
                return t;
            }
            // 自定义删除器：最后引用析构时归还池（进 pending），而非销毁 COM 资源；
            // 捕获 shared_ptr 保证池生命周期不短于任何在途缓冲
            std::shared_ptr<dx12_buffer_pool> self = shared_from_this();
            t.buffer = std::shared_ptr<rhi::buffer>(raw, [self](rhi::buffer* b) {
                self->retire_raw(static_cast<dx12_staging_buffer*>(b));
            });
            return t;
        }

        void release(AI::network::gpu::gpu_tensor buf) override {
            // 显式归还：与 gpu_tensor 析构触发的删除器语义一致
            // （若仍有其他副本共享 buffer，仅在最后引用释放时真正回池）
            if (buf.buffer) {
                buf.buffer.reset();
            }
        }

        // 返回本次实际退役（pending→free）的缓冲数（P2-1 描述符缓存「无退役则保留」判据）
        size_t retire_until(uint64_t submit_seq) override {
            size_t retired = 0;
            while (!m_pending.empty() && m_pending.front().release_seq <= submit_seq) {
                dx12_staging_buffer* buf = m_pending.front().buf;
                m_pending.pop_front();
                m_free[buf->get_size()].push_back(buf);
                ++retired;
            }
            return retired;
        }

        uint64_t current_submit_seq() const override { return m_submit_seq; }

        // 紧凑统计摘要（供训练每 epoch 健康输出融合）：created/reused/pending/free
        std::string stats_summary() override {
            return "created=" + std::to_string(m_created_count)
                + " reused=" + std::to_string(m_reused_count)
                + " pending=" + std::to_string(m_pending.size())
                + " free=" + std::to_string(free_count())
                + " bytes=" + std::to_string(total_bytes());
        }

        // ---- 诊断/测试访问器 ----

        // 累计新建的 dx12_staging_buffer 对象数（池空时新建）
        size_t created_count() const { return m_created_count; }
        // 累计命中空闲表复用的次数
        size_t reused_count() const { return m_reused_count; }
        // 当前空闲表缓冲总数（可复用）
        size_t free_count() const {
            size_t n = 0;
            for (auto& [key, list] : m_free) n += list.size();
            return n;
        }
        // 当前 pending 延迟退役队列长度（未确认，不可复用）
        size_t pending_count() const { return m_pending.size(); }
        // 池内全部缓冲总字节数（空闲 + pending）
        size_t total_bytes() const {
            size_t total = 0;
            for (auto& [key, list] : m_free) total += key * list.size();
            for (auto& e : m_pending) total += e.buf->get_size();
            return total;
        }
        // 清空池内全部缓冲并复位统计（测试隔离 / 重建用）
        // 注：仍在用户侧存活的缓冲不受影响（其删除器持有池 shared_ptr，归还时正常入队）
        void reset() {
            for (auto& [key, list] : m_free) {
                for (dx12_staging_buffer* b : list) delete b;
            }
            for (auto& e : m_pending) delete e.buf;
            m_free.clear();
            m_pending.clear();
            m_created_count = 0;
            m_reused_count = 0;
            m_submit_seq = 0;
        }

    private:
        // D3D12 缓冲宽度要求 4 字节对齐：请求尺寸向上对齐后作为分组键
        static size_t align_size(size_t size_bytes) {
            return (size_bytes + 3u) & ~size_t{3u};
        }

        // 池内取缓冲：空闲表命中则复用，否则新建双向暂存缓冲
        dx12_staging_buffer* obtain_raw(size_t size_bytes) {
            const size_t key = align_size(size_bytes);
            auto& free_list = m_free[key];
            if (!free_list.empty()) {
                dx12_staging_buffer* buf = free_list.back();
                free_list.pop_back();
                ++m_reused_count;
                return buf;
            }
            // 池空：新建计算/存储 buffer —— DX 原生形态仅建 DEFAULT 显存一份，
            // 不再内建 UPLOAD/READBACK（旧 bidirectional 每个 buffer 白搭 2 倍系统内存，
            // 训练伊始即触发 READBACK E_OUTOFMEMORY）；上传/读回由独立有界暂存池承接。
            staging_buffer_desc desc;
            desc.size = key;
            desc.type = buffer_type::storage;
            desc.usage = buffer_usage::storage_buffer;
            desc.staging_type = staging_buffer_type::device;
            try {
                auto* buf = new dx12_staging_buffer(m_device.Get(), desc);
                ++m_created_count;
                return buf;
            } catch (const rhi_error& e) {
                // 显存分配失败（如 E_OUTOFMEMORY，check_hresult 抛 rhi_error）：
                // 打印错误并返回 nullptr，由 acquire 的告警分支转成可诊断的空 buffer，
                // 而非未处理异常直接终止进程
                print(MES::_err, "<DX12_Buffer_Pool> 显存分配失败: " + std::string(e.what()));
                return nullptr;
            }
        }

        // 归还底层缓冲到 pending 延迟退役队列（标记当前提交序号）
        void retire_raw(dx12_staging_buffer* raw) {
            // 归还前解除映射，保证池内缓冲状态干净（未 map 时 unmap 为幂等空操作）
            raw->unmap();
            m_pending.push_back({raw, m_submit_seq});
        }

        // 设备句柄自持（ComPtr AddRef）：池内缓冲析构（删除 COM 资源）需要设备存活，
        // 自持引用使生命周期不再依赖 gpu_backend 成员声明顺序，调整顺序亦无悬垂风险
        Microsoft::WRL::ComPtr<ID3D12Device> m_device;
        // 空闲表：key = 缓冲字节数（4 字节对齐），同尺寸复用、跨尺寸不互借
        std::unordered_map<size_t, std::vector<dx12_staging_buffer*>> m_free;
        // pending 延迟退役队列：release_seq 为归还时的提交序号
        struct pending_entry {
            dx12_staging_buffer* buf;
            uint64_t release_seq;
        };
        std::deque<pending_entry> m_pending;

        size_t m_created_count = 0;
        size_t m_reused_count = 0;
    };

    // =====================================================================
    // 独立有界暂存池（UPLOAD / READBACK 单角色）
    // =====================================================================
    // 与 dx12_buffer_pool 解耦，承接计算 buffer（device 角色，仅 DEFAULT 显存）
    // 的上传/读回暂存。设计（DX 原生）：
    //   - 只持有 UPLOAD 或 READBACK 一种 heap 资源（不建计算 DEFAULT）
    //   - 常驻映射：创建即 map 并保留指针，复用零 map/unmap 开销
    //   - 按尺寸分桶（512 字节对齐）最小适配复用
    //   - 有界：软上限控制驻留总字节；池满且无空闲可驱逐时驱逐最大空闲桶释放内存；
    //     若空闲全空（并发全在途）则返回 nullptr，由调用方优雅降级
    //   - 并发：互斥锁保护 acquire/release/驱逐/析构；传输同步 wait 后释放，故
    //     归还直接回空闲表（无需延迟退役）
    class dx12_transfer_staging_pool {
    public:
        dx12_transfer_staging_pool(ID3D12Device* device, D3D12_HEAP_TYPE heap_type,
                                   size_t soft_cap_bytes = 256 * 1024 * 1024)
            : m_device(device), m_heap_type(heap_type), m_soft_cap_bytes(soft_cap_bytes) {}

        ~dx12_transfer_staging_pool() { shutdown(); }

        struct staging {
            ComPtr<ID3D12Resource> res;
            void* mapped = nullptr;
            size_t size = 0;
        };

        // 取一块 ≥ bytes 的暂存（最小适配）；池满且无可驱逐/在途占满时返回 nullptr
        staging* acquire(size_t bytes) {
            const size_t key = align512(bytes);
            std::lock_guard<std::mutex> lock(m_mutex);

            // 1) 空闲表最小适配复用
            auto eq = m_free.find(key);
            staging* s = nullptr;
            if (eq != m_free.end() && !eq->second.empty()) {
                s = eq->second.back();
                eq->second.pop_back();
                if (eq->second.empty()) m_free.erase(eq);
            } else {
                auto it = m_free.upper_bound(key);
                if (it != m_free.end()) {
                    s = it->second.back();
                    it->second.pop_back();
                    if (it->second.empty()) m_free.erase(it);
                }
            }
            if (s) { ++m_reuse_count; return s; }

            // 2) 未超上限：新建（常驻映射）
            if (m_total_bytes + key <= m_soft_cap_bytes || m_free.empty()) {
                staging* ns = create(key);
                if (ns) { m_total_bytes += key; ++m_created_count; ++m_count; }
                return ns;
            }

            // 3) 池满：驱逐空闲表最大桶释放内存，为新尺寸腾空间
            if (m_free.empty()) return nullptr; // 并发全在途，无可驱逐
            size_t need = (m_total_bytes + key) > m_soft_cap_bytes ? (m_total_bytes + key) - m_soft_cap_bytes : 0;
            size_t freed = 0;
            while (!m_free.empty() && freed < need) {
                auto largest = std::prev(m_free.end()); // std::map 最大 key
                staging* b = largest->second.back();
                largest->second.pop_back();
                freed += largest->first;
                m_total_bytes -= largest->first;
                --m_count;
                if (largest->second.empty()) m_free.erase(largest);
                destroy(b);
            }
            // 驱逐后空间充裕则新建
            if (m_total_bytes + key <= m_soft_cap_bytes) {
                staging* ns = create(key);
                if (ns) { m_total_bytes += key; ++m_created_count; ++m_count; }
                return ns;
            }
            return nullptr;
        }

        // 归还暂存：传输已同步 wait，可直接回空闲表复用
        void release(staging* s) {
            if (!s) return;
            std::lock_guard<std::mutex> lock(m_mutex);
            m_free[s->size].push_back(s);
        }

        // 驱逐所有空闲暂存并释放其资源（显存/系统内存回收），在途的除外
        void evict_free() {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (auto& [k, list] : m_free) {
                for (staging* b : list) { m_total_bytes -= b->size; --m_count; destroy(b); }
            }
            m_free.clear();
        }

        void shutdown() {
            evict_free();
            std::lock_guard<std::mutex> lock(m_mutex);
            m_total_bytes = 0;
            m_count = 0;
        }

        // 健康统计
        size_t total_bytes() const { return m_total_bytes; }
        size_t count() const { return m_count; }
        size_t created_count() const { return m_created_count; }
        size_t reuse_count() const { return m_reuse_count; }
        size_t free_count() const {
            std::lock_guard<std::mutex> lock(m_mutex);
            size_t n = 0;
            for (auto& [k, list] : m_free) n += list.size();
            return n;
        }

    private:
        static size_t align512(size_t bytes) { return (bytes + 511u) & ~size_t{511u}; }

        staging* create(size_t bytes) {
            D3D12_HEAP_PROPERTIES hp = {};
            hp.Type = m_heap_type;
            hp.CreationNodeMask = 1;
            hp.VisibleNodeMask = 1;

            D3D12_RESOURCE_DESC desc = {};
            desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            desc.Alignment = 0;
            desc.Width = bytes;
            desc.Height = 1;
            desc.DepthOrArraySize = 1;
            desc.MipLevels = 1;
            desc.Format = DXGI_FORMAT_UNKNOWN;
            desc.SampleDesc.Count = 1;
            desc.SampleDesc.Quality = 0;
            desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            desc.Flags = D3D12_RESOURCE_FLAG_NONE;

            D3D12_RESOURCE_STATES init_state =
                (m_heap_type == D3D12_HEAP_TYPE_UPLOAD) ? D3D12_RESOURCE_STATE_GENERIC_READ
                                                        : D3D12_RESOURCE_STATE_COPY_DEST;

            ComPtr<ID3D12Resource> res;
            HRESULT hr = m_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &desc,
                                                           init_state, nullptr, IID_PPV_ARGS(&res));
            if (FAILED(hr)) return nullptr;

            auto s = new staging;
            s->res = res;
            s->size = bytes;
            s->mapped = nullptr;
            // 常驻映射：UPLOAD 无读（{0,0}），READBACK 全范围读
            D3D12_RANGE range = { 0, 0 };
            if (m_heap_type == D3D12_HEAP_TYPE_READBACK) {
                range = { 0, bytes };
            }
            if (FAILED(res->Map(0, &range, &s->mapped))) {
                delete s;
                return nullptr;
            }
            return s;
        }

        static void destroy(staging* s) {
            if (s && s->res) s->res->Unmap(0, nullptr);
            delete s;
        }

        ID3D12Device* m_device;
        D3D12_HEAP_TYPE m_heap_type;
        size_t m_soft_cap_bytes;
        mutable std::mutex m_mutex;
        std::map<size_t, std::vector<staging*>> m_free; // key = 512 对齐尺寸
        size_t m_total_bytes = 0;
        size_t m_count = 0;
        size_t m_created_count = 0;
        size_t m_reuse_count = 0;
    };

}

}
