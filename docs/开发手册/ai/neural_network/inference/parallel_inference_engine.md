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
- [11. V2 缺省（未闭环项索引）](#11-v2-缺省未闭环项索引)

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
struct ParallelInferenceEngine::FrameState {     // src/.../parallel_inference_engine.cpp:178
    runtime::TensorRouter router;                 // 本帧独立路由表（每帧新实例）
    std::vector<int> pending_deps;                // 每节点未满足前置数
    std::vector<std::vector<int>> dependents;     // 反向依赖
    std::vector<char> started / done;             // 派发 / 完成标记
    std::deque<int> ready;                        // 就绪节点 FIFO
    std::mutex m; std::condition_variable cv;     // 帧内状态保护
    int outstanding = 0;                          // 未完成节点数（归零 ⇒ 本帧结束）
    bool failed; std::string error;
    std::mutex router_m;                          // 帧内 router 互斥（`:208`，见 §2.2.1）
};
```

静态拓扑（`deps` / `dependents` / `sources`）在 `build_dag` 时算一次并复用；**每帧只新建可变状态**（`run_frame_`，`:880-1105`）。

#### 2.2.1 帧内 router 互斥（修复轮 v2-core-race-fix，问题 1）

「每帧一个独立 `TensorRouter`」只解决**跨帧**互踩，**不解决帧内**：同一帧的多个就绪节点会在不同线程上并发执行（驱动线程内联 1 个 + 池任务若干），而 `TensorRouter` 是两个裸 `std::map`——并发 `store`/`store_compute`（插入会改红黑树结构并再平衡）与并发 `find`（`get`/`has`/`get_as_cpu`/`get_compute`）同时发生即**数据竞争（UB）**。故本帧 router 的**每一次**访问（读与写）都在 `router_m` 内完成（`parallel_inference_engine.cpp:441-460` 的五个小闭包；GPU 直取 `ComputeOutput` 的分支在 `:529-542`）：

| 要点 | 说明 |
|------|------|
| 锁序（唯一、不许反向） | `op_guards_[i]`（算子守卫） → `router_m`（本帧路由）。守卫是**每节点**一把，同一帧两个线程各持不同守卫、最多在 `router_m` 上短暂排队，不成环 ⇒ 无死锁 |
| 与帧状态锁不嵌套 | 节点执行只持 `router_m`；`complete_node_`/驱动循环只持 `frame->m`，没有「同时持两把」的区间 |
| 读路径取值 | `get_as_cpu` 一律返回值拷贝、`ComputeOutput` 按值拷贝（内部共享 `shared_ptr`），不在锁外长期持有 router 内部引用。<br>**[T3] 唯一例外：源节点输入改用引用**（见 §2.2.2）——依据是「源输入在帧首由本帧独占写入、帧内无 erase/clear、容器是节点式 `std::map`」，三条缺一不可 |
| 独占点 | 帧开始时写源输入（`:963-964`，尚未派发）、帧结束后收集输出（`:1060-1104`，`outstanding==0` 时经 `frame->m` 的 release/acquire 边与各节点的 store 同步）⇒ 这两处不必取锁，均已在代码注释里写明 |
| 代价 | CPU 路径是 map 查找 + 张量值拷贝（微秒级）；GPU 路径的 `get_as_cpu` 下载也在锁内（其内部有 compute_context 自己的锁，不回取 `router_m`）。**现势（T5 后）**：DX12 已解除帧级串行（多帧并发、`serial_frames` 恒 0）⇒ 下载持锁期间其它帧可能在 `router_m` 上短暂排队，这是锁粒度代价、不构成帧级串行；仅 GL 后端仍被 `frame_serial_m_` 帧级串行，本就无额外并行度损失（见 §8） |

A/B 实测（同一台机器、office@160、60 帧 × 3 轮、real 档）：**加锁 14.63–15.42 fps vs 去掉锁 14.57 fps** ⇒ 锁本身无可测开销（§7.4 的读数差异来自机器状态，不是本锁）。

#### 2.2.2 源节点输入的免拷贝（T3）

**改动**：源算子分支（`deps.empty()`）原先经 `router_cpu_value()` **值返回**取输入，
即一次整张量拷贝——@640 输入是 `[1,3,640,640]` ≈ **4.9MB**。T3 改为取引用，
与 V1 逐字同形（V1：`inference_engine.cpp:320` `const Tensor& input = router.get(name)`）。

| 项目 | 改前 | 改后 |
|------|------|------|
| 闭包 | `router_cpu_value(n)` → `Tensor`（值） | `router_cpu_ref(n)` → `const Tensor*`（`:457-460`） |
| 使用点 | `const Tensor input = router_cpu_value(name);` | `const Tensor& input = *router_cpu_ref(name);`（`:502`） |
| 每次源节点的 4.9MB 拷贝 | 1 次 | **0 次** |

**为什么返回指针而不是引用**：引用的生存期不超过闭包体的锁作用域，而调用方需要的是
「解锁**后**仍然可用」的地址。返回 `const Tensor*` 把「取址在锁内、使用在锁外」这一事实
直接写在签名上；解引用点只有一处（`:502`）。闭包内只有一次 `map::find`，锁粒度不变。

**为什么安全（四条，缺一不可）**：

| # | 依据 | 位置 |
|---|------|------|
| ① 容器类型 | `TensorRouter::tensors_` 是 **`std::map`**（节点式容器）。插入/删除**其它键**只改指针链接与再平衡，**不搬动已有元素** ⇒ 指向本元素的指针/引用在其它条目插入后仍有效。若换成 `unordered_map`（rehash 搬元素）或不连续容器，此写法立即失效 | `include/AI/neural_network/runtime/tensor_router.h:62` |
| ② 独占写入 | 源输入在**帧首**由本帧独占写入，那时本帧还没有任何节点在跑 ⇒ 该条目的写入与本次读取不重叠（代码注释已写明「独占访问，不必取 router_m」） | `parallel_inference_engine.cpp:963-964`（`frame->router.store`）、手册 §2.2.1 的「独占点」行 |
| ③ 本键再次写入的时机 | 本分支 forward 成功后才 `router_store(name, fwd.value())`（写成既有元素的新值，不重建节点），**晚于**引用的全部使用点 | `:518` vs `:502`（使用点） |
| ④ 无 erase/clear | 本帧路径上**没有**对 router 的 `erase`/`clear`。`TensorRouter::erase_cpu`（`tensor_router.cpp:160`）与 `clear()`（`:166`）只被训练路径（`dag_trainer.cpp`）与 V1（`inference_engine.cpp:258`）调用，**本文件零调用点**（本文件里的 `.clear()` 只作用于 `op_guards_`/`frame->ready`/detect 配置列表） | 代码检索结论 |
补充：名字未命中时 `get` 返回函数内 `static const Tensor empty`（`tensor_router.cpp:11`），
C++11 起 magic-static 初始化线程安全 ⇒ 指针不会指向析构中的对象（源节点恒有输入，实际不触发）。

**为什么不「锁内取引用后立即在锁内 forward」**：那会把整帧的节点执行串行化在 `router_m` 上
（代价远超一次拷贝），与帧内 inter-op 的设计目标直接冲突。故本例是「在锁外使用」，
安全性由上面四条兜住，而不是靠延长锁作用域。

**回退条件（改这里前必读）**：若日后 ① 把 `tensors_` 换成 `unordered_map`/`flat_map`，
或 ② 在帧内路径引入对 router 的 `erase_cpu`/`clear`，或 ③ 出现第二个写同一键的节点，
则**必须**把 `:502` 改回值拷贝（或改为「锁内取引用后立即使用」）。
> 这三条回退条件**也已写进代码**（`parallel_inference_engine.cpp:487-498` 的
> 「⚠ 回退条件」段，就在 `:502` 使用点的正上方），并同时写明「本写法**没有运行期断言**，
> 也刻意不加（会进热路径）：正确性完全由结构性前提保证」。代码与本节必须同改。

### 2.3 每算子使用守卫

算子 `forward` 会写前向结果级缓存（`gpu_input_cache_` / `gpu_output_cache_` / `cached_input_` / `cached_col_` / `gpu_weight_cache_`），两帧同时进同一算子必然踩踏。V2 为**每个节点一把互斥量**（`op_guards_`），节点执行全程持有（含输出交接）：

| 位置 | 说明 |
|------|------|
| `parallel_inference_engine.cpp:419-423` | `try_lock` 先探一次（`:419`），未抢到即计 `guard_contentions`（`:421`）再阻塞 `lock()`（观测帧间重叠与等待） |
| `parallel_inference_engine.cpp:407` | `run_node_` 是唯一的节点执行入口（`:407-795`）；守卫覆盖 `forward` + `router.store/store_compute`（router 访问另经 `router_m`，锁序 `op_guards_ → router_m`，见 §2.2.1） |
| 生成 | `build_dag`（`:352-363`：守卫 `op_guards_` 清空+重建 `:352-355`、`num_subtasks` 读取 `:359-363`）按节点数创建 `op_guards_`；`declared_subtasks_` 同时取 `DAGNode::num_subtasks()` |

### 2.4 输出以句柄交接

- **GPU**：`gpu::ComputeOutput::gpu` 持 `gpu::GpuTensor`，其内部是 `std::shared_ptr<rhi::buffer>`。节点在守卫内把 `ComputeOutput` 交接进本帧 router（`store_compute`，`:508`/`:546`，经 `router_m`），引用计数保证：**守卫释放后即使另一帧覆写算子成员缓存（`gpu_output_cache_ = ...`），已交接的缓冲仍然有效**。
- **CPU**：交接到 router 的是 `Tensor` 值拷贝（与 V1 同），守卫释放后算子内部 `cached_*` 被覆写也不影响已交接数据。
- 观测：`stats().gpu_handoffs` 统计以句柄交接的 GPU 输出次数。

## 3. 帧内 inter-op 与驱动线程

### 3.1 驱动循环

```
run_frame_(inputs)                                   // parallel_inference_engine.cpp:880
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
- 失败即作废所有未派发节点（`:858`），避免 `outstanding` 永不归零而让驱动线程死等。
- 池未初始化 / 驱动线程本身就是池任务（`runtime::in_pool_task()`）⇒ 本帧帧内 inter-op **退化串行**并计 `interop_degraded_frames`；池拒绝提交时节点内联兜底。

### 3.2 为什么需要「非池驱动线程」

`IInferenceEngine::requires_dedicated_driver_thread()`（`i_inference_engine.h`）是第 1 子轮 `supports_concurrent_predict()` 的对称补充：

- V2 的帧内 inter-op 必须在驱动线程上向全局池**提交并等待**；
- 若驱动线程本身是池任务，嵌套「提交 + 等待」会占住 worker 等待无人消化的任务 ⇒ 过载甚至死锁（`runtime::in_pool_task()` 的用途就是让消费方据此回退）；
- 故 V2 声明 `true`，`AsyncParallelEngine` 据此改用**专用帧线程**执行 `predict`（`async_parallel_engine.cpp:57`、`:251-279`，线程生命期 `live_driver_threads_` 由 `stop()`/析构等待归零 `:497`）。未声明的引擎（V1/自定义）仍走原池任务路径，行为与第 1 子轮逐位不变。

### 3.3 池复用

**绝不** `init()` 线程池（进程内只能 init 一次，重复抛异常；`core_threads==0` 会降级为 1）。`DAGBuilder`/`RuntimeScheduler` 的既有 `is_initialized` 判定负责首次初始化；V2 只在运行期读池。

## 4. 算子内并行：num_subtasks → intra-op 提示 → gemm_mt

### 4.1 接线三段

| 段 | 位置 | 内容 |
|----|------|------|
| ① 节点声明 | `runtime/dag_builder.cpp:103-116,588-608` | `BuildOptions::declare_intraop_subtasks=true` 时，为含 GEMM 的算子（conv2d / conv_bn_silu / c2f / sppf / detect_head / dense）`set_num_subtasks(cap)`；其余声明 0。**缺省 false ⇒ `num_subtasks` 恒 0，V1 与训练链零变化（C1）** |
| ② 帧执行器置提示 | `parallel_inference_engine.cpp:427` | `core::intraop_subtask_scope hint(declared_subtasks_[idx])` 包住该节点整个 `forward`（线程局部） |
| ③ GEMM 消费 | `core/gemm.cpp:186` / `:229` / `:327` | `gemm()` 在提示 >1 时改走 `gemm_mt`；`gemm_mt` 把提示作为**并行宽度上限**（`nt = min(pool.core_threads, hint)`） |

### 4.2 算术一致性（C3 ≤1e-5 的实现依据）

`gemm_mt` 按 **M 行块**切分，块边界取微核 M 的整数倍，块体调用与单线程入口**同一份** `gemm_with_impl`：每行点积的 K 循环顺序、N 余数标量序、alpha/beta 行局部后处理、微核对齐判定全部不变，只有「何时算」变了 ⇒ **mt 与 st 逐位一致**（不是「误差在容差内」）。固定累加顺序的具体含义：

- 每个输出元素的累加顺序恒为 `k = 0 … K-1` 的单链，块间**没有**归约（行块互不相交）；
- 因而不存在「分块归约顺序」这种会改变浮点结果的自由度；
- `test_parallel_inference.t5_gemm_intraop_hint_bit_exact` 直接断言提示开/关两次 `gemm` 输出**逐位相等**；`test_gemm_mt` 另有 mt-vs-st 对拍网。

### 4.3 退化（不静默）

- 池任务上下文（`in_pool_task()`）：`gemm_mt` 自动回落单线程（嵌套防过载），V2 计 `stats().intraop_degraded_nodes`；
- 规模不足（`M*N*K < 64³`）、池未初始化、`MYLIB_GEMM_MT=0`：同属 `gemm_mt` 既有三层回退；
- 观测面：`core::get_intraop_gemm_stats()` 给出 `parallel_calls`（真的并行了）/ `fallback_calls` / `peak_blocks`。

### 4.4 宽度与在途帧数解耦（T2，2026-11-08）

**旧式（T2 之前）**：`intraop_subtasks == 0` 时 `intraop_subtasks_ = hw / max_concurrent_frames`
（本机 `32/4 = 8`）。缺省 `max_concurrent_frames = 4`，而真实在途（`AsyncParallelEngine::
max_inflight`，`async_parallel_engine.h:78`）恒 3 ⇒ 「声明 4 实际 3」的 8 核恒定浪费；
更关键的是**每帧宽度被静态砍到 1/4**，导致单帧前向变慢，而 V1/V2 的帧级并行度本来就相同 ⇒
V2 反比 V1 慢（方案 §0/§2 的诊断）。

**新式（T2 起）**：

| 项 | 取值 | 位置 |
|----|------|------|
| 声明宽度 | **物理并行度**：优先 `thread_pool.core_threads`（池已初始化时），退化到 `std::thread::hardware_concurrency()`，再退化到 1 | `parallel_inference_engine.cpp:219-242` |
| 缺省帧并发上限 | **3**（与 `AsyncParallelEngine::Options::max_inflight` 对齐，消除「声明 4 实际 3」） | `include/AI/neural_network/inference/parallel_inference_engine.h:72-106` |
| 实际块数 | 由 `core::intraop_scheduler` 的负载预算**动态收缩**，且按在途帧数分摊：`budget = clamp((池线程数 − load_effective) / max(1, 在途帧数), 1, hint)` | `core/intraop_scheduler.cpp` 的 `decide_intraop` ③ |

**分工原则**：这里只声明**上限**（「一行代码理论上能占几条线程」），「这一次到底切几块」交给
决策器按真实负载与被分摊后的预算决定。声明得宽 + 预算收得紧，比在构造期静态砍窄更接近最优：
静态砍窄对「在途 1 帧」的情形是纯损失（那时本可以吃满全核）。

**缺省对齐的意义**：`max_concurrent_frames` 影响帧级并发门（`parallel_inference_engine.cpp`
的 `active_frames_ < opts_.max_concurrent_frames`）与 RHI 帧槽请求数；它没有理由比真实在途大。
直接调用方确实要多帧时，显式传更大的值即可（缺省只对「不传 Options」生效，
`DemoAsyncLayer` 对 V2 正是走缺省）。

**C1 不受影响的理由**：V1 走 `InferenceEngine`，它自己的 32 路提示在
`inference_engine.cpp:517` 声明（一行未改），且 V1 从不经过本引擎的 `Options` / `build_dag`。
`build_dag` 的 `declare_intraop_subtasks` 缺省仍为 `false` ⇒ V1 的 `num_subtasks` 恒 0。

## 5. API 参考

```cpp
#include "AI/neural_network/inference/parallel_inference_engine.h"
// 命名空间：AI::neural_network::inference
```

| 接口 | 说明 |
|------|------|
| `explicit ParallelInferenceEngine(Options opts = {})` | DAG 模式（与 V1 默认构造对齐）：随后 `build_dag` + `load` + `set_*` |
| `ParallelInferenceEngine(const std::vector<OperatorConfig>& ops, Options opts = {})` | 线性链模式（与 V1 构造签名对齐）；无 DAG 分支可并行 ⇒ 逐算子串行 |
| `Options{ max_concurrent_frames=3, intraop_subtasks=0, enable_interop=true }` | 帧并发上限 / 算子内并行宽度（0 = **物理并行度**：优先池的 `core_threads`，池未初始化时退化到 `std::thread::hardware_concurrency()`；**不再除以帧上限**，见 §4.4）/ 帧内 inter-op 开关（关 = 整帧串行，用于对照与诊断） |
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
| `t4_async_parallel_keeps_v2_concurrent` | `AsyncParallelEngine×V2` 的 `peak_concurrent ≥2`（不再压到 1）与引擎侧 `peak_concurrent_frames ≥2`；对照 `AsyncParallelEngine×V1` 的 `peak_concurrent ==1`。**该用例的图用测试装置专用源算子 `test_slow_conv2d`（固定 300ms 服务时长）**，使「3 帧必然重叠」成为结构性事实——机理与被压住的 flaky 见 [async_parallel_engine.md](./async_parallel_engine.md) §7 的「错峰派发与极短服务时长的耦合」条 |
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
- 逐臂状态行：`[BENCH-ARM-STATE] graph=… tier=… arm=V1|V2 debug_layer="…"`（T5 R11：同进程两臂同状态；**ON ⇒ 2.5×/单帧断言标注「测量无效（带调试层）」并跳过、两臂数字同时作废**；两臂状态不一致同样不判；阈值不改，状态门只决定判不判）；计时轮另打逐臂**设备自证**行 `[BENCH-ARM-STATE] graph=… tier=… arm=V1|V2 device="RHI|CPU"`（T5 设备接线修复：`device` 取 `engine->device()` 实值——`--device rhi` 接线成功 ⇒ `RHI`、缺省 ⇒ `CPU`；任一臂实测与请求设备不一致 ⇒ `[BENCH-VERDICT] 测量无效（设备未接线）`，2.5×/单帧断言跳过；`bench_inference_v1v2.cpp:1084-1089`）；
- 两臂数字：`throughput_fps / latency_avg|p50|p95 / dropped / elapsed_ms`，以及 `[BENCH-RATIO]` 比值行。

### 7.4 实测

#### 7.4.1 T2 之前的历史采样（真实 yolov8n；CPU=AMD Ryzen 9 9955HX 16C/32T、AVX-512、池 32 线程、V2 帧并发上限 4、intraop 自动=8、interop 开、CPU 后端）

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

> ⚠ **上表数字是 T2 之前的（宽度 = 8）**。T2 把宽度解耦为物理并行度（32）后，
> 这些数字不再代表当前行为，**引用时必须注明「T2 前」**；T6 会按正式协议重采。
> 保留它们的价值：作为「V1 各档 p50 的改动前基线」（C1 的 ≤2% 复测需要一个参照）。
> T2 后的实测见 §7.4.2。

#### 7.4.2 T2 之后（2026-11-08，同一台机器；**intraop 自动 = 32**）

**取证方式（关键）**：把改动前后的 bench **各编成一份二进制**（`bench_t2_old.exe` /
`bench_t2_new.exe`，同一份 bench 源码，只差库层），**紧邻着交替跑**，而不是跨时段比两次运行
——后者受机器状态影响可达 2 倍（§7.4.1 已记录 2.151× vs 2.883× 的前车之鉴）。

采样条件（**不是**正式协议，仅供 T2 的功能自证与 C1 复测；T6 会用 200 帧×3 轮重采）：
`--graphs office --tiers real,latency,intraop --frames 60 --latency-frames 60 --rounds 1
--warmup 12 --round-warmup 6 --input-hw 320`，两二进制紧邻交替各跑 2 轮。

> ⚠ **机器状态警告**：本轮采样的后半段机器负载从 11% 升到 31%，**同一二进制**的
> V1 帧 p50 在 565ms / 850ms / 908ms 之间跳（run-to-run 噪声远大于被测量的差异）。
> 因此下表给的是**同一时段内紧邻 A/B 的成对数**，且 C1 结论以「多重证据」为准
> （见下方三重证据），不靠单一数字。

| 指标 | T2 前（intraop=8） | T2 后（intraop=32） | 变化 | 判据 |
|------|------------------|--------------------|------|------|
| 引擎声明宽度（`[BENCH-GRAPH] intraop_effective=`） | 8 | **32** | — | 质量门①：= 物理并行度 ✅ |
| **latency · V1 帧 p50**（低负载时段，紧邻 A/B） | 567.200 ms | **565.797 ms** | **−0.25%** | C1：≤2% ✅ |
| **latency · V1 e2e p50**（同上） | 566.927 ms | **564.527 ms** | **−0.42%** | C1 ✅ |
| latency · V1 帧 p50（高负载时段，3×3 交替的中位数） | 908.403 ms | **876.580 ms** | **−3.5%** | 方向为「V2 侧更快或持平」，无退化 |
| **latency · V2 e2e p50**（低负载时段） | 544.274 ms | **544.403 ms** | +0.02% | 质量门④：V2 ≤ V1 ✅ |
| real 吞吐比 V2/V1 | 2.887× | 2.875× | 持平 | ≥2.5× ✅ |
| V2 单帧前向 @640 | 2207.7 ms | 2214.2 / 2183.4 ms | 持平 | 质量门④ ✅ |
| **`peak_inflight_blocks`（office@320）** | （无此字段） | **30**（T2 修复轮复测）/ 30~31（T2 实现轮） | — | 质量门②：≤ **`cap_inflight`=池线程数−1=31** ✅（**不用 32**，见下条） |
| **`peak_inflight_blocks`（synthetic，**踩坑档**）** | （无此字段） | 首版 **37**（❌超订）→ 加硬门后 **31** | — | 见 §7.4.3 |
| `load_effective_peak` | （无此字段） | 6.00~8.00（T2 实现轮）；**1.00**（T2 修复轮 P2-1 复位后，office intraop 档） | — | 前者含跨档累计，后者为本档独立值；判 C6 **两者都不可用**（见 §5.6） |
| load 峰值：无帧上下文 / 在途1 / 在途2 / 在途3+ | — | 0.00 / 1.00 / 0.00(n=0) / 0.00(n=0)（`--tiers intraop`，本档只在途 1 ⇒ 2/3+ 档结构性无样本） | — | 见 `core/intraop_scheduler.md` §5.6 的判读纪律；**多帧档须看 `--tiers real`/demo**。旧表 0.00/1.00/2.00/8.00 的 2/3+ 值是**跨档污染**（P2-1）产物，已作废 |

**C1 的三重证据**（这张表只是第三重，不是唯一）：

1. **代码面**：`git diff` 不含 `inference_engine.cpp` / `async_inference_engine.cpp`；
   V1 的 32 路提示（`inference_engine.cpp:517`）一行未改。
2. **机制面**：V1 的 worker 是普通 `std::thread`、从不注入帧上下文 ⇒
   `frame_context_inflight()==0` ⇒ 预算式的除数为 `max(1,0)==1` ⇒ 与 T2 前逐字等价。
   单测 `idle_load_recovers_immediately_from_instant` 的 `idle` 档直接断言这一点。
3. **数据面**：上表 V1 帧 p50 **−0.25%、e2e p50 −0.42%**（低负载时段）与 **−3.5%**
   （高负载时段中位数）——两次都**没有变慢**；
   `test_parallel_inference.t9_v1_v2_outputs_memcmp_identical` 全绿
   （V1/V2 输出 **memcmp 逐位一致**）。

**@640 也在同一档（但噪声更大，只作旁证）**：`--input-hw 640 --frames 16` 连跑 3 轮，
改动前后 V1 帧 p50 的中位数 2317.9 → 2335.3 ms（**+0.75%**，在 ≤2% 内，但同一二进制的
run-to-run 噪声本身就有 ~14%（2647/2317/2307），故 @640 只作旁证）。
V2 单帧 @640：2207.7（T2 前）→ 2214.2/2183.4（T2 后），无退化。

**intraop 成对档（质量门⑤）**：`intraop=1` 与 `intraop=N` 两臂都有结果。
bench 的 wide 臂在 T2 后按「与引擎同源」的推导取 **32**（`pool.core_threads()`）：
`intraop=1` p50 538.110 / `intraop=32` p50 542.911 ⇒ `frame_p50_v2_over_base=1.009`、
`throughput_v2_over_base=0.961`。即**在途 1 帧时把宽度顶到 32 没有净收益**
（p95 还差 25%），这与 §6「@160 上 32 核也快不起来」的既有结论一致——
宽度解耦的价值在于让**多帧在飞**时每帧不再被静态砍窄，而不是让单帧无脑吃满全核。

#### 7.4.3 T2 的**实测踩坑记录**：为什么「决策前预留」还不够（必须加原子硬门）

这是本轮最重要的负面发现，**不要**在后续任务里被「已经做了决策前预留」误导：

- **首版实现**：`decide_intraop` 算出 `blocks` 后**无条件** `g_inflight_blocks += blocks−1`
  再返回（即方案 §6 T2 ① 的字面要求）。
- **实测结果**：`--graphs synthetic --tiers real,zero,latency,intraop` 档
  **`peak_inflight_blocks=37 > pool_threads=32`，`oversubscribed=1`**，连跑 3 次都是 37。
  ⇒ **C6 质量门不通过**。
- **根因**：③ 读 `current_load()` 与 ⑦ 预留之间仍有 TOCTOU 窗口。两个线程可以都读到
  「池还很空」、各自算出 ≈31 块，然后先后 `fetch_add` ⇒ 合计溢出。
  **把「读+预留」放进同一把锁也救不了**：负载是决策的**先验**，预算用旧负载算出，
  两个决策在时间上重叠时必然都以为自己独占池。
- **修复**：把裁决从「决策前的**估值**」换成「预留时的**原子事实**」——
  `reserve_inflight_blocks(want, cap)` 在 CAS 循环里「读占用 → 算剩余 → 只占得下多少」，
  `blocks` 按实际拿到的额度收缩；一块都拿不到 ⇒ `blocks=1 + load_saturated`。
  `run_intraop_decided` 侧改为**只收缩不扩张**（扩张会绕过硬门重新引入超订）。
- **效果**：同一档 `peak=31 / oversubscribed=0`，连跑 3 次稳定；office@320 `peak=30~31`。
  ⇒ `peak_inflight_blocks ≤ 池线程数` 成为**结构性保证**，C6 可被直接断言。

**方法论教训**：本项质量门的判据（`peak_inflight_blocks ≤ pool_threads`）之所以有价值，
正是因为它**证否了方案原文的字面实现**。若当时仍按旧判据「`load_effective` 均值 ≥2」
（32 线程机上太易满足，budget≈29 也算「压低」），这个超订会被完全掩盖。

#### 7.4.4 T2 质量轮的 4 条缺陷与本修复轮的处理（2026-11-08）

| 编号 | 缺陷 | 处理 | 位置 |
|---|---|---|---|
| **P1-1**（致命） | `g_inflight_blocks` **负向漂移**：`nominal_width_context()` 分支不预留就返回 `blocks≥2`，随后 run 无条件 `sub(dispatched)` | 回收量改为 `keep=min(pending,dispatched)`，`surplus` 派发前退回，净回收 ≡ `pending`；`sub_inflight_blocks` 加 CAS 钳位 + debug 断言 | `core/intraop_scheduler.cpp:959-968`、`:323-347` |
| **P1-2**（C6 指示器结构性恒 0） | `oversubscribed` 用 `peak > pool_threads`（32），而 `cap = threads−1 = 31` ⇒ 恒不报警 | 打印 `cap_inflight`；判据改 `peak > cap_inflight`；保留旧判据作对照；新增 `selftest_*_at_cap_plus1` 自检 + 非结构性证据（`peak_concurrent_frames` / `demand_frames_x_blocks` / `demand_vs_pool`） | `bench_inference_v1v2.cpp` 的 `[BENCH-INTRAOP-FLIGHT]` 行 |
| **P2-1**（跨档污染） | `get_intraop_sched_stats()` 是进程累计，全文件无 `reset_intraop_sched_stats()` | `run_intraop_tier` 开头复位（理由见 `core/intraop_scheduler.md` §6.7） | 同上，`run_intraop_tier` 入口 |
| **P2-4**（锚点/数字陈旧） | 四处：§9 锚点、§5.2.1 旧时序行号、`run_yolov8.cpp` 函数头注释、分档数字两处互相矛盾 | 已全部按实测与现码更新 | 见下 |

**P1-1 的实跑前后对照**（`MYLIB_INTRAOP=0 --graphs synthetic --tiers intraop`）：
`load_instant` **−24304 → 0**，`load_mean` 0.00 → 1.00；
`peak_inflight_blocks` 两版均 0（该档 env 关闭、无并行为预期）。
**正常模式不回归**：`--graphs office --tiers intraop` 修复后 `peak_inflight_blocks=30`、
`cap_inflight=31`、`oversubscribed=0`（与修复前 30~31 一致）；`test_intraop_scheduler` 9/9。

**P1-2 的指示器自证**：`[BENCH-INTRAOP-FLIGHT]` 新增两个自检列，用**同一条判据表达式**
代入「刚好溢出 1 块」的形态（`peak = cap+1 = pool_threads`）：
`selftest_new_at_cap_plus1=1`（新判据报警）、`selftest_old_at_cap_plus1=0`（旧判据漏报）
⇒ 结构性恒 0 已被消除；正常运行 `oversubscribed=0` 且 `peak=30 ≤ cap=31` 自洽。

**P2-4 四处清单**（**2026-11-11 T8/S1-b r2 复核时按脚本实测重列**）：① 本文件 §9 的
`run_intraop_decided` 早退回收 → 实际 `:900-911`（`sub_inflight_blocks(take_pending_reservation())`
在 `:907`）、T2 P1-1 回收点 → 实际 `:959-968`（+ 下溢保护 `:323-347`）；②
`core/intraop_scheduler.md` §5.2.1 的
`run_intraop_decided:664-665` 已标「T2 之前的时序，现已不存在」并给出当前累加点；
③ `examples/yolov8_demo/run_yolov8.cpp` 函数头注释（原称「没有 load_effective 聚合字段 /
复算快照」）已改为「T2 起有该字段、照实打印」，`intraop_scheduler.h:253-330`（该结构实测范围）；
④ 分档数字统一为实测：两处 §5.6 / §7.4.2 现写 `0.00 / 1.00 / 0.00(n=0) / 0.00(n=0)`
（`--tiers intraop` 只在途 1，2/3+ 档结构性无样本），旧「0/1/3/7」与「0/1/2/8」均作废
（皆为 P2-1 跨档污染产物）。

## 8. 能力边界与显式退化

| 情形 | 行为 | 观测 |
|------|------|------|
| 设备=**RHI**（DX12） | **T5 后解除帧级串行**：帧入口 acquire `compute_shader_dispatcher` 多帧槽 → 每帧一次 `begin_batch→end_batch_submit` + 按帧 fence 等待 + 缓冲池在途帧 epoch 回收；DetectHead 多输入 `get_as_cpu_multi` 合并读回。帧内 inter-op **不因 RHI 关闭**（F 收口裁定=覆盖路线：多槽批状态 + 每线程绑定态 + 槽互斥 + 线程私有 fence 等待事件保障，证据用例 `test_v2_dx12_parallel`） | `stats().serial_frames`（DX12 恒 0）、`set_device(RHI)` 一条 `_log` |
| 设备=**RHI**（GL 后端） | **仍帧级串行**（`frame_serial_m_`：GL 单上下文线程亲和、并发正确性未验，T6 挂起） | `stats().serial_frames`（仅 GL 累计） |
| 驱动线程是池任务 | 帧内 inter-op 退化串行（绝不嵌套「提交+等待」） | `stats().interop_degraded_frames` |
| 池未初始化 | 同上（不 `init` 池） | 同上 |
| 算子内并行在池任务内 | `gemm_mt` 回落单线程 | `stats().intraop_degraded_nodes` + `intraop_gemm_stats().fallback_calls` |
| 池拒绝提交（极端） | 节点内联兜底，不丢节点 | `inline_node_executions` 增长 |
| **continuation 判据不满足**（Option 关 / 池任务 / RHI / 非叶子 / 非 conv2d） | 走**逐字未变**的原同步 `forward()` 路径 | `stats().continuation_fallbacks`（判据满足但提交退同步）/ 完全不计（判据不满足） |
| **continuation 提交期异常**（`submit_lightweight` 抛出） | 该块**在当前线程内联补跑**，保证 `remaining` 必达 0 | `stats().continuation_inline`、`get_intraop_continuation_stats().inline_blocks` |
| **continuation 拿不到 ≥2 块额度** | 退同步：`finish_forward_async` 把算子缓存 move 回去，再走原 `forward()`（与「从未尝试」等价） | `stats().continuation_fallbacks`、`blocked_no_quota` |
| GL 后端 | 不支持（上下文线程亲和）；按方案 T6 在工厂层退化为 V1，本轮不接线 | — |
| 帧在飞时析构 | **未定义行为**（调用方必须先停止一切 predict，与 `AsyncParallelEngine` 的「配置须在构造前完成」同一口径） | — |

### 8.1 算子内 continuation（T8 / S1-b，2026-11-10）

**它解决什么**：旧同步块执行器是「提交块 1..N-1 投池 + 调用线程干块 0 + 逐个
`token.get()` 等齐」，两个结构性后果：① 驱动线程在并行段被占住，同帧其它就绪节点排在
自己后面；② 块额度 all-or-nothing（`reserve_inflight_blocks`）⇒ 先到帧一次吃掉 31 块，
后到帧 `granted==0` ⇒ 整帧单线程（@640 实测 2632ms vs 355ms，慢 7.4×）。

**形态**：叶子 conv2d 节点改走 `Conv2dOperator::begin_forward_async` +
`core::run_intraop_blocks_async`。驱动线程**只提交块、不干活、不等待**；最后一块在池线程
上触发 `on_complete` → `finish_forward_async` → 交 router → `complete_node_(executed=true)`
推进 DAG。

**启用判据（全部满足才异步，缺一不可）**：

```cpp
opts_.enable_intraop_continuation          // 引擎 Option，缺省 false 灰度
  && !::runtime::in_pool_task()            // F3 死锁闸，绝不能删
  && device_ == compute::compute_device::CPU
  && deps.size() == 1                      // 单输入
  && dag_->dependents[idx].size() <= 1     // ★ 修复轮放宽（原为空 = 零下游）
  && dynamic_cast<operators::Conv2dOperator*>(op)
```

> ★ **修复轮（2026-11-10）把 leaf 判据从「零下游」放宽为「单输入 + 单下游（或零下游）」**
> （用户裁定）。原判据在**生产图上恒不成立**：`yolov8n-office-old_config.json` 的 7 个
> conv2d 里 conv_2..conv_7 的下游各是 bn_2..bn_7（outdeg 全 = 1），全图唯一 outdeg=0 的
> 是 `detect` ⇒ continuation 在真实图上**永不激活**，S1 等同死代码。另注：`conv_1` 的
> indeg=0（直接吃 input），走 ① 源算子分支，本入口到不了它 ⇒ **可触发面是 6 个 conv2d**
> （conv_2..conv_7），不是 7 个。广播/多下游（>1）节点**仍走同步路径**，语义不变。

**为什么必须新增入口而不拆 `forward()`**（方案 §6.6 F1）：`C2fOperator::run_chain`
（`c2f_operator.cpp:332`）逐个子算子串行调用并**立即使用返回值**，`SPPFOperator::forward`
同理 ⇒ `forward()` 返回 pending 会让复合算子读到未写完的 Tensor。新增入口的附带好处：
**V1 与复合算子物理上走不到**新代码 ⇒ C1 位级不变是结构保证，不是纪律。

**「序」为什么是 move 而非快照**：块体跑在池线程上，`std::mutex` 必须由加锁线程解锁
（池线程解锁是 UB）⇒ 守卫必须在并行段之前释放。释放后另一帧会立刻进入同一算子执行
`forward()`，那里会 `cached_input_ = input` / `cached_col_.resize(...)` / 新建 `out_buf`
⇒ 只有把 `cached_input_` / `cached_col_` / 输出缓冲的所有权 **move 进句柄**，数据才不会被
踩掉。代价（已知）：打破「一算子一份缓存」不变量，@640 conv_3 的 col ≈7.4MB/份 × 3 帧
≈ **+15MB**；缓解手段是 `Conv2dOperator::col_pool_` 空缓冲复用链（`kColPoolMax = 3`）。

**锁序不变（且更弱）**：今日是 `run_node_` 里 guard 与 `router_m` **嵌套**持有；改造后
`on_complete` **先**用 `lock_guard` 重新取守卫做 finish、**释放后**再交 router ⇒ 由「嵌套」
变「先后」，方向仍是 `op_guard → router_m`，不新增环。

**输出交接语义（leaf 放宽后必须成立的三条，缺一则数值/时序错）**：

1. **move 回在交接之前**：`finish_forward_async` 把 `cached_input_` / `cached_col_` /
   输出缓冲 **move 回算子成员**并产出输出 Tensor；这一句在 `on_complete` 里**先于**
   router 写入与 `complete_node_` 执行。
2. **router 写在 move 回之后**：下游读的是 router 里的 Tensor 值，而它正是 finish 的产物
   ⇒ 下游无论在哪个线程被驱动，看到的都是完整输出。
3. **下游驱动在 `complete_node_` 之后**：`complete_node_` 递减 `pending_deps[下游]`，归零
   才把下游压进 `ready` 并 `cv.notify_all()`；而 `complete_node_` 是 `on_complete` 的
   **最后一句** ⇒ 「输出已写回 + 已交 router」严格先于「下游就绪」。零下游时该循环自然
   不执行。

**额度归还（P0-1 修复，2026-11-10）**：`on_complete` 在 `finish_forward_async` **之后**、
`complete_node_(executed=true)` **之前**调 `core::release_continuation_blocks(group)`。
必须满足方案 §6.6 的语义「`finish_node_` 里减，不是提交完就减」（否则整个并行段不计入
除数）。旧实现该函数**全仓零调用** ⇒ `g_cont_inflight` 与 `g_parallel_sections` 只增不减
⇒ continuation 在一次授予后**永不生效**（实测 `submissions=1 / no_quota=1` 即铁证）。

**额度归属与寿命（跨配置不串味，用户裁定）**：`g_cont_inflight` / `g_parallel_sections`
是**进程级**的（池是进程里唯一的物理资源，C6 总量闸只有全局才拦得住）；但 `node idx` 是
**每份 NetworkConfig / 每份 DAG 的局部编号**，而引擎可被重新构造、demo 可切模型。故：

- 授予时把凭证写进 `intraop_block_group`：`group->granted`（本次授予量）+
  `group->quota`（授予者账本 `intraop_quota_ledger`）。
- 归还**只读凭据**：`group->granted.exchange(0)` ⇒ 重复归还取到 0 ⇒ 不动作；**禁止**
  重算 want 或读全局当前值（前者还错量、后者还掉别人的额度）。
- 账本随**引擎实例**生死：`ParallelInferenceEngine::~ParallelInferenceEngine` 调
  `close_intraop_quota_ledger`，把余额从全局计数器结清并记 `_war` + 计数
  `quota_leaked_on_destroy`（正常路径恒 0；非 0 即寿命缺陷）。
- `on_complete` 闭包捕获 `this`（授予它的引擎）+ 该帧的 `shared_ptr<FrameState>`
  ⇒ 路由回授予者，不依赖全局表按 `node idx` 解析。

**块数口径（P0-3 修复）**：执行器在**任何块被提交/执行之前**、于调用线程调
`on_grant(ctx, granted)` 把最终块数回写块体上下文（conv2d 侧是
`conv2d_block_ctx_set_blocks`）⇒ `ctx->blocks == granted` 严格相等。旧实现
`ctx->blocks = sched.blocks`（决策器的 want）而执行器只跑 `granted` 块 ⇒ `granted < want`
时末尾 `[granted, want)` 段的**行单元永不执行、输出被静默截断**（t10 因
`granted==want==31` 侥幸通过）。块体切分公式 `units*b/blocks` 的分母必须是 `granted`。

**内联补跑的自死锁（P0-2 修复）**：提交抛异常 / 池中途关闭时剩余块在**调用线程**内联补跑，
而该线程正持 `op_guards_[idx]`（非递归 mutex）。若池线程作为「最后一块」调 `on_complete`
（回调里重新 `lock_guard` 同一把守卫）⇒ 永久挂起 + 双重收口。故归属由**归零者**用
`group->finisher` 原子声明（0 = 未定 / 1 = 池线程 / 2 = 调用线程）：调用线程在跑任何内联块
**之前**声明 2，此后池侧归零者只送达 0、**绝不回调**；报告以 `completed_inline=true` 返回，
由调用线程自己 finish + 归还 + 交 router。**不得把守卫改成递归锁**（那是掩盖而非修复）。

**三道防线（方案 §6.6 F3，缺一即永久挂起）**：
1. 提交前 `!pool.is_initialized()` ⇒ 整帧回同步路径（块体一块都不跑）；
2. `in_pool_task()` ⇒ 整帧回同步路径（**绝不能删**：bench 的 V1 臂/直接调用方的帧就跑在
   池任务里，池内「提交 + 等齐」必死锁）；
3. 提交期异常 ⇒ 该块在当前线程内联补跑。`submit_lightweight` 在 `stop_` 置位时
   **静默丢弃任务且不抛异常**（`thread_pool.cpp:346-352`），这一档无法在块内自救 ⇒ 由
   引擎侧 watchdog 兜底（debug/测试构建，见 §10 未做项）。

**跨帧公平：弹性份额 `acquire_continuation_blocks`**（`g_parallel_sections`）：

```cpp
room  = cap - g_cont_inflight - 同步执行器的在飞块   // 总量闸（cap = 池线程数 − 1）
others = g_parallel_sections.load()                // ★ 不含自己：自己的 +1 在 CAS 成功之后才做
allow = (others > 0) ? min(room, max(2, cap / (others + 1))) : room
g     = min(want, allow);  if (g < 2) 退同步;          // 部分授予，绝不 all-or-nothing
```

三条性质：① 除数 `g_parallel_sections` 是**真正处于并行段**的帧数，不是引擎在途帧数——
后者会把正在串行的帧也计入分母，让 `F×(32/F)=32` 守恒、把收益精确抵消回 1.0×；
② 别人在串行时 `others==0` ⇒ 不分摊，单帧可吃满 cap；③ `g_inflight ≤ cap` 是 CAS 的
结构性事实 ⇒ 恒有 worker 空闲 ⇒ 永不触发 `try_expand_temp_thread`（64 线程面）。

⚠ **`others` 的口径（r2 修复轮更正）**：`others` == 「除自己以外、当前真正处于并行段的
帧数」，取值是 `g_parallel_sections.load()` **原值、不减 1** —— 因为本函数把「进入并行段」
的 `fetch_add(1)` 放在**额度 CAS 成功之后**（`intraop_continuation.cpp:136`），算 `others`
时（`:123`）计数器里还没有自己。旧实现多减 1 会在「恰好 1 个其它帧在并行段」时得
`others == 0` ⇒ 不分摊 ⇒ 分摊阈值整体推迟一档，弱于方案 §6.6「别人真在并行就该分摊」的
意图。分母 `others + 1` 的语义因此是「共享这个池的并行帧数（别人 + 即将进入的自己）」。
**`cap = core_threads - 1` 的那个 −1 就是这条防线的本体，不得改成 `core_threads`。**
`g_parallel_sections` 在授予 ≥2 块时 `+1`（`core/intraop_continuation.cpp:136`，与额度 CAS
同一次成功里完成）、由 **`release_continuation_blocks`** 归还（`:164` 的 `fetch_sub`）——不是
提交完就减，也不是在 `complete_node_` 里减。真实调用链是：

```
on_complete 闭包（parallel_inference_engine.cpp:625-653）
  → conv->finish_forward_async(handle)              // :630
  → core::release_continuation_blocks(group)        // :639  ← 本段并行段的终点
        → group->granted.exchange(0)                // intraop_continuation.cpp:161
        → g_parallel_sections.fetch_sub(1)          // :164
  → frame_keep->router.store(...)                   // :647（锁 router_m）
  → complete_node_(frame_keep, idx, executed=true)  // :653
```

即**归还发生在 `complete_node_` 之前**（在 `on_complete` 内、`finish` 之后）。`complete_node_`
（`:810-874`）本身**不碰** `g_parallel_sections` —— 早前版本把 `−1` 记在「`complete_node_`
的 continuation 分支」上是**失实描述**（该分支实际只做 `remaining`/守卫/记账的事，见
`:831` 的早退分支）。内联兜底分支（`completed_inline`，`:682`）的归还点是同一函数的 `:700`，
也在它自己的 `finish`（`:698`）之后。

## 9. 实现位置（file:line）

> ⚠ 本表的行号**由脚本从源码解析**（`grep`/AST 级锚点匹配 + 花括号配平求函数范围，不是手写
> 估算；T1→T2 曾连续两轮出现行号漂移，故本表改为脚本核出）；若与实际不符，以代码为准并
> 就近修正本表。**最后一次核对：2026-11-11（T3 修复轮；行号由两支脚本核出并回读，覆盖正文 +
> 表格 + 代码注释）。**

| 语义 | 位置 |
|------|------|
| Options / Stats / 能力声明 | `include/AI/neural_network/inference/parallel_inference_engine.h`（Options 结构 `:72-106`，Stats 结构 `:109-136`；额度账本成员 `quota_ledger_` 见「额度归属」段） |
| 构造（帧上限归一 + **T2 宽度 = 物理并行度** + **额度账本创建** + 就绪日志） | `src/.../parallel_inference_engine.cpp:215-251`（**账本 `:217`**；宽度推导 `:219-242`：优先 `pool.core_threads()`，退化 `std::thread::hardware_concurrency()`；**不再除以 max_concurrent_frames**） |
| **析构：额度寿命闭合**（跨配置不串味） | `:265-275`（`close_intraop_quota_ledger` 调用 `:272`） |
| `build_dag`：单套算子 + `BuildOptions::declare_intraop_subtasks` + 静态拓扑预计算 + 守卫创建 | `:297-378`（守卫清理+重建 `:352-355`，`num_subtasks` 读取 `:359-363`） |
| `run_node_`：每算子守卫 / intra-op 提示 / 与 V1 成对同构的节点体 / 句柄交接 / **T3 源输入免拷贝** | `:407-795`（守卫 `:419`，intra-op 提示 `:427`，router 访问闭包 `:441-460`，**T3 源输入引用 `:457-460` + 使用点 `:502`**） |
| **T8 continuation 入口**（**修复轮：判据放宽 + 额度凭据 + 块数回写 + 内联收口**） | `:598-721`：**下游数判据 `n_down` `:591`**、`cont_candidate` `:592-596`、`on_complete` 起点 `:625`、句柄 `begin_forward_async` 调用 `:602`、`group->quota = quota_ledger_` `:613`、`on_complete` 里 **`release_continuation_blocks` `:639`**（finish `:630` 之后 / `router_store` `:647` 之前）、**`completed_inline` 收口分支 `:682`**（其归还点 `:700`）、退同步段 `:710` |
| `complete_node_`：完成记账、派生就绪、失败作废未派发节点；**T8 `executed` 参数把「算」与「记账」解耦** | `:810-874`（记账入口 `:814`、`started` 早退分支 `:831`、失败作废循环 `:858`、派生就绪 `:865`） |
| `run_frame_`：帧级并发门、**T5 帧级 GPU 作用域（槽/批/epoch）**、每帧 `FrameState`、驱动循环、投池（TLS 槽继承）、RHI 串行判定（仅 GL）、输出收集 | `:880-1105`（作用域 `:927`，随帧新建 `FrameState` `:952`，**源输入写入 `:963`**，驱动循环 `:977`，投池槽继承 TLS 绑定 `:1017`，**T8 驱动线程两态** `:1036-1048`，输出收集 `:1060-1104`） |
| `forward` / `forward_dag` / `predict` / `predict_batch` / `detect` | `:1111-1354`（`forward` `:1111`、`forward_dag` `:1143`、`forward_batch` `:1148`、`predict` `:1259`、`predict_batch` `:1304`、`detect` `:1354`） |
| `stats()` | `:1416-1441` |
| **帧内 router 互斥**（问题 1 修复） | `FrameState::router_m` `:208`；四个访问闭包 `:441-448` + 引用出口 `:457-460`；GPU 直取 `ComputeOutput` 块 `:529-542`；帧首写源输入（独占，无需锁）`:963-964`；**T3 源输入引用出口 `:457-460` + 使用点 `:502`** |
| **T8/S1-b：continuation 执行器**（弹性份额 + F3 三道防线 + **额度凭据/账本/内联归属**） | `src/.../core/intraop_continuation.cpp`：`complete_one_block`（**收口归属协议**）`:82`、`acquire_continuation_blocks`（**含 `ledger`、跨帧公平证据计数、`others` 口径**）`:106`、`release_continuation_blocks`（**只读 `group->granted` 凭据**）`:157`、`close_intraop_quota_ledger`（**析构闭合 + `_war`**）`:182`、`continuation_parallel_sections` `:216`、`continuation_inflight_blocks` `:220`、`run_intraop_blocks_async` `:227`（**块数回写 `on_grant(ctx,total)` `:278`**）、`get_intraop_continuation_stats` `:391`。接口与设计依据 `include/.../core/intraop_continuation.h`：`intraop_quota_ledger` `:108`、`intraop_block_group`（`granted`/`quota`/`finisher`）`:116`、`finisher` `:147`、`intraop_continuation_report`（`completed_inline`）`:156`、`intraop_grant_fn` `:176`、`run_intraop_blocks_async` `:196`、`acquire_continuation_blocks` `:207`、`release_continuation_blocks` `:216`、`close_intraop_quota_ledger` `:220`、stats `:255` |
| **T8/S1-b：conv2d 异步入口**（`forward()` 一行不改） | `src/.../operators/conv2d_operator.cpp`（`begin_forward_async` `:1848`、`finish_forward_async` `:1939`、**块数回写 `conv2d_block_ctx_set_blocks` `:2050`**、块体入口 `conv2d_async_block_entry` `:2056`，复用既有纯块体 `conv_col_block` `:197`）；声明 `include/.../operators/conv2d_operator.h:69-72` |
| **T8/S1-b：帧槽 TLS 作用域提升为公共头** | `include/AI/neural_network/compute/dispatcher_slot_scope.h`（原 `parallel_inference_engine.cpp` 局部件；语义逐字一致） |
| intra-op 提示 API（gemm 侧） | `include/AI/neural_network/core/gemm.h`（hint 段）、`src/.../core/gemm.cpp:186` / `:229` / `:327` |
| 节点 `num_subtasks` 声明 | `src/.../runtime/dag_builder.cpp:103-116` / `:607` |
| **T2 超订防线的两块实现**（不在本文件，属决策器） | 预算按在途帧数分摊 `src/.../core/intraop_scheduler.cpp` 的 `decide_intraop` ③（`:712-747`，除法在 `:745`）；决策前预留 + **C6 原子硬门** `reserve_inflight_blocks`（`:286-305`，调用点 ⑦ 在 `:863`（cap = 池线程数 − 1 在 `:862`））；入口结清 ⓪（`:646-650`）；`run_intraop_decided` 只收缩不扩张（早退回收 `:366`）；下溢保护 `sub_inflight_blocks` `:323-347`；**T8 只读出口 `intraop_inflight_blocks()` `:1123-1125`**。详见 `core/intraop_scheduler.md` §5.2.1 ② |
| 专用帧线程（AsyncParallelEngine 侧） | `src/.../inference/async_parallel_engine.cpp:38-67` / `:251-279` / `:497` |
| 工厂 V2 分支 | `src/.../inference/inference_factory.cpp:26-31` |
| **T8 continuation 的自动化覆盖** | `tests/ai/neural_network/test_parallel_inference.cpp`：`t10_continuation_leaf_conv2d`（单节点链基础覆盖）+ **修复轮四条**：`t11_continuation_quota_returned_and_split`（额度归还 + 跨帧公平 `others>0` 实测）、`t12_continuation_granted_less_than_want`（P0-3 截断）、`t13_continuation_real_office_graph`（P0-4 真实 37 节点图激活）、`t14_continuation_quota_survives_engine_switch`（跨配置不串味）。用例需 `SOURCE_DIR` 编译定义（已加在 `tests/ai/neural_network/CMakeLists.txt`） |

## 10. 已知边界与后续

- **T5 已在 DX12 真并行**：每帧一次批提交、合并读回（`get_as_cpu_multi`）、按帧 fence 与 buffer epoch 回收均已落地，V2 在 RHI(DX12) 下多帧并发（`serial_frames` 恒 0）；仅 GL 后端仍帧级串行并计入 `serial_frames`（T6 挂起，见 §8）。
- **在途 3 的 2.5× 余量很小**（流水线上限 2.57×）：最终质量轮若仍不达标，可调的是调度（在途深度需用户裁定、基准图深度、intra-op 宽度、守卫交接开销），**不是断言**。
- **帧内 inter-op 的粒度是节点**：单节点算子（如一次大 conv）内部只有 intra-op 一条并行来源；T4b 写算子内多线程内核后，`num_subtasks` 会接上更细的分块。
- **并发与压力覆盖**：确定性时序（多线程并发 + 多帧）+ **多分支 DAG 并发压力用例**（`t7_multibranch_concurrent_stress`：4 支路 × 2 层、72 帧在飞、与串行基线对拍、90s 死锁看门狗）已入库；**长时间 soak / 随机抢占**仍留后续。
- **帧内 router 已是「锁保护的裸 map」**：正确性靠 `router_m` 而非数据结构本身。若日后要把 router 换成并发容器或「节点局部槽 + 帧锁合并」（方案 B），必须同步复核 §2.2.1 的锁序与 `run_node_` 的四处访问点。
- **`detect()` 的元数据来源与 V1 不同**（V1 取共享 router 的上一次前向残留；V2 取**本帧**实际产出的尺度特征）——更准，且首次调用即有值；解码口径不变。
- **[T3] 源节点免拷贝的安全性依赖三条前提**（详见 §2.2.2，**三条回退条件也已写进代码**
  `parallel_inference_engine.cpp:487-498`）：① `TensorRouter::tensors_` 是节点式 `std::map`；
  ② 源输入在帧首独占写入、本键下一次写入晚于引用使用点；③ 帧内路径**无** router 的 `erase`/`clear`。
  其中任一条被改掉，`:502` 的引用写法必须回退为值拷贝——这不是「省一次拷贝」换来的自由，而是这三条换来的。
  **无运行期断言**（刻意不加，会进热路径）：正确性完全由结构性前提保证，没有运行期兜底。
  **收益口径**：去掉的是每次前向**一次** `[1,3,640,640]` ≈ 4.9MB 的整张量拷贝（含一次 `aligned_vector` 分配 + memcpy）。
  本轮机器不空闲，**未采任何计时**，不给加速数字；该收益的量级由 `4.9MB / 单帧前向耗时` 的算术关系决定，
  须在空闲机上与整帧前向时间一并测，不得单独归因。
- **[T3] `AsyncParallelEngine::submit_frame` 的 `bad_alloc` 面**：像素入队那一次
  `raw_bgr.assign`（`async_parallel_engine.cpp:153`）若内存不足会抛 `std::bad_alloc`
  且**不被捕获**，直接向调用方抛出（与 V1 `async_inference_engine.cpp:330` 同型）。
  本入口**不承诺 `noexcept`**；其余失败路径都不抛。详见
  [async_parallel_engine.md](./async_parallel_engine.md) §7。
- **[T3] letterbox 失败告警的观测面变化**：demo 侧删掉了 `lb_warned_`（它只服务 V2
  提交侧 letterbox 的一次性 `LOG_WARN`）。letterbox 改到执行侧后，失败会作为单帧
  `ok=false` 结果经既有「推理失败」日志去重路径（`run_yolov8.cpp` 的 `last_pred_error`）
  打印，**不静默但形态变弱**（从「提交侧一次性 LOG_WARN + 原因」变为「执行侧推理失败日志」）。
  删 `lb_warned_` 是裸帧入口改造的必然（提交侧已无 letterbox 可失败），**不恢复**；
  这是如实声明的观测面代价，不是被忽略的回归。

### 10.1 T8 / S1-b 的已知边界（如实声明，未验证项不写作已验证）

- **收益面只限独立 conv2d 节点**（方案 §6.6 F2 + S1-a 核查）：`operator_fusion=false` 的
  yolov8n 37 节点图里，**作为独立 DAG 节点的 conv2d 共 7 个**（conv_1..conv_7），合计
  **15.58% MAC**（634.1/4070.3 MMAC）；c2f 28.02%、detect_head 54.70%、sppf 1.70%。
  c2f/sppf **内部**的 conv 走复合算子的 `run_chain`，物理上到不了 continuation（F1）。
  ⇒ S1 消除的是「conv2d 段的帧间饥饿」，**不是**把整帧拉到 2.5×。不得据此夸大收益。
- **修复轮（2026-11-10）后的可触发面：6 个 conv2d**（conv_2..conv_7）。放宽后的判据是
  「单输入 + 下游数 ≤ 1」：conv_2..conv_7 各有一个 bn 下游 ⇒ 满足；`conv_1` 的 indeg=0
  （吃 input）⇒ 走 ① 源算子分支，本入口到不了。**已实测**：`t13` 在同一份 office 配置
  构建的 37 节点图上得 `continuation_nodes 增量 = 6`、`memcmp_fail = 0`。
  > 修复前该判据是「零下游」，在 office 图上**恒不成立**（唯一 outdeg=0 是 detect）
  > ⇒ continuation 在生产图上是死代码。这是质量轮点出的 P0-4。
- **跨帧公平已实测**（方案 §6.5 硬门「不得以投池就天然公平为由跳过实测」）：
  `t11` 用 3 线程 × 4 轮真并发 + 3 层/4 层链，实测 `peak_sections = 3`、
  `split_grants > 0`（`others > 0` 分摊分支**真的执行过**）、`split_limited > 0`
  （分摊确实把授予量压到 `room` 以下 ⇒ 是**部分授予**，不重现 all-or-nothing），
  并采到每帧实际拿到块数的分布（`granted_hist`，见 `t11` 的「块数分布」行）。
  ⚠ 仍**未**采「进程 CPU 利用率」——本轮机器不空闲，且那属性能面，不由本文件给结论。
- **额度归还与归属已闭合**（修复轮 P0-1 + 跨配置约束）：`t11` 断言收妥后
  `inflight_now == 0 && sections_now == 0` 且 `quota_released == Σ(granted)`；
  `t14` 断言引擎 A 授予后销毁即归零、换一份配置的引擎 B 不被饿死且同样闭合。
  **未覆盖**：帧在飞时析构引擎（那本身已是未定义行为，析构里的结清只是兜底）。
- **pooling / concat 本轮不做**（方案 §6.6 F2 明示）：`dag_builder.cpp:103-116` 的
  `intraop_subtasks_for_operator` 不含 MaxPool/AvgPool/ConcatOperator ⇒ 它们在 V2 里
  `num_subtasks=0` ⇒ `decide_intraop` 根本不被询问。要做须先扩声明表，属另一件事。
  concat 判零 diff（本轮未改动 `ConcatOperator`）。
- **watchdog 仍未实现**（方案 §6.6 F3 第 3 道，标注为「建议」）：块组已备齐所需状态
  （`node` / `remaining` / `submit_ns`）与全局计数出口（`note_continuation_watchdog_fire`），
  但引擎侧 `frame->cv.wait` 的 `wait_for` 超时分支**未接线**。修复轮按用户裁定
  「watchdog 属建议级、单独不否决」**未做**。**遗留风险**：若未来 `submit_lightweight`
  在 `stop_` 置位窗口内静默丢弃块（F3 无法在块内自救的那一档），仍会表现为驱动线程
  挂起而非可诊断失败。
  > 注意：修复轮把**内联补跑**这条路改成了「由调用线程在守卫内收口」
  > （`completed_inline`），它不再经过 `on_complete` ⇒ 该档已无自死锁，但仍无超时诊断。
- **性能未实测**：本轮机器不空闲，**未采任何计时**，不给任何加速比数字。生效判据为
  「`continuation_nodes > 0` 且块数 ≥2 且输出位级不变」（`t10` 已证），
  「是否真的更快」留待空闲机上的质量轮/最终验收轮。
- **三锚点（@96/@160/@640）位级回归未覆盖**：修复轮新增的 `t13` 已在 **@96 的 37 节点
  真实图**上做了 memcmp 对拍（`memcmp_fail=0`），`t11` 在 @256 的 4 层链、`t10` 在 @320
  的 2 节点链上各有一份 ⇒ @96 与 @320 已覆盖，**@160 与 @640 仍未覆盖**。
  @640 real 需要 bench/demo 侧资产与真实相机（C5 禁改 demo），且机器不空闲。
  已有间接证据：continuation **复用同一个 `conv_col_block`**（不重写算术），块划分只改
  「谁算哪一段」，与该路径在 V1 侧已验的位级不变量同源；且 `t12` 专门覆盖了
  `granted < want` 的**部分块覆盖**形态（旧实现在此截断 93.75% 的输出）—— 这是块划分
  正确性最强的单点证据。

## 11. V2 缺省（未闭环项索引）

> **主章节**：[../v2-deferred.md](../v2-deferred.md)（「V2 缺省」，V3 方案 `docs/compose/plans/2026-11-13-v3-engine-ir-multitask.md` §6 T0）。V2 全部未闭环项在那里逐条按「现状 / 未闭环原因 / 不再施工的裁定 / 弃用条件 / 若重启需先读的上下文」登记；**与本引擎直接相关的 8 条**：
>
> 5. **T5 minspeedup 分窗**——speedup 滑窗按在途上下文分窗与 `minspeedup` 配置面未施工（现仍是每算子种类一个进程级共享窗，见 `core/intraop_scheduler.md` §5.2）；
> 6. **S2（c2f/sppf/detect_head 内部 conv 并行）**——未启动；本页 §10.1 已如实声明复合算子内部 conv 到不了 continuation，`dag_builder.cpp:103-116` 声明表与同步执行器的分工见该节；
> 7. **A1 帧间饥饿未证明**——本页 §10.1 记录的跨帧公平实测（`granted_hist`）**未采进程 CPU 利用率**，不满足 A1 判据；
> 8. **A2 V2 慢于 V1 未定量归因**；
> 9. **A3(a) overhead 含池排队污染 `not_worthwhile` 闸门**；
> 10. **A3(b) `unit_cost` 滑窗只喂被拒节点（结构性选择偏置）**；
> 11. **T2 文档锚点 8/11 口径不一**——两个权威载体一个记 8 条、一个记 11 条，从未对账；
> 12. **`intraop_scheduler.cpp:737,745` 的 `inflight_div` 与 V2 方案 P:118「删除」、P:383「原样」矛盾——待裁定**（本页 §9 实现位置表「预算按在途帧数分摊 … 除法在 `:745`」一行即该代码现状的记录；**该矛盾只记录、不判定**，见主章节条目 12）。
>
> 另有条目 13 **T7（BN/SiLU 串行段）与 G1' 的冲突**（未立项，台账出处见主章节）。
>
> **弃用条件（适用于本页全部 V2 内容）**：**V3 上线且良好 → v1/v2 随即废弃**；不拆除前的保留义务：基线对拍仍要用（bench `tp_ratio>=2.5`、`lat_ratio<=1.0`、`t9_v1_v2_outputs_memcmp_identical`）——细则见 [../v2-deferred.md](../v2-deferred.md) §3「统一弃用条件与保留义务」。
>
> 上述条目一律**未闭环**，任何引用不得表述为「已完成 / 已修复 / 已消除」；重开任何一条须先过用户裁定（本节不构成开工授权）。本页 §10.1 的 T8 边界清单与 §2.2.2 的 T3 结论属**已结案历史事实**，引用时须带主章节的「V2 阶段结论，V3 不复用」标注。
