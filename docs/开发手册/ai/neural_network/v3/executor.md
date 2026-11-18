# v3/executor

> 模块文件：include/AI/neural_network/v3/run/executor.h（`Session` / `SessionOptions` / `SessionStats` / `Delivery`）；实现 src/AI/neural_network/v3/run/executor.cpp（就绪队列 / 块任务 / conv2d 块内核 / 交付策略）
> 职责：V3 并行执行器——只消费 `const ExecPlan&`，以「节点 = 可调度单元、块 = 线程池任务」的原生并发模型执行推理；提交即回退、`inline_waits==0`、交付策略参数化（ordered | latest）。
> 交叉链接：[exec_plan.md](./exec_plan.md)、[bitmap.md](./bitmap.md)、[memory_plan.md](./memory_plan.md)、[compile.md](./compile.md)、[../README.md](../README.md)
> 命名空间：`AI::neural_network::v3::run`
> 构建目标：`mylib_ai_neural_network_v3_executor`（静态库；DEPENDS `mylib_ai_neural_network_v3` + `mylib_ai_neural_network`）

## 目录

- [1. 模块定位与红线](#1-模块定位与红线)
- [2. 拓扑与类型](#2-拓扑与类型)
- [3. 执行模型（C18）](#3-执行模型c18)
- [4. 块内核与性能口径](#4-块内核与性能口径)
- [5. 并发契约与算子实例状态](#5-并发契约与算子实例状态)
- [6. 内存计划槽与 per-frame scratch](#6-内存计划槽与-per-frame-scratch)
- [7. 交付策略](#7-交付策略)
- [8. stats 字段（C16 + §9.1）](#8-stats-字段c16-91)
- [9. 错误码](#9-错误码)
- [10. 测试与取证](#10-测试与取证)
- [11. 范围与边界（T4 未覆盖项）](#11-范围与边界t4-未覆盖项)

## 1. 模块定位与红线

方案 §6 T4 / §9 C18：V2 的「帧内 inter-op 投池 + 驱动线程内联 + intraop 三件套」由 V3 原生编排取代。执行器边界：

| 约束 | 落地 |
|---|---|
| C4 执行同源 | 唯一输入 `const ExecPlan&`：节点序 / 每节点块数 / 缓冲槽 / 输出全部来自 plan；执行期零图变换、零 JSON/ONNX 解析 |
| C5 编译期重活 | 块数直接取 `plan.schedule[i].blocks`；执行期不重算宽度、不做并行度启发式 |
| C10 位图只消费 | 位图与调度条目见 [bitmap.md](./bitmap.md)、[exec_plan.md](./exec_plan.md) |
| C18 线程池只读 | 只 `runtime::get_pool()` 复用（include/runtime/thread_pool.hpp:563）；不新建池、不 init；池未初始化 ⇒ `V3R1010` |
| 提交即回退 | 块任务体内不等待任何其它块任务；节点完成回调只递减消费者依赖 / 推入就绪队列 / 让出线程 |
| 红线引用（2026-11-15 用户裁定后） | 执行器源码**不引用** `intraop_scheduler` / `DAGBuilder`（grep 可证）；**允许**引用/复用 AI 层 intraop 封装（`core::intraop_subtask_scope`，来自 `AI/neural_network/core/gemm.h`）用于「驱动线程内联执行单块复合节点」——裁定原话「引用intraop是ai层面的逻辑封装，runtime只是个提供线程的池子，不参与具体调度，只参与执行」（方案 §7）。`include/runtime/**`、`src/runtime/**` 零改动（thread_pool.* 语义/init 口径不动） |

## 2. 拓扑与类型

执行器按 plan 的**已编译拓扑**工作：`plan.nodes` 向量序即拓扑序（规范化 Kahn），依赖由 `plan.values[].producer` 派生，不重建 DAG、不排序。

| 类型 | 定义位置 | 关键字段 |
|---|---|---|
| `DeliveryPolicy` | include/AI/neural_network/v3/run/executor.h:67 | ordered（缺省）/ latest |
| `InlinePolicy` | include/AI/neural_network/v3/run/executor.h:77 | auto_single_frame（缺省，在途上限 1 时内联）/ always / never（对照）。2026-11-15 用户裁定形态 |
| `SessionOptions` | include/AI/neural_network/v3/run/executor.h:80 | max_inflight / policy / use_block_kernels / inline_policy |
| `SessionStats` | include/AI/neural_network/v3/run/executor.h:100 | plan_hash / rule_set_version / bitmap_version / node_blocks / blocks_* / inline_waits / nodes_inlined / frames_* |
| `Delivery` | include/AI/neural_network/v3/run/executor.h:130 | seq / ok / error / outputs / frame_ms |
| `Session` | include/AI/neural_network/v3/run/executor.h:139 | run_frame / submit / try_take / wait_take / stats |

节点块数来源（与 plan 同源、执行期零启发式）：

| plan 字段 | 位置 | 执行器用法 |
|---|---|---|
| `BitmapEntry` | include/AI/neural_network/v3/compile/exec_plan.h:77 | 编译期块划分（space/version） |
| `ScheduleEntry` | include/AI/neural_network/v3/compile/exec_plan.h:92 | `blocks` = 每节点块任务数（执行器直接取用） |
| `MemorySlot` | include/AI/neural_network/v3/compile/exec_plan.h:100 | value → 槽号（含别名复用） |
| `ExecPlan` | include/AI/neural_network/v3/compile/exec_plan.h:117 | 唯一输入（只读） |

## 3. 执行模型（C18）

初始化（`Session::init`，src/AI/neural_network/v3/run/executor.cpp:400）：校验 plan（infer 变体、无桥、schedule 与节点等长、池已初始化），建立「value → 生产者节点」依赖边与「value → 槽号」表，并对每条内存计划别名做 init 期依赖可达性校验（§6，失败 ⇒ `V3R1014`（错误码定义见 src/AI/neural_network/v3/run/executor.cpp:563），Session 无效）。

调度状态机：

1. `submit`（src/AI/neural_network/v3/run/executor.cpp:598）：为帧分配一套 plan.memory 槽（含别名）→ 输入写入输入槽 → 依赖为 0 的节点入就绪队列 → `drive_locked` → 立即返回序号（不阻塞）。
2. `drive_locked`（src/AI/neural_network/v3/run/executor.cpp:769）：从就绪队列取节点，输入槽就绪即派发块任务；整节点前向节点若同节点实例正被其它帧使用，则**保持就绪等待**（`deferred`，不占线程）。
3. `dispatch_node_locked`（src/AI/neural_network/v3/run/executor.cpp:786）：块任务数 = `plan.schedule[i].blocks`；块任务全部提交到库统一线程池后返回。
4. 块完成回调（如 src/AI/neural_network/v3/run/executor.cpp:1185）：`blocks_completed++`、`blocks_done[node]++`；节点块计数满 → `maybe_complete_node_locked`（src/AI/neural_network/v3/run/executor.cpp:1190）只做三件事：发布输出槽、递减消费者依赖、把新就绪节点推入队列，然后让出线程。**回调不递归执行下游节点**。
5. 帧完成：所有节点 done ⇒ 帧 `completed`，`wait_take`/`run_frame` 的等待方被唤醒。

`inline_waits` 口径：`run_frame` / `wait_take` 在 `runtime::in_pool_task()` 为真时计数（「1 个池线程等 K 个块」坏形态）。生产调用方在主线程调用 ⇒ 恒 0；测试用池任务内 `run_frame` 反例证明计数器接线有效（见 §10）。

### 3.1 驱动线程内联执行（2026-11-15 用户裁定，方案 §7）

**为什么需要它（实测归因）**：office@160 的 37 节点图里 conv2d 只有 7 个（合计约 2~3ms/帧，块内核已覆盖），真正的大头是 8 个 c2f（各约 12~13ms）、1 个 sppf、7 个 BN（各约 5~6ms）——这些节点在 plan 里是**原子整节点前向**：V3 把它们投进池任务，每次都要池任务交接；而 V1 是在调用线程上顺序执行它们（`InferenceEngine::predict`，src/AI/neural_network/inference/inference_engine.cpp:517）。逐节点计时见 2026-11-15 r2 前的诊断日志 t4_v3_logs/fix_node_debug.out。

**形态**（`InlinePolicy::auto_single_frame`，缺省）：`Session::init`（src/AI/neural_network/v3/run/executor.cpp:400）对「无块内核」的节点置 `inline_ok`（conv2d 有块内核，仍走池派发）；`dispatch_node_locked`（src/AI/neural_network/v3/run/executor.cpp:786）不再给它们派发池任务，而是压入**内联就绪队列**并 `notify`；`run_frame` / `try_take` / `wait_take` 的等待循环里由 API 调用线程取走（`pop_inline_locked`，src/AI/neural_network/v3/run/executor.cpp:1054）→ **解锁**执行 `execute_inline_job`（src/AI/neural_network/v3/run/executor.cpp:1084）→ 回锁 `finish_inline_done`（src/AI/neural_network/v3/run/executor.cpp:1176）发布输出并推进依赖。

为什么不违反 C18/§9：

- **不等待**：内联执行只是「本线程算」，不 `wait`/`get` 任何子任务 ⇒ `inline_waits` 恒 0（硬门未动）；内联节点数进 `stats().nodes_inlined`。
- **不占池线程**：执行者是 API 驱动线程（非池 worker）；池任务仍是「提交即回退」。
- **不改 runtime**：`include/runtime/**`、`src/runtime/**` 零 diff（thread_pool.* 语义/init 口径未动）。
- **不改数值**：内联执行就是**同一次 `op->forward` 调用**（同一算子路径、同一单线程内核、同一归约顺序），只改「在哪算」⇒ 与解释器位级一致（parity 九档 diff=0，含内联档与池-only 对照档，§10）。
- **在途 > 1 不内联**：多帧在途时若让驱动线程逐节点内联，会把复合节点串回单线程、牺牲帧间并行；故缺省只在**在途上限 1（单帧延迟模式）**内联，`always` / `never` 仅作诊断/对照。

**关于「复用 AI 层 intraop 封装」（用户裁定放行项，实测结论）**：`SessionOptions::inline_intraop` 提供该通道（内联 forward 外套 `core::intraop_subtask_scope(hardware_concurrency)`，与 V1 同口径），但**缺省关闭**，原因是 C2 位级硬门优先：

- 算子内 conv 并行（src/AI/neural_network/operators/conv2d_operator.cpp:142 `conv_col_slice`）按「行单元 = oh 段」切块，块首列 `j0 = oh0*Wout`（office 图 Wout=40/20/10/5）**不是 16 列对齐**；而 gemm 的向量微核按「列在 N 中的位置」分类（整 16 列走 FMA 微核、尾列走标量余数）⇒ 同一列在块内与整段里落到不同路径，实测 1~3 ULP 差异；
- `decide_intraop` 的块数按实测负载自适应 ⇒ 每次运行块数可能不同 ⇒ 差异**非确定**（r2 实测：同一 parity 用例三次跑分别 1/4/2 个输出张量不一致，实测位模式与逐次差异见 t4_v3_logs/evidence_summary.txt 的「intraop 通道实测」段）；
- 要做到位级只能改共享算子的切分口径（`intraop_*`/operators 的 v1/v2 生产行为改动）——C1 明令禁止，且会改 V1 基线比特。故 intraop 通道保留为**显式可选**。**T9 已把执行器 conv2d 块内核的 16 列对齐做成位级**（§4；0~32 块逐字节一致，见 [parity.md](./parity.md) §5），但**算子内 intraop**（src/AI/neural_network/operators/conv2d_operator.cpp:142 的 `conv_col_slice` 行段切分）仍未对齐——两者不是同一条切分路径，故本开关缺省仍为 false，残余与下一步见 [parity.md](./parity.md) §8。

实测（同一窗口、office@160、latency 档 200 帧，V1 作比）：`inline_intraop=false` 时 V3-manual e2e_p50 比 V1 = **0.966~0.967**、V3-ONNX = **0.964~0.973**（两次正式跑）；`inline_intraop=true` 时 0.957~0.973（同为 PASS）但 parity 失败 ⇒ 采用 false。

T9 对拍复测（2026-11-17，office 37 节点 @160，[parity.md](./parity.md) §8）：`inline_intraop=false` 内联执行 vs 解释器 **bit_equal=YES diff=0**（`nodes_inlined=30`、`inline_waits=0`）；`inline_intraop=true` **bit_equal=NO**，且区间**运行相关**（T9 两次观测：差异 53913~59510 与 59911~61111 / 75600、max_abs 1.72e-05~4.58e-05、max_ulp 65536~294912；T12 文档取证 2026-11-18：差异 53836、max_abs 1.52588e-05、max_ulp 65536，`t12_v3_logs/qa_docs_inline_intraop.out`）。该档按定义非确定、数字只作量级证据、**不得当门**；三段观测与判读口径见 [parity.md](./parity.md) §8。结论不变：缺省保持 false。

## 4. 块内核与性能口径

| 节点类型 | 块语义 | 位级口径 |
|---|---|---|
| `conv_col_chunk` / `im2col_cols_into`（conv2d 块内核，单样本 n=1） | 按**空间列轴（N 维）**把 `out_spatial` 列切成 `blocks` 段：每块只对自己的列区间做 im2col（src/AI/neural_network/v3/run/executor.cpp:152）→ 单线程 gemm → bias（src/AI/neural_network/v3/run/executor.cpp:195）；块间输出列区间互不重叠、无跨块归约。块界必须落在 **16 列边界**（或全局尾部余数 `out_spatial%16`）上 | 整 16 列块走 gemm 的 AVX 微核 FMA 链、尾部余数列走 gemm 的标量余数路径——与解释器整段 gemm 对每一列的路径、K 序归约逐位相同 ⇒ parity 的 memcmp 全等（diff=0） |
| 其余算子 | 1 个整节点前向任务 + （`blocks-1`）个完成令牌任务 | 与参考解释器相同的前向调用 ⇒ 位级一致；完成令牌不重复计算 |

为什么这样切：① 切分轴与 V1/V2 的算子内并行同轴（`src/AI/neural_network/operators/conv2d_operator.cpp:107` 起：空间列动辄上万、M 只有 16~64，按 M 切吃不满核），单帧内即获得与 V1 同级的算子内并行度；② **每块只做自己列范围的 im2col**，不再有「全量 im2col 前置任务」——既省一次池任务往返，也避免整节点列缓冲的共享写；每块列缓冲大小 = `K × ncols`，块间合计 = `K × out_spatial`（与整节点全量列缓冲同级，不随块数翻倍）。③ 块界取 16 列边界是为了位级：gemm 的向量微核按 16 列一块处理、尾部余数列走标量路径；任意切块会让同一列在不同调用里落到不同路径（FMA vs 标量），产生 1e-5 级差异（2026-11-15 修复轮实测 max_abs=3.81e-05），故块界与 gemm 的列分块对齐后 diff=0。④ 多批量（n>1）与输出/输入槽重叠、非 image 布局一样退回整节点前向（同一解释器调用路径），不做带风险的内核。

为什么整节点前向要串行：v1/v2 算子实例存在可变前向缓存（conv2d `cached_input_`/`cached_col_`、pooling `cached_input_`、silu `cached_input_`、BN `xhat_` 等），**不能在同一实例上并发调用 forward**；块内核只读权重/输入、写本帧本节点输出，因此可跨帧并发。块内核之外的整节点前向按「同节点跨帧单飞行」串行（§5）。

范围声明（哲学修复轮 R1 更新，T12 精确化）：块内核能力由注册表声明——`OperatorDesc::block_kernel_kind`（当前只有 `conv2d` 登记为 `"conv2d"`），编译期快照进 `ExecPlan::PlanNode::block_kernel_kind`；执行器 `Session::init` **只按 plan 字段**选择实现（src/AI/neural_network/v3/run/executor.cpp:448 起），不再按 `op_key` 字符串硬编码。**准确表述**：已注册表化的是**选择**（plan 字段 → 是否走块内核），**实现表仍编译期固定**——`pick_block_kernel`（src/AI/neural_network/v3/run/executor.cpp:1374）内只有 `kind == "conv2d"` 一条实现分支（且要求实例是 `Conv2dOperator`）与对应的 `conv_col_chunk` 派发路径；新增块内核**仍需在 `pick_block_kernel` 加实现分支并提供位级用例**，注册表声明只决定它是否被选中。kind 有实现（且实例类型相符、`use_block_kernels=true`）⇒ 走块内核；kind 非空但找不到实现 ⇒ 回落整节点前向并计入 `stats.block_kernel_fallback_nodes`（可证回退，不是错误）。其余重节点（c2f/sppf/detect_head 等复合算子）在**在途上限 1 时由驱动线程内联执行**（`InlinePolicy::auto_single_frame`，拿到算子内 intraop 并行，见 §3.1）；在途 > 1 时其块数按完成令牌派发——块计数与依赖语义完整、不做重复计算，但该节点的实际计算是单任务（帧间并行优先）。该字段与 `PlanFusion` 同口径不入 canonical_json/plan_hash（保 T2 基线 `dc1972e3b1876bbb` 逐字节不变）。

整节点前向的取入口径（性能相关）：**单输入节点直接借用帧内槽 Tensor**（`f.slots[slot]` 的指针，不深拷贝大特征图），多输入节点（concat/detect_head 等）构造 `vector<Tensor>` 调 `forward_multi`。借用的安全性**不是无条件的生命周期保证**，而是两段式：编译期内存计划登记别名（`occupied_until < first_step`）+ 执行器 init 期依赖可达性校验（新生产者必须传递依赖前一占用者的最后消费者，否则 `V3R1014` 拒绝，见 §6/§9）。office 单链图的全部别名通过该校验；T5 多分支图上线前必须由编译 pass 同步保证别名只在依赖路径上复用（详见 [memory_plan.md](./memory_plan.md) §4）。该零拷贝改动经 parity/stress/delivery 三个测试复核（位级/语义不变）。

## 5. 并发契约与算子实例状态

审计结论（用户 2026-11-15 裁定口径）：v1/v2 算子实现里存在**实例级可变前向缓存**，因此：

- 缺省无锁、无 per-op mutex；内存计划为每帧每 value 分配槽（§6），不复制权重字节。
- 「同节点跨帧单飞行」：同一节点的整节点前向任务在相邻帧之间串行（节点忙时该节点保持就绪等待）；块内核路径不受此限（只读权重 + 帧内缓冲）。
- 注册表 `shared_state` 并发契约已落地（哲学修复轮 R2，方案 §9.3）：`OperatorDesc::shared_state`（缺省 false）+ `shared_state_contract`（契约文本）。`shared_state=true` 必须在注册期给出契约文本（否则 V3C1024 拒绝），编译期另有同码校验（防旁路）；当前没有内置算子声明 shared_state（每节点一实例、无跨实例可变数值状态），故执行期行为零变化。T4 仍不引入任何「每算子一把 mutex」的守卫模型（不继承 V2）。
- `thread_pool.*` 零改动：复用 `runtime::get_pool()`（include/runtime/thread_pool.hpp:563）、`in_pool_task()`（include/runtime/thread_pool.hpp:575）只读调用。

## 6. 内存计划槽与 per-frame scratch

- 帧初始化按 `plan.memory.slots` 建「value → 槽号」；**同槽即别名**（编译期登记：同尺寸且 `occupied_until < first_step`）。
- **别名安全 = 编译期别名 + init 期可达性校验**（2026-11-15 修复轮，G13）：编译期的步号条件只保证「last_step < first_step」在数值上不重叠，**不保证执行序**——多分支图里独立节点的步号可以更大，被借用的槽可能在原占用者仍被读取时被新生产者改写。故执行器 `Session::init`（src/AI/neural_network/v3/run/executor.cpp:524）对每条别名取同槽的前一占用者，要求新生产节点沿消费者边**可达自**前一占用者的最后消费者（`reaches`，src/AI/neural_network/v3/run/executor.cpp:578）；不满足 ⇒ 确定性错误 `V3R1014`，Session 无效（不做带 UAF/踩踏风险的内核）。office 图全部别名通过；T5 多分支图必须由编译 pass 保证同一约束。
- 每个在途帧独立一套槽 ⇒ 多帧在途不共享、不踩踏；输入张量按值写入输入槽（帧隔离）。
- conv2d 块内核的 im2col 列缓冲是**每个块任务私有的本块列范围缓冲**（`K × ncols`，行步长 ncols，`conv_col_chunk` 内分配、任务结束即释放），不在帧上共享、也不按块数重复全量：块间合计 = `K × out_spatial`。块只写自己的输出列区间，无共享写。
- 动态轴（shape 未知）与 T2 口径一致：执行期按实际张量分配（方案 §2 允许的唯一例外）。
- 不复制权重：plan.operators 的权重由 `bind_frontend_weights` / `bind_weights` 一次回填，执行器只读。

## 7. 交付策略

单一 API + policy 字段（不做双出口）：

| 策略 | 交付语义 | 用例 |
|---|---|---|
| `ordered` | 按提交序交付；交付+丢弃 == 提交 | tests/ai/neural_network/v3/test_executor_delivery_stats.cpp:285（两帧按序） |
| `latest` | 只交付最新完成帧；更早的已完成帧计 `frames_dropped`（过期帧丢弃） | 同上（latest 段取最新 + dropped≥1） |

在途上限：`max_inflight` 满且存在「未开始且未完成」帧 ⇒ 丢弃最旧者（计 dropped）；否则 `submit` 返回 `V3R1008`（调用方背压，bench real 档即按此背压）。

## 8. stats 字段（C16 + §9.1）

`stats()`（src/AI/neural_network/v3/run/executor.cpp:329）返回：

| 字段 | 含义 / 对照 |
|---|---|
| `plan_hash` / `rule_set_version` / `bitmap_version` | 与 plan 内实际值逐字一致（测试对照断言） |
| `delivery_policy` / `inline_policy` / `max_inflight` | 策略名、内联策略名与在途上限（`inline_policy` ∈ auto_single_frame/always/never） |
| `inflight_frames` | 已提交未取走帧数 |
| `node_blocks` | 顺序 == plan.nodes；值 == plan.schedule[i].blocks |
| `block_kernel_nodes` | 实际走块内核的节点数（kind 有实现且开关开；当前 = conv2d 节点数） |
| `block_kernel_fallback_nodes` | plan 声明了 `block_kernel_kind` 但执行器无该 kind 实现（或实例类型不符）⇒ 回落整节点前向的节点数（哲学修复轮 R1；`use_block_kernels=false` 时不计） |
| `frame_slots` / `arena_bytes` | 每帧槽数（来自 plan.memory 槽表）/ plan.memory.arena_bytes |
| `blocks_dispatched` / `blocks_completed` | 派发/完成块任务计数（全部帧累计；内联节点按其 `blocks` 计入，两者恒等） |
| `inline_waits` | 池任务内同步等待次数（生产恒 0） |
| `nodes_inlined` | 由驱动线程内联执行的节点数（裁定放行形态；在途 1 时为非 conv 节点数 × 帧数） |
| `frames_submitted/completed/delivered/dropped/failed` | 帧计数（交付+丢弃+失败对账） |

## 9. 错误码

| 码 | 含义 |
|---|---|
| `V3R1001` | 输入数 ≠ plan.input_values |
| `V3R1002` | 节点输入/输出值不在内存计划，或输入槽未就绪 |
| `V3R1003` | 节点 forward 失败/异常 |
| `V3R1005` | plan.operators 与 nodes 不等长 |
| `V3R1006` | train 变体计划被拒（T7 扩展） |
| `V3R1007` | plan 含桥（桥执行语义未实现；当前 v3 前端不产桥） |
| `V3R1008` | 在途满且无未开始帧可丢（背压） |
| `V3R1009` | 块任务提交失败（池关闭等） |
| `V3R1010` | 线程池未初始化（执行器不 init） |
| `V3R1011` | plan 缺调度条目 / 无节点 / 无输出 |
| `V3R1012` | conv2d 块内核几何非法 |
| `V3R1013` | conv2d 块内核 gemm 失败 |
| `V3R1014` | 别名借用不安全：init 期依赖可达性校验失败（新生产者不传递依赖前一占用者的最后消费者；T5 多分支需编译 pass 同步保证） |

## 10. 测试与取证

| 用例 | 位置 | 覆盖 |
|---|---|---|
| `interpreter_vs_executor_memcmp` | tests/ai/neural_network/v3/test_executor_parity.cpp:157 | 在途 1/2/3 × ordered/latest + 整节点路径，与解释器位级 memcmp（diff 计数 + max_abs 诊断）、stats 对照、inline_waits==0、blocks 对账、重复一致 |
| `sixty_four_nodes_three_frames` | tests/ai/neural_network/v3/test_executor_stress.cpp:208 | 64 节点 × 3 帧：无饥饿（core_threads 口径 ratio ≤1.20、max_threads 口径 ratio ≥0.80，双向断言）、位级一致、两批重复一致；`blocks_dispatched==completed` |
| `ordered_latest_and_stats` | tests/ai/neural_network/v3/test_executor_delivery_stats.cpp:285 | ordered/latest 语义、过期帧丢弃、`V3R1008` 背压、stats 与 plan 对照、inline_waits 反例（池任务内 run_frame ⇒ ≥1）、train 变体拒绝 |
| `alias_borrow_safety_validation` | tests/ai/neural_network/v3/test_executor_delivery_stats.cpp:426 | 别名 init 期依赖可达性校验正反用例：安全别名（新生产者依赖前一占用者最后消费者）Session 有效且执行 diff=0；不安全别名（独立分支复用槽）⇒ `V3R1014` 确定性拒绝 |
| `block_kernel_selection_is_plan_driven` | tests/ai/neural_network/v3/test_executor_delivery_stats.cpp:525 | 哲学修复轮 R1：plan 声明 `block_kernel_kind="conv2d"` 但实例类型不符 ⇒ 回落整节点前向且 `block_kernel_fallback_nodes=1`、diff=0；未知 kind 同样回退；kind 空与 `use_block_kernels=false` 不计回退 |

基准：tests/ai/neural_network/bench_inference_v1v2.cpp:1508 的 `run_v3_tiers` 在 office/official 图档上逐轮交替 V1 / V3-manual / V3-ONNX（每轮先 V1 后两 V3 臂），断言 V3 吞吐 ≥ V1、单帧 e2e p50 ≤ V1、ONNX/manual 吞吐比 ∈ [0.75,1.33]；既有 V2 的 2.5× 与 `lat_ratio<=1.0` 断言一行未动。V3 计划的编译预算缺省 2（`MYLIB_V3_BUDGET` 仅诊断用；选择依据见下方扫描表）。

实测数字（2026-11-15 修复轮 r2；执行器库与三个测试、bench 用正规 CMake 目标构建后实跑，日志见 t4_v3_logs/r2_*.out）：
| 用例 | 实测（2026-11-15 修复轮 r2，内联执行缺省） |
|---|---|
| `test_executor_parity` | plan nodes=37（conv2d=7，multi_block=16，hash=79adde056a44aa0a，budget=4）；**9 档全部 diff=0**（ordered/latest × 在途 1/2/3 + 整节点路径 + `ordered_i1_pool_only`（never 对照）+ `ordered_i3_inline_always`（always 对照））；elems=108864/档（TOTAL 925344，repeat 27216 diff=0）；每档 blocks=320/320；inline_waits=0；内联档 nodes_inlined=120（30 节点 × 4 帧）；`latest_i2/i3` 偶发 delivered=3/dropped=1（随调度波动，非功能缺陷）。**TOTAL elems 读数会随 latest 丢帧浮动（已见 898128 与 952560 两种），判读只看「每档 diff=0」与「每档 elems 与 plan 输出元素数一致」，TOTAL 不是门**（[parity.md](./parity.md) §10 第 9 条） |
| `test_executor_stress` | 64 节点 × 3 帧（池 core_threads=16、max_threads=32、192 块）：ideal_ms=48（core 口径）、ideal_min_ms=24（max 口径）；rep0 actual=33.53ms ratio_upper=0.698 / ratio_lower=1.397，rep1 actual=32.09ms ratio_upper=0.668 / ratio_lower=1.337；断言 best_upper **0.668 ≤1.20**、best_lower **1.337 ≥0.80**（双向）；diff=0；repeat_diff=0；blocks 384/384；inline_waits=0。在途 3 ⇒ 不内联（策略按设计） |
| `test_executor_delivery_stats` | ordered：blocks=14/14、delivered=2、dropped=0；latest：seq=2、dropped=1；背压串含 V3R1008；inline_waits main=0 / pool_task=1（反例检测有效）；train 变体 V3R1006；别名：safe valid=1 blocks=3/3 diff=0（在途 1 ⇒ 3 个节点内联执行仍位级一致）、unsafe V3R1014（含 value/槽/节点名） |
| t9（`t9_v1_v2_outputs_memcmp_identical`） | PASS：memcmp_fail=0 elems=204800（@320）；T10–T13 亦 memcmp_fail=0（2026-11-15 12:50 直跑 + 本轮未改 v1/v2 路径） |
| 定向回归（ctest 14 用例） | 100% 通过（2026-11-15 12:49 基线，55.58s）；本轮改动只落在 v3 executor 与三个 v3 测试/bench，v1/v2 与 registry 面零改动 |
| bench 正式跑 #1（t4_v3_logs/r2_bench_official1.out） | plan nodes=37 hash=37f6f18d44b7ba4d bitmap=1d023c569bc19417 budget=2；real：manual **2.574×**、onnx **2.458×** V1 吞吐（e2e 比 0.367/0.372）→ **PASS**；latency：manual e2e_p50=**141.16ms** vs V1(v3cmp) 145.95ms → **0.967 PASS**、onnx 140.75ms → **0.964 PASS**；latency 档 nodes_inlined=6060（口径 = 30 个「无块内核」节点 × 202 帧：200 计量帧 + 2 帧轮内预热；预热帧与计量帧共用同一 Session，故一并计入 stats）、inline_waits=0 |
| bench 正式跑 #2（t4_v3_logs/r2_bench_official2.out） | real：manual **2.513×**、onnx **2.712×** → **PASS**；latency：manual 141.16ms vs V1 146.09ms → **0.966 PASS**、onnx 142.20ms → **0.973 PASS**；两次一致：V3 单帧比 V1 快 2.7~3.6% |
| 噪声说明 | 同机并行构建（用户 rhi/Vulkan 工作）期间有若干次测量被污染（如 V1 自身 e2e_p50 达 341~412ms、p95>530ms），不采信、不落表；上述两次正式跑为系统空闲窗口（V1 p95 147~157ms），逐轮交替 V1 → V3-manual → V3-ONNX |

**门槛结论（2026-11-15 r2）**：`[BENCH-V3-VERDICT]` real 与 latency **两档均 PASS**（latency 0.964~0.973 ≤ 1.0、real 2.458~2.712 ≥ 1.0×V1），既有阈值/断言行一行未改。bench 进程退出码仍为 2，原因是**既有 V2 断言**（`throughput_v2_over_v1` 2.203/2.394 < 2.5）——该读数属 V2 既有门禁，与 V3 无关，本方案不改它。

内联策略 A/B（office@160，latency 档，V1 与两个 V3 臂同进程同窗口逐轮交替；**逐行标来源文件与帧数口径**——正式跑 200 计量帧、A/B 短跑 60 计量帧，两者另有 2 帧轮内预热）：

| `SessionOptions` | 来源（文件 / 帧数口径） | V1(v3cmp) e2e_p50 | V3-manual e2e_p50 | manual 比 V1 | ONNX 比 V1 | parity |
|---|---|---|---|---|---|---|
| `inline_policy=never`（改动前形态） | `r2_ab_never.out`（A/B 短跑，60 计量帧） | 144.98ms | 151.91ms | 1.048 | 1.045 | diff=0（never 对照档） |
| `auto_single_frame` + `inline_intraop=false`（**本轮缺省**，正式跑 #1） | `r2_bench_official1.out`（200 计量帧） | 145.95ms | 141.16ms | **0.967** | **0.964** | **diff=0** |
| 同上（正式跑 #2） | `r2_bench_official2.out`（200 计量帧） | 146.09ms | 141.16ms | **0.966** | **0.973** | **diff=0** |
| 同上（A/B 短跑复核） | `r2_ab_nointraop_2.out`（60 计量帧） | 156.37ms | 155.73ms | 0.996 | 0.989 | diff=0（九档含缺省档） |
| `auto_single_frame` + `inline_intraop=true` | `r2_ab_inline_intraop.out`（60 计量帧） | 145.77ms | 140.71ms | 0.965 | 0.973 | **diff≠0（1~3 ULP，非确定）⇒ 不采用** |
| 同上 | `r2_ab_inline_nointraop.out`（60 计量帧；文件名与实跑不符——该次实跑打印 `intraop=1`，按打印口径登记） | 145.05ms | 138.88ms | 0.957 | 0.968 | 同上 |

逐格核对说明（2026-11-15 修复审查轮指出后按日志重核）：
- 缺省档的「0.966~0.967 / 0.964~0.973」只来自两次**正式跑**（200 计量帧），不是 A/B 短跑数字；A/B 短跑（60 计量帧）同配置实测为 0.996/0.989。旧表把正式跑数字放进「同进程同窗口 A/B」表、且「141.2~141.2ms」为重复值笔误，均已按日志改正。
- `r2_ab_nointraop_1.out`（60 计量帧）同口径为 manual 1.042、ONNX 1.203，但该次 V1 自身 e2e_p50 被同机并行构建污染（341.6ms），不采信、不落表。
- 更早的块内核 A/B：`fix_ab_kernels.out` / `fix_ab_nokernels.out`（各 3 轮 × 20 帧 = 60 计量帧，均在内联执行上线前，故无 `nodes_inlined` 行）manual/ONNX 比 = 1.048/1.051 与 1.069/1.073 ⇒ 块内核省 4.4ms/帧（156.58→152.22ms），但无内联时两档皆 FAIL。
- parity 列来自 `test_executor_parity` 九档位级对拍（含 `ordered_i1_pool_only` = never 对照、`ordered_i3_inline_always` = always 对照）；A/B 与正式跑本身不做 V3 位级对拍，故该列不对应 bench 日志。
- `nodes_inlined` 口径：A/B 短跑 30×62=1860、正式跑 30×202=6060（= 30 个无块内核节点 ×（60 或 200 计量帧 + 2 帧轮内预热））。

预算扫描（历史基线，`MYLIB_V3_BUDGET` 诊断用；t4_v3_logs/fix_bench_final_b*.out，12:03–12:20；当时无内联执行 ⇒ latency 全 FAIL）：

| budget | real 吞吐比 manual/onnx | latency e2e_p50 比 manual/onnx |
|---|---|---|
| 2 | 2.575 / 2.693 | 1.042 / 1.053 |
| 4 | 2.577 / 2.627 | 1.088 / 1.053 |
| 8 | 2.526 / 2.529 | 1.116 / 1.095 |
| 16 | 2.593 / 2.426 | 1.135 / 1.189 |
| 32 | 2.107 / 1.837 | 1.527 / 2.250 |

缺省仍取 **budget=2**（real 全部 ≥V1 且 latency 最优；预算越大，令牌任务越多、单帧越慢）。内联执行上线后该结论不变（内联减少的是节点交接，与块预算正交）。

归因与修复（P1 硬门闭合路径）：
- 单帧差距的构成（逐节点计时 t4_v3_logs/fix_node_debug.out）：conv2d 7 节点仅 2~3ms/帧（块内核已覆盖，A/B 省 4.4ms/帧）；8 个 c2f（各 12~13ms）+ 1 个 sppf + 7 个 BN（各 5~6ms）共约 140ms，全部是**原子整节点前向**——V3 之前把它们当池任务派发，每节点一次池任务交接，且驱动线程在 `wait_take` 上空等。
- 修复：把这 30 个「无块内核」节点改为**由 API 驱动线程内联执行**（§3.1）。在途 1 时驱动线程本来就在等结果，内联执行既消掉 30 次池任务交接，又把执行留在调用线程上（与 V1 同位置），实测 latency 比从 1.048 降到 **0.966**（两次正式跑一致）。
- 多帧在途不内联：real 档吞吐保持 2.46~2.71×V1（与改动前 2.57~2.69× 同量级，差异在噪声内）。
- 算子内 intraop（用户裁定放行的通道）实测**不能开**：见 §3.1 的 C2 论证与上表 parity 列；这是「位级硬门 > 性能」的取舍，已如实记录。

电源计划与环境：`powercfg /getactivescheme` = `6fecc5ae-f350-48a5-b669-b472cb895ccf (Turbo)`，落盘 t4_v3_logs/bench_power_plan.txt；bench 同机逐轮交替（V1 → V3-manual → V3-ONNX）。本轮未改 `include/runtime/`、`src/runtime/`（git diff 空），线程池 init 口径与既有测试一致；三个执行器测试把 TEMP/TMP 指到 t4_v3_logs/tmp（沿用历史口径）。

## 11. 范围与边界（T4 未覆盖项）

1. **块内核只有 conv2d（单样本 n=1）**：conv2d 走「空间列轴 16 列 tile/尾部单列」块内核（§4）；多批量（n>1）与其余节点块数为完成令牌（不重复计算，但无块内并行）。复合算子（c2f/sppf/detect_head）在 plan 中是原子整节点：在途 1 时由驱动线程内联执行（§3.1，本轮 latency 门的闭合手段），在途 >1 时仍按令牌派发；其**块级**内部并行度（更多核参与）仍需 T3/T5 展开或 T9 块内核，且必须位级对齐后才可启用（§3.1 的 intraop 论证）。
2. **train 变体未实现**：执行器拒绝 train plan（`V3R1006`）；T7 扩展。
3. **桥执行未实现**：plan 含桥 ⇒ `V3R1007`；当前 v3 前端的 canonicalize 明确拒绝桥，故生产计划不含桥。
4. **内联执行只覆盖「无块内核」节点，且只在在途上限 1 时生效**：`InlinePolicy::auto_single_frame` 下，无块内核的节点（含 plan 里 blocks>1 但只做整节点前向的复合节点）由 API 驱动线程内联执行（§3.1，用户 2026-11-15 裁定放行形态）；conv2d 块内核节点仍走池任务。该形态不等待任何子任务（`inline_waits` 仍恒 0），不改 runtime、不改算子数值实现；多帧在途（吞吐模式）不内联，保留帧间并行。
5. **交付策略不含乱序重排窗口**：ordered 只保证按提交序交付，不做超时跳帧；latest 丢弃已完成旧帧，不取消正在执行的帧。
6. **内联节点由 API 驱动线程推进**：单帧在途时帧的推进依赖调用方进入 `run_frame` / `try_take` / `wait_take`（只 `submit` 然后再也不取结果的调用方不会推进帧——这对它也没有可观测后果）。
