# dx12_command_queue

> 模块文件：`include/rhi/directx12/dx12_command_queue.h`（声明） / 无独立 `.cpp`
> 职责：定义 dx12_submitter 等接口。
> 交叉链接：[rhi 分支总览](../README.md)
> 修订：2026-11-15（T1：dx12_submitter 由桩修成真实实现；command_type 对照表见
> `include/rhi/directx12/README.md` §13，为 vk 侧 T5 的基准口径）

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
| `dx12_submitter` | DX12 三硬件队列提交者（rhi::submitter 的 DX 硬实现）：真提交、真翻译、真出队 | 由 `rhi::command_queue` 门面按后端注入持有 |
| `dx12_command_queue`（别名） | `using dx12_command_queue = command_queue;` 便捷别名 | 指向 `rhi::command_queue` 抽象门面 |

设计要点：

- `dx12_submitter` 封装 DIRECT/COMPUTE/COPY 三条硬件队列 + 自持衔接 fence
- `submit()` 把批次真翻译为 `ID3D12GraphicsCommandList` 并在路由到的硬件队列上执行
- `pending` 语义为「在飞登记」（已提交、待 fence 确认/待取回归档），与 gl 的「待执行 CPU 工作」不同
- 全部 Signal 在单一临界区内「分配值 + 发射」串行，保证 fence 值序 == 发射序

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/directx12/dx12_command_queue.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../command_queue.h` | submitter 基类、command_batch/command_recorder/command_type |
| `#include` | `dx12_context.h` | 三硬件队列、设备、fence 等待原语 |
| `#include` | `dx12_command.h` | `dx12_command_buffer` / `dx12_command_pool`（录制载体与分配器池） |
| `#include` | `../../message/print.hpp` | 日志 |
| `#include` | `rhi/debug/rhi_debug_config.h` | 宏层（永远编译）：R3 起本头**直接无条件**包含，供 `RHI_TRACE` 使用；关闭态不拉 `print.hpp` |
| `#include` | `d3d12.h`、`wrl/client.h` | D3D12 接口与 ComPtr |
| `#include` | `memory`、`atomic`、`algorithm`、`array`、`condition_variable`、`deque`、`functional`、`mutex`、`string` | 在飞登记队列、翻译统计、同步 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `dswy_rhi` 决定。

## 3. 类型定义

### `class dx12_submitter`

DX12 三硬件队列提交者（rhi::submitter 的 DX 硬实现）

主要字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `m_context` | `dx12_context*` | 构造参数 | 绑定的上下文（提供三硬件队列与设备） |
| `m_fence` / `m_fence_event` | `ComPtr<ID3D12Fence>` / `HANDLE` | 构造时创建 | 自持衔接 fence（submit 完成确认 + 跨队列衔接），与 context 的三队列 fence 独立 |
| `m_pending` | `std::deque<in_flight>` | 空 | 在飞批次登记（batch + fence 值 + 目标队列 + 命令缓冲） |
| `m_zombies` | `std::deque<in_flight>` | 空 | 已丢弃但 GPU 仍在使用的登记（分配器延迟回池） |
| `m_max_pending` | `size_t` | `k_default_max_pending`（64） | 在飞容量（构造参数可调） |
| `m_translated` / `m_skipped` | `std::array<uint64_t,15>` | 0 | 按 `command_type` 统计真翻译/跳过次数 |
| `m_submit_to` | `std::array<uint64_t,3>` | 0 | 提交到 graphics/compute/copy 三队列的批次数 |
| `m_default_queue` | `command_queue_type` | `graphics` | 无 draw/dispatch 批次的默认目标队列 |
| `m_gfx_pipeline`/`m_cmp_pipeline` 等 | 裸指针 | `nullptr` | draw/dispatch 翻译前预绑定的管线状态 |
| `m_pools` | `std::array<unique_ptr<dx12_command_pool>,3>` | 惰性创建 | 每队列类型一个命令池（分配器复用） |
| `m_fence_value` / `m_signaled_value` | `UINT64`（`m_signal_mutex` 保护） | 0 | fence 值分配计数 / 已成功 Signal 的最大值 |

