#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../resources.h"
#include "../types.h"
#include "../buffer_pool.h"
#include "dx12_utils.h"
#include "../../message/print.hpp"
// R3：本头的逐 dispatch / 逐 submit 热路径日志改走 RHI_TRACE（方案 §6 R3）。
// 包含序规则（硬性）：本头【自己直接无条件】包含宏层头 rhi_debug_config.h ——
// 不得依赖任何重头间接带入（statistics.h 一类根本不包含 debug_macros.h）。
// 关闭态该宏层头不拉 print.hpp，且所有 RHI_TRACE 展开为 ((void)0)。
#include "rhi/debug/rhi_debug_config.h"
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
#include <algorithm>
#include <utility>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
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
            
            RHI_TRACE(info, "<DX12_Staging_Buffer> 创建暂存缓冲区: 大小=" + std::to_string(desc.size));

            create_resources();
        }

        ~dx12_staging_buffer() override {
            if (m_mapped_data) {
                unmap();
            }
            RHI_TRACE(info, "<DX12_Staging_Buffer> 销毁暂存缓冲区");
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

            RHI_TRACE(verbose, "<DX12_Staging_Buffer> 上传数据到GPU");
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

            RHI_TRACE(verbose, "<DX12_Staging_Buffer> 从GPU下载数据");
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
        // 【2 幂分桶配套】m_size 是桶大小，可能大于调用方按「逻辑尺寸」分配的外部
        // 暂存（512 对齐）——拷贝范围必须夹到两侧资源实际宽度，否则 CopyBufferRegion
        // 源越界 → GPU 页错误 → DXGI_ERROR_DEVICE_REMOVED。暂存内仅逻辑尺寸是有效
        // 数据，桶余量不拷即可（消费方只按逻辑形状访问缓冲）。
        void copy_from_upload(ID3D12GraphicsCommandList* cmd_list, ID3D12Resource* up) {
            if (!m_gpu_buffer || !up) return;
            const UINT64 n = (std::min)(static_cast<UINT64>(m_size), up->GetDesc().Width);
            cmd_list->CopyBufferRegion(m_gpu_buffer.Get(), 0, up, 0, n);
        }

        // 读回：把本 DEFAULT 计算 buffer 拷入外部 READBACK 暂存（转移池持有）。
        // 前提：m_gpu_buffer 已由 DIRECT 队列转 COPY_SOURCE。
        // 【2 幂分桶配套】同上：夹到目标暂存实际宽度（暂存 512 对齐 ≥ 逻辑尺寸，
        // 消费方 memcpy 逻辑尺寸字节必被覆盖）。
        void copy_to_readback(ID3D12GraphicsCommandList* cmd_list, ID3D12Resource* rb) {
            if (!m_gpu_buffer || !rb) return;
            const UINT64 n = (std::min)(static_cast<UINT64>(m_size), rb->GetDesc().Width);
            cmd_list->CopyBufferRegion(rb, 0, m_gpu_buffer.Get(), 0, n);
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
            RHI_TRACE(info, "<DX12_Staging_Buffer_Pool> 创建暂存缓冲区池");
        }

        ~dx12_staging_buffer_pool() {
            RHI_TRACE(info, "<DX12_Staging_Buffer_Pool> 销毁暂存缓冲区池");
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
            RHI_TRACE(info, "<DX12_Staging_Buffer_Pool> 重置缓冲区池");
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
    // 设计要点（T7 立修：对齐 gl_buffer_pool 已验证的「2 幂分桶 + LRU 驻留上限 +
    // 空闲对象总数上限」，按 DX12 自身语义落地——device 角色是纯 DEFAULT 显存
    // COM 资源，没有 GL 的 release_storage()（保留句柄只放数据）语义，故
    // LRU 卸载 = 物理 delete 空闲表中最久未用者，析构释放 ID3D12Resource）：
    //   - 2 幂分桶：空闲表按「>= 请求字节数的最小 2 幂（最小桶 1KB）」分组，
    //     同桶任何 <= 桶大小的请求均可复用；消除精确尺寸分组在高形状多样性工况
    //     （多分辨率/batch 变化）下产生的大量唯一尺寸桶（驱动显存碎片化来源）
    //   - 延迟退役：release 不立即销毁，而是进入 pending 队列并标记当前提交序号；
    //     retire_until(submit_seq) 由调用方在 GPU 提交确认完成后调用（dispatcher
    //     联动，与 GL 一致），把 release_seq <= submit_seq 的缓冲退回空闲表可复用。
    //     GPU 完成确认的精确手段（ID3D12Fence::GetCompletedValue / wait_for_gpu）
    //     在调用方，池本身不持有 fence，不重复设计。
    //   - LRU 驻留上限（retire_until 时执行）：每桶空闲驻留字节预算 64MB
    //     （set_bucket_vram_budget 可调，测试用），按缓冲数折算
    //     max(2, 预算/桶大小)；超出即按 m_last_use 最久未用者物理驱逐。
    //     下限 2 保证热缓冲不被来回驱逐/重建（防抖动）
    //   - 空闲对象总数上限 2048（对齐 GL m_max_total_free）：控制驱动元数据/
    //     COM 对象数，超限按【全局 LRU】（跨桶）补驱逐收敛
    //   - OOM 救援（贴边崩溃直接解药）：obtain_raw 新建失败（rhi_error）时按
    //     【全局 LRU 跨桶】紧急驱逐空闲缓冲（进新建分支的前提就是请求桶 free 已空，
    //     只清同桶恒 {0,0} = no-op，必须从全部桶的 free 驱逐直到累计释放 ≥ 请求桶
    //     大小或 free 全空），打印 _war 后重试一次，仍失败才返回 nullptr
    //     （acquire 侧转空 buffer + 告警，不抛穿公共 API）
    //   - 池纪元（P1-1）：每次物理 delete（LRU/总数超限/OOM 救援）递增基类
    //     m_generation_，描述符缓存完整键混入该值——跨调度器共池时驱逐后
    //     兄弟调度器缓存一律 miss 重建，消除悬垂资源地址假命中
    //   - COM 生命周期：缓冲对象由池以裸指针持有，销毁时由 dx12_staging_buffer
    //     析构释放 ID3D12Resource（ComPtr 引用计数）；池销毁物理回收全部缓冲
    //   - 归还路径挂在 shared_ptr<rhi::buffer> 自定义删除器上：gpu_tensor 析构
    //     （最后引用释放）即自动回池，无需显式调用 release
    class dx12_buffer_pool : public rhi::buffer_pool,
                             public std::enable_shared_from_this<dx12_buffer_pool> {
    public:
        explicit dx12_buffer_pool(ID3D12Device* device)
            : m_device(device) {
            RHI_TRACE(info, "<DX12_Buffer_Pool> 创建DX12显存缓冲池");
        }

        ~dx12_buffer_pool() override {
            // 池销毁：物理回收全部未归还缓冲（dx12_staging_buffer 析构释放 COM 资源）
            for (auto& [key, list] : m_free) {
                for (dx12_staging_buffer* b : list) delete b;
            }
            for (auto& e : m_pending) delete e.buf;
            m_free.clear();
            m_pending.clear();
            m_last_use.clear();
            RHI_TRACE(info, "<DX12_Buffer_Pool> 销毁DX12显存缓冲池");
        }

        // ---- rhi::buffer_pool 接口实现 ----
        // T5：池互斥——V2 多帧并发下 acquire / 归还（gpu_tensor 删除器）/ retire /
        // 统计读会对 m_free / m_pending / m_last_use 做并发读改写，无锁即数据竞争
        // （实测 0xC0000374 堆损坏）。锁序：本池 m_pool_mutex 单层，不与其它锁嵌套
        //（obtain_raw 内部 OOM 救援走 *_locked 变体，避免同一线程重入）。

        rhi::buffer_handle acquire(size_t size_bytes) override {
            // T10.2（G3）：池只产出 RHI 通用句柄；主机镜像/元素计数由调用方（AI 层）自备
            rhi::buffer_handle t;
            t.element_count = size_bytes / sizeof(float);

            dx12_staging_buffer* raw = nullptr;
            {
                std::lock_guard<std::mutex> lk(m_pool_mutex);
                raw = obtain_raw(size_bytes);
            }
            if (!raw) {
                // 显存分配失败：返回空 buffer 并显式告警，不得静默继续
                RHI_TRACE(info, "<DX12_Buffer_Pool> acquire 失败：" + std::to_string(size_bytes) +
                  " 字节显存分配失败，返回空 buffer");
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

        void release(rhi::buffer_handle buf) override {
            // 显式归还：与 buffer_handle 析构触发的删除器语义一致
            // （若仍有其他副本共享 buffer，仅在最后引用释放时真正回池）
            if (buf.buffer) {
                buf.buffer.reset();
            }
        }

        // 返回本次实际退役（pending→free）的缓冲数（P2-1 描述符缓存「无退役则保留」判据）
        size_t retire_until(uint64_t submit_seq) override {
            std::lock_guard<std::mutex> lk(m_pool_mutex);
            size_t retired = 0;
            while (!m_pending.empty() && m_pending.front().release_seq <= submit_seq) {
                dx12_staging_buffer* buf = m_pending.front().buf;
                m_pending.pop_front();
                // 回 free 表：键用 2 幂桶（新建时 desc.size 已取整为桶大小，
                // bucket_key 幂等；对历史非桶尺寸也安全归位）
                const size_t key = bucket_key(buf->get_size());
                m_free[key].push_back(buf);
                ++retired;

                // ① 桶驻留预算 LRU 物理驱逐：空闲数超上限时删除最久未用者。
                // device 缓冲无 GL release_storage 语义 ⇒ 卸载即 delete 释放显存；
                // pending 不参与驱逐（GPU 可能仍在读，仅 GPU 确认后的 free 可动）
                auto it = m_free.find(key);
                if (it != m_free.end()) {
                    const size_t cap = max_resident_for_bucket(key);
                    if (it->second.size() > cap) {
                        evict_from_bucket(key, it->second.size() - cap);
                    }
                }
                // ② 空闲对象总数上限：超限时按【全局 LRU】（跨桶）补驱逐（P2-1：
                // 仅清当前桶在其余桶仍超限时收敛不了；本次驱逐 N 个由全局最旧者起）
                const size_t total_free = free_count();
                if (total_free > k_max_total_free) {
                    evict_global_lru(total_free - k_max_total_free);
                }
            }
            return retired;
        }

        uint64_t current_submit_seq() const override { return m_submit_seq; }

        // 紧凑统计摘要（供训练每 epoch 健康输出融合）：created/reused/pending/free/bytes
        // + evicted（累计 LRU/OOM 救援物理回收数，便于训练日志观察卸载是否发生）
        std::string stats_summary() override {
            std::lock_guard<std::mutex> lk(m_pool_mutex);
            return "created=" + std::to_string(m_created_count)
                + " reused=" + std::to_string(m_reused_count)
                + " pending=" + std::to_string(m_pending.size())
                + " free=" + std::to_string(free_count())
                + " bytes=" + std::to_string(total_bytes())
                + " evicted=" + std::to_string(m_evicted_count);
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
        // 累计物理驱逐数（LRU 超预算 + 空闲总数上限 + OOM 救援，stats_summary 的 evicted 字段）
        size_t evicted_count() const { return m_evicted_count; }
        // 每桶空闲驻留字节预算（默认 64MB）；测试/调优钩子：仅影响后续 retire_until
        // 的驱逐判定，下限由 max_resident_for_bucket 的「至少 2 个」兜底
        void set_bucket_vram_budget(size_t bytes) { m_bucket_vram_budget = bytes; }
        // OOM 救援路径的确定性测试入口：【跨桶】按全局 LRU 序紧急驱逐全部桶的
        // 空闲缓冲，直到累计释放字节 ≥ 请求桶大小（bucket_key(size_bytes)，物理
        // delete 释放 ID3D12Resource；不动 pending——GPU 可能仍在读）或 free 全空。
        // 【P0-1 修正】进 obtain_raw 新建分支的前提就是请求桶 free 已空，旧实现只清
        // 同桶 ⇒ 真实 OOM 路径下驱逐恒 {0,0}、释放 0 字节后重试注定复败（no-op）。
        // 返回 {实际驱逐数, 释放字节数}。obtain_raw 新建失败分支即调用本函数后重试。
        std::pair<size_t, size_t> emergency_evict_bucket(size_t size_bytes) {
            std::lock_guard<std::mutex> lk(m_pool_mutex);
            return emergency_evict_bucket_locked(size_bytes);
        }

        // T5：obtain_raw 的 OOM 救援内调用版（acquire 已持 m_pool_mutex ⇒ 不得重入）
        std::pair<size_t, size_t> emergency_evict_bucket_locked(size_t size_bytes) {
            const size_t target = bucket_key(size_bytes);
            size_t evicted = 0;
            size_t bytes = 0;
            while (bytes < target) {
                auto victim = find_global_lru_victim();
                if (victim.first == m_free.end()) break;  // 全部桶 free 已空
                bytes += delete_free_at(victim.first, victim.second);
                ++evicted;
            }
            return { evicted, bytes };
        }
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
            size_t freed = 0;
            for (auto& [key, list] : m_free) freed += list.size();
            freed += m_pending.size();
            for (auto& [key, list] : m_free) {
                for (dx12_staging_buffer* b : list) delete b;
            }
            for (auto& e : m_pending) delete e.buf;
            m_free.clear();
            m_pending.clear();
            m_last_use.clear();
            m_created_count = 0;
            m_reused_count = 0;
            m_evicted_count = 0;
            m_use_seq = 0;
            m_submit_seq = 0;
            // 重建也是一次性物理清空：推进纪元使既有描述符缓存条目全部失效
            // （防重建后同址同尺寸复用时旧缓存假命中）
            if (freed > 0) ++m_generation_;
        }

    private:
        // 空闲表类型别名（键 = 2 幂桶大小；驱逐帮助函数签名用）
        using free_table = std::unordered_map<size_t, std::vector<dx12_staging_buffer*>>;

        // 2 幂分桶：返回 >= size_bytes 的最小 2 幂（最小桶 1KB），与 GL pool 同口径。
        // D3D12 缓冲宽度仅要求 4 字节对齐，2 幂取整天然满足（且桶大小即缓冲实际大小）
        static size_t bucket_key(size_t size_bytes) {
            size_t key = 1024;
            while (key < size_bytes) key <<= 1;
            return key;
        }

        // LRU 时戳：命中复用 / 新建成功 / 归还时刷新（单调递增，驱逐时选最旧者）
        void touch(dx12_staging_buffer* buf) {
            ++m_use_seq;
            m_last_use[buf] = m_use_seq;
        }

        // 池内取缓冲：空闲表命中则复用（同桶任意 <= 桶大小的请求均可服务），
        // 否则新建 device 缓冲；新建失败走 OOM 救援（紧急驱逐 + 重试一次）
        dx12_staging_buffer* obtain_raw(size_t size_bytes) {
            const size_t key = bucket_key(size_bytes);
            auto it = m_free.find(key);
            if (it != m_free.end() && !it->second.empty()) {
                dx12_staging_buffer* buf = it->second.back();
                it->second.pop_back();
                ++m_reused_count;
                touch(buf);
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
                touch(buf);
                return buf;
            } catch (const rhi_error&) {
                // ===== OOM 救援（贴边崩溃直接解药，P0-1 跨桶修正）=====
                // 显存分配失败（如 E_OUTOFMEMORY，check_hresult 抛 rhi_error）：
                // 1) 按全局 LRU 跨桶紧急驱逐空闲缓冲（进本分支即请求桶 free 已空，
                //    只清同桶恒 {0,0}——必须跨桶释放显存重试才有意义）
                // T5：acquire 已持池锁 ⇒ 走 _locked 变体（不重入）
                const auto rescued = emergency_evict_bucket_locked(size_bytes);
                if (rescued.first > 0) {
                    RHI_TRACE(info, "<DX12_Buffer_Pool> OOM 救援：驱逐 " + std::to_string(rescued.first) +
                  " 个空闲缓冲释放 " + std::to_string(rescued.second) + " 字节后重试");
                }
                // 2) 跨桶救援后重试新建一次
                try {
                    auto* buf = new dx12_staging_buffer(m_device.Get(), desc);
                    ++m_created_count;
                    touch(buf);
                    return buf;
                } catch (const rhi_error& e2) {
                    (void)e2;  // 关闭态 RHI_TRACE 展开 ((void)0) 不引用 e2（C4101 兜底）
                    // 3) 仍失败：返回 nullptr，由 acquire 的告警分支转成可诊断的空 buffer，
                    //    而非未处理异常直接终止进程
                    RHI_TRACE(info, "<DX12_Buffer_Pool> 显存分配失败(救援驱逐 " + std::to_string(rescued.first) +
                  " 个空闲缓冲后重试仍失败): " + std::string(e2.what()));
                    return nullptr;
                }
            }
        }

        // 归还底层缓冲到 pending 延迟退役队列（标记当前提交序号）
        void retire_raw(dx12_staging_buffer* raw) {
            std::lock_guard<std::mutex> lk(m_pool_mutex);
            // 归还前解除映射，保证池内缓冲状态干净（未 map 时 unmap 为幂等空操作）
            raw->unmap();
            m_pending.push_back({raw, m_submit_seq});
            touch(raw);  // 归还刷新 LRU 时戳：刚回池者视为最近使用，不被立即驱逐
        }

        // 桶驻留上限（空闲表内该桶最多物理驻留的缓冲数）：按每桶字节预算折算，
        // 下限 2 防抖动（热缓冲来回驱逐/重建）。key 恒 >= 1024，无除零
        size_t max_resident_for_bucket(size_t key) const {
            return std::max<size_t>(2, m_bucket_vram_budget / key);
        }

        // 跨桶全局 LRU 受害者：在【全部桶】的空闲表中找最久未用者（缺时戳视作 0 =
        // 最旧）。返回 {桶迭代器, list 下标}；free 全空返回 {m_free.end(), 0}。
        // 供 OOM 跨桶救援与总数超限全局补驱逐共用
        std::pair<free_table::iterator, size_t> find_global_lru_victim() {
            auto best = m_free.end();
            size_t best_idx = 0;
            uint64_t oldest = UINT64_MAX;
            for (auto it = m_free.begin(); it != m_free.end(); ++it) {
                auto& list = it->second;
                for (size_t i = 0; i < list.size(); ++i) {
                    auto uit = m_last_use.find(list[i]);
                    const uint64_t u = (uit == m_last_use.end()) ? 0ull : uit->second;
                    if (u < oldest) {
                        oldest = u;
                        best = it;
                        best_idx = i;
                    }
                }
            }
            return { best, best_idx };
        }

        // 物理删除空闲表中指定条目（池内唯一 delete 收敛点，除析构/reset 外）：
        // delete 触发 dx12_staging_buffer 析构释放 ID3D12Resource（DEFAULT 显存归还
        // 驱动），同步 m_last_use 与累计驱逐计数，并递增池纪元 m_generation_
        // （P1-1：描述符缓存完整键混入纪元，驱逐后跨调度器缓存一律 miss 重建）。
        // 返回释放字节数
        size_t delete_free_at(free_table::iterator it, size_t idx) {
            auto& list = it->second;
            dx12_staging_buffer* victim = list[idx];
            const size_t bytes = victim->get_size();
            list.erase(list.begin() + static_cast<std::ptrdiff_t>(idx));
            m_last_use.erase(victim);
            delete victim;  // 析构释放 ID3D12Resource（DEFAULT 显存物理归还）
            ++m_evicted_count;
            ++m_generation_;  // 池纪元推进（基类非虚成员）
            return bytes;
        }

        // 从指定桶空闲表按 LRU 序物理驱逐至多 count 个缓冲：
        // 桶内逐个选最久未用者删除（语义与改前逐位一致），返回 {实际驱逐数, 释放字节数}
        std::pair<size_t, size_t> evict_from_bucket(size_t key, size_t count) {
            auto it = m_free.find(key);
            if (it == m_free.end() || count == 0) return { 0, 0 };
            auto& list = it->second;
            size_t evicted = 0;
            size_t bytes = 0;
            while (evicted < count && !list.empty()) {
                // 挑最久未用者（缺时戳视作 0 = 最旧）
                size_t victim_idx = 0;
                uint64_t oldest = UINT64_MAX;
                for (size_t i = 0; i < list.size(); ++i) {
                    auto uit = m_last_use.find(list[i]);
                    const uint64_t u = (uit == m_last_use.end()) ? 0ull : uit->second;
                    if (u < oldest) {
                        oldest = u;
                        victim_idx = i;
                    }
                }
                bytes += delete_free_at(it, victim_idx);
                ++evicted;
            }
            return { evicted, bytes };
        }

        // 跨桶全局 LRU 物理驱逐至多 count 个缓冲（空闲总数超限时的补驱逐入口，
        // P2-1：从全部桶的全局最旧者起驱逐，而非仅当前键的桶）。返回 {驱逐数, 字节}
        std::pair<size_t, size_t> evict_global_lru(size_t count) {
            size_t evicted = 0;
            size_t bytes = 0;
            while (evicted < count) {
                auto victim = find_global_lru_victim();
                if (victim.first == m_free.end()) break;  // free 全空
                bytes += delete_free_at(victim.first, victim.second);
                ++evicted;
            }
            return { evicted, bytes };
        }

        // 设备句柄自持（ComPtr AddRef）：池内缓冲析构（删除 COM 资源）需要设备存活，
        // 自持引用使生命周期不再依赖 gpu_backend 成员声明顺序，调整顺序亦无悬垂风险
        Microsoft::WRL::ComPtr<ID3D12Device> m_device;
        // 空闲表：key = 2 幂桶大小（bucket_key），同桶复用、跨桶不互借
        std::unordered_map<size_t, std::vector<dx12_staging_buffer*>> m_free;
        // pending 延迟退役队列：release_seq 为归还时的提交序号
        struct pending_entry {
            dx12_staging_buffer* buf;
            uint64_t release_seq;
        };
        std::deque<pending_entry> m_pending;

        // LRU 时戳：acquire 复用/新建与归还时单调递增记录，retire 驱逐时选最久未用者
        uint64_t m_use_seq = 0;
        std::unordered_map<const dx12_staging_buffer*, uint64_t> m_last_use;
        // 每桶空闲驻留字节预算（默认 64MB；set_bucket_vram_budget 可调，测试用）
        size_t m_bucket_vram_budget = 64u * 1024u * 1024u;
        // 空闲对象总数上限：控制驱动元数据 / COM 对象数（对齐 GL m_max_total_free）
        static constexpr size_t k_max_total_free = 2048;

        size_t m_created_count = 0;
        size_t m_reused_count = 0;
        size_t m_evicted_count = 0;
        // T5：池互斥（acquire / retire_raw 归还 / retire_until / stats_summary /
        // emergency_evict_bucket 公共入口持锁；内部 *_locked 变体不重入；
        // 诊断访问器 created_count/free_count 等在静默期调用，不持锁）
        mutable std::mutex m_pool_mutex;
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
