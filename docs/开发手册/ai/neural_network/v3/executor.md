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
- [12. pose_head 的 CPU 执行与 GPU 回退（T5/T7）](#12-pose_head-的-cpu-执行与-gpu-回退t5t7)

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
| `DeliveryPolicy` | include/AI/neural_network/v3/run/executor.h:79 | ordered（缺省）/ latest |
| `InlinePolicy` | include/AI/neural_network/v3/run/executor.h:89 | auto_single_frame（缺省，在途上限 1 时内联）/ always / never（对照）。2026-11-15 用户裁定形态 |
| `SessionOptions` | include/AI/neural_network/v3/run/executor.h:92 | max_inflight / policy / use_block_kernels / inline_policy |
| `SessionStats` | include/AI/neural_network/v3/run/executor.h:128 | plan_hash / rule_set_version / bitmap_version / node_blocks / blocks_* / inline_waits / nodes_inlined / frames_* |
| `Delivery` | include/AI/neural_network/v3/run/executor.h:158 | seq / ok / error / outputs / frame_ms |
| `Session` | include/AI/neural_network/v3/run/executor.h:167 | run_frame / submit / try_take / wait_take / stats |

节点块数来源（与 plan 同源、执行期零启发式）：

| plan 字段 | 位置 | 执行器用法 |
|---|---|---|
| `BitmapEntry` | include/AI/neural_network/v3/compile/exec_plan.h:129 | 编译期块划分（space/version） |
| `ScheduleEntry` | include/AI/neural_network/v3/compile/exec_plan.h:144 | `blocks` = 每节点块任务数（执行器直接取用） |
| `MemorySlot` | include/AI/neural_network/v3/compile/exec_plan.h:152 | value → 槽号（含别名复用） |
| `ExecPlan` | include/AI/neural_network/v3/compile/exec_plan.h:169 | 唯一输入（只读） |

## 3. 执行模型（C18）

初始化（`Session::init`，src/AI/neural_network/v3/run/executor.cpp:400）：校验 plan（infer 变体、无桥、schedule 与节点等长、池已初始化），建立「value → 生产者节点」依赖边与「value → 槽号」表，并对每条内存计划别名做 init 期依赖可达性校验（§6，失败 ⇒ `V3R1014`（错误码定义见 src/AI/neural_network/v3/run/executor.cpp:566），Session 无效）。

调度状态机：

1. `submit`（src/AI/neural_network/v3/run/executor.cpp:598）：为帧分配一套 plan.memory 槽（含别名）→ 输入写入输入槽 → 依赖为 0 的节点入就绪队列 → `drive_locked` → 立即返回序号（不阻塞）。
2. `drive_locked`（src/AI/neural_network/v3/run/executor.cpp:772）：从就绪队列取节点，输入槽就绪即派发块任务；整节点前向节点若同节点实例正被其它帧使用，则**保持就绪等待**（`deferred`，不占线程）。
3. `dispatch_node_locked`（src/AI/neural_network/v3/run/executor.cpp:789）：块任务数 = `plan.schedule[i].blocks`；块任务全部提交到库统一线程池后返回。
4. 块完成回调（如 src/AI/neural_network/v3/run/executor.cpp:1282）：`blocks_completed++`、`blocks_done[node]++`；节点块计数满 → `maybe_complete_node_locked`（src/AI/neural_network/v3/run/executor.cpp:1285）只做三件事：发布输出槽、递减消费者依赖、把新就绪节点推入队列，然后让出线程。**回调不递归执行下游节点**。
5. 帧完成：所有节点 done ⇒ 帧 `completed`，`wait_take`/`run_frame` 的等待方被唤醒。

`inline_waits` 口径：`run_frame` / `wait_take` 在 `runtime::in_pool_task()` 为真时计数（「1 个池线程等 K 个块」坏形态）。生产调用方在主线程调用 ⇒ 恒 0；测试用池任务内 `run_frame` 反例证明计数器接线有效（见 §10）。

### 3.1 驱动线程内联执行（2026-11-15 用户裁定，方案 §7）

**为什么需要它（实测归因）**：office@160 的 37 节点图里 conv2d 只有 7 个（合计约 2~3ms/帧，块内核已覆盖），真正的大头是 8 个 c2f（各约 12~13ms）、1 个 sppf、7 个 BN（各约 5~6ms）——这些节点在 plan 里是**原子整节点前向**：V3 把它们投进池任务，每次都要池任务交接；而 V1 是在调用线程上顺序执行它们（`InferenceEngine::predict`，src/AI/neural_network/inference/inference_engine.cpp:517）。逐节点计时见 2026-11-15 r2 前的诊断日志 t4_v3_logs/fix_node_debug.out。

**形态**（`InlinePolicy::auto_single_frame`，缺省）：`Session::init`（src/AI/neural_network/v3/run/executor.cpp:400）对「无块内核」的节点置 `inline_ok`（conv2d 有块内核，仍走池派发）；`dispatch_node_locked`（src/AI/neural_network/v3/run/executor.cpp:789）不再给它们派发池任务，而是压入**内联就绪队列**并 `notify`；`run_frame` / `try_take` / `wait_take` 的等待循环里由 API 调用线程取走（`pop_inline_locked`，src/AI/neural_network/v3/run/executor.cpp:1067）→ **解锁**执行 `execute_inline_job`（src/AI/neural_network/v3/run/executor.cpp:1097）→ 回锁 `finish_inline_done`（src/AI/neural_network/v3/run/executor.cpp:1196）发布输出并推进依赖。

为什么不违反 C18/§9：

- **不等待**：内联执行只是「本线程算」，不 `wait`/`get` 任何子任务 ⇒ `inline_waits` 恒 0（硬门未动）；内联节点数进 `stats().nodes_inlined`。
- **不占池线程**：执行者是 API 驱动线程（非池 worker）；池任务仍是「提交即回退」。
- **不改 runtime**：`include/runtime/**`、`src/runtime/**` 零 diff（thread_pool.* 语义/init 口径未动）。
- **不改数值**：内联执行就是**同一次 `op->forward` 调用**（同一算子路径、同一单线程内核、同一归约顺序），只改「在哪算」⇒ 与解释器位级一致（parity 九档 diff=0，含内联档与池-only 对照档，§10）。
- **在途 > 1 不内联**：多帧在途时若让驱动线程逐节点内联，会把复合节点串回单线程、牺牲帧间并行；故缺省只在**在途上限 1（单帧延迟模式）**内联，`always` / `never` 仅作诊断/对照。

**关于「复用 AI 层 intraop 封装」（用户裁定放行项，实测结论）**：`SessionOptions::inline_intraop` 提供该通道（内联 forward 外套 `core::intraop_subtask_scope(hardware_concurrency)`，与 V1 同口径），但**缺省关闭**，原因是 C2 位级硬门优先：

- 算子内 conv 并行（src/AI/neural_network/operators/conv2d_operator.cpp:179 `conv_col_slice`）按「行单元 = oh 段」切块，块首列 `j0 = oh0*Wout`（office 图 Wout=40/20/10/5）**不是 16 列对齐**；而 gemm 的向量微核按「列在 N 中的位置」分类（整 16 列走 FMA 微核、尾列走标量余数）⇒ 同一列在块内与整段里落到不同路径，实测 1~3 ULP 差异；
- `decide_intraop` 的块数按实测负载自适应 ⇒ 每次运行块数可能不同 ⇒ 差异**非确定**（r2 实测：同一 parity 用例三次跑分别 1/4/2 个输出张量不一致，实测位模式与逐次差异见 t4_v3_logs/evidence_summary.txt 的「intraop 通道实测」段）；
- 要做到位级只能改共享算子的切分口径（`intraop_*`/operators 的 v1/v2 生产行为改动）——C1 明令禁止，且会改 V1 基线比特。故 intraop 通道保留为**显式可选**。**T9 已把执行器 conv2d 块内核的 16 列对齐做成位级**（§4；0~32 块逐字节一致，见 [parity.md](./parity.md) §5），但**算子内 intraop**（src/AI/neural_network/operators/conv2d_operator.cpp:179 的 `conv_col_slice` 行段切分）仍未对齐——两者不是同一条切分路径，故本开关缺省仍为 false，残余与下一步见 [parity.md](./parity.md) §8。

实测（同一窗口、office@160、latency 档 200 帧，V1 作比）：`inline_intraop=false` 时 V3-manual e2e_p50 比 V1 = **0.966~0.967**、V3-ONNX = **0.964~0.973**（两次正式跑）；`inline_intraop=true` 时 0.957~0.973（同为 PASS）但 parity 失败 ⇒ 采用 false。

T9 对拍复测（2026-11-17，office 37 节点 @160，[parity.md](./parity.md) §8）：`inline_intraop=false` 内联执行 vs 解释器 **bit_equal=YES diff=0**（`nodes_inlined=30`、`inline_waits=0`）；`inline_intraop=true` **bit_equal=NO**，且区间**运行相关**（T9 两次观测：差异 53913~59510 与 59911~61111 / 75600、max_abs 1.72e-05~4.58e-05、max_ulp 65536~294912；T12 文档取证 2026-11-18：差异 53836、max_abs 1.52588e-05、max_ulp 65536，`t12_v3_logs/qa_docs_inline_intraop.out`）。该档按定义非确定、数字只作量级证据、**不得当门**；三段观测与判读口径见 [parity.md](./parity.md) §8。结论不变：缺省保持 false。

**时效限定（2026-11-22，T5 手册同步；T6 定稿补正）**：上文「1~3 ULP 差异、非确定 ⇒ 采用 false」以及「算子内 conv 并行仍未 16 列对齐」的表述，都是 **T4 之前**（conv 列单元未对齐）的实测口径。T4 已把共享算子的 conv 列单元从「行单元（oh 段）」改为 **16 列 tile + 尾部单列**（与 v3 块内核同口径），并证明算子内并行开/关两态 **memcmp==0**（[parity.md](./parity.md) §5、方案 §8.1）。**T6 已补上「经 v3 内联通道」的位级复验**：160/320/640 三档、两臂 vs 解释器全部 `bit_equal=YES`、`diff=max_abs=max_ulp=0`，640 档 `parallel_calls>0`（非空过），同窗 A/B 约 −30%（§10.3 ②③）。即便如此，开关**缺省仍是 false**——**用户 2026-11-22 已裁定不翻缺省**（demo 显式开），翻它须另立裁定 + 全量回归，子代理不得擅自改动。历史结论与数字保留不改，只加此时效限定。

## 4. 块内核与性能口径

| 节点类型 | 块语义 | 位级口径 |
|---|---|---|
| `conv_col_chunk` / `im2col_cols_into`（conv2d 块内核，单样本 n=1） | 按**空间列轴（N 维）**把 `out_spatial` 列切成 `blocks` 段：每块只对自己的列区间做 im2col（src/AI/neural_network/v3/run/executor.cpp:152）→ 单线程 gemm → bias（src/AI/neural_network/v3/run/executor.cpp:195）；块间输出列区间互不重叠、无跨块归约。块界必须落在 **16 列边界**（或全局尾部余数 `out_spatial%16`）上 | 整 16 列块走 gemm 的 AVX 微核 FMA 链、尾部余数列走 gemm 的标量余数路径——与解释器整段 gemm 对每一列的路径、K 序归约逐位相同 ⇒ parity 的 memcmp 全等（diff=0） |
| 其余算子 | 1 个整节点前向任务 + （`blocks-1`）个完成令牌任务 | 与参考解释器相同的前向调用 ⇒ 位级一致；完成令牌不重复计算 |

为什么这样切：① 切分轴与 V1/V2 的算子内并行同轴（`src/AI/neural_network/operators/conv2d_operator.cpp:107` 起：空间列动辄上万、M 只有 16~64，按 M 切吃不满核），单帧内即获得与 V1 同级的算子内并行度；② **每块只做自己列范围的 im2col**，不再有「全量 im2col 前置任务」——既省一次池任务往返，也避免整节点列缓冲的共享写；每块列缓冲大小 = `K × ncols`，块间合计 = `K × out_spatial`（与整节点全量列缓冲同级，不随块数翻倍）。③ 块界取 16 列边界是为了位级：gemm 的向量微核按 16 列一块处理、尾部余数列走标量路径；任意切块会让同一列在不同调用里落到不同路径（FMA vs 标量），产生 1e-5 级差异（2026-11-15 修复轮实测 max_abs=3.81e-05），故块界与 gemm 的列分块对齐后 diff=0。④ 多批量（n>1）与输出/输入槽重叠、非 image 布局一样退回整节点前向（同一解释器调用路径），不做带风险的内核。

为什么整节点前向要串行：v1/v2 算子实例存在可变前向缓存（conv2d `cached_input_`/`cached_col_`、pooling `cached_input_`、silu `cached_input_`、BN `xhat_` 等），**不能在同一实例上并发调用 forward**；块内核只读权重/输入、写本帧本节点输出，因此可跨帧并发。块内核之外的整节点前向按「同节点跨帧单飞行」串行（§5）。

范围声明（哲学修复轮 R1 更新，T12 精确化）：块内核能力由注册表声明——`OperatorDesc::block_kernel_kind`（当前只有 `conv2d` 登记为 `"conv2d"`），编译期快照进 `ExecPlan::PlanNode::block_kernel_kind`；执行器 `Session::init` **只按 plan 字段**选择实现（src/AI/neural_network/v3/run/executor.cpp:448 起），不再按 `op_key` 字符串硬编码。**准确表述**：已注册表化的是**选择**（plan 字段 → 是否走块内核），**实现表仍编译期固定**——`pick_block_kernel`（src/AI/neural_network/v3/run/executor.cpp:1405）内只有 `kind == "conv2d"` 一条实现分支（且要求实例是 `Conv2dOperator`）与对应的 `conv_col_chunk` 派发路径；新增块内核**仍需在 `pick_block_kernel` 加实现分支并提供位级用例**，注册表声明只决定它是否被选中。kind 有实现（且实例类型相符、`use_block_kernels=true`）⇒ 走块内核；kind 非空但找不到实现 ⇒ 回落整节点前向并计入 `stats.block_kernel_fallback_nodes`（可证回退，不是错误）。其余重节点（c2f/sppf/detect_head 等复合算子）在**在途上限 1 时由驱动线程内联执行**（`InlinePolicy::auto_single_frame`，拿到算子内 intraop 并行，见 §3.1）；在途 > 1 时其块数按完成令牌派发——块计数与依赖语义完整、不做重复计算，但该节点的实际计算是单任务（帧间并行优先）。该字段与 `PlanFusion` 同口径不入 canonical_json/plan_hash（保 T2 基线 `dc1972e3b1876bbb` 逐字节不变）。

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

`stats()`（src/AI/neural_network/v3/run/executor.cpp:330）返回：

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
| `V3R1015` | **GPU 惰性镜像物化失败**（T6 M1，2026-11-22）：`ensure_cpu_mirror` 的 owner 不符（槽已被别名新值接管）或 D2H 下载失败。**抛出方是 `gpu_executor`**（登记在本表只为 V3R10xx 单表可查，见 [gpu_backend.md](./gpu_backend.md) §11.6）；刻意**不混入** `gpu_fail_fallback_nodes`，单独计 `GpuFrameStats::mirror_failure_nodes`，失败帧经 `GpuExecSession::last_frame_mirror_failure_nodes()` 取证。**该计数在三处计入**：①调 GPU 前保守物化（白名单外算子，§11.6）；②回退前物化输入镜像；③收输出物化（帧末兜底） |
| `V3R1016` | **GPU 命令批帧末提交失败**（T6 M2，2026-11-22；抛出方 `gpu_executor`）：帧末**显式** `end_batch_submit()` 失败 ⇒ 批内 dispatch 未执行/写入对 CPU 不可见，该帧**直接失败、不下载 outputs**（绝不交出半计算的字节）。批状态由 RAII `frame_batch` 收口：正常路径先显式关批（清 `active`，析构不重复提交）；**任何早退路径**（V3R1001/1002/1005/1015 等）由析构兜底 `end_batch_submit()`，该兜底失败的返回值被丢弃（早退帧已有自己的错误码，兜底只为不留开着批）；`begin_batch` 被拒（已有别人的批）⇒ 不抢批、`batch.calls=0`、静默走逐节点提交。批模式缺省关（`batch_kernels=false`），负结果与开关见 [gpu_backend.md](./gpu_backend.md) §11.7 |

## 10. 测试与取证

| 用例 | 位置 | 覆盖 |
|---|---|---|
| `interpreter_vs_executor_memcmp` | tests/ai/neural_network/v3/test_executor_parity.cpp:157 | 在途 1/2/3 × ordered/latest + 整节点路径，与解释器位级 memcmp（diff 计数 + max_abs 诊断）、stats 对照、inline_waits==0、blocks 对账、重复一致 |
| `sixty_four_nodes_three_frames` | tests/ai/neural_network/v3/test_executor_stress.cpp:208 | 64 节点 × 3 帧：无饥饿（core_threads 口径 ratio ≤1.20、max_threads 口径 ratio ≥0.80，双向断言）、位级一致、两批重复一致；`blocks_dispatched==completed` |
| `ordered_latest_and_stats` | tests/ai/neural_network/v3/test_executor_delivery_stats.cpp:285 | ordered/latest 语义、过期帧丢弃、`V3R1008` 背压、stats 与 plan 对照、inline_waits 反例（池任务内 run_frame ⇒ ≥1）、train 变体拒绝 |
| `alias_borrow_safety_validation` | tests/ai/neural_network/v3/test_executor_delivery_stats.cpp:426 | 别名 init 期依赖可达性校验正反用例：安全别名（新生产者依赖前一占用者最后消费者）Session 有效且执行 diff=0；不安全别名（独立分支复用槽）⇒ `V3R1014` 确定性拒绝 |
| `block_kernel_selection_is_plan_driven` | tests/ai/neural_network/v3/test_executor_delivery_stats.cpp:525 | 哲学修复轮 R1：plan 声明 `block_kernel_kind="conv2d"` 但实例类型不符 ⇒ 回落整节点前向且 `block_kernel_fallback_nodes=1`、diff=0；未知 kind 同样回退；kind 空与 `use_block_kernels=false` 不计回退 |

基准：tests/ai/neural_network/bench_inference_v1v2.cpp:2015 的 `run_v3_tiers` 在 office/official 图档上逐轮交替 V1 / V3-manual / V3-ONNX（每轮先 V1 后两 V3 臂），断言 V3 吞吐 ≥ V1、单帧 e2e p50 ≤ V1、ONNX/manual 吞吐比 ∈ [0.75,1.33]；既有 V2 的 2.5× 与 `lat_ratio<=1.0` 断言一行未动。V3 计划的编译预算缺省 2（`MYLIB_V3_BUDGET` 仅诊断用；选择依据见下方扫描表）。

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

**时效限定（2026-11-22 T5 手册同步，与 §3.1 一致；T6 定稿补正）**：上表 `inline_intraop=true` 两行的「diff≠0（1~3 ULP，非确定）⇒ 不采用」是 **T4 之前**（conv 列单元未对齐）的实测结论。T4 已把共享算子的 conv 列单元改为 **16 列 tile + 尾部单列**并证明算子内并行开/关两态 **memcmp==0**（[parity.md](./parity.md) §5、方案 §8.1）；**T6 已补「经 v3 内联通道」的复验**（160/320/640 三档两臂 `bit_equal=YES diff=0`、640 `parallel_calls>0`、同窗 A/B 中位 0.681/0.703，§10.3 ③②）。**缺省仍为 false 是用户 2026-11-22 的裁定**（demo 显式开），不再是「因为位级不过」。历史行与数字保留不改，只加此时效限定（T4 后 T5 的 CPU 臂实测同样不构成该开关的位级结论，见 §10.2）。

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
- 算子内 intraop（用户裁定放行的通道）**T4 前**实测不能开（位级失败；时效限定见 §3.1 与上表注）：见 §3.1 的 C2 论证与上表 parity 列；这是「位级硬门 > 性能」的取舍，已如实记录。

电源计划与环境（以下为 2026-11-15 T4 复跑窗口；T5 取证窗口的电源方案为 **Silent**，见 §10.2）：`powercfg /getactivescheme` = `6fecc5ae-f350-48a5-b669-b472cb895ccf (Turbo)`，落盘 t4_v3_logs/bench_power_plan.txt；bench 同机逐轮交替（V1 → V3-manual → V3-ONNX）。本轮未改 `include/runtime/`、`src/runtime/`（git diff 空），线程池 init 口径与既有测试一致；三个执行器测试把 TEMP/TMP 指到 t4_v3_logs/tmp（沿用历史口径）。

### 10.1 T2 性能调试层（`MYLIB_V3_PROFILE`）：开关、产物与字段口径

**开关（唯一途径）**：编辑 include/AI/neural_network/v3/run/profile_switch.h:18，把 `MYLIB_V3_PROFILE` 从 0 改成 1，重建 `mylib_ai_neural_network_v3_executor` 与目标可执行；**没有 CMake option、不加 `-D`、不改缓存**（C7 禁区）。入口 TU 需在命名空间作用域声明层实例 `MYLIB_V3_PROFILE_DECLARE_LAYER(g_v3_profile)`（关闭态展开为空）；bench 已在 tests/ai/neural_network/bench_inference_v1v2.cpp:145 挂好，新增入口照抄两行。**取证完必须改回 0 并重建**，否则后续所有基准都在插桩态下测。

**产物**：退出期由 `layer` 析构直写 cwd 三个文件——`v3_profile.json`、`v3_profile.csv`（13 字段：frame / node / op_key / backend / path / wall_ms / peak_concurrency / dispatched_tasks / task_ms_mean / task_ms_p50 / task_ms_p90 / upload_bytes / download_bytes）、`v3_profile_frames.csv`（6 字段：frame / frame_ms / nodes / dispatched_tasks / upload_bytes / download_bytes）；退出路径只用 C 标准 I/O，不碰 message 模块（C3）。控制台只有 stderr 汇总行 `[v3-profile] rows=… frames=… csv=ok frames_csv=ok json=ok -> <json 路径>`——**逐算子 `[v3-profile][row]` / 帧级 `[frame]` / 位级 `[gate]` 行只由 tests/ai/neural_network/v3/test_v3_profile_layer.cpp 打印（:474 / :543 / :592），bench 路径没有这些行**。方案 §6 前置条件 4 把三类行一并写成调试层控制台产物，属**方案侧描述偏差**（T5 修复审查已确认），不是实现缺口：四道门所需数据 100% 在 CSV/JSON 中。

**字段口径（判读前必读）**：

- `wall_ms`：该节点「首个执行单元开始 → 末个执行单元结束」的跨度，**不含该节点在池队列里的排队等待**；内联节点只有 1 个执行单元 ⇒ 就是那次 `forward` 的墙钟。
- `peak_concurrency`：按 **(帧, 节点)** 采样的同时活跃执行单元峰值。只能回答「**该节点内的块是否全部并发**」（`peak == dispatched` ⇒ 本节点满并发）；**不得据此宣称池占用率 / 池未被用满**（裁定 C，方案 §4.1）。
- `dispatched_tasks`：执行器投递的**执行单元**数 = plan.schedule 的 `blocks`（内联节点 = 1）；**不含算子内部的 intraop 块数**（本层观测不到算子内线程）。
- `path`：`inline`（驱动线程内联）/ `pool`（线程池任务）/ `gpu_seq`（GPU 顺序单帧路径）。
- `frame_ms`：submit → 最后节点完成，与交付侧 `Delivery::frame_ms` 同口径。

**已知限制**：

- `next_seq_` 是实例级从 1 起 ⇒ 同进程两个 V3 前端（manual / ONNX）帧号重复：CPU 臂 518 行 = 37 节点 × 7 帧 × 2 前端，同一 frame 号下同一节点出现两次（第 1 次 V3-manual、第 2 次 V3-ONNX）。两者顺序执行、层内按提交序删除，**row 不混行**；分析按 `(node, op_key)` 聚合即可，不要按帧号去重。
- 同进程 CPU + GPU 双臂同开 profile 会撞车（`next_seq_` 未改），需先修帧号再说。
- `timeline` 不再结构性恒为 `[]`（T4 修正过期证据）：T1 已交付后端无关的时间戳抽象 `rhi::debug::perf_timeline`（DX12 实现已在 `src/rhi_dx12/dx12_backend_register.cpp:70-73` 注册 resolver，`get_perf_timeline()` 在 DX12 可用），v3 profile 侧的 sink 适配与惰性挂接也已落地——`timeline_begin_frame()` 在每帧起点尝试 `attach_rhi_timeline()`（`src/AI/neural_network/v3/run/profile_layer.cpp:578-586`），后者经 `set_timeline_sink()` 装适配器（`:660-670`），执行器 GPU 帧起点经 `V3PROF_TL_BEGIN_FRAME()` 驱动（`src/AI/neural_network/v3/run/gpu_executor.cpp:535`）。旧表述「`attach_rhi_timeline()` / `set_timeline_sink()` 全仓无调用者、`g_tl_attached` 恒 false」属 T1 时代结论，已过期。挂接仍以 `get_perf_timeline()` 实际可用且有 active layer 为前提：两态不齐时保持 no-op、timeline 为空，不假装可用；DX12 + 开态可产出时间轴。因此「不能判断 GPU 在算还是在等」（S2）不再是结构性限制，改为按 resolver/layer 实测可用性判断。依据：`include/AI/neural_network/v3/run/profile_layer.h:132-177`、`src/AI/neural_network/v3/run/profile_layer.cpp:578-586,660-670`。

**关闭态零开销（C1）**：关闭构型下 `v3_profile.*` / `[v3-profile]` / `MYLIB_V3_PROFILE` / `__prof` 等在目标 obj/exe 的 strings 检索 **0 命中**；同一 obj 内 `V3R1003` 等既有串可命中，作**检索灵敏度对照**（证明检索不是空转）。

### 10.2 T5 profile 取证结论（office@640，2026-11-22，第 3 棒）

**环境**：AMD Ryzen 9 9955HX（16C/32T），电源方案 Silent；office@640、latency 档（在途上限 1）；同进程逐轮 V1 → V3-manual → V3-ONNX 交替。原始产物、逐 run 窗口质量与判读口径见 old/t5_logs/T5_evidence.md（ON 共 6 个 run：on_cpu_1..4 / on_gpu_1..2），该报告的窗口质量结论是**无干净窗**——时序只用相邻交替 A/B 比值，绝对秒数仅参考。

**逐算子（CPU，V3-manual，4 次 ON 等权平均，37 节点；占帧比分母 = 该 run 的 `frame_p50` 均值 2309.5 ms —— T5 历史基线、BN 修复前的数，T6 修复后见 §10.3；分子含 2 帧 warmup，故逐行合计 100.7% 略过 100）**：

- `c2f` 8 节点合计 **73.2%**（1691.5 ms）：前三热点 node 10 / 14 / 6 = 11.25% / 10.24% / 10.09%，**合计 31.6%**；单节点墙钟 **185–260 ms**，全部 `path=inline`、`dispatched=1`、`peak=1`。
- `batch_norm` 7 节点 **17.9%**（412.6 ms：5 个 72–78 ms 大节点 + 2 个 18 ms）；`sppf` 4.2%（96.9 ms）；`detect_head` 4.1%（94.9 ms）。
- 7 个 conv2d pool 节点合计 **0.49%**（11.2 ms），任务时长 0.8–4.3 ms/块。
- 注：node 0 的 conv2d `wall=0.000 ms` 成因未取证，单独列出、不参与热点排序。

**并发度（裁定 C 口径）**：

- 30 个 inline 节点占逐算子 wall 总量 **99.5%**（2314.1 / 2325.3 ms），`dispatched=1 / peak=1` ⇒ 单投递单元顺序执行。
- 7 个 pool 节点（全是 conv2d）`peak == dispatched` 有 **7/7**、`peak < dispatched` 为 0 ⇒ 就「该节点内块是否全部并发」这一问，**7 个 pool 节点全部是块级满并发**；但 `dispatched` 本身仅 1–2 块（6 个 2 块 + node 0 的 1 块），**不能由此推论池是否被用满**。
- 有效并行度 = Σ(`dispatched_tasks` × `task_ms_mean`) / `frame_ms` = **0.9957–0.9999**（4 次 ON）⇒ 执行单元核时 ≈ 帧时，即**执行器记账口径下执行链 ≈ 单线程**。限定：`inline_intraop` 缺省 false ⇒ `intraop_subtask_scope(0)` ⇒ 算子内并行闸门关，配置层面可解释这一记账；本层只看执行器投递单元，**不可观测算子内部线程，也不涉及池占用率**。

**帧分段**：逐算子 `wall_ms` 之和解释 CPU 帧时间 **99.1–99.5%**；驱动/提交/排队等未计入部分 **<1%** ⇒ 优化主战场在算子执行本身，不在帧框架开销。

**观察者效应（T2 插桩 on/off，相邻交替、同参数）**：V3-manual `frame_p50` 比 = **1.0089 / 0.9436**（均值 0.9762，±6%）；同构 OFF 自身散度就有 **6.6%**（2292.9 → 2444.4 ms）⇒ 该采样深度**无法把插桩成本从运行间噪声里分辨出来**，`|比−1| < 6%` 只是上界，且该比值含编译差异（两个 exe）而非纯插桩成本。点估计不具方向性，**不能**据此说「ON 更快」。

**阶段 1 门位（C12：只报数，不判 FAIL）**：

- CPU 单帧 p50 = **2309.5 ms**（**历史 T5 基线**：BN 循环修复**前**的二进制，ON 4 次均值；区间 2184.7–2420.5），对阶段 1 带 1.5–1.0 s **带外**（高于下沿 1.5 s 约 **54%**）。**T6 修复后同参数同档已降到 276 ms 量级；显式开 intraop 后（i=1）同窗四跑 p50 = 185.0 / 199.4 / 206.2 / 238.4 ms、中位 202.8 ms（`old/t6_ab2_logs/AB2_report.md` §2），见 §10.3**（跨批、非同窗，**不可与 2309.5 相减**）。
- 同窗 `V3-manual / V1` = **0.98–1.03** ⇒ **V3 CPU 相对 V1 无收益**（与「执行链 ≈ 单线程」一致）。**该结论有时效**：它是 BN 修复前的口径；修复后同窗 `V3/V1c` 已到 0.878–0.944（`inline_intraop=0`）/ 0.586–0.821（`=1`），见 §10.3 ②。
- DX12 单帧 **195.688 ms**（干净窗 `on_gpu_1`，**T5 历史值，已换代**）= 同阶段 CPU 2309.5 ms 的 **0.085×**（≈1/11.8），方向满足「DX12 不慢于同阶段 CPU」。⚠ 口径（S1）：这是**跨设备比值**，**不是同设备加速比、也不是同窗 A/B**——分母 CPU 的 2309.5 ms 是另一次 4 次 ON 的均值、分子来自 `on_gpu_1` 的 3 帧；且 195.688 ms 属 **BN 修复前**。**当前口径**：GPU 单帧 **≈150 ms**（融合 arm 实测 `frame_p50_ms=148.544`，`old/t6_fusion_arm/runs/gpu_f1_1/console.log`；未融合 `gpu_f0_2` = 188.420 ms，同批）；195.688 ms 只作历史锚点，**不得**与 148.544/188.420 相减或重算 0.085×。T6 惰性镜像后的 GPU 同窗比值是 **0.62–0.73**（eager→lazy，见 [gpu_backend.md](./gpu_backend.md) §11.6），与本比值不是同一个量、**不得混用**。
- 口径提醒：方案里的阶段目标带是**方向门不是硬门**（C12）；硬门（位级、禁区零改动、证据质量）本阶段未被这些数字破坏，但「门都过」不等于「有性能进步」——本轮如实结论是 **CPU 侧没有性能进步**，进步要靠下面的候选面。

**后续候选（按证据强度排序）**：

1. **c2f 节点内并行（CPU）**：占帧 **73.2%**、并行度 ≈1.0，上限最大、证据最硬（wall / 占帧 / path / peak 四字段互证）；T4 已铺好块级位级前提（conv 列单元 16 列 tile + 尾部单列）。T6 已补 640 位级门与同窗 A/B（§10.3 ②③），但 **`SessionOptions::inline_intraop` 缺省已由用户 2026-11-22 裁定保持 `false`**（demo 显式开）；翻缺省仍须另立裁定 + 全量回归。
2. **BN + SiLU（+concat）融合**：CPU `batch_norm` **17.9%** / GPU `batch_norm + silu + concat = 22.8%`，两侧独立采样同量级；每个 BN 是一次整张量读写，融合可去掉一轮 HBM 往返。**注（2026-11-22）**：上列 17.9% 是 BN 循环修复**前**的占比；修复后 c2f 内的 BN 已从 **91.77% 降到 13.01%**、帧时间降到 276 ms 量级，"融合可去掉一轮 HBM 往返"的收益面同步缩小——**融合阈值（整网）仍未测**，见 §10.3 ⑥。
3. **GPU 逐节点同步/驻留（DX12）**：**改造前**每帧 37 次节点级 `downloads`（D2H 65.9 MB）+ 8.0 MB H2D（T5 台账），帧时间 99.6% 落在逐节点 wall；字节量 ≈0.35 GB/s 远低于 PCIe 上限 ⇒ 怀疑点是 37 次 `submit→wait` 的固定开销，但「GPU 在等」无时间轴证据（裁定 D），证据强度中。**T6 已落地该候选**：惰性 CPU 镜像把 `downloads` 压到 **1/帧**、D2H **4,838,400 B/帧**，同窗比值 **0.62–0.73**（[gpu_backend.md](./gpu_backend.md) §11.6）；`submit→wait` 固定开销这一归因仍缺时间轴。
4. **隐式 GEMM**：现有 profile 无 im2col 内存流量/缓存命中字段，无法量化收益，证据不足。

### 10.3 T6 优化后（2026-11-22，第 3 棒）：BN 循环修复 → `inline_intraop` 640 位级门

> 口径（C11）：本节时序只用**同窗成对比值**，绝对秒数一律带窗口/来源标注；跨窗、跨二进制**不得相减**。数字逐字取自 `old/t6_bn_logs/REPORT.md`、`old/t6_ab2_logs/AB2_report.md`、`old/t6_bit640/bit640_report.md`。

**① BN 推理归一化循环重写（占帧 91.8% 的单点被打掉）**

`BatchNormOperator::forward` 的推理归一化循环原为「每通道扫一遍整块 + `if ((idx/spatial)%C != c) continue`」⇒ O(N·C²·H·W) 次判断 + 每元素两次整数除/取模。改为「通道 → 样本 → 空间」连续遍历后，**每个元素的算式与顺序逐字不变**（仍 `xhat=(x−mc)*inv_std` → `y=gc*xhat+bc`，未预计算 scale/shift），训练态的均值/方差归约**未动**（详见 [batch_norm_operator.md](../operators/batch_norm_operator.md) §5.7）。

| 项 | 改前（`old/t6_c2f_logs/c2f_640`，含 c2f 探针开销） | 改后（`old/t6_bn_logs/perf/run1` / `run2`） |
|---|---|---|
| V3-manual 帧 p50 @640（latency 5 帧） | 2499.887 ms（干净参考 2257.860，`old/t5_stats_logs/r2`） | **276.224 / 274.262 ms** |
| V3-ONNX 帧 p50 | 2471.082 ms（干净参考 2183.320） | 288.696 / 285.413 ms |
| V1(v3cmp) 帧 p50 | 2388.543 ms（干净参考 2444.295） | 298.589 / 293.306 ms |
| 整跑墙钟（同参数） | ≈130 s | **17.5 / 16.8 s** |

c2f 构成复测（`MYLIB_C2F_PROFILE=1`，640，3 帧）：c2f 每帧 **1930.6 → 136.368 ms**；其中 BN **1771.729 → 17.746 ms**（占 c2f 墙钟 **91.77% → 13.01%**，单次 49.215 → 0.493 ms，有效带宽 **0.054 → 2.5966 GB/s**）；conv 115.048 → **77.681 ms**（占 5.96% → **56.96%**）；silu 31.957 → 29.314 ms（占 1.66% → 21.50%）。`plan_hash` 两档逐字未变（缺省 `5952f002b21f1ab6` / bitmap `1d023c569bc19417`；`MYLIB_V3_BUDGET=4` 为 `bb0067336ec62d80` / `00d2fec441a14819`）——**T9（融合缺省开）后仍逐字不变**（bench 侧 `opts.enable_fusion = fusion_arm` 是显式赋值，且该两档注册表不含融合规则）。

**位级证据（BN 本体）**：`MYLIB_BN_HASH=1` 门控哈希探针，640 与 160 两档各 **2115 条 `[bn-hash]` 行，改前/改后排序多重集逐行 0 差异**（行序本身受多线程交错影响——同一二进制连跑两次逐行差 307/2115，故只能按多重集比对）；未设 env 时 `[bn-hash]` 行数 **0**（零输出零遍历）。训练态**未做**位级比对（本轮只证推理路径）——**如实登记为遗留**。

**② T5 的「intraop 无收益」结论在 BN 修复后不再成立**

同窗 A/B（office@640、latency 5 帧、8 跑 4 对交错、env `MYLIB_V3_INLINE_INTRAOP=0/1`）：`p50(i=1)/p50(i=0)` 中位 **0.681（V3-manual）/ 0.703（V3-ONNX）**，4 对两臂 **8/8 同向**，最差一对仍 −15.7%；对照臂同窗漂移 ≤8.3% 且方向混杂 ⇒ 效应量约 **−30%**。

决策器账（`[INTRAOP-STATS]`）：640 每帧 **63 次决策**；BN 修复前 `parallel_calls=192`（`old/t5_stats_logs/r2`，14 帧组）→ 修复后 **680~735**；`not_worthwhile` **607 → 66~114**；而 `decisions=882`、`decisions_by_kind=conv2d:784/pooling:42/concat:56` 与修复前**逐字相同** ⇒ 计划与调用结构没变，变的只有决策器的运行期输入/学习状态（开销滑窗 `overhead_samples` 180→662–716）。**该因果链未单点证明**，AB2 §8 只登记观测。

**③ 640 位级门（T6 新增诊断档）**

`test_op_parity_operators` 的 `T9_MEASURE_INLINE_INTRAOP=1` 诊断档新增 `T9_INLINE_INTRAOP_HW`（输入边长参数化，缺省 160）。实测：**160 / 320 / 640 三档、两臂（`inline_intraop=false` / `true`）vs 解释器全部 `bit_equal=YES`、`diff=max_abs=max_ulp=0`**（640 档 elems=1209600、`nodes_inlined=30`、`inline_waits=0`、`rejected_degraded=0`）；640 档 `parallel_calls` 单帧 **1~46**（7 次复跑**全部 >0**，按种类拆分显示几乎全由 conv2d 贡献）⇒ **不是「空过」**。

**局限（不得当门）**：单帧、单随机种子；`parallel_calls` 逐次抖动可达 40 倍（决策器按实测耗时窗 + 冷启动 probe）⇒ 证据强度 =「至少 1 次 conv2d 真并行」，bench 的 680~735/帧组才是稳态；该档 `verdict=记录（本轮位级）`，**不参与缺省 PASS/FAIL**。

**④ demo 口径（用户 2026-11-22 裁定）**：`SessionOptions::inline_intraop` **缺省不翻**（保持 `false`），由 `run_yolov8` 的 CPU 臂**显式开**，并把该臂改为 latency 形态（`max_inflight=1` + `policy=latest`）+ 异步泵（主线程只采集/显示、worker 调 `Session`）——否则内联不生效（`inline_mode_` 只在 `max_inflight==1` 时为真）。读数与语义见 [demo.md](./demo.md) §3.1。**GPU 臂的 `GpuExecOptions` 无同名字段，本次裁定不涉及 GPU 臂。**

**⑤ 基线变更登记（旧 → 新；含口径与可比性，C11）**

| 指标 | 旧值（来源/批次） | 新值（来源/批次） | 口径与可比性 |
|---|---|---|---|
| office@640 V3-manual 单帧 p50（CPU，**当前口径**） | 2309.5 ms（T5 历史基线）/ 276 ms（BN 修复后） | **中位 202.8 ms**（185.0–238.4，`AB2` §2，`inline_intraop=true` 臂）；融合 arm 的 CPU 比值中位 ≈ **1.03**（`old/t6_fusion_arm/REPORT.md` §4）⇒ **融合对 CPU 无已确认收益** | 该 202.8 ms 与 276 ms **跨批、非同窗** ⇒ 只登记量级，不得相减；融合只改折权与 kernel 结构，CPU 侧无同窗 A/B，不得写成「融合带来 X% 收益」 |
| office@640 V3-manual 单帧 p50（CPU） | **2309.5 ms**：T5 历史基线，BN 修复**前**、ON 4 次均值（2184.7–2420.5），`old/t5_logs` | **276.224 / 274.262 ms**（BN 修复后，latency 5 帧）→ 运行期 `inline_intraop=true` 时中位 **202.8 ms**（185.0–238.4，`AB2` §2） | 两者**跨批**且非同窗（exe 已换，`AB2` 记录的新 exe mtime 15:52:23）⇒ **不可相减**，只作「量级变化」登记 |
| office@160 V3-manual 单帧 p50（CPU） | ≈142 ms（T5） | **≈25–40 ms**（BN 修复后；`AB2` §7） | 同上；160 档 `parallel_calls=0`（630 决策全拒、grain 主导）⇒ 该档**与 intraop 无关**，160 的位级通过仍是「空过」 |
| 640 `parallel_calls`（每帧组） | 192 | **680~735**（BN 修复后 4 跑） | 决策次数/种类分布逐字未变 |
| 640 `not_worthwhile` | 607 | **66~114** | 同上 |
| c2f 每帧 | 1930.6 ms | **136.368 ms** | 探针口径（`MYLIB_C2F_PROFILE=1`）；改前含探针开销 |
| c2f 内 BN 每帧 / 占比 | 1771.729 ms / **91.77%** | 17.746 ms / **13.01%** | 同上 |
| BN 有效带宽 | 0.054 GB/s | **2.5966 GB/s** | 3 遍 × 4 B |
| 阶段 1 方向带（1.5–1.0 s） | **带外**（2309.5 ms，高于下沿约 54%） | **已在带内**（276 ms < 1.0 s） | 该带是**方向门不是硬门**（C12 只报数）；且两值跨批 ⇒ 不据此宣布「门全过 = 有进步」 |

**⑥ 本轮仍未解决 / 待裁定（如实登记）**：①**融合的整网数值口径已登记、阈值仍挂账**：整网融合 vs 未融合 CPU 对拍 `max_abs` 在 T9 批实测 `1.90735e-05`（75600 元素中 59347 差异、`max_ulp=131072`），历史批曾 `≈3.81e-5`（60558 差异 / `max_ulp=180224`），按「**挂账 + 单次豁免**」登记（依据与适用范围见 [parity.md](./parity.md) §6/§9.4 与 [acceptance.md](./acceptance.md) §7），**不是**整网门。**T9 已按用户授权把 `enable_fusion` 缺省翻为 `true`**（融合 arm 在生产装配点缺省生效），整网阈值本身仍未裁定、豁免继续挂账。②**GPU 时间轴仍空**（`timeline` 恒 `[]` ⇒ 不能判断在算还是在等，S2）；③ `mirror_failure_nodes>0` 的失败帧**无常驻用例**（见 [gpu_backend.md](./gpu_backend.md) §11.6）；④多 batch（N>1）的 BN 归一化位级基线**未做**；⑤`inline_intraop` 翻缺省的**全量回归未做**（用户已裁定不翻，故不做）。

### 10.4 T6 训练路径调试层（train_profile）：与推理层同开关、产物独立

> 代码：include/AI/neural_network/v3/train/train_profile.h、src/AI/neural_network/v3/train/train_profile.cpp；插桩点：src/AI/neural_network/v3/train/trainer.cpp（阶段）、src/AI/neural_network/v3/run/train_session.cpp（逐前向/反向节点）。用例：tests/ai/neural_network/v3/test_v3_train_profile.cpp。

**开关**：与推理调试层完全复用同一个编译期宏 `MYLIB_V3_PROFILE`（定义点 include/debug/debug_config.hpp，缺省 `_DEBUG ? 1 : 0`：Debug 构型开、Release 构型关）。不新增开关、不加 CMake option、不改缓存。入口 TU 声明实例即可（关闭态展开为空）：

    MYLIB_TRAIN_PROFILE_DECLARE_LAYER(g_v3_train_profile);

**产物（独立文件，绝不与推理层同名/同 schema）**：

| 文件 | 内容 | 字段（顺序冻结） |
|---|---|---|
| v3_train_profile.csv | 逐节点行 | phase, epoch, batch, step, node, op_key, wall_ms, concurrency, tasks, grad_bytes |
| v3_train_profile_stages.csv | 阶段行（固定 5 条，顺序冻结） | stage, calls, samples, nodes, total_ms |
| v3_train_profile.json | 同源两表的 JSON（顶层键序冻结） | schema, node_fields, stage_fields, nodes, stages |

schema id = `v3-train-profile/1`。推理 13 字段 schema（v3_profile.csv / v3_profile.json）**不受影响、不被追加键、不与本层同名**。

**阶段定义（trainer.cpp 的插桩点；A1 批维栈化后：逐样本节拍每样本一次，批化节拍 forward/backward 每批一次、data/loss 仍逐样本）**：

| stage | 粒度为 | 计时区间 | calls 口径 |
|---|---|---|---|
| data | 每样本（两节拍同） | `Trainer::fetch`（Dataset::get + 画布校验） | 每次 1（批化节拍一次记 nb） |
| forward | 逐样本节拍每样本；批化节拍每批 | `Trainer::forward_det`（逐样本）或 `TrainSession::forward_batch`（批化），含全部前向节点 | 每次 1 |
| loss | 每样本（两节拍同） | `LossBridge::step_sample`（assign + loss + dPred）；批化节拍在批输出切片上逐样本算 | 每次 1 |
| backward | 逐样本节拍每样本；批化节拍每批 | `TrainSession::backward`（含全部反向节点） | 每次 1 |
| step | 每批 | `Optimizer::step`（含梯度裁剪；不含 zero_grad） | 每次 1 |

A1 批化后 R1 门改登记为 `forward_calls × batch_size == 样本数`（backward 同；data/loss 的 calls 仍等于样本数，step 的 calls 等于样本数 / batch_size），`samples` 列始终是实际覆盖的样本数；节点数仍等于同阶段节点行数。

T5（2026-12-19）GPU 批前向/批反向接线不改变本节口径：批化节拍仍每批一次 `TrainSession::forward_batch` / 反向驱动，前向/反向节点行 = 批数 × 节点数，calls 与 samples 口径不变（GPU 节点与 CPU 回落节点都按节点各记一行；接线与读数见 [train.md](./train.md) §13.19）。

**节点行口径**：

- `phase`：`forward` / `backward`；`node` 为计划节点下标；`op_key` 为算子键（计划节点名）。
- wall_ms：该节点在本执行线程上的实际墙钟。训练执行体只有 driver 一种前向形态（见 [train.md](./train.md) §11.1），故每节点就是一个执行单元、落在调用线程上。
- concurrency：该节点投递的执行单元数。driver 恒 1。曾经试验的 pool 形态（整节点投线程池、取同波次派发宽度）已删除，字段保留恒 1，schema 不变。
- `tasks`：节点执行任务数（本执行体一个节点就是一个任务，恒 1）。
- `grad_bytes`：仅反向节点有意义 = 该节点产出的输入梯度总字节数（CPU 路径 = `gin` 各张量元素数 × 4；T8-3 GPU 常驻反向 = 经 `backward_gpu_tensor` / `backward_gpu_multi_tensor` 返回的 GPU 梯度张量 `size_bytes()` 之和，不下载）；前向节点恒 0。
- T8-3 调试层：GPU 常驻反向的节点墙钟含 `backward_gpu_tensor` / `backward_gpu_multi_tensor` 调用与 GPU 梯度累加；输入梯度留在 `gpu_grads_` 不回写 CPU 梯度槽，故 `grad_bytes` 照常非零（仅节点数/行数口径不变）。关闭态该累加仅为编译期空闲变量，零运行时开销。
- `epoch / batch / step`：训练上下文，由 `Trainer` 每个样本设置一次；`step` = session 的累计前向次数（一次前向 + 一次反向为一步）。
- 输出排序：step 升序 → phase（forward 先）→ node 升序。
- 阶段行 `nodes` 列由节点行本身累加（唯一事实源）⇒ 恒等于同阶段节点行数。

**关闭态零开销（C7）**：关闭态下本层头/实现整段被 `#if` 剔除，`train_profile.cpp` 编成空 TU；插桩点宏展开为 `(void)0`，实参（含字符串字面量）在预处理期丢弃。取证口径与实测（Release 构型，T6 实现轮）：

| 检索对象 | 训练 schema 串命中 | 说明 |
|---|---|---|
| `mylib_ai_neural_network_v3_train.dir/Release/train_profile.obj` | **0** | 生产库目标文件（5 个检索串：schema id / 两个产物名 / json 名 / 汇总行前缀） |
| `test_v3_train_profile_off.exe`（链接生产库） | **0** | 关闭态可执行 |
| 同库 `trainer.obj` 的 `V3TR1027` | **2** | 检索灵敏度对照：同一静态库里既有串可命中，证明检索方法有效 |
| 镜像开态 `train_profile.obj` / `test_v3_train_profile.exe` | **5 / 8** | 同一份代码按 `MYLIB_V3_PROFILE=1` 编译时串确实存在 |

检索方法：按字节读文件后抽取 ASCII 与 UTF-16 可打印串再匹配（等价 `strings`），不依赖 `dumpbin`。

**on/off 位级门（ctest）**：两个同源 target，只差一个宏：

| CTest 名 | 构型 | 断言 |
|---|---|---|
| `test_v3_train_profile` | 镜像开态（7 个 v3/train TU 按 `MYLIB_V3_PROFILE=1` 编译） | 产物字段表/键序冻结；前向行数 = 前向调用数 × 计划前向节点数（逐 step 亦校验）；阶段 `nodes` 列 = 节点行数；阶段总时长 ≥ 同阶段节点墙钟之和；反向行节点都在 `plan.backward_order` 内且 `grad_bytes` 非零；**同 seed 有层/无层两次训练的参数快照与批 loss 序列逐位相同** |
| `test_v3_train_profile_off` | 生产库关态（Release 缺省） | 关态两次训练逐位相同，并打印跨构建输出指纹 |

两个可执行都打印 `[v3-train-profile][gate] outputs fnv1a64=…`；T6 实现轮两值同为 **13099571715898345582**（合成小网 12 样本 / batch 4 / 1 epoch / seed 42），即插桩对训练数值零影响。T8-7（2026-12-17）v3 训练入口初始化 `CPUDispatch` 后 GEMM 由 NAIVE 改走 AVX-512，两值实测同为 **11893204974600576721**（旧值归档，合成小网 `train_loss` 仍为 23.6758）；on/off 位级相等的门不变。

**执行面配方：生产口径 vs 测量口径（T7 第二波，2026-12-13）**——真网读数的分母不止受算子实现影响，还受线程池配方影响，两者必须分开登记：

| 项 | 生产口径（交付程序） | T6/T7 前期的测量口径 | 现在 |
|---|---|---|---|
| 线程池宽度 | `examples/model/main.cpp:35-38` 无参 `pool.init()` ⇒ 核心 = `runtime::device::logical_thread_count()`（本机 32）、最大 = 2×核心 = 64、亲和性默认开（`src/runtime/thread_pool.cpp:630-634`、`include/runtime/thread_pool.hpp:104-110`） | bench/profile 的 `ensure_pool()` 取 `hardware_concurrency()/2`（16/32） | 已改为无参 `pool.init()`，与生产逐字同源（`bench_train_baseline.cpp`、`test_v3_train_profile.cpp`） |
| `CPUDispatch` | v1 经 `dag_builder.cpp:651` → `runtime_scheduler.cpp:77` 初始化；T7 时 v3 训练路径不经 RuntimeScheduler ⇒ 未初始化 | 同生产（两臂不同：v1 有、v3 无） | T8-7（2026-12-17）起 v3 训练在 `Trainer::init` 与 `TrainSession::init` 调用 `CPUDispatch::instance().init()`：GEMM 走 AVX-512、BN 归一化内核走 AVX-512（本机），真网 loss 由 36.2248 改走 AVX-512 路径（重新标定，见 train.md §13.15.14）；v3 推理执行器仍不初始化（C8 范围外，仅登记）；§13.12.4 的「v3 不初始化」旧配方作废 |
| 池实例 | 同一进程只有一个池、只 init 一次（`thread_pool.cpp:600-603`），v1/v3 共用 | 同样共用，但 v3 臂自建了更窄的池 | 同生产 |

跨轮比较纪律：真网/bench 读数必须标明池宽度与 `CPUDispatch` 状态；16/32 口径的历史读数（T6 基线、§13.11 的 155.834 s 等）不可与生产口径（32/64）混比。详细 A/B 与数值证据见 train.md §13.12。

**取证读数（合成小网，64×64、5 前向节点、12 样本、batch 4、1 epoch；A1 批化口径，仅示字段完整性与量级，不作为性能结论）**：

| stage | calls | samples | nodes | total_ms |
|---|---|---|---|---|
| data | 12 | 12 | 0 | 0.5461 |
| forward | 3 | 12 | 15 | 4.9815 |
| loss | 12 | 12 | 0 | 34.0606 |
| backward | 3 | 12 | 15 | 8.0911 |
| step | 3 | 12 | 0 | 0.0495 |

节点行口径：nodes = 批次数 × 节点数（forward/backward 3 × 5 = 15；T6 逐样本时代的旧表为 12 × 5 = 60，已作废，保留为历史理由说明）。上表读数取自 2026-12-16 T8 修复轮自跑 test_v3_train_profile（v3_train_profile_stages.csv），用例断言见 test_v3_train_profile.cpp：forward/backward calls × batch == 样本数。

**易错点**：

- 训练层与推理层共用开关但**不共用产物**：不要把训练的节点行写进 `v3_profile.*`，那会破坏推理 13 字段冻结 schema。
- 训练执行体没有可选的池形态：曾把整节点 forward 投 runtime 池的形态单轮超过 9 分钟，同机 driver 7.3 分钟/轮，按 T6 X4 判死删除（同时消失的还有 TrainExecMode 枚举、TrainerOptions::exec_mode 与错误码 V3TR1010，该码不复用；剖面层的波次宽度宏 V3TPROF_WAVE_DECL / V3TPROF_CAPTURE 也随它删除）。不要按旧文档再去找切换入口或那个错误码。
- `phase` / `stage` 名是冻结枚举（阶段行顺序也是），改名等于改 schema。
- 打开构型下每节点有两次加锁（context 读、行写入）与一次堆分配；**性能基线必须在关闭构型测**，开态只用于阶段/热点归因。

## 11. 范围与边界（T4 未覆盖项）

1. **块内核只有 conv2d（单样本 n=1）**：conv2d 走「空间列轴 16 列 tile/尾部单列」块内核（§4）；多批量（n>1）与其余节点块数为完成令牌（不重复计算，但无块内并行）。复合算子（c2f/sppf/detect_head）在 plan 中是原子整节点：在途 1 时由驱动线程内联执行（§3.1，本轮 latency 门的闭合手段），在途 >1 时仍按令牌派发；其**块级**内部并行度（更多核参与）**T5 已展开**：c2f 占帧 73.2% 且全部落在 inline 单线程（`dispatched=1`、`peak=1`，§10.2），块级并行仍未落地，启用前必须过位级门。**注（T6 后）**：上述 73.2% 是 **BN 循环修复前**的占帧构成；修复后 BN 从 91.77% 降到 13.01%、c2f 每帧 1930.6→136.368 ms（§10.3 ①）⇒ 占比数字须带批次读，但**结论（块级并行未落地、需位级门）不变**。
2. **train 变体未实现**：执行器拒绝 train plan（`V3R1006`）；T7 扩展。
3. **桥执行未实现**：plan 含桥 ⇒ `V3R1007`；当前 v3 前端的 canonicalize 明确拒绝桥，故生产计划不含桥。
4. **内联执行只覆盖「无块内核」节点，且只在在途上限 1 时生效**：`InlinePolicy::auto_single_frame` 下，无块内核的节点（含 plan 里 blocks>1 但只做整节点前向的复合节点）由 API 驱动线程内联执行（§3.1，用户 2026-11-15 裁定放行形态）；conv2d 块内核节点仍走池任务。该形态不等待任何子任务（`inline_waits` 仍恒 0），不改 runtime、不改算子数值实现；多帧在途（吞吐模式）不内联，保留帧间并行。T5 已量化该形态的并行度（**BN 修复前**口径）：30 个 inline 节点占逐算子 wall **99.5%**、`dispatched=1 / peak=1`、执行器记账口径下并行度 **≈1.0**（§10.2）——「内联」省的是池任务交接与驱动线程空等，**不是**增加核数。**T6 起**该形态在 demo 的 CPU 臂被显式打开 `inline_intraop`（同窗 A/B 约 −30%，§10.3 ②④），语义未变、缺省未翻。
5. **交付策略不含乱序重排窗口**：ordered 只保证按提交序交付，不做超时跳帧；latest 丢弃已完成旧帧，不取消正在执行的帧。
6. **内联节点由 API 驱动线程推进**：单帧在途时帧的推进依赖调用方进入 `run_frame` / `try_take` / `wait_take`（只 `submit` 然后再也不取结果的调用方不会推进帧——这对它也没有可观测后果）。**注（T6 起）**：demo 相机实时路径把这三个调用整体搬到 worker（`V3CpuPipe`），主线程不再调 `Session` ⇒ 该约束由 worker 保证（见 [demo.md](./demo.md) §3.1）。

## 12. pose_head 的 CPU/GPU 执行与训练反向（T5/T7/T2）

> 阶段边界更新（T2）：pose_head 已有 CPU 前向、训练态 CPU 反向与 GPU 常驻前/反向（supports_gpu=true、gpu_backends={dx12}）；单输入 `forward` 与单输出 `backward` 仍确定性失败（多尺度复合头）。GPU 失败仍按既有通道回退 CPU 并计数；回退前 `sync_cpu_backward_cache_from_gpu` 从 `cached_raw_gpu_` 下载重建 CPU 反向所需的 `cached_raw_`。契约与参数见 [frontend_onnx.md](./frontend_onnx.md) §6.3、[multitask.md](./multitask.md) §6.1、[pose_head_operator.md](../operators/pose_head_operator.md)。

### 12.1 CPU 前向与反向

| 项 | 口径 | 位置 |
|---|---|---|
| 算子形态 | `PoseHeadOperator : CompositeOperator, gpu::GpuOperator`；`setup` 读 IR params **真建**逐尺度子算子链（`cbs_channels` 按 scale-major 解包，长度/边界不符 ⇒ 确定性 failure；忽略未知键） | include/AI/neural_network/operators/pose_head_operator.h:41 / src/AI/neural_network/operators/pose_head_operator.cpp:131 |
| 三尺度输入 | `forward_multi` 要求恰好 3 个输入，**按通道数匹配尺度**（不假定入参顺序），逐层前向 → 跨尺度 concat（尺度升序）→ 图内解码 → 输出 `[N,3K,A]` | src/AI/neural_network/operators/pose_head_operator.cpp:297 |
| 契约常量 | `kPoseScales=3`、`kKptDims=3` 为契约常量（与 T3 `shape_fn` 同口径），**无**模型名/类别数/8400/640 特判 | src/AI/neural_network/operators/pose_head_operator.cpp:54 |
| 单入口/单输出反向 | `forward`（单输入）与 `backward`（单输出）一律确定性 failure；多尺度训练反向走 `backward_multi`（反解码 + 逐尺度逆序子链） | src/AI/neural_network/operators/pose_head_operator.cpp:287 / :494 |
| 训练态 vis 反向口径 | 缺省乘 `v(1-v)`；setup 参数 `kpt_vis_grad_logit_space=true`（训练 plan 由 `apply_task_head_specs` 注入，与 loss.kpt_vis_is_probability 成对）时 vis 通道直通上游梯度（上游已是 logit 空间 `p-v`） | include/AI/neural_network/operators/pose_head_operator.h:102 / src/AI/neural_network/operators/pose_head_operator.cpp:568 |
| 编译创建路径 | v3 侧 `instantiate` 构造分支 + `setup_table` 的 `pose_head` 项（照 `activation` 先例；**v1 键工厂零改动**） | src/AI/neural_network/v3/compile/compile.cpp:598 / src/AI/neural_network/v3/compile/compile.cpp:628 |
| 工厂不对称（登记） | 注册表可查 `pose_head` ≠ v1 工厂可创建：`OperatorRegistry::create("pose_head")` 确定性失败，用例必须覆盖 v3 创建路径 | tests/ai/neural_network/v3/test_pose_e2e.cpp:636 |
| 调度 | 成本 `3104768`（`node_cost` 的 `pose_head` 分支，公式见 [multitask.md](./multitask.md) §6.1）⇒ `blocks = ceil(cost/kGrain)` 且受 `thread_budget` 上限 ⇒ `blocks=4`，但**无 `block_kernel_kind`** ⇒ 不走块内核；在途 1 时整节点由驱动线程内联执行（§3.1），在途 >1 时按完成令牌派发（不重复计算） | src/AI/neural_network/v3/compile/exec_plan.cpp:167 |

### 12.2 GPU 常驻前向/反向

| 项 | 口径 | 位置 |
|---|---|---|
| GPU 能力 | `supports_gpu()` 恒 true、`gpu_backends={"dx12"}`；lower.cpp 的 `gpu_capable_key` 含 pose_head（snapshot_visible=false，不进 RuleSetVersion） | include/AI/neural_network/operators/pose_head_operator.h:70 / src/AI/neural_network/v3/compile/lower.cpp:57 |
| GPU 前向 | `forward_multi_device`：逐尺度子链 `forward_device` + pose_decode 着色器（fp32/fp16 packed；跨尺度拼接与解码折叠一核完成）；输出存回随 dtype | src/AI/neural_network/operators/pose_head_operator.cpp:633 |
| GPU 反向 | `backward_gpu_multi_tensor`：pose_decode_bwd 反解码（x/y ×2*stride；vis 乘 v(1-v) 或按 `vis_logit_grad` 直通）→ 逐尺度逆序 `backward_gpu_tensor`；push_constants 14 槽（末槽=vis_logit_grad） | src/AI/neural_network/operators/pose_head_operator.cpp:834 / include/AI/neural_network/gpu/shaders/pose_decode_shader.h |
| 惰性 CPU 镜像白名单 | train_session 与 gpu_executor 的「GPU 成功路径不进 CPU 镜像」白名单加 pose_head（成功路径只用 in.gpu；CPU 回退时由 sync 重建缓存） | src/AI/neural_network/v3/run/gpu_executor.cpp:185 / src/AI/neural_network/v3/run/train_session.cpp:92 |
| CPU 回退缓存 | GPU 前向成功会清空 cached_raw_；GPU 反向失败回退 CPU 时 `sync_cpu_backward_cache_from_gpu` 从 `cached_raw_gpu_` 下载重建 `cached_raw_`（含形状缓存）并递归同步子算子缓存，否则 CPU backward_multi 报「前向原始输出缓存缺失」 | src/AI/neural_network/operators/pose_head_operator.cpp:1009 |

### 12.3 回退计数与对拍（T2 质量门）

| 项 | 口径 | 位置 |
|---|---|---|
| 失败回退 | GPU 反向失败 ⇒ 会话记 `bwd_gpu_failed_nodes` 与节点 `bwd_reason=gpu_backward_failure: …`，回退 CPU 反向并记 `bwd_cpu_nodes`；sync 失败另记 `bwd_sync_failed_nodes`（不回退当成功） | src/AI/neural_network/v3/run/train_session.cpp:3034-3108 |
| 故障注入断言 | 测试把计划里的 pose_head 算子替换为「GPU 反向必失败」子类（不改库代码），断言 `bwd_gpu_failed_nodes>=1`、`bwd_cpu_nodes>=1`、pose_head `bwd_backend=cpu` 且 reason 含 `gpu_backward_failure`，回退后的 CPU 参数梯度非零且与纯 CPU 会话一致 | tests/ai/neural_network/v3/test_v3_pose_train.cpp（gpu_backward_failure_cpu_fallback） |
| CPU↔GPU 数值对拍 | pose_decode 前/反向 fp32/fp16、两种 vis 反向口径逐尺度下载比对（容差门：fp32 fwd 2e-3/bwd 5e-3 rel，fp16 fwd 5e-2/bwd 1e-1 rel） | tests/ai/neural_network/v3/test_v3_pose_train.cpp（pose_decode_gpu_cpu_parity_fp32_fp16） |
| 通用对拍清单口径 | `t10_parity_keys.h` 的排除集只表示「不适用通用单输入算子对拍夹具」，不是 CPU-only（T2 起 pose_head 有 GPU 入口，由上面的专用对拍覆盖） | tests/ai/neural_network/v3/t10_parity_keys.h |
