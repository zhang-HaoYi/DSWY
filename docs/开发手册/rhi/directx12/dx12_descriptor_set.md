# dx12_descriptor_set

> 模块文件：`include/rhi/directx12/dx12_descriptor_set.h`（声明） / 无独立 `.cpp`
> 职责：定义 dx12_descriptor_set_layout、dx12_descriptor_set、uav_view_slot、binding_data、dx12_descriptor_pool 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/directx12/dx12_descriptor_set.h` 的职责是：定义 dx12_descriptor_set_layout、dx12_descriptor_set、uav_view_slot、binding_data、dx12_descriptor_pool 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `dx12_descriptor_set_layout` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `dx12_descriptor_set` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `uav_view_slot` | 分配器复用时无法鉴别——由池退役清缓存纪律（P2-1）兜底 | 具体后端或调用方按接口使用 |
| `binding_data` | （raw 必须参与：同资源不同 raw ⇒ UAV 视图类型不同，跳过重建会留下陈旧视图） | 具体后端或调用方按接口使用 |
| `dx12_descriptor_pool` | 【V6】UAV 视图按槽位缓存：资源不变（含尺寸/raw/格式）时跳过 Create*View 重建 | 具体后端或调用方按接口使用 |
| `dx12_descriptor_manager` | 【V6】UAV 视图按槽位缓存：资源不变（含尺寸/raw/格式）时跳过 Create*View 重建 | 具体后端或调用方按接口使用 |

设计要点：

- `uav_view_slot`：分配器复用时无法鉴别——由池退役清缓存纪律（P2-1）兜底
- `binding_data`：（raw 必须参与：同资源不同 raw ⇒ UAV 视图类型不同，跳过重建会留下陈旧视图）

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/directx12/dx12_descriptor_set.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../descriptor_set.h` | 由源码声明引入 |
| `#include` | `dx12_resources.h` | 由源码声明引入 |
| `#include` | `dx12_staging_buffer.h` | 由源码声明引入 |
| `#include` | `dx12_texture_staging.h` | 由源码声明引入 |
| `#include` | `dx12_shader.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `rhi/debug/rhi_debug_config.h` | 宏层（永远编译）：R3 起本头**直接无条件**包含，供 `RHI_TRACE` 使用；关闭态不拉 `print.hpp` |
| `#include` | `d3d12.h` | 由源码声明引入 |
| `#include` | `dxgi1_6.h` | 由源码声明引入 |
| `#include` | `wrl/client.h` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `algorithm` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `map` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `dswy_rhi` 决定。

## 3. 类型定义

### `class dx12_descriptor_set_layout`

无公开字段。

### `class dx12_descriptor_set`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `return` | `return` | `见定义` | 未提供说明 |
| `uav_view_slot` | `struct` | `见定义` | 分配器复用时无法鉴别——由池退役清缓存纪律（P2-1）兜底 |

### `struct uav_view_slot`

分配器复用时无法鉴别——由池退役清缓存纪律（P2-1）兜底

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `kind` | `uint8_t` | `0` | 未提供说明 |
| `resource` | `const void*` | `nullptr` | 未提供说明 |
| `disc` | `uint64_t` | `0` | 未提供说明 |
| `raw` | `bool` | `false` | 未提供说明 |

### `struct binding_data`

（raw 必须参与：同资源不同 raw ⇒ UAV 视图类型不同，跳过重建会留下陈旧视图）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `type` | `descriptor_type` | `见定义` | 未提供说明 |
| `binding` | `uint32_t` | `见定义` | 未提供说明 |
| `array_element` | `uint32_t` | `见定义` | 未提供说明 |
| `buffer` | `dx12_buffer*` | `nullptr` | 未提供说明 |
| `staging_buffer` | `dx12_staging_buffer*` | `nullptr` | 未提供说明 |
| `texture` | `dx12_texture*` | `nullptr` | 未提供说明 |
| `texture_view` | `dx12_texture_view*` | `nullptr` | 未提供说明 |
| `sampler` | `dx12_sampler*` | `nullptr` | 未提供说明 |
| `raw` | `bool` | `false` | 来自 descriptor_write::raw：storage_buffer 建 raw UAV（RWByteAddressBuffer） |

### `class dx12_descriptor_pool`

【V6】UAV 视图按槽位缓存：资源不变（含尺寸/raw/格式）时跳过 Create*View 重建

无公开字段。

### `class dx12_descriptor_manager`

【V6】UAV 视图按槽位缓存：资源不变（含尺寸/raw/格式）时跳过 Create*View 重建

无公开字段。

## 4. API 参考

### `dx12_descriptor_set_layout`

