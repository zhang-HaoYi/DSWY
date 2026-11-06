# dx12_texture_staging

> 模块文件：`include/rhi/directx12/dx12_texture_staging.h`（声明） / 无独立 `.cpp`
> 职责：定义 texture_staging_desc、dx12_texture_view、dx12_texture_staging、dx12_texture_staging_pool 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/directx12/dx12_texture_staging.h` 的职责是：定义 texture_staging_desc、dx12_texture_view、dx12_texture_staging、dx12_texture_staging_pool 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `texture_staging_desc` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `dx12_texture_view` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `dx12_texture_staging` | mip_level | 具体后端或调用方按接口使用 |
| `dx12_texture_staging_pool` | mip_level | 具体后端或调用方按接口使用 |

设计要点：

- `dx12_texture_staging`：mip_level
- `dx12_texture_staging_pool`：mip_level

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/directx12/dx12_texture_staging.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../resources.h` | 由源码声明引入 |
| `#include` | `../types.h` | 由源码声明引入 |
| `#include` | `../device.h` | 由源码声明引入 |
| `#include` | `dx12_utils.h` | 由源码声明引入 |
| `#include` | `dx12_resources.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `d3d12.h` | 由源码声明引入 |
| `#include` | `dxgi1_6.h` | 由源码声明引入 |
| `#include` | `wrl/client.h` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `cstring` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `texture_staging_type`

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `upload` | `0` | 未提供说明 |
| `readback` | `1` | 未提供说明 |
| `bidirectional` | `2` | 未提供说明 |

### `struct texture_staging_desc`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `width` | `uint32_t` | `0` | 未提供说明 |
| `height` | `uint32_t` | `0` | 未提供说明 |
| `format` | `texture_format` | `texture_format::r8g8b8a8_unorm` | 未提供说明 |
| `mip_levels` | `uint32_t` | `1` | 未提供说明 |
| `array_layers` | `uint32_t` | `1` | 未提供说明 |
| `staging_type` | `texture_staging_type` | `texture_staging_type::bidirectional` | 未提供说明 |

### `class dx12_texture_view`

无公开字段。

### `class dx12_texture_staging`

mip_level

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `StateBefore` | `barrier.Transition.` | `D3D12_RESOURCE_STATE_COPY_DEST` | 未提供说明 |
| `StateAfter` | `barrier.Transition.` | `D3D12_RESOURCE_STATE_COMMON` | 未提供说明 |
| `return` | `return` | `见定义` | 未提供说明 |
| `barrier` | `} D3D12_RESOURCE_BARRIER` | `见定义` | 未提供说明 |

### `class dx12_texture_staging_pool`

mip_level

无公开字段。

## 4. API 参考

### `dx12_texture_view`

