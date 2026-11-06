# dx12_resources

> 模块文件：`include/rhi/directx12/dx12_resources.h`（声明） / 无独立 `.cpp`
> 职责：定义 dx12_buffer、dx12_texture、dx12_sampler 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/directx12/dx12_resources.h` 的职责是：定义 dx12_buffer、dx12_texture、dx12_sampler 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `dx12_buffer` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `dx12_texture` | readback: DX12 缓冲区读回（需要资源位于 CPU 可访问堆） | 具体后端或调用方按接口使用 |
| `dx12_sampler` | 当前资源状态跟踪 | 具体后端或调用方按接口使用 |

设计要点：

- `dx12_texture`：readback: DX12 缓冲区读回（需要资源位于 CPU 可访问堆）
- `dx12_sampler`：当前资源状态跟踪

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/directx12/dx12_resources.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../resources.h` | 由源码声明引入 |
| `#include` | `../types.h` | 由源码声明引入 |
| `#include` | `dx12_utils.h` | 由源码声明引入 |
| `#include` | `dx12_context.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `d3d12.h` | 由源码声明引入 |
| `#include` | `dxgi1_6.h` | 由源码声明引入 |
| `#include` | `wrl/client.h` | 由源码声明引入 |
| `#include` | `cstring` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class dx12_buffer`

无公开字段。

### `class dx12_texture`

readback: DX12 缓冲区读回（需要资源位于 CPU 可访问堆）

无公开字段。

### `class dx12_sampler`

当前资源状态跟踪

无公开字段。

## 4. API 参考

### `dx12_buffer`

继承关系：`public buffer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~dx12_buffer() override` | 无 | `析构` | 未提供说明 |
| `size_t get_size() const override` | 无 | `size_t` | 未提供说明 |
| `public: dx12_buffer(ID3D12Device* device, size_t size, buffer_type type, buffer_usage usage, memory_property properties) : m_size(size), m_type(type), m_usage(usage), m_properties(properties), m_mapped_data(nullptr) { print(MES::_log, "<DX12_Buffer> 创建缓冲区: 大小=" + std::to_string(size)); D3D12_HEAP_PROPERTIES heap_props = {}; heap_props.Type = dx12_utils::to_dx12_heap_type(properties); heap_props.CreationNodeMask = 1; heap_props.VisibleNodeMask = 1; D3D12_RESOURCE_DESC desc = {}; desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; desc.Alignment = 0; desc.Width = size; desc.Height = 1; desc.DepthOrArraySize = 1; desc.MipLevels = 1; desc.Format = DXGI_FORMAT_UNKNOWN; desc.SampleDesc.Count = 1; desc.SampleDesc.Quality = 0; desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; desc.Flags = D3D12_RESOURCE_FLAG_NONE; if (type == buffer_type::storage && heap_props.Type != D3D12_HEAP_TYPE_UPLOAD) { desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS; } D3D12_RESOURCE_STATES initial_state = D3D12_RESOURCE_STATE_COMMON; if (heap_props.Type == D3D12_HEAP_TYPE_UPLOAD) { initial_state = D3D12_RESOURCE_STATE_GENERIC_READ; } HRESULT hr = device->CreateCommittedResource( &heap_props, D3D12_HEAP_FLAG_NONE, &desc, initial_state, nullptr, IID_PPV_ARGS(&m_resource) ); dx12_utils::check_hresult(hr, "创建缓冲区资源"); }` | device: ID3D12Device*, size: size_t, type: buffer_type, usage: buffer_usage, _log: memory_property properties) : m_size(size), m_type(type), m_usage(usage), m_properties(properties), m_mapped_data(nullptr) { print(MES::, hr: "<DX12_Buffer> 创建缓冲区: 大小=" + std::to_string(size)); D3D12_HEAP_PROPERTIES heap_props = {}; heap_props.Type = dx12_utils::to_dx12_heap_type(properties); heap_props.CreationNodeMask = 1; heap_props.VisibleNodeMask = 1; D3D12_RESOURCE_DESC desc = {}; desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; desc.Alignment = 0; desc.Width = size; desc.Height = 1; desc.DepthOrArraySize = 1; desc.MipLevels = 1; desc.Format = DXGI_FORMAT_UNKNOWN; desc.SampleDesc.Count = 1; desc.SampleDesc.Quality = 0; desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; desc.Flags = D3D12_RESOURCE_FLAG_NONE; if (type == buffer_type::storage && heap_props.Type != D3D12_HEAP_TYPE_UPLOAD) { desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS; } D3D12_RESOURCE_STATES initial_state = D3D12_RESOURCE_STATE_COMMON; if (heap_props.Type == D3D12_HEAP_TYPE_UPLOAD) { initial_state = D3D12_RESOURCE_STATE_GENERIC_READ; } HRESULT = device->CreateCommittedResource( &heap_props, D3D12_HEAP_FLAG_NONE, &desc, initial_state, nullptr, IID_PPV_ARGS(&m_resource) ); dx12_utils::check_hresult(hr, "创建缓冲区资源" | `public:` | 未提供说明 |
| `print(MES::_log, "<DX12_Buffer> 创建缓冲区: 大小=" + std::to_string(size))` | _log: MES::, "<DX12_Buffer> 创建缓冲区: 大小: "<DX12_Buffer> 创建缓冲区: 大小 = " + std::to_string(size) | `构造` | 未提供说明 |
| `heap_props.Type = dx12_utils::to_dx12_heap_type(properties)` | properties: properties | `heap_props.Type =` | 未提供说明 |
| `HRESULT hr = device->CreateCommittedResource( &heap_props, D3D12_HEAP_FLAG_NONE, &desc, initial_state, nullptr, IID_PPV_ARGS(&m_resource) )` | heap_props: &, D3D12_HEAP_FLAG_NONE: D3D12_HEAP_FLAG_NONE, desc: &, initial_state: initial_state, nullptr: nullptr, IID_PPV_ARGS(&m_resource): IID_PPV_ARGS(&m_resource) | `HRESULT hr = device->` | 未提供说明 |
| `dx12_utils::check_hresult(hr, "创建缓冲区资源")` | hr: hr, "创建缓冲区资源": "创建缓冲区资源" | `构造` | 未提供说明 |
| `unmap()` | 无 | `构造` | 未提供说明 |
| `print(MES::_log, "<DX12_Buffer> 销毁缓冲区")` | _log: MES::, "<DX12_Buffer> 销毁缓冲区": "<DX12_Buffer> 销毁缓冲区" | `构造` | 未提供说明 |
| `void* map() override { if (m_mapped_data) { return m_mapped_data; } if (m_resource) { D3D12_RANGE range = { 0, m_size }; HRESULT hr = m_resource->Map(0, &range, &m_mapped_data); if (FAILED(hr)) { throw rhi_error("映射DX12缓冲区失败"); } } return m_mapped_data; }` | hr: ) override { if (m_mapped_data) { return m_mapped_data; } if (m_resource) { D3D12_RANGE range = { 0, m_size }; HRESULT = m_resource->Map(0, &range, &m_mapped_data); if (FAILED(hr)) { throw rhi_error("映射DX12缓冲区失败" | `void*` | 未提供说明 |
| `HRESULT hr = m_resource->Map(0, &range, &m_mapped_data)` | 0: 0, range: &, m_mapped_data: & | `HRESULT hr = m_resource->` | 未提供说明 |
| `throw rhi_error("映射DX12缓冲区失败")` | "映射DX12缓冲区失败": "映射DX12缓冲区失败" | `throw` | 未提供说明 |
| `void unmap() override { if (!m_mapped_data) { return; } if (m_resource) { D3D12_RANGE range = { 0, 0 }; m_resource->Unmap(0, &range); } m_mapped_data = nullptr; }` | range: ) override { if (!m_mapped_data) { return; } if (m_resource) { D3D12_RANGE = { 0, 0 }; m_resource->Unmap(0, &range | `void` | 未提供说明 |
| `m_resource->Unmap(0, &range)` | 0: 0, range: & | `m_resource->` | 未提供说明 |
| `buffer_type get_type() const override { return m_type; }` | 无 | `buffer_type` | 未提供说明 |
| `ID3D12Resource* get_resource() const { return m_resource.Get(); }` | ) const { return m_resource.Get(: ) const { return m_resource.Get( | `ID3D12Resource*` | 未提供说明 |
| `return m_resource.Get()` | 无 | `return m_resource.` | 未提供说明 |
| `D3D12_GPU_VIRTUAL_ADDRESS get_gpu_address() const { return m_resource ? m_resource->GetGPUVirtualAddress() : 0; }` | ) const { return m_resource ? m_resource->GetGPUVirtualAddress(: ) const { return m_resource ? m_resource->GetGPUVirtualAddress( | `D3D12_GPU_VIRTUAL_ADDRESS` | 未提供说明 |
| `bool readback_data(void* dst, size_t size, size_t offset = 0) override { if (!dst \|\| size == 0) return false; if (offset + size > m_size) return false; if (!m_resource) return false; D3D12_HEAP_PROPERTIES heap_props = {}; m_resource->GetHeapProperties(&heap_props, nullptr); if (heap_props.Type != D3D12_HEAP_TYPE_READBACK && heap_props.Type != D3D12_HEAP_TYPE_UPLOAD) { print(MES::_war, "<DX12_Buffer> readback_data: 缓冲区不在 CPU 可访问堆上"); return false; } D3D12_RANGE range = { offset, offset + size }; void* mapped = nullptr; HRESULT hr = m_resource->Map(0, &range, &mapped); if (FAILED(hr) \|\| !mapped) return false; memcpy(dst, static_cast<uint8_t*>(mapped) + offset, size); D3D12_RANGE empty_range = { 0, 0 }; m_resource->Unmap(0, &empty_range); return true; }` | dst: void*, size: size_t, empty_range: size_t offset = 0) override { if (!dst \|\| size == 0) return false; if (offset + size > m_size) return false; if (!m_resource) return false; D3D12_HEAP_PROPERTIES heap_props = {}; m_resource->GetHeapProperties(&heap_props, nullptr); if (heap_props.Type != D3D12_HEAP_TYPE_READBACK && heap_props.Type != D3D12_HEAP_TYPE_UPLOAD) { print(MES::_war, "<DX12_Buffer> readback_data: 缓冲区不在 CPU 可访问堆上"); return false; } D3D12_RANGE range = { offset, offset + size }; void* mapped = nullptr; HRESULT hr = m_resource->Map(0, &range, &mapped); if (FAILED(hr) \|\| !mapped) return false; memcpy(dst, static_cast<uint8_t*>(mapped) + offset, size); D3D12_RANGE = { 0, 0 }; m_resource->Unmap(0, &empty_range | `bool` | readback: DX12 缓冲区读回（需要资源位于 CPU 可访问堆） |
| `m_resource->GetHeapProperties(&heap_props, nullptr)` | heap_props: &, nullptr: nullptr | `m_resource->` | 未提供说明 |
| `print(MES::_war, "<DX12_Buffer> readback_data: 缓冲区不在 CPU 可访问堆上")` | _war: MES::, "<DX12_Buffer> readback_data: 缓冲区不在 CPU 可访问堆上": "<DX12_Buffer> readback_data: 缓冲区不在 CPU 可访问堆上" | `构造` | 未提供说明 |
| `memcpy(dst, static_cast<uint8_t*>(mapped) + offset, size)` | dst: dst, offset: static_cast<uint8_t*>(mapped) +, size: size | `构造` | 未提供说明 |

### `dx12_texture`

继承关系：`public texture`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~dx12_texture() override` | 无 | `析构` | 未提供说明 |
| `public: dx12_texture(ID3D12Device* device, texture_type type, texture_format format, extents3d extents, uint32_t mip_levels, uint32_t array_layers, texture_usage usage, dx12_context* ctx = nullptr) : m_type(type), m_format(format), m_extents(extents), m_mip_levels(mip_levels), m_array_layers(array_layers), m_usage(usage), m_device(device), m_context(ctx), m_rtv_heap(nullptr), m_dsv_heap(nullptr) { print(MES::_log, "<DX12_Texture> 创建纹理: 大小=" + std::to_string(extents.width) + "x" + std::to_string(extents.height)); D3D12_HEAP_PROPERTIES heap_props = {}; heap_props.Type = D3D12_HEAP_TYPE_DEFAULT; heap_props.CreationNodeMask = 1; heap_props.VisibleNodeMask = 1; D3D12_RESOURCE_DESC desc = {}; desc.Dimension = dx12_utils::to_dxgi_dimension(type); desc.Alignment = 0; desc.Width = extents.width; desc.Height = extents.height; desc.DepthOrArraySize = static_cast<UINT16>(type == texture_type::texture_3d ? extents.depth : array_layers); desc.MipLevels = static_cast<UINT16>(mip_levels); desc.Format = dx12_utils::to_dxgi_format(format); desc.SampleDesc.Count = 1; desc.SampleDesc.Quality = 0; desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN; desc.Flags = dx12_utils::to_dx12_resource_flags(usage); D3D12_CLEAR_VALUE* clear_value_ptr = nullptr; D3D12_CLEAR_VALUE clear_value = {}; if (static_cast<int>(usage) & static_cast<int>(texture_usage::color_attachment)) { clear_value.Format = desc.Format; clear_value.Color[0] = 0.0f; clear_value.Color[1] = 0.0f; clear_value.Color[2] = 0.0f; clear_value.Color[3] = 1.0f; clear_value_ptr = &clear_value; } else if (static_cast<int>(usage) & static_cast<int>(texture_usage::depth_stencil_attachment)) { clear_value.Format = desc.Format; clear_value.DepthStencil.Depth = 1.0f; clear_value.DepthStencil.Stencil = 0; clear_value_ptr = &clear_value; } HRESULT hr = device->CreateCommittedResource( &heap_props, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, clear_value_ptr, IID_PPV_ARGS(&m_resource) ); dx12_utils::check_hresult(hr, "创建纹理资源"); if (static_cast<int>(usage) & static_cast<int>(texture_usage::color_attachment)) { create_rtv(device); } if (static_cast<int>(usage) & static_cast<int>(texture_usage::depth_stencil_attachment)) { create_dsv(device); } }` | device: ID3D12Device*, type: texture_type, format: texture_format, extents: extents3d, mip_levels: uint32_t, array_layers: uint32_t, usage: texture_usage, ctx: dx12_context* = nullptr) : m_type(type), m_format(format), m_extents(extents), m_mip_levels(mip_levels), m_array_layers(array_layers), m_usage(usage), m_device(device), m_context(ctx), m_rtv_heap(nullptr), m_dsv_heap(nullptr) { print(MES::_log, hr: "<DX12_Texture> 创建纹理: 大小=" + std::to_string(extents.width) + "x" + std::to_string(extents.height)); D3D12_HEAP_PROPERTIES heap_props = {}; heap_props.Type = D3D12_HEAP_TYPE_DEFAULT; heap_props.CreationNodeMask = 1; heap_props.VisibleNodeMask = 1; D3D12_RESOURCE_DESC desc = {}; desc.Dimension = dx12_utils::to_dxgi_dimension(type); desc.Alignment = 0; desc.Width = extents.width; desc.Height = extents.height; desc.DepthOrArraySize = static_cast<UINT16>(type == texture_type::texture_3d ? extents.depth : array_layers); desc.MipLevels = static_cast<UINT16>(mip_levels); desc.Format = dx12_utils::to_dxgi_format(format); desc.SampleDesc.Count = 1; desc.SampleDesc.Quality = 0; desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN; desc.Flags = dx12_utils::to_dx12_resource_flags(usage); D3D12_CLEAR_VALUE* clear_value_ptr = nullptr; D3D12_CLEAR_VALUE clear_value = {}; if (static_cast<int>(usage) & static_cast<int>(texture_usage::color_attachment)) { clear_value.Format = desc.Format; clear_value.Color[0] = 0.0f; clear_value.Color[1] = 0.0f; clear_value.Color[2] = 0.0f; clear_value.Color[3] = 1.0f; clear_value_ptr = &clear_value; } else if (static_cast<int>(usage) & static_cast<int>(texture_usage::depth_stencil_attachment)) { clear_value.Format = desc.Format; clear_value.DepthStencil.Depth = 1.0f; clear_value.DepthStencil.Stencil = 0; clear_value_ptr = &clear_value; } HRESULT = device->CreateCommittedResource( &heap_props, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, clear_value_ptr, IID_PPV_ARGS(&m_resource) ); dx12_utils::check_hresult(hr, "创建纹理资源"); if (static_cast<int>(usage) & static_cast<int>(texture_usage::color_attachment)) { create_rtv(device); } if (static_cast<int>(usage) & static_cast<int>(texture_usage::depth_stencil_attachment)) { create_dsv(device | `public:` | 未提供说明 |
| `print(MES::_log, "<DX12_Texture> 创建纹理: 大小=" + std::to_string(extents.width) + "x" + std::to_string(extents.height))` | _log: MES::, "<DX12_Texture> 创建纹理: 大小: "<DX12_Texture> 创建纹理: 大小 = " + std::to_string(extents.width) + "x" + std::to_string(extents.height) | `构造` | 未提供说明 |
| `desc.Dimension = dx12_utils::to_dxgi_dimension(type)` | type: type | `desc.Dimension =` | 未提供说明 |
| `desc.Format = dx12_utils::to_dxgi_format(format)` | format: format | `desc.Format =` | 未提供说明 |
| `desc.Flags = dx12_utils::to_dx12_resource_flags(usage)` | usage: usage | `desc.Flags =` | 未提供说明 |
| `HRESULT hr = device->CreateCommittedResource( &heap_props, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, clear_value_ptr, IID_PPV_ARGS(&m_resource) )` | heap_props: &, D3D12_HEAP_FLAG_NONE: D3D12_HEAP_FLAG_NONE, desc: &, D3D12_RESOURCE_STATE_COMMON: D3D12_RESOURCE_STATE_COMMON, clear_value_ptr: clear_value_ptr, IID_PPV_ARGS(&m_resource): IID_PPV_ARGS(&m_resource) | `HRESULT hr = device->` | 未提供说明 |
| `dx12_utils::check_hresult(hr, "创建纹理资源")` | hr: hr, "创建纹理资源": "创建纹理资源" | `构造` | 未提供说明 |
| `create_rtv(device)` | device: device | `构造` | 未提供说明 |
| `create_dsv(device)` | device: device | `构造` | 未提供说明 |
| `print(MES::_log, "<DX12_Texture> 销毁纹理")` | _log: MES::, "<DX12_Texture> 销毁纹理": "<DX12_Texture> 销毁纹理" | `构造` | 未提供说明 |
| `texture_type get_type() const override { return m_type; }` | 无 | `texture_type` | 未提供说明 |
| `texture_format get_format() const override { return m_format; }` | 无 | `texture_format` | 未提供说明 |
| `extents3d get_extents() const override { return m_extents; }` | 无 | `extents3d` | 未提供说明 |
| `uint32_t get_mip_levels() const override { return m_mip_levels; }` | 无 | `uint32_t` | 未提供说明 |
| `uint32_t get_array_layers() const override { return m_array_layers; }` | 无 | `uint32_t` | 未提供说明 |
| `ID3D12Resource* get_resource() const { return m_resource.Get(); }` | ) const { return m_resource.Get(: ) const { return m_resource.Get( | `ID3D12Resource*` | 未提供说明 |
| `return m_resource.Get()` | 无 | `return m_resource.` | 未提供说明 |
| `D3D12_RESOURCE_STATES get_state() const { return m_state; }` | 无 | `D3D12_RESOURCE_STATES` | ===== 资源状态跟踪（UI 出图链路：COMMON ↔ SHADER_RESOURCE）===== |
| `void set_state(D3D12_RESOURCE_STATES state) { m_state = state; }` | state: D3D12_RESOURCE_STATES | `void` | 未提供说明 |
| `void ensure_srv() { if (m_srv_ready \|\| !m_device \|\| !m_resource) return; D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {}; heap_desc.NumDescriptors = 1; heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE; heap_desc.NodeMask = 0; HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_srv_heap)); if (FAILED(hr)) { print(MES::_err, "<DX12_Texture> ensure_srv: 创建描述符堆失败"); return; } D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc = {}; srv_desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; srv_desc.Format = dx12_utils::to_dxgi_format(m_format); srv_desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; srv_desc.Texture2D.MipLevels = m_mip_levels; m_device->CreateShaderResourceView(m_resource.Get(), &srv_desc, m_srv_heap->GetCPUDescriptorHandleForHeapStart()); m_srv_ready = true; }` | MipLevels: ) { if (m_srv_ready \|\| !m_device \|\| !m_resource) return; D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {}; heap_desc.NumDescriptors = 1; heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE; heap_desc.NodeMask = 0; HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_srv_heap)); if (FAILED(hr)) { print(MES::_err, "<DX12_Texture> ensure_srv: 创建描述符堆失败"); return; } D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc = {}; srv_desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; srv_desc.Format = dx12_utils::to_dxgi_format(m_format); srv_desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; srv_desc.Texture2D. = m_mip_levels; m_device->CreateShaderResourceView(m_resource.Get(), &srv_desc, m_srv_heap->GetCPUDescriptorHandleForHeapStart() | `void` | ===== SRV（懒创建：单个描述符的 shader-visible CBV_SRV_UAV 堆）===== |
| `HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_srv_heap))` | heap_desc: &, IID_PPV_ARGS(&m_srv_heap): IID_PPV_ARGS(&m_srv_heap) | `HRESULT hr = m_device->` | 未提供说明 |
| `print(MES::_err, "<DX12_Texture> ensure_srv: 创建描述符堆失败")` | _err: MES::, "<DX12_Texture> ensure_srv: 创建描述符堆失败": "<DX12_Texture> ensure_srv: 创建描述符堆失败" | `构造` | 未提供说明 |
| `srv_desc.Format = dx12_utils::to_dxgi_format(m_format)` | m_format: m_format | `srv_desc.Format =` | 未提供说明 |
| `m_device->CreateShaderResourceView(m_resource.Get(), &srv_desc, m_srv_heap->GetCPUDescriptorHandleForHeapStart())` | m_resource.Get(): m_resource.Get(), srv_desc: &, m_srv_heap->GetCPUDescriptorHandleForHeapStart(): m_srv_heap->GetCPUDescriptorHandleForHeapStart() | `m_device->` | 未提供说明 |
| `D3D12_GPU_DESCRIPTOR_HANDLE get_srv_gpu_handle() { ensure_srv(); if (m_srv_ready) { return m_srv_heap->GetGPUDescriptorHandleForHeapStart(); } return {}; }` | ) { ensure_srv(); if (m_srv_ready) { return m_srv_heap->GetGPUDescriptorHandleForHeapStart(: ) { ensure_srv(); if (m_srv_ready) { return m_srv_heap->GetGPUDescriptorHandleForHeapStart( | `D3D12_GPU_DESCRIPTOR_HANDLE` | 获取 SRV 的 GPU 描述符句柄（供根签名描述符表绑定） |
| `ensure_srv()` | 无 | `构造` | 未提供说明 |
| `return m_srv_heap->GetGPUDescriptorHandleForHeapStart()` | 无 | `return m_srv_heap->` | 未提供说明 |
| `ID3D12DescriptorHeap* get_srv_heap() { ensure_srv(); return m_srv_ready ? m_srv_heap.Get() : nullptr; }` | ) { ensure_srv(); return m_srv_ready ? m_srv_heap.Get(: ) { ensure_srv(); return m_srv_ready ? m_srv_heap.Get( | `ID3D12DescriptorHeap*` | 未提供说明 |
| `void upload_data(const void* data, uint32_t mip_level = 0) override { if (!data) return; if (mip_level != 0) { print(MES::_war, "<DX12_Texture> upload_data: 暂不支持 mip_level>0"); return; } if (!m_context \|\| !m_device \|\| !m_resource) { print(MES::_war, "<DX12_Texture> upload_data: 缺少上下文/设备/资源，跳过上传"); return; } const UINT width = static_cast<UINT>(m_extents.width); const UINT height = static_cast<UINT>(m_extents.height); const UINT64 row_pitch = (static_cast<UINT64>(width) * 4 + 255) & ~255ull; const UINT64 buf_size = row_pitch * height; ComPtr<ID3D12Resource> upload_buf; D3D12_HEAP_PROPERTIES heap_props = {}; heap_props.Type = D3D12_HEAP_TYPE_UPLOAD; heap_props.CreationNodeMask = 1; heap_props.VisibleNodeMask = 1; D3D12_RESOURCE_DESC buf_desc = {}; buf_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; buf_desc.Alignment = 0; buf_desc.Width = buf_size; buf_desc.Height = 1; buf_desc.DepthOrArraySize = 1; buf_desc.MipLevels = 1; buf_desc.Format = DXGI_FORMAT_UNKNOWN; buf_desc.SampleDesc.Count = 1; buf_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; HRESULT hr = m_device->CreateCommittedResource( &heap_props, D3D12_HEAP_FLAG_NONE, &buf_desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload_buf)); if (FAILED(hr)) { print(MES::_err, "<DX12_Texture> upload_data: 创建上传缓冲区失败"); return; } { void* mapped = nullptr; D3D12_RANGE read_range = { 0, 0 }; hr = upload_buf->Map(0, &read_range, &mapped); if (FAILED(hr) \|\| !mapped) { print(MES::_err, "<DX12_Texture> upload_data: 映射上传缓冲区失败"); return; } const uint8_t* src = static_cast<const uint8_t*>(data); uint8_t* dst = static_cast<uint8_t*>(mapped); const UINT64 src_pitch = static_cast<UINT64>(width) * 4; for (UINT y = 0; y < height; ++y) { std::memcpy(dst + y * row_pitch, src + y * src_pitch, src_pitch); } D3D12_RANGE empty_range = { 0, 0 }; upload_buf->Unmap(0, &empty_range); } ComPtr<ID3D12CommandAllocator> allocator; ComPtr<ID3D12GraphicsCommandList> cmd_list; hr = m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)); if (FAILED(hr)) { print(MES::_err, "<DX12_Texture> upload_data: 创建命令分配器失败"); return; } hr = m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&cmd_list)); if (FAILED(hr)) { print(MES::_err, "<DX12_Texture> upload_data: 创建命令列表失败"); return; } D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_resource.Get(); barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; barrier.Transition.StateBefore = m_state; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST; cmd_list->ResourceBarrier(1, &barrier); D3D12_TEXTURE_COPY_LOCATION dst_loc = {}; dst_loc.pResource = m_resource.Get(); dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dst_loc.SubresourceIndex = 0; D3D12_TEXTURE_COPY_LOCATION src_loc = {}; src_loc.pResource = upload_buf.Get(); src_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src_loc.PlacedFootprint.Offset = 0; src_loc.PlacedFootprint.Footprint.Format = dx12_utils::to_dxgi_format(m_format); src_loc.PlacedFootprint.Footprint.Width = width; src_loc.PlacedFootprint.Footprint.Height = height; src_loc.PlacedFootprint.Footprint.Depth = 1; src_loc.PlacedFootprint.Footprint.RowPitch = static_cast<UINT>(row_pitch); cmd_list->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON; cmd_list->ResourceBarrier(1, &barrier); cmd_list->Close(); ID3D12CommandList* lists[] = { cmd_list.Get() }; m_context->get_command_queue()->ExecuteCommandLists(1, lists); if (!m_context->wait_for_gpu()) { print(MES::_err, "<DX12_Texture> upload_data: 等待 GPU 完成上传失败"); return; } m_state = D3D12_RESOURCE_STATE_COMMON; }` | data: const void*, uint32_t mip_level = 0) override { if (!data) return; if (mip_level !: uint32_t mip_level = 0) override { if (!data) return; if (mip_level ! = 0) { print(MES::_war, lists: "<DX12_Texture> upload_data: 暂不支持 mip_level>0"); return; } if (!m_context \|\| !m_device \|\| !m_resource) { print(MES::_war, "<DX12_Texture> upload_data: 缺少上下文/设备/资源，跳过上传"); return; } const UINT width = static_cast<UINT>(m_extents.width); const UINT height = static_cast<UINT>(m_extents.height); const UINT64 row_pitch = (static_cast<UINT64>(width) * 4 + 255) & ~255ull; const UINT64 buf_size = row_pitch * height; ComPtr<ID3D12Resource> upload_buf; D3D12_HEAP_PROPERTIES heap_props = {}; heap_props.Type = D3D12_HEAP_TYPE_UPLOAD; heap_props.CreationNodeMask = 1; heap_props.VisibleNodeMask = 1; D3D12_RESOURCE_DESC buf_desc = {}; buf_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; buf_desc.Alignment = 0; buf_desc.Width = buf_size; buf_desc.Height = 1; buf_desc.DepthOrArraySize = 1; buf_desc.MipLevels = 1; buf_desc.Format = DXGI_FORMAT_UNKNOWN; buf_desc.SampleDesc.Count = 1; buf_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; HRESULT hr = m_device->CreateCommittedResource( &heap_props, D3D12_HEAP_FLAG_NONE, &buf_desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload_buf)); if (FAILED(hr)) { print(MES::_err, "<DX12_Texture> upload_data: 创建上传缓冲区失败"); return; } { void* mapped = nullptr; D3D12_RANGE read_range = { 0, 0 }; hr = upload_buf->Map(0, &read_range, &mapped); if (FAILED(hr) \|\| !mapped) { print(MES::_err, "<DX12_Texture> upload_data: 映射上传缓冲区失败"); return; } const uint8_t* src = static_cast<const uint8_t*>(data); uint8_t* dst = static_cast<uint8_t*>(mapped); const UINT64 src_pitch = static_cast<UINT64>(width) * 4; for (UINT y = 0; y < height; ++y) { std::memcpy(dst + y * row_pitch, src + y * src_pitch, src_pitch); } D3D12_RANGE empty_range = { 0, 0 }; upload_buf->Unmap(0, &empty_range); } ComPtr<ID3D12CommandAllocator> allocator; ComPtr<ID3D12GraphicsCommandList> cmd_list; hr = m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)); if (FAILED(hr)) { print(MES::_err, "<DX12_Texture> upload_data: 创建命令分配器失败"); return; } hr = m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&cmd_list)); if (FAILED(hr)) { print(MES::_err, "<DX12_Texture> upload_data: 创建命令列表失败"); return; } D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_resource.Get(); barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; barrier.Transition.StateBefore = m_state; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST; cmd_list->ResourceBarrier(1, &barrier); D3D12_TEXTURE_COPY_LOCATION dst_loc = {}; dst_loc.pResource = m_resource.Get(); dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dst_loc.SubresourceIndex = 0; D3D12_TEXTURE_COPY_LOCATION src_loc = {}; src_loc.pResource = upload_buf.Get(); src_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src_loc.PlacedFootprint.Offset = 0; src_loc.PlacedFootprint.Footprint.Format = dx12_utils::to_dxgi_format(m_format); src_loc.PlacedFootprint.Footprint.Width = width; src_loc.PlacedFootprint.Footprint.Height = height; src_loc.PlacedFootprint.Footprint.Depth = 1; src_loc.PlacedFootprint.Footprint.RowPitch = static_cast<UINT>(row_pitch); cmd_list->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON; cmd_list->ResourceBarrier(1, &barrier); cmd_list->Close(); ID3D12CommandList* lists[] = { cmd_list.Get() }; m_context->get_command_queue()->ExecuteCommandLists(1, lists); if (!m_context->wait_for_gpu()) { print(MES::_err, "<DX12_Texture> upload_data: 等待 GPU 完成上传失败" | `void` | 上传 RGBA8 纹理数据（里程碑A：UI 字形/白纹理路径） |
| `print(MES::_war, "<DX12_Texture> upload_data: 暂不支持 mip_level>0")` | _war: MES::, "<DX12_Texture> upload_data: 暂不支持 mip_level>0": "<DX12_Texture> upload_data: 暂不支持 mip_level>0" | `构造` | 未提供说明 |
| `print(MES::_war, "<DX12_Texture> upload_data: 缺少上下文/设备/资源，跳过上传")` | _war: MES::, "<DX12_Texture> upload_data: 缺少上下文/设备/资源，跳过上传": "<DX12_Texture> upload_data: 缺少上下文/设备/资源，跳过上传" | `构造` | 未提供说明 |
| `HRESULT hr = m_device->CreateCommittedResource( &heap_props, D3D12_HEAP_FLAG_NONE, &buf_desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload_buf))` | heap_props: &, D3D12_HEAP_FLAG_NONE: D3D12_HEAP_FLAG_NONE, buf_desc: &, D3D12_RESOURCE_STATE_GENERIC_READ: D3D12_RESOURCE_STATE_GENERIC_READ, nullptr: nullptr, IID_PPV_ARGS(&upload_buf): IID_PPV_ARGS(&upload_buf) | `HRESULT hr = m_device->` | 未提供说明 |
| `print(MES::_err, "<DX12_Texture> upload_data: 创建上传缓冲区失败")` | _err: MES::, "<DX12_Texture> upload_data: 创建上传缓冲区失败": "<DX12_Texture> upload_data: 创建上传缓冲区失败" | `构造` | 未提供说明 |
| `hr = upload_buf->Map(0, &read_range, &mapped)` | 0: 0, read_range: &, mapped: & | `hr = upload_buf->` | 未提供说明 |
| `print(MES::_err, "<DX12_Texture> upload_data: 映射上传缓冲区失败")` | _err: MES::, "<DX12_Texture> upload_data: 映射上传缓冲区失败": "<DX12_Texture> upload_data: 映射上传缓冲区失败" | `构造` | 未提供说明 |
| `std::memcpy(dst + y * row_pitch, src + y * src_pitch, src_pitch)` | row_pitch: dst + y *, src_pitch: src + y *, src_pitch: src_pitch | `构造` | 未提供说明 |
| `upload_buf->Unmap(0, &empty_range)` | 0: 0, empty_range: & | `upload_buf->` | 未提供说明 |
| `hr = m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))` | D3D12_COMMAND_LIST_TYPE_DIRECT: D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator): IID_PPV_ARGS(&allocator) | `hr = m_device->` | 未提供说明 |
| `print(MES::_err, "<DX12_Texture> upload_data: 创建命令分配器失败")` | _err: MES::, "<DX12_Texture> upload_data: 创建命令分配器失败": "<DX12_Texture> upload_data: 创建命令分配器失败" | `构造` | 未提供说明 |
| `hr = m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&cmd_list))` | 0: 0, D3D12_COMMAND_LIST_TYPE_DIRECT: D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(): allocator.Get(), nullptr: nullptr, IID_PPV_ARGS(&cmd_list): IID_PPV_ARGS(&cmd_list) | `hr = m_device->` | 未提供说明 |
| `print(MES::_err, "<DX12_Texture> upload_data: 创建命令列表失败")` | _err: MES::, "<DX12_Texture> upload_data: 创建命令列表失败": "<DX12_Texture> upload_data: 创建命令列表失败" | `构造` | 未提供说明 |
| `cmd_list->ResourceBarrier(1, &barrier)` | 1: 1, barrier: & | `cmd_list->` | 未提供说明 |
| `cmd_list->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr)` | dst_loc: &, 0: 0, 0: 0, 0: 0, src_loc: &, nullptr: nullptr | `cmd_list->` | 未提供说明 |
| `cmd_list->Close()` | 无 | `cmd_list->` | 未提供说明 |
| `m_context->get_command_queue()->ExecuteCommandLists(1, lists)` | lists: )->ExecuteCommandLists(1, | `m_context->` | 未提供说明 |
| `print(MES::_err, "<DX12_Texture> upload_data: 等待 GPU 完成上传失败")` | _err: MES::, "<DX12_Texture> upload_data: 等待 GPU 完成上传失败": "<DX12_Texture> upload_data: 等待 GPU 完成上传失败" | `构造` | 未提供说明 |
| `void* get_native_handle() const override { return m_resource.Get(); }` | ) const override { return m_resource.Get(: ) const override { return m_resource.Get( | `void*` | 获取原生句柄（返回 ID3D12Resource*） |
| `bool readback_pixels( void* , texture_format , uint32_t , uint32_t , uint32_t , uint32_t , [[maybe_unused]] uint32_t = 0 ) override { print(MES::_war, "<DX12_Texture> readback_pixels: 请使用 dx12_texture_staging 进行读回"); return false; }` | void*: void*, texture_format: texture_format, uint32_t: uint32_t, uint32_t: uint32_t, uint32_t: uint32_t, uint32_t: uint32_t, uint32_t: [[maybe_unused]] = 0 ) override { print(MES::_war, "<DX12_Texture> readback_pixels: 请使用 dx12_texture_staging 进行读回": "<DX12_Texture> readback_pixels: 请使用 dx12_texture_staging 进行读回" | `bool` | readback: DX12 纹理读回需要 staging 缓冲区，此处返回 false 调用方应使用 dx12_texture_staging 进行读回操作 |
| `print(MES::_war, "<DX12_Texture> readback_pixels: 请使用 dx12_texture_staging 进行读回")` | _war: MES::, "<DX12_Texture> readback_pixels: 请使用 dx12_texture_staging 进行读回": "<DX12_Texture> readback_pixels: 请使用 dx12_texture_staging 进行读回" | `构造` | 未提供说明 |
| `D3D12_CPU_DESCRIPTOR_HANDLE get_rtv_handle() const { if (m_rtv_heap) { return m_rtv_heap->GetCPUDescriptorHandleForHeapStart(); } return {}; }` | ) const { if (m_rtv_heap) { return m_rtv_heap->GetCPUDescriptorHandleForHeapStart(: ) const { if (m_rtv_heap) { return m_rtv_heap->GetCPUDescriptorHandleForHeapStart( | `D3D12_CPU_DESCRIPTOR_HANDLE` | 未提供说明 |
| `return m_rtv_heap->GetCPUDescriptorHandleForHeapStart()` | 无 | `return m_rtv_heap->` | 未提供说明 |
| `D3D12_CPU_DESCRIPTOR_HANDLE get_dsv_handle() const { if (m_dsv_heap) { return m_dsv_heap->GetCPUDescriptorHandleForHeapStart(); } return {}; }` | ) const { if (m_dsv_heap) { return m_dsv_heap->GetCPUDescriptorHandleForHeapStart(: ) const { if (m_dsv_heap) { return m_dsv_heap->GetCPUDescriptorHandleForHeapStart( | `D3D12_CPU_DESCRIPTOR_HANDLE` | 未提供说明 |
| `bool has_rtv() const { return m_rtv_heap != nullptr; }` | 无 | `bool` | 未提供说明 |
| `bool has_dsv() const { return m_dsv_heap != nullptr; }` | 无 | `bool` | 未提供说明 |
| `private: void create_rtv(ID3D12Device* device) { D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {}; heap_desc.NumDescriptors = 1; heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE; HRESULT hr = device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_rtv_heap)); if (SUCCEEDED(hr)) { device->CreateRenderTargetView(m_resource.Get(), nullptr, m_rtv_heap->GetCPUDescriptorHandleForHeapStart()); } }` | hr: ID3D12Device* device) { D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {}; heap_desc.NumDescriptors = 1; heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE; HRESULT = device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_rtv_heap)); if (SUCCEEDED(hr)) { device->CreateRenderTargetView(m_resource.Get(), nullptr, m_rtv_heap->GetCPUDescriptorHandleForHeapStart() | `private: void` | 未提供说明 |
| `HRESULT hr = device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_rtv_heap))` | heap_desc: &, IID_PPV_ARGS(&m_rtv_heap): IID_PPV_ARGS(&m_rtv_heap) | `HRESULT hr = device->` | 未提供说明 |
| `device->CreateRenderTargetView(m_resource.Get(), nullptr, m_rtv_heap->GetCPUDescriptorHandleForHeapStart())` | m_resource.Get(): m_resource.Get(), nullptr: nullptr, m_rtv_heap->GetCPUDescriptorHandleForHeapStart(): m_rtv_heap->GetCPUDescriptorHandleForHeapStart() | `device->` | 未提供说明 |
| `void create_dsv(ID3D12Device* device) { D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {}; heap_desc.NumDescriptors = 1; heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV; heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE; HRESULT hr = device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_dsv_heap)); if (SUCCEEDED(hr)) { device->CreateDepthStencilView(m_resource.Get(), nullptr, m_dsv_heap->GetCPUDescriptorHandleForHeapStart()); } }` | hr: ID3D12Device* device) { D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {}; heap_desc.NumDescriptors = 1; heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV; heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE; HRESULT = device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_dsv_heap)); if (SUCCEEDED(hr)) { device->CreateDepthStencilView(m_resource.Get(), nullptr, m_dsv_heap->GetCPUDescriptorHandleForHeapStart() | `void` | 未提供说明 |
| `HRESULT hr = device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_dsv_heap))` | heap_desc: &, IID_PPV_ARGS(&m_dsv_heap): IID_PPV_ARGS(&m_dsv_heap) | `HRESULT hr = device->` | 未提供说明 |
| `device->CreateDepthStencilView(m_resource.Get(), nullptr, m_dsv_heap->GetCPUDescriptorHandleForHeapStart())` | m_resource.Get(): m_resource.Get(), nullptr: nullptr, m_dsv_heap->GetCPUDescriptorHandleForHeapStart(): m_dsv_heap->GetCPUDescriptorHandleForHeapStart() | `device->` | 未提供说明 |

### `dx12_sampler`

继承关系：`public sampler`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~dx12_sampler() override` | 无 | `析构` | 未提供说明 |
| `public: dx12_sampler(ID3D12Device* , filter_mode mag_filter, filter_mode min_filter, address_mode address_u, address_mode address_v, address_mode address_w, compare_op compare_op) : m_mag_filter(mag_filter), m_min_filter(min_filter), m_address_u(address_u), m_address_v(address_v), m_address_w(address_w), m_compare_op(compare_op) { print(MES::_log, "<DX12_Sampler> 创建采样器"); m_desc.Filter = dx12_utils::to_dx12_filter(mag_filter, min_filter, compare_op != compare_op::never); m_desc.AddressU = dx12_utils::to_dx12_address_mode(address_u); m_desc.AddressV = dx12_utils::to_dx12_address_mode(address_v); m_desc.AddressW = dx12_utils::to_dx12_address_mode(address_w); m_desc.MipLODBias = 0.0f; m_desc.MaxAnisotropy = 16; m_desc.ComparisonFunc = dx12_utils::to_dx12_compare_op(compare_op); m_desc.BorderColor[0] = 0.0f; m_desc.BorderColor[1] = 0.0f; m_desc.BorderColor[2] = 0.0f; m_desc.BorderColor[3] = 0.0f; m_desc.MinLOD = 0.0f; m_desc.MaxLOD = D3D12_FLOAT32_MAX; }` | ID3D12Device*: ID3D12Device*, mag_filter: filter_mode, min_filter: filter_mode, address_u: address_mode, address_v: address_mode, address_w: address_mode, _log: compare_op compare_op) : m_mag_filter(mag_filter), m_min_filter(min_filter), m_address_u(address_u), m_address_v(address_v), m_address_w(address_w), m_compare_op(compare_op) { print(MES::, Filter: "<DX12_Sampler> 创建采样器"); m_desc. = dx12_utils::to_dx12_filter(mag_filter, min_filter: min_filter, ComparisonFunc: compare_op != compare_op::never); m_desc.AddressU = dx12_utils::to_dx12_address_mode(address_u); m_desc.AddressV = dx12_utils::to_dx12_address_mode(address_v); m_desc.AddressW = dx12_utils::to_dx12_address_mode(address_w); m_desc.MipLODBias = 0.0f; m_desc.MaxAnisotropy = 16; m_desc. = dx12_utils::to_dx12_compare_op(compare_op | `public:` | 未提供说明 |
| `print(MES::_log, "<DX12_Sampler> 创建采样器")` | _log: MES::, "<DX12_Sampler> 创建采样器": "<DX12_Sampler> 创建采样器" | `构造` | 未提供说明 |
| `m_desc.Filter = dx12_utils::to_dx12_filter(mag_filter, min_filter, compare_op != compare_op::never)` | mag_filter: mag_filter, min_filter: min_filter, compare_op !: compare_op ! = compare_op::never | `m_desc.Filter =` | 未提供说明 |
| `m_desc.AddressU = dx12_utils::to_dx12_address_mode(address_u)` | address_u: address_u | `m_desc.AddressU =` | 未提供说明 |
| `m_desc.AddressV = dx12_utils::to_dx12_address_mode(address_v)` | address_v: address_v | `m_desc.AddressV =` | 未提供说明 |
| `m_desc.AddressW = dx12_utils::to_dx12_address_mode(address_w)` | address_w: address_w | `m_desc.AddressW =` | 未提供说明 |
| `m_desc.ComparisonFunc = dx12_utils::to_dx12_compare_op(compare_op)` | compare_op: compare_op | `m_desc.ComparisonFunc =` | 未提供说明 |
| `print(MES::_log, "<DX12_Sampler> 销毁采样器")` | _log: MES::, "<DX12_Sampler> 销毁采样器": "<DX12_Sampler> 销毁采样器" | `构造` | 未提供说明 |
| `const D3D12_SAMPLER_DESC& get_desc() const { return m_desc; }` | 无 | `const D3D12_SAMPLER_DESC&` | 未提供说明 |

## 5. 行为详解

该模块没有独立实现文件。内联方法的行为以头文件定义为准，后端行为由各后端实现决定。

边界与并发约定：

| 项目 | 约定 |
|---|---|
| 线程 | 源码未声明跨线程安全；调用方按模块自己的生命周期使用 |
| 资源 | 指针或句柄的生命周期由创建方管理 |

## 6. 常见问题

**为什么返回值需要逐项检查？**  
源码没有统一异常通道，失败分支通过 `false`、`nullptr` 或空对象返回。

**头文件中的默认参数是否可以省略？**  
签名中带有默认值的参数可以省略，省略后的行为等同于在调用处显式传入该默认值。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。

