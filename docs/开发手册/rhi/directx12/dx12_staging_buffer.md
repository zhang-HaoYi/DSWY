# dx12_staging_buffer

> 模块文件：`include/rhi/directx12/dx12_staging_buffer.h`（声明） / 无独立 `.cpp`
> 职责：定义 staging_buffer_desc、dx12_staging_buffer、dx12_staging_buffer_pool、dx12_buffer_pool、pending_entry 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/directx12/dx12_staging_buffer.h` 的职责是：定义 staging_buffer_desc、dx12_staging_buffer、dx12_staging_buffer_pool、dx12_buffer_pool、pending_entry 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `staging_buffer_desc` | 仅 DEFAULT 显存（计算/存储 buffer 的 DX 原生形态，不内置暂存） | 具体后端或调用方按接口使用 |
| `dx12_staging_buffer` | 仅 DEFAULT 显存（计算/存储 buffer 的 DX 原生形态，不内置暂存） | 具体后端或调用方按接口使用 |
| `dx12_staging_buffer_pool` | 传 COMMON 与真实状态一致，消除调试层「Ignoring InitialState … UNORDERED_ACCESS」提示 | 具体后端或调用方按接口使用 |
| `dx12_buffer_pool` | （最后引用释放）即自动回池，无需显式调用 release | 具体后端或调用方按接口使用 |
| `pending_entry` | pending 延迟退役队列：release_seq 为归还时的提交序号 | 具体后端或调用方按接口使用 |
| `dx12_transfer_staging_pool` | 归还直接回空闲表（无需延迟退役） | 具体后端或调用方按接口使用 |

设计要点：

- `staging_buffer_desc`：仅 DEFAULT 显存（计算/存储 buffer 的 DX 原生形态，不内置暂存）
- `dx12_staging_buffer`：仅 DEFAULT 显存（计算/存储 buffer 的 DX 原生形态，不内置暂存）
- `dx12_staging_buffer_pool`：传 COMMON 与真实状态一致，消除调试层「Ignoring InitialState … UNORDERED_ACCESS」提示
- `dx12_buffer_pool`：（最后引用释放）即自动回池，无需显式调用 release

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/directx12/dx12_staging_buffer.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../resources.h` | 由源码声明引入 |
| `#include` | `../types.h` | 由源码声明引入 |
| `#include` | `../buffer_pool.h` | 由源码声明引入 |
| `#include` | `dx12_utils.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `rhi/debug/rhi_debug_config.h` | 宏层（永远编译）：R3 起本头**直接无条件**包含，供 `RHI_TRACE` 使用；关闭态不拉 `print.hpp` |
| `#include` | `d3d12.h` | 由源码声明引入 |
| `#include` | `dxgi1_6.h` | 由源码声明引入 |
| `#include` | `wrl/client.h` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `cstring` | 由源码声明引入 |
| `#include` | `cstdint` | 由源码声明引入 |
| `#include` | `deque` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `unordered_map` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `map` | 由源码声明引入 |
| `#include` | `mutex` | 由源码声明引入 |
| `#include` | `algorithm` | 由源码声明引入 |
| `#include` | `utility` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `dswy_rhi` 决定。

## 3. 类型定义

### `staging_buffer_type`

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `upload` | `0` | DEFAULT + UPLOAD（仅上传） |
| `readback` | `1` | DEFAULT + READBACK（仅读回） |
| `bidirectional` | `2` | DEFAULT + UPLOAD + READBACK（自包含，兼容旧路径/测试） |
| `device` | `3` | 仅 DEFAULT 显存（计算/存储 buffer 的 DX 原生形态，不内置暂存） |

### `struct staging_buffer_desc`

仅 DEFAULT 显存（计算/存储 buffer 的 DX 原生形态，不内置暂存）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `size` | `size_t` | `0` | 未提供说明 |
| `type` | `buffer_type` | `buffer_type::storage` | 未提供说明 |
| `usage` | `buffer_usage` | `buffer_usage::storage_buffer` | 未提供说明 |
| `staging_type` | `staging_buffer_type` | `staging_buffer_type::bidirectional` | 未提供说明 |

### `class dx12_staging_buffer`

仅 DEFAULT 显存（计算/存储 buffer 的 DX 原生形态，不内置暂存）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `StateBefore` | `barrier.Transition.` | `D3D12_RESOURCE_STATE_COPY_SOURCE` | 未提供说明 |
| `StateAfter` | `barrier.Transition.` | `D3D12_RESOURCE_STATE_UNORDERED_ACCESS` | 未提供说明 |
| `barrier` | `} D3D12_RESOURCE_BARRIER` | `见定义` | 未提供说明 |

### `class dx12_staging_buffer_pool`

传 COMMON 与真实状态一致，消除调试层「Ignoring InitialState … UNORDERED_ACCESS」提示

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `m_default_size` | `size_t` | `见定义` | 未提供说明 |
| `m_buffers` | `std::vector<std::shared_ptr<dx12_staging_buffer>>` | `见定义` | 未提供说明 |

### `class dx12_buffer_pool`

（最后引用释放）即自动回池，无需显式调用 release

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `evicted` | `++` | `见定义` | 未提供说明 |
| `return` | `}` | `见定义` | 未提供说明 |
| `key` | `return` | `见定义` | 池销毁：物理回收全部未归还缓冲（dx12_staging_buffer 析构释放 COM 资源） |
| `m_last_use` | `m_last_use[buf]` | `m_use_seq` | 未提供说明 |

### `struct pending_entry`

pending 延迟退役队列：release_seq 为归还时的提交序号

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `buf` | `dx12_staging_buffer*` | `见定义` | 未提供说明 |
| `release_seq` | `uint64_t` | `见定义` | 未提供说明 |

### `class dx12_transfer_staging_pool`

归还直接回空闲表（无需延迟退役）

无公开字段。

### `struct staging`

归还直接回空闲表（无需延迟退役）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `res` | `ComPtr<ID3D12Resource>` | `见定义` | 未提供说明 |
| `mapped` | `void*` | `nullptr` | 未提供说明 |
| `size` | `size_t` | `0` | 未提供说明 |

## 4. API 参考

### `dx12_staging_buffer`

