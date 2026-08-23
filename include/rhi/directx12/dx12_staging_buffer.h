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

namespace rhi {
namespace directx12 {

    using namespace Microsoft::WRL;

    enum class staging_buffer_type {
        upload,
        readback,
        bidirectional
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

            HRESULT hr = m_device->CreateCommittedResource(
                &default_heap, D3D12_HEAP_FLAG_NONE,
                &gpu_desc, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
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

        void retire_until(uint64_t submit_seq) override {
            while (!m_pending.empty() && m_pending.front().release_seq <= submit_seq) {
                dx12_staging_buffer* buf = m_pending.front().buf;
                m_pending.pop_front();
                m_free[buf->get_size()].push_back(buf);
            }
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
            // 池空：新建双向暂存缓冲（GPU DEFAULT + UPLOAD + READBACK，可上传下载）
            staging_buffer_desc desc;
            desc.size = key;
            desc.type = buffer_type::storage;
            desc.usage = buffer_usage::storage_buffer;
            desc.staging_type = staging_buffer_type::bidirectional;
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

}
}
