# dx12_command_queue

> 模块文件：`include/rhi/directx12/dx12_command_queue.h`（声明） / 无独立 `.cpp`
> 职责：定义 dx12_submitter 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/directx12/dx12_command_queue.h` 的职责是：定义 dx12_submitter 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `dx12_submitter` | DX12 三硬件队列提交者（rhi::submitter 的 DX 硬实现） | 具体后端或调用方按接口使用 |

设计要点：

- `dx12_submitter`：DX12 三硬件队列提交者（rhi::submitter 的 DX 硬实现）

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/directx12/dx12_command_queue.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../command_queue.h` | 由源码声明引入 |
| `#include` | `dx12_context.h` | 由源码声明引入 |
| `#include` | `dx12_command.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `d3d12.h` | 由源码声明引入 |
| `#include` | `wrl/client.h` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `atomic` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class dx12_submitter`

DX12 三硬件队列提交者（rhi::submitter 的 DX 硬实现）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `fv` | `++` | `见定义` | 自持衔接 fence 当前值 |

## 4. API 参考

### `dx12_submitter`

继承关系：`public rhi::submitter`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~dx12_submitter() override` | 无 | `析构` | 未提供说明 |
| `ID3D12CommandQueue* copy_queue() const` | 无 | `ID3D12CommandQueue*` | 未提供说明 |
| `bool submit_recorder(command_recorder& , const std::string& , int ) override` | command_recorder&: command_recorder&, const std::string&: const std::string&, int: int | `bool` | 未提供说明 |
| `bool submit_transfer_compute_readback(ID3D12GraphicsCommandList* copy_upload_list, ID3D12GraphicsCommandList* compute_list, ID3D12GraphicsCommandList* copy_readback_list) { if (!m_context \|\| !m_fence) { print(MES::_err, "<DX12_CommandQueue> 衔接提交：上下文或 fence 无效"); return false; } if (!copy_upload_list && !compute_list && !copy_readback_list) { print(MES::_war, "<DX12_CommandQueue> 衔接提交：无任何命令列表"); return true; } UINT64 fv = 1; if (copy_upload_list) { ID3D12CommandList* lists[] = { copy_upload_list }; copy_queue()->ExecuteCommandLists(1, lists); copy_queue()->Signal(m_fence.Get(), fv); compute_queue()->Wait(m_fence.Get(), fv)` | copy_upload_list: ID3D12GraphicsCommandList*, compute_list: ID3D12GraphicsCommandList*, _err: ID3D12GraphicsCommandList* copy_readback_list) { if (!m_context \|\| !m_fence) { print(MES::, _war: "<DX12_CommandQueue> 衔接提交：上下文或 fence 无效"); return false; } if (!copy_upload_list && !compute_list && !copy_readback_list) { print(MES::, lists: "<DX12_CommandQueue> 衔接提交：无任何命令列表"); return true; } UINT64 fv = 1; if (copy_upload_list) { ID3D12CommandList* lists[] = { copy_upload_list }; copy_queue()->ExecuteCommandLists(1, lists); copy_queue()->Signal(m_fence.Get(), fv); compute_queue()->Wait(m_fence.Get(), fv | `bool` | 执行 上传(COPY) → 计算(COMPUTE) → 读回(COPY) 完整流水，带 fence 衔接： |
| `} if (compute_list) { ID3D12CommandList* lists[] = { compute_list }` | compute_list: compute_list | `}` | 未提供说明 |
| `; compute_queue()->ExecuteCommandLists(1, lists)` | lists: )->ExecuteCommandLists(1, | `;` | 未提供说明 |
| `compute_queue()->Signal(m_fence.Get(), fv); copy_queue()->Wait(m_fence.Get(), fv); ++fv; } if (copy_readback_list)` | copy_readback_list: )->Signal(m_fence.Get(), fv); copy_queue()->Wait(m_fence.Get(), fv); ++fv; } if ( | `构造` | 未提供说明 |
| `public: explicit dx12_submitter(dx12_context* context) : m_context(context) { m_device = context ? context->get_dx12_device() : nullptr; if (m_device) { HRESULT hr = m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)); if (FAILED(hr)) { print(MES::_err, "<DX12_CommandQueue> 创建衔接 fence 失败"); } } m_fence_event = CreateEvent(nullptr, FALSE, FALSE, nullptr); print(MES::_log, "<DX12_CommandQueue> 创建三硬件队列提交者 (DX12)"); }` | m_fence_event: dx12_context* context) : m_context(context) { m_device = context ? context->get_dx12_device() : nullptr; if (m_device) { HRESULT hr = m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)); if (FAILED(hr)) { print(MES::_err, "<DX12_CommandQueue> 创建衔接 fence 失败"); } } = CreateEvent(nullptr, FALSE, FALSE, nullptr); print(MES::_log, "<DX12_CommandQueue> 创建三硬件队列提交者 (DX12)" | `public: explicit` | 未提供说明 |
| `HRESULT hr = m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence))` | 0: 0, D3D12_FENCE_FLAG_NONE: D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence): IID_PPV_ARGS(&m_fence) | `HRESULT hr = m_device->` | 未提供说明 |
| `print(MES::_err, "<DX12_CommandQueue> 创建衔接 fence 失败")` | _err: MES::, "<DX12_CommandQueue> 创建衔接 fence 失败": "<DX12_CommandQueue> 创建衔接 fence 失败" | `构造` | 未提供说明 |
| `m_fence_event = CreateEvent(nullptr, FALSE, FALSE, nullptr)` | nullptr: nullptr, FALSE: FALSE, FALSE: FALSE, nullptr: nullptr | `m_fence_event =` | 未提供说明 |
| `print(MES::_log, "<DX12_CommandQueue> 创建三硬件队列提交者 (DX12)")` | _log: MES::, "<DX12_CommandQueue> 创建三硬件队列提交者 (DX12)": "<DX12_CommandQueue> 创建三硬件队列提交者 (DX12)" | `构造` | 未提供说明 |
| `CloseHandle(m_fence_event)` | m_fence_event: m_fence_event | `构造` | 未提供说明 |
| `print(MES::_log, "<DX12_CommandQueue> 销毁三硬件队列提交者 (DX12)")` | _log: MES::, "<DX12_CommandQueue> 销毁三硬件队列提交者 (DX12)": "<DX12_CommandQueue> 销毁三硬件队列提交者 (DX12)" | `构造` | 未提供说明 |
| `ID3D12CommandQueue* direct_queue() const { return m_context ? m_context->get_command_queue() : nullptr; }` | ) const { return m_context ? m_context->get_command_queue(: ) const { return m_context ? m_context->get_command_queue( | `ID3D12CommandQueue*` | ===== 三队列访问 ===== |
| `ID3D12CommandQueue* compute_queue() const { return m_context ? m_context->get_compute_command_queue() : nullptr; }` | ) const { return m_context ? m_context->get_compute_command_queue(: ) const { return m_context ? m_context->get_compute_command_queue( | `ID3D12CommandQueue*` | 未提供说明 |
| `ID3D12CommandQueue* copy_queue() const { return m_context ? m_context->get_copy_command_queue() : nullptr; }` | ) const { return m_context ? m_context->get_copy_command_queue(: ) const { return m_context ? m_context->get_copy_command_queue( | `ID3D12CommandQueue*` | 未提供说明 |
| `bool submit(command_batch ) override { total_submitted_++; return true; }` | command_batch: command_batch | `bool` | ===== submitter 接口实现（DX 语义合理默认） ===== submit：DX 硬件队列无"登记后取回执行"语义，命令列表须预先录制并单独 ExecuteCommandLists |
| `std::optional<command_batch> try_dequeue() override { return std::nullopt; }` | 无 | `std::optional<command_batch>` | 未提供说明 |
| `std::optional<command_batch> wait_dequeue(std::chrono::milliseconds) override { return std::nullopt; }` | milliseconds: std::chrono:: | `std::optional<command_batch>` | 未提供说明 |
| `void clear() override {}` | 无 | `void` | 未提供说明 |
| `size_t get_pending_count() const override { return 0; }` | 无 | `size_t` | 未提供说明 |
| `queue_statistics get_statistics() const override { return { 0, total_submitted_.load(), 0, 0 }; }` | ) const override { return { 0, total_submitted_.load(: ) const override { return { 0, total_submitted_.load( | `queue_statistics` | 未提供说明 |
| `void wait_all() override { if (m_context) m_context->wait_for_gpu(); }` | ) override { if (m_context) m_context->wait_for_gpu(: ) override { if (m_context) m_context->wait_for_gpu( | `void` | 未提供说明 |
| `if (m_context) m_context->wait_for_gpu()` | m_context) m_context->wait_for_gpu(: m_context) m_context->wait_for_gpu( | `构造` | 未提供说明 |
| `void set_batch_submit_callback(std::function<void()> ) override { }` | std::function<void()>: std::function<void()> | `void` | 未提供说明 |
| `bool submit_transfer_compute_readback(ID3D12GraphicsCommandList* copy_upload_list, ID3D12GraphicsCommandList* compute_list, ID3D12GraphicsCommandList* copy_readback_list) { if (!m_context \|\| !m_fence) { print(MES::_err, "<DX12_CommandQueue> 衔接提交：上下文或 fence 无效"); return false; } if (!copy_upload_list && !compute_list && !copy_readback_list) { print(MES::_war, "<DX12_CommandQueue> 衔接提交：无任何命令列表"); return true; } UINT64 fv = 1; if (copy_upload_list) { ID3D12CommandList* lists[] = { copy_upload_list }; copy_queue()->ExecuteCommandLists(1, lists); copy_queue()->Signal(m_fence.Get(), fv); compute_queue()->Wait(m_fence.Get(), fv); ++fv; } if (compute_list) { ID3D12CommandList* lists[] = { compute_list }; compute_queue()->ExecuteCommandLists(1, lists); compute_queue()->Signal(m_fence.Get(), fv); copy_queue()->Wait(m_fence.Get(), fv); ++fv; } if (copy_readback_list) { ID3D12CommandList* lists[] = { copy_readback_list }; copy_queue()->ExecuteCommandLists(1, lists); copy_queue()->Signal(m_fence.Get(), fv); ++fv; } ResetEvent(m_fence_event); const UINT64 final_value = fv - 1; HRESULT hr = m_fence->SetEventOnCompletion(final_value, m_fence_event); if (FAILED(hr)) { print(MES::_err, "<DX12_CommandQueue> 衔接提交：SetEventOnCompletion失败"); return false; } DWORD ret = WaitForSingleObject(m_fence_event, 10000); if (ret != WAIT_OBJECT_0) { print(MES::_err, "<DX12_CommandQueue> 衔接提交：CPU 等待 fence 超时"); return false; } return true; }` | copy_upload_list: ID3D12GraphicsCommandList*, compute_list: ID3D12GraphicsCommandList*, _err: ID3D12GraphicsCommandList* copy_readback_list) { if (!m_context \|\| !m_fence) { print(MES::, _war: "<DX12_CommandQueue> 衔接提交：上下文或 fence 无效"); return false; } if (!copy_upload_list && !compute_list && !copy_readback_list) { print(MES::, "<DX12_CommandQueue> 衔接提交：无任何命令列表"); return true; } UINT64 fv = 1; if (copy_upload_list) { ID3D12CommandList* lists[] = { copy_upload_list }; copy_queue()->ExecuteCommandLists(1, lists); copy_queue()->Signal(m_fence.Get(), fv); compute_queue()->Wait(m_fence.Get(), fv); ++fv; } if (compute_list) { ID3D12CommandList* lists[] = { compute_list }; compute_queue()->ExecuteCommandLists(1, lists); compute_queue()->Signal(m_fence.Get(), fv); copy_queue()->Wait(m_fence.Get(), fv); ++fv; } if (copy_readback_list) { ID3D12CommandList* lists[] = { copy_readback_list }; copy_queue()->ExecuteCommandLists(1, lists); copy_queue()->Signal(m_fence.Get(), fv); ++fv; } ResetEvent(m_fence_event); const UINT64 final_value = fv - 1; HRESULT hr = m_fence->SetEventOnCompletion(final_value, m_fence_event); if (FAILED(hr)) { print(MES::_err, "<DX12_CommandQueue> 衔接提交：SetEventOnCompletion失败"); return false; } DWORD ret = WaitForSingleObject(m_fence_event, 10000); if (ret !: "<DX12_CommandQueue> 衔接提交：无任何命令列表"); return true; } UINT64 fv = 1; if (copy_upload_list) { ID3D12CommandList* lists[] = { copy_upload_list }; copy_queue()->ExecuteCommandLists(1, lists); copy_queue()->Signal(m_fence.Get(), fv); compute_queue()->Wait(m_fence.Get(), fv); ++fv; } if (compute_list) { ID3D12CommandList* lists[] = { compute_list }; compute_queue()->ExecuteCommandLists(1, lists); compute_queue()->Signal(m_fence.Get(), fv); copy_queue()->Wait(m_fence.Get(), fv); ++fv; } if (copy_readback_list) { ID3D12CommandList* lists[] = { copy_readback_list }; copy_queue()->ExecuteCommandLists(1, lists); copy_queue()->Signal(m_fence.Get(), fv); ++fv; } ResetEvent(m_fence_event); const UINT64 final_value = fv - 1; HRESULT hr = m_fence->SetEventOnCompletion(final_value, m_fence_event); if (FAILED(hr)) { print(MES::_err, "<DX12_CommandQueue> 衔接提交：SetEventOnCompletion失败"); return false; } DWORD ret = WaitForSingleObject(m_fence_event, 10000); if (ret ! = WAIT_OBJECT_0) { print(MES::_err, "<DX12_CommandQueue> 衔接提交：CPU 等待 fence 超时" | `bool` | 执行 上传(COPY) → 计算(COMPUTE) → 读回(COPY) 完整流水，带 fence 衔接： |
| `print(MES::_err, "<DX12_CommandQueue> 衔接提交：上下文或 fence 无效")` | _err: MES::, "<DX12_CommandQueue> 衔接提交：上下文或 fence 无效": "<DX12_CommandQueue> 衔接提交：上下文或 fence 无效" | `构造` | 执行 上传(COPY) → 计算(COMPUTE) → 读回(COPY) 完整流水，带 fence 衔接： |
| `print(MES::_war, "<DX12_CommandQueue> 衔接提交：无任何命令列表")` | _war: MES::, "<DX12_CommandQueue> 衔接提交：无任何命令列表": "<DX12_CommandQueue> 衔接提交：无任何命令列表" | `构造` | 执行 上传(COPY) → 计算(COMPUTE) → 读回(COPY) 完整流水，带 fence 衔接： |
| `copy_queue()->ExecuteCommandLists(1, lists)` | lists: )->ExecuteCommandLists(1, | `构造` | 执行 上传(COPY) → 计算(COMPUTE) → 读回(COPY) 完整流水，带 fence 衔接： |
| `copy_queue()->Signal(m_fence.Get(), fv)` | fv: )->Signal(m_fence.Get(), | `构造` | 执行 上传(COPY) → 计算(COMPUTE) → 读回(COPY) 完整流水，带 fence 衔接： |
| `compute_queue()->Wait(m_fence.Get(), fv)` | fv: )->Wait(m_fence.Get(), | `构造` | 执行 上传(COPY) → 计算(COMPUTE) → 读回(COPY) 完整流水，带 fence 衔接： |
| `compute_queue()->Signal(m_fence.Get(), fv)` | fv: )->Signal(m_fence.Get(), | `构造` | 执行 上传(COPY) → 计算(COMPUTE) → 读回(COPY) 完整流水，带 fence 衔接： |
| `copy_queue()->Wait(m_fence.Get(), fv)` | fv: )->Wait(m_fence.Get(), | `构造` | 执行 上传(COPY) → 计算(COMPUTE) → 读回(COPY) 完整流水，带 fence 衔接： |
| `ResetEvent(m_fence_event)` | m_fence_event: m_fence_event | `构造` | 执行 上传(COPY) → 计算(COMPUTE) → 读回(COPY) 完整流水，带 fence 衔接： |
| `HRESULT hr = m_fence->SetEventOnCompletion(final_value, m_fence_event)` | final_value: final_value, m_fence_event: m_fence_event | `HRESULT hr = m_fence->` | 执行 上传(COPY) → 计算(COMPUTE) → 读回(COPY) 完整流水，带 fence 衔接： |
| `print(MES::_err, "<DX12_CommandQueue> 衔接提交：SetEventOnCompletion失败")` | _err: MES::, "<DX12_CommandQueue> 衔接提交：SetEventOnCompletion失败": "<DX12_CommandQueue> 衔接提交：SetEventOnCompletion失败" | `构造` | 执行 上传(COPY) → 计算(COMPUTE) → 读回(COPY) 完整流水，带 fence 衔接： |
| `DWORD ret = WaitForSingleObject(m_fence_event, 10000)` | m_fence_event: m_fence_event, 10000: 10000 | `DWORD ret =` | 执行 上传(COPY) → 计算(COMPUTE) → 读回(COPY) 完整流水，带 fence 衔接： |
| `print(MES::_err, "<DX12_CommandQueue> 衔接提交：CPU 等待 fence 超时")` | _err: MES::, "<DX12_CommandQueue> 衔接提交：CPU 等待 fence 超时": "<DX12_CommandQueue> 衔接提交：CPU 等待 fence 超时" | `构造` | 执行 上传(COPY) → 计算(COMPUTE) → 读回(COPY) 完整流水，带 fence 衔接： |
| `bool execute_and_wait(command_queue_type type, ID3D12GraphicsCommandList* list) { ID3D12CommandQueue* queue = (type == command_queue_type::compute) ? compute_queue() : (type == command_queue_type::copy) ? copy_queue() : direct_queue(); if (!queue \|\| !list) return false; ID3D12CommandList* lists[] = { list }; queue->ExecuteCommandLists(1, lists); if (type == command_queue_type::compute) return m_context->wait_for_compute_gpu(5000); if (type == command_queue_type::copy) return m_context->wait_for_copy_gpu(5000); return m_context->wait_for_gpu(5000); }` | type: command_queue_type, ID3D12GraphicsCommandList* list) { ID3D12CommandQueue* queue = (type == command_queue_type::compute) ? compute_queue() : (type == command_queue_type::copy) ? copy_queue() : direct_queue(); if (!queue \|\| !list) return false; ID3D12CommandList* lists[] = { list }; queue->ExecuteCommandLists(1, lists); if (type == command_queue_type::compute) return m_context->wait_for_compute_gpu(5000); if (type =: ID3D12GraphicsCommandList* list) { ID3D12CommandQueue* queue = (type == command_queue_type::compute) ? compute_queue() : (type == command_queue_type::copy) ? copy_queue() : direct_queue(); if (!queue \|\| !list) return false; ID3D12CommandList* lists[] = { list }; queue->ExecuteCommandLists(1, lists); if (type == command_queue_type::compute) return m_context->wait_for_compute_gpu(5000); if (type = = command_queue_type::copy) return m_context->wait_for_copy_gpu(5000); return m_context->wait_for_gpu(5000 | `bool` | 在指定硬件队列上提交单条命令列表并等到其完成 |
| `ID3D12CommandQueue* queue = (type == command_queue_type::compute) ? compute_queue() : (type == command_queue_type::copy) ? copy_queue() : direct_queue()` | ) : (type =: ) : (type = = command_queue_type::copy) ? copy_queue() : direct_queue( | `ID3D12CommandQueue* queue = (type == command_queue_type::compute) ?` | 在指定硬件队列上提交单条命令列表并等到其完成 |
| `queue->ExecuteCommandLists(1, lists)` | 1: 1, lists: lists | `queue->` | 在指定硬件队列上提交单条命令列表并等到其完成 |
| `if (type == command_queue_type::compute) return m_context->wait_for_compute_gpu(5000)` | type =: type = = command_queue_type::compute) return m_context->wait_for_compute_gpu(5000 | `构造` | 在指定硬件队列上提交单条命令列表并等到其完成 |
| `return m_context->wait_for_gpu(5000)` | 5000: 5000 | `return m_context->` | 在指定硬件队列上提交单条命令列表并等到其完成 |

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