继承关系：`public descriptor_set_layout`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~dx12_descriptor_set_layout() override` | 无 | `析构` | 未提供说明 |
| `public: dx12_descriptor_set_layout(ID3D12Device* device, const descriptor_set_layout_create_info& create_info) : m_device(device), m_create_info(create_info) { RHI_TRACE(info, "<DX12_Descriptor_Set_Layout> 创建描述符集布局"); count_descriptor_types(); }` | device: ID3D12Device*, _log: const descriptor_set_layout_create_info& create_info) : m_device(device), m_create_info(create_info) { RHI_TRACE(info, "<DX12_Descriptor_Set_Layout> 创建描述符集布局"); count_descriptor_types(: "<DX12_Descriptor_Set_Layout> 创建描述符集布局"); count_descriptor_types( | `public:` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_Descriptor_Set_Layout> 创建描述符集布局")` | _log: MES::, "<DX12_Descriptor_Set_Layout> 创建描述符集布局": "<DX12_Descriptor_Set_Layout> 创建描述符集布局" | `构造` | 未提供说明 |
| `count_descriptor_types()` | 无 | `构造` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_Descriptor_Set_Layout> 销毁描述符集布局")` | _log: MES::, "<DX12_Descriptor_Set_Layout> 销毁描述符集布局": "<DX12_Descriptor_Set_Layout> 销毁描述符集布局" | `构造` | 未提供说明 |
| `const descriptor_set_layout_create_info& get_create_info() const override { return m_create_info; }` | 无 | `const descriptor_set_layout_create_info&` | 未提供说明 |
| `uint32_t get_cbv_srv_uav_count() const { return m_cbv_srv_uav_count; }` | 无 | `uint32_t` | 未提供说明 |
| `uint32_t get_sampler_count() const { return m_sampler_count; }` | 无 | `uint32_t` | 未提供说明 |
| `private: void count_descriptor_types() { m_cbv_srv_uav_count = 0; m_sampler_count = 0; for (const auto& binding : m_create_info.bindings) { switch (binding.type) { case descriptor_type::uniform_buffer: case descriptor_type::storage_buffer: case descriptor_type::sampled_image: case descriptor_type::storage_image: case descriptor_type::uniform_texel_buffer: case descriptor_type::storage_texel_buffer: m_cbv_srv_uav_count += binding.count; break; case descriptor_type::combined_image_sampler: m_cbv_srv_uav_count += binding.count; m_sampler_count += binding.count; break; case descriptor_type::input_attachment: m_cbv_srv_uav_count += binding.count; break; } } }` | m_sampler_count: ) { m_cbv_srv_uav_count = 0; = 0; for (const auto& binding : m_create_info.bindings) { switch (binding.type | `private: void` | 未提供说明 |

### `dx12_descriptor_set`

继承关系：`public descriptor_set`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~dx12_descriptor_set() override` | 无 | `析构` | 未提供说明 |
| `if (tex_ptr && *tex_ptr)` | tex_ptr: tex_ptr && * | `构造` | 未提供说明 |
| `} else if (std::holds_alternative<std::unique_ptr<sampler>*>(write.resource))` | std::holds_alternative<std::unique_ptr<sampler>*>(write.resource): std::holds_alternative<std::unique_ptr<sampler>*>(write.resource) | `} else` | 未提供说明 |
| `m_bindings[write.binding] = std::move(data); } update_descriptor_heaps()` | data); } update_descriptor_heaps(: data); } update_descriptor_heaps( | `m_bindings[write.binding] =` | 未提供说明 |
| `} void copy_from([[maybe_unused]] const descriptor_set& src, [[maybe_unused]] const std::vector<descriptor_copy>& copies) override { RHI_TRACE(info, "<DX12_Descriptor_Set> copy_from 暂未实现")` | src: [[maybe_unused]] const descriptor_set&, _war: [[maybe_unused]] const std::vector<descriptor_copy>& copies) override { RHI_TRACE(info, "<DX12_Descriptor_Set> copy_from 暂未实现": "<DX12_Descriptor_Set> copy_from 暂未实现" | `} void` | 未提供说明 |
| `} descriptor_set_layout* get_layout() const override { return m_layout` | 无 | `} descriptor_set_layout*` | 未提供说明 |
| `} ID3D12DescriptorHeap* get_cbv_srv_uav_heap() const { return m_cbv_srv_uav_heap.Get()` | ) const { return m_cbv_srv_uav_heap.Get(: ) const { return m_cbv_srv_uav_heap.Get( | `} ID3D12DescriptorHeap*` | 未提供说明 |
| `} ID3D12DescriptorHeap* get_sampler_heap() const { return m_sampler_heap.Get()` | ) const { return m_sampler_heap.Get(: ) const { return m_sampler_heap.Get( | `} ID3D12DescriptorHeap*` | 未提供说明 |
| `} D3D12_GPU_DESCRIPTOR_HANDLE get_cbv_srv_uav_gpu_handle() const { if (m_cbv_srv_uav_heap) { return m_cbv_srv_uav_heap->GetGPUDescriptorHandleForHeapStart(); }` | ) const { if (m_cbv_srv_uav_heap) { return m_cbv_srv_uav_heap->GetGPUDescriptorHandleForHeapStart(: ) const { if (m_cbv_srv_uav_heap) { return m_cbv_srv_uav_heap->GetGPUDescriptorHandleForHeapStart( | `} D3D12_GPU_DESCRIPTOR_HANDLE` | 未提供说明 |
| `void bind_to_command_list(ID3D12GraphicsCommandList* cmd_list, uint32_t root_param_offset = 0, bool is_compute = false) { if (m_cbv_srv_uav_heap) { ID3D12DescriptorHeap* heaps[] = { m_cbv_srv_uav_heap.Get() }; cmd_list->SetDescriptorHeaps(1, heaps); if (is_compute) { cmd_list->SetComputeRootDescriptorTable(root_param_offset, m_cbv_srv_uav_heap->GetGPUDescriptorHandleForHeapStart()); } else { cmd_list->SetGraphicsRootDescriptorTable(root_param_offset, m_cbv_srv_uav_heap->GetGPUDescriptorHandleForHeapStart()); }` | cmd_list: ID3D12GraphicsCommandList*, root_param_offset: uint32_t = 0, heaps: bool is_compute = false) { if (m_cbv_srv_uav_heap) { ID3D12DescriptorHeap* heaps[] = { m_cbv_srv_uav_heap.Get() }; cmd_list->SetDescriptorHeaps(1, heaps); if (is_compute) { cmd_list->SetComputeRootDescriptorTable(root_param_offset, m_cbv_srv_uav_heap->GetGPUDescriptorHandleForHeapStart()); } else { cmd_list->SetGraphicsRootDescriptorTable(root_param_offset, m_cbv_srv_uav_heap->GetGPUDescriptorHandleForHeapStart() | `void` | 未提供说明 |
| `} if (m_sampler_heap)` | m_sampler_heap: m_sampler_heap | `}` | 未提供说明 |
| `} void create_descriptor_heaps(dx12_descriptor_set_layout* layout)` | layout: dx12_descriptor_set_layout* | `} void` | 未提供说明 |
| `void create_descriptor_heaps_from_generic(descriptor_set_layout* layout) { if (!layout) { RHI_TRACE(info, "<DX12_Descriptor_Set> 布局为空"); return; } const auto& layout_info = layout->get_create_info(); uint32_t cbv_srv_uav_count = 0; uint32_t sampler_count = 0; for (const auto& binding : layout_info.bindings) { switch (binding.type) { case descriptor_type::uniform_buffer: case descriptor_type::storage_buffer: case descriptor_type::sampled_image: case descriptor_type::storage_image: case descriptor_type::uniform_texel_buffer: case descriptor_type::storage_texel_buffer: cbv_srv_uav_count += binding.count; break; case descriptor_type::combined_image_sampler: cbv_srv_uav_count += binding.count; sampler_count += binding.count; break; case descriptor_type::input_attachment: cbv_srv_uav_count += binding.count; break; default: break; } } RHI_TRACE(info, "<DX12_Descriptor_Set> 从通用布局创建描述符堆: CBV_SRV_UAV=" + std::to_string(cbv_srv_uav_count) + ", Sampler=" + std::to_string(sampler_count)); if (cbv_srv_uav_count > 0) { D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {}; heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; heap_desc.NumDescriptors = cbv_srv_uav_count; heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE; heap_desc.NodeMask = 0; HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_cbv_srv_uav_heap)); if (FAILED(hr)) { RHI_TRACE(info, "<DX12_Descriptor_Set> 创建CBV_SRV_UAV描述符堆失败"); } else { RHI_TRACE(info, "<DX12_Descriptor_Set> CBV_SRV_UAV描述符堆创建成功"); } m_cbv_srv_uav_increment = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV); }` | _err: descriptor_set_layout* layout) { if (!layout) { print(MES::, m_cbv_srv_uav_increment: "<DX12_Descriptor_Set> 布局为空"); return; } const auto& layout_info = layout->get_create_info(); uint32_t cbv_srv_uav_count = 0; uint32_t sampler_count = 0; for (const auto& binding : layout_info.bindings) { switch (binding.type) { case descriptor_type::uniform_buffer: case descriptor_type::storage_buffer: case descriptor_type::sampled_image: case descriptor_type::storage_image: case descriptor_type::uniform_texel_buffer: case descriptor_type::storage_texel_buffer: cbv_srv_uav_count += binding.count; break; case descriptor_type::combined_image_sampler: cbv_srv_uav_count += binding.count; sampler_count += binding.count; break; case descriptor_type::input_attachment: cbv_srv_uav_count += binding.count; break; default: break; } } RHI_TRACE(info, "<DX12_Descriptor_Set> 从通用布局创建描述符堆: CBV_SRV_UAV=" + std::to_string(cbv_srv_uav_count) + ", Sampler=" + std::to_string(sampler_count)); if (cbv_srv_uav_count > 0) { D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {}; heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; heap_desc.NumDescriptors = cbv_srv_uav_count; heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE; heap_desc.NodeMask = 0; HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_cbv_srv_uav_heap)); if (FAILED(hr)) { RHI_TRACE(info, "<DX12_Descriptor_Set> 创建CBV_SRV_UAV描述符堆失败"); } else { RHI_TRACE(info, "<DX12_Descriptor_Set> CBV_SRV_UAV描述符堆创建成功"); } = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV | `void` | 未提供说明 |
| `if (sampler_count > 0)` | sampler_count > 0: sampler_count > 0 | `构造` | 未提供说明 |
| `} void update_descriptor_heaps()` | 无 | `} void` | 未提供说明 |
| `void invalidate_uav_slot(UINT slot)` | slot: UINT | `void` | 未提供说明 |
| `public: dx12_descriptor_set(ID3D12Device* device, descriptor_set_layout* layout) : m_device(device), m_layout(layout) { RHI_TRACE(info, "<DX12_Descriptor_Set> 创建描述符集"); auto* dx12_layout = dynamic_cast<dx12_descriptor_set_layout*>(layout); if (dx12_layout) { create_descriptor_heaps(dx12_layout); } else { create_descriptor_heaps_from_generic(layout); } }` | device: ID3D12Device*, _log: descriptor_set_layout* layout) : m_device(device), m_layout(layout) { print(MES::, dx12_layout: "<DX12_Descriptor_Set> 创建描述符集"); auto* = dynamic_cast<dx12_descriptor_set_layout*>(layout); if (dx12_layout) { create_descriptor_heaps(dx12_layout); } else { create_descriptor_heaps_from_generic(layout | `public:` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_Descriptor_Set> 创建描述符集")` | _log: MES::, "<DX12_Descriptor_Set> 创建描述符集": "<DX12_Descriptor_Set> 创建描述符集" | `构造` | 未提供说明 |
| `create_descriptor_heaps(dx12_layout)` | dx12_layout: dx12_layout | `构造` | 未提供说明 |
| `create_descriptor_heaps_from_generic(layout)` | layout: layout | `构造` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_Descriptor_Set> 销毁描述符集")` | _log: MES::, "<DX12_Descriptor_Set> 销毁描述符集": "<DX12_Descriptor_Set> 销毁描述符集" | `构造` | 未提供说明 |
| `void write(const std::vector<descriptor_write>& writes) override { RHI_TRACE(verbose, "<DX12_DS> write 被调用, 写入数量=" + std::to_string(writes.size())); for (const auto& write : writes) { binding_data data; data.type = write.type; data.binding = write.binding; data.array_element = write.array_element; data.raw = write.raw; if (std::holds_alternative<std::unique_ptr<buffer>*>(write.resource)) { auto* buf_ptr = std::get<std::unique_ptr<buffer>*>(write.resource); if (buf_ptr && *buf_ptr) { data.buffer = dynamic_cast<dx12_buffer*>(buf_ptr->get()); if (!data.buffer) { data.staging_buffer = dynamic_cast<dx12_staging_buffer*>(buf_ptr->get()); RHI_TRACE(verbose, "<DX12_DS> 绑定 staging_buffer 到 binding=" + std::to_string(write.binding)); } else { RHI_TRACE(verbose, "<DX12_DS> 绑定 dx12_buffer 到 binding=" + std::to_string(write.binding)); } } } else if (std::holds_alternative<std::shared_ptr<buffer>*>(write.resource)) { auto* buf_ptr = std::get<std::shared_ptr<buffer>*>(write.resource); if (buf_ptr && *buf_ptr) { data.buffer = dynamic_cast<dx12_buffer*>(buf_ptr->get()); if (!data.buffer) { data.staging_buffer = dynamic_cast<dx12_staging_buffer*>(buf_ptr->get()); RHI_TRACE(verbose, "<DX12_DS> 绑定 staging_buffer(shared) 到 binding=" + std::to_string(write.binding)); } else { RHI_TRACE(verbose, "<DX12_DS> 绑定 dx12_buffer(shared) 到 binding=" + std::to_string(write.binding)); } } } else if (std::holds_alternative<std::unique_ptr<texture>*>(write.resource)) { auto* tex_ptr = std::get<std::unique_ptr<texture>*>(write.resource); if (tex_ptr && *tex_ptr) { data.texture = dynamic_cast<dx12_texture*>(tex_ptr->get()); if (!data.texture) { data.texture_view = dynamic_cast<dx12_texture_view*>(tex_ptr->get()); } } } else if (std::holds_alternative<std::unique_ptr<sampler>*>(write.resource)) { auto* samp_ptr = std::get<std::unique_ptr<sampler>*>(write.resource); if (samp_ptr && *samp_ptr) { data.sampler = dynamic_cast<dx12_sampler*>(samp_ptr->get()); } } m_bindings[write.binding] = std::move(data); } update_descriptor_heaps(); }` | _log: const std::vector<descriptor_write>& writes) override { print(MES::, "<DX12_DS> write 被调用: "<DX12_DS> write 被调用, m_bindings: 写入数量=" + std::to_string(writes.size())); for (const auto& write : writes) { binding_data data; data.type = write.type; data.binding = write.binding; data.array_element = write.array_element; data.raw = write.raw; if (std::holds_alternative<std::unique_ptr<buffer>*>(write.resource)) { auto* buf_ptr = std::get<std::unique_ptr<buffer>*>(write.resource); if (buf_ptr && *buf_ptr) { data.buffer = dynamic_cast<dx12_buffer*>(buf_ptr->get()); if (!data.buffer) { data.staging_buffer = dynamic_cast<dx12_staging_buffer*>(buf_ptr->get()); RHI_TRACE(verbose, "<DX12_DS> 绑定 staging_buffer 到 binding=" + std::to_string(write.binding)); } else { RHI_TRACE(verbose, "<DX12_DS> 绑定 dx12_buffer 到 binding=" + std::to_string(write.binding)); } } } else if (std::holds_alternative<std::shared_ptr<buffer>*>(write.resource)) { auto* buf_ptr = std::get<std::shared_ptr<buffer>*>(write.resource); if (buf_ptr && *buf_ptr) { data.buffer = dynamic_cast<dx12_buffer*>(buf_ptr->get()); if (!data.buffer) { data.staging_buffer = dynamic_cast<dx12_staging_buffer*>(buf_ptr->get()); RHI_TRACE(verbose, "<DX12_DS> 绑定 staging_buffer(shared) 到 binding=" + std::to_string(write.binding)); } else { RHI_TRACE(verbose, "<DX12_DS> 绑定 dx12_buffer(shared) 到 binding=" + std::to_string(write.binding)); } } } else if (std::holds_alternative<std::unique_ptr<texture>*>(write.resource)) { auto* tex_ptr = std::get<std::unique_ptr<texture>*>(write.resource); if (tex_ptr && *tex_ptr) { data.texture = dynamic_cast<dx12_texture*>(tex_ptr->get()); if (!data.texture) { data.texture_view = dynamic_cast<dx12_texture_view*>(tex_ptr->get()); } } } else if (std::holds_alternative<std::unique_ptr<sampler>*>(write.resource)) { auto* samp_ptr = std::get<std::unique_ptr<sampler>*>(write.resource); if (samp_ptr && *samp_ptr) { data.sampler = dynamic_cast<dx12_sampler*>(samp_ptr->get()); } } m_bindings[write.binding] = std::move(data); } update_descriptor_heaps( | `void` | 未提供说明 |
| `RHI_TRACE(verbose, "<DX12_DS> write 被调用, 写入数量=" + std::to_string(writes.size()))` | _log: MES::, "<DX12_DS> write 被调用: "<DX12_DS> write 被调用, 写入数量: 写入数量 = " + std::to_string(writes.size()) | `构造` | 未提供说明 |
| `RHI_TRACE(verbose, "<DX12_DS> 绑定 staging_buffer 到 binding=" + std::to_string(write.binding))` | _log: MES::, binding: "<DX12_DS> 绑定 staging_buffer 到 = " + std::to_string(write.binding) | `构造` | 未提供说明 |
| `RHI_TRACE(verbose, "<DX12_DS> 绑定 dx12_buffer 到 binding=" + std::to_string(write.binding))` | _log: MES::, binding: "<DX12_DS> 绑定 dx12_buffer 到 = " + std::to_string(write.binding) | `构造` | 未提供说明 |
| `RHI_TRACE(verbose, "<DX12_DS> 绑定 staging_buffer(shared) 到 binding=" + std::to_string(write.binding))` | _log: MES::, binding: "<DX12_DS> 绑定 staging_buffer(shared) 到 = " + std::to_string(write.binding) | `构造` | 未提供说明 |
| `RHI_TRACE(verbose, "<DX12_DS> 绑定 dx12_buffer(shared) 到 binding=" + std::to_string(write.binding))` | _log: MES::, binding: "<DX12_DS> 绑定 dx12_buffer(shared) 到 = " + std::to_string(write.binding) | `构造` | 未提供说明 |
| `m_bindings[write.binding] = std::move(data)` | data: data | `m_bindings[write.binding] =` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_Descriptor_Set> copy_from 暂未实现")` | _war: MES::, "<DX12_Descriptor_Set> copy_from 暂未实现": "<DX12_Descriptor_Set> copy_from 暂未实现" | `构造` | 未提供说明 |
| `return m_cbv_srv_uav_heap.Get()` | 无 | `return m_cbv_srv_uav_heap.` | 未提供说明 |
| `return m_cbv_srv_uav_heap->GetGPUDescriptorHandleForHeapStart()` | 无 | `return m_cbv_srv_uav_heap->` | 未提供说明 |
| `D3D12_GPU_DESCRIPTOR_HANDLE get_sampler_gpu_handle() const { if (m_sampler_heap) { return m_sampler_heap->GetGPUDescriptorHandleForHeapStart(); } return {}; }` | ) const { if (m_sampler_heap) { return m_sampler_heap->GetGPUDescriptorHandleForHeapStart(: ) const { if (m_sampler_heap) { return m_sampler_heap->GetGPUDescriptorHandleForHeapStart( | `D3D12_GPU_DESCRIPTOR_HANDLE` | 未提供说明 |
| `cmd_list->SetDescriptorHeaps(1, heaps)` | 1: 1, heaps: heaps | `cmd_list->` | 未提供说明 |
| `cmd_list->SetComputeRootDescriptorTable(root_param_offset, m_cbv_srv_uav_heap->GetGPUDescriptorHandleForHeapStart())` | root_param_offset: root_param_offset, m_cbv_srv_uav_heap->GetGPUDescriptorHandleForHeapStart(): m_cbv_srv_uav_heap->GetGPUDescriptorHandleForHeapStart() | `cmd_list->` | 未提供说明 |
| `cmd_list->SetGraphicsRootDescriptorTable(root_param_offset, m_cbv_srv_uav_heap->GetGPUDescriptorHandleForHeapStart())` | root_param_offset: root_param_offset, m_cbv_srv_uav_heap->GetGPUDescriptorHandleForHeapStart(): m_cbv_srv_uav_heap->GetGPUDescriptorHandleForHeapStart() | `cmd_list->` | 未提供说明 |
| `cmd_list->SetComputeRootDescriptorTable(root_param_offset + 1, m_sampler_heap->GetGPUDescriptorHandleForHeapStart())` | root_param_offset + 1: root_param_offset + 1, m_sampler_heap->GetGPUDescriptorHandleForHeapStart(): m_sampler_heap->GetGPUDescriptorHandleForHeapStart() | `cmd_list->` | 未提供说明 |
| `cmd_list->SetGraphicsRootDescriptorTable(root_param_offset + 1, m_sampler_heap->GetGPUDescriptorHandleForHeapStart())` | root_param_offset + 1: root_param_offset + 1, m_sampler_heap->GetGPUDescriptorHandleForHeapStart(): m_sampler_heap->GetGPUDescriptorHandleForHeapStart() | `cmd_list->` | 未提供说明 |
| `private: void create_descriptor_heaps(dx12_descriptor_set_layout* layout) { uint32_t cbv_srv_uav_count = layout->get_cbv_srv_uav_count(); uint32_t sampler_count = layout->get_sampler_count(); if (cbv_srv_uav_count > 0) { D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {}; heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; heap_desc.NumDescriptors = cbv_srv_uav_count; heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE; heap_desc.NodeMask = 0; HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_cbv_srv_uav_heap)); if (FAILED(hr)) { RHI_TRACE(info, "<DX12_Descriptor_Set> 创建CBV_SRV_UAV描述符堆失败"); } m_cbv_srv_uav_increment = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV); } if (sampler_count > 0) { D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {}; heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER; heap_desc.NumDescriptors = sampler_count; heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE; heap_desc.NodeMask = 0; HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_sampler_heap)); if (FAILED(hr)) { RHI_TRACE(info, "<DX12_Descriptor_Set> 创建Sampler描述符堆失败"); } m_sampler_increment = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER); } }` | m_sampler_increment: dx12_descriptor_set_layout* layout) { uint32_t cbv_srv_uav_count = layout->get_cbv_srv_uav_count(); uint32_t sampler_count = layout->get_sampler_count(); if (cbv_srv_uav_count > 0) { D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {}; heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; heap_desc.NumDescriptors = cbv_srv_uav_count; heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE; heap_desc.NodeMask = 0; HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_cbv_srv_uav_heap)); if (FAILED(hr)) { RHI_TRACE(info, "<DX12_Descriptor_Set> 创建CBV_SRV_UAV描述符堆失败"); } m_cbv_srv_uav_increment = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV); } if (sampler_count > 0) { D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {}; heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER; heap_desc.NumDescriptors = sampler_count; heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE; heap_desc.NodeMask = 0; HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_sampler_heap)); if (FAILED(hr)) { RHI_TRACE(info, "<DX12_Descriptor_Set> 创建Sampler描述符堆失败"); } = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER | `private: void` | TODO(Task 9 延后)：描述符堆增量分配/池化——当前每个 set 独立创建 shader-visible 堆， 对齐原生模型应为 device 级大堆 + 槽位增量分配（ring allocator）+ 视图缓存表 |
| `uint32_t cbv_srv_uav_count = layout->get_cbv_srv_uav_count()` | 无 | `uint32_t cbv_srv_uav_count = layout->` | 未提供说明 |
| `uint32_t sampler_count = layout->get_sampler_count()` | 无 | `uint32_t sampler_count = layout->` | 未提供说明 |
| `HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_cbv_srv_uav_heap))` | heap_desc: &, IID_PPV_ARGS(&m_cbv_srv_uav_heap): IID_PPV_ARGS(&m_cbv_srv_uav_heap) | `HRESULT hr = m_device->` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_Descriptor_Set> 创建CBV_SRV_UAV描述符堆失败")` | _err: MES::, "<DX12_Descriptor_Set> 创建CBV_SRV_UAV描述符堆失败": "<DX12_Descriptor_Set> 创建CBV_SRV_UAV描述符堆失败" | `构造` | 未提供说明 |
| `m_cbv_srv_uav_increment = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV)` | D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV: D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV | `m_cbv_srv_uav_increment = m_device->` | 未提供说明 |
| `HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_sampler_heap))` | heap_desc: &, IID_PPV_ARGS(&m_sampler_heap): IID_PPV_ARGS(&m_sampler_heap) | `HRESULT hr = m_device->` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_Descriptor_Set> 创建Sampler描述符堆失败")` | _err: MES::, "<DX12_Descriptor_Set> 创建Sampler描述符堆失败": "<DX12_Descriptor_Set> 创建Sampler描述符堆失败" | `构造` | 未提供说明 |
| `m_sampler_increment = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER)` | D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER: D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER | `m_sampler_increment = m_device->` | 未提供说明 |
| `void create_descriptor_heaps_from_generic(descriptor_set_layout* layout) { if (!layout) { RHI_TRACE(info, "<DX12_Descriptor_Set> 布局为空"); return; } const auto& layout_info = layout->get_create_info(); uint32_t cbv_srv_uav_count = 0; uint32_t sampler_count = 0; for (const auto& binding : layout_info.bindings) { switch (binding.type) { case descriptor_type::uniform_buffer: case descriptor_type::storage_buffer: case descriptor_type::sampled_image: case descriptor_type::storage_image: case descriptor_type::uniform_texel_buffer: case descriptor_type::storage_texel_buffer: cbv_srv_uav_count += binding.count; break; case descriptor_type::combined_image_sampler: cbv_srv_uav_count += binding.count; sampler_count += binding.count; break; case descriptor_type::input_attachment: cbv_srv_uav_count += binding.count; break; default: break; } } RHI_TRACE(info, "<DX12_Descriptor_Set> 从通用布局创建描述符堆: CBV_SRV_UAV=" + std::to_string(cbv_srv_uav_count) + ", Sampler=" + std::to_string(sampler_count)); if (cbv_srv_uav_count > 0) { D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {}; heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; heap_desc.NumDescriptors = cbv_srv_uav_count; heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE; heap_desc.NodeMask = 0; HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_cbv_srv_uav_heap)); if (FAILED(hr)) { RHI_TRACE(info, "<DX12_Descriptor_Set> 创建CBV_SRV_UAV描述符堆失败"); } else { RHI_TRACE(info, "<DX12_Descriptor_Set> CBV_SRV_UAV描述符堆创建成功"); } m_cbv_srv_uav_increment = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV); } if (sampler_count > 0) { D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {}; heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER; heap_desc.NumDescriptors = sampler_count; heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE; heap_desc.NodeMask = 0; HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_sampler_heap)); if (FAILED(hr)) { RHI_TRACE(info, "<DX12_Descriptor_Set> 创建Sampler描述符堆失败"); } m_sampler_increment = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER); } }` | _err: descriptor_set_layout* layout) { if (!layout) { print(MES::, m_sampler_increment: "<DX12_Descriptor_Set> 布局为空"); return; } const auto& layout_info = layout->get_create_info(); uint32_t cbv_srv_uav_count = 0; uint32_t sampler_count = 0; for (const auto& binding : layout_info.bindings) { switch (binding.type) { case descriptor_type::uniform_buffer: case descriptor_type::storage_buffer: case descriptor_type::sampled_image: case descriptor_type::storage_image: case descriptor_type::uniform_texel_buffer: case descriptor_type::storage_texel_buffer: cbv_srv_uav_count += binding.count; break; case descriptor_type::combined_image_sampler: cbv_srv_uav_count += binding.count; sampler_count += binding.count; break; case descriptor_type::input_attachment: cbv_srv_uav_count += binding.count; break; default: break; } } RHI_TRACE(info, "<DX12_Descriptor_Set> 从通用布局创建描述符堆: CBV_SRV_UAV=" + std::to_string(cbv_srv_uav_count) + ", Sampler=" + std::to_string(sampler_count)); if (cbv_srv_uav_count > 0) { D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {}; heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; heap_desc.NumDescriptors = cbv_srv_uav_count; heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE; heap_desc.NodeMask = 0; HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_cbv_srv_uav_heap)); if (FAILED(hr)) { RHI_TRACE(info, "<DX12_Descriptor_Set> 创建CBV_SRV_UAV描述符堆失败"); } else { RHI_TRACE(info, "<DX12_Descriptor_Set> CBV_SRV_UAV描述符堆创建成功"); } m_cbv_srv_uav_increment = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV); } if (sampler_count > 0) { D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {}; heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER; heap_desc.NumDescriptors = sampler_count; heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE; heap_desc.NodeMask = 0; HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_sampler_heap)); if (FAILED(hr)) { RHI_TRACE(info, "<DX12_Descriptor_Set> 创建Sampler描述符堆失败"); } = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER | `void` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_Descriptor_Set> 布局为空")` | _err: MES::, "<DX12_Descriptor_Set> 布局为空": "<DX12_Descriptor_Set> 布局为空" | `构造` | 未提供说明 |
| `const auto& layout_info = layout->get_create_info()` | 无 | `const auto& layout_info = layout->` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_Descriptor_Set> 从通用布局创建描述符堆: CBV_SRV_UAV=" + std::to_string(cbv_srv_uav_count) + ", Sampler=" + std::to_string(sampler_count))` | _log: MES::, CBV_SRV_UAV: "<DX12_Descriptor_Set> 从通用布局创建描述符堆: = " + std::to_string(cbv_srv_uav_count) + ", Sampler: Sampler = " + std::to_string(sampler_count) | `构造` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_Descriptor_Set> CBV_SRV_UAV描述符堆创建成功")` | _log: MES::, "<DX12_Descriptor_Set> CBV_SRV_UAV描述符堆创建成功": "<DX12_Descriptor_Set> CBV_SRV_UAV描述符堆创建成功" | `构造` | 未提供说明 |
| `void update_descriptor_heaps() { const uint64_t fp = compute_binding_fingerprint(); if (fp == m_last_update_fingerprint) { RHI_TRACE(verbose, "<DX12_DS> 绑定资源未变化，跳过描述符堆重写"); return; } m_last_update_fingerprint = fp; uint32_t cbv_srv_uav_index = 0; uint32_t sampler_index = 0; uint32_t storage_buf_created = 0; uint32_t storage_buf_skipped = 0; std::vector<std::pair<uint32_t, binding_data>> sorted_bindings(m_bindings.begin(), m_bindings.end()); std::sort(sorted_bindings.begin(), sorted_bindings.end(), [](const auto& a, const auto& b) { return a.first < b.first; }); for (const auto& [binding, data] : sorted_bindings) { switch (data.type) { case descriptor_type::uniform_buffer: if (data.buffer && m_cbv_srv_uav_heap) { D3D12_CONSTANT_BUFFER_VIEW_DESC cbv_desc = {}; cbv_desc.BufferLocation = data.buffer->get_gpu_address(); cbv_desc.SizeInBytes = static_cast<UINT>(data.buffer->get_size()); D3D12_CPU_DESCRIPTOR_HANDLE handle = m_cbv_srv_uav_heap->GetCPUDescriptorHandleForHeapStart(); handle.ptr += cbv_srv_uav_index * m_cbv_srv_uav_increment; m_device->CreateConstantBufferView(&cbv_desc, handle); invalidate_uav_slot(cbv_srv_uav_index); cbv_srv_uav_index++; } break; case descriptor_type::storage_buffer: if (m_cbv_srv_uav_heap) { ID3D12Resource* gpu_resource = nullptr; D3D12_GPU_VIRTUAL_ADDRESS gpu_address = 0; size_t buffer_size = 0; if (data.buffer) { gpu_resource = data.buffer->get_resource(); gpu_address = data.buffer->get_gpu_address(); buffer_size = data.buffer->get_size(); RHI_TRACE(verbose, "<DX12_DS> storage_buffer from dx12_buffer: binding=" + std::to_string(binding) + " size=" + std::to_string(buffer_size)); } else if (data.staging_buffer) { gpu_resource = data.staging_buffer->get_gpu_buffer(); gpu_address = data.staging_buffer->get_gpu_address(); buffer_size = data.staging_buffer->get_size(); RHI_TRACE(verbose, "<DX12_DS> storage_buffer from staging_buffer: binding=" + std::to_string(binding) + " size=" + std::to_string(buffer_size)); } else { RHI_TRACE(info, "<DX12_DS> storage_buffer 无效: binding=" + std::to_string(binding) + " buffer=nullptr staging=nullptr"); } if (gpu_resource && gpu_address) { const UINT uav_slot = cbv_srv_uav_index; const bool view_reusable = uav_slot_reusable( uav_slot, 1, gpu_resource, static_cast<uint64_t>(buffer_size), data.raw); if (view_reusable) { cbv_srv_uav_index++; break; } D3D12_UNORDERED_ACCESS_VIEW_DESC uav_desc = {}; uav_desc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER; uav_desc.Buffer.FirstElement = 0; if (data.raw) { uav_desc.Format = DXGI_FORMAT_R32_TYPELESS; uav_desc.Buffer.NumElements = static_cast<UINT>(buffer_size / 4); uav_desc.Buffer.StructureByteStride = 0; uav_desc.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW; } else { uav_desc.Format = DXGI_FORMAT_UNKNOWN; uav_desc.Buffer.NumElements = static_cast<UINT>(buffer_size / 4); uav_desc.Buffer.StructureByteStride = sizeof(float); uav_desc.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_NONE; } D3D12_CPU_DESCRIPTOR_HANDLE handle = m_cbv_srv_uav_heap->GetCPUDescriptorHandleForHeapStart(); handle.ptr += cbv_srv_uav_index * m_cbv_srv_uav_increment; m_device->CreateUnorderedAccessView(gpu_resource, nullptr, &uav_desc, handle); remember_uav_slot(uav_slot, 1, gpu_resource, static_cast<uint64_t>(buffer_size), data.raw); cbv_srv_uav_index++; storage_buf_created++; RHI_TRACE(verbose, "<DX12_DS> UAV创建成功: binding=" + std::to_string(binding) + " index=" + std::to_string(cbv_srv_uav_index - 1) + " NumElements=" + std::to_string(uav_desc.Buffer.NumElements) + (data.raw ? " (raw)" : "")); } else { storage_buf_skipped++; invalidate_uav_slot(cbv_srv_uav_index); RHI_TRACE(info, "<DX12_DS> UAV跳过! binding=" + std::to_string(binding) + " res=" + (gpu_resource ? "valid" : "NULL") + " addr=" + (gpu_address ? "valid" : "ZERO")); } } break; case descriptor_type::sampled_image: case descriptor_type::combined_image_sampler: if (data.texture && m_cbv_srv_uav_heap) { D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc = {}; srv_desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; srv_desc.Format = dx12_utils::to_dxgi_format(data.texture->get_format()); srv_desc.ViewDimension = get_srv_dimension(data.texture->get_type()); srv_desc.Texture2D.MipLevels = data.texture->get_mip_levels(); D3D12_CPU_DESCRIPTOR_HANDLE handle = m_cbv_srv_uav_heap->GetCPUDescriptorHandleForHeapStart(); handle.ptr += cbv_srv_uav_index * m_cbv_srv_uav_increment; m_device->CreateShaderResourceView(data.texture->get_resource(), &srv_desc, handle); invalidate_uav_slot(cbv_srv_uav_index); cbv_srv_uav_index++; } if (data.sampler && m_sampler_heap) { D3D12_CPU_DESCRIPTOR_HANDLE handle = m_sampler_heap->GetCPUDescriptorHandleForHeapStart(); handle.ptr += sampler_index * m_sampler_increment; m_device->CreateSampler(&data.sampler->get_desc(), handle); sampler_index++; } break; case descriptor_type::storage_image: if (m_cbv_srv_uav_heap) { ID3D12Resource* tex_resource = nullptr; texture_format tex_format = texture_format::r8g8b8a8_unorm; if (data.texture) { tex_resource = data.texture->get_resource(); tex_format = data.texture->get_format(); } else if (data.texture_view) { tex_resource = data.texture_view->get_resource(); tex_format = data.texture_view->get_format(); } if (tex_resource) { const UINT uav_slot = cbv_srv_uav_index; const uint64_t tex_disc = static_cast<uint64_t>(dx12_utils::to_dxgi_format(tex_format)); if (uav_slot_reusable(uav_slot, 2, tex_resource, tex_disc, false)) { cbv_srv_uav_index++; break; } D3D12_UNORDERED_ACCESS_VIEW_DESC uav_desc = {}; uav_desc.Format = dx12_utils::to_dxgi_format(tex_format); uav_desc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D; uav_desc.Texture2D.MipSlice = 0; D3D12_CPU_DESCRIPTOR_HANDLE handle = m_cbv_srv_uav_heap->GetCPUDescriptorHandleForHeapStart(); handle.ptr += cbv_srv_uav_index * m_cbv_srv_uav_increment; m_device->CreateUnorderedAccessView(tex_resource, nullptr, &uav_desc, handle); remember_uav_slot(uav_slot, 2, tex_resource, tex_disc, false); cbv_srv_uav_index++; } else { invalidate_uav_slot(cbv_srv_uav_index); } } break; default: break; } } if (storage_buf_skipped > 0) { RHI_TRACE(info, "<DX12_DS> UAV跳过统计: 创建=" + std::to_string(storage_buf_created) + " 跳过=" + std::to_string(storage_buf_skipped)); } }` | ) { const uint64_t fp = compute_binding_fingerprint(); if (fp =: ) { const uint64_t fp = compute_binding_fingerprint(); if (fp = = m_last_update_fingerprint) { print(MES::_log, storage_buf_skipped: "<DX12_DS> 绑定资源未变化，跳过描述符堆重写"); return; } m_last_update_fingerprint = fp; uint32_t cbv_srv_uav_index = 0; uint32_t sampler_index = 0; uint32_t storage_buf_created = 0; uint32_t = 0; std::vector<std::pair<uint32_t, binding_data>> sorted_bindings(m_bindings.begin(), m_bindings.end()); std::sort(sorted_bindings.begin(): m_bindings.end()); std::sort(sorted_bindings.begin(), sorted_bindings.end(): sorted_bindings.end(), [](const auto& a, const auto& b) { return a.first < b.first; }); for (const auto& [binding, data] : sorted_bindings) { switch (data.type) { case descriptor_type::uniform_buffer: if (data.buffer && m_cbv_srv_uav_heap) { D3D12_CONSTANT_BUFFER_VIEW_DESC cbv_desc = {}; cbv_desc.BufferLocation = data.buffer->get_gpu_address(); cbv_desc.SizeInBytes = static_cast<UINT>(data.buffer->get_size()); D3D12_CPU_DESCRIPTOR_HANDLE handle = m_cbv_srv_uav_heap->GetCPUDescriptorHandleForHeapStart(); handle.ptr += cbv_srv_uav_index * m_cbv_srv_uav_increment; m_device->CreateConstantBufferView(&cbv_desc, handle); invalidate_uav_slot(cbv_srv_uav_index); cbv_srv_uav_index++; } break; case descriptor_type::storage_buffer: if (m_cbv_srv_uav_heap) { ID3D12Resource* gpu_resource = nullptr; D3D12_GPU_VIRTUAL_ADDRESS gpu_address = 0; size_t buffer_size = 0; if (data.buffer) { gpu_resource = data.buffer->get_resource(); gpu_address = data.buffer->get_gpu_address(); buffer_size = data.buffer->get_size(); RHI_TRACE(verbose, "<DX12_DS> storage_buffer from dx12_buffer: binding=" + std::to_string(binding) + " size=" + std::to_string(buffer_size)); } else if (data.staging_buffer) { gpu_resource = data.staging_buffer->get_gpu_buffer(); gpu_address = data.staging_buffer->get_gpu_address(); buffer_size = data.staging_buffer->get_size(); RHI_TRACE(verbose, "<DX12_DS> storage_buffer from staging_buffer: binding=" + std::to_string(binding) + " size=" + std::to_string(buffer_size)); } else { RHI_TRACE(info, "<DX12_DS> storage_buffer 无效: binding=" + std::to_string(binding) + " buffer=nullptr staging=nullptr"); } if (gpu_resource && gpu_address) { const UINT uav_slot = cbv_srv_uav_index; const bool view_reusable = uav_slot_reusable( uav_slot, 1, gpu_resource, static_cast<uint64_t>(buffer_size), data.raw); if (view_reusable) { cbv_srv_uav_index++; break; } D3D12_UNORDERED_ACCESS_VIEW_DESC uav_desc = {}; uav_desc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER; uav_desc.Buffer.FirstElement = 0; if (data.raw) { uav_desc.Format = DXGI_FORMAT_R32_TYPELESS; uav_desc.Buffer.NumElements = static_cast<UINT>(buffer_size / 4); uav_desc.Buffer.StructureByteStride = 0; uav_desc.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW; } else { uav_desc.Format = DXGI_FORMAT_UNKNOWN; uav_desc.Buffer.NumElements = static_cast<UINT>(buffer_size / 4); uav_desc.Buffer.StructureByteStride = sizeof(float); uav_desc.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_NONE; } D3D12_CPU_DESCRIPTOR_HANDLE handle = m_cbv_srv_uav_heap->GetCPUDescriptorHandleForHeapStart(); handle.ptr += cbv_srv_uav_index * m_cbv_srv_uav_increment; m_device->CreateUnorderedAccessView(gpu_resource, nullptr, &uav_desc, handle); remember_uav_slot(uav_slot, 1, gpu_resource, static_cast<uint64_t>(buffer_size), data.raw); cbv_srv_uav_index++; storage_buf_created++; RHI_TRACE(verbose, "<DX12_DS> UAV创建成功: binding=" + std::to_string(binding) + " index=" + std::to_string(cbv_srv_uav_index - 1) + " NumElements=" + std::to_string(uav_desc.Buffer.NumElements) + (data.raw ? " (raw)" : "")); } else { storage_buf_skipped++; invalidate_uav_slot(cbv_srv_uav_index); RHI_TRACE(info, "<DX12_DS> UAV跳过! binding=" + std::to_string(binding) + " res=" + (gpu_resource ? "valid" : "NULL") + " addr=" + (gpu_address ? "valid" : "ZERO")); } } break; case descriptor_type::sampled_image: case descriptor_type::combined_image_sampler: if (data.texture && m_cbv_srv_uav_heap) { D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc = {}; srv_desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; srv_desc.Format = dx12_utils::to_dxgi_format(data.texture->get_format()); srv_desc.ViewDimension = get_srv_dimension(data.texture->get_type()); srv_desc.Texture2D.MipLevels = data.texture->get_mip_levels(); D3D12_CPU_DESCRIPTOR_HANDLE handle = m_cbv_srv_uav_heap->GetCPUDescriptorHandleForHeapStart(); handle.ptr += cbv_srv_uav_index * m_cbv_srv_uav_increment; m_device->CreateShaderResourceView(data.texture->get_resource(), &srv_desc, handle); invalidate_uav_slot(cbv_srv_uav_index); cbv_srv_uav_index++; } if (data.sampler && m_sampler_heap) { D3D12_CPU_DESCRIPTOR_HANDLE handle = m_sampler_heap->GetCPUDescriptorHandleForHeapStart(); handle.ptr += sampler_index * m_sampler_increment; m_device->CreateSampler(&data.sampler->get_desc(), handle); sampler_index++; } break; case descriptor_type::storage_image: if (m_cbv_srv_uav_heap) { ID3D12Resource* tex_resource = nullptr; texture_format tex_format = texture_format::r8g8b8a8_unorm; if (data.texture) { tex_resource = data.texture->get_resource(); tex_format = data.texture->get_format(); } else if (data.texture_view) { tex_resource = data.texture_view->get_resource(); tex_format = data.texture_view->get_format(); } if (tex_resource) { const UINT uav_slot = cbv_srv_uav_index; const uint64_t tex_disc = static_cast<uint64_t>(dx12_utils::to_dxgi_format(tex_format)); if (uav_slot_reusable(uav_slot, 2, tex_resource, tex_disc, false)) { cbv_srv_uav_index++; break; } D3D12_UNORDERED_ACCESS_VIEW_DESC uav_desc = {}; uav_desc.Format = dx12_utils::to_dxgi_format(tex_format); uav_desc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D; uav_desc.Texture2D.MipSlice = 0; D3D12_CPU_DESCRIPTOR_HANDLE handle = m_cbv_srv_uav_heap->GetCPUDescriptorHandleForHeapStart(); handle.ptr += cbv_srv_uav_index * m_cbv_srv_uav_increment; m_device->CreateUnorderedAccessView(tex_resource, nullptr, &uav_desc, handle); remember_uav_slot(uav_slot, 2, tex_resource, tex_disc, false); cbv_srv_uav_index++; } else { invalidate_uav_slot(cbv_srv_uav_index); } } break; default: break; } } if (storage_buf_skipped > 0) { RHI_TRACE(info, "<DX12_DS> UAV跳过统计: 创建=" + std::to_string(storage_buf_created) + " 跳过: [](const auto& a, const auto& b) { return a.first < b.first; }); for (const auto& [binding, data] : sorted_bindings) { switch (data.type) { case descriptor_type::uniform_buffer: if (data.buffer && m_cbv_srv_uav_heap) { D3D12_CONSTANT_BUFFER_VIEW_DESC cbv_desc = {}; cbv_desc.BufferLocation = data.buffer->get_gpu_address(); cbv_desc.SizeInBytes = static_cast<UINT>(data.buffer->get_size()); D3D12_CPU_DESCRIPTOR_HANDLE handle = m_cbv_srv_uav_heap->GetCPUDescriptorHandleForHeapStart(); handle.ptr += cbv_srv_uav_index * m_cbv_srv_uav_increment; m_device->CreateConstantBufferView(&cbv_desc, handle); invalidate_uav_slot(cbv_srv_uav_index); cbv_srv_uav_index++; } break; case descriptor_type::storage_buffer: if (m_cbv_srv_uav_heap) { ID3D12Resource* gpu_resource = nullptr; D3D12_GPU_VIRTUAL_ADDRESS gpu_address = 0; size_t buffer_size = 0; if (data.buffer) { gpu_resource = data.buffer->get_resource(); gpu_address = data.buffer->get_gpu_address(); buffer_size = data.buffer->get_size(); RHI_TRACE(verbose, "<DX12_DS> storage_buffer from dx12_buffer: binding=" + std::to_string(binding) + " size=" + std::to_string(buffer_size)); } else if (data.staging_buffer) { gpu_resource = data.staging_buffer->get_gpu_buffer(); gpu_address = data.staging_buffer->get_gpu_address(); buffer_size = data.staging_buffer->get_size(); RHI_TRACE(verbose, "<DX12_DS> storage_buffer from staging_buffer: binding=" + std::to_string(binding) + " size=" + std::to_string(buffer_size)); } else { RHI_TRACE(info, "<DX12_DS> storage_buffer 无效: binding=" + std::to_string(binding) + " buffer=nullptr staging=nullptr"); } if (gpu_resource && gpu_address) { const UINT uav_slot = cbv_srv_uav_index; const bool view_reusable = uav_slot_reusable( uav_slot, 1, gpu_resource, static_cast<uint64_t>(buffer_size), data.raw); if (view_reusable) { cbv_srv_uav_index++; break; } D3D12_UNORDERED_ACCESS_VIEW_DESC uav_desc = {}; uav_desc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER; uav_desc.Buffer.FirstElement = 0; if (data.raw) { uav_desc.Format = DXGI_FORMAT_R32_TYPELESS; uav_desc.Buffer.NumElements = static_cast<UINT>(buffer_size / 4); uav_desc.Buffer.StructureByteStride = 0; uav_desc.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW; } else { uav_desc.Format = DXGI_FORMAT_UNKNOWN; uav_desc.Buffer.NumElements = static_cast<UINT>(buffer_size / 4); uav_desc.Buffer.StructureByteStride = sizeof(float); uav_desc.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_NONE; } D3D12_CPU_DESCRIPTOR_HANDLE handle = m_cbv_srv_uav_heap->GetCPUDescriptorHandleForHeapStart(); handle.ptr += cbv_srv_uav_index * m_cbv_srv_uav_increment; m_device->CreateUnorderedAccessView(gpu_resource, nullptr, &uav_desc, handle); remember_uav_slot(uav_slot, 1, gpu_resource, static_cast<uint64_t>(buffer_size), data.raw); cbv_srv_uav_index++; storage_buf_created++; RHI_TRACE(verbose, "<DX12_DS> UAV创建成功: binding=" + std::to_string(binding) + " index=" + std::to_string(cbv_srv_uav_index - 1) + " NumElements=" + std::to_string(uav_desc.Buffer.NumElements) + (data.raw ? " (raw)" : "")); } else { storage_buf_skipped++; invalidate_uav_slot(cbv_srv_uav_index); RHI_TRACE(info, "<DX12_DS> UAV跳过! binding=" + std::to_string(binding) + " res=" + (gpu_resource ? "valid" : "NULL") + " addr=" + (gpu_address ? "valid" : "ZERO")); } } break; case descriptor_type::sampled_image: case descriptor_type::combined_image_sampler: if (data.texture && m_cbv_srv_uav_heap) { D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc = {}; srv_desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; srv_desc.Format = dx12_utils::to_dxgi_format(data.texture->get_format()); srv_desc.ViewDimension = get_srv_dimension(data.texture->get_type()); srv_desc.Texture2D.MipLevels = data.texture->get_mip_levels(); D3D12_CPU_DESCRIPTOR_HANDLE handle = m_cbv_srv_uav_heap->GetCPUDescriptorHandleForHeapStart(); handle.ptr += cbv_srv_uav_index * m_cbv_srv_uav_increment; m_device->CreateShaderResourceView(data.texture->get_resource(), &srv_desc, handle); invalidate_uav_slot(cbv_srv_uav_index); cbv_srv_uav_index++; } if (data.sampler && m_sampler_heap) { D3D12_CPU_DESCRIPTOR_HANDLE handle = m_sampler_heap->GetCPUDescriptorHandleForHeapStart(); handle.ptr += sampler_index * m_sampler_increment; m_device->CreateSampler(&data.sampler->get_desc(), handle); sampler_index++; } break; case descriptor_type::storage_image: if (m_cbv_srv_uav_heap) { ID3D12Resource* tex_resource = nullptr; texture_format tex_format = texture_format::r8g8b8a8_unorm; if (data.texture) { tex_resource = data.texture->get_resource(); tex_format = data.texture->get_format(); } else if (data.texture_view) { tex_resource = data.texture_view->get_resource(); tex_format = data.texture_view->get_format(); } if (tex_resource) { const UINT uav_slot = cbv_srv_uav_index; const uint64_t tex_disc = static_cast<uint64_t>(dx12_utils::to_dxgi_format(tex_format)); if (uav_slot_reusable(uav_slot, 2, tex_resource, tex_disc, false)) { cbv_srv_uav_index++; break; } D3D12_UNORDERED_ACCESS_VIEW_DESC uav_desc = {}; uav_desc.Format = dx12_utils::to_dxgi_format(tex_format); uav_desc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D; uav_desc.Texture2D.MipSlice = 0; D3D12_CPU_DESCRIPTOR_HANDLE handle = m_cbv_srv_uav_heap->GetCPUDescriptorHandleForHeapStart(); handle.ptr += cbv_srv_uav_index * m_cbv_srv_uav_increment; m_device->CreateUnorderedAccessView(tex_resource, nullptr, &uav_desc, handle); remember_uav_slot(uav_slot, 2, tex_resource, tex_disc, false); cbv_srv_uav_index++; } else { invalidate_uav_slot(cbv_srv_uav_index); } } break; default: break; } } if (storage_buf_skipped > 0) { RHI_TRACE(info, "<DX12_DS> UAV跳过统计: 创建=" + std::to_string(storage_buf_created) + " 跳过 = " + std::to_string(storage_buf_skipped) | `void` | 未提供说明 |
| `const uint64_t fp = compute_binding_fingerprint()` | 无 | `const uint64_t fp =` | 视图缓存脏检查：若所有绑定的资源与上次 update 完全一致（典型：训练循环 重复绑定同一批 buffer），跳过整个堆重写——Create*View 是较重的驱动调用， 绑定资源未变化时堆内容无需重建 |
| `RHI_TRACE(verbose, "<DX12_DS> 绑定资源未变化，跳过描述符堆重写")` | _log: MES::, "<DX12_DS> 绑定资源未变化，跳过描述符堆重写": "<DX12_DS> 绑定资源未变化，跳过描述符堆重写" | `构造` | 未提供说明 |
| `std::vector<std::pair<uint32_t, binding_data>> sorted_bindings(m_bindings.begin(), m_bindings.end())` | m_bindings.begin(): m_bindings.begin(), m_bindings.end(): m_bindings.end() | `std::vector<std::pair<uint32_t, binding_data>>` | 按 binding 排序后遍历，确保描述符在堆中的位置与着色器绑定顺序一致 |
| `std::sort(sorted_bindings.begin(), sorted_bindings.end(), [](const auto& a, const auto& b) { return a.first < b.first; })` | sorted_bindings.begin(): sorted_bindings.begin(), sorted_bindings.end(): sorted_bindings.end(), [](const auto& a, const auto& b) { return a.first < b.first; }: [](const auto& a, const auto& b) { return a.first < b.first; } | `构造` | 未提供说明 |
| `cbv_desc.BufferLocation = data.buffer->get_gpu_address()` | 无 | `cbv_desc.BufferLocation = data.buffer->` | 未提供说明 |
| `D3D12_CPU_DESCRIPTOR_HANDLE handle = m_cbv_srv_uav_heap->GetCPUDescriptorHandleForHeapStart()` | 无 | `D3D12_CPU_DESCRIPTOR_HANDLE handle = m_cbv_srv_uav_heap->` | 未提供说明 |
| `m_device->CreateConstantBufferView(&cbv_desc, handle)` | cbv_desc: &, handle: handle | `m_device->` | 未提供说明 |
| `invalidate_uav_slot(cbv_srv_uav_index)` | cbv_srv_uav_index: cbv_srv_uav_index | `构造` | 未提供说明 |
| `gpu_resource = data.buffer->get_resource()` | 无 | `gpu_resource = data.buffer->` | 未提供说明 |
| `buffer_size = data.buffer->get_size()` | 无 | `buffer_size = data.buffer->` | 未提供说明 |
| `RHI_TRACE(verbose, "<DX12_DS> storage_buffer from dx12_buffer: binding=" + std::to_string(binding) + " size=" + std::to_string(buffer_size))` | _log: MES::, size: "<DX12_DS> storage_buffer from dx12_buffer: binding=" + std::to_string(binding) + " = " + std::to_string(buffer_size) | `构造` | 未提供说明 |
| `gpu_resource = data.staging_buffer->get_gpu_buffer()` | 无 | `gpu_resource = data.staging_buffer->` | 未提供说明 |
| `RHI_TRACE(verbose, "<DX12_DS> storage_buffer from staging_buffer: binding=" + std::to_string(binding) + " size=" + std::to_string(buffer_size))` | _log: MES::, size: "<DX12_DS> storage_buffer from staging_buffer: binding=" + std::to_string(binding) + " = " + std::to_string(buffer_size) | `构造` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_DS> storage_buffer 无效: binding=" + std::to_string(binding) + " buffer=nullptr staging=nullptr")` | _err: MES::, staging: "<DX12_DS> storage_buffer 无效: binding=" + std::to_string(binding) + " buffer=nullptr = nullptr" | `构造` | 未提供说明 |
| `const bool view_reusable = uav_slot_reusable( uav_slot, 1, gpu_resource, static_cast<uint64_t>(buffer_size), data.raw)` | uav_slot: uav_slot, 1: 1, gpu_resource: gpu_resource, static_cast<uint64_t>(buffer_size): static_cast<uint64_t>(buffer_size), raw: data. | `const bool view_reusable =` | 未提供说明 |
| `m_device->CreateUnorderedAccessView(gpu_resource, nullptr, &uav_desc, handle)` | gpu_resource: gpu_resource, nullptr: nullptr, uav_desc: &, handle: handle | `m_device->` | 未提供说明 |
| `remember_uav_slot(uav_slot, 1, gpu_resource, static_cast<uint64_t>(buffer_size), data.raw)` | uav_slot: uav_slot, 1: 1, gpu_resource: gpu_resource, static_cast<uint64_t>(buffer_size): static_cast<uint64_t>(buffer_size), raw: data. | `构造` | 未提供说明 |
| `RHI_TRACE(verbose, "<DX12_DS> UAV创建成功: binding=" + std::to_string(binding) + " index=" + std::to_string(cbv_srv_uav_index - 1) + " NumElements=" + std::to_string(uav_desc.Buffer.NumElements) + (data.raw ? " (raw)" : ""))` | _log: MES::, NumElements: "<DX12_DS> UAV创建成功: binding=" + std::to_string(binding) + " index=" + std::to_string(cbv_srv_uav_index - 1) + " = " + std::to_string(uav_desc.Buffer.NumElements) + (data.raw ? " (raw)" : "") | `构造` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_DS> UAV跳过! binding=" + std::to_string(binding) + " res=" + (gpu_resource ? "valid" : "NULL") + " addr=" + (gpu_address ? "valid" : "ZERO"))` | _err: MES::, addr: "<DX12_DS> UAV跳过! binding=" + std::to_string(binding) + " res=" + (gpu_resource ? "valid" : "NULL") + " = " + (gpu_address ? "valid" : "ZERO") | `构造` | 未提供说明 |
| `srv_desc.Format = dx12_utils::to_dxgi_format(data.texture->get_format())` | data.texture->get_format(): data.texture->get_format() | `srv_desc.Format =` | 未提供说明 |
| `srv_desc.ViewDimension = get_srv_dimension(data.texture->get_type())` | data.texture->get_type(): data.texture->get_type() | `srv_desc.ViewDimension =` | 未提供说明 |
| `srv_desc.Texture2D.MipLevels = data.texture->get_mip_levels()` | 无 | `srv_desc.Texture2D.MipLevels = data.texture->` | 未提供说明 |
| `m_device->CreateShaderResourceView(data.texture->get_resource(), &srv_desc, handle)` | handle: data.texture->get_resource(), &srv_desc, | `m_device->` | 未提供说明 |
| `m_device->CreateSampler(&data.sampler->get_desc(), handle)` | handle: &data.sampler->get_desc(), | `m_device->` | 未提供说明 |
| `tex_format = data.texture->get_format()` | 无 | `tex_format = data.texture->` | 未提供说明 |
| `uav_desc.Format = dx12_utils::to_dxgi_format(tex_format)` | tex_format: tex_format | `uav_desc.Format =` | 未提供说明 |
| `m_device->CreateUnorderedAccessView(tex_resource, nullptr, &uav_desc, handle)` | tex_resource: tex_resource, nullptr: nullptr, uav_desc: &, handle: handle | `m_device->` | 未提供说明 |
| `remember_uav_slot(uav_slot, 2, tex_resource, tex_disc, false)` | uav_slot: uav_slot, 2: 2, tex_resource: tex_resource, tex_disc: tex_disc, false: false | `构造` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_DS> UAV跳过统计: 创建=" + std::to_string(storage_buf_created) + " 跳过=" + std::to_string(storage_buf_skipped))` | _err: MES::, "<DX12_DS> UAV跳过统计: 创建=" + std::to_string(storage_buf_created) + " 跳过: "<DX12_DS> UAV跳过统计: 创建=" + std::to_string(storage_buf_created) + " 跳过 = " + std::to_string(storage_buf_skipped) | `构造` | 未提供说明 |
| `bool uav_slot_reusable(UINT slot, uint8_t kind, const void* resource, uint64_t disc, bool raw) const { if (slot >= m_uav_view_slots.size()) return false; const uav_view_slot& s = m_uav_view_slots[slot]; return s.kind == kind && s.resource == resource && s.disc == disc && s.raw == raw; }` | slot: UINT, kind: uint8_t, resource: const void*, disc: uint64_t, bool raw) const { if (slot >: bool raw) const { if (slot > = m_uav_view_slots.size() | `bool` | 未提供说明 |
| `void remember_uav_slot(UINT slot, uint8_t kind, const void* resource, uint64_t disc, bool raw) { if (slot >= m_uav_view_slots.size()) m_uav_view_slots.resize(slot + 1); m_uav_view_slots[slot] = {kind, resource, disc, raw}; }` | slot: UINT, kind: uint8_t, resource: const void*, disc: uint64_t, bool raw) { if (slot >: bool raw) { if (slot > = m_uav_view_slots.size()) m_uav_view_slots.resize(slot + 1 | `void` | 未提供说明 |
| `if (slot >= m_uav_view_slots.size()) m_uav_view_slots.resize(slot + 1)` | slot >: slot > = m_uav_view_slots.size()) m_uav_view_slots.resize(slot + 1 | `构造` | 未提供说明 |
| `void invalidate_uav_slot(UINT slot) { if (slot < m_uav_view_slots.size()) m_uav_view_slots[slot] = uav_view_slot{}; }` | UINT slot) { if (slot < m_uav_view_slots.size(): UINT slot) { if (slot < m_uav_view_slots.size() | `void` | 未提供说明 |
| `uint64_t compute_binding_fingerprint() const { uint64_t h = 0; for (const auto& [binding, d] : m_bindings) { const void* res_ptr = d.buffer ? static_cast<const void*>(d.buffer) : d.staging_buffer ? static_cast<const void*>(d.staging_buffer) : d.texture ? static_cast<const void*>(d.texture) : d.texture_view ? static_cast<const void*>(d.texture_view) : d.sampler ? static_cast<const void*>(d.sampler) : nullptr; h = h * 1315423911ull + (static_cast<uint64_t>(binding) << 8) + static_cast<uint64_t>(d.type) + (d.raw ? 0x9E3779B97F4A7C15ull : 0) + (reinterpret_cast<uint64_t>(res_ptr) >> 4); } return h; }` | h: ) const { uint64_t h = 0; for (const auto& [binding, d] : m_bindings) { const void* res_ptr = d.buffer ? static_cast<const void*>(d.buffer) : d.staging_buffer ? static_cast<const void*>(d.staging_buffer) : d.texture ? static_cast<const void*>(d.texture) : d.texture_view ? static_cast<const void*>(d.texture_view) : d.sampler ? static_cast<const void*>(d.sampler) : nullptr; = h * 1315423911ull + (static_cast<uint64_t>(binding) << 8) + static_cast<uint64_t>(d.type) + (d.raw ? 0x9E3779B97F4A7C15ull : 0) + (reinterpret_cast<uint64_t>(res_ptr) >> 4 | `uint64_t` | 绑定资源指纹：对全部绑定（binding、类型、资源指针、raw 标志）做滚动哈希， 用于判断本次 write 的资源集合与上次 update 是否一致 （raw 必须参与：同资源不同 raw ⇒ UAV 视图类型不同，跳过重建会留下陈旧视图） |
| `D3D12_SRV_DIMENSION get_srv_dimension(texture_type type) { switch (type) { case texture_type::texture_2d: return D3D12_SRV_DIMENSION_TEXTURE2D; case texture_type::texture_3d: return D3D12_SRV_DIMENSION_TEXTURE3D; case texture_type::texture_cube: return D3D12_SRV_DIMENSION_TEXTURECUBE; default: return D3D12_SRV_DIMENSION_TEXTURE2D; } }` | type: texture_type type) { switch ( | `D3D12_SRV_DIMENSION` | 未提供说明 |
| `D3D12_UAV_DIMENSION get_uav_dimension(texture_type type) { switch (type) { case texture_type::texture_2d: return D3D12_UAV_DIMENSION_TEXTURE2D; case texture_type::texture_3d: return D3D12_UAV_DIMENSION_TEXTURE3D; default: return D3D12_UAV_DIMENSION_TEXTURE2D; } }` | type: texture_type type) { switch ( | `D3D12_UAV_DIMENSION` | 未提供说明 |

### `dx12_descriptor_pool`

继承关系：`public descriptor_pool`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~dx12_descriptor_pool() override` | 无 | `析构` | 未提供说明 |
| `public: dx12_descriptor_pool(ID3D12Device* device, const descriptor_pool_create_info& create_info) : m_device(device), m_create_info(create_info) { RHI_TRACE(info, "<DX12_Descriptor_Pool> 创建描述符池"); }` | device: ID3D12Device*, _log: const descriptor_pool_create_info& create_info) : m_device(device), m_create_info(create_info) { RHI_TRACE(info, "<DX12_Descriptor_Pool> 创建描述符池": "<DX12_Descriptor_Pool> 创建描述符池" | `public:` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_Descriptor_Pool> 创建描述符池")` | _log: MES::, "<DX12_Descriptor_Pool> 创建描述符池": "<DX12_Descriptor_Pool> 创建描述符池" | `构造` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_Descriptor_Pool> 销毁描述符池")` | _log: MES::, "<DX12_Descriptor_Pool> 销毁描述符池": "<DX12_Descriptor_Pool> 销毁描述符池" | `构造` | 未提供说明 |
| `std::unique_ptr<descriptor_set> allocate(descriptor_set_layout* layout) override { return std::make_unique<dx12_descriptor_set>(m_device, layout); }` | m_device: descriptor_set_layout* layout) override { return std::make_unique<dx12_descriptor_set>(, layout: layout | `std::unique_ptr<descriptor_set>` | 未提供说明 |
| `void reset() override { RHI_TRACE(info, "<DX12_Descriptor_Pool> 重置描述符池"); }` | _log: ) override { RHI_TRACE(info, "<DX12_Descriptor_Pool> 重置描述符池": "<DX12_Descriptor_Pool> 重置描述符池" | `void` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_Descriptor_Pool> 重置描述符池")` | _log: MES::, "<DX12_Descriptor_Pool> 重置描述符池": "<DX12_Descriptor_Pool> 重置描述符池" | `构造` | 未提供说明 |

### `dx12_descriptor_manager`

继承关系：`public descriptor_manager`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void create_descriptor_sets(ID3D12Device* device, descriptor_pool* pool, const shader_reflection_data& reflection)` | device: ID3D12Device*, pool: descriptor_pool*, reflection: const shader_reflection_data& | `void` | 未提供说明 |
| `dx12_descriptor_set* get_descriptor_set() const` | 无 | `dx12_descriptor_set*` | 未提供说明 |
| `public: dx12_descriptor_manager() = default` | 无 | `public:` | 未提供说明 |
| `void create_descriptor_sets(ID3D12Device* device, descriptor_pool* pool, const shader_reflection_data& reflection) { initialize(reflection); descriptor_set_layout_create_info layout_info; layout_info.set_index = 0; for (const auto& [name, info] : m_bindings) { descriptor_binding binding; binding.binding = info.binding; binding.type = info.type; binding.count = info.count; binding.stage_flags = 0xFFFFFFFF; layout_info.bindings.push_back(binding); } m_layout = std::make_unique<dx12_descriptor_set_layout>(device, layout_info); m_descriptor_set = std::unique_ptr<dx12_descriptor_set>( dynamic_cast<dx12_descriptor_set*>(pool->allocate(m_layout.get()).release()) ); }` | device: ID3D12Device*, pool: descriptor_pool*, m_layout: const shader_reflection_data& reflection) { initialize(reflection); descriptor_set_layout_create_info layout_info; layout_info.set_index = 0; for (const auto& [name, info] : m_bindings) { descriptor_binding binding; binding.binding = info.binding; binding.type = info.type; binding.count = info.count; binding.stage_flags = 0xFFFFFFFF; layout_info.bindings.push_back(binding); } = std::make_unique<dx12_descriptor_set_layout>(device, m_descriptor_set: layout_info); = std::unique_ptr<dx12_descriptor_set>( dynamic_cast<dx12_descriptor_set*>(pool->allocate(m_layout.get()).release()) | `void` | 未提供说明 |
| `initialize(reflection)` | reflection: reflection | `构造` | 未提供说明 |
| `layout_info.bindings.push_back(binding)` | binding: binding | `layout_info.bindings.` | 未提供说明 |
| `dx12_descriptor_set* get_descriptor_set() const { return m_descriptor_set.get(); }` | ) const { return m_descriptor_set.get(: ) const { return m_descriptor_set.get( | `dx12_descriptor_set*` | 未提供说明 |
| `return m_descriptor_set.get()` | 无 | `return m_descriptor_set.` | 未提供说明 |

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

## 热路径日志（R3）

本页对应的头在 R3 轮（方案 `docs/compose/plans/2026-11-29-rhi-debug-layer-rework.md` §6 R3）把
逐 dispatch / 逐 submit 的日志从无条件 `print(MES::_log, ...)` 改成懒求值宏 `RHI_TRACE(level, expr)`。

### 级别划分

| 级别 | 用在哪 | 说明 |
|---|---|---|
| `verbose` | 逐 dispatch、逐 submit、逐描述符写入、逐根常量、逐上传/下载、句柄与偏移 | 训练/推理热路径，关闭或非 verbose 时整段不求值 |
| `info` | 创建 / 销毁 / begin / end / reset 等生命周期，以及全部原 `_err` / `_war` 站点 | 默认级别（`debug_level::info`）下可见 |
| `warning` / `error` | 本页头内没有新增；原有 `_err` / `_war` 站点按任务口径统一并入 `info` | 宏层仍提供 `warning` / `error` 级别，后续可按需回分 |

### 关闭态零成本

`DSWY_RHI_DEBUG_ENABLE == 0` 时 `RHI_TRACE` 展开为 `((void)0)`：实参整段在预处理期丢弃，
连字符串字面量与 `std::string` 拼接都不进 obj，也不产生 `should_log` / `print` 引用。
因此关闭构型的日志量为 0，且包含图与改造前一致（宏层头在关闭态不拉 `print.hpp`）。

### 调用点纪律与包含序

- 调用点**不写** `#if`（`RHI_TRACE` 只依赖永远编译的宏层头，关闭态自然消失）；
- 本头**自己直接无条件** `#include "rhi/debug/rhi_debug_config.h"`，不依赖任何重头间接带入；
- 拼接整体留在宏实参里（`RHI_TRACE(verbose, "a" + std::to_string(x))`），不在调用点外面先拼好变量。

### 行为变化（如实记录）

原先若干调用点用 `static bool s_xxx_logged` 做「只打印一次」限流。这类守卫在**级别检查之前**置位，
verbose 下也无法复现消息，且 `static` 状态跨实例共享，故 R3 一并移除：改由 `verbose` 级别本身承担限流。
`print` 仍受 `MES::set_log_enable` 与 `debug_level` 双重约束。

## 7. T15 增补（2026-12-23）：描述符堆 slab 池与录制成本打点

### 7.1 打点结论（DSWY_RHI_T15_PROF=1，zhizhiworkroom batch8 5 epoch 同窗）

| 项（5 epoch 合计） | 改动前（旧默认：每 set 独立堆 + 缓存上限 256） | 改动后（slab 池 + 容量 4096 + 旧纪元清理） |
|---|---|---|
| dispatch 数 | 4860（972/epoch） | 4860（972/epoch） |
| 描述符缓存 hit / miss | 245 / 4615 | 248 / 4612 |
| ensure_descriptor_set 合计 | 1919.7 ms（约 384 ms/epoch，约 48 ms/图） | 67.6 ms（约 13.5 ms/epoch，约 1.7 ms/图） |
| 其中未命中分配（allocate） | 1311.3 ms（含每 set 一次 CreateDescriptorHeap） | 18.0 ms（slab_new=1，未命中不再 CreateDescriptorHeap） |
| 其中未命中写视图 + 排序 + 插键 | 46.2 + 7.8 + 5.5 ms | 28.9 + 3.7 + 3.6 ms |
| 每 set 建/删堆 | 4615 次新建（约 0.28 ms/次）、缓存清空时逐 set 释放 | 0 次新建 / 0 次逐 set 释放（slab 1 块；集合归还 O(1)） |

- 旧路径的 `dx12_descriptor_set` 构造走 `create_descriptor_heaps_from_generic`（compute_shader 使用通用 layout），每 set `CreateDescriptorHeap` 一次；缓存上限 256 时训练每 epoch 约 860 个不重复 (shader, 绑定内容) 组合，且池纪元 gen 每 epoch 值 +2（5 epoch 观测为 2/4/6/8/10；每个导致命中失效的纪元只触发一次旧纪元清理事件），缓存反复清空/重建，成为 T8/T9 归因的每 dispatch 约 0.3 ms 级 CPU 录制成本。
- 清理后 cache_cur 实测自 1 增至峰值 925、末值 348（大容量 4096 不再于容量上限一次性清空）；另 cmd 录制 5 epoch 合计 bindp 4.7 + binds 2.2 + const 0.6 + dispatch 7.7 + barrier 0.7 = 15.9 ms（约 0.4 ms/图，40 图），与 ensure 合计 1.7 ms/图相加约 2.1 ms/图。
- 打点口径：`DSWY_RHI_T15_PROF=1`（仅精确 "1" 开启，默认关）时向 stderr 输出 `[t15-prof][dx12_rec]`（每次 submit 前的增量：sets/heaps/heap_ns/slab_alloc/slab_new/writes/write_ns/upd/rebuild/skip/sort_ns/views_ns/upd_ns/views(cbv/srv/uav/samp/skip)/bindcl/cmd(...)）、`[t15-prof][dx12_desc_total]`（退出累计）与 `[t15-prof][cs_batch]`（每批尾：hits/misses/ensure_ns/probe_ns/miss(alloc_ns/write_ns/insert_ns)/record/rec_ns/disp/cache_cur/cache_peak/gen）。关闭态仅多一次 static bool 判断，行为与计时不受影响。

### 7.2 共享描述符堆（slab）池

| 类型 | 职责 |
|---|---|
| `dx12_descriptor_heap_slab` | 一块 4096 个 CBV/SRV/UAV 描述符的 shader-visible 堆（约 128 KB）；bump 分配 + 空闲区间首次适配；release 仅 O(1) 追加（合并推迟到 allocate 确实放不下时做一次，避免缓存清空时 O(n² log n)）；mutex 保护 |
| `dx12_descriptor_heap_pool` | 隶属于 `dx12_descriptor_pool`；按需申请 slab（首个 slab 用满或单 set 需求超 4096 时新建），返回 slab shared_ptr + 槽偏移 |
| `dx12_descriptor_set` | 构造时优先从池申请连续槽位并保存 slab shared_ptr；析构归还槽位；GPU 句柄 = slab 堆首 + 槽偏移 * increment，CPU 句柄同理（`cbv_cpu_handle`）；sampler 堆保持每 set 独立（compute 路径无 sampler） |

- 回退开关：`DSWY_RHI_DESC_HEAP_POOL`，缺省开；精确 "0"（每次 set 构造时读 env）回退旧的每 set 独立堆路径。池化不可用/失败（布局需求超限或 CreateDescriptorHeap 失败）也回退独立堆。
- 生命周期与安全：set 以 shared_ptr 持有 slab，可晚于 pool 析构；槽位仅在 set 析构时归还。同步批路径与单算子路径在 `submit_and_wait`/队列同步完成后才释放 set 引用；**deferred 路径在 pending 期间由调度器 `s.ctx`（各 entry.set 的 shared_ptr）保活批内描述符集，直到 `wait_deferred_locked` 确认 GPU 完成后才释放**。因此 pending 期间描述符缓存按旧纪元清理或按容量清空只丢缓存引用，不会释放或复用仍在 GPU 命令列表引用的 set/slab 槽位；wait 成功后槽位回到空闲表可再分配。非批单算子 dispatch 在 pending 期间仍允许（其 `submit_and_wait` 等待整个队列，见 compute_shader.h P2-3 契约）。旧每 set 独立堆回退路径的堆由命令列表 AddRef 保活，不存在槽位复用覆盖问题。旧纪元缓存条目由 compute_shader 在池纪元变化时清理（见 compute_shader.md §9）。
- 单元测试：`tests/rhi/test_rhi_dx12.cpp` 的 `descriptor_heap_pool_sharing_and_fallback`（同 pool set 共享堆且槽句柄互异、归还后复用同堆、`DSWY_RHI_DESC_HEAP_POOL=0` 回退独立堆且句柄在堆首）；T18 新增 `deferred_batch_descriptor_sets_pinned_until_wait`（deferred pending 中推进池纪元 + 单算子 set 分配，断言批内 set 槽位不被复用；wait 后槽位回收）与 `deferred_batch_survives_capacity_clear`（填满 256 容量后在 pending 中触发容量清空，断言 pending 期间槽位不复用、wait 后可回收，校验 deferred 批 GPU 输出）。

### 7.3 同窗 A/B 读数与回归（2026-12-23）

- 同窗配对（Turbo 6fecc5ae，后台有 Starward/MyDouyin/WPS 等占用，load 6–27%、CPU perf 161–172%，非清洁窗；`%TEMP%\t15_impl_20261223\ab_final_paired.log`）：默认（池开 + 大缓存）5 次 = 102.831 / 68.705 / 68.724 / 108.643 / 95.148 ms/图（中位 95.148）；回退（两开关=0）5 次 = 122.825 / 121.872 / 162.109 / 163.448 / 133.766 ms/图（中位 133.766）；配对 5/5 默认更快（−16.3% / −43.6% / −57.6% / −33.5% / −28.9%）。两臂 5-epoch loss 轨迹逐位一致（47.2747 / 42.3025 / 41.3352 / 38.4803 / 34.9219），dispatch_total 均 4860。
- 最终构建（20:23）配对 3 周期（`%TEMP%\t15_impl_20261223\final_ab.log`，Turbo，load 12–23%、CPU perf 166–170%）：默认 104.972 / 102.333 / 103.382（中位 103.382），回退 157.981 / 158.294 / 156.850（中位 157.981），配对 −33.6% / −35.4% / −34.1%；单次默认运行 78.501 ms/图（epoch1–4：71.440 / 66.089 / 85.563 / 99.898）。
- 回归：`test_rhi_dx12` 新增用例通过（其余 10 项通过；2 项 GLSL→HLSL 编译 X3000 既有红，旧 Debug exe 复现同签名）；`test_rhi_deferred_submit_{gl,dx12}`、`test_dx12_buffer_pool`、`test_rhi_buffer_pool`、`test_ui_rhi_batch`、`test_ui_rhi_batch_gl`、`test_gl_bind_state`、`test_gl_submit_executor`、`test_gl_device_lds`、`test_gl_buffer_pool_overflow`、`test_rhi_fallback_matrix`、`test_rhi_register_fallback`、`test_rhi_int_format`、`test_rhi_fp16_ext_probe`、`test_rhi_debug_layer` 通过。
