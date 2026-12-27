#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../resources.h"
#include "../types.h"
#include "dx12_utils.h"
#include "dx12_context.h"
#include "../../message/print.hpp"
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <cstring>
#include <memory>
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

    class dx12_buffer : public buffer {
    public:
        dx12_buffer(ID3D12Device* device, size_t size, buffer_type type, buffer_usage usage, memory_property properties)
            : m_size(size), m_type(type), m_usage(usage), m_properties(properties), m_mapped_data(nullptr) {
            
            print(MES::_log, "<DX12_Buffer> 创建缓冲区: 大小=" + std::to_string(size));

            D3D12_HEAP_PROPERTIES heap_props = {};
            heap_props.Type = dx12_utils::to_dx12_heap_type(properties);
            heap_props.CreationNodeMask = 1;
            heap_props.VisibleNodeMask = 1;

            D3D12_RESOURCE_DESC desc = {};
            desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            desc.Alignment = 0;
            desc.Width = size;
            desc.Height = 1;
            desc.DepthOrArraySize = 1;
            desc.MipLevels = 1;
            desc.Format = DXGI_FORMAT_UNKNOWN;
            desc.SampleDesc.Count = 1;
            desc.SampleDesc.Quality = 0;
            desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            desc.Flags = D3D12_RESOURCE_FLAG_NONE;

            if (type == buffer_type::storage && heap_props.Type != D3D12_HEAP_TYPE_UPLOAD) {
                desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            }

            D3D12_RESOURCE_STATES initial_state = D3D12_RESOURCE_STATE_COMMON;
            if (heap_props.Type == D3D12_HEAP_TYPE_UPLOAD) {
                initial_state = D3D12_RESOURCE_STATE_GENERIC_READ;
            }

            HRESULT hr = device->CreateCommittedResource(
                &heap_props,
                D3D12_HEAP_FLAG_NONE,
                &desc,
                initial_state,
                nullptr,
                IID_PPV_ARGS(&m_resource)
            );

            dx12_utils::check_hresult(hr, "创建缓冲区资源");
        }

        ~dx12_buffer() override {
            if (m_mapped_data) {
                unmap();
            }
            print(MES::_log, "<DX12_Buffer> 销毁缓冲区");
        }

        void* map() override {
            if (m_mapped_data) {
                return m_mapped_data;
            }

            if (m_resource) {
                D3D12_RANGE range = { 0, m_size };
                HRESULT hr = m_resource->Map(0, &range, &m_mapped_data);
                if (FAILED(hr)) {
                    throw rhi_error("映射DX12缓冲区失败");
                }
            }

            return m_mapped_data;
        }

        void unmap() override {
            if (!m_mapped_data) {
                return;
            }

            if (m_resource) {
                D3D12_RANGE range = { 0, 0 };
                m_resource->Unmap(0, &range);
            }
            m_mapped_data = nullptr;
        }

        size_t get_size() const override {
            return m_size;
        }

        buffer_type get_type() const override {
            return m_type;
        }

        ID3D12Resource* get_resource() const {
            return m_resource.Get();
        }

        D3D12_GPU_VIRTUAL_ADDRESS get_gpu_address() const {
            return m_resource ? m_resource->GetGPUVirtualAddress() : 0;
        }

        // readback: DX12 缓冲区读回（需要资源位于 CPU 可访问堆）
        bool readback_data(void* dst, size_t size, size_t offset = 0) override {
            if (!dst || size == 0) return false;
            if (offset + size > m_size) return false;
            if (!m_resource) return false;
            
            D3D12_HEAP_PROPERTIES heap_props = {};
            m_resource->GetHeapProperties(&heap_props, nullptr);
            if (heap_props.Type != D3D12_HEAP_TYPE_READBACK && 
                heap_props.Type != D3D12_HEAP_TYPE_UPLOAD) {
                print(MES::_war, "<DX12_Buffer> readback_data: 缓冲区不在 CPU 可访问堆上");
                return false;
            }
            
            D3D12_RANGE range = { offset, offset + size };
            void* mapped = nullptr;
            HRESULT hr = m_resource->Map(0, &range, &mapped);
            if (FAILED(hr) || !mapped) return false;
            
            memcpy(dst, static_cast<uint8_t*>(mapped) + offset, size);
            
            D3D12_RANGE empty_range = { 0, 0 };
            m_resource->Unmap(0, &empty_range);
            return true;
        }

    private:
        size_t m_size;
        buffer_type m_type;
        buffer_usage m_usage;
        memory_property m_properties;
        ComPtr<ID3D12Resource> m_resource;
        void* m_mapped_data;
    };

    class dx12_texture : public texture {
    public:
        dx12_texture(ID3D12Device* device, texture_type type, texture_format format, extents3d extents,
                     uint32_t mip_levels, uint32_t array_layers, texture_usage usage,
                     dx12_context* ctx = nullptr)
            : m_type(type), m_format(format), m_extents(extents),
              m_mip_levels(mip_levels), m_array_layers(array_layers), m_usage(usage),
              m_device(device), m_context(ctx), m_rtv_heap(nullptr), m_dsv_heap(nullptr) {
            
            print(MES::_log, "<DX12_Texture> 创建纹理: 大小=" + 
                            std::to_string(extents.width) + "x" + std::to_string(extents.height));

            D3D12_HEAP_PROPERTIES heap_props = {};
            heap_props.Type = D3D12_HEAP_TYPE_DEFAULT;
            heap_props.CreationNodeMask = 1;
            heap_props.VisibleNodeMask = 1;

            D3D12_RESOURCE_DESC desc = {};
            desc.Dimension = dx12_utils::to_dxgi_dimension(type);
            desc.Alignment = 0;
            desc.Width = extents.width;
            desc.Height = extents.height;
            desc.DepthOrArraySize = static_cast<UINT16>(type == texture_type::texture_3d ? extents.depth : array_layers);
            desc.MipLevels = static_cast<UINT16>(mip_levels);
            desc.Format = dx12_utils::to_dxgi_format(format);
            desc.SampleDesc.Count = 1;
            desc.SampleDesc.Quality = 0;
            desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            desc.Flags = dx12_utils::to_dx12_resource_flags(usage);

            D3D12_CLEAR_VALUE* clear_value_ptr = nullptr;
            D3D12_CLEAR_VALUE clear_value = {};
            if (static_cast<int>(usage) & static_cast<int>(texture_usage::color_attachment)) {
                clear_value.Format = desc.Format;
                clear_value.Color[0] = 0.0f;
                clear_value.Color[1] = 0.0f;
                clear_value.Color[2] = 0.0f;
                clear_value.Color[3] = 1.0f;
                clear_value_ptr = &clear_value;
            } else if (static_cast<int>(usage) & static_cast<int>(texture_usage::depth_stencil_attachment)) {
                clear_value.Format = desc.Format;
                clear_value.DepthStencil.Depth = 1.0f;
                clear_value.DepthStencil.Stencil = 0;
                clear_value_ptr = &clear_value;
            }

            HRESULT hr = device->CreateCommittedResource(
                &heap_props,
                D3D12_HEAP_FLAG_NONE,
                &desc,
                D3D12_RESOURCE_STATE_COMMON,
                clear_value_ptr,
                IID_PPV_ARGS(&m_resource)
            );

            dx12_utils::check_hresult(hr, "创建纹理资源");

            if (static_cast<int>(usage) & static_cast<int>(texture_usage::color_attachment)) {
                create_rtv(device);
            }
            if (static_cast<int>(usage) & static_cast<int>(texture_usage::depth_stencil_attachment)) {
                create_dsv(device);
            }
        }

        ~dx12_texture() override {
            print(MES::_log, "<DX12_Texture> 销毁纹理");
        }

        texture_type get_type() const override {
            return m_type;
        }

        texture_format get_format() const override {
            return m_format;
        }

        extents3d get_extents() const override {
            return m_extents;
        }

        uint32_t get_mip_levels() const override {
            return m_mip_levels;
        }

        uint32_t get_array_layers() const override {
            return m_array_layers;
        }

        ID3D12Resource* get_resource() const {
            return m_resource.Get();
        }

        // ===== 资源状态跟踪（UI 出图链路：COMMON ↔ SHADER_RESOURCE）=====
        D3D12_RESOURCE_STATES get_state() const { return m_state; }
        void set_state(D3D12_RESOURCE_STATES state) { m_state = state; }

        // ===== SRV（懒创建：单个描述符的 shader-visible CBV_SRV_UAV 堆）=====
        void ensure_srv() {
            if (m_srv_ready || !m_device || !m_resource) return;

            D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {};
            heap_desc.NumDescriptors = 1;
            heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            heap_desc.NodeMask = 0;

            HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_srv_heap));
            if (FAILED(hr)) {
                print(MES::_err, "<DX12_Texture> ensure_srv: 创建描述符堆失败");
                return;
            }

            D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc = {};
            srv_desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv_desc.Format = dx12_utils::to_dxgi_format(m_format);
            srv_desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srv_desc.Texture2D.MipLevels = m_mip_levels;

            m_device->CreateShaderResourceView(m_resource.Get(), &srv_desc,
                m_srv_heap->GetCPUDescriptorHandleForHeapStart());
            m_srv_ready = true;
        }

        // 获取 SRV 的 GPU 描述符句柄（供根签名描述符表绑定）
        D3D12_GPU_DESCRIPTOR_HANDLE get_srv_gpu_handle() {
            ensure_srv();
            if (m_srv_ready) {
                return m_srv_heap->GetGPUDescriptorHandleForHeapStart();
            }
            return {};
        }

        // 获取 SRV 的 CPU 描述符句柄（供 CopyDescriptorsSimple 拷进共享表堆）
        // 未建好返回空句柄（ptr == 0），调用方据此跳过该槽位
        D3D12_CPU_DESCRIPTOR_HANDLE get_srv_cpu_handle() {
            ensure_srv();
            if (m_srv_ready) {
                return m_srv_heap->GetCPUDescriptorHandleForHeapStart();
            }
            return D3D12_CPU_DESCRIPTOR_HANDLE{};
        }

        ID3D12DescriptorHeap* get_srv_heap() {
            ensure_srv();
            return m_srv_ready ? m_srv_heap.Get() : nullptr;
        }

        // 上传 RGBA8 纹理数据（里程碑A：UI 字形/白纹理路径）。
        // 流程：UPLOAD 线性 buffer 逐行按 256B 对齐填充 → DIRECT 队列
        // COMMON→COPY_DEST → CopyTextureRegion(PlacedFootprint) → COPY_DEST→COMMON
        // → ExecuteCommandLists → wait_for_gpu。每次调用独立同步（正确性优先）。
        void upload_data(const void* data, uint32_t mip_level = 0) override {
            if (!data) return;
            if (mip_level != 0) {
                print(MES::_war, "<DX12_Texture> upload_data: 暂不支持 mip_level>0");
                return;
            }
            if (!m_context || !m_device || !m_resource) {
                print(MES::_war, "<DX12_Texture> upload_data: 缺少上下文/设备/资源，跳过上传");
                return;
            }

            const UINT width = static_cast<UINT>(m_extents.width);
            const UINT height = static_cast<UINT>(m_extents.height);
            const UINT64 row_pitch = (static_cast<UINT64>(width) * 4 + 255) & ~255ull;  // D3D12 要求 256B 行对齐
            const UINT64 buf_size = row_pitch * height;

            // 1. UPLOAD 线性 buffer + 逐行填充
            ComPtr<ID3D12Resource> upload_buf;
            D3D12_HEAP_PROPERTIES heap_props = {};
            heap_props.Type = D3D12_HEAP_TYPE_UPLOAD;
            heap_props.CreationNodeMask = 1;
            heap_props.VisibleNodeMask = 1;

            D3D12_RESOURCE_DESC buf_desc = {};
            buf_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            buf_desc.Alignment = 0;
            buf_desc.Width = buf_size;
            buf_desc.Height = 1;
            buf_desc.DepthOrArraySize = 1;
            buf_desc.MipLevels = 1;
            buf_desc.Format = DXGI_FORMAT_UNKNOWN;
            buf_desc.SampleDesc.Count = 1;
            buf_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

            HRESULT hr = m_device->CreateCommittedResource(
                &heap_props, D3D12_HEAP_FLAG_NONE, &buf_desc,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload_buf));
            if (FAILED(hr)) {
                print(MES::_err, "<DX12_Texture> upload_data: 创建上传缓冲区失败");
                return;
            }

            {
                void* mapped = nullptr;
                D3D12_RANGE read_range = { 0, 0 };
                hr = upload_buf->Map(0, &read_range, &mapped);
                if (FAILED(hr) || !mapped) {
                    print(MES::_err, "<DX12_Texture> upload_data: 映射上传缓冲区失败");
                    return;
                }
                const uint8_t* src = static_cast<const uint8_t*>(data);
                uint8_t* dst = static_cast<uint8_t*>(mapped);
                const UINT64 src_pitch = static_cast<UINT64>(width) * 4;
                for (UINT y = 0; y < height; ++y) {
                    std::memcpy(dst + y * row_pitch, src + y * src_pitch, src_pitch);
                }
                D3D12_RANGE empty_range = { 0, 0 };
                upload_buf->Unmap(0, &empty_range);
            }

            // 2. 临时命令列表执行拷贝 + 状态屏障
            ComPtr<ID3D12CommandAllocator> allocator;
            ComPtr<ID3D12GraphicsCommandList> cmd_list;
            hr = m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator));
            if (FAILED(hr)) { print(MES::_err, "<DX12_Texture> upload_data: 创建命令分配器失败"); return; }
            hr = m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&cmd_list));
            if (FAILED(hr)) { print(MES::_err, "<DX12_Texture> upload_data: 创建命令列表失败"); return; }

            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = m_resource.Get();
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            barrier.Transition.StateBefore = m_state;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
            cmd_list->ResourceBarrier(1, &barrier);

            D3D12_TEXTURE_COPY_LOCATION dst_loc = {};
            dst_loc.pResource = m_resource.Get();
            dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            dst_loc.SubresourceIndex = 0;

            D3D12_TEXTURE_COPY_LOCATION src_loc = {};
            src_loc.pResource = upload_buf.Get();
            src_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            src_loc.PlacedFootprint.Offset = 0;
            src_loc.PlacedFootprint.Footprint.Format = dx12_utils::to_dxgi_format(m_format);
            src_loc.PlacedFootprint.Footprint.Width = width;
            src_loc.PlacedFootprint.Footprint.Height = height;
            src_loc.PlacedFootprint.Footprint.Depth = 1;
            src_loc.PlacedFootprint.Footprint.RowPitch = static_cast<UINT>(row_pitch);

            cmd_list->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr);

            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
            cmd_list->ResourceBarrier(1, &barrier);

            cmd_list->Close();
            ID3D12CommandList* lists[] = { cmd_list.Get() };
            m_context->get_command_queue()->ExecuteCommandLists(1, lists);
            if (!m_context->wait_for_gpu()) {
                print(MES::_err, "<DX12_Texture> upload_data: 等待 GPU 完成上传失败");
                return;
            }
            m_state = D3D12_RESOURCE_STATE_COMMON;  // 上传后回到 COMMON
        }

        // 获取原生句柄（返回 ID3D12Resource*）
        void* get_native_handle() const override {
            return m_resource.Get();
        }

        // readback: DX12 纹理读回需要 staging 缓冲区，此处返回 false
        // 调用方应使用 dx12_texture_staging 进行读回操作
        bool readback_pixels(
            void* /*dst*/, texture_format /*fmt*/,
            uint32_t /*x*/, uint32_t /*y*/,
            uint32_t /*w*/, uint32_t /*h*/,
            [[maybe_unused]] uint32_t /*mip_level*/ = 0
        ) override {
            print(MES::_war, "<DX12_Texture> readback_pixels: 请使用 dx12_texture_staging 进行读回");
            return false;
        }

        D3D12_CPU_DESCRIPTOR_HANDLE get_rtv_handle() const {
            if (m_rtv_heap) {
                return m_rtv_heap->GetCPUDescriptorHandleForHeapStart();
            }
            return {};
        }

        D3D12_CPU_DESCRIPTOR_HANDLE get_dsv_handle() const {
            if (m_dsv_heap) {
                return m_dsv_heap->GetCPUDescriptorHandleForHeapStart();
            }
            return {};
        }

        bool has_rtv() const { return m_rtv_heap != nullptr; }
        bool has_dsv() const { return m_dsv_heap != nullptr; }

    private:
        void create_rtv(ID3D12Device* device) {
            D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {};
            heap_desc.NumDescriptors = 1;
            heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;

            HRESULT hr = device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_rtv_heap));
            if (SUCCEEDED(hr)) {
                device->CreateRenderTargetView(m_resource.Get(), nullptr, 
                    m_rtv_heap->GetCPUDescriptorHandleForHeapStart());
            }
        }

        void create_dsv(ID3D12Device* device) {
            D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {};
            heap_desc.NumDescriptors = 1;
            heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
            heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;

            HRESULT hr = device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_dsv_heap));
            if (SUCCEEDED(hr)) {
                device->CreateDepthStencilView(m_resource.Get(), nullptr, 
                    m_dsv_heap->GetCPUDescriptorHandleForHeapStart());
            }
        }

        texture_type m_type;
        texture_format m_format;
        extents3d m_extents;
        uint32_t m_mip_levels;
        uint32_t m_array_layers;
        texture_usage m_usage;
        ID3D12Device* m_device;
        dx12_context* m_context = nullptr;   // 上传纹理数据所需命令队列（可为空 ⇒ upload_data 跳过）
        ComPtr<ID3D12Resource> m_resource;
        ComPtr<ID3D12DescriptorHeap> m_rtv_heap;
        ComPtr<ID3D12DescriptorHeap> m_dsv_heap;
        ComPtr<ID3D12DescriptorHeap> m_srv_heap;   // 懒创建的 shader-visible SRV 堆（1 描述符）
        bool m_srv_ready = false;
        D3D12_RESOURCE_STATES m_state = D3D12_RESOURCE_STATE_COMMON;  // 当前资源状态跟踪
    };

    class dx12_framebuffer : public framebuffer {
    public:
        dx12_framebuffer([[maybe_unused]] render_pass* render_pass, extents2d extents,
                         const framebuffer_create_info& create_info = framebuffer_create_info())
            : m_extents(extents) {
            for (const auto& att : create_info.color_attachments) {
                m_color_attachments.push_back(dynamic_cast<dx12_texture*>(att.tex));
            }
            m_depth_attachment = dynamic_cast<dx12_texture*>(create_info.depth_stencil_attachment.tex);
            print(MES::_log, "<DX12_Framebuffer> 创建帧缓冲区: 大小=" +
                            std::to_string(extents.width) + "x" + std::to_string(extents.height) +
                            " 附件=" + std::to_string(m_color_attachments.size()));
        }

        ~dx12_framebuffer() override {
            print(MES::_log, "<DX12_Framebuffer> 销毁帧缓冲区");
        }

        extents2d get_extents() const override {
            return m_extents;
        }

        bool has_attachments() const { return !m_color_attachments.empty() || m_depth_attachment != nullptr; }

        size_t color_attachment_count() const { return m_color_attachments.size(); }

        D3D12_CPU_DESCRIPTOR_HANDLE get_rtv_handle(size_t index = 0) const {
            if (index < m_color_attachments.size() && m_color_attachments[index] &&
                m_color_attachments[index]->has_rtv()) {
                return m_color_attachments[index]->get_rtv_handle();
            }
            return D3D12_CPU_DESCRIPTOR_HANDLE{};
        }

        bool has_dsv() const { return m_depth_attachment && m_depth_attachment->has_dsv(); }

        D3D12_CPU_DESCRIPTOR_HANDLE get_dsv_handle() const {
            return has_dsv() ? m_depth_attachment->get_dsv_handle() : D3D12_CPU_DESCRIPTOR_HANDLE{};
        }

    private:
        extents2d m_extents;
        std::vector<dx12_texture*> m_color_attachments;
        dx12_texture* m_depth_attachment = nullptr;
    };

    class dx12_sampler : public sampler {
    public:
        dx12_sampler(ID3D12Device* /*device*/, filter_mode mag_filter, filter_mode min_filter,
                     address_mode address_u, address_mode address_v, address_mode address_w,
                     compare_op compare_op)
            : m_mag_filter(mag_filter), m_min_filter(min_filter),
              m_address_u(address_u), m_address_v(address_v), m_address_w(address_w),
              m_compare_op(compare_op) {
            
            print(MES::_log, "<DX12_Sampler> 创建采样器");

            m_desc.Filter = dx12_utils::to_dx12_filter(mag_filter, min_filter, compare_op != compare_op::never);
            m_desc.AddressU = dx12_utils::to_dx12_address_mode(address_u);
            m_desc.AddressV = dx12_utils::to_dx12_address_mode(address_v);
            m_desc.AddressW = dx12_utils::to_dx12_address_mode(address_w);
            m_desc.MipLODBias = 0.0f;
            m_desc.MaxAnisotropy = 16;
            m_desc.ComparisonFunc = dx12_utils::to_dx12_compare_op(compare_op);
            m_desc.BorderColor[0] = 0.0f;
            m_desc.BorderColor[1] = 0.0f;
            m_desc.BorderColor[2] = 0.0f;
            m_desc.BorderColor[3] = 0.0f;
            m_desc.MinLOD = 0.0f;
            m_desc.MaxLOD = D3D12_FLOAT32_MAX;
        }

        ~dx12_sampler() override {
            print(MES::_log, "<DX12_Sampler> 销毁采样器");
        }

        const D3D12_SAMPLER_DESC& get_desc() const {
            return m_desc;
        }

    private:
        filter_mode m_mag_filter;
        filter_mode m_min_filter;
        address_mode m_address_u;
        address_mode m_address_v;
        address_mode m_address_w;
        compare_op m_compare_op;
        D3D12_SAMPLER_DESC m_desc = {};
    };

}
}
