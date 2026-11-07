# buffer_pool

> 模块文件：`include/rhi/buffer_pool.h`（声明） / 无独立 `.cpp`
> 职责：定义 buffer_pool 等接口。
> 交叉链接：[rhi 分支总览](README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/buffer_pool.h` 的职责是：定义 buffer_pool 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `buffer_pool` | 显存缓冲池抽象接口 | 具体后端或调用方按接口使用 |

设计要点：

- `buffer_pool`：显存缓冲池抽象接口

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/buffer_pool.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `cstdint` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `AI/network/gpu/gpu_backend.h` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class buffer_pool`

显存缓冲池抽象接口

无公开字段。

## 4. API 参考

### `buffer_pool`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual AI::network::gpu::gpu_tensor acquire(size_t size_bytes) = 0` | size_bytes: size_t | `AI::network::gpu::gpu_tensor` | 获取一块至少 size_bytes 字节的 GPU 缓冲 优先命中对应分桶的空闲表 |
| `virtual void release(AI::network::gpu::gpu_tensor buf) = 0` | buf: AI::network::gpu::gpu_tensor | `void` | 显式归还缓冲到池：进入 pending 延迟退役队列并标记当前提交序号 注：通过 gpu_tensor 析构（shared_ptr 最后引用释放）也会触发同样的归还路径 |
| `virtual size_t retire_until(uint64_t submit_seq) = 0` | submit_seq: uint64_t | `size_t` | 确认 submit_seq 及以前标记的提交均已由 GPU 完成 实现应把对应 pending 缓冲退回空闲表供 acquire 复用。T5：多帧在飞时调用方须以 `retire_watermark()` 封顶本参数，否则可能放行仍被活动帧句柄引用的缓冲（buffer_pool.h:52-53） |
| `virtual uint64_t current_submit_seq() const = 0` | 无 | `uint64_t` | 当前提交序号（每次 GPU 提交完成后由 advance_submit_seq 递增） |
| `void advance_submit_seq()` | 无 | `void` | 推进提交序号：在每次 dispatch submit 完成后调用 |
| `uint64_t epoch_begin()` | 无 | `uint64_t` | T5 帧入口：登记「本帧开始时的提交序号 `start_seq`」并返回 token，登记后在途帧水位 = min(活动帧 `start_seq`)（buffer_pool.h:81） |
| `void epoch_end(uint64_t token)` | token: uint64_t | `void` | T5 帧出口：按 token 撤销活动 epoch 并重算水位（重复/未知 token 静默忽略；无活动帧时水位回到 `UINT64_MAX`）（buffer_pool.h:98） |
| `uint64_t retire_watermark() const` | 无 | `uint64_t` | T5 有效退役水位 = min(当前提交序号, 在途帧水位)；retire 调用方一律先取本值再 `retire_until(...)`（buffer_pool.h:116） |
| `size_t active_epoch_count() const` | 无 | `size_t` | 活动帧数（观测/测试用）（buffer_pool.h:123） |
| `uint64_t generation() const` | 无 | `uint64_t` | 实现每次【物理驱逐】（delete 空闲缓冲——LRU 超预算 / 空闲总数超限 / OOM 跨桶救援） 递增 m_generation_ |
| `public: virtual ~buffer_pool() = default` | 无 | `public: virtual ~` | 未提供说明 |
| `virtual std::string stats_summary() { return {}; }` | 无 | `std::string` | 缓冲池健康统计摘要（供训练每 epoch 健康输出融合 |

## 5. 行为详解

该模块没有独立实现文件。内联方法的行为以头文件定义为准，后端行为由各后端实现决定。

边界与并发约定：

| 项目 | 约定 |
|---|---|
| 线程 | 源码未声明跨线程安全；调用方按模块自己的生命周期使用 |
| 资源 | 指针或句柄的生命周期由创建方管理 |

### 在途帧 epoch（T5：按在途帧回收的退役水位）

**问题**：池按**全局** `submit_seq` 退役——`retire_all` / `retire_batch` 拿到的是全局当前序号，GPU 全量同步只证明「提交完成」，不证明「没有活着的帧还持有句柄」；多帧在飞时会放行仍被他帧 router/句柄引用的缓冲（`buffer_pool.h:65-67`）。

**口径**（`buffer_pool.h:64-80`）：帧入口 `epoch_begin()` 登记「本帧开始时的提交序号 `start_seq`」并返回 token，帧出口 `epoch_end(token)` 撤销；任何 pending 缓冲的 stamp `s` 都在它被 `release` 的那一刻打上当前全局序号，放行条件 = `s < min(活动帧 start_seq)`：

- **持有性**：帧 F 活跃于 stamp 时刻 ⇒ `F.start_seq ≤ s` ⇒ 水位 > s 时 F 必已结束（且帧出口在结束前已 drop 全部句柄），活动帧（start > s）在 stamp 后才启动、不可能持有该缓冲 ⇒ 无 use-after-recycle；
- **GPU 完成**：能推进到「水位 > s」意味着所有 `start ≤ s` 的帧都已结束，而每帧出口都有 `end_batch_submit` / wait（Signal+Wait）全量同步 ⇒ 其 GPU 工作完成。

**无活动帧时的水位行为**：`m_epoch_watermark` 初值即 `UINT64_MAX`（`buffer_pool.h:159`）。V1 / 训练单帧路径从不调 `epoch_begin` ⇒ 水位恒 `UINT64_MAX` ⇒ `retire_watermark() = min(UINT64_MAX, seq) = seq` ⇒ 与旧「按全局 `current_submit_seq()` 退役」的口径**逐字等价**（C1「V1/训练行为不变」）。与 `generation()` 的区分：`generation()` 是**物理驱逐**纪元（描述符缓存假命中防线），本水位是**在途帧**回收放行防线，两者互不替代（`buffer_pool.h:79-80`）。

**调用方 `compute_context_vram` 的三个退役入口**（`src/AI/neural_network/compute/compute_context_vram.cpp`）一律先取 `retire_watermark()` 封顶：

| 入口 | 位置 | 用法 |
|---|---|---|
| `retire_all`（单算子 `submit_and_wait` 后全量退役） | compute_context_vram.cpp:115 | `pool->retire_until(pool->retire_watermark())` |
| `retire_batch`（批尾退役 `seq-1` 及以前，返回退役数） | compute_context_vram.cpp:116-120 | `cap = retire_watermark()`；`cap > 0` 时 `retire_until(cap - 1)` |
| `create_gpu_buffer` 的池 `acquire` 前 | compute_context_vram.cpp:147-151 | 同上：`cap = retire_watermark()`；`cap > 0` 时 `retire_until(cap - 1)` |

配套：提交序号推进联动在 compute_context_vram.cpp:111（`advance_submit_seq`）；帧侧登记/撤销由 V2 帧执行器负责——`parallel_inference_engine.cpp:643`（帧作用域内 `epoch_begin()`）、`parallel_inference_engine.cpp:155`（帧作用域析构时 `epoch_end()`）；teardown 的 `release_buffer_pool` 用 `retire_until(~uint64_t{0})` 全量放行、不经水位（compute_context_vram.cpp:134）。

## 6. 常见问题

**接口返回值如何理解？**  
按 API 表中的返回类型读取；源码未提供统一错误码。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。

