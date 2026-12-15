# v2-inference-throughput-fix

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-11-07T15:23:47.140Z
> 会话：session-c0e0ae86-cf8b-4179-9bc8-4ffdc518c29c
> 路线裁定：严格串行：T1（观测+口径）必须先完成，后续所有任务的验收都依赖它产出的 reject_reason 分布与三行指标。T1 完成后 T2 与 T3 有交叉（都要动 parallel_inference_engine 的节点体），按 T2 → T3 顺序执行。T4 独立于 T3 但同属交付侧，排 T3 之后。T5 最后做闸门分窗，因为它依赖 T2 之后的真实负载样本。全部完成后跑 T6 最终质量轮。

---

## 0. 目标与范围

修复 run_yolov8 中 V2（ParallelInferenceEngine + AsyncParallelEngine）实测反比 V1 慢的问题。只读调研已定性：V1 并非单帧串行（队列深度 2 + 1 worker ⇒ 在途≈3），两者帧级并行度相同；差异在于每帧算子内并行宽度被静态砍到 1/4（V1=hardware_concurrency()=32，V2=hw/max_concurrent_frames=32/4=8），叠加进程级加速比闸门可能把 conv2d 整类锁回单线程，以及拷贝/丢帧浪费与保序交付排队。本方案在库层把「每帧并行宽度」与「在途帧数」解耦（宽度取物理核数，实际块数交给已有负载预算动态收缩），并配套修源节点免拷贝、补裸帧入口消除丢帧期 letterbox 白做、补非保序取最新出口、闸门按上下文分窗，最后补观测面与修正指标口径。验收门为两条同时成立：V2 吞吐 ≥ V1×2.5，且 V2 不慢于 V1。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 V1 路径行为位级不变：不改 inference_engine.cpp 的 32 路宽度口径、不改 AsyncInferenceEngine 语义、不改 V1 输出** |  | git diff 文件清单不含 V1 生产路径的行为改动；bench 的 V1 各档帧 p50 与改动前同机复测差 ≤2%；三锚点回归（@96/@160/@640 输出位级对比）通过 |
| **C2 不放宽既有断言阈值：bench 的 2.5× 断言常量不得下调** |  | grep 断言常量（2.5 / kAssertThroughputRatio 等）在本次 diff 中无变更 |
| **C3 不引入新第三方依赖、不二次 init 线程池** |  | vcpkg.json / CMakeLists.txt 依赖段无改动；grep 变更中无 pool.init( 新增调用 |
| **C4 每实现轮同步更新开发手册对应 md（async_parallel_engine.md / parallel_inference_engine.md / intraop 相关）** |  | 质量轮核对 docs/开发手册/ai/neural_network/inference/ 下对应 md 的「实现位置(file:line)」与「已知边界」段落已随代码更新 |
| **C5 交付必须带可证观测：demo 退出前打印 ParallelInferenceEngine::stats() 与 get_intraop_sched_stats()，否则无法判定闸门是否咬住** |  | demo 运行输出含 peak_concurrent_frames / guard_contentions / intraop_degraded_nodes / reject_reason[] 分布 / speedup_mean |
| **C6 宽度解耦必须保留超订防线：宽度取物理核数后，3 帧各 32 块不得同时涌向 32 线程池** |  | V2 在途 3 实测 CPU 利用率不出现持续 95%+ 的过度争用；intraop_sched_stats 的 load_effective 在 3 帧在飞时稳定 ≥2（即 budget 被真实压下去） |
| **C7 编译/测试只在既有 build 目录进行；遇权限或完整性级别拒绝必须停下来向用户提权，不得改 ACL/改构建目录/降完整性** |  | 构建记录；若出现拒绝则记录为用户裁决项，不以替代目录绕过 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| 单帧前向 @640 real（yolov8n，CPU 后端） | V1 ≈ 355ms（32 路）；V2 ≈ 700~1200ms（8 路，日志实测档） | V2 单帧 ≤ V1 单帧（宽度对齐后同量级，不接受 2× 以上差距） |
| 吞吐比 V2/V1（demo 两臂、同机同模型） | V2 反比 V1 慢（日志 4.5~2.4 FPS vs V1 4.5~5.0 FPS，且口径本身有偏） | V2 ≥ 2.5× V1 |
| 每帧算子内并行宽度（引擎就绪日志） | V1=32，V2=8（hw/max_concurrent_frames，分母 4 而真实在途 3 ⇒ 恒浪费 8 核） | V2 声明宽度 = 物理并行度（32）；实际块数由负载预算动态收缩到 ≈池线程数−其它在飞负载 |
| 指标口径自洽性（平均 ms 与等效 FPS 是否满足 Little 定律） | 不自洽：fps=N/win_s 且窗口只跨 N-1 个间隔，系统性高估 N/(N-1)（3 帧窗口高估 50%）；V2 排干后只记最新一帧，窗口帧数实为显示刷新次数 | 吞吐用 completed/墙钟、前向用 elapsed_ms、感知延迟用 submit→take 三行分立打印；同窗口内 平均ms 与 吞吐 满足 in-flight/延迟关系误差 ≤10% |
| V2 丢帧期提交侧 letterbox 白做 | 每帧 4.9MB 零初始化 + 921K 像素写入 + 4.9MB 二次拷贝，丢帧率 ~74% 时约 20~70ms/s 无效开销 | 丢弃路径不再承担 letterbox 成本（准入判断先于变换，或 letterbox 移入执行侧） |
| 可观测性（V2 引擎内部统计） | demo 只打 AsyncParallelEngine 在途层统计，ParallelInferenceEngine::stats() 与 intraop_sched_stats 从未打印 | 退出时完整打印，peak_concurrent / guard_contentions / intraop_degraded_nodes / reject_reason 全可见 |

## 3. 明确不做

- 不解除「节点投池 ⇒ 算子内并行归零」的互斥（intraop_scheduler.cpp:514-520）——结构性重构，风险高，另案
- 不改 V1 生产路径任何行为（宽度口径、AsyncInferenceEngine 语义、输出位级）
- 不改 GL/DX12 后端路径与帧级 GPU 作用域
- 不放宽任何既有断言阈值（含 bench 2.5×）
- 不引入内存池/自研分配器（本次只做源节点免拷贝，不做通用缓冲复用）
- 不重构 FrameState 的 router 锁模型（per-op guard + router_m 的锁序保持原样）
- 不改 ONNX/训练侧（yolov8_loss、train_yolov8、onnx_adapter）
- 不把 bench 的 2.883× 与 demo 两臂对比互相引用（前者 V1 臂走池任务实为单线程，口径不同）

## 4. 关键决策

- 宽度解耦选 A 方案：intraop_subtasks 缺省 = 物理并行度（hw），实际块数交给 intraop_scheduler 已有的负载预算 budget = pool_threads - load_effective 动态收缩（该机制已实现于 intraop_scheduler.cpp:544-552），而不是在构造期静态除以在途帧数
- 验收主判据用 demo 两臂对比（V1 32 路 vs V2），bench 2.5× 保留为既有协议门与回归防线；两者口径不同不得互引——bench 的 V1 臂走池任务命中 in_pool_task ⇒ 实际单线程（inference_engine.md:310-311）
- 两项验收同时成立：① V2 吞吐 ≥ V1×2.5；② V2 不慢于 V1（单帧前向与整体吞吐两个维度都不得倒退）
- demo 指标口径一次修正到位：fps = (N-1)/(t_last - t_first)，并额外分立打印 completed/墙钟 吞吐、elapsed_ms 前向、submit→take 感知延迟三行
- 丢帧浪费走「补裸帧入口」而非「can_accept 预判」：与 V1 的 submit_frame 对称，letterbox 移入执行侧，调用方零像素变换
- 保序语义保留但增加非保序出口 try_take_latest()：demo 本就只显示最新一帧，不需要严格 seq 单调交付
- 闸门（kMinSpeedup=1.25）本次只做「按在途上下文分窗」+ 把 minspeedup 暴露到配置面，不调整 1.25 这个标定常数本身

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · 补观测面并修正 demo 指标口径

**路线：** 路线 1
**改动意图：** 两件事：(1) run_yolov8.cpp 退出前打印 ParallelInferenceEngine::stats()（peak_concurrent_frames / guard_contentions / interop_degraded_frames / intraop_degraded_nodes / serial_frames / intraop_subtasks）与 core::get_intraop_sched_stats()（reject_reason[] 全分布、speedup_mean 按 op-kind、load_effective 均值）；V1 分支输出保持改前原样不得新增行。(2) 修 note_take_ 的窗口口径：fps 改 (N-1)/(t_last - t_first) 消掉 N/(N-1) 系统性高估；并把窗口打印扩为三行——吞吐（completed/墙钟）、单帧前向（elapsed_ms）、感知延迟（submit→take），V2 分支的排干路径要把被丢弃的中间帧如实计入 delivered/completed 而不只是显示刷新。这是后续所有任务的量尺，不产生任何行为变更。

**质量门：**

- [ ] demo 分别以 V1/V2 跑一次，输出含上述全部 stats 字段与 reject_reason 分布
- [ ] 同一窗口内「平均 ms」与「等效 FPS」满足 Little 定律关系（误差 ≤10%），不再出现 355ms 却 4.5FPS 的自相矛盾
- [ ] V1 分支的控制台输出与改动前逐行一致（仅新增 exit 统计行且 V1 不打印 V2 专有项）
- [ ] git diff 仅触及 run_yolov8.cpp（必要时含 demo 侧 helper），库层文件零改动

### T2 · 库层解耦每帧算子内并行宽度与在途帧数

**路线：** 路线 1
**改动意图：** 核心修复。parallel_inference_engine.cpp:220-235 的宽度推导：intraop_subtasks==0 时由 hw/max_concurrent_frames 改为取物理并行度（优先 thread_pool 的实际 core_threads，退化到 std::thread::hardware_concurrency），并把该值经 build_dag 的 intraop_subtask_cap 声明到每个节点（dag_builder.cpp:589-607 → set_num_subtasks）。同时把 max_concurrent_frames 的缺省与真实在途（AsyncParallelEngine 的 max_inflight=3）对齐，消除「声明 4 实际 3」的 8 核恒定浪费。

**⚠ 2026-11-08 扩围（T1 质量轮代码证据推翻了原假设，用户已批准）**

原方案以为「实际块数交给 intraop_scheduler 已有的负载预算动态收缩」即可兜住 C6。T1 质量轮用代码时序证否：

- `intraop_scheduler.cpp:489` 在 `decide_intraop` 内**先**读 `current_load()`；而「已占块数」的累加发生在 `run_intraop_decided:664-665` 的 `g_inflight_blocks.fetch_add(dispatched)`，**在决策返回之后** ⇒ 同一时间窗内多帧各自决策时彼此看不见，竞态闭合不了。
- `:549-551` 的 `budget = pool_threads - load_effective` 只 clamp 到 `[1, hint]`，**没有除以在途帧数** ⇒ 缺的正是这个除法。
- 量化：`budget ≈ 32 - (1~3) ≈ 29~30`，`AsyncParallelEngine::max_inflight=3`（实测 `peak_concurrent_frames=3`）⇒ 瞬时并发块 ≈ 3×29 ≈ 87 对 32 线程。块执行器是「提交 + 同步 tokens[i].get() 等待」（intraop_parallel.cpp:144-168），池一饱和等待时间反噬 —— 正是 C6 要防的形态。
- 加重项：当前 `interop_node_tasks=0`（`parallel_inference_engine.cpp:699-706` 的 submit 恒空 ⇒ ready_batch 恒 1），倍率是「帧数×块数」；**T3 之后若 inter-op 真投池，倍率变成「帧数×批内节点数×块数」**，必须在 T2 设计里就留防线。

故 T2 扩为「宽度解耦 + 超订防线 + 观测补丁」，三件事一起做：

**① 决策前预留（闭合竞态，最小改动）**：`decide_intraop` 算出候选 blocks 后、返回前即 `g_inflight_blocks.fetch_add(candidate)`；`run_intraop_decided:664-665` 改为只补差额（或由 `:669` 的 `fetch_sub` 统一回收）。使后到帧能在 `current_load()` 里看见先到者已占的块。

**② budget 按在途帧数分摊**：`intraop_scheduler.cpp:549` 改为 `budget = clamp((pool_threads - load_effective) / max(1, inflight_frames), 1, hint)`（`frame_context_inflight()` 现成，`:409-411`）。3 帧在飞时每帧 ≈10 块 ⇒ 3×10 ≈30 ≈32 线程。

> ### ⛔ 2026-11-08 晚 · ②已实施但随即被证否并撤销（用户裁定）
>
> T2 已按 ②实施（`intraop_scheduler.cpp:698` 的 `budget /= inflight_div`）。随后只读定量分析证明：**这个除法在数学上把多帧流水的收益精确抵消回 1.0×**，正是「V2 感官上 = V1」的形式化原因。
>
> 推导：设单帧串行占比 s、并行占比 p（s+p=1），V2 在途 F 帧、每帧宽度 = 32/F：
> ```
> V1 吞吐 = 1/T
> V2 单帧延迟 = s·T + F·p·T        ← 并行段被拉长 F 倍
> V2 吞吐   = F / (s·T + F·p·T)
> 比值 R(F) = F / (s + F·p)        →  s→0 时 R(F) ≡ 1.000，与 F 无关
> ```
> V2 的收益**只能来自填补 V1 串行段闲置的核**，不来自并行段。总核数守恒：F × (32/F) = 32 ≡ V1 单帧独占 32 核。
>
> 代入本机锚点（bench 单线程 2632ms / demo 32 路 355ms = **7.41×** 整帧加速 ⇒ p=0.207、s=0.793）：
>
> | F | R(F) |
> |---|---|
> | 3（当前 `max_inflight`） | **2.12×** |
> | 4 | 2.47× |
> | **4.11** | **2.50×（原达标线）** |
> | ∞ | 4.83× = 1/p（Amdahl 理论上界） |
>
> **撤销理由**：T2 新增的 `reserve_inflight_blocks`（CAS 原子硬门，实测 `peak_inflight_blocks=31 ≤ 32`）**本身已从结构上锁死总块数**，除法是冗余的保守化。删掉它 C6 依然成立（判据是 `peak_inflight_blocks ≤ pool_threads`，不是「load_effective ≥2」）。
>
> **撤销动作**：删除 `intraop_scheduler.cpp:698` 的 `budget /= inflight_div`，仅保留原子预留。`max(1, inflight)` 原本作为 C1 保命线的语义随除法消失而自然失效，但 **V1 退化性仍须由 `test_intraop_scheduler` 的 idle 档断言守住**（V1 从不注入帧上下文，宽度须退化为 `min(threads, hint)`）。
>
> **⚠ 反直觉后果（必须记住）**：修好串行段（降 s）会让**比值变小** —— s 从 0.79 降到 0.3 时 R(3) 从 2.12× 掉到 1.25×。「让库变快」与「让 V2 比 V1 快」是互相拉扯的两个目标。

**③ 运行期可观测判据**：给 `intraop_sched_stats` 增加 `peak_inflight_blocks`（在飞块数峰值）与按在途上下文的 load 峰值，否则 T6 无法证明「没超订」——现有 `peak_blocks=8` 只能证明「被 hint 截断」，证明不了「被负载压低」。

**参考但不作为防线**：`async_parallel_engine.cpp:126-133` 的 service/max_inflight 错峰派发只是软缓解。

**质量门：**

- [ ] V2 引擎就绪日志打印的算子内并行宽度 = 物理并行度（本机 32）
- [ ] **C6 真判据**：`peak_inflight_blocks ≤ pool_threads`，且稳态 CPU 利用率不持续 95%+（**不再用「load_effective 均值 ≥2」当判据**——32 线程机上它太易满足，budget≈29 也算「压低」；且退出快照的 `load_mean` 是末 8 次决策尾值 `kWindowSize=8`，非稳态，正反都不可用）
- [ ] 竞态闭合的自证：多帧在飞时 `g_inflight_blocks` 的预留发生在决策返回前，后到帧的 `current_load()` 能读到先到帧的预留（代码审查 + 运行期 `peak_inflight_blocks` 佐证）
- [ ] V2 单帧前向 @640 real ≤ V1 单帧前向（同机同帧数复测）
- [ ] bench --tiers intraop 成对档仍可跑通，intraop=1 与 intraop=N 两臂都有结果
- [ ] 手册 parallel_inference_engine.md 的 §7.4 与 §9 实现位置表同步更新；intraop_scheduler.md 同步 budget 公式与预留时序变更
- [ ] 顺带补 T1 遗留：给 `intraop_sched_stats` 加 `load_effective` 聚合字段（T1 已按裁决声明「不可得」并推迟至此）

### T3 · 消除源节点整张量拷贝与丢帧期 letterbox 白做

**路线：** 路线 1
**改动意图：** 两处：(1) parallel_inference_engine.cpp:409-416 源节点用 router_cpu_value 对 4.9MB 输入整体值拷贝，V1 对应路径是 const 引用（inference_engine.cpp:320）。源输入在帧首由本帧独占写入（手册 :672-676 已声明独占无需锁），改为帧首取引用传入算子 forward，去掉这次拷贝。(2) AsyncParallelEngine 增加与 V1 对称的裸帧入口 submit_frame(bgr,w,h,frame_id)，letterbox 移入执行侧，返回被丢弃数；run_yolov8.cpp:630-644 的 V2 分支改调该入口，使丢弃路径不再承担 4.9MB 零初始化 + 像素写入 + 4.9MB 二次拷贝。

**质量门：**

- [ ] V2 源节点路径无 4.9MB 级值拷贝（代码审查 + 必要时加临时计数验证）
- [ ] V2 分支提交线程不再做 letterbox：run_yolov8.cpp 的 V2 submit_frame 路径只做像素入队（与 V1 同形）
- [ ] demo V2 丢帧率不高于改动前（不得因改造引入新丢弃）
- [ ] 手册 async_parallel_engine.md 补充裸帧入口契约与 submit(Tensor) 的关系说明

### T4 · 补非保序取最新出口并接入 demo

**路线：** 路线 1
**改动意图：** async_parallel_engine.cpp:272-305 的严格 seq 单调保序在途 3 时会让慢帧把后续已完成帧一起压住（P1-2）。保留现有 try_take_result（保序语义不动，bench 与既有调用方不受影响），新增 try_take_latest()：直接取 in_flight_ 中 seq 最大且已 done 的帧交付，不推进 next_deliver_seq_（或按可选策略标记跳过的 seq 为已放弃），保证剩余帧不会因少量跳过而死等。demo 的 V2 分支改用该出口（它本就只显示最新一帧）。

**质量门：**

- [ ] 新增 try_take_latest 后既有 try_take_result / wait_take_result 的保序行为完全不变（现有异步引擎单测全绿）
- [ ] demo V2 的「最新 ms」不再包含等待前序慢帧的排队时间（对比改动前后：慢帧出现时最新延迟不再跳到秒级）
- [ ] 跳过 seq 不导致交付序列死锁：连续多次取最新后，保序路径仍能正常推进
- [ ] 手册 async_parallel_engine.md 记录两个出口的语义差异与选择建议

### T5 · 加速比闸门按在途上下文分窗并暴露配置面

**路线：** 路线 1
**改动意图：** intraop_scheduler.cpp:74 的 kMinSpeedup=1.25 与 :604-612 的连拒 255 次机制本身不动，但 speedup 滑窗是进程级按 op-kind 共享（:183-212），V2 的样本在「多帧争核」下被污染，会把 conv2d 整类锁进单线程。改为按「op-kind × 在途上下文档」分窗（在途 1 / 在途 ≥2 两档，用已有的 frame_context_inflight() 判定），使 V1 时代的干净样本不再裁决 V2 的并行决策；同时把 minspeedup 从仅 env 读取（MYLIB_INTRAOP_TUNE）扩展为可经引擎 Options 传入，便于现场诊断与 A/B。

**质量门：**

- [ ] get_intraop_sched_stats 能分别报出两档在途上下文的 reject_reason 与 speedup 均值
- [ ] V2 在途 3 稳态下 conv2d 类不再出现大面积 not_worthwhile（改动前若成立，改动后占比显著下降；若改动前不成立则记录实测分布为证据）
- [ ] 在途 1 时的延迟档不因分窗而变差（latency 档 V2 ≤ V1 仍成立）
- [ ] 手册标定实验一节更新 minspeedup 的新配置通道

### T6 · 全量验收与手册收口

**路线：** 路线 1
**改动意图：** 最终质量轮：全量编译 + bench 正式协议（real office@160，预热 ≥10 帧，200 帧×3 轮取中位数）+ demo 两臂同机对比 + 三锚点输出位级回归。主判据用 demo 两臂（V1 32 路 vs V2），bench 2.5× 作为既有协议门一并守住；两组数字分别记录机器状态与日期，不得互相引用。同步更新三份手册（async_parallel_engine.md / parallel_inference_engine.md / inference_engine.md 相关段落）与 CONTEXT.md 的推理性能条目。

**质量门：**

- [ ] V2 吞吐 ≥ V1 × 2.5（demo 两臂，同机同模型同帧数）
- [ ] V2 不慢于 V1：单帧前向与整体吞吐两个维度均 ≥ V1
- [ ] bench --assert 既有断言全绿，未放宽任何阈值（C2）
- [ ] 三锚点输出位级不变、V1 各档 p50 与改动前同机差 ≤2%（C1）
- [ ] 全部相关手册 md 的 file:line 表与实际代码一致

> ## ⛔ 2026-11-08 晚 · 验收门重定义（用户裁定）
>
> 定量分析证明：在 F=3（`max_inflight` 缺省 3）、`operator_fusion=false`（37 节点图）的当前配置下，**2.5× 在数学上不可达**（上限 2.12×）。原因是「让库变快」与「让 V2 比 V1 快」互相拉扯：V2 的收益只来自填补 V1 串行段的空闲核，一旦串行段被优化掉，比值必然收缩。
>
> **重定义后的验收门（以此为准，旧的 2.5× 硬门作废）**：
>
> | 门 | 内容 | 性质 |
> |---|---|---|
> | **G1'** | **V2 吞吐 ≥ V1 × 1.0**（不慢于 V1），且 **V2 的 p95 感知延迟显著低于 V1** | 硬门 |
> | **G2** | V2 单帧前向 ≤ V1 单帧前向（不倒退） | 硬门 |
> | **2.5×** | 由硬门降为**演化目标**：需同时满足 ① 删除 `budget /= inflight_div` ② `max_inflight` ≥ 5 ③ 串行段 s 仍足够高（未做 BN 优化）才可能达成 | 参考值，不作否决 |
>
> **用户原话**：「方案1，向 2.5x 演化」——即接受 G1' 为当前硬门，把 2.5× 作为后续演进方向，而不是本轮必须达成的否决条件。
>
> **口径纪律不变且加强**：bench 的 `2.883×` **永不可作 G1 证据**。定量分析已独立验证方案的判断并进一步指出：bench 的两臂差异里混着**两个**变量 —— V1 臂走池任务命中 `in_pool_task` 整帧单线程（`async_parallel_engine.cpp:204-207` → `intraop_scheduler.cpp:630-636`），而 **V2 臂是专用帧线程、拿全宽 32**（`async_parallel_engine.cpp:176-202`）。故 `2.883×` 证明的是「V2 比单线程快 2.88×」，把 2.5× 门相对 demo 口径虚降约 7.4 倍。
>
> **顺带作废**：手册 §6.3 的 intraop 成对档（@640 ratio 0.987）**不能作为「32 路有效」的证据** —— 两臂都命中 `in_pool_task`，那组数实为「1 线程 vs 1 线程」。

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 6.5 T8 · Continuation 架构改造（2026-11-08 晚新增，用户裁定「直接上完整 continuation 架构」）

> **排期**：T8 排在 T2 修复轮验收之后、T3 之前。理由：它重写 `intraop_parallel` 与算子拆分的调用形态，T3（源节点免拷贝）、T4（非保序出口）都建在其上，若先做会二次返工。T5（闸门分窗）已被 T8 部分取代，见下。

### 动机（三条已定位的病症）

1. **TOCTOU**：`decide_intraop` 读负载在前、`reserve_inflight_blocks` 占额度在后，多帧同时决策彼此看不见。T2 用 CAS 预留缓解，但负载是**决策先验**，预算用旧负载算出，重叠决策必然都以为自己有空间。
2. **帧间饥饿（最严重）**：`reserve_inflight_blocks(want=blocks−1, cap=pool−1)` 是**全局 all-or-nothing**（`intraop_scheduler.cpp:837-853`）。首个决策的帧可一次吃掉 31 块，后到帧 `granted==0` ⇒ `blocks=1, reject=load_saturated` ⇒ **整帧单线程 2632ms**（vs 32 路 355ms，慢 7.4×）。这条链是结构性的，不是概率。
3. **等额除法抵消收益**：`budget /= inflight_frames` 把 `F×(32/F)=32` 强制成守恒，`R(F)→1.000`。

### 关键调研结论（决定设计边界）

- **`include/AI/network/core/parallel.h` 是死代码**（仓内 `src/ tests/ examples/` 零调用、零实例化，只经 `network.h:8`/`gpu_backend.h:17`/`buffer_pool.h:32` 传递包含）。仓内只有一个真池 `runtime::thread_pool`（`include/thread/pool.hpp:14-27` 只是别名）。**不得复用 parallel.h，也不得新建第二个池**（C3）。
- **照抄 `dag_scheduler` 行不通**：`DAGBuilder` 把 `prepare_fn` 接成了**整段算子 forward**（`dag_builder.cpp:625-645`），inter-op 里跑的是完整算子 ⇒ 必命中 `in_pool_task` ⇒ `blocks=1`。该 continuation **结构上拿不到算子内并行**。
- **「池 FIFO 天然公平」不成立**：affinity 模式下 `submit` 走 `submit_affinity → try_directed_dispatch`（`thread_pool.cpp:330-443`），任务**逐 worker 槽位注入**，只有三层都失败才落共享溢出 FIFO（`:454-477`）。是「谁先提交谁占槽」，不是全局轮转。
- **隐藏风险：`max_threads` 缺省 = core×2 = 64**（`thread_pool.cpp:632`）。fire-and-forget 投池时满载会走 `try_expand_temp_thread`（`:475-476`），32 核机上真会起 64 线程。当前正是 `cap=31` 的配额压住了它 —— **拆掉配额后必须重新设防**。

### 上界修正（推翻此前「2.5× 不可达」的推导）

之前的 `R(F)=F/(s+F·p)`、F=3 上限 2.12×、需 F≥4.11 —— **这是「F 帧同时处于并行段」的 worst case，不是物理上界**。

按锚点（单帧 355ms 中 79.3% 墙钟只跑 1 核 ⇒ s=0.793, p=0.207；每帧 2632 core-ms）：
> 任一时刻约 2.4 帧在串行段、0.6 帧在并行段 ⇒ 并行段那一帧可拿近全部 32 核。
> 拉伸因子不是 `F`，而是「**同时处于并行段的帧数**」。
> 物理上界 = `min(F, 32×355/2632) = min(F, 4.32)× V1`。

F=3 时 3× 在核容量上可行（需 ~70% 核利用率）。**但这是解析推导，未实测**：若带宽/L3 成瓶颈会显著压低。

### 设计（两段式算子拆分，绕开 router 锁模型）

**核心**：`run_intraop_blocks_async(group, blocks, fn, ctx)` —— 调用线程**不干活、不等待**，最后一块触发 `on_complete` 推进 DAG。

- `intraop_block_group`（shared_ptr）持：`shared_ptr<FrameState>`（帧身份，取代 TLS）、node idx、`std::atomic<int> remaining`、on_complete、GPU frame slot。
- **算子拆三段（关键，避免锁 UB）**：`std::mutex` 必须由加锁线程解锁，池线程解锁是 UB。故：
  - **序**（驱动线程，持 guard → `router_m`）：把算子成员缓存（`cached_input_`/`cached_col_`/`cached_max_indices_`，`conv2d_operator.cpp:311-333,365`；`pooling_operator.cpp:806-838`）**快照进堆上 ctx**；
  - **体**（池线程，只读写 ctx）：复用现成的纯块体 `conv_col_block`（`conv2d_operator.cpp:196-213`）、`pooling_row_block`、`concat_row_block`；
  - **收**（最后一块所在池线程，重新 `lock()` guard → `router_m` 写回）：**同线程加/解锁**，锁序 `op_guards_[i] → router_m` 与今天完全一致（`parallel_inference_engine.cpp:204-213`），不构成新锁序面。
- **帧隔离**：ctx 与 group 各持 `shared_ptr<FrameState>`，子任务天然知道属于哪一帧，**不依赖 TLS**。`intraop_frame_context_scope` 在 continuation 下不再需要（宽度不再决策）。仍要在块任务入口重设：`intraop_subtask_scope(0)`（先例 `intraop_parallel.cpp:146`）、`dispatcher_slot_scope(frame_slot)`（先例 `parallel_inference_engine.cpp:742-748`）。
- **驱动循环保留**：`run_frame_` 的帧驱动循环不删（RHI 需批边界与帧槽），但节点不再内联执行，只做「提交块 + 等 outstanding 归零」。`complete_node_`（`:557-602`）改由「收」阶段调用 —— 它本来就只碰 `frame->m` 且已在池线程上跑过（`:749`），零新增风险。`frame_gpu_scope` 作用域仍覆盖到 outstanding 归零（`:655-668,:705-763`），epoch/批边界语义不变。

### 闸门体系去留

| 处置 | 项 | 理由 |
|---|---|---|
| **废弃** | `load` 滑窗、`current_load()`、`width_budget`、`reserve_inflight_blocks`、`load_saturated`、`peak_inflight_blocks` | 全是「估算够不够」的产物，continuation 不再估算 |
| **保留** | `grain`（`kMinBlockWorkNs`）、`not_worthwhile`、`probe`、`hint_off`/`env_off`/`pool_uninit`/**`in_pool_task`** | 仍有效；**`in_pool_task` 绝不能删** —— bench 的 V1 臂/直接调用方的帧就跑在池任务里，删了必死锁 |
| **必须改造** | `kMinSpeedup=1.25` 加速比滑窗 | continuation 下墙钟含排队等待，样本会被污染成「永远不值得」，闸门自己焊死。改用 `timed_block_ctx.max_ns`（已存在 `intraop_scheduler.cpp:931-947`）算**纯块计算**加速比 |

> **T5 因此被部分取代**：原计划「按在途上下文分窗」解决的正是「多帧争核污染样本」，T8 用「纯块计算口径」从根上解决。T5 保留为 T8 之后的收口项（`minspeedup` 暴露到 Options 仍有诊断价值）。

### 质量门

- [ ] **V1 位级不变（C1，最高优先）**：`inference_engine.cpp`/`async_inference_engine.cpp` 零 diff；`t9_v1_v2_outputs_memcmp_identical` 全绿；V1 各档 p50 同机差 ≤2%。**continuation 必须对 V1 opt-in 关闭**（V1 不传该 Option）
- [ ] **无死锁**：3 帧并发 + bench V1 臂（帧在池任务里跑）场景下完整跑通，不挂起
- [ ] **跨帧公平（必须实测，不得假设）**：采「每帧实际拿到块数分布」与「进程 CPU 利用率」。判据：**任一帧不得长期独占池**；若出现「一帧吃 31 块、其它帧饿死」，则本设计不达标，须补显式公平机制（按帧轮转/额度上限），**不得以「投池就天然公平」为由跳过实测**
- [ ] **`max_threads` 不被撑到 64**：块任务改用 `submit_lightweight`（无 promise/future，先例 `dag_scheduler.cpp:264`），并给每帧每节点设块数上限（复用 `kMinBlockWorkNs` grain）
- [ ] 三锚点（@96/@160/@640）输出位级不变
- [ ] 既有断言全绿、未放宽任何阈值（C2）
- [ ] **不得新建线程池、不得二次 init**（C3）；全程 `runtime::get_pool()`
- [ ] 手册同步：`intraop_scheduler.md`（三段相位、闸门去留表）、`parallel_inference_engine.md`（节点推进改由最后一块驱动）、`async_parallel_engine.md`（如涉及）

### 风险

1. **饥饿可能不减反增**：若帧 A 一次提交 31 块后（异步）不等待，帧 B 的块排在 A 的块之后，B 仍被压住。**真正让 fairness 生效的是节点粒度** —— A 的块做完后下一个节点的块会排到 B 已排队的块后面。这个机制**必须实测验证**，不能假设。
2. **带宽/L3 成为新瓶颈**：3 帧并行段的核竞争会把内存带宽打满，届时上界回落，收益可能远小于 `min(F,4.32)×`。
3. **算子拆分是主要成本**：调度层 ~300 行，但`conv2d`/`pooling`/`concat` 三处拆序/体/收 + 成员缓存搬进 ctx 且保 V1 位级不变，才是真实工作量。
4. **`expect_budget` 类镜像断言失效**：T8 删掉预算式后，`test_intraop_scheduler.cpp:150-159` 的镜像与四处调用点须一并重构，否则测试失去意义。

---

## 6.6 ★ 2026-11-08 深夜 · §6.5 的三处修订（只读设计核实后的强制更正）

> 只读详细设计（三段拆分可行性调研）核实了三条**实测级发现**，其中两条**推翻 §6.5 的写法**。以下为施工时的**唯一正确依据**，§6.5 原文相应段落作废。

### F1（推翻「算子拆三段」的字面理解）：不能拆在 `forward()` 里

`C2fOperator::run_chain`（`c2f_operator.cpp:340-341`）是 `result = op->forward(result.value())`，**逐个子算子串行调用并立即使用返回值**；`SPPFOperator::forward`（`sppf_operator.cpp:254-301`）同理。若把 `Conv2dOperator::forward` 改成「返回 pending」，这些复合算子立刻读到**未写完的 Tensor**。

而 V2 的 37 节点图里，conv2d 的**绝大多数调用恰恰来自复合算子**（7 conv + 8 c2f + 1 sppf + 1 detect）。

⇒ **continuation 必须是新增入口**（`begin_forward_async` / `finish`），**`forward()` 一行不改**。
⇒ 好处：C1 从「设计纪律」变成「结构保证」—— V1 与复合算子物理上走不到新代码，不需要 flag。

### F2（推翻三算子并列规划）：pooling/concat 在 V2 里今天的并行是死代码

`dag_builder.cpp:103-116` 的 `intraop_subtasks_for_operator` 只给 Conv2d / ConvBnSiLU / C2f / SPPF / DetectHead / Dense 声明 cap；**MaxPool / AvgPool / ConcatOperator 不在表内 ⇒ `num_subtasks=0` ⇒ `run_node_` 注入 `intraop_subtask_scope(0)` ⇒ 算子内 `hint<=1` ⇒ `decide_intraop` 根本不被询问**。

所以 pooling 的「9 处接线」在 **V2 路径上恒不触发**（只在 V1 触发，因为 `inference_engine.cpp:517` 给 V1 全程注入 `hardware_concurrency()`）。

| 算子 | 处置 | 理由 |
|---|---|---|
| **conv2d** | **做**（S1 唯一受益面） | 声明表已含，且是 GEMM 主要开销 |
| **pooling** | **本轮不做** | V2 里 `num_subtasks=0`，改 continuation 收益恒为 0；要做得先把声明表扩进去，那是**另一件事**（会打开 V2 今天未启用的路径，无法归因） |
| **concat** | **不改（零 diff）** | ① 其 `ConcatRowBlockCtx.src[i]` 指向 `run_node_` 的 `multi_inputs`（栈上 vector），异步化必须整份深拷贝持有；② F2 收益恒 0；③ 纯 memcpy 已受 DRAM 带宽约束，并行无收益 |

### F3（新增死锁面）：`submit_lightweight` 会静默丢任务

`thread_pool.cpp:348-352`：`stop_` 已置位时任务被丢弃、`dropped_tasks_++`、**正常返回不抛异常**。continuation 若据此认为「块已被接受」，`remaining` 永不归零 ⇒ **驱动线程在 `frame->cv.wait` 上永久挂起**。原同步实现没有这个面（它会卡在 `tokens[i].get()`，至少死得明白）。

**必须的三道防线**：
1. **提交前**：`!pool.is_initialized()` ⇒ 整帧回同步路径，不提交；
2. **提交期**：任何一次 submit 抛异常 ⇒ 把「已提交但可能未执行」的块在**当前线程内联补跑**（沿用 `intraop_parallel.cpp:169-172` 的兜底形状），保证 `remaining` 恒可达 0；
3. **看门狗（建议，debug/测试构建）**：`frame` 侧记录 `group->submit_ns`，`cv.wait_for` 超时时打印 `remaining=N node=idx` 并置 `frame->failed` —— 把死锁暴露成可诊断的失败，而非挂死。生产构建仍用无超时 `cv.wait`（@640 单帧 355ms，误杀风险高）。

### 跨帧公平：用户裁定用 `g_parallel_sections` 弹性份额

**要避开的两个已证否版本**：
- 版1 all-or-nothing（现 `reserve_inflight_blocks`）：拿不满返 0 ⇒ 后到帧 `blocks=1` ⇒ 慢 7.4×；
- 版2 无条件等额除法（`budget /= inflight_frames`）：除数含「正在串行的帧」⇒ F×(32/F)=32 守恒 ⇒ `R(F)→1.0`。

**正确机制**：总量闸 + **只在真正并行重叠时分摊**的部分授予。
```cpp
// cap = core_threads - 1（那个 -1 是防 64 线程防线的本体，不得改成 threads）
grant acquire_blocks(int want, int cap) {
    for (;;) {
        const int cur = g_inflight.load();
        const int room = cap - cur;
        if (room <= 0) return {1, 0};                    // 池满：退同步（物理上限，保留）
        const int others = g_parallel_sections.load() - 1;  // ★ 真正在并行段的其它帧数
        int allow = room;
        if (others > 0) allow = std::min(allow, std::max(2, cap / (others + 1)));  // 下限 2，不退化成 1
        const int g = std::min(want, allow);
        if (g < 2) return {1, 0};
        if (g_inflight.compare_exchange_weak(cur, cur + g)) return {g, g};
    }
}
```

三条性质对方案要求：
| 要求 | 如何满足 |
|---|---|
| 不重现等额除法 | 除数是 `g_parallel_sections`（**真正处于并行段的帧数**），不是引擎在途帧数。按 s=0.793 锚点，约 2.4 帧在串行段 ⇒ `others≈0` ⇒ **多数时刻不分摊，单帧可吃满 cap** |
| 允许单帧在别人串行时临时多吃 | 别人在串行 ⇒ `others==0` ⇒ 不分摊 |
| 不得 all-or-nothing 饿死 | 只有 `g < 2` 才退同步；否则**部分授予**（拿 5 块也比 1 块好） |
| 不超订 / 不撑 64 线程 | `g_inflight ≤ cap` 是 CAS 的结构性事实 |

`g_parallel_sections` 维护：`execute_node_` 授予 ≥2 块时 `fetch_add(1)`，**`finish_node_` 里** `fetch_sub(1)`（不是提交完就减，否则整个并行段不计入）。

> **64 线程防线与公平机制是同一件事**：`enqueue_overflow` 的 `try_expand_temp_thread` 触发条件是 `!has_idle_core_thread()`。只要 `g_inflight ≤ core_threads-1` 恒成立，就恒有 worker 空闲 ⇒ 永不扩容。若 cap 取成 `core_threads`（不减 1），32 块跑满 32 worker ⇒ 一路扩容到 64。

### 施工顺序（用户裁定：直接上 S1）

| 阶段 | 内容 | 门 |
|---|---|---|
| **S1-a（前置核查，必做）** | 先打印 demo 配置的节点构成，统计「**作为独立 DAG 节点的 conv2d**」有几个（c2f/sppf 内部的 conv 物理上走不了异步） | **若 ≤3 个，立即停下来报告，不得默默做完低收益改造** |
| **S1-b** | `intraop_forward_ctx` / `intraop_block_group` / `run_intraop_blocks_async`(§6.6 F3 三道防线) / `dispatcher_slot_scope` 提升到头文件 / `Conv2dOperator::begin_forward_async` + `finish` / 引擎拆 `execute_node_` 与 `finish_node_` / 驱动循环删除内联执行 | 见 §6.5 质量门 + §6.6 |
| **S2** | pooling（需先扩声明表，单独一轮）、concat（不改）、RHI 路径（独立验证） | 不在本轮 |

**S1 的启用判据（全部满足才异步）**：
```cpp
const bool cont_ok = g_continuation_enabled          // 引擎 Option，缺省 false 灰度
    && !::runtime::in_pool_task()                    // F3 死锁闸，绝不能删
    && device_ == compute::compute_device::CPU       // RHI 先不做
    && deps.size() == 1                              // 单输入
    && is_leaf_conv2d(op);                           // 叶子 conv2d
```

**「序」的实质是 move 而非快照**：guard 必须在并行段前释放（池线程解 `std::mutex` 是 UB），释放后另一帧会立刻进入同一算子 ⇒ 只有把 `cached_input_` / `cached_col_` / 输出缓冲的所有权 **move 进 ctx**，数据才不会被下一帧 `resize()` 踩掉。代价：打破「一算子一份缓存」不变量，@640 conv_3 的 `col` ≈7.4MB/份 × 3 帧 ≈ **+15MB**（须在 `finish()` move 回成员 + 加空缓冲复用链）。

**锁序不变（且更弱）**：今日是 `run_node_` 里 guard 与 `router_m` **嵌套**持有；改造后 `finish()` 只持 guard，`router_m` 由回调在 guard **释放后**取 ⇒ 由「嵌套」变「先后」，方向仍是 `op_guard → router_m`，不新增环，**不需要重构 FrameState 的 router 模型**。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）

- **2026-11-08 · T2 扩围（父会话直接改方案，绕过派发）**：T1 质量轮以代码时序证否「已有负载预算足够兜住 C6」，用户当场批准 T2 由「改宽度常量」扩为「宽度解耦 + 超订防线 + 观测补丁」三项并行。已在 §6 T2 小节就地写入扩围说明、量化依据与新质量门（C6 判据从 `load_effective ≥2` 改为 `peak_inflight_blocks ≤ pool_threads`）。原 T2 质量门的 `load_effective 均值 ≥2` 条目作废，理由记在同一小节。
- **2026-11-08 · T1 的 load_effective 项降级**：`intraop_sched_stats` 结构体无该聚合字段（`intraop_scheduler.h:233-265` 只有 load_mean/load_instant/load_samples），demo 侧复算结构性恒 0。经用户裁定：T1 只声明「不可得」、不输出任何数值，补字段推迟到 T2 随观测补丁一并做。
- **2026-11-08 · T1 质量轮的两处口径澄清（不判不通过）**：① `load_mean=1.000` 是末 8 次决策滑窗尾值（`kWindowSize=8`）而非稳态，任何用它判 C6 正反的结论都不成立；② V1 窗口行的「平均 ms」只覆盖存活帧（V1 该次 `dropped_in=104/119`），故 L=λW 对 V1 该行严格不成立，需由 demo 侧补平均在途帧数作分母。
- [2026-11-08T09:52:07.989Z] 用户在 T2 质量轮进行中下达了三条实质裁定，改变了方案的验收门与核心机制，必须立即落进方案台账，否则 T2 质量轮、T2 修复轮、T3-T6 都会按过期规格执行：① 删除 `intraop_scheduler.cpp:698` 的 `budget /= inflight_div`（它是 V2≡V1 的直接原因，由 T2 新增的原子预留 `reserve_inflight_blocks` 独立保证 C6）；② 重定义验收门 G1——主判据改为「V2 不慢于 V1 且感知延迟更低」，2.5× 降为演化目标而非硬门；③ BN/SiLU 的 O(C·N) 串行段单独立项修复。这三条来自只读定量分析（R(F)=F/(s+F·p)，s→0 时恒等 1.000，F=3 上限 2.12×，F≥4.11 才达 2.5×）与用户确认，属方案级变更，不是子代理可代劳的实现细节。
- **2026-11-08 晚 · 分批走（用户裁定）**：T2 的缺陷修复与闸门改造拆开 —— 先修 T2 质量轮指出的 4 条实现缺陷（P1-1 计数器负漂移、P1-2 指示器恒 0、P2-1 跨档污染、P2-4 文档锚点），再单独一轮处理除法的存废。理由：每变动一个变量都能归因，避免「缺陷未修完」与「闸门设计不对」混在一起无法区分。
- **2026-11-08 晚 · 上界推导被推翻（重要修正）**：此前据 `R(F)=F/(s+F·p)` 得出「F=3 上限 2.12×、2.5× 数学上不可达、需 F≥4.11」的结论**过于悲观**。该式是「F 帧同时处于并行段」的 worst case。按锚点（s=0.793/p=0.207，每帧 2632 core-ms），任一时刻约 2.4 帧在串行段、0.6 帧在并行段，并行段那一帧可拿近全部 32 核 ⇒ 拉伸因子是「同时处于并行段的帧数」而非 F ⇒ **物理上界 `min(F, 4.32)×`，F=3 时 3× 在核容量上可行**（需 ~70% 核利用率，未实测，带宽/L3 可能压低）。**2.5× 维持「演化目标」不变**（用户裁定），但「不可达」的定性已被修正。
- **2026-11-08 晚 · T8 continuation 架构获准（用户裁定「直接上完整 continuation 架构」）**：新增 §6.5，排在 T2 修复轮验收后、T3 之前。用户未采纳「先测 CPU 利用率再定」的建议，直接选定完整架构。设计要点与质量门已落纸，其中**「投池天然公平」的前提已被调研证否**（affinity 路径是逐 worker 槽位注入，非全局 FIFO），故质量门强制要求**实测跨帧块数分布**，不得以「投池就公平」为由跳过。
- **2026-11-08 深夜 · §6.5 被三条实测级发现修订（新增 §6.6，内含强制更正）**：只读设计核实后 ① **F1：不能拆在 `forward()` 里** —— `c2f_operator.cpp:340-341` 的 `run_chain` 逐个子算子串行调用并立即使用返回值，`forward()` 返回 pending 会让复合算子读到未写完的 Tensor，而 V2 的 conv2d 绝大多数调用来自复合算子 ⇒ continuation 必须是**新增入口**，`forward()` 一行不改（这反而让 C1 成为结构保证）；② **F2：pooling/concat 在 V2 里是死代码** —— `dag_builder.cpp:103-116` 的声明表不含它们 ⇒ `num_subtasks=0` ⇒ `decide_intraop` 根本不被询问，三算子并列规划作废，**仅 conv2d 有收益面**，concat 判零 diff；③ **F3：`submit_lightweight` 会静默丢任务** —— `thread_pool.cpp:348-352` 在 `stop_` 置位时正常返回不抛异常，continuation 会导致 `remaining` 永不归零、驱动在 cv 上永久挂起，须三道防线。三条均已由父会话独立核实代码确认。
- **2026-11-08 深夜 · T8 施工路径裁定（用户）**：直接上 **S1（conv2d 全链路）**，跳过 S0 最小切片；跨帧公平采用 **`g_parallel_sections` 弹性份额**（除数为「真正处于并行段的帧数」而非在途帧数，别人串行时不分摊，能避开 `R(F)→1.0`）。另加一道前置闸：**S1 第一步必须统计「独立 DAG 节点的 conv2d」个数，若 ≤3 个立即停下报告**，不得默默做完低收益改造。
- **2026-11-08 深夜 · T2 验收结论（有条件通过）**：修复审查轮独立复跑确认 P1-1 的 `load_instant` 由 −24304 → 0、P1-2 的 `selftest_new_at_cap_plus1=1`/`old=0`、P2-1 的跨档污染 `inflight2` 由 16.00 → 0.00(n=0) 均已实证闭环；`t9_v1_v2_outputs_memcmp_identical` 全绿（`memcmp_fail=0 elems=204800 max_abs_diff=0.000`）；无越界（除法 `:735` 原样、C2 阈值零改动）。**审查轮另发现实现者的单测 9/9 是在旧二进制上跑的**（exe 15:52/15:54 早于 `intraop_scheduler.cpp` 19:41），已重建复跑补齐。遗留 8 条全属文档锚点与措辞（多为本轮新引入的漂移），**整段作为 T8 手册收口的强制清单**，且收口须用脚本核对 file:line 而非手写（T1→T2 已连续两轮出现行号漂移）。
- **2026-11-08 晚 · T5 被 T8 部分取代**：原「按在途上下文分窗」解决的正是「多帧争核污染加速比样本」，T8 改用「纯块计算口径」（`timed_block_ctx.max_ns`）从根上解决。T5 降级为 T8 之后的收口项（`minspeedup` 暴露到 Options 仍有诊断价值）。
- **2026-11-08 晚 · T2 修复轮对质量轮字面改法的一处必要偏离**：质量轮 P1-1 只写 `sub(keep)`，但那样会漏掉 `pending > dispatched` 的 `surplus` 永久泄漏（原收缩逻辑本就在退回它）。实现者按「合并到同一处」的要求收敛为 `keep + surplus ≡ pending`，父会话已确认**这是正确改法，不回退**。
- [2026-11-08T12:08:28.415Z] 用户裁定「直接上完整 continuation 架构」，这是架构级重写，必须落进方案台账并新增子任务分解，否则后续派发无依据。同时需记录两条修正：① 「F=3 上限 2.12×、2.5× 不可达」的推导被证明是等额除法的 worst case，按 s=0.793/p=0.207 锚点物理上界应为 min(F, 4.32)×；② 2.5× 维持「演化目标」不变（用户裁定）。这些是方案文档的父会话职责，子代理无法代写。
- [2026-11-08T13:19:22.118Z] T8 的 S1 施工规格需要依据只读设计的三条已核实发现（F1 不能拆在 forward() 内、F2 pooling/concat 在 V2 是死代码、F3 submit_lightweight 静默丢任务会导致永久挂起）改写方案 §6.5，否则实现轮会按已被证否的写法施工。同时需记录用户两项裁定（直接上 S1、用 g_parallel_sections 弹性份额）与 T2 验收结论。这些是方案文档的父会话职责。

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
