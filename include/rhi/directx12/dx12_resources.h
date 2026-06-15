#pragma once

#include "../resources.h"
#include "../types.h"
#include "dx12_utils.h"
#include "../../message/print.hpp"
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <memory>
#include <vector>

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
                     uint32_t mip_levels, uint32_t array_layers, texture_usage usage)
            : m_type(type), m_format(format), m_extents(extents),
              m_mip_levels(mip_levels), m_array_layers(array_layers), m_usage(usage),
              m_device(device), m_rtv_heap(nullptr), m_dsv_heap(nullptr) {
            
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

        // 上传纹理数据（DX12: 需要有效的命令队列才能完成纹理上传）
        void upload_data(const void* /*data*/, uint32_t /*mip_level*/) override {
            print(MES::_war, "<DX12_Texture> upload_data: 需要有效的命令队列来完成纹理上传");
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
        ComPtr<ID3D12Resource> m_resource;
        ComPtr<ID3D12DescriptorHeap> m_rtv_heap;
        ComPtr<ID3D12DescriptorHeap> m_dsv_heap;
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