内部结构 `in_flight`：`{ command_batch batch; UINT64 fence_value; command_queue_type queue; unique_ptr<command_buffer> cmd; }`。

常量：`k_command_type_count = 15`（`rhi::command_type` 枚举项数）、`k_default_max_pending = 64`。

## 4. API 参考

### `dx12_submitter`

继承关系：`public rhi::submitter`

构造与析构：

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `explicit dx12_submitter(dx12_context* context, size_t max_pending = 64)` | context: `dx12_context*`；max_pending: `size_t` | 构造 | 取设备、创建自持衔接 fence 与事件；`context` 为空时仅登记，后续 `submit` 返回 false |
| `~dx12_submitter()` | 无 | 析构 | 有界等待（10s）自持 fence 消化全部已 Signal 值后，释放登记的命令缓冲并关闭事件 |

三队列访问：

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `direct_queue()` / `compute_queue()` / `copy_queue()` | 无 | `ID3D12CommandQueue*` | 三条硬件队列；上下文为空返回 `nullptr` |

队列路由与状态预绑定（T1 新增，非 submitter 纯虚面）：

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `set_default_queue(command_queue_type)` | type | `void` | 无 draw/dispatch 批次的目标队列（默认 `graphics`，可切 `copy`） |
| `default_queue()` | 无 | `command_queue_type` | 读取默认目标队列 |
| `bind_graphics_state_for_translation(dx12_graphics_pipeline*, dx12_pipeline_layout*)` | 管线/布局裸指针（可传 `nullptr` 解绑） | `void` | draw/draw_indexed 翻译前预绑定 PSO+根签名+拓扑 |
| `bind_compute_state_for_translation(dx12_compute_pipeline*, dx12_pipeline_layout*)` | 同上 | `void` | dispatch 翻译前预绑定计算 PSO+根签名 |

submitter 接口实现（T1 真实实现）：

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bool submit(command_batch batch)` | batch | `bool` | 真提交：录制（含 custom 立即执行）→ 路由队列 `ExecuteCommandLists` → `Signal` → 登记在飞。上下文/设备/fence 缺失、在飞容量满、录制失败均返回 `false` |
| `bool submit_recorder(command_recorder&, const std::string& label = "", int priority = 0)` | 录制器/标签/优先级 | `bool` | 提取命令后走 `submit()` 真翻译路径（旧桩恒 `false` 已移除） |
| `std::optional<command_batch> try_dequeue()` | 无 | `optional<command_batch>` | 取第一个 fence 已确认完成的在飞批次并归档（`total_executed++`）；空或未完成 → `nullopt`（旧桩恒空已移除） |
| `std::optional<command_batch> wait_dequeue(std::chrono::milliseconds timeout = 100ms)` | 超时 | `optional<command_batch>` | 阻塞等已完成批次；2ms 切片轮询 fence，`submit` 会立即唤醒；超时 → `nullopt` |
| `void clear()` | 无 | `void` | 丢弃登记；未完成批次转 zombie（分配器延迟回池），已完成的直接释放 |
| `size_t get_pending_count() const` | 无 | `size_t` | 在飞登记数（已提交未取回） |
| `queue_statistics get_statistics() const` | 无 | `queue_statistics` | `{在飞登记, total_submitted, total_executed, next_batch_id}` |
| `void wait_all()` | 无 | `void` | 等自持 fence 全部已 Signal 值完成（GPU）+ 回收 zombie；**不消费 pending 登记** |
| `void set_batch_submit_callback(std::function<void()>)` | 回调 | `void` | 每成功提交一批在锁外调用一次（旧桩忽略） |

观测面（T1 新增，测试/诊断用）：

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `translated_count(command_type)` | 命令类型 | `uint64_t` | 该类型被真翻译为 DX12 命令（或 custom 回调被调用）的次数 |
| `skipped_count(command_type)` | 命令类型 | `uint64_t` | 因「快照无载荷」或「未绑定管线状态」被跳过的次数 |
| `submit_count_to(command_queue_type)` | 队列类型 | `uint64_t` | 提交到 DIRECT/COMPUTE/COPY 的批次数 |
| `last_signal_value()` | 无 | `UINT64` | 自持 fence 最近一次已 Signal 的值（0 = 尚无） |
| `completed_fence_value()` | 无 | `UINT64` | 自持 fence 当前完成值（≥ `last_signal_value()` 即 GPU 已消化全部已提交批次） |

跨队列与单队列提交（原有能力，T1 起与 `submit()` 共用同一单调 fence 计数器）：

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bool submit_transfer_compute_readback(ID3D12GraphicsCommandList* copy_upload_list, ID3D12GraphicsCommandList* compute_list, ID3D12GraphicsCommandList* copy_readback_list)` | 三阶段命令列表（均可空） | `bool` | 上传(COPY)→计算(COMPUTE)→读回(COPY) 流水：COPY signal → COMPUTE wait → 计算 signal → COPY wait → CPU 等待完成 |
| `bool execute_and_wait(command_queue_type type, ID3D12GraphicsCommandList* list)` | 队列类型/命令列表 | `bool` | 单队列提交单条命令列表并按对应队列 fence 等待 |

