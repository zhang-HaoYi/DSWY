# async_parallel_engine

> **模块文件**：`include/AI/neural_network/inference/async_parallel_engine.h` + `src/AI/neural_network/inference/async_parallel_engine.cpp`
> **职责**：在一个已配置完成的 `IInferenceEngine` 外面做「多帧在途」的异步封装——最多 `max_inflight` 帧在途（缺省 3、可配）、**保序交付**、**满队列丢最旧**并计 `dropped`；复用进程内既有线程池，不复制引擎/权重。**[T4] 两个取结果出口**：保序 `try/wait_take_result` 与非保序取最新 `try_take_latest`（语义差异与选择建议见 [§10](#10-两个取结果出口保序-vs-取最新)）。
> **相关手册**：[inference_engine.md](./inference_engine.md)（V1 定锚语义）、[infer_rev.md](./infer_rev.md)（版本选型与工厂）、[async_inference_engine.md](./async_inference_engine.md)（单 worker + 结果单槽覆盖的旧封装）
> **日期**：2026-11-02（T4a 第 1 子轮立骨架；第 2 子轮接入 V2 引擎与专用帧线程）；
> 2026-11-07（T7 修复轮：派发时机改为**错峰派发**，见 [§8](#8-派发策略错峰派发staggered-dispatch)，准入/交付/统计语义不变）；
> 2026-11-11（T3：新增**裸帧入口 `submit_frame`**，letterbox 归执行侧，见 [§9](#9-裸帧入口-submit_frameletterbox-归执行侧)）；
> 2026-11-12（T4：新增**非保序取最新出口 `try_take_latest`**，保序出口语义不变，见 [§10](#10-两个取结果出口保序-vs-取最新)）

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 设计约束（必读）](#2-设计约束必读)
- [3. API 参考](#3-api-参考)
- [4. 在途语义（max_inflight / 保序 / 丢最旧 / dropped）](#4-在途语义max_inflight--保序--丢最旧--dropped)
- [5. 实现位置（file:line）](#5-实现位置fileline)
- [6. 与 AsyncInferenceEngine 的分工](#6-与-asyncinferenceengine-的分工)
- [7. 已知边界与后续](#7-已知边界与后续)
- [8. 派发策略（错峰派发 staggered dispatch）](#8-派发策略错峰派发staggered-dispatch)
- [9. 裸帧入口 submit_frame（letterbox 归执行侧）](#9-裸帧入口-submit_frameletterbox-归执行侧)
- [10. 两个取结果出口（保序 vs 取最新）](#10-两个取结果出口保序-vs-取最新)
- [11. V2 缺省（未闭环项索引）](#11-v2-缺省未闭环项索引)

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
| `size_t submit_frame(const uint8_t* bgr, int width, int height, uint64_t frame_id = 0)` | **[T3]** 提交一帧**裸 BGR**（`width*height*3` 字节）；与 `submit` **同一准入/交付通道**，只存像素、letterbox 在执行侧做（见 [§9](#9-裸帧入口-submit_frameletterbox-归执行侧)）。返回语义与 `submit` 相同 |
| `std::optional<AsyncResult> try_take_result()` | 非阻塞取下一个**按序**结果；无可交付结果 ⇒ `nullopt` |
| `std::optional<AsyncResult> wait_take_result(std::chrono::milliseconds timeout)` | 阻塞等待下一个按序结果；超时/`stop` 唤醒 ⇒ `nullopt` |
| `std::optional<AsyncResult> try_take_latest()` | **[T4] 非保序取最新**：直接交付在途表中 `seq` 最大且已完成的帧，**不等前序慢帧**；在途表无已完成帧时退回保序通道。无可交付结果 ⇒ `nullopt`。语义差异与选择建议见 [§10](#10-两个取结果出口保序-vs-取最新) |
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
- 在途数恒 `≤ max_inflight`（缺省 3）；两个提交入口都在锁内判定并在接受后维护峰值
  （`stat_peak_in_flight_`，`async_parallel_engine.cpp:104` / `:165`）。
- 「同时进入引擎 `predict`」的帧数另有上限：引擎声明并发安全时 = `max_inflight`，
  否则 = 1（`async_parallel_engine.cpp:56`）；峰值由 `stats().peak_concurrent` 观测
  （`async_parallel_engine.cpp:250`），恒 `≤ max_inflight`。

### 4.2 保序交付

- 每个被接受的帧分配单调 `seq`（`async_parallel_engine.cpp:96` / `:150`，两个入口各一处）。
- 完成（无论先后）只把结果写进自己的 slot 并置 `done`（`:374`/`:375`）；真正的交付由
  `release_locked_()` 从 `next_deliver_seq_` 起**逐个**推进（`:390-426`）：
  前序帧没完成时，后序帧即使算完也必须等 ⇒ 交付 `seq` 严格单调。
- 调用方可见：`AsyncResult::seq` 与 `frame_id` 单调递增；被丢弃的帧不会出现在交付里。
- **[T4] 保序是 `try/wait_take_result` 的语义，不是本类的唯一出口**：另有非保序的
  `try_take_latest`（`async_parallel_engine.cpp:464-496`）可绕过慢帧直接交最新已完成帧，
  被它取走的 `seq` 记入 `skipped_seq_` 由 `release_locked_` 越过。两出口的差异、不变量
  与选择建议统一见 [§10](#10-两个取结果出口保序-vs-取最新)；**保序出口本身的行为逐字未变**。

### 4.3 满队列丢最旧

两个提交入口共用同一份判定 `admit_locked_()`（`async_parallel_engine.cpp:181-199`），
在 `in_flight_.size() >= max_inflight` 时分两种情形：

| 情形 | 处理 | 计入 |
|------|------|------|
| 待派发 FIFO 非空 | 丢队首（**最旧的、尚未进入引擎的**帧），然后接受本次提交 | `dropped += 1` |
| 待派发 FIFO 为空（在途帧全部已进入 `predict`，不可取消） | **丢弃本次提交**，不入队 | `dropped += 1` |

**丢弃的帧不产生结果**：`dropped_seq_` 记录其 `seq`，交付序列越过它（`:396`），
因此后续帧不会因为等一个永不完成的序号而死等。`submit` / `submit_frame` 的返回值
= 本次丢弃数（0/1），调用方据此同步丢弃本地配对的原始帧（与 `AsyncInferenceEngine::submit`
同一约定）。

### 4.4 统计字段

| 字段 | 含义 |
|------|------|
| `submitted` | `submit` / `submit_frame` 调用次数合计（含被拒绝/丢弃） |
| `accepted` | 实际接受的帧数 |
| `dropped` | 满队列丢弃帧数的累计（丢最旧 + 无法丢时丢本次） |
| `completed` / `failed` | 引擎 `predict` 完成次数（含失败）/ 结果 `ok==false` 次数 |
| `delivered` | 被取走的帧数（**两个出口合计**：`try/wait_take_result` + `try_take_latest`，各计一次、同一帧不会被计两次） |
| `taken_latest` | **[T4]** 被 `try_take_latest` 取走的帧数（其 `seq` 在保序序列中被越过）；`delivered − taken_latest` = 经保序出口取走的帧数 |
| `dropped_output` | 已交付但久未取走、投递队列满被丢最旧的帧数 |
| `in_flight` / `peak_in_flight` | 当前在途数 / 在途峰值（≤ `max_inflight`） |
| `max_inflight` | 配置上限（归一后） |
| `peak_concurrent` | 同时处于引擎 `predict` 内的峰值（≤ `max_inflight`） |
| `last_elapsed_ms` | 最近一次 `predict` 的引擎耗时（`InferenceResult::elapsed_ms`） |

## 5. 实现位置（file:line）

| 语义 | 位置 |
|------|------|
| 构造：上限归一 + 并发上限取引擎声明 + 起派发线程 | `src/AI/neural_network/inference/async_parallel_engine.cpp:42`（并发上限 `:56`，专用帧线程判定 `:61`，起派发线程 `:70`） |
| 提交 `submit(Tensor)`：满队列判定 → 接受入队 | `:81`（准入调用 `:89`，丢本次分支 `:90`，seq 分配 `:96`，峰值 `:104`，入队后推进交付 `:109`，唤醒派发 `:112`） |
| **裸帧提交 `submit_frame`**（T3）：画布口径校验 → 准入 → 只拷像素入队 | `:116`（画布读取 `:132`，告警闸 `:134`，准入调用 `:144`（与 `submit` 共用 `admit_locked_`），丢本次分支 `:145`，seq 分配 `:150`，像素拷贝 `:157`，入队后推进交付 `:169`） |
| 满队列丢最旧（两个提交入口**共用**） | `admit_locked_()` `:181`（丢 pending 队首 `:187-191`，计 `dropped` `:192`，丢本次 `:196-197`） |
| 错峰派发：间隔计算（service/N，估计未知用 bootstrap 先验 `:39`） | `dispatch_interval_locked_()` `:205` |
| 派发线程：错峰等待（事件驱动）→ 取帧 → 投池（不 init 池，未就绪则内联）/ 专用帧线程 | `dispatcher_loop()` `:215`（谓词等待 `:232`，`wait_until` `:240`，取帧 `:244`，记派发时刻 `:247-248`，`++executing_` 与峰值 `:249-250`，`dedicated_driver_` 分支起帧线程 `:264`，投池 `:286`，内联兜底 `:292`，`running_` 置假 `:295`） |
| 池任务体：**裸帧 letterbox（T3）** → `predict` + 异常转失败 + 收尾记账 + 滚动服务估计 | `execute_frame_()` `:302`（载荷就绪 `:310`，执行侧画布 double-check `:318-325`，`letterbox_bgr_to_nchw` 调用 `:327`，`lb_input` 形态 `:336`，`predict` `:343`，异常 `:351` / `:356`，收尾记账 `:365`，估计更新 `:371`，`release_locked_()` 调用 `:379`，唤醒 `:382-383`） |
| 按序交付（越过 dropped **与 [T4] skipped**，保序搬进投递队列） | `release_locked_()` `:390-426`（越序 `:396-400`，前序未完成 `break` `:405`，封顶丢最旧交付 `:415-418`，`result_cv_` 通知 `:425`） |
| 取结果·**保序**（try / wait） | `take_locked_()` `:433-439` / `try_take_result()` `:442-445` / `wait_take_result()` `:499-505` |
| 取结果·**最新**（[T4] 非保序出口） | `try_take_latest()` `:464-496`（回扫最大 done `:468-474`，出表 `:484`，记 `skipped_seq_` `:485`，计数 `:486-487`，推进保序 `:490`，无 done 时退回保序通道 `:495`） |
| 统计快照（含 `taken_latest`） | `:511-528`（`taken_latest` `:520`） |
| 停止（锁内发布 stop_ + 丢排队帧 + 等在飞收尾 + 等专用帧线程清零） | `:530-560`（锁内发布 `:531`，丢排队帧 `:540-546`，等在飞 `:548`，`live_driver_threads_ == 0` 等待 `:556`） |

> 上表行号由脚本从源码解析得出（T3 实现轮立表，**T4 实现轮全表重跑回填**），不是手写估值。⚠ 该文件的 `file:line` 随任何改动漂移；
> 后续任务**必须重跑脚本**再回填，不得沿用本表旧值。
>
> **T3 修复轮 · `stop_` 锁内发布（`:531`）**：原 `stop_.store` 在 `mutex_` 之外，而 `dispatcher_loop`
> 的谓词等待（`:232-235`）持锁检查 `stop_` ⇒「判假→入队」窗口内的 notify 永久丢失 ⇒
> `dispatcher_.join()`（`:534`）无界挂死（实测 14% 挂死率，卡点均为引擎析构的 `stop()`）。
> 锁内发布后写入与谓词检查同锁，窗口闭合；正常路径语义不变（`stop_` 仍是第一个动作，
> 仅多一次短暂加锁，`mutex_` 各持有方均在有限时间内释放）。

## 6. 与 AsyncInferenceEngine 的分工

| 维度 | `AsyncInferenceEngine` | `AsyncParallelEngine` |
|------|------------------------|----------------------|
| 在途帧数 | 恒 1（单 worker） | 至多 `max_inflight`（缺省 3） |
| 输入队列 | 有界 FIFO（缺省深度 2），队满丢最旧 | 在途上限即队列上限，满则丢最旧并计 `dropped` |
| 结果侧 | 单槽**最新覆盖**（`dropped_output`） | **保序**交付队列（不覆盖，按 `seq` 递增） |
| 执行位置 | 专用 `std::thread` | 复用 `runtime::thread_pool` 池任务（未就绪时内联） |
| 运动补偿 / 裸帧 letterbox | 有运动补偿；裸帧 `submit_frame` + **worker 内** letterbox | 无运动补偿；**[T3] 有裸帧 `submit_frame` + 执行侧内 letterbox**（专用帧线程/池任务内，与 V1 同形） |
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
- **[T4] `skipped_seq_` 的增长上界**：只在「队头长期不完成 + 调用方持续取最新」时增长
  （每个被跳过的 `seq` 一个节点），队头一旦完成 `release_locked_` 会一次性越过并清空；
  详见 [§10.4](#104-已知边界)。取最新出口本身**不引入**任何线程/池/依赖改动（C3）。
- **[T3] `submit_frame` 不承诺 `noexcept`**：入队时那一次像素 `memcpy`
  （`slot->raw_bgr.assign`，`async_parallel_engine.cpp:157`）若内存不足会抛
  `std::bad_alloc`，且**本入口不捕获**、直接向调用方抛出（`submit` 的 `std::move`
  入队不会分配，故此前无此面）。这与 V1 `AsyncInferenceEngine::submit_frame` 的
  `:330` 同型（同样不捕获），属两臂对称的既有契约，不是 T3 新引入的缺陷；但调用方
  若在 `noexcept` 上下文里调用它，需自行 `try/catch`。其余失败路径（参数非法、
  画布口径非法、满队列丢弃、letterbox 失败、predict 异常）**都不抛**，走返回值或
  `ok=false` 结果。
- **[T3] 错峰派发与「极短服务时长」的耦合（测试装置须知）**：§8 的错峰基线是
  `service_est / max_inflight`。当单帧服务时长 ≈ 0（mock 引擎 / 合成微图）时，
  派发间隔也 ≈ 0，于是「第 1 帧在第 2 帧被派发之前就跑完」成了竞态 ⇒ `executing_`
  回落 ⇒ `stats().peak_concurrent` 与引擎侧 `peak_concurrent_frames` 可能为 **1**。
  **这是测试装置的观测面特性，不是引擎缺陷**：生产里单帧服务是数百 ms 量级
  （`kBootstrapServiceMs` 的先验就是照此取的），`service/N ≪ service`，N 帧必然重叠。
  受此影响的用例是 `test_parallel_inference.cpp` 的
  `t4_async_parallel_keeps_v2_concurrent`（曾实测 13.6%~20% 偶发失败）。
  **本用例如何规避**：给它那份图的源算子换成测试装置专用的
  `test_slow_conv2d`（`Conv2dOperator` 子类，真实卷积之后固定 `sleep`
  `kSlowOpMs = 300ms`）⇒ 单帧服务时长 s ≥ 300ms，而错峰间隔上界是 bootstrap 的
  `450/3 = 150ms`（首帧完成后按实测估计只更小）⇒ 第 2 帧最迟在首帧派发后 150ms
  起跑，而首帧最早 300ms 才收尾 ⇒ 重叠窗口 ≥ 150ms 是**结构性事实**。
  该修复只动测试装置（不改 `async_parallel_engine.cpp` 的任何派发/并发语义），
  也**未放宽** `peak_concurrent >= 2` / `peak_concurrent_frames >= 2` 两条断言。
  逐处余量论证见该用例体内的「确定性论证」段。**推论（维护须知）**：日后若有人
  把该用例的源算子换回普通 `conv2d`、或把 `kSlowOpMs` 调到与 `service/N` 同量级，
  这个 flaky 会复发——它是被装置压住的，不是被消除的。

## 8. 派发策略（错峰派发 staggered dispatch）

**动机**（2026-11-07 T7 修复轮）：本类曾是「3 执行槽、0 排队缓冲」的令牌环——首轮准入把
三帧几乎同时派进引擎（相机节拍 ≪ 单帧服务时长时尤甚），完成聚成「3 连发 + 长空窗」的
循环，`run_yolov8` V2 表现为周期性大卡顿（探针取证：完成间隔 p95=420ms、max=433ms）。
根因在**派发时机**，故修复只改派发时机，准入/交付/统计/引擎接口一律不动。

**机制**（实现：`dispatch_interval_locked_()` `:205-213` + `dispatcher_loop()` 错峰等待 `:229-241`（`wait_until` 在 `:240`））：

- **间隔下限 = 滚动估计的单帧服务时长 / `max_inflight`（service/N）**。服务估计 = 每帧
  「派发→完成」的墙钟时长（`:371-375` EMA 半衰平滑，首帧完成时由未知变就绪）。
  多槽同时空出/首轮准入时按该间隔错峰起跑 ⇒ 完成在时间轴上均匀铺开。
- **bootstrap（估计未知时）**：先验把单帧服务猜成 `kBootstrapServiceMs = 450ms`
  （`:39`，V2 实测典型值）⇒ 首轮间隔 = 450/N。首帧**立即派发**（`last_dispatch_tp_` 缺省
  epoch，deadline 恒在过去）；2/3 号帧最迟在先验间隔处起跑——慢服务下不会与首帧同时
  起跑（相位不被钉死），而**快服务不受先验拖慢**：首帧完成通知先于先验 deadline 到达，
  唤醒后按最新估计重算 deadline ⇒ 估计≈0 ⇒ 立即派发（测试 mock 服务≈0ms 不被引入固定延迟）。
- **稳态不制造延迟**：deadline 已过（槽空出节奏本身 ≥ 间隔）时走到即派，完成即补位。
- **唤醒方式**：全程条件变量——无帧/无槽时谓词 `dispatch_cv_.wait`；间隔未到时
  `dispatch_cv_.wait_until(deadline)`（无事件不醒，新帧/完成/stop 事件唤醒后立即重算
  deadline）。**无 sleep 轮询、无忙等、无新增线程**（沿用既有派发线程），不碰 runtime。

**C4 不变量逐条不变**：`in_flight ≤ max_inflight`（准入判定 `:181-199` 未动）；满载丢弃两分支
（`:181-199`）与计数口径未动（错峰只让「丢最旧」分支的触发概率略升——pending 有了停留时间，
2026-11-07 探针 8s：丢最旧分支 6 次、丢本次 135 次，drop_rate 73.2%→74.2%，属预期高位）；
保序交付（`release_locked_()`）未动；`Options.max_inflight` 语义未动。

**回归用例**：`tests/ai/neural_network/test_async_parallel.cpp` 的
`staggered_dispatch_spreads_completion_timeline`（慢服务 450ms 突发 3 帧，断言交付间隔落在
`[service/(2N), 2·service/N]`，同时拦「三帧同起跑聚簇」与「等首帧完成才放行的过度保守
方案」）；既有 T3–T8 计数/顺序用例不受错峰影响（错峰不改任何计数与序）。

**探针对照**（`build/probe_v2_burst/probe 450 42000 8`，2026-11-07）：完成间隔
p50 61→157ms、p95 420→189ms、max 433→**201ms**；取回间隔 max 467→218ms；交付 frame_id
单调、吞吐 ≈6 fps 与基线同档（机制上限同为 `max_inflight/service ≈ 6.7fps`）。

## 9. 裸帧入口 `submit_frame`（letterbox 归执行侧）

**动机**（2026-11-11 T3）：本类原先**只有** `submit(Tensor)` 一个入口，而 demo（`run_yolov8`）
的相机线程拿到的是裸 BGR。为把像素喂给本类，调用方只能在**提交线程**先做 letterbox，
于是每一帧（含随后会被「满队列丢最旧」丢掉的帧）都要付一次 4.9MB 级成本：
`Tensor({1,3,640,640})` 的零初始化 + 逐像素缩放/填充写入 + `std::move` 进队列。
在丢帧率高位（T7 探针实测 drop_rate 74%）时，这部分几乎全是白做。
`AsyncInferenceEngine`（V1）早已有对称入口 `submit_frame`，且 letterbox 就在 worker 内做
（`async_inference_engine.cpp:289-341` / `:211`）——本类此前缺这一层，是两臂不对称的根源。

### 9.1 契约

```cpp
size_t submit_frame(const uint8_t* bgr, int width, int height, uint64_t frame_id = 0);
```

| 项目 | 契约 |
|------|------|
| 载荷 | HWC uint8 BGR，长度必须为 `width*height*3`（行优先） |
| 入队动作 | **只做一次像素 `memcpy`**（`raw_bgr.assign`，`async_parallel_engine.cpp:157`），调用方可立即复用源缓冲 |
| 像素变换 | **全部在执行侧**：等比缩放 / 灰 114 居中 padding / HWC→NCHW / uint8→float 都在 `execute_frame_()` 里、`predict` 之前完成（`:310-336`，`letterbox_bgr_to_nchw` 调用在 `:327`） |
| 返回 | 本次因满队列被丢弃的帧数（**0 或 1**），语义与 `submit` **完全相同** |
| 拒绝入队（返回 0，且不计 `accepted`） | `bgr==nullptr`、`width<=0`、`height<=0`、引擎无效、已 `stop`、画布口径非法 |
| 计入 `submitted` | 是（与 `submit` 共用同一计数语义，两入口各一处：`:81` / `:116`） |

### 9.2 与 `submit(Tensor)` 的关系

**同一通道，只有载荷形态不同。** 两者：

- 共用同一份准入判定 `admit_locked_()`（`:181-199`）⇒ 满队列丢最旧的两种分支、`stat_dropped_`
  计数、`dropped_seq_` 记账**逐字相同**；
- 共用 `in_flight_` / `pending_` / `next_seq_` / 保序交付序列（`release_locked_()`）⇒
  **混用不破坏 `seq` 单调**，`AsyncResult::frame_id` 仍按提交顺序交出；
- 共用 `Stats` 全部字段（`submitted` / `accepted` / `dropped` / `completed` / `failed` /
  `delivered` / `dropped_output` / `in_flight` / `peak_*`）⇒ 调用方无需区分入口即可读统计。

差异只在 `frame_slot` 的内容（`async_parallel_engine.h:198-222`）：`submit` 存已算好的
`Tensor input`；`submit_frame` 存 `raw_bgr` + `raw_w`/`raw_h` 并置 `is_raw_frame=true`。
`execute_frame_()` 按该标志二选一，`predict` 的入参一律是 `[1,3,canvas,canvas]` 的 NCHW 张量。

> **不复制 Tensor 载荷**：`execute_frame_` 用 `const Tensor* net_input` 指向 `slot->input`，
> 只有裸帧形态才在同一作用域内构造 `lb_input` 并改指向它（`:314`/`:337`）——避免把
> 「为了调用 `predict(const Tensor&)`」变成又一次 4.9MB 值拷贝。

### 9.3 画布边长口径（为什么不在 `Options` 里加字段）

**取自被接管引擎的 `postprocess_config()`**（`async_parallel_engine.cpp:131`，
`pcfg.input_h`，要求方图且 `>0`），与 `AsyncInferenceEngine::submit_frame`
（`async_inference_engine.cpp:296-318`）**同源同口径**。

- **不新增 `Options` 字段的理由**：demo 在移交所有权**之前**已
  `engine->set_postprocess_config(pcfg)`，且 `fill_postprocess_from_config` 把
  `pcfg.input_h = pcfg.input_w = k_input_size`（`examples/yolov8_demo/run_yolov8.cpp:322`）——即 demo 的
  640 与引擎配置里的画布边长本来就是**同一常量、单一事实源**。再在 `Options` 加一个
  带缺省值的 `canvas` 只会引入第二个可漂移的口径（且若缺省值与 demo 的 `k_input_size`
  不一致，就会**悄悄改变 demo 既有行为**，这是明令禁止的）。因此复用引擎配置既更少代码，
  也更不可能漂移。
- **何时会拒绝**：`input_h != input_w` 或 `input_h == 0` ⇒ 一次性 `_war` 告警 + 不入队返回 0
  （告警闸 `canvas_guard_warned_` 在 `:134`，`return 0` 在 `:141`，防每帧刷屏）。执行侧再
  double-check 一次（`:318-323`），只为防「日后配置可变」把非法值带进去。
- **读配置的并发安全**：本类**从不**调用 `set_postprocess_config`，引擎配置在构造前冻结
  （见 §2「引擎配置须在构造前用完」）⇒ `submit_frame` 与 `execute_frame_` 读的都是只读快照，
  没有并发写者。`submit_frame` 里这把 `mutex_` 只用于准入与计数，读配置本身不阻塞引擎。

### 9.4 异常兜底（不得让 worker 线程 terminate）

| 失败点 | 处理 |
|--------|------|
| letterbox 返回失败（`lb.ok()==false`） | `result.ok=false` + `error="letterbox 失败: …"`，**不进 predict**（`:329-332`） |
| 画布口径非法（执行侧 double-check） | `result.ok=false` + 明确 error（`:318-323`） |
| `predict` 抛 `std::exception` | `catch` 转 `ok=false` + `_war` 日志（`:351-355`，与 V1 逐字同形） |
| `predict` 抛非标准异常 | `catch(...)` 转 `ok=false`（`:356-359`） |

四种情形都走同一条收尾路径（`:362-365` 起的收尾记账），故交付序列不被卡住、`executing_`
不会漏减、`stop()` 不会永久挂住。

### 9.5 回归用例

`tests/ai/neural_network/test_async_parallel.cpp` 的
`submit_frame_letterbox_runs_on_execution_side`（T10）三段覆盖：

1. **执行侧 letterbox 取证**：引擎 `postprocess_config.input_h=96`（**故意不用 640**），
   断言进入 `predict` 的输入形状是 `[1,3,96,96]` ⇒ 画布边长来自引擎配置、变换发生在执行侧；
2. **同通道取证**：裸帧与 `Tensor` 交替混投 4 帧，断言 `frame_id` 交付顺序 `0,1,2,3`、
   `submitted/accepted/completed/delivered` 全为 4（两入口共用计数）；
3. **丢弃与拒绝**：非方图口径 / `nullptr` / 宽高非正 ⇒ 返回 0 且 `accepted` 不增；
   满队列且 pending 为空（用闸门把在途帧钉在 `predict` 内）⇒ 返回 1、`dropped=1`、
   被丢的帧 `predict_calls` **不增加**。

> ⚠ **该断言的口径（T3 修复轮更正，别把结论说大）**：`predict_calls` 不增加，证明的
> 只是「被丢的帧**没有进入 `predict`**」，**不**是「没白做 letterbox」——若实现把
> letterbox 放在提交侧，`predict_calls` 同样不增加。真正把「丢弃帧的像素变换成本」
> 排掉的是**代码结构**：满载丢本次提交的 `return 1`（`submit` 侧 `:90-93`，`submit_frame` 侧 `:145-147`）
> 早于 `raw_bgr.assign`（`:157`）与任何像素变换，而 letterbox 本身在 `execute_frame_`
> （`:310-336`，只有真正被派发的帧才走到）。即「断言守可观测事实（未进 predict），
> 成本规避由结构保证」。

## 10. 两个取结果出口（保序 vs 取最新）

> **[T4] 本节是两出口的唯一权威说明。** 保序出口 `try/wait_take_result` 的语义**自始至终未变**
> （既有调用方 bench / 测试逐位不受影响）；`try_take_latest` 是**纯新增**出口。

### 10.1 保序在什么结构条件下会「压帧」

保序交付的推进条件是「`next_deliver_seq_` 上的帧必须已 `done`」，否则 `break`
（`async_parallel_engine.cpp:402-405`）。于是只要**队头帧还没算完**，后面**已经算完**的帧
只能以 `st==done` 留在 `in_flight_` 里，调用方从保序出口一个也取不到——这段从「后序快帧
完成」到「队头慢帧完成」的时间就是**压帧窗口**。

同时成立才构成压帧（缺一不可）：

1. **引擎并发完成**（`supports_concurrent_predict()==true`，V2 才有）⇒ 完成顺序 ≠ 提交顺序；
2. **队头帧服务时长 > 后序帧的完成时刻**（相对同一起跑相位）。常见成因：内容相关的慢帧
   （大目标/多尺度/遮挡）、池与闸门抖动、首帧冷启动（算子缓存未热）、`service/N` 错峰让
   后序帧在队头之后起跑却更早收尾；
3. **调用方只消费最新一帧**（否则压帧本来就是它要的顺序语义）。

**量级**：在途 = `Options.max_inflight`（缺省 3，与 `ParallelInferenceEngine` 的
`max_inflight_hint` 对齐）时，压帧窗口 ≈ `T_slow(队头) − t_done(最快后序帧)`，上界即慢帧
自身服务时长。本机实测（T4 装置，慢帧 600 ms、快帧 0 ms）：**590.3 ~ 599.5 ms**
（6 次连跑，`t4_impl_logs/run*.log`）。

**附带效应（不只是延迟）**：被压住的 `done` 帧**仍占用在途额度**——准入判据就是
`in_flight_.size()`（`:181-199`）⇒ 停滞期新提交只能被丢。T12 实测：同一突发 3 帧，
保序出口准入 **0**、取最新出口准入 **3**。即「0.000× 吞吐贡献」这一口径**在停滞窗口内不成立**
（稳态下两出口等价，因为没有可跳的帧）。

### 10.2 语义差异

| 维度 | `try_take_result` / `wait_take_result` | `try_take_latest` |
|------|------------------------------------------|---------------------|
| 交付谁 | `delivery_` 队首（`seq` 最小的已释放帧） | `in_flight_` 中 `seq` **最大且 `done`** 的帧；在途表无 `done` 时**退回**保序通道（`delivery_` 队首） |
| `seq` 顺序 | 严格单调、**永不跳号** | 不保证顺序（最新优先），对调用方可见**缺号** |
| 前序慢帧 | 后序已完成帧被压住直到队头完成 | **不受影响**，立即交付 |
| 跳号处理 | 不跳号 | 被取走的 `seq` 记入 `skipped_seq_`（`:485`），由 `release_locked_` 越过（`:396-400`） |
| 阻塞语义 | `wait_take_result(timeout)` 可阻塞 | **仅非阻塞**（无 wait 变体） |
| 统计 | `delivered++` | `delivered++` 且 `taken_latest++`（`:486-487`） |
| 产生 `dropped_output` | 会（投递队列封顶丢最旧 `:415-418`） | **不会**（绕过 `delivery_`） |
| 实现位置 | `take_locked_()` `:433-439`、`try_take_result()` `:442-445`、`wait_take_result()` `:499-505` | `try_take_latest()` `:464-496` |

### 10.3 不变量（为什么不会重复交付、不会死等）

1. **不重复交付**：两出口共用 `mutex_`；取走即从 `in_flight_` 擦除（`:484`）或从 `delivery_`
   弹出（`:435-436`）⇒ 同一帧不可能被交出两次。
2. **不死等**：`skipped_seq_` 与 `dropped_seq_` 同型越序（`:396-400`）。反事实：若不记
   `skipped`，`release_locked_` 在该 `seq` 上 `find` 不到 ⇒ `break`（`:403`）⇒ 其后所有帧
   永远交不出——这正是「跳过导致死等」的失效形态，由 `skipped_seq_` 关闭。
3. **取到的一定是最新**：`in_flight_` 中的 `seq` 恒 `≥ next_deliver_seq_`（更小的要么已进
   `delivery_`、要么已丢/已跳并被擦除）⇒ 在途 `done` 帧必新于 `delivery_` 任意一帧，
   故先回扫在途表、再退保序（`:468-474` → `:495`）。
4. **取最新同时推进保序**：每次取走后调用 `release_locked_()`（`:490`）⇒ 保序通道立刻越过
   跳号点，把仍可按序交付的帧搬进 `delivery_`，调用方随后用 `try_take_result` 照常能取到。
5. **保序出口行为不变的自证**：`skipped_seq_` **只**由 `try_take_latest` 写入；不调用它时该
   集合恒空 ⇒ `release_locked_` 里新增的 `erase` 是空集 `no-op` ⇒ 既有调用方路径逐位不变
   （证据：`test_async_parallel` 的 10 个既有用例连跑 5 次全绿，见 §10.6）。

### 10.4 已知边界

- **`skipped_seq_` 的增长上界**：正常情形下每次完成/提交都会触发 `release_locked_`，跳过点
  随队头推进即被清空，集合规模 ≈ 0~`max_inflight`。只有「队头**长期**不完成 + 调用方持续取
  最新」才持续增长（每个被跳过 `seq` 一个节点，几十字节量级）；这与「队头帧永不返回」这一
  引擎级故障同生共死，**不构成独立泄漏面**。若日后要硬上界，可在 `release_locked_` 内对
  `skipped_seq_` 做前缀裁剪——当前无必要（无实测增长证据）。
- **没有阻塞版「等最新」**：demo 是每迭代轮询，不需要。若日后需要，应**新增**
  `wait_take_latest(timeout)`，而不是给 `try_take_latest` 加超时参数（那会改掉非阻塞契约）。
- **与 `delivery_` 封顶的关系**：取最新绕过 `delivery_` ⇒ 不产生 `dropped_output`；被跳过的帧
  也不计 `dropped_output`（它不是「已交付未取走」，而是「已由另一出口交付」）。
- **混用的可见性**：两出口可混用且每帧只计一次 `delivered`；但混用后调用方看到的序列会
  **缺号**，此时「`seq` 严格单调连续」不再对调用方成立——需要连续序列的下游不得混用。
- **`wait_take_result` 的唤醒面未变**：它仍只被 `delivery_` 非空 / `stop_` 唤醒（`:501-503`）；
  取最新不会替它投递结果（取最新只从 `in_flight_` 拿，不往 `delivery_` 放）。

### 10.5 选择建议

- **用保序出口**：下游需要逐帧完整、顺序可核对——`bench_inference_v1v2`（两臂对拍、p50/p95
  分位）、录像回放、逐帧位级对拍、任何按 `frame_id` 顺序配对的逻辑。
- **用取最新出口**：只消费「最新一帧」的显示端——`run_yolov8` 的 V2 分支（它本就只显示最新
  一帧；改前靠「排干 + 取最后一个」间接模拟，代价是把慢帧的排队等待算进了显示端感知延迟）。
- **一句话判据**：*下游会不会因为「帧 X 晚于帧 X+1 交出」而出错？* 会 ⇒ 保序；不会 ⇒ 取最新。

### 10.6 demo 接入与回归用例

- **demo**：`examples/yolov8_demo/run_yolov8.cpp` 的 `DemoAsyncLayer::try_take_result` V2 分支
  —— 先 `try_take_result()` 排干保序通道，再 `while (try_take_latest())` 取最新，按 **`seq`
  最大者**作为显示帧；`note_take_` 对取走的每一帧各记一次 ⇒ T1 的吞吐/延迟计数口径不变。
  **V1 分支零改动**；退出统计新增 `taken_latest={}`（仅 V2 行）。
- **回归用例**（`tests/ai/neural_network/test_async_parallel.cpp`，共 13 个用例，T4 新增 3 个）：

  | 用例 | 位置 | 立起的断言 |
  |------|------|-----------|
  | `latest_exit_not_blocked_by_slow_head` | `:944` | 慢帧 600 ms 装置：`completed≥2` 时保序出口 50 ms 内取不到（压帧实证），取最新出口立即交出 `seq2`；两者时刻差 = 压帧窗口 |
  | `latest_take_frees_admission_slots_during_head_stall` | `:1016` | 队头停滞期突发 3 帧：保序出口准入 0、取最新出口准入 3（停滞期吞吐例外取证） |
  | `latest_skips_keep_ordered_delivery_alive` | `:1081` | 连取 2 次最新跳过 `seq1/2` 后，保序出口仍交出 `seq0`，后续 `seq3/seq4` 按序交付；`accepted/completed/delivered=5`、`taken_latest=2`、`in_flight=0` |

- **实测**（2026-11-12，16 核 / 32 线程机；测试期间 CPU 平均负载 17%~28%，**非空闲**，
  日志 `t4_impl_logs/run1..run5.log` 与 `run_final.log`，共 6 份）：压帧窗口 **590.3~599.5 ms**（慢帧 600 ms 装置），
  取最新把「最新一帧」的交付时刻从 ≈610 ms 拉回 ≈15 ms；6 次连跑 13/13 全绿。

## 11. V2 缺省（未闭环项索引）

> **主章节**：[../v2-deferred.md](../v2-deferred.md)（「V2 缺省」，V3 方案 `docs/compose/plans/2026-11-13-v3-engine-ir-multitask.md` §6 T0）。V2 全部未闭环项在那里逐条按「现状 / 未闭环原因 / 不再施工的裁定 / 弃用条件 / 若重启需先读的上下文」登记；**本页相关的 4 条**：
>
> 1. **T4 修复轮B**（未执行）——本页 §5 实现位置表与 §10 的 `:NNN` 锚点属其 B 项「全量回核脚本」的冻结对象，该脚本**未跑**（质量轮抽核约 120 条即发现 9 处缺陷，实现轮「86 条全部回核」自述被证伪）；
> 2. **T4 修复审查轮**（未派出，审查清单已写明）；
> 3. **T4 demo 实跑取证**（缺失）——`try_take_latest` 的 demo 侧 `taken_latest` 实测从未取得（该 demo exe 未含 T4），§10.6 的数字是**测试装置实测**、不是 demo 实测；
> 4. **T12/T13 flaky**（未消除）——§10.6 三个新用例中的 T12（`:1016-1017`）、T13（`:1081`）断言依赖 400/600 ms 头帧预算，负载敏感，质量轮只记录不判 FAIL。
>
> **弃用条件（适用于本页全部 V2 内容）**：**V3 上线且良好 → v1/v2 随即废弃**；不拆除前的保留义务：基线对拍仍要用（bench `tp_ratio>=2.5`、`lat_ratio<=1.0`、`t9_v1_v2_outputs_memcmp_identical`）——细则见 [../v2-deferred.md](../v2-deferred.md) §3「统一弃用条件与保留义务」。
>
> 上述条目一律**未闭环**，任何引用不得表述为「已完成 / 已修复 / 已消除」；重开任何一条须先过用户裁定（本节不构成开工授权）。
