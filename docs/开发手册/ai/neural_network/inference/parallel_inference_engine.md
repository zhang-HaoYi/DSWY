# parallel_inference_engine

> **模块文件**：`include/AI/neural_network/inference/parallel_inference_engine.h` + `src/AI/neural_network/inference/parallel_inference_engine.cpp`
> **职责**：V2 并行推理引擎——**单引擎 + 单套算子对象 + 单份只读权重**，每个在途帧拥有独立的张量路由与执行状态；每算子 `forward` 期间持**使用守卫**、输出以句柄交接；帧内 inter-op 走**既有**全局线程池；DAG 节点声明 `num_subtasks` 并把**算子内 GEMM 并行**接进推理路径（不达目标时显式退化并计数，绝不静默）。
> **相关手册**：[inference_engine.md](./inference_engine.md)（V1 定锚语义：三处强制同步）、[async_parallel_engine.md](./async_parallel_engine.md)（3 帧在途 / 保序交付 / 丢最旧）、[infer_rev.md](./infer_rev.md)（rev 只经初始化参数、缺省 V1）、[post_processor.md](./post_processor.md)（解码仍留在调用线程）、[core/gemm.md](../core/gemm.md)（GEMM 行块并行与 intra-op 提示）、[runtime/dag_node.md](../runtime/dag_node.md)（`num_subtasks` 语义）、[runtime/dag_builder.md](../runtime/dag_builder.md)（`BuildOptions::declare_intraop_subtasks`）
> **日期**：2026-11-02（T4a 第 2 子轮）

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 并发模型（方案 C5）](#2-并发模型方案-c5)
- [3. 帧内 inter-op 与驱动线程](#3-帧内-inter-op-与驱动线程)
- [4. 算子内并行：num_subtasks → intra-op 提示 → gemm_mt](#4-算子内并行num_subtasks--intra-op-提示--gemm_mt)
- [5. API 参考](#5-api-参考)
- [6. V1/V2 对拍口径（方案 C3）](#6-v1v2-对拍口径方案-c3)
- [7. 基准两档节奏与断言口径](#7-基准两档节奏与断言口径)
- [8. 能力边界与显式退化](#8-能力边界与显式退化)
- [9. 实现位置（file:line）](#9-实现位置fileline)
- [10. 已知边界与后续](#10-已知边界与后续)

## 1. 模块定位

| 维度 | V1 `InferenceEngine` | V2 `ParallelInferenceEngine` |
|------|----------------------|------------------------------|
| 前向调度 | 调用线程内**逐算子串行**（拓扑序 for 循环） | 每帧一个驱动循环；互不依赖的就绪节点**投全局线程池**，驱动线程自己也执行一个（work-sharing） |
| 张量路由 | 单个 `TensorRouter`（裸 `std::map`，入口无条件 `clear()`） | **每帧一个独立 `TensorRouter`**（`FrameState` 内） |
| 并发 predict | 不安全（`supports_concurrent_predict()==false`，`AsyncParallelEngine` 压到 1） | 安全（`==true`），帧间流水线重叠 |
| 算子内并行 | 无（`num_subtasks` 恒 0） | 节点声明 `num_subtasks` → 线程局部 intra-op 提示 → `gemm()` 走 `gemm_mt` |
| 输出归属 | 路由表的 `Tensor` 值拷贝 | 同左；GPU 结果以 `shared_ptr<rhi::buffer>` 句柄交接（引用计数保活） |
| 解码位置 | 调用线程 | **调用线程（不变，方案 C1）** |
| 并发上限 | 恒 1 | `Options::max_concurrent_frames`（缺省 4，≥ `AsyncParallelEngine` 的在途 3） |

两臂的输出必须**等价**：同一份 `NetworkConfig` + 同一份权重 + 同一输入时，按**结果级**判据——检测框集合（类别 + 框数 + 坐标）一致，且框坐标/置信度差 ≤1e-5；原始输出逐元素差仅作打印参考、**不设门**（R15③/R17④ 修订；定性见 CONTEXT.md「gemm N/M 余数路径不位级不变」条目）（§6）。

## 2. 并发模型（方案 C5）

### 2.1 单引擎 / 单套算子 / 单份权重

- `build_dag()` 只调一次 `DAGBuilder::build(config, opts)`，**算子对象只创建一套**，权重只在 `load()` 时回填这一套（`load` → `CheckpointIO::load_into(path, dag->operators)`）。
- 多帧共享这套算子，**不复制引擎、不复制权重**（`Parameter` 按值持 `Tensor`，复制算子会连权重一起复制）。
- 结构自证（`tests/ai/neural_network/test_parallel_inference.cpp` 的 `c5_single_engine_single_opset_single_weights`）：并发 3 线程 × 4 轮 predict 前后，`operators()` 的**指针集合不变**、参数元素总数不变、引擎内算子数恒为配置节点数。
  > 峰值内存增量无法在进程内可靠测量（分配器缓存/工作集噪声远大于 yolov8n 约 12MB 的权重），故取可判定、不会被噪声误判的结构断言。

### 2.2 每帧独立的路由与执行状态

现有 `TensorRouter` 是裸 `std::map` 且 `execute_dag_forward_` 入口无条件 `clear()`；`RuntimeScheduler` 的 `st_` 无锁且 ready 全量 drain——**同一引擎多帧共用任一个都会互踩**。V2 因此不复用二者：

```cpp
struct ParallelInferenceEngine::FrameState {     // src/.../parallel_inference_engine.cpp:183
    runtime::TensorRouter router;                 // 本帧独立路由表（每帧新实例）
    std::vector<int> pending_deps;                // 每节点未满足前置数
    std::vector<std::vector<int>> dependents;     // 反向依赖
    std::vector<char> started / done;             // 派发 / 完成标记
    std::deque<int> ready;                        // 就绪节点 FIFO
    std::mutex m; std::condition_variable cv;     // 帧内状态保护
    int outstanding = 0;                          // 未完成节点数（归零 ⇒ 本帧结束）
    bool failed; std::string error;
    std::mutex router_m;                          // 帧内 router 互斥（`:213`，见 §2.2.1）
};
```

静态拓扑（`deps` / `dependents` / `sources`）在 `build_dag` 时算一次并复用；**每帧只新建可变状态**（`run_frame_`，`:589`）。

#### 2.2.1 帧内 router 互斥（修复轮 v2-core-race-fix，问题 1）

「每帧一个独立 `TensorRouter`」只解决**跨帧**互踩，**不解决帧内**：同一帧的多个就绪节点会在不同线程上并发执行（驱动线程内联 1 个 + 池任务若干），而 `TensorRouter` 是两个裸 `std::map`——并发 `store`/`store_compute`（插入会改红黑树结构并再平衡）与并发 `find`（`get`/`has`/`get_as_cpu`/`get_compute`）同时发生即**数据竞争（UB）**。故本帧 router 的**每一次**访问（读与写）都在 `router_m` 内完成（`parallel_inference_engine.cpp:397-411` 的四个小闭包；GPU 直取 `ComputeOutput` 的分支在 `:443-456`）：

| 要点 | 说明 |
|------|------|
| 锁序（唯一、不许反向） | `op_guards_[i]`（算子守卫） → `router_m`（本帧路由）。守卫是**每节点**一把，同一帧两个线程各持不同守卫、最多在 `router_m` 上短暂排队，不成环 ⇒ 无死锁 |
| 与帧状态锁不嵌套 | 节点执行只持 `router_m`；`complete_node_`/驱动循环只持 `frame->m`，没有「同时持两把」的区间 |
| 读路径取值 | `get`/`get_as_cpu` 一律返回值拷贝、`ComputeOutput` 按值拷贝（内部共享 `shared_ptr`），不在锁外长期持有 router 内部引用 |
| 独占点 | 帧开始时写源输入（`:672-676`，尚未派发）、帧结束后收集输出（`:752-772`，`outstanding==0` 时经 `frame->m` 的 release/acquire 边与各节点的 store 同步）⇒ 这两处不必取锁，均已在代码注释里写明 |
| 代价 | CPU 路径是 map 查找 + 张量值拷贝（微秒级）；GPU 路径的 `get_as_cpu` 下载也在锁内（其内部有 compute_context 自己的锁，不回取 `router_m`）。**现势（T5 后）**：DX12 已解除帧级串行（多帧并发、`serial_frames` 恒 0）⇒ 下载持锁期间其它帧可能在 `router_m` 上短暂排队，这是锁粒度代价、不构成帧级串行；仅 GL 后端仍被 `frame_serial_m_` 帧级串行，本就无额外并行度损失（见 §8） |

A/B 实测（同一台机器、office@160、60 帧 × 3 轮、real 档）：**加锁 14.63–15.42 fps vs 去掉锁 14.57 fps** ⇒ 锁本身无可测开销（§7.4 的读数差异来自机器状态，不是本锁）。

### 2.3 每算子使用守卫

算子 `forward` 会写前向结果级缓存（`gpu_input_cache_` / `gpu_output_cache_` / `cached_input_` / `cached_col_` / `gpu_weight_cache_`），两帧同时进同一算子必然踩踏。V2 为**每个节点一把互斥量**（`op_guards_`），节点执行全程持有（含输出交接）：

| 位置 | 说明 |
|------|------|
| `parallel_inference_engine.cpp:374-379` | `try_lock` 先探一次，未抢到即计 `guard_contentions` 再阻塞 `lock()`（观测帧间重叠与等待） |
| `parallel_inference_engine.cpp:368` | `run_node_` 是唯一的节点执行入口；守卫覆盖 `forward` + `router.store/store_compute`（router 访问另经 `router_m`，锁序 `op_guards_ → router_m`，见 §2.2.1） |
| 生成 | `build_dag`（`:326-338`：守卫 `:326-330`、`num_subtasks` 读取 `:334-338`）按节点数创建 `op_guards_`；`declared_subtasks_` 同时取 `DAGNode::num_subtasks()` |

### 2.4 输出以句柄交接

- **GPU**：`gpu::ComputeOutput::gpu` 持 `gpu::GpuTensor`，其内部是 `std::shared_ptr<rhi::buffer>`。节点在守卫内把 `ComputeOutput` 交接进本帧 router（`store_compute`，`:422`/`:460`，经 `router_m`），引用计数保证：**守卫释放后即使另一帧覆写算子成员缓存（`gpu_output_cache_ = ...`），已交接的缓冲仍然有效**。
- **CPU**：交接到 router 的是 `Tensor` 值拷贝（与 V1 同），守卫释放后算子内部 `cached_*` 被覆写也不影响已交接数据。
- 观测：`stats().gpu_handoffs` 统计以句柄交接的 GPU 输出次数。

## 3. 帧内 inter-op 与驱动线程

### 3.1 驱动循环

```
run_frame_(inputs)                                   // parallel_inference_engine.cpp:589
  ├─ 帧级并发门（active_frames_ < max_concurrent_frames，否则阻塞 = 背压）
  ├─ 新建 FrameState，源算子输入存入**本帧** router
  ├─ 若 设备=RHI 且后端=GL → 取 frame_serial_m_（帧级串行，仅 GL；DX12 不取锁，见 §8）
  └─ while (未全部完成):
       取 1 个就绪节点给自己、其余就绪节点 fire-and-forget 投池
       自己执行那 1 个节点（work-sharing：intra-op 只在非池线程上真正生效）
       池任务执行节点 → complete_node_ 派生就绪下游并唤醒驱动线程
```

- 只**提交**不等待：池任务内绝不「提交 + 阻塞等待」（`in_pool_task` 死锁防护，方案明令禁止）。
- **T4c 帧上下文注入**：驱动循环在跑本轮就绪节点**之前**构造
  `core::intraop_frame_context_scope(inflight, ready)`——`inflight` = `active_frames_`
  （引擎当前并发执行中的帧数，`std::atomic` 读，见 `parallel_inference_engine.h`）、
  `ready` = 本轮调度的就绪节点数（`1 + submit.size()`）；投池的节点任务在 lambda 内
  各自再注入一份（线程局部上下文，池 worker 看不到驱动线程的值）。这只是把「在途帧数 /
  就绪节点数」告诉算子内并行宽度决策器（[../core/intraop_scheduler.md](../core/intraop_scheduler.md)
  §5.5），RAII 作用域结束即恢复，不跨池等待、不改 `op_guards_[i] → router_m` 锁序。
- 失败即作废所有未派发节点（`:565-572`），避免 `outstanding` 永不归零而让驱动线程死等。
- 池未初始化 / 驱动线程本身就是池任务（`runtime::in_pool_task()`）⇒ 本帧帧内 inter-op **退化串行**并计 `interop_degraded_frames`；池拒绝提交时节点内联兜底。

### 3.2 为什么需要「非池驱动线程」

`IInferenceEngine::requires_dedicated_driver_thread()`（`i_inference_engine.h`）是第 1 子轮 `supports_concurrent_predict()` 的对称补充：

- V2 的帧内 inter-op 必须在驱动线程上向全局池**提交并等待**；
- 若驱动线程本身是池任务，嵌套「提交 + 等待」会占住 worker 等待无人消化的任务 ⇒ 过载甚至死锁（`runtime::in_pool_task()` 的用途就是让消费方据此回退）；
- 故 V2 声明 `true`，`AsyncParallelEngine` 据此改用**专用帧线程**执行 `predict`（`async_parallel_engine.cpp:56-62,176-202`，线程生命期 `live_driver_threads_` 由 `stop()`/析构等待归零 `:383`）。未声明的引擎（V1/自定义）仍走原池任务路径，行为与第 1 子轮逐位不变。

### 3.3 池复用

**绝不** `init()` 线程池（进程内只能 init 一次，重复抛异常；`core_threads==0` 会降级为 1）。`DAGBuilder`/`RuntimeScheduler` 的既有 `is_initialized` 判定负责首次初始化；V2 只在运行期读池。

## 4. 算子内并行：num_subtasks → intra-op 提示 → gemm_mt

### 4.1 接线三段

| 段 | 位置 | 内容 |
|----|------|------|
| ① 节点声明 | `runtime/dag_builder.cpp:103-116,589-607` | `BuildOptions::declare_intraop_subtasks=true` 时，为含 GEMM 的算子（conv2d / conv_bn_silu / c2f / sppf / detect_head / dense）`set_num_subtasks(cap)`；其余声明 0。**缺省 false ⇒ `num_subtasks` 恒 0，V1 与训练链零变化（C1）** |
| ② 帧执行器置提示 | `parallel_inference_engine.cpp:382-383` | `core::intraop_subtask_scope hint(declared_subtasks_[idx])` 包住该节点整个 `forward`（线程局部） |
| ③ GEMM 消费 | `core/gemm.cpp:159,229-233,332-335` | `gemm()` 在提示 >1 时改走 `gemm_mt`；`gemm_mt` 把提示作为**并行宽度上限**（`nt = min(pool.core_threads, hint)`） |

### 4.2 算术一致性（C3 ≤1e-5 的实现依据）

`gemm_mt` 按 **M 行块**切分，块边界取微核 M 的整数倍，块体调用与单线程入口**同一份** `gemm_with_impl`：每行点积的 K 循环顺序、N 余数标量序、alpha/beta 行局部后处理、微核对齐判定全部不变，只有「何时算」变了 ⇒ **mt 与 st 逐位一致**（不是「误差在容差内」）。固定累加顺序的具体含义：

- 每个输出元素的累加顺序恒为 `k = 0 … K-1` 的单链，块间**没有**归约（行块互不相交）；
- 因而不存在「分块归约顺序」这种会改变浮点结果的自由度；
- `test_parallel_inference.t5_gemm_intraop_hint_bit_exact` 直接断言提示开/关两次 `gemm` 输出**逐位相等**；`test_gemm_mt` 另有 mt-vs-st 对拍网。

### 4.3 退化（不静默）

- 池任务上下文（`in_pool_task()`）：`gemm_mt` 自动回落单线程（嵌套防过载），V2 计 `stats().intraop_degraded_nodes`；
- 规模不足（`M*N*K < 64³`）、池未初始化、`MYLIB_GEMM_MT=0`：同属 `gemm_mt` 既有三层回退；
- 观测面：`core::get_intraop_gemm_stats()` 给出 `parallel_calls`（真的并行了）/ `fallback_calls` / `peak_blocks`。

## 5. API 参考

```cpp
#include "AI/neural_network/inference/parallel_inference_engine.h"
// 命名空间：AI::neural_network::inference
```

| 接口 | 说明 |
|------|------|
| `explicit ParallelInferenceEngine(Options opts = {})` | DAG 模式（与 V1 默认构造对齐）：随后 `build_dag` + `load` + `set_*` |
| `ParallelInferenceEngine(const std::vector<OperatorConfig>& ops, Options opts = {})` | 线性链模式（与 V1 构造签名对齐）；无 DAG 分支可并行 ⇒ 逐算子串行 |
| `Options{ max_concurrent_frames=4, intraop_subtasks=0, enable_interop=true }` | 帧并发上限 / 算子内并行宽度（0 = `max(1, 硬件并发 / 帧上限)`）/ 帧内 inter-op 开关（关 = 整帧串行，用于对照与诊断） |
| `Stats stats() const` | 帧级 / 节点级 / 守卫 / 句柄 / 退化统计（见 §5.2） |
| `size_t intraop_subtasks() const` | 实际生效的算子内并行宽度 |
| `bool built()` / `bool linear_mode()` | 已构建 DAG / 线性链模式 |
| `build_dag / forward / forward_dag / predict / predict_batch / detect / postprocess / save / load / set_postprocess_config / set_training / set_device / device / operators` | 与 `IInferenceEngine` 契约一一对应；**语义与 V1 同**（解码仍在调用线程） |
| `bool supports_concurrent_predict() const override` | 恒 `true`（每帧独立 router + 每算子守卫） |
| `bool requires_dedicated_driver_thread() const override` | 恒 `true`（见 §3.2） |

### 5.1 使用示例

```cpp
inference::NetworkConfig cfg = /* ... */;
auto engine = inference::create_inference_engine(inference::InferRev::V2);  // 或直接构造
engine->build_dag(cfg);
engine->load(ckpt_path);
engine->set_postprocess_config(post_cfg);

// 3 帧在途 + 保序交付：外层用 AsyncParallelEngine（会改用专用帧线程）
inference::AsyncParallelEngine async(std::move(engine),
                                     inference::AsyncParallelEngine::Options{3});
async.submit(frame_tensor, frame_id);
auto r = async.wait_take_result(std::chrono::milliseconds(100));
```

### 5.2 `Stats` 字段

| 字段 | 含义 |
|------|------|
| `frames` / `frames_failed` | 进入引擎的帧数 / 失败帧数 |
| `peak_concurrent_frames` / `max_concurrent_frames` | 同时在引擎内推进的帧数峰值 / 配置上限 |
| `node_executions` | 节点执行总次数 |
| `interop_node_tasks` / `inline_node_executions` | 投到全局池的节点任务数 / 驱动线程内联执行的节点数 |
| `peak_nodes_in_flight` | 引擎内同时执行的节点数峰值（**>1 即帧内 inter-op 生效**） |
| `guard_contentions` | 算子守卫被占、本帧等待的次数 |
| `gpu_handoffs` | 以 `shared_ptr<rhi::buffer>` 句柄交接的 GPU 输出次数 |
| `interop_degraded_frames` | 帧内 inter-op 退化为串行的帧数（池任务 / 池未就绪 / 开关关闭） |
| `intraop_degraded_nodes` | 算子内并行因池任务上下文回落的节点数 |
| `serial_frames` | 帧级串行的帧数——**仅 GL 后端**累计（DX12 恒 0；T5 后 RHI 不再整体串行，见 §8） |
| `intraop_subtasks` / `max_inflight_hint` | 生效的算子内并行宽度 / 帧并发上限（便于与 `AsyncParallelEngine::max_inflight` 对齐） |

## 6. V1/V2 对拍口径（方案 C3）

`tests/ai/neural_network/test_parallel_inference.cpp`（合成确定性小图，无外部资产）：

| 用例 | 断言 |
|------|------|
| `c3_v1_v2_outputs_and_boxes_match` | 3 个随机种子 × 3 次重复：V1 与 V2 同输入下**原始输出逐元素最大绝对差 ≤1e-5**、**检测框集合（类别 + 框数 + 坐标 + 置信度）≤1e-5**、且框数 >0（防「全零空跑」） |
| `c5_single_engine_single_opset_single_weights` | 并发 3 线程 × 4 轮后算子指针集合/参数元素总数不变；`peak_concurrent_frames ≥2`、`peak_nodes_in_flight ≥2` |
| `t3_interop_degradation_and_intraop_effective` | 关 inter-op ⇒ `interop_degraded_frames==帧数`、`interop_node_tasks==0`、`inline_node_executions==节点数`；同帧 `intraop_gemm_stats().parallel_calls > 0` |
| `t4_async_parallel_keeps_v2_concurrent` | `AsyncParallelEngine×V2` 的 `peak_concurrent ≥2`（不再压到 1）；对照 `AsyncParallelEngine×V1` 的 `peak_concurrent ==1` |
| `t5_gemm_intraop_hint_bit_exact` | 提示开/关的 `gemm` 输出**逐位相等**，且 `parallel_calls>0`、`peak_blocks≥2` |
| `t6_frame_isolation_concurrent_equals_serial` | 并发 3 线程各 2 帧的检测框与串行基线 ≤1e-5（每帧独立 router 的证据） |
| `t7_multibranch_concurrent_stress` | 多分支 DAG（1 stem + 4 支路 × 2 层 conv + 4 输入 detect_head，共 10 节点）压力：4 线程 × 6 帧 × 3 轮 = 72 帧在飞，每帧与**串行基线**逐元素 ≤1e-5、失败数 = 0、`interop_node_tasks>0`、`peak_nodes_in_flight ≥2`；90s 看门狗超时以非零码退出（死锁不静默挂住 CI） |

**两臂权重来源**：测试先对 V2 填确定性权重并 `CheckpointIO::save` 落临时检查点，再用 `v1.load(path)` 回填 V1 ⇒ 两臂权重逐字节相同（`V1::operators()` 在 DAG 模式返回空表，不能直接改）。

**本轮实测**（Release / CPU / AVX-512 / 硬件并发 32）：9 帧对拍，输出最大绝对差 `0.000`、框坐标最大差 `0.000`，累计框数 900（**逐位一致**，比 ≤1e-5 的契约更强）。

## 7. 基准两档节奏与断言口径

目标：`tests/ai/neural_network/bench_inference_v1v2.cpp`（可执行目标 + ctest 短跑自检 `bench_inference_v1v2_smoke`）。

### 7.1 两档节奏

| 档 | 参数 | 用途 |
|----|------|------|
| **真实到达间隔** | `--interval-us N`（缺省 3000µs，非 0；`bench_inference_v1v2.cpp:160`） | **结论以本档为准**。投帧按相机周期，在途满时先取结果（背压），使在途恒 = `max_inflight` ⇒ 测到的是**容量**而不是被「丢最旧」或到达率钳住的数字 |
| **零间隔** | `--interval-us 0` | **只作下限观察**。submit 背靠背、**不背压** ⇒ 满队列丢最旧真实发生，`dropped` 有值；不据此判红绿 |

### 7.2 断言（仅在 `--assert` 且 `--frames ≥20` 时启用；完整验收留最终质量轮）

- 真实档：`throughput(V2) / throughput(V1) ≥ 2.5`；
- 单帧延迟（在途恒 1，p50）：`latency(V2) ≤ latency(V1)`。

短跑模式（`--frames < 20` 或未加 `--assert`）打印 `[BENCH-SHORT]` 并返回 0：只证明框架两臂两档跑通。

### 7.3 必须打印的内容

- CPU 档：`backend=CPU`、`hw_concurrency`、`pool_core_threads`、`simd_gemm`（实际选中的 GEMM 实现）；
- GPU 档：`backend=RHI(<后端名>)`、`adapter`（`device_info.device_name`）、`driver`（DXGI `CheckInterfaceSupport(ID3D12Device)` 取 UMD 版本；取不到打 `unknown`）、**`debug_layer`（T5 R10：D3D12 调试层三态 ON/OFF/未知，探测方式见 [../../rhi/command_queue.md](../../rhi/command_queue.md) §7.4；`--device rhi` 启动即初始化计算上下文使设备侧探测生效）**；
- 逐臂状态行：`[BENCH-ARM-STATE] graph=… tier=… arm=V1|V2 debug_layer="…"`（T5 R11：同进程两臂同状态；**ON ⇒ 2.5×/单帧断言标注「测量无效（带调试层）」并跳过、两臂数字同时作废**；两臂状态不一致同样不判；阈值不改，状态门只决定判不判）；计时轮另打逐臂**设备自证**行 `[BENCH-ARM-STATE] graph=… tier=… arm=V1|V2 device="RHI|CPU"`（T5 设备接线修复：`device` 取 `engine->device()` 实值——`--device rhi` 接线成功 ⇒ `RHI`、缺省 ⇒ `CPU`；任一臂实测与请求设备不一致 ⇒ `[BENCH-VERDICT] 测量无效（设备未接线）`，2.5×/单帧断言跳过；`bench_inference_v1v2.cpp:1084-1088`）；
- 两臂数字：`throughput_fps / latency_avg|p50|p95 / dropped / elapsed_ms`，以及 `[BENCH-RATIO]` 比值行。

### 7.4 实测（真实 yolov8n；CPU=AMD Ryzen 9 9955HX 16C/32T、AVX-512、池 32 线程、V2 帧并发上限 4、intraop 自动=8、interop 开、CPU 后端）

正式协议：预热 ≥10 帧（每轮计时前再丢 6 帧消除重建引擎的冷启动）、**200 帧 × 3 轮取中位数**、在途 3、real 档间隔 3000µs；单帧延迟另成档（在途 1）。下表数字来自 2026-11-02 21:34 那次正式采样（`--assert` 同轮）：

| 场景 | V1 | V2 | 比值 |
|------|----|----|------|
| **real · office@160**（配对产物，主判据图） | 5.98 fps / 帧 p50 166.7ms | 17.23 fps / 帧 p50 172.5ms | **2.883×** ✅ |
| **real · official@160**（官方直出） | 5.98 fps / p50 166.5ms | 17.21 fps / p50 172.3ms | **2.878×** ✅ |
| real · synthetic@96（**仅对照**，参数 40 万） | 65.08 fps / p50 12.6ms | 153.14 fps / p50 15.6ms | 2.353× |
| real · office@640（**诊断档**，10 帧 × 3 轮，非正式协议） | 0.38 fps（2632ms/帧） | 0.94 fps（p50 2647ms） | 2.486× |
| **latency · office@160**（在途 1；e2e p50 为判据） | e2e p50 167.1ms | e2e p50 174.1ms | **1.042× FAIL** |

- **吞吐**：真实模型档在途 3 → **2.883× / 2.878× ≥ 2.5× PASS**（断言阈值未动，见 §7.2）。合成图只作对照，不据其下结论。
- **单帧延迟 FAIL 的归因**：延迟档按缺省 `intraop=auto(8)` 测出 e2e p50 比 **1.042**（V2 慢 4.2%），同档 `--intraop 1` 复测 **e2e p50 比 0.998（吞吐比 1.001）** ⇒ 差值来自**算子内并行（池开销/多帧争核）**，不是 V2 的结构性更慢；该档阈值为「V2 ≤ V1」，因此按 FAIL 登记（阈值不放宽，是否对「在途 1」免开 intra-op 待用户裁定）。
- **`v2_interop=0`（重要）**：真实模型档三轮统计里 `v2_interop` **恒 0**、`v2_peak_nodes=3` ⇒ **帧内 inter-op 一次都没触发**（yolov8n 的 DAG 近似链式，每次只有 1 个节点就绪），`2.883×` 全部来自**帧级流水线**（3 帧在飞）；帧内并行只在合成多分支图（`t7_multibranch_concurrent_stress` / `test_parallel_inference`）上被验证。**不要**把 2.883× 归因于帧内并行。
- **读数依赖机器状态（务必带日期引用）**：同一协议在 2026-11-02 22:20（修复轮 v2-core-race-fix 复测）为 **2.151× / 2.173×**（V1 6.91–6.95 fps、V2 15.0 fps）——两臂反向变化（V1 反而快了 15%、V2 慢了 13%），A/B 已排除代码原因：**去掉 `router_m` 锁 = 14.57 fps**、**改回「先跑完全部 V1 轮次」= 14.93 fps** 与加锁的 14.9–15.4 fps 同级 ⇒ 差异来自当期机器状态（后台进程占核 / 单核与全核频率不同），不是 V2 回归。引用比值时必须同时记录日期与机器负载。
- **调优 knob**（不达 2.5× 时先调这里，不动断言）：`--intraop`（算子内宽度）、`--max-frames`（引擎帧并发上限）、`--max-inflight`（方案口径固定 3，改它属协议变更需用户裁定）、基准图深度/均衡度。

## 8. 能力边界与显式退化

| 情形 | 行为 | 观测 |
|------|------|------|
| 设备=**RHI**（DX12） | **T5 后解除帧级串行**：帧入口 acquire `compute_shader_dispatcher` 多帧槽 → 每帧一次 `begin_batch→end_batch_submit` + 按帧 fence 等待 + 缓冲池在途帧 epoch 回收；DetectHead 多输入 `get_as_cpu_multi` 合并读回。帧内 inter-op **不因 RHI 关闭**（F 收口裁定=覆盖路线：多槽批状态 + 每线程绑定态 + 槽互斥 + 线程私有 fence 等待事件保障，证据用例 `test_v2_dx12_parallel`） | `stats().serial_frames`（DX12 恒 0）、`set_device(RHI)` 一条 `_log` |
| 设备=**RHI**（GL 后端） | **仍帧级串行**（`frame_serial_m_`：GL 单上下文线程亲和、并发正确性未验，T6 挂起） | `stats().serial_frames`（仅 GL 累计） |
| 驱动线程是池任务 | 帧内 inter-op 退化串行（绝不嵌套「提交+等待」） | `stats().interop_degraded_frames` |
| 池未初始化 | 同上（不 `init` 池） | 同上 |
| 算子内并行在池任务内 | `gemm_mt` 回落单线程 | `stats().intraop_degraded_nodes` + `intraop_gemm_stats().fallback_calls` |
| 池拒绝提交（极端） | 节点内联兜底，不丢节点 | `inline_node_executions` 增长 |
| GL 后端 | 不支持（上下文线程亲和）；按方案 T6 在工厂层退化为 V1，本轮不接线 | — |
| 帧在飞时析构 | **未定义行为**（调用方必须先停止一切 predict，与 `AsyncParallelEngine` 的「配置须在构造前完成」同一口径） | — |

## 9. 实现位置（file:line）

| 语义 | 位置 |
|------|------|
| Options / Stats / 能力声明 | `include/AI/neural_network/inference/parallel_inference_engine.h` |
| 构造（帧上限归一 + intraop 宽度推导 + 就绪日志） | `src/.../parallel_inference_engine.cpp:220-235` |
| `build_dag`：单套算子 + `BuildOptions::declare_intraop_subtasks` + 静态拓扑预计算 + 守卫创建 | `:271-352`（守卫 `:326-330`，`num_subtasks` 读取 `:334-338`） |
| `run_node_`：每算子守卫 / intra-op 提示 / 与 V1 成对同构的节点体 / 句柄交接 | `:368-532`（守卫 `:375`，intra-op 提示 `:383`，router 访问闭包 `:397-411`，**T5 DetectHead 合并读回** `:487-511`） |
| `complete_node_`：完成记账、派生就绪、失败作废未派发节点 | `:538-583`（失败作废 `:565-572`） |
| `run_frame_`：帧级并发门、**T5 帧级 GPU 作用域（槽/批/epoch）**、每帧 `FrameState`、驱动循环、投池（TLS 槽继承）、RHI 串行判定（仅 GL）、输出收集 | `:589-800`（作用域 `:634-649`，投池槽继承 TLS 绑定 `:729`、投池块 `:720-739`，`out_detect_deps` 合并读回 `:775-797`） |
| `forward` / `forward_dag` / `predict` / `predict_batch` / `detect` | `:806-1105` |
| `stats()` | `:1111-1129` |
| **帧内 router 互斥**（问题 1 修复） | `FrameState::router_m` `:213`；四个访问闭包 `:397-411`；GPU 直取 `ComputeOutput` 块 `:443-456`；帧首写源输入（独占，无需锁）`:672-676` |
| intra-op 提示 API（gemm 侧） | `include/AI/neural_network/core/gemm.h`（hint 段）、`src/.../core/gemm.cpp:159-240,332-335` |
| 节点 `num_subtasks` 声明 | `src/.../runtime/dag_builder.cpp:103-116,589-607` |
| 专用帧线程（AsyncParallelEngine 侧） | `src/.../inference/async_parallel_engine.cpp:56-62,176-202,381-385` |
| 工厂 V2 分支 | `src/.../inference/inference_factory.cpp:26-31` |

## 10. 已知边界与后续

- **T5 已在 DX12 真并行**：每帧一次批提交、合并读回（`get_as_cpu_multi`）、按帧 fence 与 buffer epoch 回收均已落地，V2 在 RHI(DX12) 下多帧并发（`serial_frames` 恒 0）；仅 GL 后端仍帧级串行并计入 `serial_frames`（T6 挂起，见 §8）。
- **在途 3 的 2.5× 余量很小**（流水线上限 2.57×）：最终质量轮若仍不达标，可调的是调度（在途深度需用户裁定、基准图深度、intra-op 宽度、守卫交接开销），**不是断言**。
- **帧内 inter-op 的粒度是节点**：单节点算子（如一次大 conv）内部只有 intra-op 一条并行来源；T4b 写算子内多线程内核后，`num_subtasks` 会接上更细的分块。
- **并发与压力覆盖**：确定性时序（多线程并发 + 多帧）+ **多分支 DAG 并发压力用例**（`t7_multibranch_concurrent_stress`：4 支路 × 2 层、72 帧在飞、与串行基线对拍、90s 死锁看门狗）已入库；**长时间 soak / 随机抢占**仍留后续。
- **帧内 router 已是「锁保护的裸 map」**：正确性靠 `router_m` 而非数据结构本身。若日后要把 router 换成并发容器或「节点局部槽 + 帧锁合并」（方案 B），必须同步复核 §2.2.1 的锁序与 `run_node_` 的四处访问点。
- **`detect()` 的元数据来源与 V1 不同**（V1 取共享 router 的上一次前向残留；V2 取**本帧**实际产出的尺度特征）——更准，且首次调用即有值；解码口径不变。