## 5. 行为详解

该模块没有独立实现文件。内联方法的行为以头文件定义为准。

### 5.1 submit 流程（五步）

1. **短锁校验与路由**：上下文/设备/自持 fence 任一缺失 → 打印 `_err` 并返回 `false`；在飞登记数 + 录制中占位数 ≥ 容量 → 打印 `_war` 并返回 `false`；按批内容路由目标队列并分配 `batch_id`/`submit_time`。
2. **录制（真翻译）**：从对应类型的 `dx12_command_pool` 取命令缓冲，`begin()` → 按需预绑定管线状态 → 逐条 `translate_command` → `end()`。`custom` 回调在此**立即执行**（与 GL 相同语义，且不持锁，允许重入 `submit`）。
3. **执行**：目标硬件队列 `ExecuteCommandLists`（D3D12 队列对象线程安全）。
4. **Signal**：`m_signal_mutex` 内「分配值 + `queue->Signal`」串行 ⇒ 值序 == 发射序；失败则把命令缓冲转入 zombie 并返回 `false`。
5. **登记**：批次连同 fence 值进入 `m_pending`（在飞），`total_submitted++`、对应队列计数 `++`，唤醒等待者，锁外触发批次提交回调。

### 5.2 command_type 翻译口径

- 可执行集合与 GL 侧 `command_executor::execute_command` 完全一致（5 项）：
  `draw`→`DrawInstanced`、`draw_indexed`→`DrawIndexedInstanced`、`dispatch`→`Dispatch`、
  `resource_barrier`→`ResourceBarrier(0, nullptr)`、`custom`→立即调用回调。
- 其余 10 项（bind_pipeline/bind_vertex_buffer/bind_index_buffer/set_viewport/set_scissor/
  push_constants/copy_buffer/clear_color/begin_render_pass/end_render_pass）
  `recorded_command` 快照无载荷且 `command_recorder` 无生产入口，GL 侧同样不执行：
  DX12 侧计入 `skipped` 并**每类型告警一次**。
- `draw`/`draw_indexed`/`dispatch` 另有前置条件：须经 `bind_*_state_for_translation`
  预绑定 PSO；未绑定则跳过并计 `skipped`（无 PSO 的 Draw/Dispatch 是 D3D12 非法调用）。
- 逐项对照表：`include/rhi/directx12/README.md` §13.3（T5 vk 侧基准口径）。

### 5.3 三队列路由

| 批内容 | 目标队列 | 列表类型 |
|---|---|---|
| 含 draw/draw_indexed | DIRECT（graphics） | `D3D12_COMMAND_LIST_TYPE_DIRECT` |
| 否则含 dispatch | COMPUTE | `D3D12_COMMAND_LIST_TYPE_COMPUTE` |
| 否则（barrier/custom/空批） | `m_default_queue`（默认 DIRECT，可设 COPY） | 对应类型 |

COPY 列表只承载 0 条 `ResourceBarrier`（合法；COPY 列表禁止 TRANSITION 的坑不触及）。

### 5.4 出队与等待语义（与 gl_submitter 的差异）

