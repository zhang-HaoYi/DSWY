# async_parallel_engine

> **模块文件**：`include/AI/neural_network/inference/async_parallel_engine.h` + `src/AI/neural_network/inference/async_parallel_engine.cpp`
> **职责**：在一个已配置完成的 `IInferenceEngine` 外面做「多帧在途」的异步封装——最多 `max_inflight` 帧在途（缺省 3、可配）、**保序交付**、**满队列丢最旧**并计 `dropped`；复用进程内既有线程池，不复制引擎/权重。
> **相关手册**：[inference_engine.md](./inference_engine.md)（V1 定锚语义）、[infer_rev.md](./infer_rev.md)（版本选型与工厂）、[async_inference_engine.md](./async_inference_engine.md)（单 worker + 结果单槽覆盖的旧封装）
> **日期**：2026-11-02（T4a 第 1 子轮立骨架；第 2 子轮接入 V2 引擎与专用帧线程）；
> 2026-11-07（T7 修复轮：派发时机改为**错峰派发**，见 [§8](#8-派发策略错峰派发staggered-dispatch)，准入/交付/统计语义不变）

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 设计约束（必读）](#2-设计约束必读)
- [3. API 参考](#3-api-参考)
- [4. 在途语义（max_inflight / 保序 / 丢最旧 / dropped）](#4-在途语义max_inflight--保序--丢最旧--dropped)
- [5. 实现位置（file:line）](#5-实现位置fileline)
- [6. 与 AsyncInferenceEngine 的分工](#6-与-asyncinferenceengine-的分工)
- [7. 已知边界与后续](#7-已知边界与后续)
- [8. 派发策略（错峰派发 staggered dispatch）](#8-派发策略错峰派发staggered-dispatch)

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
| **只改派发时机（错峰派发）** | 派发间隔下限 = 滚动估计的服务时长 / `max_inflight`；准入判定、满载丢弃两分支、保序交付、统计口径、引擎接口**全部不动**（见 §8）。事件驱动（条件变量通知 + 定时等待），无 sleep 轮询、无新增线程 |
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
  （`stat_peak_in_flight_`，`async_parallel_engine.cpp:110-112`）。
- 「同时进入引擎 `predict`」的帧数另有上限：引擎声明并发安全时 = `max_inflight`，
  否则 = 1（`async_parallel_engine.cpp:51`）；峰值由 `stats().peak_concurrent` 观测
  （`async_parallel_engine.cpp:171`），恒 `≤ max_inflight`。

### 4.2 保序交付

- 每个被接受的帧分配单调 `seq`（`async_parallel_engine.cpp:102`）。
- 完成（无论先后）只把结果写进自己的 slot 并置 `done`（`:256-257`）；真正的交付由
  `release_locked_()` 从 `next_deliver_seq_` 起**逐个**推进（`:272-305`）：
  前序帧没完成时，后序帧即使算完也必须等 ⇒ 交付 `seq` 严格单调。
- 调用方可见：`AsyncResult::seq` 与 `frame_id` 单调递增；被丢弃的帧不会出现在交付里。

### 4.3 满队列丢最旧

`submit` 在 `in_flight_.size() >= max_inflight` 时分两种情形（`:84-99`）：

| 情形 | 处理 | 计入 |
|------|------|------|
| 待派发 FIFO 非空 | 丢队首（**最旧的、尚未进入引擎的**帧），然后接受本次提交 | `dropped += 1` |
| 待派发 FIFO 为空（在途帧全部已进入 `predict`，不可取消） | **丢弃本次提交**，不入队 | `dropped += 1` |

**丢弃的帧不产生结果**：`dropped_seq_` 记录其 `seq`，交付序列越过它（`:276-279`），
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
| 构造：上限归一 + 并发上限取引擎声明 + 起派发线程 | `src/AI/neural_network/inference/async_parallel_engine.cpp:37-66`（`:51` 并发上限，`:65` 起派发线程） |
| 提交：满队列判定与丢最旧 | `:76-120`（满判定 `:84`，丢 pending 队首 `:85-93`，丢本次 `:94-98`，接受 `:101-112`） |
| 错峰派发：间隔计算（service/N，估计未知用 bootstrap 先验 `:34`） | `:126-134` |
| 派发线程：错峰等待（事件驱动）→ 取帧 → 投池（不 init 池，未就绪则内联）/ 专用帧线程 | `:136-217`（错峰等待 `:141-162`，取帧记派发时刻 `:165-171`，`dedicated_driver_` 分支 `:176-202`，投池 `:207`，内联兜底 `:213`） |
| 池任务体：`predict` + 异常转失败 + 收尾记账 + 滚动服务估计 | `:223-266`（估计更新 `:248-255`，完成标记 `:257`，收尾 `:244-262`） |
| 按序交付（跳过 dropped，保序搬进投递队列） | `:272-305`（越过 dropped `:276-279`，封顶丢最旧交付 `:294-297`） |
| 取结果（try / wait） | `:311-333` |
| 统计快照 | `:339-355` |
| 停止（丢排队帧 + 等在飞收尾 + 等专用帧线程清零） | `:357-387`（`live_driver_threads_==0` 等待 `:383`） |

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

## 8. 派发策略（错峰派发 staggered dispatch）

**动机**（2026-11-07 T7 修复轮）：本类曾是「3 执行槽、0 排队缓冲」的令牌环——首轮准入把
三帧几乎同时派进引擎（相机节拍 ≪ 单帧服务时长时尤甚），完成聚成「3 连发 + 长空窗」的
循环，`run_yolov8` V2 表现为周期性大卡顿（探针取证：完成间隔 p95=420ms、max=433ms）。
根因在**派发时机**，故修复只改派发时机，准入/交付/统计/引擎接口一律不动。

**机制**（实现：`dispatch_interval_locked_()` `:126-134` + `dispatcher_loop()` 错峰等待 `:141-162`）：

- **间隔下限 = 滚动估计的单帧服务时长 / `max_inflight`（service/N）**。服务估计 = 每帧
  「派发→完成」的墙钟时长（`:248-255` EMA 半衰平滑，首帧完成时由未知变就绪）。
  多槽同时空出/首轮准入时按该间隔错峰起跑 ⇒ 完成在时间轴上均匀铺开。
- **bootstrap（估计未知时）**：先验把单帧服务猜成 `kBootstrapServiceMs = 450ms`
  （`:34`，V2 实测典型值）⇒ 首轮间隔 = 450/N。首帧**立即派发**（`last_dispatch_tp_` 缺省
  epoch，deadline 恒在过去）；2/3 号帧最迟在先验间隔处起跑——慢服务下不会与首帧同时
  起跑（相位不被钉死），而**快服务不受先验拖慢**：首帧完成通知先于先验 deadline 到达，
  唤醒后按最新估计重算 deadline ⇒ 估计≈0 ⇒ 立即派发（测试 mock 服务≈0ms 不被引入固定延迟）。
- **稳态不制造延迟**：deadline 已过（槽空出节奏本身 ≥ 间隔）时走到即派，完成即补位。
- **唤醒方式**：全程条件变量——无帧/无槽时谓词 `dispatch_cv_.wait`；间隔未到时
  `dispatch_cv_.wait_until(deadline)`（无事件不醒，新帧/完成/stop 事件唤醒后立即重算
  deadline）。**无 sleep 轮询、无忙等、无新增线程**（沿用既有派发线程），不碰 runtime。

**C4 不变量逐条不变**：`in_flight ≤ max_inflight`（准入判定 `:84` 未动）；满载丢弃两分支
（`:85-98`）与计数口径未动（错峰只让「丢最旧」分支的触发概率略升——pending 有了停留时间，
2026-11-07 探针 8s：丢最旧分支 6 次、丢本次 135 次，drop_rate 73.2%→74.2%，属预期高位）；
保序交付（`release_locked_()`）未动；`Options.max_inflight` 语义未动。

**回归用例**：`tests/ai/neural_network/test_async_parallel.cpp` 的
`staggered_dispatch_spreads_completion_timeline`（慢服务 450ms 突发 3 帧，断言交付间隔落在
`[service/(2N), 2·service/N]`，同时拦「三帧同起跑聚簇」与「等首帧完成才放行的过度保守
方案」）；既有 T3–T8 计数/顺序用例不受错峰影响（错峰不改任何计数与序）。

**探针对照**（`build/probe_v2_burst/probe 450 42000 8`，2026-11-07）：完成间隔
p50 61→157ms、p95 420→189ms、max 433→**201ms**；取回间隔 max 467→218ms；交付 frame_id
单调、吞吐 ≈6 fps 与基线同档（机制上限同为 `max_inflight/service ≈ 6.7fps`）。
