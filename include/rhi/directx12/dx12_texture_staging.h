#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../resources.h"
#include "../types.h"
#include "../device.h"
#include "dx12_utils.h"
#include "dx12_resources.h"
#include "../../message/print.hpp"
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <memory>
#include <cstring>
#include <vector>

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

    enum class texture_staging_type {
        upload,
        readback,
        bidirectional
    };

    struct texture_staging_desc {
        uint32_t width = 0;
        uint32_t height = 0;
        texture_format format = texture_format::r8g8b8a8_unorm;
        uint32_t mip_levels = 1;
        uint32_t array_layers = 1;
        texture_staging_type staging_type = texture_staging_type::bidirectional;
    };

    class dx12_texture_view : public texture {
    public:
        dx12_texture_view(ID3D12Resource* resource, uint32_t width, uint32_t height, texture_format format)
            : m_resource(resource), m_width(width), m_height(height), m_format(format) {
            print(MES::_log, "<DX12_Texture_View> 创建纹理视图");
        }

        ~dx12_texture_view() override {
            print(MES::_log, "<DX12_Texture_View> 销毁纹理视图");
        }

        texture_type get_type() const override { return texture_type::texture_2d; }
        texture_format get_format() const override { return m_format; }
        
        extents3d get_extents() const override {
            extents3d ext;
            ext.width = m_width;
            ext.height = m_height;
            ext.depth = 1;
            return ext;
        }
        
        uint32_t get_mip_levels() const override { return 1; }
        uint32_t get_array_layers() const override { return 1; }

        void upload_data(const void* /*data*/, uint32_t /*mip_level*/) override {
            print(MES::_war, "<DX12_Texture_View> upload_data: 纹理视图不直接支持数据上传，请使用 staging 机制");
        }

        void* get_native_handle() const override {
            return m_resource;
        }

        // 纹理视图不支持 readback，调用方应使用 staging 机制
        bool readback_pixels(
            void* /*dst*/, texture_format /*fmt*/,
            uint32_t /*x*/, uint32_t /*y*/,
            uint32_t /*w*/, uint32_t /*h*/,
            [[maybe_unused]] uint32_t /*mip_level*/ = 0
        ) override {
            return false;
        }

        ID3D12Resource* get_resource() const { return m_resource; }

    private:
        ID3D12Resource* m_resource;
        uint32_t m_width;
        uint32_t m_height;
        texture_format m_format;
    };

    class dx12_texture_staging {
    public:
        dx12_texture_staging(ID3D12Device* device, const texture_staging_desc& desc)
            : m_device(device), m_desc(desc), m_mapped_upload(nullptr), m_mapped_readback(nullptr) {
            
            print(MES::_log, "<DX12_Texture_Staging> 创建纹理暂存: " + 
                  std::to_string(desc.width) + "x" + std::to_string(desc.height));

            calculate_row_pitches();
            create_resources();
        }

        ~dx12_texture_staging() {
            if (m_mapped_upload) unmap_upload_buffer();
            if (m_mapped_readback) unmap_readback_buffer();
            print(MES::_log, "<DX12_Texture_Staging> 销毁纹理暂存");
        }

        ID3D12Resource* get_gpu_texture() const {
            return m_gpu_texture.Get();
        }

        ID3D12Resource* get_upload_buffer() const {
            return m_upload_buffer.Get();
        }

        ID3D12Resource* get_readback_buffer() const {
            return m_readback_buffer.Get();
        }

        uint32_t get_width() const { return m_desc.width; }
        uint32_t get_height() const { return m_desc.height; }
        texture_format get_format() const { return m_desc.format; }
        
        size_t get_upload_row_pitch() const { return m_upload_row_pitch; }
        size_t get_readback_row_pitch() const { return m_readback_row_pitch; }
        size_t get_upload_size() const { return m_upload_size; }
        size_t get_readback_size() const { return m_readback_size; }

        void* map_upload_buffer() {
            if (m_mapped_upload) return m_mapped_upload;
            if (!m_upload_buffer) return nullptr;

            D3D12_RANGE read_range = { 0, 0 };
            HRESULT hr = m_upload_buffer->Map(0, &read_range, &m_mapped_upload);
            if (FAILED(hr)) {
                print(MES::_err, "<DX12_Texture_Staging> 映射上传缓冲区失败");
                return nullptr;
            }
            return m_mapped_upload;
        }

        void unmap_upload_buffer() {
            if (!m_mapped_upload) return;
            D3D12_RANGE written_range = { 0, m_upload_size };
            m_upload_buffer->Unmap(0, &written_range);
            m_mapped_upload = nullptr;
        }

        const void* map_readback_buffer() {
            if (m_mapped_readback) return m_mapped_readback;
            if (!m_readback_buffer) return nullptr;

            D3D12_RANGE read_range = { 0, m_readback_size };
            void* mapped_ptr = nullptr;
            HRESULT hr = m_readback_buffer->Map(0, &read_range, &mapped_ptr);
            if (FAILED(hr)) {
                print(MES::_err, "<DX12_Texture_Staging> 映射回读缓冲区失败");
                return nullptr;
            }
            m_mapped_readback = mapped_ptr;
            return m_mapped_readback;
        }

        void unmap_readback_buffer() {
            if (!m_mapped_readback) return;
            D3D12_RANGE written_range = { 0, 0 };
            m_readback_buffer->Unmap(0, &written_range);
            m_mapped_readback = nullptr;
        }

        void upload_to_gpu(ID3D12GraphicsCommandList* cmd_list) {
            if (!m_upload_buffer || !m_gpu_texture) {
                print(MES::_war, "<DX12_Texture_Staging> 上传资源未就绪");
                return;
            }

            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = m_gpu_texture.Get();
            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            cmd_list->ResourceBarrier(1, &barrier);

            D3D12_TEXTURE_COPY_LOCATION dst_loc = {};
            dst_loc.pResource = m_gpu_texture.Get();
            dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            dst_loc.SubresourceIndex = 0;

            D3D12_TEXTURE_COPY_LOCATION src_loc = {};
            src_loc.pResource = m_upload_buffer.Get();
            src_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            src_loc.PlacedFootprint.Offset = 0;
            src_loc.PlacedFootprint.Footprint.Format = dx12_utils::to_dxgi_format(m_desc.format);
            src_loc.PlacedFootprint.Footprint.Width = m_desc.width;
            src_loc.PlacedFootprint.Footprint.Height = m_desc.height;
            src_loc.PlacedFootprint.Footprint.Depth = 1;
            src_loc.PlacedFootprint.Footprint.RowPitch = static_cast<UINT>(m_upload_row_pitch);

            cmd_list->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr);

            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
            cmd_list->ResourceBarrier(1, &barrier);

            print(MES::_log, "<DX12_Texture_Staging> 上传纹理到GPU");
        }

        void download_from_gpu(ID3D12GraphicsCommandList* cmd_list) {
            if (!m_readback_buffer || !m_gpu_texture) {
                print(MES::_war, "<DX12_Texture_Staging> 下载资源未就绪");
                return;
            }

            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = m_gpu_texture.Get();
            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            cmd_list->ResourceBarrier(1, &barrier);

            D3D12_TEXTURE_COPY_LOCATION src_loc = {};
            src_loc.pResource = m_gpu_texture.Get();
            src_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            src_loc.SubresourceIndex = 0;

            D3D12_TEXTURE_COPY_LOCATION dst_loc = {};
            dst_loc.pResource = m_readback_buffer.Get();
            dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            dst_loc.PlacedFootprint.Offset = 0;
            dst_loc.PlacedFootprint.Footprint.Format = dx12_utils::to_dxgi_format(m_desc.format);
            dst_loc.PlacedFootprint.Footprint.Width = m_desc.width;
            dst_loc.PlacedFootprint.Footprint.Height = m_desc.height;
            dst_loc.PlacedFootprint.Footprint.Depth = 1;
            dst_loc.PlacedFootprint.Footprint.RowPitch = static_cast<UINT>(m_readback_row_pitch);

            cmd_list->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr);

            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
            cmd_list->ResourceBarrier(1, &barrier);

            print(MES::_log, "<DX12_Texture_Staging> 从GPU下载纹理");
        }

        void transition_to_unordered_access(ID3D12GraphicsCommandList* cmd_list) {
            if (!m_gpu_texture) return;

            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = m_gpu_texture.Get();
            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            cmd_list->ResourceBarrier(1, &barrier);
        }

        void transition_from_unordered_access(ID3D12GraphicsCommandList* cmd_list,
                                               D3D12_RESOURCE_STATES target_state) {
            if (!m_gpu_texture) return;

            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = m_gpu_texture.Get();
            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            barrier.Transition.StateAfter = target_state;
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            cmd_list->ResourceBarrier(1, &barrier);
        }

        void transition_to_shader_resource(ID3D12GraphicsCommandList* cmd_list) {
            if (!m_gpu_texture) return;

            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = m_gpu_texture.Get();
            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                                              D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            cmd_list->ResourceBarrier(1, &barrier);
        }

        void uav_barrier(ID3D12GraphicsCommandList* cmd_list) {
            if (!m_gpu_texture) return;

            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            barrier.UAV.pResource = m_gpu_texture.Get();
            cmd_list->ResourceBarrier(1, &barrier);
        }

        std::unique_ptr<texture> create_texture_view(device* dev) {
            if (!dev || !m_gpu_texture) return nullptr;

            return std::make_unique<dx12_texture_view>(
                m_gpu_texture.Get(), m_desc.width, m_desc.height, m_desc.format);
        }

        D3D12_CPU_DESCRIPTOR_HANDLE get_uav_cpu_handle() const {
            return m_uav_cpu_handle;
        }

        D3D12_GPU_DESCRIPTOR_HANDLE get_uav_gpu_handle() const {
            return m_uav_gpu_handle;
        }

        bool has_upload_buffer() const { return m_upload_buffer != nullptr; }
        bool has_readback_buffer() const { return m_readback_buffer != nullptr; }

    private:
        void calculate_row_pitches() {
            UINT format_bytes = 4;
            switch (m_desc.format) {
                case texture_format::r8_unorm: format_bytes = 1; break;
                case texture_format::r8g8_unorm: format_bytes = 2; break;
                case texture_format::r8g8b8a8_unorm: format_bytes = 4; break;
                case texture_format::r16_unorm: format_bytes = 2; break;
                case texture_format::r16g16_unorm: format_bytes = 4; break;
                case texture_format::r16g16b16a16_unorm: format_bytes = 8; break;
                case texture_format::r32_float: format_bytes = 4; break;
                // 整数格式：元素大小与同宽浮点格式一致（4 字节/通道）
                case texture_format::r32_uint: format_bytes = 4; break;
                case texture_format::r32g32_uint: format_bytes = 8; break;
                case texture_format::r32g32_float: format_bytes = 8; break;
                case texture_format::r16g16_float: format_bytes = 4; break;
                case texture_format::r32g32b32a32_float: format_bytes = 16; break;
                case texture_format::r16g16b16a16_float: format_bytes = 8; break;
                default: format_bytes = 4; break;
            }

            UINT aligned_width = (m_desc.width + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) & 
                                 ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
            m_upload_row_pitch = aligned_width * format_bytes;
            m_readback_row_pitch = aligned_width * format_bytes;
            
            m_upload_size = m_upload_row_pitch * m_desc.height;
            m_readback_size = m_readback_row_pitch * m_desc.height;
        }

        void create_resources() {
            create_gpu_texture();

            if (m_desc.staging_type == texture_staging_type::upload ||
                m_desc.staging_type == texture_staging_type::bidirectional) {
                create_upload_buffer();
            }

            if (m_desc.staging_type == texture_staging_type::readback ||
                m_desc.staging_type == texture_staging_type::bidirectional) {
                create_readback_buffer();
            }
        }

        void create_gpu_texture() {
            D3D12_HEAP_PROPERTIES default_heap = {};
            default_heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            default_heap.CreationNodeMask = 1;
            default_heap.VisibleNodeMask = 1;

            D3D12_RESOURCE_DESC tex_desc = {};
            tex_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            tex_desc.Alignment = 0;
            tex_desc.Width = m_desc.width;
            tex_desc.Height = m_desc.height;
            tex_desc.DepthOrArraySize = static_cast<UINT16>(m_desc.array_layers);
            tex_desc.MipLevels = static_cast<UINT16>(m_desc.mip_levels);
            tex_desc.Format = dx12_utils::to_dxgi_format(m_desc.format);
            tex_desc.SampleDesc.Count = 1;
            tex_desc.SampleDesc.Quality = 0;
            tex_desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            tex_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

            HRESULT hr = m_device->CreateCommittedResource(
                &default_heap, D3D12_HEAP_FLAG_NONE,
                &tex_desc, D3D12_RESOURCE_STATE_COMMON,
                nullptr, IID_PPV_ARGS(&m_gpu_texture)
            );
            dx12_utils::check_hresult(hr, "创建GPU纹理");
        }

        void create_upload_buffer() {
            D3D12_HEAP_PROPERTIES upload_heap = {};
            upload_heap.Type = D3D12_HEAP_TYPE_UPLOAD;
            upload_heap.CreationNodeMask = 1;
            upload_heap.VisibleNodeMask = 1;

            D3D12_RESOURCE_DESC buffer_desc = {};
            buffer_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            buffer_desc.Alignment = 0;
            buffer_desc.Width = m_upload_size;
            buffer_desc.Height = 1;
            buffer_desc.DepthOrArraySize = 1;
            buffer_desc.MipLevels = 1;
            buffer_desc.Format = DXGI_FORMAT_UNKNOWN;
            buffer_desc.SampleDesc.Count = 1;
            buffer_desc.SampleDesc.Quality = 0;
            buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            buffer_desc.Flags = D3D12_RESOURCE_FLAG_NONE;

            HRESULT hr = m_device->CreateCommittedResource(
                &upload_heap, D3D12_HEAP_FLAG_NONE,
                &buffer_desc, D3D12_RESOURCE_STATE_GENERIC_READ,
                nullptr, IID_PPV_ARGS(&m_upload_buffer)
            );
            dx12_utils::check_hresult(hr, "创建上传缓冲区");
        }

        void create_readback_buffer() {
            D3D12_HEAP_PROPERTIES readback_heap = {};
            readback_heap.Type = D3D12_HEAP_TYPE_READBACK;
            readback_heap.CreationNodeMask = 1;
            readback_heap.VisibleNodeMask = 1;

            D3D12_RESOURCE_DESC buffer_desc = {};
            buffer_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            buffer_desc.Alignment = 0;
            buffer_desc.Width = m_readback_size;
            buffer_desc.Height = 1;
            buffer_desc.DepthOrArraySize = 1;
            buffer_desc.MipLevels = 1;
            buffer_desc.Format = DXGI_FORMAT_UNKNOWN;
            buffer_desc.SampleDesc.Count = 1;
            buffer_desc.SampleDesc.Quality = 0;
            buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            buffer_desc.Flags = D3D12_RESOURCE_FLAG_NONE;

            HRESULT hr = m_device->CreateCommittedResource(
                &readback_heap, D3D12_HEAP_FLAG_NONE,
                &buffer_desc, D3D12_RESOURCE_STATE_COPY_DEST,
                nullptr, IID_PPV_ARGS(&m_readback_buffer)
            );
            dx12_utils::check_hresult(hr, "创建回读缓冲区");
        }

        ID3D12Device* m_device;
        texture_staging_desc m_desc;

        size_t m_upload_row_pitch = 0;
        size_t m_readback_row_pitch = 0;
        size_t m_upload_size = 0;
        size_t m_readback_size = 0;

        void* m_mapped_upload = nullptr;
        const void* m_mapped_readback = nullptr;

        ComPtr<ID3D12Resource> m_gpu_texture;
        ComPtr<ID3D12Resource> m_upload_buffer;
        ComPtr<ID3D12Resource> m_readback_buffer;

        D3D12_CPU_DESCRIPTOR_HANDLE m_uav_cpu_handle = {};
        D3D12_GPU_DESCRIPTOR_HANDLE m_uav_gpu_handle = {};
    };

    class dx12_texture_staging_pool {
    public:
        dx12_texture_staging_pool(ID3D12Device* device)
            : m_device(device) {
            print(MES::_log, "<DX12_Texture_Staging_Pool> 创建纹理暂存池");
        }

        ~dx12_texture_staging_pool() {
            print(MES::_log, "<DX12_Texture_Staging_Pool> 销毁纹理暂存池");
        }

        std::shared_ptr<dx12_texture_staging> allocate(
            uint32_t width, uint32_t height,
            texture_format format = texture_format::r8g8b8a8_unorm,
            texture_staging_type type = texture_staging_type::bidirectional) {
            
            texture_staging_desc desc;
            desc.width = width;
            desc.height = height;
            desc.format = format;
            desc.staging_type = type;

            auto staging = std::make_shared<dx12_texture_staging>(m_device, desc);
            m_stagings.push_back(staging);

            return staging;
        }

        void reset() {
            m_stagings.clear();
            print(MES::_log, "<DX12_Texture_Staging_Pool> 重置纹理暂存池");
        }

        size_t get_count() const { return m_stagings.size(); }

    private:
        ID3D12Device* m_device;
        std::vector<std::shared_ptr<dx12_texture_staging>> m_stagings;
    };

}
}
