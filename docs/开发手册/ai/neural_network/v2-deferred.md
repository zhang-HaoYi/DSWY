# V2 缺省（v2-deferred）

> **定位**：V2（`ParallelInferenceEngine` + `AsyncParallelEngine` + `intraop_scheduler` 三件套）在 2026-11-07 推理吞吐修复方案（`docs/compose/plans/2026-11-07-v2-inference-throughput-fix.md`，下称「V2 方案」）下**全部未闭环项**的权威台账。V3 方案（`docs/compose/plans/2026-11-13-v3-engine-ir-multitask.md`，下称「V3 方案」）§2「V2 收口」行与 §6 T0 裁定：**不再施工**，整理为本章（V3 方案:54、V3 方案:111-123）。
> **纪律（先读）**：本章 13 条**全部处于未闭环状态**，任何措辞不得写成「已完成 / 已修复 / 已消除」；条目 12（`inflight_div`）为**待裁定**，本章只记录矛盾、**不替用户判定**。「不再施工」是 V3 方案的裁定，不等于问题已解决。
> **相关手册**：[inference/async_parallel_engine.md](./inference/async_parallel_engine.md)、[inference/parallel_inference_engine.md](./inference/parallel_inference_engine.md)、[inference/inference_engine.md](./inference/inference_engine.md)、[core/intraop_scheduler.md](./core/intraop_scheduler.md)
> **日期**：2026-11-13（V3 方案 T0 实现轮）

## 目录

