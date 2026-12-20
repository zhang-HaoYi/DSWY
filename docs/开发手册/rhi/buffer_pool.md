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
| `#include` | `atomic` | 提交序号 / 池纪元 / 在途帧水位的原子计数 |
| `#include` | `cstdint` | 由源码声明引入 |
| `#include` | `memory` | `buffer_handle` 的 `std::shared_ptr<buffer>` |
| `#include` | `mutex` | 在途帧 epoch 表互斥 |
| `#include` | `resources.h` | `rhi::buffer`（`buffer_handle` 的底层对象） |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `vector` | 在途帧 epoch 表 |

> **T10.2（G3）去 AI 依赖**：本头**不再** include / 引用 `AI/network/gpu/gpu_backend.h`（`gpu_tensor`）。池只按 `rhi::buffer_handle` 收发缓冲，AI 网络层（`gpu_tensor` / `gpu_buffer`）在自己的调用点做句柄适配（如 `gpu_backend.cpp` 的 `buf.buffer = std::move(handle.buffer)`）。

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `struct buffer_handle`

T10.2（G3）引入的池化缓冲通用句柄——`buffer_pool` 与调用方之间的唯一缓冲类型，使本头不依赖任何 AI 类型（不再 include `AI/network/gpu/gpu_backend.h`）。

| 字段/方法 | 类型 | 语义 |
|---|---|---|
| `buffer` | `std::shared_ptr<rhi::buffer>` | 底层 rhi 缓冲。池实现对其挂**自定义删除器**：最后一个引用释放时把缓冲归还池（进 pending 延迟退役队列），而不是 `delete` / `glDeleteBuffers`；`buffer == nullptr` 表示 acquire 失败（OOM），调用方应回退 |
| `element_count` | `size_t` | 以 **4 字节元素（float）** 计的容量 = 请求字节数 / 4；纯标量口径，与后端 / AI dtype 无关（fp16 存储等场景由调用方自行换算） |
| `size_bytes()` | `size_t` | `element_count * sizeof(float)`（= element_count × 4），便于调用方复用同一口径 |
| `operator bool()` | `explicit` | `buffer != nullptr`（判定句柄是否有效） |
| `reset()` | `void` | 清空 `buffer` 并把 `element_count` 置 0 |

与 `shared_ptr<rhi::buffer>` 的关系：`buffer_handle` 是 `shared_ptr<rhi::buffer>` 的**轻量包装**（独立结构体，不是 `rhi::buffer` 的子类或别名）。同一 `rhi::buffer` 可被多个句柄共享，池只在**最后一个**引用释放时收到归还；因此 `release(std::move(handle))` 与「句柄析构」是同一归还路径。池不再触碰主机镜像（如 `gpu_tensor::host_data`），主机数据由调用方自己维护。

### `class buffer_pool`

显存缓冲池抽象接口

无公开字段。

## 4. API 参考

### `buffer_pool`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual rhi::buffer_handle acquire(size_t size_bytes) = 0` | size_bytes: size_t | `rhi::buffer_handle` | 获取一块至少 size_bytes 字节的 GPU 缓冲 优先命中对应分桶的空闲表；池空时由后端新建（GL: glGenBuffers+glBufferData）；OOM 返回空句柄（`buffer == nullptr`，`element_count` 仍为 size_bytes/4），调用方应回退 |
| `virtual void release(rhi::buffer_handle buf) = 0` | buf: rhi::buffer_handle | `void` | 显式归还缓冲到池：进入 pending 延迟退役队列并标记当前提交序号 注：通过 `buffer_handle` 的 `shared_ptr<buffer>` 最后引用释放（自定义删除器）也会触发同样的归还路径；按值传参且需转移所有权时须 move（如 `rhi::buffer_handle{std::move(t.buffer), t.element_count}`） |
| `virtual size_t retire_until(uint64_t submit_seq) = 0` | submit_seq: uint64_t | `size_t` | 确认 submit_seq 及以前标记的提交均已由 GPU 完成 实现应把对应 pending 缓冲退回空闲表供 acquire 复用。T5：多帧在飞时调用方须以 `retire_watermark()` 封顶本参数，否则可能放行仍被活动帧句柄引用的缓冲（include/rhi/buffer_pool.h:77） |
| `virtual uint64_t current_submit_seq() const = 0` | 无 | `uint64_t` | 当前提交序号（每次 GPU 提交完成后由 advance_submit_seq 递增） |
| `void advance_submit_seq()` | 无 | `void` | 推进提交序号：在每次 dispatch submit 完成后调用 |
| `uint64_t epoch_begin()` | 无 | `uint64_t` | T5 帧入口：登记「本帧开始时的提交序号 `start_seq`」并返回 token，登记后在途帧水位 = min(活动帧 `start_seq`)（include/rhi/buffer_pool.h:102） |
| `void epoch_end(uint64_t token)` | token: uint64_t | `void` | T5 帧出口：按 token 撤销活动 epoch 并重算水位（重复/未知 token 静默忽略；无活动帧时水位回到 `UINT64_MAX`）（include/rhi/buffer_pool.h:119） |
| `uint64_t retire_watermark() const` | 无 | `uint64_t` | T5 有效退役水位 = min(当前提交序号, 在途帧水位)；retire 调用方一律先取本值再 `retire_until(...)`（include/rhi/buffer_pool.h:137） |
| `size_t active_epoch_count() const` | 无 | `size_t` | 活动帧数（观测/测试用）（include/rhi/buffer_pool.h:144） |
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