继承关系：`public buffer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~dx12_staging_buffer() override` | 无 | `析构` | 未提供说明 |
| `} void unmap() override { if (!m_mapped_data) { return; }` | m_mapped_data: ) override { if (! | `} void` | 未提供说明 |
| `if (m_staging_type == staging_buffer_type::readback)` | m_staging_type =: m_staging_type = = staging_buffer_type::readback | `构造` | 未提供说明 |
| `m_mapped_data = nullptr; } size_t get_size() const override` | 无 | `m_mapped_data = nullptr; } size_t` | 未提供说明 |
| `buffer_type get_type() const override` | 无 | `buffer_type` | 未提供说明 |
| `void download_from_gpu(ID3D12GraphicsCommandList* cmd_list) { if (!m_readback_buffer \|\| !m_gpu_buffer) { return; } D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_buffer.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE; barrier.Transition.Subresource = 0; cmd_list->ResourceBarrier(1, &barrier); cmd_list->CopyBufferRegion(m_readback_buffer.Get(), 0, m_gpu_buffer.Get(), 0, m_size)` | Subresource: ID3D12GraphicsCommandList* cmd_list) { if (!m_readback_buffer \|\| !m_gpu_buffer) { return; } D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_buffer.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE; barrier.Transition. = 0; cmd_list->ResourceBarrier(1, &barrier); cmd_list->CopyBufferRegion(m_readback_buffer.Get(), 0, m_gpu_buffer.Get(), 0, m_size | `void` | 未提供说明 |
| `cmd_list->ResourceBarrier(1, &barrier); RHI_TRACE(verbose, "<DX12_Staging_Buffer> 从GPU下载数据"); } void uav_barrier(ID3D12GraphicsCommandList* cmd_list) { if (!m_gpu_buffer) { return` | 1: 1, _log: &barrier); print(MES::, m_gpu_buffer: "<DX12_Staging_Buffer> 从GPU下载数据"); } void uav_barrier(ID3D12GraphicsCommandList* cmd_list) { if (! | `cmd_list->` | 未提供说明 |
| `public: dx12_staging_buffer(ID3D12Device* device, const staging_buffer_desc& desc) : m_device(device), m_size(desc.size), m_type(desc.type), m_staging_type(desc.staging_type), m_mapped_data(nullptr) { RHI_TRACE(info, "<DX12_Staging_Buffer> 创建暂存缓冲区: 大小=" + std::to_string(desc.size)); create_resources(); }` | device: ID3D12Device*, _log: const staging_buffer_desc& desc) : m_device(device), m_size(desc.size), m_type(desc.type), m_staging_type(desc.staging_type), m_mapped_data(nullptr) { print(MES::, "<DX12_Staging_Buffer> 创建暂存缓冲区: 大小: "<DX12_Staging_Buffer> 创建暂存缓冲区: 大小 = " + std::to_string(desc.size)); create_resources( | `public:` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_Staging_Buffer> 创建暂存缓冲区: 大小=" + std::to_string(desc.size))` | _log: MES::, "<DX12_Staging_Buffer> 创建暂存缓冲区: 大小: "<DX12_Staging_Buffer> 创建暂存缓冲区: 大小 = " + std::to_string(desc.size) | `构造` | 未提供说明 |
| `create_resources()` | 无 | `构造` | 未提供说明 |
| `unmap()` | 无 | `构造` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_Staging_Buffer> 销毁暂存缓冲区")` | _log: MES::, "<DX12_Staging_Buffer> 销毁暂存缓冲区": "<DX12_Staging_Buffer> 销毁暂存缓冲区" | `构造` | 未提供说明 |
| `void* map() override { if (m_mapped_data) { return m_mapped_data; } if (m_staging_type == staging_buffer_type::device) { return nullptr; } if (m_staging_type == staging_buffer_type::readback) { if (m_readback_buffer) { D3D12_RANGE range = { 0, m_size }; HRESULT hr = m_readback_buffer->Map(0, &range, &m_mapped_data); if (FAILED(hr)) { throw rhi_error("映射READBACK缓冲区失败"); } } } else { if (m_upload_buffer) { D3D12_RANGE range = { 0, 0 }; HRESULT hr = m_upload_buffer->Map(0, &range, &m_mapped_data); if (FAILED(hr)) { throw rhi_error("映射UPLOAD缓冲区失败"); } } } return m_mapped_data; }` | hr: ) override { if (m_mapped_data) { return m_mapped_data; } if (m_staging_type == staging_buffer_type::device) { return nullptr; } if (m_staging_type == staging_buffer_type::readback) { if (m_readback_buffer) { D3D12_RANGE range = { 0, m_size }; HRESULT hr = m_readback_buffer->Map(0, &range, &m_mapped_data); if (FAILED(hr)) { throw rhi_error("映射READBACK缓冲区失败"); } } } else { if (m_upload_buffer) { D3D12_RANGE range = { 0, 0 }; HRESULT = m_upload_buffer->Map(0, &range, &m_mapped_data); if (FAILED(hr)) { throw rhi_error("映射UPLOAD缓冲区失败" | `void*` | 未提供说明 |
| `HRESULT hr = m_readback_buffer->Map(0, &range, &m_mapped_data)` | 0: 0, range: &, m_mapped_data: & | `HRESULT hr = m_readback_buffer->` | 未提供说明 |
| `throw rhi_error("映射READBACK缓冲区失败")` | "映射READBACK缓冲区失败": "映射READBACK缓冲区失败" | `throw` | 未提供说明 |
| `throw rhi_error("映射UPLOAD缓冲区失败")` | "映射UPLOAD缓冲区失败": "映射UPLOAD缓冲区失败" | `throw` | 未提供说明 |
| `void unmap() override { if (!m_mapped_data) { return; } if (m_staging_type == staging_buffer_type::readback) { if (m_readback_buffer) { D3D12_RANGE range = { 0, m_size }; m_readback_buffer->Unmap(0, &range); } } else { if (m_upload_buffer) { D3D12_RANGE range = { 0, 0 }; m_upload_buffer->Unmap(0, &range); } } m_mapped_data = nullptr; }` | range: ) override { if (!m_mapped_data) { return; } if (m_staging_type == staging_buffer_type::readback) { if (m_readback_buffer) { D3D12_RANGE range = { 0, m_size }; m_readback_buffer->Unmap(0, &range); } } else { if (m_upload_buffer) { D3D12_RANGE = { 0, 0 }; m_upload_buffer->Unmap(0, &range | `void` | 未提供说明 |
| `m_readback_buffer->Unmap(0, &range)` | 0: 0, range: & | `m_readback_buffer->` | 未提供说明 |
| `ID3D12Resource* get_gpu_buffer() const { return m_gpu_buffer.Get(); }` | ) const { return m_gpu_buffer.Get(: ) const { return m_gpu_buffer.Get( | `ID3D12Resource*` | 未提供说明 |
| `return m_gpu_buffer.Get()` | 无 | `return m_gpu_buffer.` | 未提供说明 |
| `ID3D12Resource* get_upload_buffer() const { return m_upload_buffer.Get(); }` | ) const { return m_upload_buffer.Get(: ) const { return m_upload_buffer.Get( | `ID3D12Resource*` | 未提供说明 |
| `ID3D12Resource* get_readback_buffer() const { return m_readback_buffer.Get(); }` | ) const { return m_readback_buffer.Get(: ) const { return m_readback_buffer.Get( | `ID3D12Resource*` | 未提供说明 |
| `D3D12_GPU_VIRTUAL_ADDRESS get_gpu_address() const { return m_gpu_buffer ? m_gpu_buffer->GetGPUVirtualAddress() : 0; }` | ) const { return m_gpu_buffer ? m_gpu_buffer->GetGPUVirtualAddress(: ) const { return m_gpu_buffer ? m_gpu_buffer->GetGPUVirtualAddress( | `D3D12_GPU_VIRTUAL_ADDRESS` | 未提供说明 |
| `void upload_to_gpu(ID3D12GraphicsCommandList* cmd_list) { if (!m_upload_buffer \|\| !m_gpu_buffer) { return; } D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_buffer.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST; barrier.Transition.Subresource = 0; cmd_list->ResourceBarrier(1, &barrier); cmd_list->CopyBufferRegion(m_gpu_buffer.Get(), 0, m_upload_buffer.Get(), 0, m_size); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; cmd_list->ResourceBarrier(1, &barrier); RHI_TRACE(verbose, "<DX12_Staging_Buffer> 上传数据到GPU"); }` | StateAfter: ID3D12GraphicsCommandList* cmd_list) { if (!m_upload_buffer \|\| !m_gpu_buffer) { return; } D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_buffer.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST; barrier.Transition.Subresource = 0; cmd_list->ResourceBarrier(1, &barrier); cmd_list->CopyBufferRegion(m_gpu_buffer.Get(), 0, m_upload_buffer.Get(), 0, m_size); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST; barrier.Transition. = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; cmd_list->ResourceBarrier(1, &barrier); RHI_TRACE(verbose, "<DX12_Staging_Buffer> 上传数据到GPU" | `void` | 未提供说明 |
| `cmd_list->ResourceBarrier(1, &barrier)` | 1: 1, barrier: & | `cmd_list->` | 未提供说明 |
| `cmd_list->CopyBufferRegion(m_gpu_buffer.Get(), 0, m_upload_buffer.Get(), 0, m_size)` | m_gpu_buffer.Get(): m_gpu_buffer.Get(), 0: 0, m_upload_buffer.Get(): m_upload_buffer.Get(), 0: 0, m_size: m_size | `cmd_list->` | 未提供说明 |
| `RHI_TRACE(verbose, "<DX12_Staging_Buffer> 上传数据到GPU")` | _log: MES::, "<DX12_Staging_Buffer> 上传数据到GPU": "<DX12_Staging_Buffer> 上传数据到GPU" | `构造` | 未提供说明 |
| `void download_from_gpu(ID3D12GraphicsCommandList* cmd_list) { if (!m_readback_buffer \|\| !m_gpu_buffer) { return; } D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_buffer.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE; barrier.Transition.Subresource = 0; cmd_list->ResourceBarrier(1, &barrier); cmd_list->CopyBufferRegion(m_readback_buffer.Get(), 0, m_gpu_buffer.Get(), 0, m_size); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; cmd_list->ResourceBarrier(1, &barrier); RHI_TRACE(verbose, "<DX12_Staging_Buffer> 从GPU下载数据"); }` | StateAfter: ID3D12GraphicsCommandList* cmd_list) { if (!m_readback_buffer \|\| !m_gpu_buffer) { return; } D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_buffer.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE; barrier.Transition.Subresource = 0; cmd_list->ResourceBarrier(1, &barrier); cmd_list->CopyBufferRegion(m_readback_buffer.Get(), 0, m_gpu_buffer.Get(), 0, m_size); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE; barrier.Transition. = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; cmd_list->ResourceBarrier(1, &barrier); RHI_TRACE(verbose, "<DX12_Staging_Buffer> 从GPU下载数据" | `void` | 未提供说明 |
| `cmd_list->CopyBufferRegion(m_readback_buffer.Get(), 0, m_gpu_buffer.Get(), 0, m_size)` | m_readback_buffer.Get(): m_readback_buffer.Get(), 0: 0, m_gpu_buffer.Get(): m_gpu_buffer.Get(), 0: 0, m_size: m_size | `cmd_list->` | 未提供说明 |
| `RHI_TRACE(verbose, "<DX12_Staging_Buffer> 从GPU下载数据")` | _log: MES::, "<DX12_Staging_Buffer> 从GPU下载数据": "<DX12_Staging_Buffer> 从GPU下载数据" | `构造` | 未提供说明 |
| `void uav_barrier(ID3D12GraphicsCommandList* cmd_list) { if (!m_gpu_buffer) { return; } D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; barrier.UAV.pResource = m_gpu_buffer.Get(); cmd_list->ResourceBarrier(1, &barrier); }` | pResource: ID3D12GraphicsCommandList* cmd_list) { if (!m_gpu_buffer) { return; } D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; barrier.UAV. = m_gpu_buffer.Get(); cmd_list->ResourceBarrier(1, &barrier | `void` | 未提供说明 |
| `void upload_to_gpu_copy_only(ID3D12GraphicsCommandList* cmd_list) { if (!m_upload_buffer \|\| !m_gpu_buffer) return; cmd_list->CopyBufferRegion(m_gpu_buffer.Get(), 0, m_upload_buffer.Get(), 0, m_size); }` | m_size: ID3D12GraphicsCommandList* cmd_list) { if (!m_upload_buffer \|\| !m_gpu_buffer) return; cmd_list->CopyBufferRegion(m_gpu_buffer.Get(), 0, m_upload_buffer.Get(), 0, | `void` | ===== L2-A：COPY 队列专用无屏障变体 ===== DX12 规范：COPY 命令列表（D3D12_COMMAND_LIST_TYPE_COPY）禁止录制 D3D12_RESOURCE_BARRIER_TYPE_TRANSITION 资源状态转换屏障（只允许 ALIASING/UAV） |
| `void download_from_gpu_copy_only(ID3D12GraphicsCommandList* cmd_list) { if (!m_readback_buffer \|\| !m_gpu_buffer) return; cmd_list->CopyBufferRegion(m_readback_buffer.Get(), 0, m_gpu_buffer.Get(), 0, m_size); }` | m_size: ID3D12GraphicsCommandList* cmd_list) { if (!m_readback_buffer \|\| !m_gpu_buffer) return; cmd_list->CopyBufferRegion(m_readback_buffer.Get(), 0, m_gpu_buffer.Get(), 0, | `void` | 未提供说明 |
| `void copy_from_upload(ID3D12GraphicsCommandList* cmd_list, ID3D12Resource* up) { if (!m_gpu_buffer \|\| !up) return; const UINT64 n = (std::min)(static_cast<UINT64>(m_size), up->GetDesc().Width); cmd_list->CopyBufferRegion(m_gpu_buffer.Get(), 0, up, 0, n); }` | cmd_list: ID3D12GraphicsCommandList*, n: ID3D12Resource* up) { if (!m_gpu_buffer \|\| !up) return; const UINT64 = (std::min)(static_cast<UINT64>(m_size), n: up->GetDesc().Width); cmd_list->CopyBufferRegion(m_gpu_buffer.Get(), 0, up, 0, | `void` | ===== 独立暂存池搬运（计算 buffer 为 device 角色，不含内置暂存）===== 上传：把外部 UPLOAD 暂存（转移池持有）拷入本 DEFAULT 计算 buffer |
| `cmd_list->CopyBufferRegion(m_gpu_buffer.Get(), 0, up, 0, n)` | m_gpu_buffer.Get(): m_gpu_buffer.Get(), 0: 0, up: up, 0: 0, n: n | `cmd_list->` | 未提供说明 |
| `void copy_to_readback(ID3D12GraphicsCommandList* cmd_list, ID3D12Resource* rb) { if (!m_gpu_buffer \|\| !rb) return; const UINT64 n = (std::min)(static_cast<UINT64>(m_size), rb->GetDesc().Width); cmd_list->CopyBufferRegion(rb, 0, m_gpu_buffer.Get(), 0, n); }` | cmd_list: ID3D12GraphicsCommandList*, n: ID3D12Resource* rb) { if (!m_gpu_buffer \|\| !rb) return; const UINT64 = (std::min)(static_cast<UINT64>(m_size), n: rb->GetDesc().Width); cmd_list->CopyBufferRegion(rb, 0, m_gpu_buffer.Get(), 0, | `void` | 读回：把本 DEFAULT 计算 buffer 拷入外部 READBACK 暂存（转移池持有） |
| `cmd_list->CopyBufferRegion(rb, 0, m_gpu_buffer.Get(), 0, n)` | rb: rb, 0: 0, m_gpu_buffer.Get(): m_gpu_buffer.Get(), 0: 0, n: n | `cmd_list->` | 未提供说明 |
| `void transition_upload(ID3D12GraphicsCommandList* cmd_list) { if (!m_gpu_buffer) return; D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_buffer.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST; barrier.Transition.Subresource = 0; cmd_list->ResourceBarrier(1, &barrier); }` | Subresource: ID3D12GraphicsCommandList* cmd_list) { if (!m_gpu_buffer) return; D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_buffer.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST; barrier.Transition. = 0; cmd_list->ResourceBarrier(1, &barrier | `void` | ===== L2-A：显式状态转换（由 DIRECT/COMPUTE 队列执行）===== 供上传/读回前把 m_gpu_buffer 从 UNORDERED_ACCESS 转到可复制状态 |
| `void transition_readback(ID3D12GraphicsCommandList* cmd_list) { if (!m_gpu_buffer) return; D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_buffer.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE; barrier.Transition.Subresource = 0; cmd_list->ResourceBarrier(1, &barrier); }` | Subresource: ID3D12GraphicsCommandList* cmd_list) { if (!m_gpu_buffer) return; D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_buffer.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE; barrier.Transition. = 0; cmd_list->ResourceBarrier(1, &barrier | `void` | 未提供说明 |
| `void transition_back_uav_from_copy_dest(ID3D12GraphicsCommandList* cmd_list) { if (!m_gpu_buffer) return; D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_buffer.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; barrier.Transition.Subresource = 0; cmd_list->ResourceBarrier(1, &barrier); }` | Subresource: ID3D12GraphicsCommandList* cmd_list) { if (!m_gpu_buffer) return; D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_buffer.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; barrier.Transition. = 0; cmd_list->ResourceBarrier(1, &barrier | `void` | 上传传输完成后把 m_gpu_buffer 从 COPY_DEST 转回 UNORDERED_ACCESS（DIRECT/COMPUTE 队列执行） |
| `void transition_back_uav_from_copy_source(ID3D12GraphicsCommandList* cmd_list) { if (!m_gpu_buffer) return; D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_buffer.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; barrier.Transition.Subresource = 0; cmd_list->ResourceBarrier(1, &barrier); }` | Subresource: ID3D12GraphicsCommandList* cmd_list) { if (!m_gpu_buffer) return; D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_buffer.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; barrier.Transition. = 0; cmd_list->ResourceBarrier(1, &barrier | `void` | 读回传输完成后把 m_gpu_buffer 从 COPY_SOURCE 转回 UNORDERED_ACCESS（DIRECT/COMPUTE 队列执行） |
| `void transition_to_uav(ID3D12GraphicsCommandList* cmd_list) { if (!m_gpu_buffer) { return; } D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_buffer.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; barrier.Transition.Subresource = 0; cmd_list->ResourceBarrier(1, &barrier); }` | Subresource: ID3D12GraphicsCommandList* cmd_list) { if (!m_gpu_buffer) { return; } D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_buffer.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; barrier.Transition. = 0; cmd_list->ResourceBarrier(1, &barrier | `void` | 未提供说明 |
| `void transition_from_uav(ID3D12GraphicsCommandList* cmd_list, D3D12_RESOURCE_STATES target_state) { if (!m_gpu_buffer) { return; } D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_buffer.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; barrier.Transition.StateAfter = target_state; barrier.Transition.Subresource = 0; cmd_list->ResourceBarrier(1, &barrier); }` | cmd_list: ID3D12GraphicsCommandList*, Subresource: D3D12_RESOURCE_STATES target_state) { if (!m_gpu_buffer) { return; } D3D12_RESOURCE_BARRIER barrier = {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; barrier.Transition.pResource = m_gpu_buffer.Get(); barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; barrier.Transition.StateAfter = target_state; barrier.Transition. = 0; cmd_list->ResourceBarrier(1, &barrier | `void` | 未提供说明 |
| `staging_buffer_type get_staging_type() const { return m_staging_type; }` | 无 | `staging_buffer_type` | 未提供说明 |
| `bool readback_data(void* dst, size_t size, size_t offset = 0) override { if (!dst \|\| size == 0) return false; if (offset + size > m_size) return false; if (!m_readback_buffer) return false; D3D12_RANGE range = { offset, offset + size }; void* mapped = nullptr; HRESULT hr = m_readback_buffer->Map(0, &range, &mapped); if (FAILED(hr) \|\| !mapped) return false; memcpy(dst, static_cast<uint8_t*>(mapped) + offset, size); D3D12_RANGE empty_range = { 0, 0 }; m_readback_buffer->Unmap(0, &empty_range); return true; }` | dst: void*, size: size_t, empty_range: size_t offset = 0) override { if (!dst \|\| size == 0) return false; if (offset + size > m_size) return false; if (!m_readback_buffer) return false; D3D12_RANGE range = { offset, offset + size }; void* mapped = nullptr; HRESULT hr = m_readback_buffer->Map(0, &range, &mapped); if (FAILED(hr) \|\| !mapped) return false; memcpy(dst, static_cast<uint8_t*>(mapped) + offset, size); D3D12_RANGE = { 0, 0 }; m_readback_buffer->Unmap(0, &empty_range | `bool` | 未提供说明 |
| `memcpy(dst, static_cast<uint8_t*>(mapped) + offset, size)` | dst: dst, offset: static_cast<uint8_t*>(mapped) +, size: size | `构造` | 未提供说明 |
| `bool has_upload_buffer() const { return m_upload_buffer != nullptr; }` | 无 | `bool` | 未提供说明 |
| `bool has_readback_buffer() const { return m_readback_buffer != nullptr; }` | 无 | `bool` | 未提供说明 |
| `private: void create_resources() { D3D12_HEAP_PROPERTIES default_heap = {}; default_heap.Type = D3D12_HEAP_TYPE_DEFAULT; default_heap.CreationNodeMask = 1; default_heap.VisibleNodeMask = 1; D3D12_RESOURCE_DESC gpu_desc = {}; gpu_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; gpu_desc.Alignment = 0; gpu_desc.Width = m_size; gpu_desc.Height = 1; gpu_desc.DepthOrArraySize = 1; gpu_desc.MipLevels = 1; gpu_desc.Format = DXGI_FORMAT_UNKNOWN; gpu_desc.SampleDesc.Count = 1; gpu_desc.SampleDesc.Quality = 0; gpu_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; gpu_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS; HRESULT hr = m_device->CreateCommittedResource( &default_heap, D3D12_HEAP_FLAG_NONE, &gpu_desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&m_gpu_buffer) ); dx12_utils::check_hresult(hr, "创建GPU缓冲区"); if (m_staging_type == staging_buffer_type::upload \|\| m_staging_type == staging_buffer_type::bidirectional) { create_upload_buffer(); } if (m_staging_type == staging_buffer_type::readback \|\| m_staging_type == staging_buffer_type::bidirectional) { create_readback_buffer(); } }` | ) { D3D12_HEAP_PROPERTIES default_heap = {}; default_heap.Type = D3D12_HEAP_TYPE_DEFAULT; default_heap.CreationNodeMask = 1; default_heap.VisibleNodeMask = 1; D3D12_RESOURCE_DESC gpu_desc = {}; gpu_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; gpu_desc.Alignment = 0; gpu_desc.Width = m_size; gpu_desc.Height = 1; gpu_desc.DepthOrArraySize = 1; gpu_desc.MipLevels = 1; gpu_desc.Format = DXGI_FORMAT_UNKNOWN; gpu_desc.SampleDesc.Count = 1; gpu_desc.SampleDesc.Quality = 0; gpu_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; gpu_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS; HRESULT hr = m_device->CreateCommittedResource( &default_heap, D3D12_HEAP_FLAG_NONE, &gpu_desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&m_gpu_buffer) ); dx12_utils::check_hresult(hr, "创建GPU缓冲区"); if (m_staging_type == staging_buffer_type::upload \|\| m_staging_type == staging_buffer_type::bidirectional) { create_upload_buffer(); } if (m_staging_type == staging_buffer_type::readback \|\| m_staging_type =: ) { D3D12_HEAP_PROPERTIES default_heap = {}; default_heap.Type = D3D12_HEAP_TYPE_DEFAULT; default_heap.CreationNodeMask = 1; default_heap.VisibleNodeMask = 1; D3D12_RESOURCE_DESC gpu_desc = {}; gpu_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; gpu_desc.Alignment = 0; gpu_desc.Width = m_size; gpu_desc.Height = 1; gpu_desc.DepthOrArraySize = 1; gpu_desc.MipLevels = 1; gpu_desc.Format = DXGI_FORMAT_UNKNOWN; gpu_desc.SampleDesc.Count = 1; gpu_desc.SampleDesc.Quality = 0; gpu_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; gpu_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS; HRESULT hr = m_device->CreateCommittedResource( &default_heap, D3D12_HEAP_FLAG_NONE, &gpu_desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&m_gpu_buffer) ); dx12_utils::check_hresult(hr, "创建GPU缓冲区"); if (m_staging_type == staging_buffer_type::upload \|\| m_staging_type == staging_buffer_type::bidirectional) { create_upload_buffer(); } if (m_staging_type == staging_buffer_type::readback \|\| m_staging_type = = staging_buffer_type::bidirectional) { create_readback_buffer( | `private: void` | 未提供说明 |
| `HRESULT hr = m_device->CreateCommittedResource( &default_heap, D3D12_HEAP_FLAG_NONE, &gpu_desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&m_gpu_buffer) )` | default_heap: &, D3D12_HEAP_FLAG_NONE: D3D12_HEAP_FLAG_NONE, gpu_desc: &, D3D12_RESOURCE_STATE_COMMON: D3D12_RESOURCE_STATE_COMMON, nullptr: nullptr, IID_PPV_ARGS(&m_gpu_buffer): IID_PPV_ARGS(&m_gpu_buffer) | `HRESULT hr = m_device->` | D3D12：buffer 实际恒以 COMMON 创建，InitialState 对 buffer 被忽略 |
| `dx12_utils::check_hresult(hr, "创建GPU缓冲区")` | hr: hr, "创建GPU缓冲区": "创建GPU缓冲区" | `构造` | 未提供说明 |
| `create_upload_buffer()` | 无 | `构造` | 未提供说明 |
| `create_readback_buffer()` | 无 | `构造` | 未提供说明 |
| `void create_upload_buffer() { D3D12_HEAP_PROPERTIES upload_heap = {}; upload_heap.Type = D3D12_HEAP_TYPE_UPLOAD; upload_heap.CreationNodeMask = 1; upload_heap.VisibleNodeMask = 1; D3D12_RESOURCE_DESC upload_desc = {}; upload_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; upload_desc.Alignment = 0; upload_desc.Width = m_size; upload_desc.Height = 1; upload_desc.DepthOrArraySize = 1; upload_desc.MipLevels = 1; upload_desc.Format = DXGI_FORMAT_UNKNOWN; upload_desc.SampleDesc.Count = 1; upload_desc.SampleDesc.Quality = 0; upload_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; upload_desc.Flags = D3D12_RESOURCE_FLAG_NONE; HRESULT hr = m_device->CreateCommittedResource( &upload_heap, D3D12_HEAP_FLAG_NONE, &upload_desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&m_upload_buffer) ); dx12_utils::check_hresult(hr, "创建UPLOAD缓冲区"); }` | hr: ) { D3D12_HEAP_PROPERTIES upload_heap = {}; upload_heap.Type = D3D12_HEAP_TYPE_UPLOAD; upload_heap.CreationNodeMask = 1; upload_heap.VisibleNodeMask = 1; D3D12_RESOURCE_DESC upload_desc = {}; upload_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; upload_desc.Alignment = 0; upload_desc.Width = m_size; upload_desc.Height = 1; upload_desc.DepthOrArraySize = 1; upload_desc.MipLevels = 1; upload_desc.Format = DXGI_FORMAT_UNKNOWN; upload_desc.SampleDesc.Count = 1; upload_desc.SampleDesc.Quality = 0; upload_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; upload_desc.Flags = D3D12_RESOURCE_FLAG_NONE; HRESULT = m_device->CreateCommittedResource( &upload_heap, D3D12_HEAP_FLAG_NONE, &upload_desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&m_upload_buffer) ); dx12_utils::check_hresult(hr, "创建UPLOAD缓冲区" | `void` | 未提供说明 |
| `HRESULT hr = m_device->CreateCommittedResource( &upload_heap, D3D12_HEAP_FLAG_NONE, &upload_desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&m_upload_buffer) )` | upload_heap: &, D3D12_HEAP_FLAG_NONE: D3D12_HEAP_FLAG_NONE, upload_desc: &, D3D12_RESOURCE_STATE_GENERIC_READ: D3D12_RESOURCE_STATE_GENERIC_READ, nullptr: nullptr, IID_PPV_ARGS(&m_upload_buffer): IID_PPV_ARGS(&m_upload_buffer) | `HRESULT hr = m_device->` | 未提供说明 |
| `dx12_utils::check_hresult(hr, "创建UPLOAD缓冲区")` | hr: hr, "创建UPLOAD缓冲区": "创建UPLOAD缓冲区" | `构造` | 未提供说明 |
| `void create_readback_buffer() { D3D12_HEAP_PROPERTIES readback_heap = {}; readback_heap.Type = D3D12_HEAP_TYPE_READBACK; readback_heap.CreationNodeMask = 1; readback_heap.VisibleNodeMask = 1; D3D12_RESOURCE_DESC readback_desc = {}; readback_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; readback_desc.Alignment = 0; readback_desc.Width = m_size; readback_desc.Height = 1; readback_desc.DepthOrArraySize = 1; readback_desc.MipLevels = 1; readback_desc.Format = DXGI_FORMAT_UNKNOWN; readback_desc.SampleDesc.Count = 1; readback_desc.SampleDesc.Quality = 0; readback_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; readback_desc.Flags = D3D12_RESOURCE_FLAG_NONE; HRESULT hr = m_device->CreateCommittedResource( &readback_heap, D3D12_HEAP_FLAG_NONE, &readback_desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&m_readback_buffer) ); dx12_utils::check_hresult(hr, "创建READBACK缓冲区"); }` | hr: ) { D3D12_HEAP_PROPERTIES readback_heap = {}; readback_heap.Type = D3D12_HEAP_TYPE_READBACK; readback_heap.CreationNodeMask = 1; readback_heap.VisibleNodeMask = 1; D3D12_RESOURCE_DESC readback_desc = {}; readback_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; readback_desc.Alignment = 0; readback_desc.Width = m_size; readback_desc.Height = 1; readback_desc.DepthOrArraySize = 1; readback_desc.MipLevels = 1; readback_desc.Format = DXGI_FORMAT_UNKNOWN; readback_desc.SampleDesc.Count = 1; readback_desc.SampleDesc.Quality = 0; readback_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; readback_desc.Flags = D3D12_RESOURCE_FLAG_NONE; HRESULT = m_device->CreateCommittedResource( &readback_heap, D3D12_HEAP_FLAG_NONE, &readback_desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&m_readback_buffer) ); dx12_utils::check_hresult(hr, "创建READBACK缓冲区" | `void` | 未提供说明 |
| `HRESULT hr = m_device->CreateCommittedResource( &readback_heap, D3D12_HEAP_FLAG_NONE, &readback_desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&m_readback_buffer) )` | readback_heap: &, D3D12_HEAP_FLAG_NONE: D3D12_HEAP_FLAG_NONE, readback_desc: &, D3D12_RESOURCE_STATE_COPY_DEST: D3D12_RESOURCE_STATE_COPY_DEST, nullptr: nullptr, IID_PPV_ARGS(&m_readback_buffer): IID_PPV_ARGS(&m_readback_buffer) | `HRESULT hr = m_device->` | 未提供说明 |
| `dx12_utils::check_hresult(hr, "创建READBACK缓冲区")` | hr: hr, "创建READBACK缓冲区": "创建READBACK缓冲区" | `构造` | 未提供说明 |

### `dx12_staging_buffer_pool`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~dx12_staging_buffer_pool()` | 无 | `析构` | 未提供说明 |
| `public: dx12_staging_buffer_pool(ID3D12Device* device, size_t default_size = 1024 * 1024) : m_device(device), m_default_size(default_size) { RHI_TRACE(info, "<DX12_Staging_Buffer_Pool> 创建暂存缓冲区池"); }` | device: ID3D12Device*, default_size: size_t = 1024 * 1024) : m_device(device), m_default_size(default_size) { RHI_TRACE(info, "<DX12_Staging_Buffer_Pool> 创建暂存缓冲区池": "<DX12_Staging_Buffer_Pool> 创建暂存缓冲区池" | `public:` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_Staging_Buffer_Pool> 创建暂存缓冲区池")` | _log: MES::, "<DX12_Staging_Buffer_Pool> 创建暂存缓冲区池": "<DX12_Staging_Buffer_Pool> 创建暂存缓冲区池" | `构造` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_Staging_Buffer_Pool> 销毁暂存缓冲区池")` | _log: MES::, "<DX12_Staging_Buffer_Pool> 销毁暂存缓冲区池": "<DX12_Staging_Buffer_Pool> 销毁暂存缓冲区池" | `构造` | 未提供说明 |
| `std::shared_ptr<dx12_staging_buffer> allocate(size_t size, staging_buffer_type type = staging_buffer_type::bidirectional) { staging_buffer_desc desc; desc.size = size; desc.staging_type = type; auto buffer = std::make_shared<dx12_staging_buffer>(m_device, desc); m_buffers.push_back(buffer); return buffer; }` | size: size_t, buffer: staging_buffer_type type = staging_buffer_type::bidirectional) { staging_buffer_desc desc; desc.size = size; desc.staging_type = type; auto = std::make_shared<dx12_staging_buffer>(m_device, buffer: desc); m_buffers.push_back( | `std::shared_ptr<dx12_staging_buffer>` | 未提供说明 |
| `m_buffers.push_back(buffer)` | buffer: buffer | `m_buffers.` | 未提供说明 |
| `void reset() { m_buffers.clear(); RHI_TRACE(info, "<DX12_Staging_Buffer_Pool> 重置缓冲区池"); }` | _log: ) { m_buffers.clear(); RHI_TRACE(info, "<DX12_Staging_Buffer_Pool> 重置缓冲区池": "<DX12_Staging_Buffer_Pool> 重置缓冲区池" | `void` | 未提供说明 |
| `m_buffers.clear()` | 无 | `m_buffers.` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_Staging_Buffer_Pool> 重置缓冲区池")` | _log: MES::, "<DX12_Staging_Buffer_Pool> 重置缓冲区池": "<DX12_Staging_Buffer_Pool> 重置缓冲区池" | `构造` | 未提供说明 |
| `size_t get_buffer_count() const { return m_buffers.size(); }` | ) const { return m_buffers.size(: ) const { return m_buffers.size( | `size_t` | 未提供说明 |
| `return m_buffers.size()` | 无 | `return m_buffers.` | 未提供说明 |
| `size_t get_total_memory() const { size_t total = 0; for (const auto& buf : m_buffers) { total += buf->get_size(); } return total; }` | ) const { size_t total = 0; for (const auto& buf : m_buffers) { total +: ) const { size_t total = 0; for (const auto& buf : m_buffers) { total + = buf->get_size( | `size_t` | 未提供说明 |
| `total += buf->get_size()` | 无 | `total += buf->` | 未提供说明 |

### `dx12_buffer_pool`

继承关系：`public rhi::buffer_pool, public std::enable_shared_from_this<dx12_buffer_pool>`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~dx12_buffer_pool() override` | 无 | `析构` | 未提供说明 |
| `size_t retire_until(uint64_t submit_seq) override { size_t retired = 0; while (!m_pending.empty() && m_pending.front().release_seq <= submit_seq) { dx12_staging_buffer* buf = m_pending.front().buf; m_pending.pop_front(); const size_t key = bucket_key(buf->get_size()); m_free[key].push_back(buf); ++retired; auto it = m_free.find(key); if (it != m_free.end()) { const size_t cap = max_resident_for_bucket(key); if (it->second.size() > cap) { evict_from_bucket(key, it->second.size() - cap); } } const size_t total_free = free_count()` | total_free: uint64_t submit_seq) override { size_t retired = 0; while (!m_pending.empty() && m_pending.front().release_seq <= submit_seq) { dx12_staging_buffer* buf = m_pending.front().buf; m_pending.pop_front(); const size_t key = bucket_key(buf->get_size()); m_free[key].push_back(buf); ++retired; auto it = m_free.find(key); if (it != m_free.end()) { const size_t cap = max_resident_for_bucket(key); if (it->second.size() > cap) { evict_from_bucket(key, it->second.size() - cap); } } const size_t = free_count( | `size_t` | 返回本次实际退役（pending→free）的缓冲数（P2-1 描述符缓存「无退役则保留」判据） |
| `if (total_free > k_max_total_free) { evict_global_lru(total_free - k_max_total_free)` | k_max_total_free: total_free > k_max_total_free) { evict_global_lru(total_free - | `构造` | 未提供说明 |
| `} } return retired; } uint64_t current_submit_seq() const override` | 无 | `} } return retired; } uint64_t` | 未提供说明 |
| `if (victim.first == m_free.end()) break` | victim.first =: victim.first = = m_free.end() | `构造` | 未提供说明 |
| `bytes += delete_free_at(victim.first, victim.second)` | first: victim., second: victim. | `bytes +=` | 未提供说明 |
| `} void touch(dx12_staging_buffer* buf) { ++m_use_seq` | buf: dx12_staging_buffer* | `} void` | LRU 时戳：命中复用 / 新建成功 / 归还时刷新（单调递增，驱逐时选最旧者） |
| `} dx12_staging_buffer* obtain_raw(size_t size_bytes) { const size_t key = bucket_key(size_bytes)` | key: size_t size_bytes) { const size_t = bucket_key(size_bytes | `} dx12_staging_buffer*` | 未提供说明 |
| `auto it = m_free.find(key)` | key: key | `auto it = m_free.` | ① 桶驻留预算 LRU 物理驱逐：空闲数超上限时删除最久未用者 |
| `if (it != m_free.end() && !it->second.empty())` | it !: it ! = m_free.end() && !it->second.empty() | `构造` | 未提供说明 |
| `public: explicit dx12_buffer_pool(ID3D12Device* device) : m_device(device) { RHI_TRACE(info, "<DX12_Buffer_Pool> 创建DX12显存缓冲池"); }` | _inf: ID3D12Device* device) : m_device(device) { RHI_TRACE(info, "<DX12_Buffer_Pool> 创建DX12显存缓冲池": "<DX12_Buffer_Pool> 创建DX12显存缓冲池" | `public: explicit` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_Buffer_Pool> 创建DX12显存缓冲池")` | _inf: MES::, "<DX12_Buffer_Pool> 创建DX12显存缓冲池": "<DX12_Buffer_Pool> 创建DX12显存缓冲池" | `构造` | 未提供说明 |
| `m_free.clear()` | 无 | `m_free.` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_Buffer_Pool> 销毁DX12显存缓冲池")` | _inf: MES::, "<DX12_Buffer_Pool> 销毁DX12显存缓冲池": "<DX12_Buffer_Pool> 销毁DX12显存缓冲池" | `构造` | 未提供说明 |
| `AI::network::gpu::gpu_tensor acquire(size_t size_bytes) override { AI::network::gpu::gpu_tensor t; t.element_count = size_bytes / sizeof(float); t.host_data.resize(t.element_count, 0.0f); dx12_staging_buffer* raw = obtain_raw(size_bytes); if (!raw) { RHI_TRACE(info, "<DX12_Buffer_Pool> acquire 失败：" + std::to_string(size_bytes) + " 字节显存分配失败，返回空 buffer"); return t; } std::shared_ptr<dx12_buffer_pool> self = shared_from_this(); t.buffer = std::shared_ptr<rhi::buffer>(raw, [self](rhi::buffer* b) { self->retire_raw(static_cast<dx12_staging_buffer*>(b)); }); return t; }` | element_count: size_t size_bytes) override { AI::network::gpu::gpu_tensor t; t. = size_bytes / sizeof(float); t.host_data.resize(t.element_count, raw: 0.0f); dx12_staging_buffer* = obtain_raw(size_bytes); if (!raw) { RHI_TRACE(info, "<DX12_Buffer_Pool> acquire 失败：{} 字节显存分配失败，返回空 buffer": "<DX12_Buffer_Pool> acquire 失败：{} 字节显存分配失败，返回空 buffer", buffer: size_bytes); return t; } std::shared_ptr<dx12_buffer_pool> self = shared_from_this(); t. = std::shared_ptr<rhi::buffer>(raw, [self](rhi::buffer* b) { self->retire_raw(static_cast<dx12_staging_buffer*>(b)); }: [self](rhi::buffer* b) { self->retire_raw(static_cast<dx12_staging_buffer*>(b)); } | `AI::network::gpu::gpu_tensor` | ---- rhi::buffer_pool 接口实现 ---- |
| `t.host_data.resize(t.element_count, 0.0f)` | element_count: t., f: 0.0 | `t.host_data.` | 未提供说明 |
| `dx12_staging_buffer* raw = obtain_raw(size_bytes)` | size_bytes: size_bytes | `dx12_staging_buffer* raw =` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_Buffer_Pool> acquire 失败：" + std::to_string(size_bytes) + " 字节显存分配失败，返回空 buffer")` | _war: MES::, "<DX12_Buffer_Pool> acquire 失败：{} 字节显存分配失败，返回空 buffer": "<DX12_Buffer_Pool> acquire 失败：{} 字节显存分配失败，返回空 buffer", size_bytes: size_bytes | `构造` | 显存分配失败：返回空 buffer 并显式告警，不得静默继续 |
| `std::shared_ptr<dx12_buffer_pool> self = shared_from_this()` | 无 | `std::shared_ptr<dx12_buffer_pool> self =` | 自定义删除器：最后引用析构时归还池（进 pending），而非销毁 COM 资源 |
| `self->retire_raw(static_cast<dx12_staging_buffer*>(b))` | static_cast<dx12_staging_buffer*>(b): static_cast<dx12_staging_buffer*>(b) | `self->` | 未提供说明 |
| `void release(AI::network::gpu::gpu_tensor buf) override { if (buf.buffer) { buf.buffer.reset(); } }` | AI::network::gpu::gpu_tensor buf) override { if (buf.buffer) { buf.buffer.reset(: AI::network::gpu::gpu_tensor buf) override { if (buf.buffer) { buf.buffer.reset( | `void` | 未提供说明 |
| `buf.buffer.reset()` | 无 | `buf.buffer.` | 未提供说明 |
| `m_pending.pop_front()` | 无 | `m_pending.` | 未提供说明 |
| `const size_t key = bucket_key(buf->get_size())` | buf->get_size(): buf->get_size() | `const size_t key =` | 回 free 表：键用 2 幂桶（新建时 desc.size 已取整为桶大小， bucket_key 幂等 |
| `m_free[key].push_back(buf)` | buf: buf | `m_free[key].` | 未提供说明 |
| `const size_t cap = max_resident_for_bucket(key)` | key: key | `const size_t cap =` | 未提供说明 |
| `evict_from_bucket(key, it->second.size() - cap)` | key: key, cap: it->second.size() - | `构造` | 未提供说明 |
| `const size_t total_free = free_count()` | 无 | `const size_t total_free =` | ② 空闲对象总数上限：超限时按【全局 LRU】（跨桶）补驱逐（P2-1： 仅清当前桶在其余桶仍超限时收敛不了 |
| `evict_global_lru(total_free - k_max_total_free)` | k_max_total_free: total_free - | `构造` | 未提供说明 |
| `std::string stats_summary() override { return "created=" + std::to_string(m_created_count) + " reused=" + std::to_string(m_reused_count) + " pending=" + std::to_string(m_pending.size()) + " free=" + std::to_string(free_count()) + " bytes=" + std::to_string(total_bytes()) + " evicted=" + std::to_string(m_evicted_count); }` | evicted: ) override { return "created=" + std::to_string(m_created_count) + " reused=" + std::to_string(m_reused_count) + " pending=" + std::to_string(m_pending.size()) + " free=" + std::to_string(free_count()) + " bytes=" + std::to_string(total_bytes()) + " = " + std::to_string(m_evicted_count | `std::string` | 紧凑统计摘要（供训练每 epoch 健康输出融合）：created/reused/pending/free/bytes + evicted（累计 LRU/OOM 救援物理回收数，便于训练日志观察卸载是否发生） |
| `return "created=" + std::to_string(m_created_count) + " reused=" + std::to_string(m_reused_count) + " pending=" + std::to_string(m_pending.size()) + " free=" + std::to_string(free_count()) + " bytes=" + std::to_string(total_bytes()) + " evicted=" + std::to_string(m_evicted_count)` | evicted: m_created_count) + " reused=" + std::to_string(m_reused_count) + " pending=" + std::to_string(m_pending.size()) + " free=" + std::to_string(free_count()) + " bytes=" + std::to_string(total_bytes()) + " = " + std::to_string(m_evicted_count | `return "created=" +` | 未提供说明 |
| `size_t created_count() const { return m_created_count; }` | 无 | `size_t` | 累计新建的 dx12_staging_buffer 对象数（池空时新建） |
| `size_t reused_count() const { return m_reused_count; }` | 无 | `size_t` | 累计命中空闲表复用的次数 |
| `size_t free_count() const { size_t n = 0; for (auto& [key, list] : m_free) n += list.size(); return n; }` | ) const { size_t n = 0; for (auto& [key, list] : m_free) n +: ) const { size_t n = 0; for (auto& [key, list] : m_free) n + = list.size( | `size_t` | 当前空闲表缓冲总数（可复用） |
| `for (auto& [key, list] : m_free) n += list.size()` | auto& [key, list] : m_free) n +: auto& [key, list] : m_free) n + = list.size( | `构造` | 未提供说明 |
| `size_t pending_count() const { return m_pending.size(); }` | ) const { return m_pending.size(: ) const { return m_pending.size( | `size_t` | 当前 pending 延迟退役队列长度（未确认，不可复用） |
| `return m_pending.size()` | 无 | `return m_pending.` | 当前 pending 延迟退役队列长度（未确认，不可复用） |
| `size_t evicted_count() const { return m_evicted_count; }` | 无 | `size_t` | 累计物理驱逐数（LRU 超预算 + 空闲总数上限 + OOM 救援，stats_summary 的 evicted 字段） |
| `void set_bucket_vram_budget(size_t bytes) { m_bucket_vram_budget = bytes; }` | bytes: size_t | `void` | 每桶空闲驻留字节预算（默认 64MB） |
| `std::pair<size_t, size_t> emergency_evict_bucket(size_t size_bytes) { const size_t target = bucket_key(size_bytes); size_t evicted = 0; size_t bytes = 0; while (bytes < target) { auto victim = find_global_lru_victim(); if (victim.first == m_free.end()) break; bytes += delete_free_at(victim.first, victim.second); ++evicted; } return { evicted, bytes }; }` | size_t size_bytes) { const size_t target = bucket_key(size_bytes); size_t evicted = 0; size_t bytes = 0; while (bytes < target) { auto victim = find_global_lru_victim(); if (victim.first == m_free.end()) break; bytes +: size_t size_bytes) { const size_t target = bucket_key(size_bytes); size_t evicted = 0; size_t bytes = 0; while (bytes < target) { auto victim = find_global_lru_victim(); if (victim.first == m_free.end()) break; bytes + = delete_free_at(victim.first, victim.second | `std::pair<size_t, size_t>` | OOM 救援路径的确定性测试入口：【跨桶】按全局 LRU 序紧急驱逐全部桶的 空闲缓冲，直到累计释放字节 ≥ 请求桶大小（bucket_key(size_bytes)，物理 delete 释放 ID3D12Resource |
| `const size_t target = bucket_key(size_bytes)` | size_bytes: size_bytes | `const size_t target =` | 未提供说明 |
| `auto victim = find_global_lru_victim()` | 无 | `auto victim =` | 未提供说明 |
| `size_t total_bytes() const { size_t total = 0; for (auto& [key, list] : m_free) total += key * list.size(); for (auto& e : m_pending) total += e.buf->get_size(); return total; }` | ) const { size_t total = 0; for (auto& [key, list] : m_free) total += key * list.size(); for (auto& e : m_pending) total +: ) const { size_t total = 0; for (auto& [key, list] : m_free) total += key * list.size(); for (auto& e : m_pending) total + = e.buf->get_size( | `size_t` | 池内全部缓冲总字节数（空闲 + pending） |
| `for (auto& [key, list] : m_free) total += key * list.size()` | auto& [key, list] : m_free) total +: auto& [key, list] : m_free) total + = key * list.size( | `构造` | 未提供说明 |
| `for (auto& e : m_pending) total += e.buf->get_size()` | auto& e : m_pending) total +: auto& e : m_pending) total + = e.buf->get_size( | `构造` | 未提供说明 |
| `void reset() { size_t freed = 0; for (auto& [key, list] : m_free) freed += list.size(); freed += m_pending.size(); for (auto& [key, list] : m_free) { for (dx12_staging_buffer* b : list) delete b; } for (auto& e : m_pending) delete e.buf; m_free.clear(); m_pending.clear(); m_last_use.clear(); m_created_count = 0; m_reused_count = 0; m_evicted_count = 0; m_use_seq = 0; m_submit_seq = 0; if (freed > 0) ++m_generation_; }` | m_submit_seq: ) { size_t freed = 0; for (auto& [key, list] : m_free) freed += list.size(); freed += m_pending.size(); for (auto& [key, list] : m_free) { for (dx12_staging_buffer* b : list) delete b; } for (auto& e : m_pending) delete e.buf; m_free.clear(); m_pending.clear(); m_last_use.clear(); m_created_count = 0; m_reused_count = 0; m_evicted_count = 0; m_use_seq = 0; = 0; if (freed > 0 | `void` | 清空池内全部缓冲并复位统计（测试隔离 / 重建用） 注：仍在用户侧存活的缓冲不受影响（其删除器持有池 shared_ptr，归还时正常入队） |
| `for (auto& [key, list] : m_free) freed += list.size()` | auto& [key, list] : m_free) freed +: auto& [key, list] : m_free) freed + = list.size( | `构造` | 未提供说明 |
| `static size_t bucket_key(size_t size_bytes) { size_t key = 1024; while (key < size_bytes) key <<= 1; return key; }` | key: size_t size_bytes) { size_t = 1024; while (key < size_bytes | `size_t` | 2 幂分桶：返回 >= size_bytes 的最小 2 幂（最小桶 1KB），与 GL pool 同口径 |
| `dx12_staging_buffer* obtain_raw(size_t size_bytes) { const size_t key = bucket_key(size_bytes); auto it = m_free.find(key); if (it != m_free.end() && !it->second.empty()) { dx12_staging_buffer* buf = it->second.back(); it->second.pop_back(); ++m_reused_count; touch(buf); return buf; } staging_buffer_desc desc; desc.size = key; desc.type = buffer_type::storage; desc.usage = buffer_usage::storage_buffer; desc.staging_type = staging_buffer_type::device; try { auto* buf = new dx12_staging_buffer(m_device.Get(), desc); ++m_created_count; touch(buf); return buf; } catch (const rhi_error&) { const auto rescued = emergency_evict_bucket(size_bytes); if (rescued.first > 0) { RHI_TRACE(info, "<DX12_Buffer_Pool> OOM 救援：驱逐 " + std::to_string(rescued.first) + " 个空闲缓冲释放 " + std::to_string(rescued.second) + " 字节后重试"); } try { auto* buf = new dx12_staging_buffer(m_device.Get(), desc); ++m_created_count; touch(buf); return buf; } catch (const rhi_error& e2) { RHI_TRACE(info, "<DX12_Buffer_Pool> 显存分配失败(救援驱逐 " + std::to_string(rescued.first) + " 个空闲缓冲后重试仍失败): " + std::string(e2.what())); return nullptr; } } }` | buf: size_t size_bytes) { const size_t key = bucket_key(size_bytes); auto it = m_free.find(key); if (it != m_free.end() && !it->second.empty()) { dx12_staging_buffer* buf = it->second.back(); it->second.pop_back(); ++m_reused_count; touch(buf); return buf; } staging_buffer_desc desc; desc.size = key; desc.type = buffer_type::storage; desc.usage = buffer_usage::storage_buffer; desc.staging_type = staging_buffer_type::device; try { auto* buf = new dx12_staging_buffer(m_device.Get(), desc); ++m_created_count; touch(buf); return buf; } catch (const rhi_error&) { const auto rescued = emergency_evict_bucket(size_bytes); if (rescued.first > 0) { RHI_TRACE(info, "<DX12_Buffer_Pool> OOM 救援：驱逐 " + std::to_string(rescued.first) + " 个空闲缓冲释放 " + std::to_string(rescued.second) + " 字节后重试"); } try { auto* = new dx12_staging_buffer(m_device.Get(), desc); ++m_created_count; touch(buf); return buf; } catch (const rhi_error& e2) { RHI_TRACE(info, "<DX12_Buffer_Pool> 显存分配失败(救援驱逐 {} 个空闲缓冲后重试仍失败): {}", rescued.first, std::string(e2.what()) | `dx12_staging_buffer*` | 池内取缓冲：空闲表命中则复用（同桶任意 <= 桶大小的请求均可服务）， 否则新建 device 缓冲 |
| `dx12_staging_buffer* buf = it->second.back()` | 无 | `dx12_staging_buffer* buf = it->second.` | 未提供说明 |
| `it->second.pop_back()` | 无 | `it->second.` | 未提供说明 |
| `touch(buf)` | buf: buf | `构造` | 未提供说明 |
| `auto* buf = new dx12_staging_buffer(m_device.Get(), desc)` | m_device.Get(): m_device.Get(), desc: desc | `auto* buf = new` | 未提供说明 |
| `const auto rescued = emergency_evict_bucket(size_bytes)` | size_bytes: size_bytes | `const auto rescued =` | ===== OOM 救援（贴边崩溃直接解药，P0-1 跨桶修正）===== 显存分配失败（如 E_OUTOFMEMORY，check_hresult 抛 rhi_error）： 1) 按全局 LRU 跨桶紧急驱逐空闲缓冲（进本分支即请求桶 free 已空， 只清同桶恒 {0,0}——必须跨桶释放显存重试才有意义） |
| `RHI_TRACE(info, "<DX12_Buffer_Pool> OOM 救援：驱逐 " + std::to_string(rescued.first) + " 个空闲缓冲释放 " + std::to_string(rescued.second) + " 字节后重试")` | _war: MES::, "<DX12_Buffer_Pool> OOM 救援：驱逐 {} 个空闲缓冲释放 {} 字节后重试": "<DX12_Buffer_Pool> OOM 救援：驱逐 {} 个空闲缓冲释放 {} 字节后重试", first: rescued., second: rescued. | `构造` | 未提供说明 |
| `RHI_TRACE(info, "<DX12_Buffer_Pool> 显存分配失败(救援驱逐 " + std::to_string(rescued.first) + " 个空闲缓冲后重试仍失败): " + std::string(e2.what()))` | _err: MES::, "<DX12_Buffer_Pool> 显存分配失败(救援驱逐 {} 个空闲缓冲后重试仍失败): {}": "<DX12_Buffer_Pool> 显存分配失败(救援驱逐 {} 个空闲缓冲后重试仍失败): {}", first: rescued., std::string(e2.what()): std::string(e2.what()) | `构造` | 3) 仍失败：返回 nullptr，由 acquire 的告警分支转成可诊断的空 buffer， 而非未处理异常直接终止进程 |
| `void retire_raw(dx12_staging_buffer* raw) { raw->unmap(); m_pending.push_back({raw, m_submit_seq}); touch(raw); }` | raw: dx12_staging_buffer* raw) { raw->unmap(); m_pending.push_back({raw, m_submit_seq}); touch( | `void` | 归还底层缓冲到 pending 延迟退役队列（标记当前提交序号） |
| `raw->unmap()` | 无 | `raw->` | 归还前解除映射，保证池内缓冲状态干净（未 map 时 unmap 为幂等空操作） |
| `m_pending.push_back({raw, m_submit_seq})` | raw: {, m_submit_seq}: m_submit_seq} | `m_pending.` | 未提供说明 |
| `touch(raw)` | raw: raw | `构造` | 未提供说明 |
| `size_t max_resident_for_bucket(size_t key) const { return std::max<size_t>(2, m_bucket_vram_budget / key); }` | size_t key) const { return std::max<size_t>(2: size_t key) const { return std::max<size_t>(2, key: m_bucket_vram_budget / | `size_t` | 桶驻留上限（空闲表内该桶最多物理驻留的缓冲数）：按每桶字节预算折算， 下限 2 防抖动（热缓冲来回驱逐/重建） |
| `std::pair<free_table::iterator, size_t> find_global_lru_victim() { auto best = m_free.end(); size_t best_idx = 0; uint64_t oldest = UINT64_MAX; for (auto it = m_free.begin(); it != m_free.end(); ++it) { auto& list = it->second; for (size_t i = 0; i < list.size(); ++i) { auto uit = m_last_use.find(list[i]); const uint64_t u = (uit == m_last_use.end()) ? 0ull : uit->second; if (u < oldest) { oldest = u; best = it; best_idx = i; } } } return { best, best_idx }; }` | ) { auto best = m_free.end(); size_t best_idx = 0; uint64_t oldest = UINT64_MAX; for (auto it = m_free.begin(); it != m_free.end(); ++it) { auto& list = it->second; for (size_t i = 0; i < list.size(); ++i) { auto uit = m_last_use.find(list[i]); const uint64_t u = (uit =: ) { auto best = m_free.end(); size_t best_idx = 0; uint64_t oldest = UINT64_MAX; for (auto it = m_free.begin(); it != m_free.end(); ++it) { auto& list = it->second; for (size_t i = 0; i < list.size(); ++i) { auto uit = m_last_use.find(list[i]); const uint64_t u = (uit = = m_last_use.end()) ? 0ull : uit->second; if (u < oldest | `std::pair<free_table::iterator, size_t>` | 跨桶全局 LRU 受害者：在【全部桶】的空闲表中找最久未用者（缺时戳视作 0 = 最旧） |
| `auto best = m_free.end()` | 无 | `auto best = m_free.` | 未提供说明 |
| `for (auto it = m_free.begin()` | it: auto = m_free.begin( | `构造` | 未提供说明 |
| `auto uit = m_last_use.find(list[i])` | list: list[i] | `auto uit = m_last_use.` | 未提供说明 |
| `size_t delete_free_at(free_table::iterator it, size_t idx) { auto& list = it->second; dx12_staging_buffer* victim = list[idx]; const size_t bytes = victim->get_size(); list.erase(list.begin() + static_cast<std::ptrdiff_t>(idx)); m_last_use.erase(victim); delete victim; ++m_evicted_count; ++m_generation_; return bytes; }` | it: free_table::iterator, bytes: size_t idx) { auto& list = it->second; dx12_staging_buffer* victim = list[idx]; const size_t = victim->get_size(); list.erase(list.begin() + static_cast<std::ptrdiff_t>(idx)); m_last_use.erase(victim | `size_t` | 物理删除空闲表中指定条目（池内唯一 delete 收敛点，除析构/reset 外）： delete 触发 dx12_staging_buffer 析构释放 ID3D12Resource（DEFAULT 显存归还 驱动），同步 m_last_use 与累计驱逐计数，并递增池纪元 m_generation_ （P1-1：描述符缓存完整键混入纪元，驱逐后跨调度器缓存一律 miss 重建） |
| `const size_t bytes = victim->get_size()` | 无 | `const size_t bytes = victim->` | 未提供说明 |
| `list.erase(list.begin() + static_cast<std::ptrdiff_t>(idx))` | list.begin() + static_cast<std::ptrdiff_t>(idx): list.begin() + static_cast<std::ptrdiff_t>(idx) | `list.` | 未提供说明 |
| `m_last_use.erase(victim)` | victim: victim | `m_last_use.` | 未提供说明 |
| `std::pair<size_t, size_t> evict_from_bucket(size_t key, size_t count) { auto it = m_free.find(key); if (it == m_free.end() \|\| count == 0) return { 0, 0 }; auto& list = it->second; size_t evicted = 0; size_t bytes = 0; while (evicted < count && !list.empty()) { size_t victim_idx = 0; uint64_t oldest = UINT64_MAX; for (size_t i = 0; i < list.size(); ++i) { auto uit = m_last_use.find(list[i]); const uint64_t u = (uit == m_last_use.end()) ? 0ull : uit->second; if (u < oldest) { oldest = u; victim_idx = i; } } bytes += delete_free_at(it, victim_idx); ++evicted; } return { evicted, bytes }; }` | key: size_t, size_t count) { auto it = m_free.find(key); if (it == m_free.end() \|\| count == 0) return { 0, 0 }; auto& list = it->second; size_t evicted = 0; size_t bytes = 0; while (evicted < count && !list.empty()) { size_t victim_idx = 0; uint64_t oldest = UINT64_MAX; for (size_t i = 0; i < list.size(); ++i) { auto uit = m_last_use.find(list[i]); const uint64_t u = (uit == m_last_use.end()) ? 0ull : uit->second; if (u < oldest) { oldest = u; victim_idx = i; } } bytes +: size_t count) { auto it = m_free.find(key); if (it == m_free.end() \|\| count == 0) return { 0, 0 }; auto& list = it->second; size_t evicted = 0; size_t bytes = 0; while (evicted < count && !list.empty()) { size_t victim_idx = 0; uint64_t oldest = UINT64_MAX; for (size_t i = 0; i < list.size(); ++i) { auto uit = m_last_use.find(list[i]); const uint64_t u = (uit == m_last_use.end()) ? 0ull : uit->second; if (u < oldest) { oldest = u; victim_idx = i; } } bytes + = delete_free_at(it, victim_idx | `std::pair<size_t, size_t>` | 从指定桶空闲表按 LRU 序物理驱逐至多 count 个缓冲： 桶内逐个选最久未用者删除（语义与改前逐位一致），返回 {实际驱逐数, 释放字节数} |
| `bytes += delete_free_at(it, victim_idx)` | it: it, victim_idx: victim_idx | `bytes +=` | 未提供说明 |
| `std::pair<size_t, size_t> evict_global_lru(size_t count) { size_t evicted = 0; size_t bytes = 0; while (evicted < count) { auto victim = find_global_lru_victim(); if (victim.first == m_free.end()) break; bytes += delete_free_at(victim.first, victim.second); ++evicted; } return { evicted, bytes }; }` | size_t count) { size_t evicted = 0; size_t bytes = 0; while (evicted < count) { auto victim = find_global_lru_victim(); if (victim.first == m_free.end()) break; bytes +: size_t count) { size_t evicted = 0; size_t bytes = 0; while (evicted < count) { auto victim = find_global_lru_victim(); if (victim.first == m_free.end()) break; bytes + = delete_free_at(victim.first, victim.second | `std::pair<size_t, size_t>` | 跨桶全局 LRU 物理驱逐至多 count 个缓冲（空闲总数超限时的补驱逐入口， P2-1：从全部桶的全局最旧者起驱逐，而非仅当前键的桶） |

### `dx12_transfer_staging_pool`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~dx12_transfer_staging_pool()` | 无 | `析构` | 未提供说明 |
| `if (eq->second.empty()) m_free.erase(eq); } else` | eq: eq->second.empty()) m_free.erase( | `构造` | 未提供说明 |
| `public: dx12_transfer_staging_pool(ID3D12Device* device, D3D12_HEAP_TYPE heap_type, size_t soft_cap_bytes = 256 * 1024 * 1024) : m_device(device), m_heap_type(heap_type), m_soft_cap_bytes(soft_cap_bytes) {}` | device: ID3D12Device*, heap_type: D3D12_HEAP_TYPE, soft_cap_bytes: size_t = 256 * 1024 * 1024) : m_device(device), m_heap_type(heap_type), m_soft_cap_bytes(soft_cap_bytes | `public:` | 未提供说明 |
| `shutdown()` | 无 | `构造` | 未提供说明 |
| `staging* acquire(size_t bytes) { const size_t key = align512(bytes); std::lock_guard<std::mutex> lock(m_mutex); auto eq = m_free.find(key); staging* s = nullptr; if (eq != m_free.end() && !eq->second.empty()) { s = eq->second.back(); eq->second.pop_back(); if (eq->second.empty()) m_free.erase(eq); } else { auto it = m_free.upper_bound(key); if (it != m_free.end()) { s = it->second.back(); it->second.pop_back(); if (it->second.empty()) m_free.erase(it); } } if (s) { ++m_reuse_count; return s; } if (m_total_bytes + key <= m_soft_cap_bytes \|\| m_free.empty()) { staging* ns = create(key); if (ns) { m_total_bytes += key; ++m_created_count; ++m_count; } return ns; } if (m_free.empty()) return nullptr; size_t need = (m_total_bytes + key) > m_soft_cap_bytes ? (m_total_bytes + key) - m_soft_cap_bytes : 0; size_t freed = 0; while (!m_free.empty() && freed < need) { auto largest = std::prev(m_free.end()); staging* b = largest->second.back(); largest->second.pop_back(); freed += largest->first; m_total_bytes -= largest->first; --m_count; if (largest->second.empty()) m_free.erase(largest); destroy(b); } if (m_total_bytes + key <= m_soft_cap_bytes) { staging* ns = create(key); if (ns) { m_total_bytes += key; ++m_created_count; ++m_count; } return ns; } return nullptr; }` | ns: size_t bytes) { const size_t key = align512(bytes); std::lock_guard<std::mutex> lock(m_mutex); auto eq = m_free.find(key); staging* s = nullptr; if (eq != m_free.end() && !eq->second.empty()) { s = eq->second.back(); eq->second.pop_back(); if (eq->second.empty()) m_free.erase(eq); } else { auto it = m_free.upper_bound(key); if (it != m_free.end()) { s = it->second.back(); it->second.pop_back(); if (it->second.empty()) m_free.erase(it); } } if (s) { ++m_reuse_count; return s; } if (m_total_bytes + key <= m_soft_cap_bytes \|\| m_free.empty()) { staging* ns = create(key); if (ns) { m_total_bytes += key; ++m_created_count; ++m_count; } return ns; } if (m_free.empty()) return nullptr; size_t need = (m_total_bytes + key) > m_soft_cap_bytes ? (m_total_bytes + key) - m_soft_cap_bytes : 0; size_t freed = 0; while (!m_free.empty() && freed < need) { auto largest = std::prev(m_free.end()); staging* b = largest->second.back(); largest->second.pop_back(); freed += largest->first; m_total_bytes -= largest->first; --m_count; if (largest->second.empty()) m_free.erase(largest); destroy(b); } if (m_total_bytes + key <= m_soft_cap_bytes) { staging* = create(key); if (ns | `staging*` | 取一块 ≥ bytes 的暂存（最小适配） |
| `const size_t key = align512(bytes)` | bytes: bytes | `const size_t key =` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(m_mutex)` | m_mutex: m_mutex | `std::lock_guard<std::mutex>` | 未提供说明 |
| `auto eq = m_free.find(key)` | key: key | `auto eq = m_free.` | 1) 空闲表最小适配复用 |
| `s = eq->second.back()` | 无 | `s = eq->second.` | 未提供说明 |
| `eq->second.pop_back()` | 无 | `eq->second.` | 未提供说明 |
| `auto it = m_free.upper_bound(key)` | key: key | `auto it = m_free.` | 未提供说明 |
| `if (it->second.empty()) m_free.erase(it)` | it: it->second.empty()) m_free.erase( | `构造` | 未提供说明 |
| `staging* ns = create(key)` | key: key | `staging* ns =` | 未提供说明 |
| `auto largest = std::prev(m_free.end())` | m_free.end(): m_free.end() | `auto largest =` | 未提供说明 |
| `if (largest->second.empty()) m_free.erase(largest)` | largest: largest->second.empty()) m_free.erase( | `构造` | 未提供说明 |
| `destroy(b)` | b: b | `构造` | 未提供说明 |
| `void release(staging* s) { if (!s) return; std::lock_guard<std::mutex> lock(m_mutex); m_free[s->size].push_back(s); }` | s: staging* s) { if (!s) return; std::lock_guard<std::mutex> lock(m_mutex); m_free[s->size].push_back( | `void` | 归还暂存：传输已同步 wait，可直接回空闲表复用 |
| `m_free[s->size].push_back(s)` | s: s | `m_free[s->size].` | 未提供说明 |
| `void evict_free() { std::lock_guard<std::mutex> lock(m_mutex); for (auto& [k, list] : m_free) { for (staging* b : list) { m_total_bytes -= b->size; --m_count; destroy(b); } } m_free.clear(); }` | ) { std::lock_guard<std::mutex> lock(m_mutex); for (auto& [k, list] : m_free) { for (staging* b : list) { m_total_bytes -: ) { std::lock_guard<std::mutex> lock(m_mutex); for (auto& [k, list] : m_free) { for (staging* b : list) { m_total_bytes - = b->size; --m_count; destroy(b); } } m_free.clear( | `void` | 驱逐所有空闲暂存并释放其资源（显存/系统内存回收），在途的除外 |
| `m_free.clear()` | 无 | `m_free.` | 未提供说明 |
| `void shutdown() { evict_free(); std::lock_guard<std::mutex> lock(m_mutex); m_total_bytes = 0; m_count = 0; }` | m_mutex: ) { evict_free(); std::lock_guard<std::mutex> lock( | `void` | 未提供说明 |
| `evict_free()` | 无 | `构造` | 未提供说明 |
| `size_t total_bytes() const { return m_total_bytes; }` | 无 | `size_t` | 健康统计 |
| `size_t count() const { return m_count; }` | 无 | `size_t` | 未提供说明 |
| `size_t created_count() const { return m_created_count; }` | 无 | `size_t` | 未提供说明 |
| `size_t reuse_count() const { return m_reuse_count; }` | 无 | `size_t` | 未提供说明 |
| `size_t free_count() const { std::lock_guard<std::mutex> lock(m_mutex); size_t n = 0; for (auto& [k, list] : m_free) n += list.size(); return n; }` | ) const { std::lock_guard<std::mutex> lock(m_mutex); size_t n = 0; for (auto& [k, list] : m_free) n +: ) const { std::lock_guard<std::mutex> lock(m_mutex); size_t n = 0; for (auto& [k, list] : m_free) n + = list.size( | `size_t` | 未提供说明 |
| `for (auto& [k, list] : m_free) n += list.size()` | auto& [k, list] : m_free) n +: auto& [k, list] : m_free) n + = list.size( | `构造` | 未提供说明 |
| `private: static size_t align512(size_t bytes) { return (bytes + 511u) & ~size_t{511u}; }` | u: size_t bytes) { return (bytes + 511 | `private: static size_t` | 未提供说明 |
| `staging* create(size_t bytes) { D3D12_HEAP_PROPERTIES hp = {}; hp.Type = m_heap_type; hp.CreationNodeMask = 1; hp.VisibleNodeMask = 1; D3D12_RESOURCE_DESC desc = {}; desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; desc.Alignment = 0; desc.Width = bytes; desc.Height = 1; desc.DepthOrArraySize = 1; desc.MipLevels = 1; desc.Format = DXGI_FORMAT_UNKNOWN; desc.SampleDesc.Count = 1; desc.SampleDesc.Quality = 0; desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; desc.Flags = D3D12_RESOURCE_FLAG_NONE; D3D12_RESOURCE_STATES init_state = (m_heap_type == D3D12_HEAP_TYPE_UPLOAD) ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COPY_DEST; ComPtr<ID3D12Resource> res; HRESULT hr = m_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &desc, init_state, nullptr, IID_PPV_ARGS(&res)); if (FAILED(hr)) return nullptr; auto s = new staging; s->res = res; s->size = bytes; s->mapped = nullptr; D3D12_RANGE range = { 0, 0 }; if (m_heap_type == D3D12_HEAP_TYPE_READBACK) { range = { 0, bytes }; } if (FAILED(res->Map(0, &range, &s->mapped))) { delete s; return nullptr; } return s; }` | range: size_t bytes) { D3D12_HEAP_PROPERTIES hp = {}; hp.Type = m_heap_type; hp.CreationNodeMask = 1; hp.VisibleNodeMask = 1; D3D12_RESOURCE_DESC desc = {}; desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; desc.Alignment = 0; desc.Width = bytes; desc.Height = 1; desc.DepthOrArraySize = 1; desc.MipLevels = 1; desc.Format = DXGI_FORMAT_UNKNOWN; desc.SampleDesc.Count = 1; desc.SampleDesc.Quality = 0; desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; desc.Flags = D3D12_RESOURCE_FLAG_NONE; D3D12_RESOURCE_STATES init_state = (m_heap_type == D3D12_HEAP_TYPE_UPLOAD) ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COPY_DEST; ComPtr<ID3D12Resource> res; HRESULT hr = m_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &desc, init_state, nullptr, IID_PPV_ARGS(&res)); if (FAILED(hr)) return nullptr; auto s = new staging; s->res = res; s->size = bytes; s->mapped = nullptr; D3D12_RANGE range = { 0, 0 }; if (m_heap_type == D3D12_HEAP_TYPE_READBACK) { = { 0, bytes }; } if (FAILED(res->Map(0, &range, &s->mapped)) | `staging*` | 未提供说明 |
| `HRESULT hr = m_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &desc, init_state, nullptr, IID_PPV_ARGS(&res))` | hp: &, D3D12_HEAP_FLAG_NONE: D3D12_HEAP_FLAG_NONE, desc: &, init_state: init_state, nullptr: nullptr, IID_PPV_ARGS(&res): IID_PPV_ARGS(&res) | `HRESULT hr = m_device->` | 未提供说明 |
| `static void destroy(staging* s) { if (s && s->res) s->res->Unmap(0, nullptr); delete s; }` | nullptr: staging* s) { if (s && s->res) s->res->Unmap(0, | `void` | 未提供说明 |
| `if (s && s->res) s->res->Unmap(0, nullptr)` | nullptr: s && s->res) s->res->Unmap(0, | `构造` | 未提供说明 |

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