- [1. 口径与使用方法](#1-口径与使用方法)
- [2. 未闭环条目](#2-未闭环条目)
- [3. 统一弃用条件与保留义务](#3-统一弃用条件与保留义务)
- [4. 可采信历史事实](#4-可采信历史事实)
- [5. 证据源与检查点索引](#5-证据源与检查点索引)

## 1. 口径与使用方法

- **每条五字段**：现状 / 未闭环原因 / 不再施工的裁定 / 弃用条件 / 若重启需先读的上下文；每条另有「一句话」摘要与「证据 file:line」。
- **证据行号口径**：源码、手册、测试文件的行号于 2026-11-13 用 grep/read **实读核对**（抽样清单见 §5）；V3 方案、V2 方案、移交提示词的行号取自对整个文件的完整读取。行号会随代码改动漂移——**重启时必须重新核对，不得直接沿用**。
- **三个简称**（下文不再重复全路径）：
  - **V3 方案** = `docs/compose/plans/2026-11-13-v3-engine-ir-multitask.md`
  - **V2 方案** = `docs/compose/plans/2026-11-07-v2-inference-throughput-fix.md`
  - **移交提示词** = 第 2 次移交提示词 `E:\桌面\新建 文本文档.txt`（V2 台账的权威来源；其【五】【六】【七】【八】【九】【十一】节是本章主要证据）
- 重开任何一条，都必须先过用户裁定；本章不构成开工授权。

## 2. 未闭环条目

> 13 条与 V3 方案 §6 T0（V3 方案:114）逐条对应，一条不少。

### 1. T4 修复轮B：9 处锚点的第 9 处 + 全量回核脚本 + 检查点

> **一句话**：T4 质量轮门4 报出的 9 处文档锚点缺陷，修复轮A 只落盘 8 处；第 9 处锚点修正、B 项全量回核脚本、E 项修复轮检查点三项都未做，T4 至此未闭环。
> **证据**：移交提示词:64-65、:77-102、:97-98；`docs/compose/checkpoints/T4-T4-try-take-latest/T4-T4-try-take-latest-质量轮.md:17`、`:20`；V3 方案:54。

| 字段 | 内容 |
|------|------|
| 现状 | 质量轮门4 **抽核约 120 条即发现 9 处**锚点缺陷（T4 质量轮:17、:20），修复轮A 落盘 **8/9**（移交提示词:65、:77-87）。剩余：① A 项——`run_yolov8.cpp:1266` 的注释仍写 `intraop_scheduler.cpp:515-529`，应为 `525-538`，目标行号已复核但**未写入**（移交提示词:90-92；2026-11-13 实读：该注释确在 `examples/yolov8_demo/run_yolov8.cpp:1266`，`intraop_reject_name` 实际位于 `src/AI/neural_network/core/intraop_scheduler.cpp:525-538`）；② B 项——「`async_parallel_engine.md` 全部 `:NNN` 锚点 + `run_yolov8.cpp` 全部跨文件/自锚」的**强制全量回核脚本**（显式规格表、落 `t4_fix_logs\`、输出规模/OK/MISMATCH/NOTFOUND 计数）**未跑**（移交提示词:93-96）；③ E 项——`longrun` 修复轮检查点**未写**（移交提示词:102）。 |
| 未闭环原因 | 修复轮A 经用户批准「提前返回」，8/9 即止（移交提示词:65）；实现轮自述「86 条全部回核」已被质量轮抽核**证伪**，全量回核必须真跑、不许只改清单了事（移交提示词:97-98；对照 `docs/compose/checkpoints/T4-T4-try-take-latest/T4-T4-try-take-latest-实现轮.md:13` 的「脚本回核 86 个 :NNN 锚点」自述）。 |
| 不再施工的裁定 | V3 方案:54「V2 收口」行明列本项未闭环并裁定**不再施工**；不得再以修复轮B 名义修改 V2 的代码注释、手册锚点或补写该检查点。 |
| 弃用条件 | **V3 上线且良好 → v1/v2 随即废弃**；不拆除前的保留义务：基线对拍仍要用（bench `tp_ratio>=2.5`、`lat_ratio<=1.0`、`t9_v1_v2_outputs_memcmp_identical`），细则见 [§3](#3-统一弃用条件与保留义务)。 |
| 若重启需先读的上下文 | V3 方案 §6 T0（V3 方案:111-123）；移交提示词【六】（:59-104）；`docs/compose/checkpoints/T4-T4-try-take-latest/`（实现轮 + 质量轮两份）；锚点回核的正确做法见 `docs/compose/checkpoints/T3-zero-copy-bareframe/T3-zero-copy-bareframe-修复轮.md:17-19`（显式规格表 + 独立回读双实现，**禁止**「同句最近反引号」启发式）；若 `t4_fix_logs\` 尚在，先读其全量回核输出。 |

### 2. T4 修复审查轮未派出

> **一句话**：修复轮B 是审查轮的前置，B 未完成 ⇒ T4 修复审查轮从未派出，T4 停在「实现轮✅ → 质量轮❌（仅门4）→ 修复轮A 8/9」。
> **证据**：移交提示词:14-16（下一步安排与「不要跳过审查轮直接进 S2」）、:103-104（审查轮复核清单）；V3 方案:54。

| 字段 | 内容 |
|------|------|
| 现状 | 审查轮的复核清单已写明——**8+1 条锚点、全量回核计数、保序零变化未被碰、C1/C2/C6、1 连跑 13/13，通过后 T4 闭环**（移交提示词:103-104）——但从未执行；「通过后 T4 闭环」的条件未满足，T4 现状是**未闭环**（移交提示词:14-16）。 |
| 未闭环原因 | 前置条目 1（修复轮B）未完成，审查轮无从派出。 |
| 不再施工的裁定 | V3 方案:54；不得再补派 V2 的 T4 修复审查轮。 |
| 弃用条件 | **V3 上线且良好 → v1/v2 随即废弃**；不拆除前的保留义务：基线对拍仍要用（bench `tp_ratio>=2.5`、`lat_ratio<=1.0`、`t9_v1_v2_outputs_memcmp_identical`），细则见 [§3](#3-统一弃用条件与保留义务)。 |
| 若重启需先读的上下文 | 同条目 1；另加审查轮要复核的既有证据——保序零变化（T4 质量轮:17 门1：`skipped_seq_` 唯一写点 `cpp:485`、唯一读点 `cpp:397`）、独立 5 连跑 13/13（同:17 门2）。 |

### 3. T4 demo 实跑取证（`taken_latest` 实测）

> **一句话**：`try_take_latest` 在 demo 侧的效果从未实测——该 demo exe 未含 T4（退出统计 `taken_latest=0`），取证留 T6/人工，而 T6 也未做。
> **证据**：移交提示词:118（`taken_latest=0`）、:72-73（demo 实测补数留 T6/人工）、:25（demo 单次窗口不可作比值来源）；`docs/compose/checkpoints/T4-T4-try-take-latest/T4-T4-try-take-latest-实现轮.md:28`。

| 字段 | 内容 |
|------|------|
| 现状 | 「★ `taken_latest=0` —— 该 demo exe 未含 T4（用户确认），T4 效果取证留 T6/人工」（移交提示词:118）；「值不值」裁定中的 demo 量级是**推导值非实测**（移交提示词:71-73；T4 实现轮检查点:28）。压帧窗口 590.3~599.5 ms 等数字来自**测试装置**实测，不是 demo 实测（`docs/开发手册/ai/neural_network/inference/async_parallel_engine.md:460-462`）。 |
| 未闭环原因 | demo 是交互菜单 + 真实相机 + OpenCV GUI，子代理无法自动实跑、不得改成无人值守（移交提示词:167）；性能数字还必须标注电源策略与机器负载，慢窗数据已被电源策略污染不得引用（移交提示词:132-135）。 |
| 不再施工的裁定 | V3 方案:54；V3 的 demo 属交付产物、按 C17 **不参与对拍、不作比值来源**（V3 方案:34、:263-274），不回头补 V2 demo 的实跑取证。 |
| 弃用条件 | **V3 上线且良好 → v1/v2 随即废弃**；不拆除前的保留义务：基线对拍仍要用（bench `tp_ratio>=2.5`、`lat_ratio<=1.0`、`t9_v1_v2_outputs_memcmp_identical`），细则见 [§3](#3-统一弃用条件与保留义务)。 |
| 若重启需先读的上下文 | 移交提示词【八】（:114-135）、【十一】（:166-178）；`docs/开发手册/ai/neural_network/inference/async_parallel_engine.md` §10.6（:446-462）；V3 方案 C17（V3 方案:34）。 |

### 4. T12/T13 flaky（残余时序敏感面）

> **一句话**：T4 新增用例 T12（停滞期准入）与 T13（跳号不死锁）依赖 400/600 ms 头帧预算，负载敏感；质量轮只记录、不判 FAIL，flaky **未消除**。
> **证据**：移交提示词:74-75（残余 flaky 面原文）；`docs/compose/checkpoints/T4-T4-try-take-latest/T4-T4-try-take-latest-质量轮.md:17`（门2 同一记载）；用例位置 `tests/ai/neural_network/test_async_parallel.cpp:944`（T11）、`:1016-1017`（T12，`DEBUG_TEST_F` 宏跨两行）、`:1081`（T13）。

| 字段 | 内容 |
|------|------|
| 现状 | 「残余 flaky 面（记录不判 FAIL）：T12 断言 `in_flight==3`、T13 断言 `completed==2` 依赖 400/600 ms 头帧预算」（移交提示词:74-75；T4 质量轮:17 补充实测「本轮负载 8~10% 下绿，实现轮 17~28% 下绿」）。断言与装置时序预算耦合，未做确定性化改造，**未判 FAIL、也未修复**。 |
| 未闭环原因 | 确定性化需要改测试装置时序，属施工项；V3 方案裁定不再施工。 |
| 不再施工的裁定 | V3 方案:54。**不得**把该记录表述为「flaky 已消除」；引用这两个用例的绿灯时必须带上负载条件。 |
| 弃用条件 | **V3 上线且良好 → v1/v2 随即废弃**；不拆除前的保留义务：基线对拍仍要用（bench `tp_ratio>=2.5`、`lat_ratio<=1.0`、`t9_v1_v2_outputs_memcmp_identical`），细则见 [§3](#3-统一弃用条件与保留义务)。 |
| 若重启需先读的上下文 | 移交提示词:74-75；T4 质量轮:17；`docs/开发手册/ai/neural_network/inference/async_parallel_engine.md` §10.6 用例表（:452-458）与 §7 的维护推论「flaky 是被装置压住的，不是被消除的」（:226-228）。 |

### 5. T5 minspeedup 分窗（加速比闸门按在途上下文分窗 + 配置面）

> **一句话**：T5 要做的「speedup 滑窗按 op-kind × 在途上下文档分窗 + `minspeedup` 暴露到引擎 Options」从未施工，后被 T8 部分取代，T8 结案后也未收口。
> **证据**：V2 方案:160-171（T5 任务与质量门）、:56（决策：只分窗、不动 1.25）、:209、:255、:384（三处记载「T5 被 T8 部分取代」）；V3 方案:54。

| 字段 | 内容 |
|------|------|
| 现状 | 2026-11-13 实读：`kMinSpeedup = 1.25` 仍在（`src/AI/neural_network/core/intraop_scheduler.cpp:75`，闸门注释 `:784`）；speedup 滑窗仍是**每算子种类一个**的进程级共享窗（`intraop_scheduler.cpp:192` `sample_window speedup[kKindCount]`），**未见**按在途上下文分窗；`min_speedup` 只是只读常量面字段（`include/AI/neural_network/core/intraop_scheduler.h:360`），配置通道只有环境变量 `MYLIB_INTRAOP_TUNE` 的 `minspeedup` 键（`intraop_scheduler.cpp:142-143`），**未见**引擎 Options 通道。 |
| 未闭环原因 | T8 改用「纯块计算口径（`timed_block_ctx.max_ns`）」从根上解决多帧争核污染样本的问题，T5 降级为收口项（V2 方案:255、:384），且 T8 结案后 T5 也未再立项（移交提示词:108 把 T5 排在「在后」）。 |
| 不再施工的裁定 | V3 方案:54；V3 的对应物是「编译期成本模型 + 位图块划分，每节点宽度写进 ExecPlan，运行期零启发式」（V3 方案:45、:81），不存在 V2 闸门分窗问题。 |
| 弃用条件 | **V3 上线且良好 → v1/v2 随即废弃**；不拆除前的保留义务：基线对拍仍要用（bench `tp_ratio>=2.5`、`lat_ratio<=1.0`、`t9_v1_v2_outputs_memcmp_identical`），细则见 [§3](#3-统一弃用条件与保留义务)。 |
| 若重启需先读的上下文 | V2 方案 §6 T5（:160-171）与 §6.5「必须改造 `kMinSpeedup` 滑窗」（:249-253）；`docs/开发手册/ai/neural_network/core/intraop_scheduler.md` §5.2（:166，五个滑窗）与 §5.7（:368，`MYLIB_INTRAOP_TUNE` 标定）；检查点 `docs/compose/checkpoints/T-A3-grain-attribute/`、`docs/compose/checkpoints/T-A3-A3-grain-unit-cost/`。⚠ 上面「未见」两处是 T0 抽样勘察的结论，重启第一件事仍是重新通读 `decide_intraop` 确认。 |

### 6. S2（c2f / sppf / detect_head 内部 conv 并行）

> **一句话**：把复合算子内部 conv 纳入并行路径的 S2 从未启动，且派实现轮前**必须向用户确认范围**——该确认从未发生。
> **证据**：移交提示词:110-112（S2 要点原文）、:107（任务顺序：T4B → T4 修复审查 → **S2 内部 conv 并行化** → 挂账 A1+A2）；V3 方案:54、:114。

| 字段 | 内容 |
|------|------|
| 现状 | 2026-11-13 实读：`src/AI/neural_network/runtime/dag_builder.cpp:103-116` 的 `intraop_subtasks_for_operator` 声明表已含 Conv2d / ConvBnSiLU / C2f / SPPF / DetectHead / Dense；但复合算子内部 conv **仍走本模块的同步执行器**（`include/AI/neural_network/core/intraop_scheduler.h:345` 注释原文），经 `run_chain` 串行调用、物理上到不了 continuation（`docs/开发手册/ai/neural_network/inference/parallel_inference_engine.md` §10.1 :667-671）。移交提示词记录收益面为「conv 决策主力 65/72 次每帧，T8 只覆盖 8.3%」（移交提示词:111）。**S2 的具体改法未设计、未施工。** |
| 未闭环原因 | 「收益面大但会打开 V2 今天未启用的路径、归因难度大——**派实现轮前须向用户确认范围**」（移交提示词:112），该确认未发生，任务从未派出。 |
| 不再施工的裁定 | V3 方案:54；V3 的对应物是复合算子/多任务在编译期位图块划分下统一获得节点宽度（V3 方案:45、:80），不走「扩 V2 声明表」这条路。 |
| 弃用条件 | **V3 上线且良好 → v1/v2 随即废弃**；不拆除前的保留义务：基线对拍仍要用（bench `tp_ratio>=2.5`、`lat_ratio<=1.0`、`t9_v1_v2_outputs_memcmp_identical`），细则见 [§3](#3-统一弃用条件与保留义务)。 |
| 若重启需先读的上下文 | 移交提示词【七】（:106-112）；V2 方案 §6.6 F1/F2（:281-300）与施工顺序表（:347-353）——注意该表的「S2」行指 **pooling / concat / RHI**，与移交提示词的 S2（内部 conv 并行）**口径不同**，以移交提示词为准；`docs/开发手册/ai/neural_network/inference/parallel_inference_engine.md` §10.1（:665-710）；检查点 `docs/compose/checkpoints/T4-T4-try-take-latest/`。 |

### 7. A1 帧间饥饿未证明

> **一句话**：帧间饥饿是否被解决，从未按「负载受控 + 修复前后对照」的判据证明过。
> **证据**：移交提示词:137-139（A1 挂账原文）；V2 方案:214（§6.5 病症 2「帧间饥饿（最严重）」）、:261（质量门「跨帧公平必须实测，不得假设」）。

| 字段 | 内容 |
|------|------|
| 现状 | A1 原文：「判据必须『负载受控 + 修复前后对照』，不得用单次 `load_saturated=0` 下结论（今晚该次同样只是单次）」（移交提示词:138-139）。此后 T8 的 `t11` 采到了每帧块数分布 `granted_hist`，但**未采进程 CPU 利用率**（`docs/开发手册/ai/neural_network/inference/parallel_inference_engine.md:678-683`），不满足 A1 判据；移交提示词（2026-11-12）与 V3 方案（2026-11-13）**均仍将 A1 记为未闭环**。 |
| 未闭环原因 | 判据所需的对照实验未做；机器不空闲、demo 无法自动实跑（移交提示词:132-135、:167）。 |
| 不再施工的裁定 | V3 方案:54；V3 的对应验收是「提交即回退 + `inline_waits==0` 全程计数 + 64 节点 × 3 帧压力用例无饥饿」（V3 方案 §9.1 C18 :313、§9.4 :330-334），不回头证明 V2。 |
| 弃用条件 | **V3 上线且良好 → v1/v2 随即废弃**；不拆除前的保留义务：基线对拍仍要用（bench `tp_ratio>=2.5`、`lat_ratio<=1.0`、`t9_v1_v2_outputs_memcmp_identical`），细则见 [§3](#3-统一弃用条件与保留义务)。 |
| 若重启需先读的上下文 | 移交提示词【九】（:137-142）；V2 方案 §6.5（:211-233）与质量门（:257-267）；`docs/开发手册/ai/neural_network/inference/parallel_inference_engine.md` §10.1（:678-683）；V3 方案 §9（:304-339）。 |

### 8. A2 V2 慢于 V1 未定量归因

> **一句话**：V2 比 V1 慢的主因始终没有定量归因，头号实测入口（每帧分段打点）从未执行。
> **证据**：移交提示词:140（A2 挂账原文）、:128-131（第八节第 3 条的裁定实验）、:134-135（慢窗数据已被电源策略污染，不得引用）。

| 字段 | 内容 |
|------|------|
| 现状 | A2 原文：「V2 慢于 V1 主因未定量归因 —— 第八节第 3 条是头号实测入口」（移交提示词:140）。该实验——每帧分段打点 `elapsed_ms / postprocess_ms / draw_ms` + 打印 `#boxes_drawn` 与 `#raw_detections` + 出框场景绘制空转 A/B（移交提示词:129-130）——**未执行**；相关候选解释与「模型一直在输出框」前提也未验证（移交提示词:127、:131）。 |
| 未闭环原因 | 需要 demo 实跑与空闲机；性能读数必须标注电源策略与机器负载，慢窗数据已被污染不得引用（移交提示词:132-135）。 |
| 不再施工的裁定 | V3 方案:54；V3 的性能验收走三臂 bench 同机交替（V3 方案:170、:176，C17 :34），不回头归因 V2。 |
| 弃用条件 | **V3 上线且良好 → v1/v2 随即废弃**；不拆除前的保留义务：基线对拍仍要用（bench `tp_ratio>=2.5`、`lat_ratio<=1.0`、`t9_v1_v2_outputs_memcmp_identical`），细则见 [§3](#3-统一弃用条件与保留义务)。 |
| 若重启需先读的上下文 | 移交提示词【八】（:114-135）、【九】（:140）；V3 方案 §2 性能基线行（V3 方案:52）。 |

### 9. A3(a)：overhead 含池排队，污染 `not_worthwhile` 闸门

> **一句话**：A3 已关闭但遗留缺陷 (a) 未修——闸门用的 overhead 估算含线程池排队等待，`not_worthwhile` 判据被污染。
> **证据**：移交提示词:56-57（A3 结案与两缺陷原文）、:142（收口前必清）；V3 方案:54。

| 字段 | 内容 |
|------|------|
| 现状 | A3 结案原文：「零改动正确；★遗留两缺陷未修（(a) overhead 含池排队污染 `not_worthwhile` 闸门 …）」（移交提示词:56-57）。2026-11-13 实读：`not_worthwhile` 判定仍在 `src/AI/neural_network/core/intraop_scheduler.cpp:784`（⑤b 加速比闸门注释）、`:805`、`:818`；overhead 参与规模估算（`:751-752`）；**排队污染问题未修**。 |
| 未闭环原因 | A3 结案时用户裁定「零改动正确」，两缺陷挂账未修（移交提示词:56-57、:142）。 |
| 不再施工的裁定 | V3 方案:54；V3 运行期零启发式、无该闸门（V3 方案:81）。 |
| 弃用条件 | **V3 上线且良好 → v1/v2 随即废弃**；不拆除前的保留义务：基线对拍仍要用（bench `tp_ratio>=2.5`、`lat_ratio<=1.0`、`t9_v1_v2_outputs_memcmp_identical`），细则见 [§3](#3-统一弃用条件与保留义务)。 |
| 若重启需先读的上下文 | 移交提示词【五】（:56-57）、【九】（:142）；检查点 `docs/compose/checkpoints/T-A3-A3-grain-unit-cost/`、`docs/compose/checkpoints/T-A3-grain-attribute/`；V2 方案 §6.5 闸门体系去留表（:247-253）。 |

### 10. A3(b)：`unit_cost` 滑窗只喂被拒节点（结构性选择偏置）

> **一句话**：A3 遗留缺陷 (b) 未修——`unit_cost` 滑窗的样本只来自被拒（退回单线程）的节点，构成结构性选择偏置。
> **证据**：移交提示词:56-57、:142；代码现状 `src/AI/neural_network/core/intraop_scheduler.cpp:406-415`（`push_unit_cost_locked` / `unit_cost_locked`）、`:997-999`（注释原文「**不**把并行路径测出的单位成本塞进 `unit_cost` 窗」）。

| 字段 | 内容 |
|------|------|
| 现状 | A3 结案原文：「(b) `unit_cost` 滑窗只喂被拒节点=结构性选择偏置」（移交提示词:57）。2026-11-13 实读：`unit_cost` 窗由 `push_unit_cost_locked` 单点喂样（`intraop_scheduler.cpp:406-408`），且实现注释明确不把并行路径测出的单位成本入窗（`:997-999`）——偏置是结构性的，**未修**。 |
| 未闭环原因 | 同条目 9：A3 结案时裁定「零改动正确」，两缺陷一并挂账（移交提示词:56-57、:142）。 |
| 不再施工的裁定 | 同条目 9（V3 方案:54、:81）。 |
| 弃用条件 | **V3 上线且良好 → v1/v2 随即废弃**；不拆除前的保留义务：基线对拍仍要用（bench `tp_ratio>=2.5`、`lat_ratio<=1.0`、`t9_v1_v2_outputs_memcmp_identical`），细则见 [§3](#3-统一弃用条件与保留义务)。 |
| 若重启需先读的上下文 | 同条目 9，另加 `docs/开发手册/ai/neural_network/core/intraop_scheduler.md` §5.2（:166，五个滑窗的定义与长度）。 |

### 11. T2 文档锚点 8/11 口径不一

> **一句话**：T2 遗留的文档锚点条数在两个权威载体里一个记 **8 条**、一个记 **11 条**，从未对账统一，清单从未以单一口径冻结。
> **证据**：V2 方案:383（「遗留 8 条全属文档锚点与措辞」）；移交提示词:141（「T2 遗留 11 条文档锚点与措辞（收口时一并清，脚本核对）」）；`docs/compose/checkpoints/T2-intraop-width-decouple/T2-intraop-width-decouple-质量轮.md:47`（「残留 8 条作为 T8 手册收口的强制清单」）、`:83`；V3 方案:54（「T2 文档锚点 8/11 口径」）。

| 字段 | 内容 |
|------|------|
| 现状 | **8 条** = T2 质量轮 unfinished 清单（T2 质量轮:47、:83；V2 方案:383 同口径）；**11 条** = 移交提示词的收口口径（:141）。两个数字并存于权威载体，清单条数从未对账，「收口时一并清」的收口动作也从未发生。 |
| 未闭环原因 | T2 结案为「有条件通过」，锚点遗留被移交为「T8 手册收口的强制清单」（V2 方案:383），后续轮次各自计数（T1→T2 已连续两轮出现行号漂移，见 T2 质量轮:84）。 |
| 不再施工的裁定 | V3 方案:54；不得再以 T2 收口名义修改 V2 手册锚点。 |
| 弃用条件 | **V3 上线且良好 → v1/v2 随即废弃**；不拆除前的保留义务：基线对拍仍要用（bench `tp_ratio>=2.5`、`lat_ratio<=1.0`、`t9_v1_v2_outputs_memcmp_identical`），细则见 [§3](#3-统一弃用条件与保留义务)。 |
| 若重启需先读的上下文 | V2 方案:383；T2 质量轮（`docs/compose/checkpoints/T2-intraop-width-decouple/T2-intraop-width-decouple-质量轮.md:44`、`:47`、`:77`、`:83-84`）；T2 修复轮（同目录，P2-4 锚点校正记录 :17-19、:26、:38）；移交提示词:141。⚠ 重启第一步是**清单对账**（8 ∪ 11 到底几条、各指哪些锚点），不得直接按任一数字开工。 |

### 12. `intraop_scheduler.cpp:737,745` 的 `inflight_div`：与 V2 方案 P:118「删除」、P:383「原样」矛盾 —— **待裁定**

> **一句话**：同一个 `budget /= inflight_div`，V2 方案一处写「删除」、一处写「原样」，而当前代码仍在——本条**只记录矛盾与代码事实，不作任何判定**。
> **证据**：代码 `src/AI/neural_network/core/intraop_scheduler.cpp:737`（`inflight_div` 定义）、`:745`（`budget /= inflight_div`）；V2 方案:118（撤销动作：「删除 `intraop_scheduler.cpp:698` 的 `budget /= inflight_div`」）、V2 方案:383（T2 验收结论：「无越界（除法 `:735` 原样、C2 阈值零改动）」）；V3 方案:54（「`intraop_scheduler.cpp:737,745` inflight_div 存疑均未闭环」）。

| 字段 | 内容 |
|------|------|
| 现状 | 2026-11-13 实读：`intraop_scheduler.cpp:735-737` 取 `frame_context_inflight()` 并定义 `inflight_div`，`:745` 执行 `budget /= inflight_div`（`:725-734` 有口径注释「除数是 `frame_context_inflight()` 的**含自己**原值」）。V2 方案内部两处**相反**记录：**P:118** 的撤销动作为「删除」（当时行号 `:698`），**P:383** 的 T2 验收结论为「原样」（当时行号 `:735`）——两处行号也都已漂移到 `:737` / `:745`。 |
| 未闭环原因 | 2026-11-08「分批走」裁定把「缺陷修复」与「除法存废」拆开（V2 方案:378），除法存废此后**没有回到台账收口**：验收按「原样」记录、撤销块按「删除」记录，矛盾悬置至今。 |
| 不再施工的裁定 | **待裁定**——本条不替用户判定删除或保留。V3 方案:54 将其列为「存疑未闭环」；V3 侧另有「`inflight_div` 等 V2 常数不继承」的裁定（V3 方案:45、:81），但那是 **V3 的事，不构成对 V2 代码的处置结论**。重启必须先由用户裁定，再动代码或文档。 |
| 弃用条件 | **V3 上线且良好 → v1/v2 随即废弃**；不拆除前的保留义务：基线对拍仍要用（bench `tp_ratio>=2.5`、`lat_ratio<=1.0`、`t9_v1_v2_outputs_memcmp_identical`），细则见 [§3](#3-统一弃用条件与保留义务)。 |
| 若重启需先读的上下文 | V2 方案:94-120（⛔ 撤销块全文，含反直觉后果 :120）与 :377-384（三条实质裁定 + 分批走 + T2 验收结论）；`docs/compose/checkpoints/T2-intraop-width-decouple/T2-intraop-width-decouple-修复轮.md:6`（「不动闸门设计（不删 `intraop_scheduler.cpp:735` 的 `budget /= inflight_div`）」）；`docs/开发手册/ai/neural_network/core/intraop_scheduler.md` §5.2.1（:188，T2 超订防线）；代码 `intraop_scheduler.cpp:725-747`。 |

### 13. T7（BN/SiLU 串行段）与 G1' 的冲突

> **一句话**：T7 单独立项的 BN/SiLU O(C·N) 串行段优化与 G1' 硬门互相拉扯（降 s 会让 V2/V1 比值变小），做之前须记录对 G1' 的影响——至今未做，优先级也未裁定。
> **证据**：移交提示词:108-109（T7 与 G1' 冲突原文）、:172（「让库变快」与「让 V2 比 V1 快」互相拉扯）；V2 方案:377（③ BN/SiLU 的 O(C·N) 串行段单独立项修复）、:120（反直觉后果：s 从 0.79 降到 0.3 时 R(3) 从 2.12× 掉到 1.25×）、:185-197（G1'/G2 验收门重定义）。

| 字段 | 内容 |
|------|------|
| 现状 | T7 **未立项施工**。冲突本身已定量记录（V2 方案:120），移交提示词要求「做时须记录对 G1' 影响」（:109）——该记录随 T7 未做而**不存在**；「T7 与 G1' 谁优先」也**没有裁定记录**。 |
| 未闭环原因 | 两个目标互相拉扯：修串行段（降 s）会让 V2/V1 比值变小，直接威胁 G1'（V2 方案:120、移交提示词:172）；须用户裁定优先级后才能开工。 |
| 不再施工的裁定 | V3 方案:54；V3 不背 G1'，验收口径是「V3 吞吐与单帧不劣于 V1、三臂同机交替」（V3 方案:52、:170、:176）。 |
| 弃用条件 | **V3 上线且良好 → v1/v2 随即废弃**；不拆除前的保留义务：基线对拍仍要用（bench `tp_ratio>=2.5`、`lat_ratio<=1.0`、`t9_v1_v2_outputs_memcmp_identical`），细则见 [§3](#3-统一弃用条件与保留义务)。 |
| 若重启需先读的上下文 | 移交提示词【七】（:106-112）、【十一】第 4 条（:172）；V2 方案:120、:185-197、:377。⚠ 台账里「T7」有**两个所指**：【七】的 T7 = BN/SiLU 串行段立项（本条）；【十一】第 7 条的 T7 = flaky 受控重测（移交提示词:176，另见 :54-55 记载 20/20 全绿），两者不是一件事，勿混。 |

## 3. 统一弃用条件与保留义务

- **弃用条件（上面 13 条每条均已复述）**：**V3 上线且良好 → v1/v2 随即废弃**。依据：V3 方案 §0「v1/v2 冻结保留为不劣化基线（V3 上线且良好后 v1/v2 随即废弃）」（V3 方案:12）、§4 决策「V2 未闭环项不再施工，整理为『V2 缺省文案』写进开发手册并写明弃用条件」（V3 方案:89）、§2「V2 收口」行（V3 方案:54）。在该条件成立之前，v1/v2 **冻结保留**，本章 13 条全部保持「未闭环」，不施工。
- **不拆除前的保留义务**：v1/v2 仍要参与基线对拍，以下三者必须保持全绿、**不得放宽**：
  - `tests/ai/neural_network/bench_inference_v1v2.cpp:1825` —— `tp_ratio >= 2.5`（阈值原样）；
  - `tests/ai/neural_network/bench_inference_v1v2.cpp:1831` —— `lat_ratio <= 1.0`（阈值原样）；
  - `tests/ai/neural_network/test_parallel_inference.cpp:1079` —— `t9_v1_v2_outputs_memcmp_identical`（V1 vs V2 输出位级 memcmp）。
  依据：V3 方案 C1（V3 方案:18）「bench 断言 `tp_ratio>=2.5`、`lat_ratio<=1.0` 未变；`t9_v1_v2_outputs_memcmp_identical` 全绿」；且任何 V3 对共享内核的改动都必须跑 v1 基线与 t9 对拍（V3 方案:100）。
- **退役的执行时机**：由用户另行裁定——V3 方案明确「v1/v2 代码在本方案内不删（退役由后续文档与用户裁定）」（V3 方案:58）。本章**不授权**任何自动删除或回滚。

## 4. 可采信历史事实

> 以下三条是 V2 台账中**已结案**的结论，作为历史事实保留。每条一律标注「**V2 阶段结论，V3 不复用**」：V3 的对应机制另立（规范化 IR、注册表契约、ExecPlan、原生算子间/内并发），**不得**把这些结论当作 V3 的验收证据。

### H1 · T3 完全闭环 —— V2 阶段结论，V3 不复用

- **结论**（移交提示词:51-55 原文口径）：源节点免值拷贝（`router_cpu_ref :502`）、`submit_frame` 裸帧入口、async 死锁根因 = `stop_` 锁外发布丢唤醒 → `:472` 锁内发布已修；`test_parallel_inference` 20/20 + `test_async_parallel` 45 连绿（25+20）；**T7 flaky 受控裁定 20/20 全绿**，T3/T8 引入关系可排除（T2/T8 的 `decide_intraop` 对失败率影响不可排除，**留 T6 大样本**——该「留 T6」项随 T6 未做而悬置）。
- **证据**：移交提示词:51-55。⚠ 其中行号为台账记录时点口径，重启时须重新核对。
- **现状落点**：`docs/开发手册/ai/neural_network/inference/parallel_inference_engine.md` §2.2.2（源节点免拷贝）、`docs/开发手册/ai/neural_network/inference/async_parallel_engine.md` §9（裸帧入口）、§5 注释块（`stop_` 锁内发布）。

### H2 · T8 结案但边界未覆盖 —— V2 阶段结论，V3 不复用

- **结论**（移交提示词:48-50 原文口径）：T8 S1-b continuation 架构，用户裁定不设质量轮；★未覆盖边界**不得弱化**：`completed_inline` 零覆盖、finisher 无异常注入/TSan、析构 vs 在飞块裸 `this`=UB 无护栏、`n_down>1` 无断言、@160/@640 位级回归缺失、continuation 只覆盖约 **8.3% 决策面 / 14.5% MAC**。
- **证据**：移交提示词:48-50；手册详情（可触发面 6 个 conv2d、跨帧公平实测与未测项、watchdog 未接线、@160/@640 未覆盖）见 `docs/开发手册/ai/neural_network/inference/parallel_inference_engine.md` §10.1（:665-710）。
- **引用纪律**：任何后续文档引用 T8 结论时，必须连同这些未覆盖边界**一起**引用，不得只引结论。

### H3 · A3 关闭但两缺陷未修 —— V2 阶段结论，V3 不复用

- **结论**（移交提示词:56-57 原文口径）：A3 关闭，零改动正确；★遗留两缺陷未修：(a) overhead 含池排队污染 `not_worthwhile` 闸门；(b) `unit_cost` 滑窗只喂被拒节点 = 结构性选择偏置。
- **证据**：移交提示词:56-57、:142。两缺陷的缺省条目见 §2 条目 9、条目 10（**未闭环**，不再施工）。

## 5. 证据源与检查点索引

**证据源（本章全部条目的来源，均只读引用）**

1. V3 方案：`docs/compose/plans/2026-11-13-v3-engine-ir-multitask.md`（§0 :12、C1 :18、C17 :34、§2「V2 收口」行 :54、§3 :58、§4 :81/:89、§6 T0 :111-123、§9 :304-339）
2. 第 2 次移交提示词（V2 台账权威来源）：`E:\桌面\新建 文本文档.txt`（【五】:47-57、【六】:59-104、【七】:106-112、【八】:114-135、【九】:137-142、【十一】:166-178）
3. V2 方案与偏差台账：`docs/compose/plans/2026-11-07-v2-inference-throughput-fix.md`（§6 T5 :160-171、⛔ 撤销块 :94-120、G1' 重定义 :185-197、§6.5 :207-275、§6.6 :277-367、偏差台账 :370-387）

**检查点载体（重启时先读，勿删）**

- `docs/compose/checkpoints/T4-T4-try-take-latest/`（实现轮、质量轮）
- `docs/compose/checkpoints/T2-intraop-width-decouple/`（实现轮、质量轮、修复轮）
- `docs/compose/checkpoints/T-A3-grain-attribute/`、`docs/compose/checkpoints/T-A3-A3-grain-unit-cost/`
- `docs/compose/checkpoints/T3-zero-copy-bareframe/`、`docs/compose/checkpoints/T3-T3-zero-copy-bareframe/`
- `docs/compose/checkpoints/T1-observability-metrics/`
- 正式检查点目录（移交提示词:151）：`C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\`

**T0 实现轮抽样回核清单（2026-11-13 实读，全部命中）**

| 引用 | 实读结果 |
|------|----------|
| `src/AI/neural_network/core/intraop_scheduler.cpp:737` | `const int inflight_div = (inflight_frames_raw > 1) ? ...` ✓ |
| `src/AI/neural_network/core/intraop_scheduler.cpp:745` | `budget /= inflight_div;  // 再按在途帧数分摊` ✓ |
| `src/AI/neural_network/core/intraop_scheduler.cpp:525-538` | `intraop_reject_name` 函数完整区间 ✓ |
| `src/AI/neural_network/core/intraop_scheduler.cpp:75` | `constexpr double kMinSpeedup = 1.25;` ✓ |
| `src/AI/neural_network/core/intraop_scheduler.cpp:192` | `sample_window speedup[kKindCount]`（单窗、无在途分档）✓ |
| `examples/yolov8_demo/run_yolov8.cpp:1266` | 注释仍写 `intraop_scheduler.cpp:515-529`（条目 1 的第 9 处锚点，未修）✓ |
| `src/AI/neural_network/runtime/dag_builder.cpp:103-116` | `intraop_subtasks_for_operator` 声明表 ✓ |
| `tests/ai/neural_network/bench_inference_v1v2.cpp:1825` / `:1831` | `tp_ratio >= 2.5` / `lat_ratio <= 1.0` ✓ |
| `tests/ai/neural_network/test_parallel_inference.cpp:1079` | `t9_v1_v2_outputs_memcmp_identical` ✓ |
| `tests/ai/neural_network/test_async_parallel.cpp:944` / `:1016-1017` / `:1081` | T11 / T12（宏跨两行）/ T13 ✓ |
| `include/AI/neural_network/core/intraop_scheduler.h:360` / `:345` | `min_speedup` 字段 / 「复合算子（c2f/sppf）内部的 conv 仍走本模块的同步执行器」注释 ✓ |

> ⚠ 本表是**抽样**，不等于条目 1 的 B 项全量回核脚本（规模/OK/MISMATCH/NOTFOUND 计数）；后者未做，见条目 1。