**问题**：池按**全局** `submit_seq` 退役——`retire_all` / `retire_batch` 拿到的是全局当前序号，GPU 全量同步只证明「提交完成」，不证明「没有活着的帧还持有句柄」；多帧在飞时会放行仍被他帧 router/句柄引用的缓冲（`include/rhi/buffer_pool.h:86-88`）。

**口径**（`include/rhi/buffer_pool.h:90-101`）：帧入口 `epoch_begin()` 登记「本帧开始时的提交序号 `start_seq`」并返回 token，帧出口 `epoch_end(token)` 撤销；任何 pending 缓冲的 stamp `s` 都在它被 `release` 的那一刻打上当前全局序号，放行条件 = `s < min(活动帧 start_seq)`：

- **持有性**：帧 F 活跃于 stamp 时刻 ⇒ `F.start_seq ≤ s` ⇒ 水位 > s 时 F 必已结束（且帧出口在结束前已 drop 全部句柄），活动帧（start > s）在 stamp 后才启动、不可能持有该缓冲 ⇒ 无 use-after-recycle；
- **GPU 完成**：能推进到「水位 > s」意味着所有 `start ≤ s` 的帧都已结束，而每帧出口都有 `end_batch_submit` / wait（Signal+Wait）全量同步 ⇒ 其 GPU 工作完成。

**无活动帧时的水位行为**：`m_epoch_watermark` 初值即 `UINT64_MAX`（`include/rhi/buffer_pool.h:180`）。V1 / 训练单帧路径从不调 `epoch_begin` ⇒ 水位恒 `UINT64_MAX` ⇒ `retire_watermark() = min(UINT64_MAX, seq) = seq` ⇒ 与旧「按全局 `current_submit_seq()` 退役」的口径**逐字等价**（C1「V1/训练行为不变」）。与 `generation()` 的区分：`generation()` 是**物理驱逐**纪元（描述符缓存假命中防线），本水位是**在途帧**回收放行防线，两者互不替代（`include/rhi/buffer_pool.h:100-101`）。

**调用方 `compute_context_vram` 的三个退役入口**（`src/AI/neural_network/compute/compute_context_vram.cpp`）一律先取 `retire_watermark()` 封顶：

| 入口 | 位置 | 用法 |
|---|---|---|
| `retire_all`（单算子 `submit_and_wait` 后全量退役） | src/AI/neural_network/compute/compute_context_vram.cpp:115 | `pool->retire_until(pool->retire_watermark())` |
| `retire_batch`（批尾退役 `seq-1` 及以前，返回退役数） | src/AI/neural_network/compute/compute_context_vram.cpp:117-118 | `cap = retire_watermark()`；`cap > 0` 时 `retire_until(cap - 1)` |
| `create_gpu_buffer` 的池 `acquire` 前 | src/AI/neural_network/compute/compute_context_vram.cpp:148-150 | 同上：`cap = retire_watermark()`；`cap > 0` 时 `retire_until(cap - 1)` |

配套：提交序号推进联动在 src/AI/neural_network/compute/compute_context_vram.cpp:111（`advance_submit_seq`）；帧侧登记/撤销由 V2 帧执行器负责——`src/AI/neural_network/inference/parallel_inference_engine.cpp:934`（帧作用域内 `epoch_begin()`）、`src/AI/neural_network/inference/parallel_inference_engine.cpp:150`（帧作用域析构时 `epoch_end()`）；teardown 的 `release_buffer_pool` 用 `retire_until(~uint64_t{0})` 全量放行、不经水位（src/AI/neural_network/compute/compute_context_vram.cpp:134）。

## 6. 常见问题

**接口返回值如何理解？**  
按 API 表中的返回类型读取；源码未提供统一错误码。

## 7. T2 增补（2026-12-19）：每桶驻留预算调优接口

- DX12 池已有 `dx12_buffer_pool::set_bucket_vram_budget(bytes)`（后端缺省每桶 64MB，空闲退休按 `max(2, 预算/桶大小)` 截断）。
- AI 计算上下文新增 `compute_context::set_buffer_pool_bucket_budget(size_t bytes)`（compute_context.h 声明、compute_context_vram.cpp 实现；DX12 后端转向该 setter，GL/未接池返回 false 为 no-op）。
- v3 训练会话（`TrainSession::route_device`）在设备确认 DX12 后将其提到 512MB（只改显存驻留/驱逐阈值，不改数值、控制流、描述符缓存键）。回退：环境变量 `MYLIB_V3_TRAIN_POOL_BUDGET_MB`，缺省 512；设 0、负值或非法值时**不调用** setter、保持后端缺省 64MB；正的小值会按该 MB 数设为对应小预算（空闲退休按 `max(2, 预算/桶大小)` 截断），不会回落到 64MB。依据：复合算子（c2f/detect_head）单节点内同时活跃多个中间缓冲，64MB/桶会在批尾驱逐、下一节点重建（池抖动）；同窗 OFF bench（日志在 `build/profile_on/evidence_t2/`，详见 train.md §13.20）有日志支撑的读数：17:45 窗口（描述符缓存跨批保留）64MB 151.957 ms/图（`off_desckeep_pool64_batch8.log`）、256MB 115.794 ms/图（`off_desckeep_pool256_batch8.log`）；17:42 窗口（描述符缓存旧口径）256MB 129.879、512MB 129.770（`off_pool256_batch8.log` / `off_pool512_batch8.log`）。17:52 窗口的 256/512MB 交替 A/B（256MB 131.9/137.1 vs 512MB 123.1/126.5）当时未落盘、仅命令回显。
- 影响范围：只影响 AI 计算上下文（训练/推理的 GPU 路径），不改变 RHI 其他调用方；显存驻留会上升（以 512MB 为每桶上限），同机显存紧张时可回落 256 或 64。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。