继承关系：`public texture`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~dx12_texture_view() override` | 无 | `析构` | 未提供说明 |
| `public: dx12_texture_view(ID3D12Resource* resource, uint32_t width, uint32_t height, texture_format format) : m_resource(resource), m_width(width), m_height(height), m_format(format) { print(MES::_log, "<DX12_Texture_View> 创建纹理视图"); }` | resource: ID3D12Resource*, width: uint32_t, height: uint32_t, _log: texture_format format) : m_resource(resource), m_width(width), m_height(height), m_format(format) { print(MES::, "<DX12_Texture_View> 创建纹理视图": "<DX12_Texture_View> 创建纹理视图" | `public:` | 未提供说明 |
| `print(MES::_log, "<DX12_Texture_View> 创建纹理视图")` | _log: MES::, "<DX12_Texture_View> 创建纹理视图": "<DX12_Texture_View> 创建纹理视图" | `构造` | 未提供说明 |
| `print(MES::_log, "<DX12_Texture_View> 销毁纹理视图")` | _log: MES::, "<DX12_Texture_View> 销毁纹理视图": "<DX12_Texture_View> 销毁纹理视图" | `构造` | 未提供说明 |
| `texture_type get_type() const override { return texture_type::texture_2d; }` | 无 | `texture_type` | 未提供说明 |
| `texture_format get_format() const override { return m_format; }` | 无 | `texture_format` | 未提供说明 |
| `extents3d get_extents() const override { extents3d ext; ext.width = m_width; ext.height = m_height; ext.depth = 1; return ext; }` | 无 | `extents3d` | 未提供说明 |
| `uint32_t get_mip_levels() const override { return 1; }` | 无 | `uint32_t` | 未提供说明 |
| `uint32_t get_array_layers() const override { return 1; }` | 无 | `uint32_t` | 未提供说明 |
| `void upload_data(const void* , uint32_t ) override { print(MES::_war, "<DX12_Texture_View> upload_data: 纹理视图不直接支持数据上传，请使用 staging 机制"); }` | const void*: const void*, _war: uint32_t ) override { print(MES::, "<DX12_Texture_View> upload_data: 纹理视图不直接支持数据上传，请使用 staging 机制": "<DX12_Texture_View> upload_data: 纹理视图不直接支持数据上传，请使用 staging 机制" | `void` | 未提供说明 |
| `print(MES::_war, "<DX12_Texture_View> upload_data: 纹理视图不直接支持数据上传，请使用 staging 机制")` | _war: MES::, "<DX12_Texture_View> upload_data: 纹理视图不直接支持数据上传，请使用 staging 机制": "<DX12_Texture_View> upload_data: 纹理视图不直接支持数据上传，请使用 staging 机制" | `构造` | 未提供说明 |
| `void* get_native_handle() const override { return m_resource; }` | 无 | `void*` | 未提供说明 |
| `bool readback_pixels( void* , texture_format , uint32_t , uint32_t , uint32_t , uint32_t , [[maybe_unused]] uint32_t = 0 ) override { return false; }` | void*: void*, texture_format: texture_format, uint32_t: uint32_t, uint32_t: uint32_t, uint32_t: uint32_t, uint32_t: uint32_t, uint32_t: [[maybe_unused]] = 0 | `bool` | 纹理视图不支持 readback，调用方应使用 staging 机制 |
| `ID3D12Resource* get_resource() const { return m_resource; }` | 无 | `ID3D12Resource*` | 未提供说明 |

### `dx12_texture_staging`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~dx12_texture_staging()` | 无 | `析构` | 未提供说明 |
| `const void* map_readback_buffer()` | 无 | `const void*` | 未提供说明 |
| `void upload_to_gpu(ID3D12GraphicsCommandList* cmd_list) { if (!m_upload_buffer \|\| !m_gpu_texture) { print(MES::_war, "<DX12_Texture_Staging> 上传资源未就绪"); return; } D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_texture.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST; barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; cmd_list->ResourceBarrier(1, &barrier); D3D12_TEXTURE_COPY_LOCATION dst_loc = {}; dst_loc.pResource = m_gpu_texture.Get(); dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dst_loc.SubresourceIndex = 0; D3D12_TEXTURE_COPY_LOCATION src_loc = {}; src_loc.pResource = m_upload_buffer.Get(); src_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src_loc.PlacedFootprint.Offset = 0; src_loc.PlacedFootprint.Footprint.Format = dx12_utils::to_dxgi_format(m_desc.format); src_loc.PlacedFootprint.Footprint.Width = m_desc.width; src_loc.PlacedFootprint.Footprint.Height = m_desc.height; src_loc.PlacedFootprint.Footprint.Depth = 1; src_loc.PlacedFootprint.Footprint.RowPitch = static_cast<UINT>(m_upload_row_pitch); cmd_list->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr)` | _war: ID3D12GraphicsCommandList* cmd_list) { if (!m_upload_buffer \|\| !m_gpu_texture) { print(MES::, RowPitch: "<DX12_Texture_Staging> 上传资源未就绪"); return; } D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_texture.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST; barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; cmd_list->ResourceBarrier(1, &barrier); D3D12_TEXTURE_COPY_LOCATION dst_loc = {}; dst_loc.pResource = m_gpu_texture.Get(); dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dst_loc.SubresourceIndex = 0; D3D12_TEXTURE_COPY_LOCATION src_loc = {}; src_loc.pResource = m_upload_buffer.Get(); src_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src_loc.PlacedFootprint.Offset = 0; src_loc.PlacedFootprint.Footprint.Format = dx12_utils::to_dxgi_format(m_desc.format); src_loc.PlacedFootprint.Footprint.Width = m_desc.width; src_loc.PlacedFootprint.Footprint.Height = m_desc.height; src_loc.PlacedFootprint.Footprint.Depth = 1; src_loc.PlacedFootprint.Footprint. = static_cast<UINT>(m_upload_row_pitch); cmd_list->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr | `void` | 未提供说明 |
| `cmd_list->ResourceBarrier(1, &barrier); print(MES::_log, "<DX12_Texture_Staging> 上传纹理到GPU"); } void download_from_gpu(ID3D12GraphicsCommandList* cmd_list) { if (!m_readback_buffer \|\| !m_gpu_texture) { print(MES::_war, "<DX12_Texture_Staging> 下载资源未就绪")` | 1: 1, _log: &barrier); print(MES::, _war: "<DX12_Texture_Staging> 上传纹理到GPU"); } void download_from_gpu(ID3D12GraphicsCommandList* cmd_list) { if (!m_readback_buffer \|\| !m_gpu_texture) { print(MES::, "<DX12_Texture_Staging> 下载资源未就绪": "<DX12_Texture_Staging> 下载资源未就绪" | `cmd_list->` | 未提供说明 |
| `public: dx12_texture_staging(ID3D12Device* device, const texture_staging_desc& desc) : m_device(device), m_desc(desc), m_mapped_upload(nullptr), m_mapped_readback(nullptr) { print(MES::_log, "<DX12_Texture_Staging> 创建纹理暂存: " + std::to_string(desc.width) + "x" + std::to_string(desc.height)); calculate_row_pitches(); create_resources(); }` | device: ID3D12Device*, _log: const texture_staging_desc& desc) : m_device(device), m_desc(desc), m_mapped_upload(nullptr), m_mapped_readback(nullptr) { print(MES::, "<DX12_Texture_Staging> 创建纹理暂存: " + std::to_string(desc.width) + "x" + std::to_string(desc.height)); calculate_row_pitches(); create_resources(: "<DX12_Texture_Staging> 创建纹理暂存: " + std::to_string(desc.width) + "x" + std::to_string(desc.height)); calculate_row_pitches(); create_resources( | `public:` | 未提供说明 |
| `print(MES::_log, "<DX12_Texture_Staging> 创建纹理暂存: " + std::to_string(desc.width) + "x" + std::to_string(desc.height))` | _log: MES::, "<DX12_Texture_Staging> 创建纹理暂存: " + std::to_string(desc.width) + "x" + std::to_string(desc.height): "<DX12_Texture_Staging> 创建纹理暂存: " + std::to_string(desc.width) + "x" + std::to_string(desc.height) | `构造` | 未提供说明 |
| `calculate_row_pitches()` | 无 | `构造` | 未提供说明 |
| `create_resources()` | 无 | `构造` | 未提供说明 |
| `if (m_mapped_upload) unmap_upload_buffer()` | m_mapped_upload) unmap_upload_buffer(: m_mapped_upload) unmap_upload_buffer( | `构造` | 未提供说明 |
| `if (m_mapped_readback) unmap_readback_buffer()` | m_mapped_readback) unmap_readback_buffer(: m_mapped_readback) unmap_readback_buffer( | `构造` | 未提供说明 |
| `print(MES::_log, "<DX12_Texture_Staging> 销毁纹理暂存")` | _log: MES::, "<DX12_Texture_Staging> 销毁纹理暂存": "<DX12_Texture_Staging> 销毁纹理暂存" | `构造` | 未提供说明 |
| `ID3D12Resource* get_gpu_texture() const { return m_gpu_texture.Get(); }` | ) const { return m_gpu_texture.Get(: ) const { return m_gpu_texture.Get( | `ID3D12Resource*` | 未提供说明 |
| `return m_gpu_texture.Get()` | 无 | `return m_gpu_texture.` | 未提供说明 |
| `ID3D12Resource* get_upload_buffer() const { return m_upload_buffer.Get(); }` | ) const { return m_upload_buffer.Get(: ) const { return m_upload_buffer.Get( | `ID3D12Resource*` | 未提供说明 |
| `ID3D12Resource* get_readback_buffer() const { return m_readback_buffer.Get(); }` | ) const { return m_readback_buffer.Get(: ) const { return m_readback_buffer.Get( | `ID3D12Resource*` | 未提供说明 |
| `uint32_t get_width() const { return m_desc.width; }` | 无 | `uint32_t` | 未提供说明 |
| `uint32_t get_height() const { return m_desc.height; }` | 无 | `uint32_t` | 未提供说明 |
| `texture_format get_format() const { return m_desc.format; }` | 无 | `texture_format` | 未提供说明 |
| `size_t get_upload_row_pitch() const { return m_upload_row_pitch; }` | 无 | `size_t` | 未提供说明 |
| `size_t get_readback_row_pitch() const { return m_readback_row_pitch; }` | 无 | `size_t` | 未提供说明 |
| `size_t get_upload_size() const { return m_upload_size; }` | 无 | `size_t` | 未提供说明 |
| `size_t get_readback_size() const { return m_readback_size; }` | 无 | `size_t` | 未提供说明 |
| `void* map_upload_buffer() { if (m_mapped_upload) return m_mapped_upload; if (!m_upload_buffer) return nullptr; D3D12_RANGE read_range = { 0, 0 }; HRESULT hr = m_upload_buffer->Map(0, &read_range, &m_mapped_upload); if (FAILED(hr)) { print(MES::_err, "<DX12_Texture_Staging> 映射上传缓冲区失败"); return nullptr; } return m_mapped_upload; }` | hr: ) { if (m_mapped_upload) return m_mapped_upload; if (!m_upload_buffer) return nullptr; D3D12_RANGE read_range = { 0, 0 }; HRESULT = m_upload_buffer->Map(0, &read_range, &m_mapped_upload); if (FAILED(hr)) { print(MES::_err, "<DX12_Texture_Staging> 映射上传缓冲区失败" | `void*` | 未提供说明 |
| `HRESULT hr = m_upload_buffer->Map(0, &read_range, &m_mapped_upload)` | 0: 0, read_range: &, m_mapped_upload: & | `HRESULT hr = m_upload_buffer->` | 未提供说明 |
| `print(MES::_err, "<DX12_Texture_Staging> 映射上传缓冲区失败")` | _err: MES::, "<DX12_Texture_Staging> 映射上传缓冲区失败": "<DX12_Texture_Staging> 映射上传缓冲区失败" | `构造` | 未提供说明 |
| `void unmap_upload_buffer() { if (!m_mapped_upload) return; D3D12_RANGE written_range = { 0, m_upload_size }; m_upload_buffer->Unmap(0, &written_range); m_mapped_upload = nullptr; }` | written_range: ) { if (!m_mapped_upload) return; D3D12_RANGE = { 0, m_upload_size }; m_upload_buffer->Unmap(0, &written_range | `void` | 未提供说明 |
| `m_upload_buffer->Unmap(0, &written_range)` | 0: 0, written_range: & | `m_upload_buffer->` | 未提供说明 |
| `const void* map_readback_buffer() { if (m_mapped_readback) return m_mapped_readback; if (!m_readback_buffer) return nullptr; D3D12_RANGE read_range = { 0, m_readback_size }; void* mapped_ptr = nullptr; HRESULT hr = m_readback_buffer->Map(0, &read_range, &mapped_ptr); if (FAILED(hr)) { print(MES::_err, "<DX12_Texture_Staging> 映射回读缓冲区失败"); return nullptr; } m_mapped_readback = mapped_ptr; return m_mapped_readback; }` | hr: ) { if (m_mapped_readback) return m_mapped_readback; if (!m_readback_buffer) return nullptr; D3D12_RANGE read_range = { 0, m_readback_size }; void* mapped_ptr = nullptr; HRESULT = m_readback_buffer->Map(0, &read_range, &mapped_ptr); if (FAILED(hr)) { print(MES::_err, "<DX12_Texture_Staging> 映射回读缓冲区失败" | `const void*` | 未提供说明 |
| `print(MES::_err, "<DX12_Texture_Staging> 映射回读缓冲区失败")` | _err: MES::, "<DX12_Texture_Staging> 映射回读缓冲区失败": "<DX12_Texture_Staging> 映射回读缓冲区失败" | `构造` | 未提供说明 |
| `void unmap_readback_buffer() { if (!m_mapped_readback) return; D3D12_RANGE written_range = { 0, 0 }; m_readback_buffer->Unmap(0, &written_range); m_mapped_readback = nullptr; }` | written_range: ) { if (!m_mapped_readback) return; D3D12_RANGE = { 0, 0 }; m_readback_buffer->Unmap(0, &written_range | `void` | 未提供说明 |
| `void upload_to_gpu(ID3D12GraphicsCommandList* cmd_list) { if (!m_upload_buffer \|\| !m_gpu_texture) { print(MES::_war, "<DX12_Texture_Staging> 上传资源未就绪"); return; } D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_texture.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST; barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; cmd_list->ResourceBarrier(1, &barrier); D3D12_TEXTURE_COPY_LOCATION dst_loc = {}; dst_loc.pResource = m_gpu_texture.Get(); dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dst_loc.SubresourceIndex = 0; D3D12_TEXTURE_COPY_LOCATION src_loc = {}; src_loc.pResource = m_upload_buffer.Get(); src_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src_loc.PlacedFootprint.Offset = 0; src_loc.PlacedFootprint.Footprint.Format = dx12_utils::to_dxgi_format(m_desc.format); src_loc.PlacedFootprint.Footprint.Width = m_desc.width; src_loc.PlacedFootprint.Footprint.Height = m_desc.height; src_loc.PlacedFootprint.Footprint.Depth = 1; src_loc.PlacedFootprint.Footprint.RowPitch = static_cast<UINT>(m_upload_row_pitch); cmd_list->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON; cmd_list->ResourceBarrier(1, &barrier); print(MES::_log, "<DX12_Texture_Staging> 上传纹理到GPU"); }` | _war: ID3D12GraphicsCommandList* cmd_list) { if (!m_upload_buffer \|\| !m_gpu_texture) { print(MES::, StateAfter: "<DX12_Texture_Staging> 上传资源未就绪"); return; } D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_texture.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST; barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; cmd_list->ResourceBarrier(1, &barrier); D3D12_TEXTURE_COPY_LOCATION dst_loc = {}; dst_loc.pResource = m_gpu_texture.Get(); dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dst_loc.SubresourceIndex = 0; D3D12_TEXTURE_COPY_LOCATION src_loc = {}; src_loc.pResource = m_upload_buffer.Get(); src_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src_loc.PlacedFootprint.Offset = 0; src_loc.PlacedFootprint.Footprint.Format = dx12_utils::to_dxgi_format(m_desc.format); src_loc.PlacedFootprint.Footprint.Width = m_desc.width; src_loc.PlacedFootprint.Footprint.Height = m_desc.height; src_loc.PlacedFootprint.Footprint.Depth = 1; src_loc.PlacedFootprint.Footprint.RowPitch = static_cast<UINT>(m_upload_row_pitch); cmd_list->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST; barrier.Transition. = D3D12_RESOURCE_STATE_COMMON; cmd_list->ResourceBarrier(1, &barrier); print(MES::_log, "<DX12_Texture_Staging> 上传纹理到GPU" | `void` | 未提供说明 |
| `print(MES::_war, "<DX12_Texture_Staging> 上传资源未就绪")` | _war: MES::, "<DX12_Texture_Staging> 上传资源未就绪": "<DX12_Texture_Staging> 上传资源未就绪" | `构造` | 未提供说明 |
| `cmd_list->ResourceBarrier(1, &barrier)` | 1: 1, barrier: & | `cmd_list->` | 未提供说明 |
| `src_loc.PlacedFootprint.Footprint.Format = dx12_utils::to_dxgi_format(m_desc.format)` | format: m_desc. | `src_loc.PlacedFootprint.Footprint.Format =` | 未提供说明 |
| `cmd_list->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr)` | dst_loc: &, 0: 0, 0: 0, 0: 0, src_loc: &, nullptr: nullptr | `cmd_list->` | 未提供说明 |
| `print(MES::_log, "<DX12_Texture_Staging> 上传纹理到GPU")` | _log: MES::, "<DX12_Texture_Staging> 上传纹理到GPU": "<DX12_Texture_Staging> 上传纹理到GPU" | `构造` | 未提供说明 |
| `void download_from_gpu(ID3D12GraphicsCommandList* cmd_list) { if (!m_readback_buffer \|\| !m_gpu_texture) { print(MES::_war, "<DX12_Texture_Staging> 下载资源未就绪"); return; } D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_texture.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE; barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; cmd_list->ResourceBarrier(1, &barrier); D3D12_TEXTURE_COPY_LOCATION src_loc = {}; src_loc.pResource = m_gpu_texture.Get(); src_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; src_loc.SubresourceIndex = 0; D3D12_TEXTURE_COPY_LOCATION dst_loc = {}; dst_loc.pResource = m_readback_buffer.Get(); dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst_loc.PlacedFootprint.Offset = 0; dst_loc.PlacedFootprint.Footprint.Format = dx12_utils::to_dxgi_format(m_desc.format); dst_loc.PlacedFootprint.Footprint.Width = m_desc.width; dst_loc.PlacedFootprint.Footprint.Height = m_desc.height; dst_loc.PlacedFootprint.Footprint.Depth = 1; dst_loc.PlacedFootprint.Footprint.RowPitch = static_cast<UINT>(m_readback_row_pitch); cmd_list->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON; cmd_list->ResourceBarrier(1, &barrier); print(MES::_log, "<DX12_Texture_Staging> 从GPU下载纹理"); }` | _war: ID3D12GraphicsCommandList* cmd_list) { if (!m_readback_buffer \|\| !m_gpu_texture) { print(MES::, StateAfter: "<DX12_Texture_Staging> 下载资源未就绪"); return; } D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_texture.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE; barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; cmd_list->ResourceBarrier(1, &barrier); D3D12_TEXTURE_COPY_LOCATION src_loc = {}; src_loc.pResource = m_gpu_texture.Get(); src_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; src_loc.SubresourceIndex = 0; D3D12_TEXTURE_COPY_LOCATION dst_loc = {}; dst_loc.pResource = m_readback_buffer.Get(); dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst_loc.PlacedFootprint.Offset = 0; dst_loc.PlacedFootprint.Footprint.Format = dx12_utils::to_dxgi_format(m_desc.format); dst_loc.PlacedFootprint.Footprint.Width = m_desc.width; dst_loc.PlacedFootprint.Footprint.Height = m_desc.height; dst_loc.PlacedFootprint.Footprint.Depth = 1; dst_loc.PlacedFootprint.Footprint.RowPitch = static_cast<UINT>(m_readback_row_pitch); cmd_list->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE; barrier.Transition. = D3D12_RESOURCE_STATE_COMMON; cmd_list->ResourceBarrier(1, &barrier); print(MES::_log, "<DX12_Texture_Staging> 从GPU下载纹理" | `void` | 未提供说明 |
| `print(MES::_war, "<DX12_Texture_Staging> 下载资源未就绪")` | _war: MES::, "<DX12_Texture_Staging> 下载资源未就绪": "<DX12_Texture_Staging> 下载资源未就绪" | `构造` | 未提供说明 |
| `print(MES::_log, "<DX12_Texture_Staging> 从GPU下载纹理")` | _log: MES::, "<DX12_Texture_Staging> 从GPU下载纹理": "<DX12_Texture_Staging> 从GPU下载纹理" | `构造` | 未提供说明 |
| `void transition_to_unordered_access(ID3D12GraphicsCommandList* cmd_list) { if (!m_gpu_texture) return; D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_texture.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; cmd_list->ResourceBarrier(1, &barrier); }` | Subresource: ID3D12GraphicsCommandList* cmd_list) { if (!m_gpu_texture) return; D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_texture.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; barrier.Transition. = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; cmd_list->ResourceBarrier(1, &barrier | `void` | 未提供说明 |
| `void transition_from_unordered_access(ID3D12GraphicsCommandList* cmd_list, D3D12_RESOURCE_STATES target_state) { if (!m_gpu_texture) return; D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_texture.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; barrier.Transition.StateAfter = target_state; barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; cmd_list->ResourceBarrier(1, &barrier); }` | cmd_list: ID3D12GraphicsCommandList*, Subresource: D3D12_RESOURCE_STATES target_state) { if (!m_gpu_texture) return; D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_texture.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; barrier.Transition.StateAfter = target_state; barrier.Transition. = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; cmd_list->ResourceBarrier(1, &barrier | `void` | 未提供说明 |
| `void transition_to_shader_resource(ID3D12GraphicsCommandList* cmd_list) { if (!m_gpu_texture) return; D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_texture.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE \| D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE; barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; cmd_list->ResourceBarrier(1, &barrier); }` | Subresource: ID3D12GraphicsCommandList* cmd_list) { if (!m_gpu_texture) return; D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_texture.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE \| D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE; barrier.Transition. = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; cmd_list->ResourceBarrier(1, &barrier | `void` | 未提供说明 |
| `void uav_barrier(ID3D12GraphicsCommandList* cmd_list) { if (!m_gpu_texture) return; D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; barrier.UAV.pResource = m_gpu_texture.Get(); cmd_list->ResourceBarrier(1, &barrier); }` | pResource: ID3D12GraphicsCommandList* cmd_list) { if (!m_gpu_texture) return; D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; barrier.UAV. = m_gpu_texture.Get(); cmd_list->ResourceBarrier(1, &barrier | `void` | 未提供说明 |
| `std::unique_ptr<texture> create_texture_view(device* dev) { if (!dev \|\| !m_gpu_texture) return nullptr; return std::make_unique<dx12_texture_view>( m_gpu_texture.Get(), m_desc.width, m_desc.height, m_desc.format); }` | device* dev) { if (!dev \|\| !m_gpu_texture) return nullptr; return std::make_unique<dx12_texture_view>( m_gpu_texture.Get(): device* dev) { if (!dev \|\| !m_gpu_texture) return nullptr; return std::make_unique<dx12_texture_view>( m_gpu_texture.Get(), width: m_desc., height: m_desc., format: m_desc. | `std::unique_ptr<texture>` | 未提供说明 |
| `D3D12_CPU_DESCRIPTOR_HANDLE get_uav_cpu_handle() const { return m_uav_cpu_handle; }` | 无 | `D3D12_CPU_DESCRIPTOR_HANDLE` | 未提供说明 |
| `D3D12_GPU_DESCRIPTOR_HANDLE get_uav_gpu_handle() const { return m_uav_gpu_handle; }` | 无 | `D3D12_GPU_DESCRIPTOR_HANDLE` | 未提供说明 |
| `bool has_upload_buffer() const { return m_upload_buffer != nullptr; }` | 无 | `bool` | 未提供说明 |
| `bool has_readback_buffer() const { return m_readback_buffer != nullptr; }` | 无 | `bool` | 未提供说明 |
| `private: void calculate_row_pitches() { UINT format_bytes = 4; switch (m_desc.format) { case texture_format::r8_unorm: format_bytes = 1; break; case texture_format::r8g8_unorm: format_bytes = 2; break; case texture_format::r8g8b8a8_unorm: format_bytes = 4; break; case texture_format::r16_unorm: format_bytes = 2; break; case texture_format::r16g16_unorm: format_bytes = 4; break; case texture_format::r16g16b16a16_unorm: format_bytes = 8; break; case texture_format::r32_float: format_bytes = 4; break; case texture_format::r32g32_float: format_bytes = 8; break; case texture_format::r16g16_float: format_bytes = 4; break; case texture_format::r32g32b32a32_float: format_bytes = 16; break; case texture_format::r16g16b16a16_float: format_bytes = 8; break; default: format_bytes = 4; break; } UINT aligned_width = (m_desc.width + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) & ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1); m_upload_row_pitch = aligned_width * format_bytes; m_readback_row_pitch = aligned_width * format_bytes; m_upload_size = m_upload_row_pitch * m_desc.height; m_readback_size = m_readback_row_pitch * m_desc.height; }` | aligned_width: ) { UINT format_bytes = 4; switch (m_desc.format) { case texture_format::r8_unorm: format_bytes = 1; break; case texture_format::r8g8_unorm: format_bytes = 2; break; case texture_format::r8g8b8a8_unorm: format_bytes = 4; break; case texture_format::r16_unorm: format_bytes = 2; break; case texture_format::r16g16_unorm: format_bytes = 4; break; case texture_format::r16g16b16a16_unorm: format_bytes = 8; break; case texture_format::r32_float: format_bytes = 4; break; case texture_format::r32g32_float: format_bytes = 8; break; case texture_format::r16g16_float: format_bytes = 4; break; case texture_format::r32g32b32a32_float: format_bytes = 16; break; case texture_format::r16g16b16a16_float: format_bytes = 8; break; default: format_bytes = 4; break; } UINT = (m_desc.width + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) & ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1 | `private: void` | 未提供说明 |
| `UINT aligned_width = (m_desc.width + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) & ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1)` | 无 | `见签名` | 未提供说明 |
| `void create_resources() { create_gpu_texture(); if (m_desc.staging_type == texture_staging_type::upload \|\| m_desc.staging_type == texture_staging_type::bidirectional) { create_upload_buffer(); } if (m_desc.staging_type == texture_staging_type::readback \|\| m_desc.staging_type == texture_staging_type::bidirectional) { create_readback_buffer(); } }` | ) { create_gpu_texture(); if (m_desc.staging_type == texture_staging_type::upload \|\| m_desc.staging_type == texture_staging_type::bidirectional) { create_upload_buffer(); } if (m_desc.staging_type == texture_staging_type::readback \|\| m_desc.staging_type =: ) { create_gpu_texture(); if (m_desc.staging_type == texture_staging_type::upload \|\| m_desc.staging_type == texture_staging_type::bidirectional) { create_upload_buffer(); } if (m_desc.staging_type == texture_staging_type::readback \|\| m_desc.staging_type = = texture_staging_type::bidirectional) { create_readback_buffer( | `void` | 未提供说明 |
| `create_gpu_texture()` | 无 | `构造` | 未提供说明 |
| `create_upload_buffer()` | 无 | `构造` | 未提供说明 |
| `create_readback_buffer()` | 无 | `构造` | 未提供说明 |
| `void create_gpu_texture() { D3D12_HEAP_PROPERTIES default_heap = {}; default_heap.Type = D3D12_HEAP_TYPE_DEFAULT; default_heap.CreationNodeMask = 1; default_heap.VisibleNodeMask = 1; D3D12_RESOURCE_DESC tex_desc = {}; tex_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; tex_desc.Alignment = 0; tex_desc.Width = m_desc.width; tex_desc.Height = m_desc.height; tex_desc.DepthOrArraySize = static_cast<UINT16>(m_desc.array_layers); tex_desc.MipLevels = static_cast<UINT16>(m_desc.mip_levels); tex_desc.Format = dx12_utils::to_dxgi_format(m_desc.format); tex_desc.SampleDesc.Count = 1; tex_desc.SampleDesc.Quality = 0; tex_desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN; tex_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS; HRESULT hr = m_device->CreateCommittedResource( &default_heap, D3D12_HEAP_FLAG_NONE, &tex_desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&m_gpu_texture) ); dx12_utils::check_hresult(hr, "创建GPU纹理"); }` | hr: ) { D3D12_HEAP_PROPERTIES default_heap = {}; default_heap.Type = D3D12_HEAP_TYPE_DEFAULT; default_heap.CreationNodeMask = 1; default_heap.VisibleNodeMask = 1; D3D12_RESOURCE_DESC tex_desc = {}; tex_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; tex_desc.Alignment = 0; tex_desc.Width = m_desc.width; tex_desc.Height = m_desc.height; tex_desc.DepthOrArraySize = static_cast<UINT16>(m_desc.array_layers); tex_desc.MipLevels = static_cast<UINT16>(m_desc.mip_levels); tex_desc.Format = dx12_utils::to_dxgi_format(m_desc.format); tex_desc.SampleDesc.Count = 1; tex_desc.SampleDesc.Quality = 0; tex_desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN; tex_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS; HRESULT = m_device->CreateCommittedResource( &default_heap, D3D12_HEAP_FLAG_NONE, &tex_desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&m_gpu_texture) ); dx12_utils::check_hresult(hr, "创建GPU纹理" | `void` | 未提供说明 |
| `HRESULT hr = m_device->CreateCommittedResource( &default_heap, D3D12_HEAP_FLAG_NONE, &tex_desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&m_gpu_texture) )` | default_heap: &, D3D12_HEAP_FLAG_NONE: D3D12_HEAP_FLAG_NONE, tex_desc: &, D3D12_RESOURCE_STATE_COMMON: D3D12_RESOURCE_STATE_COMMON, nullptr: nullptr, IID_PPV_ARGS(&m_gpu_texture): IID_PPV_ARGS(&m_gpu_texture) | `HRESULT hr = m_device->` | 未提供说明 |
| `dx12_utils::check_hresult(hr, "创建GPU纹理")` | hr: hr, "创建GPU纹理": "创建GPU纹理" | `构造` | 未提供说明 |
| `void create_upload_buffer() { D3D12_HEAP_PROPERTIES upload_heap = {}; upload_heap.Type = D3D12_HEAP_TYPE_UPLOAD; upload_heap.CreationNodeMask = 1; upload_heap.VisibleNodeMask = 1; D3D12_RESOURCE_DESC buffer_desc = {}; buffer_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; buffer_desc.Alignment = 0; buffer_desc.Width = m_upload_size; buffer_desc.Height = 1; buffer_desc.DepthOrArraySize = 1; buffer_desc.MipLevels = 1; buffer_desc.Format = DXGI_FORMAT_UNKNOWN; buffer_desc.SampleDesc.Count = 1; buffer_desc.SampleDesc.Quality = 0; buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; buffer_desc.Flags = D3D12_RESOURCE_FLAG_NONE; HRESULT hr = m_device->CreateCommittedResource( &upload_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&m_upload_buffer) ); dx12_utils::check_hresult(hr, "创建上传缓冲区"); }` | hr: ) { D3D12_HEAP_PROPERTIES upload_heap = {}; upload_heap.Type = D3D12_HEAP_TYPE_UPLOAD; upload_heap.CreationNodeMask = 1; upload_heap.VisibleNodeMask = 1; D3D12_RESOURCE_DESC buffer_desc = {}; buffer_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; buffer_desc.Alignment = 0; buffer_desc.Width = m_upload_size; buffer_desc.Height = 1; buffer_desc.DepthOrArraySize = 1; buffer_desc.MipLevels = 1; buffer_desc.Format = DXGI_FORMAT_UNKNOWN; buffer_desc.SampleDesc.Count = 1; buffer_desc.SampleDesc.Quality = 0; buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; buffer_desc.Flags = D3D12_RESOURCE_FLAG_NONE; HRESULT = m_device->CreateCommittedResource( &upload_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&m_upload_buffer) ); dx12_utils::check_hresult(hr, "创建上传缓冲区" | `void` | 未提供说明 |
| `HRESULT hr = m_device->CreateCommittedResource( &upload_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&m_upload_buffer) )` | upload_heap: &, D3D12_HEAP_FLAG_NONE: D3D12_HEAP_FLAG_NONE, buffer_desc: &, D3D12_RESOURCE_STATE_GENERIC_READ: D3D12_RESOURCE_STATE_GENERIC_READ, nullptr: nullptr, IID_PPV_ARGS(&m_upload_buffer): IID_PPV_ARGS(&m_upload_buffer) | `HRESULT hr = m_device->` | 未提供说明 |
| `dx12_utils::check_hresult(hr, "创建上传缓冲区")` | hr: hr, "创建上传缓冲区": "创建上传缓冲区" | `构造` | 未提供说明 |
| `void create_readback_buffer() { D3D12_HEAP_PROPERTIES readback_heap = {}; readback_heap.Type = D3D12_HEAP_TYPE_READBACK; readback_heap.CreationNodeMask = 1; readback_heap.VisibleNodeMask = 1; D3D12_RESOURCE_DESC buffer_desc = {}; buffer_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; buffer_desc.Alignment = 0; buffer_desc.Width = m_readback_size; buffer_desc.Height = 1; buffer_desc.DepthOrArraySize = 1; buffer_desc.MipLevels = 1; buffer_desc.Format = DXGI_FORMAT_UNKNOWN; buffer_desc.SampleDesc.Count = 1; buffer_desc.SampleDesc.Quality = 0; buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; buffer_desc.Flags = D3D12_RESOURCE_FLAG_NONE; HRESULT hr = m_device->CreateCommittedResource( &readback_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&m_readback_buffer) ); dx12_utils::check_hresult(hr, "创建回读缓冲区"); }` | hr: ) { D3D12_HEAP_PROPERTIES readback_heap = {}; readback_heap.Type = D3D12_HEAP_TYPE_READBACK; readback_heap.CreationNodeMask = 1; readback_heap.VisibleNodeMask = 1; D3D12_RESOURCE_DESC buffer_desc = {}; buffer_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; buffer_desc.Alignment = 0; buffer_desc.Width = m_readback_size; buffer_desc.Height = 1; buffer_desc.DepthOrArraySize = 1; buffer_desc.MipLevels = 1; buffer_desc.Format = DXGI_FORMAT_UNKNOWN; buffer_desc.SampleDesc.Count = 1; buffer_desc.SampleDesc.Quality = 0; buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; buffer_desc.Flags = D3D12_RESOURCE_FLAG_NONE; HRESULT = m_device->CreateCommittedResource( &readback_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&m_readback_buffer) ); dx12_utils::check_hresult(hr, "创建回读缓冲区" | `void` | 未提供说明 |
| `HRESULT hr = m_device->CreateCommittedResource( &readback_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&m_readback_buffer) )` | readback_heap: &, D3D12_HEAP_FLAG_NONE: D3D12_HEAP_FLAG_NONE, buffer_desc: &, D3D12_RESOURCE_STATE_COPY_DEST: D3D12_RESOURCE_STATE_COPY_DEST, nullptr: nullptr, IID_PPV_ARGS(&m_readback_buffer): IID_PPV_ARGS(&m_readback_buffer) | `HRESULT hr = m_device->` | 未提供说明 |
| `dx12_utils::check_hresult(hr, "创建回读缓冲区")` | hr: hr, "创建回读缓冲区": "创建回读缓冲区" | `构造` | 未提供说明 |

### `dx12_texture_staging_pool`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~dx12_texture_staging_pool()` | 无 | `析构` | 未提供说明 |
| `public: dx12_texture_staging_pool(ID3D12Device* device) : m_device(device) { print(MES::_log, "<DX12_Texture_Staging_Pool> 创建纹理暂存池"); }` | _log: ID3D12Device* device) : m_device(device) { print(MES::, "<DX12_Texture_Staging_Pool> 创建纹理暂存池": "<DX12_Texture_Staging_Pool> 创建纹理暂存池" | `public:` | 未提供说明 |
| `print(MES::_log, "<DX12_Texture_Staging_Pool> 创建纹理暂存池")` | _log: MES::, "<DX12_Texture_Staging_Pool> 创建纹理暂存池": "<DX12_Texture_Staging_Pool> 创建纹理暂存池" | `构造` | 未提供说明 |
| `print(MES::_log, "<DX12_Texture_Staging_Pool> 销毁纹理暂存池")` | _log: MES::, "<DX12_Texture_Staging_Pool> 销毁纹理暂存池": "<DX12_Texture_Staging_Pool> 销毁纹理暂存池" | `构造` | 未提供说明 |
| `std::shared_ptr<dx12_texture_staging> allocate( uint32_t width, uint32_t height, texture_format format = texture_format::r8g8b8a8_unorm, texture_staging_type type = texture_staging_type::bidirectional) { texture_staging_desc desc; desc.width = width; desc.height = height; desc.format = format; desc.staging_type = type; auto staging = std::make_shared<dx12_texture_staging>(m_device, desc); m_stagings.push_back(staging); return staging; }` | width: uint32_t, height: uint32_t, format: texture_format = texture_format::r8g8b8a8_unorm, staging: texture_staging_type type = texture_staging_type::bidirectional) { texture_staging_desc desc; desc.width = width; desc.height = height; desc.format = format; desc.staging_type = type; auto = std::make_shared<dx12_texture_staging>(m_device, staging: desc); m_stagings.push_back( | `std::shared_ptr<dx12_texture_staging>` | 未提供说明 |
| `m_stagings.push_back(staging)` | staging: staging | `m_stagings.` | 未提供说明 |
| `void reset() { m_stagings.clear(); print(MES::_log, "<DX12_Texture_Staging_Pool> 重置纹理暂存池"); }` | _log: ) { m_stagings.clear(); print(MES::, "<DX12_Texture_Staging_Pool> 重置纹理暂存池": "<DX12_Texture_Staging_Pool> 重置纹理暂存池" | `void` | 未提供说明 |
| `m_stagings.clear()` | 无 | `m_stagings.` | 未提供说明 |
| `print(MES::_log, "<DX12_Texture_Staging_Pool> 重置纹理暂存池")` | _log: MES::, "<DX12_Texture_Staging_Pool> 重置纹理暂存池": "<DX12_Texture_Staging_Pool> 重置纹理暂存池" | `构造` | 未提供说明 |
| `size_t get_count() const { return m_stagings.size(); }` | ) const { return m_stagings.size(: ) const { return m_stagings.size( | `size_t` | 未提供说明 |
| `return m_stagings.size()` | 无 | `return m_stagings.` | 未提供说明 |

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

