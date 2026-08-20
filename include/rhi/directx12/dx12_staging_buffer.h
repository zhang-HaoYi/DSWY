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

    // DX12 显存缓冲池（rhi::buffer_pool 接口对齐占位实现）
    // 落地延后：acquire 返回空缓冲并告警，调用方需回退"直接创建"路径；
    // 后续接入可复用现有 dx12_staging_buffer_pool 的分配/复用逻辑
    class dx12_buffer_pool : public rhi::buffer_pool {
    public:
        AI::network::gpu::gpu_tensor acquire(size_t size_bytes) override {
            (void)size_bytes;
            print(MES::_war, "<DX12_Buffer_Pool> 缓冲池未实现（落地延后），返回空缓冲，调用方回退直接创建");
            return AI::network::gpu::gpu_tensor{};
        }

        void release(AI::network::gpu::gpu_tensor /*buf*/) override {
            // 未实现：空操作
        }

        void retire_until(uint64_t /*submit_seq*/) override {
            // 未实现：空操作
        }

        uint64_t current_submit_seq() const override { return m_submit_seq; }
    };

}
}