| 项目 | gl_submitter | dx12_submitter |
|---|---|---|
| 批次何时执行 | 消费者 `try_dequeue`/`command_executor` 取出后执行 | `submit()` 时已上 GPU |
| `pending` 含义 | 待执行 CPU 工作 | 在飞登记（已提交、待 fence 确认/待取回归档） |
| `try_dequeue` | 取全序最小待执行批 | 取第一个 **fence 已确认完成**的批次（未完成 → `nullopt`） |
| `wait_all` 后置条件 | 队列被消费者排空 | GPU 全部完成；**登记仍在**，由 dequeue/clear 归档 |
| 优先级 | (priority, batch_id) 全序重排 | 按提交序登记（硬件队列 FIFO），`priority` 字段记录但不重排 |

`wait_dequeue` 以 2ms 切片轮询 fence（GPU 完成不会产生 cv 通知）；`submit` 会 `notify_all` 立即唤醒。

### 5.5 fence 单调性与跨队列安全

`signal_on()` 在 `m_signal_mutex` 内完成「值分配 + `Signal`」，因此：

- 所有队列对同一自持 fence 的 Signal 按值序发射 ⇒ `completed ≥ v` 蕴含所有 ≤v 的 Signal 已发射；
- 跨队列 `Wait(v)`（`submit_transfer_compute_readback` 的衔接）不会被其它队列的更高值 Signal 提前满足；
- `submit()` 与 `submit_transfer_compute_readback()` 共用同一计数器，可安全混用。

### 5.6 资源与生命周期

- 命令分配器随 `in_flight::cmd` 存活：批次只有在 fence 确认完成后才从 `m_pending` 释放（分配器回池可复用）；
  `clear()` 丢弃的未完成批次进入 `m_zombies`，由后续 `reap`（dequeue/submit/wait_all）或析构统一回收。
- 析构先有界等待自持 fence（10s），再释放全部登记，避免分配器在 GPU 使用中被复用。

### 5.7 边界与并发约定

| 项目 | 约定 |
|---|---|
| 线程 | `submit`/出队/统计读取线程安全（`m_mutex`）；fence 值与 Signal 由 `m_signal_mutex` 串行；录制与 GPU 调用不持 `m_mutex` |
| 回调 | `custom` 回调与批次提交回调均在不持 `m_mutex` 时调用，可重入 `submit` |
| 资源 | `m_context` 生命周期须覆盖 submitter；预绑定管线状态为裸指针，调用方保证其存活 |
| 失败 | 上下文/设备/fence 缺失、容量满、录制失败、Signal 失败均返回 `false` 并经 `RHI_TRACE(info, ...)` 记录（关闭态不产生任何字符串，见 §热路径日志） |

## 6. 常见问题

**为什么 `wait_all()` 之后 `get_pending_count()` 可能不为 0？**
DX 侧批次在 `submit()` 时已执行，`wait_all()` 只保证 GPU 完成；在飞登记需由
`try_dequeue`/`wait_dequeue`/`clear` 归档。排空后 `get_pending_count()` 为 0。

**为什么 draw/dispatch 有时会被跳过？**
`recorded_command` 快照不含 PSO/顶点缓冲/描述符；无 PSO 的 Draw/Dispatch 是 D3D12 非法调用。
调用方须先 `bind_graphics_state_for_translation` / `bind_compute_state_for_translation`，
否则计入 `skipped` 并告警（每类型一次）。

**为什么 `submit()` 会返回 false？**
三类真失败路径：上下文/设备/fence 缺失、在飞容量满（默认 64，构造参数可调）、
录制或 Signal 失败。旧桩「只计数恒真」的行为已移除。

**头文件中的默认参数是否可以省略？**
签名中带有默认值的参数可以省略，省略后的行为等同于在调用处显式传入该默认值。

## 待确认清单

- `draw`/`dispatch` 的状态预绑定是 DX12 侧新增的附加接口（不在 `rhi::submitter` 抽象面内）；
  vk 侧（T5）是否提供等价入口，需按 `include/rhi/directx12/README.md` §13.3 对照表一并裁决。
- 在飞登记容量（默认 64）与「消费方需主动归档」的约定，若后续接入生产路径需复评。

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
