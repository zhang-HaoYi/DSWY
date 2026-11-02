# async_parallel_engine

> **模块文件**：`include/AI/neural_network/inference/async_parallel_engine.h` + `src/AI/neural_network/inference/async_parallel_engine.cpp`
> **职责**：在一个已配置完成的 `IInferenceEngine` 外面做「多帧在途」的异步封装——最多 `max_inflight` 帧在途（缺省 3、可配）、**保序交付**、**满队列丢最旧**并计 `dropped`；复用进程内既有线程池，不复制引擎/权重。
> **相关手册**：[inference_engine.md](./inference_engine.md)（V1 定锚语义）、[infer_rev.md](./infer_rev.md)（版本选型与工厂）、[async_inference_engine.md](./async_inference_engine.md)（单 worker + 结果单槽覆盖的旧封装）
> **日期**：2026-11-02（T4a 第 1 子轮立骨架；第 2 子轮接入 V2 引擎与专用帧线程）

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 设计约束（必读）](#2-设计约束必读)
- [3. API 参考](#3-api-参考)
- [4. 在途语义（max_inflight / 保序 / 丢最旧 / dropped）](#4-在途语义max_inflight--保序--丢最旧--dropped)
- [5. 实现位置（file:line）](#5-实现位置fileline)
- [6. 与 AsyncInferenceEngine 的分工](#6-与-asyncinferenceengine-的分工)
- [7. 已知边界与后续](#7-已知边界与后续)

## 1. 模块定位

`AsyncInferenceEngine`（旧封装）只有单 worker：在途恒为 1，结果槽最新覆盖。`AsyncParallelEngine` 补充另一种语义——**多帧在途 + 保序交付**，为 V2 并行推理（帧间流水线重叠）准备异步外壳：

```
调用方线程                      派发线程（本类自有）              引擎
submit(Tensor, frame_id)  ──▶  待派发 FIFO（队首=最旧）
   │ 在途满 ⇒ 丢最旧              │ 取帧（executing < 上限才取）
   │                              ├─▶ runtime::thread_pool 池任务 ──▶ IInferenceEngine::predict
   ▼                              │                                    （并发上限由引擎能力声
在途表 seq→slot ◀─────────────────┘                                     明决定）
   │ 按 seq 单调释放（乱序完成也归位）
   ▼
按序交付队列 ──▶ try/wait_take_result（返回 frame_id + seq，单调）
```

本类不做并行调度决策——**引擎内是否真并行、以及用哪种执行载体，都由引擎实现声明**：
`IInferenceEngine::supports_concurrent_predict()`（并发上限）与 `requires_dedicated_driver_thread()`
（执行载体）。V2 的帧内 inter-op、每算子守卫、intra-op 接线都在 `ParallelInferenceEngine` 里
（见 [parallel_inference_engine.md](./parallel_inference_engine.md)）。

## 2. 设计约束（必读）

| 约束 | 原因 |
|------|------|
| **单引擎、单套算子、单份权重** | 构造时只接管 `std::unique_ptr<IInferenceEngine>`（所有权移交），不复制引擎、不复制权重（方案 C5） |
| 引擎配置须在构造前用完 | 本类只调 `predict`；`build_dag`/`load`/`set_device`/`set_training`/`set_postprocess_config` 一律在移交所有权前完成 |
| **绝不 `init()` 线程池** | `runtime::thread_pool` 是进程单例，重复 `init` 直接抛异常；`core_threads==0` 会降级为 1。池在派发时刻未初始化时本类**内联执行**，不改动池状态 |
| **执行载体由引擎声明** | 引擎声明 `requires_dedicated_driver_thread()==true`（V2）⇒ 每帧起一个**专用帧线程**执行 `predict`（线程生命期 `live_driver_threads_`，`stop()`/析构等其归零）；未声明（V1/自定义）⇒ 沿用池任务。原因：V2 帧内 inter-op 需在驱动线程上「提交池任务 + 阻塞等待」，驱动线程若是池任务会触发 `in_pool_task` 死锁防护 |
| 引擎并发上限 = 自身声明 | `supports_concurrent_predict()==true` ⇒ 上限 = `max_inflight`；缺省 `false`（如 V1 `InferenceEngine`，其 `TensorRouter` 裸 map 无锁）⇒ 压到 1，不会并发踩踏 |
| 交付必须保序 | 并发引擎下完成顺序 ≠ 提交顺序；结果按 `seq` 单调交出，不按完成顺序 |
| 派发线程不持锁调用引擎 | 池任务体内才调 `predict`；锁只覆盖状态与计数（`mutex_`） |
| GL 上下文线程亲和 | 池任务线程不固定，本类不支持 GL 后端（方案口径：GL 下 V2 显式退化为 V1，由 T6 处理）。DX12 / CPU 无亲和约束 |
| 禁止拷贝/移动；析构自动 `stop()` | `stop()` = join 派发线程 + 等在飞池任务收尾（池任务持有 `this`） |

## 3. API 参考

```cpp
#include "AI/neural_network/inference/async_parallel_engine.h"
// 命名空间：AI::neural_network::inference
```

| 接口 | 说明 |
|------|------|
| `explicit AsyncParallelEngine(std::unique_ptr<IInferenceEngine> engine, Options opts = {})` | 接管已配置完成的引擎；`engine == nullptr` ⇒ 打印 `_war` 后所有操作安全空转 |
| `struct Options { size_t max_inflight = 3; }` | 在途帧上限，缺省 3、可配；`0` 视作 1（上限为 0 会让所有提交都进不了队列） |
| `size_t submit(Tensor input, uint64_t frame_id = 0)` | 提交一帧（移动语义），任意线程可调用、不阻塞；返回本次因满队列被丢弃的帧数（0 或 1）。引擎无效或已 `stop` ⇒ 不入队返回 0 |
| `std::optional<AsyncResult> try_take_result()` | 非阻塞取下一个**按序**结果；无可交付结果 ⇒ `nullopt` |
| `std::optional<AsyncResult> wait_take_result(std::chrono::milliseconds timeout)` | 阻塞等待下一个按序结果；超时/`stop` 唤醒 ⇒ `nullopt` |
| `Stats stats() const` | 统计快照（见 §4.4） |
| `void stop()` | 停止：不再接受新帧、丢弃排队帧、等在飞池任务收尾；幂等 |
| `bool running()` / `bool valid()` / `size_t max_inflight()` | 运行态 / 引擎有效性 / 归一后的上限 |

```cpp
struct AsyncResult {
    InferenceResult result;   // 原始推理结果（ok/error/detections）
    uint64_t frame_id = 0;    // submit 时传入的帧身份，原样带回
    uint64_t seq = 0;         // 引擎内部发出序号（单调；被丢弃的帧不产生结果）
    // 内部字段：steady_clock::time_point submit_tp（入队时刻，调用方勿依赖）
};
```

## 4. 在途语义（max_inflight / 保序 / 丢最旧 / dropped）

### 4.1 在途上限

- 「在途」= **已接受、尚未交付**的帧（排队中 + 已进入 `predict` + 已完成等待前序）。
- 在途数恒 `≤ max_inflight`（缺省 3）；`submit` 在锁内判定并在接受后维护峰值
  （`stat_peak_in_flight_`，`async_parallel_engine.cpp:96-98`）。
- 「同时进入引擎 `predict`」的帧数另有上限：引擎声明并发安全时 = `max_inflight`，
  否则 = 1（`async_parallel_engine.cpp:37`）；峰值由 `stats().peak_concurrent` 观测
  （`async_parallel_engine.cpp:127`），恒 `≤ max_inflight`。

### 4.2 保序交付

- 每个被接受的帧分配单调 `seq`（`async_parallel_engine.cpp:88`）。
- 完成（无论先后）只把结果写进自己的 slot 并置 `done`（`:204-205`）；真正的交付由
  `release_locked_()` 从 `next_deliver_seq_` 起**逐个**推进（`:220-253`）：
  前序帧没完成时，后序帧即使算完也必须等 ⇒ 交付 `seq` 严格单调。
- 调用方可见：`AsyncResult::seq` 与 `frame_id` 单调递增；被丢弃的帧不会出现在交付里。

### 4.3 满队列丢最旧

`submit` 在 `in_flight_.size() >= max_inflight` 时分两种情形（`:70-85`）：

| 情形 | 处理 | 计入 |
|------|------|------|
| 待派发 FIFO 非空 | 丢队首（**最旧的、尚未进入引擎的**帧），然后接受本次提交 | `dropped += 1` |
| 待派发 FIFO 为空（在途帧全部已进入 `predict`，不可取消） | **丢弃本次提交**，不入队 | `dropped += 1` |

**丢弃的帧不产生结果**：`dropped_seq_` 记录其 `seq`，交付序列越过它（`:224-227`），
因此后续帧不会因为等一个永不完成的序号而死等。`submit` 的返回值 = 本次丢弃数（0/1），
调用方据此同步丢弃本地配对的原始帧（与 `AsyncInferenceEngine::submit` 同一约定）。

### 4.4 统计字段

| 字段 | 含义 |
|------|------|
| `submitted` | `submit` 调用次数（含被拒绝/丢弃） |
| `accepted` | 实际接受的帧数 |
| `dropped` | 满队列丢弃帧数的累计（丢最旧 + 无法丢时丢本次） |
| `completed` / `failed` | 引擎 `predict` 完成次数（含失败）/ 结果 `ok==false` 次数 |
| `delivered` | 被 `try/wait_take_result` 取走的帧数 |
| `dropped_output` | 已交付但久未取走、投递队列满被丢最旧的帧数 |
| `in_flight` / `peak_in_flight` | 当前在途数 / 在途峰值（≤ `max_inflight`） |
| `max_inflight` | 配置上限（归一后） |
| `peak_concurrent` | 同时处于引擎 `predict` 内的峰值（≤ `max_inflight`） |
| `last_elapsed_ms` | 最近一次 `predict` 的引擎耗时（`InferenceResult::elapsed_ms`） |

## 5. 实现位置（file:line）

| 语义 | 位置 |
|------|------|
| 构造：上限归一 + 并发上限取引擎声明 + 起派发线程 | `src/AI/neural_network/inference/async_parallel_engine.cpp:23-52`（`:37` 并发上限） |
| 提交：满队列判定与丢最旧 | `:62-106`（满判定 `:70`，丢 pending 队首 `:71-79`，丢本次 `:80-84`，接受 `:87-98`） |
| 派发线程：取帧 → 投池（不 init 池，未就绪则内联）/ 专用帧线程 | `:112-173`（`dedicated_driver_` 分支 `:132-158`，投池 `:163`，内联兜底 `:169`） |
| 池任务体：`predict` + 异常转失败 + 收尾记账 | `:179-214`（完成标记 `:205`，收尾 `:200-210`） |
| 按序交付（跳过 dropped，保序搬进投递队列） | `:220-253`（越过 dropped `:224-227`，封顶丢最旧交付 `:242-245`） |
| 取结果（try / wait） | `:259-281` |
| 统计快照 | `:287-303` |
| 停止（丢排队帧 + 等在飞收尾 + 等专用帧线程清零） | `:305-335`（`live_driver_threads_==0` 等待 `:331`） |

## 6. 与 AsyncInferenceEngine 的分工

| 维度 | `AsyncInferenceEngine` | `AsyncParallelEngine` |
|------|------------------------|----------------------|
| 在途帧数 | 恒 1（单 worker） | 至多 `max_inflight`（缺省 3） |
| 输入队列 | 有界 FIFO（缺省深度 2），队满丢最旧 | 在途上限即队列上限，满则丢最旧并计 `dropped` |
| 结果侧 | 单槽**最新覆盖**（`dropped_output`） | **保序**交付队列（不覆盖，按 `seq` 递增） |
| 执行位置 | 专用 `std::thread` | 复用 `runtime::thread_pool` 池任务（未就绪时内联） |
| 运动补偿 / 裸帧 letterbox | 有 | 无（本类只接受 `Tensor`） |
| 适用引擎 | V1 `InferenceEngine` | 实现 `IInferenceEngine` 的引擎（V1 可跑但并发压到 1；V2 = `ParallelInferenceEngine` 放开到 `max_inflight`） |

## 7. 已知边界与后续

- **V2 并行本体已落地**（T4a 第 2 子轮）：`ParallelInferenceEngine`（每帧独立路由/执行状态、每算子守卫、
  输出 `shared_ptr<rhi::buffer>` 句柄交接、`num_subtasks` + `gemm_mt` 接线）见
  [parallel_inference_engine.md](./parallel_inference_engine.md)；V1/V2 对拍与 `bench_inference_v1v2`
  基准目标已入库（实测数字与缺口分析见该手册 §6、§7）。
- **V2 经本类时改用专用帧线程**（引擎声明 `requires_dedicated_driver_thread()`）：线程生命期由
  `live_driver_threads_` 跟踪，`stop()` 会等其归零；每帧一次线程创建/销毁（约几十 µs，相对整帧
  ms 级开销可忽略）。若日后池支持「非阻塞帮助执行」原语，可回到池任务路径。
- **工厂 V2 分支**已返回 `ParallelInferenceEngine`（见 [infer_rev.md](./infer_rev.md)），本类因此
  既能接 V1（并发压到 1）也能接 V2（并发放到 `max_inflight`）。
- **池未初始化时内联执行**：语义正确但失去线程重叠；本类不 `init` 池（进程内只能 init 一次）。
- **投递队列封顶** `max_inflight`：调用方长期不取结果时，最旧的已交付结果会被丢弃并计
  `dropped_output`（按序丢最旧不破坏剩余结果的单调性）；调用方应持续取结果。
- **不支持 GL 后端**：池任务线程不固定，GL 上下文线程亲和无法满足；GL 下按方案口径退化为 V1
  （T6 处理）。
- **stop 语义**：停止前已排队、尚未进入引擎的帧不再消费（不产生结果、不计 `dropped`），
  与 `AsyncInferenceEngine::stop` 一致。
- 若线程池在仍有排队任务时被 `shut_down`（进程收尾），池会先清空任务队列再退出，
  本类 `stop()` 依赖这一行为完成收尾。
