# V3 规划训练管线 vs 现有训练管线 —— 相关性 / 重叠性检测

> 性质：只读检测（2026-11-29）。不改代码、不构建、不跑用例；结论来自源码与开发手册。
> 输入基线（用户口径，未在本机复现）：Python CUDA12 ≈ **4 s/轮**（8 批、90 张）；本库 DX12 ≈ **4.5 s/批**（10 批）。

## 1. 结论（先看）

1. **代码共享面 = 数值内核层，仅此**。v3 train 计划里的算子实例就是 v1 的 `Operator` 类（`compile.cpp:623` 经 `OperatorRegistry::create`），反向调 `op->backward`/`backward_multi`，参数梯度交给 v1 `training::Optimizer`（只读复用）。编排层（数据 → 图/计划 → 前向驱动 → 损失 → 反向序 → 检查点 → 评估 → 导出）**零共享**，是两套平行实现。
2. **执行路径不重叠**：v3 执行器不承载训练 —— `run::Session` 对 train 变体显式拒绝（`executor.cpp:407`，`V3R1006`），训练由 `TrainRunner` 自建 `std::thread` 节点级派发（上限 4，`train_runner.cpp:223/250`）。执行器性能专项的成果（Session 并行、profile 层、去同步/命令批）不会落到训练；训练的 DX12 调优也不会进入 v3。
3. **语义不可互换**：现有一侧有 CIoU + 分配器（TAA）+ batch 分母协议 + LR 调度 + 混合精度 + 评估/指标/导出 + GPU 反向编排；v3 一侧是 BCE / DFL / smooth-L1 + 无分配器 + 自定义检查点 + 仅 CPU + 合成图 PoC。两边不是"同一个训练器的两种实现"。
4. 用户口径的 ≈10× 差距（§7）目前**没有逐段归因**；检测结论是：归因点必然落在 v1 训练编排层，而该层与 v3 无共享 —— 所以"训练器优化"要么只做 v1（收益不进 v3），要么就是 v3 训练的生产化新立项，不是执行器专项的延伸。

## 2. 现有训练管线：两条并存的栈

| 栈 | 入口 | 图 / 算子 | 损失·优化 | GPU 训练 |
|---|---|---|---|---|
| **B（主）** `AI/neural_network` | `DAGTrainer::build/run`（`training/dag_trainer.cpp` 3582 行；手册 `training/dag_trainer.md:19`） | `NetworkConfig` → `DAGBuilder` → DAG；注册表 `Operator` | `Yolov8Loss`（CIoU+BCE+DFL）+ Assigner；`Optimizer` + `LRScheduler` + `GradScaler` | 有（三段式 Prologue/Compute/Epilogue；反向 3 路） |
| **A** `AI/network` | `full_trainer::train_loop`（`src/ai_network/api/full_trainer.cpp:397`） | 自有 `yolov8_network` / layers（`include/AI/network/Compatible/yolov8/yolov8_network.h` 303 KB） | 自有 loss/optimizer/scheduler | 有（compatible_gpu_backend） |

两栈互不共享 Tensor/算子/优化器（A 用 `include/AI/network/core/tensor.h`，B 用 `include/AI/neural_network/core/tensor.h`）。A 仍参与顶层构建（`CMakeLists.txt:159`），调用方为 `examples/ai_cli/tools/train_models.cpp` 与旧 `tests/ai/*`。

> **口径已确认（2026-11-29 用户澄清）**：4.5 s/批来自 **B 栈** `examples/yolov8_demo/train_yolov8.cpp`（DAGTrainer），batch=10、640×640、fp16 autocast、流式（按需）加载，测量含全部开销。A 栈与本检测无直接关系，仅作为"仓内第三条训练实现"登记。

## 3. v3 规划训练管线（T7 现状）

- **编译变体**：同一 IR 先按 infer 编出前向计划，再 `compile_train` 追加损失节点 / 反向序 / 梯度槽 / 优化器绑定（`v3/train.md:41-51`）。
- **执行**：`TrainRunner::step` = plan 顺序或节点并行前向 → `v3::loss` → 按 `backward_order` 调 `op->backward` → `optimizer->step`（`train_runner.cpp` 588 行）。
- **共享**：算子实例、v1 `training::Optimizer`（`train_runner.h:18/116`）、`Parameter::grad`、值梯度槽走 plan 内存。
- **边界**：CPU only（`train_runner.cpp` 零 GPU 引用）；无 LR 调度 / 混合精度 / 评估 / 指标 / 导出；检查点 `v3-train-ckpt/1` 自定义格式且拒绝有状态优化器续训；真实数据训练未接入（`train.md:334-343`、`v3/data.md:112`）。

## 4. 阶段对照与重叠判定

| 阶段 | 现有 B（DAGTrainer） | v3（T7） | 判定 |
|---|---|---|---|
| 数据 / 批 | `DetectDataset` + `DataLoader` + letterbox（`data/*`） | `v3/data` 独立实现（schema/dataset/geometry/synthetic/target_adapter），无 DataLoader | 平行，零共享 |
| 配置 / 前端 | `NetworkConfig`（JSON/YAML） | IR（JSON/ONNX）→ ExecPlan | 平行 |
| 图 / 编译 | `DAGBuilder` + 融合 pass | compile 8 段 pass + 内存计划 + plan_hash | 平行 |
| 前向驱动 | runtime 调度器 / DAG + GPU 三段式 + intraop 切块 | plan 节点序，或节点级 `std::thread`（≤4） | 平行；仅算子内 intraop 共用 |
| 损失 | `LossRegistry` → `Yolov8Loss`：CIoU+BCE+DFL、Assigner(TAA)、`denom_scope=batch` | `v3::loss`：BCE cls、DFL softmax CE、box=DFL 期望上的 smooth-L1、kpt 类条件 pose/vis；无 assigner | 平行，**语义不等价** |
| 反向 | 手写逆序 + 3 条 GPU 路径 + CPU 回退 + merge/sync | `plan.backward_order` 循环 + grad 槽（arena / 动态） | 平行 |
| 优化器 | `training::Optimizer` | 同一个类（只读复用） | **共享** |
| LR / 精度 | `LRScheduler` + `GradScaler`(fp16) | 无 | 仅 B |
| 评估 / 指标 | val/test、混淆矩阵/PR/F1、可视化 | 无（T8 指标层未做） | 仅 B |
| 导出 | ONNX/JSON，best/final | 无 | 仅 B |
| 检查点 | `CheckpointIO`（JSON/YAML/ONNX） | `v3-train-ckpt/1`（uint32 位模式十六进制） | 平行，**互不兼容** |
| GPU 训练 | 有（3 路反向编排） | 无（CPU PoC） | 仅 B |
| 执行器 | 不经 v3 Session | Session 拒绝 train（`V3R1006`） | **无交集** |
| 用例 | `test_dag_trainer` / `test_gpu_training_e2e` / `test_yolov8_e2e` | `test_train_plan`（合成，5 例） | 不同源 |

## 5. 真实重叠面（共享代码）

- **算子类与算子内并行**：`src/AI/neural_network/operators/*` 的 forward/backward，以及算子内部的 `run_intraop_decided` 切块 —— v3 train 的 `op->forward/backward`、v1 训练、v3 推理共用同一份代码。
- **数值内核**：`core/gemm`、`aligned_allocator`、`fp16`。
- **GpuOperator 接口**：v3 gpu_executor 亦 `dynamic_cast` 到 `gpu_ns::GpuOperator`（`gpu_executor.cpp:389/423`），与 v1 训练同一批 GPU 内核（但只用于推理）。
- **训练基建**：`training::Optimizer`（151 行）+ `Parameter::grad` 契约。
- **已有实证**：执行器专项 T4（`conv_col_slice` 十六列对齐）改的就是共享算子 ⇒ 训练侧 conv 前向/反向同时受益。这是"内核层重叠"可被利用的直接证据。

量级对比：v3 训练新增 **1,222 行**（`train_plan.cpp` 299 + `train_runner.cpp` 588 + `loss.cpp` 335），B 侧训练编排 **3,582 行**（dag_trainer）+ 1,320 行（CQGLW-TAA 分配器）+ 其余组件。≈ v3 用 15% 的代码量覆盖"链路"，放弃的是"生产语义"。

## 6. 语义差异（会咬人的清单）

1. **loss 口径不同**：box 用 DFL 期望上的 smooth-L1 替代 CIoU（`train.md:95-97` 自标"已知差异"）；无分配器 ⇒ 正样本选择与 v8 不同；归一化 `max(1,positives)` vs `denom_scope=batch` 两遍协议。
2. **detect_head block_order**：loss 固定按 cls_first 切片，`HeadSpec` 无该字段 ⇒ 接 `reg_first` 模型会静默错位（`train.md:121-132`）。
3. **det/kpt 必须分任务**（`V3TR1004`）；v1 `Yolov8Loss` 无此限制。
4. **检查点不互通**：v3 格式只覆盖参数 + 步数，拒绝有状态优化器续训（`V3TR1008`）。
5. **Session 拒训**：训练无法复用执行器的块内核 / 帧交付 / stats。
6. **数据不互通**：v3 目标 `[nc × 3*maxK]` 类条件口径，v1 是 det 目标；中间必须过 `target_adapter`（`v3/data.md:92-112`）。
7. **线程模型不同**：v3 train 自建 `std::thread`（≤4），不碰 runtime 池；v1 用池 + intraop + DAG 调度。

## 7. 性能基线与归因（用户口径，未本机复现）

**配置（已确认）**：`train_yolov8` + DAGTrainer，batch=10，640×640，fp16 autocast，流式（按需）加载，测量含全部开销。

| 侧 | 折算 |
|---|---|
| Python CUDA12 | 4 s/轮（8 批、90 张）⇒ 0.5 s/批；≈ 44 ms/图 |
| 本库 DX12 | 4.5 s/批（10 图）⇒ 450 ms/图；90 张一轮 ≈ 40.5 s |

⇒ 每图 ≈ **10×**、每 90 张一轮 ≈ **10×**（已按批大小归一，不再依赖假设）。

**IO 先排除**：10 张 640 的流式加载（解码 + H2D + 批整理）是 10² ms 量级，撑不起 4 s。4.5 s 只能落在前向 / 反向 / 损失（含分配器）/ 批尾同步四段。

**分段台账的时效性（2026-11-29 更正）**：`build/_attr_dx12.txt`（1 图/轮夹具，2026-10-15）早于 **R1–R8 全算子 GPU 常驻反向**（2026-10-18，README / `training/dag_trainer.md §9` 已证生产 `bwd_old_channel → 0`），其 `bwd_cpu_compute 26.1% / bwd_old_channel 13.0%` **不代表当前链路**，撤回作为分布证据；该文件只保留"键口径"价值（键表见 `compute/gpu_path_telemetry.md §4.8 / §8`）。

**现场日志（2026-11-29 运行中）显示的真实污染**：`build/bin/Release/yolov8_demo/log/log_2026-11-29.txt` 只有 `|LOG|`（`|INF|`/`|WAR|`/`|ERR|` 全 0，无任何 `[vram-attr]` 插桩 —— 与用户判断一致），内容为 DX12 逐 dispatch 的 DEBUG：`include/rhi/directx12/dx12_command.h:614` 的 `set_compute_root_constants` 等每个 dispatch 打印 ≈28 行、约 9k 行/s（≈0.5 MB/s，每 20 s 轮转 10–17 MB）。写入走异步队列 + 逐行 flush，但**调用侧仍做 `std::to_string` + 字符串拼接**（`print(MES::_log, "..." + std::to_string(...))`）⇒ 该配置下的任何秒数都含日志开销，4.5 s/批 必须先做"开日志 vs 关日志"的 A/B 才能归因。

**定死 4.5 s 的两条路（都不改代码）**：① 制造一次 `[vram-attr]` 口径的退出打印（telemetry 键现成）；② 关掉 LOG 级日志后复测（`MES::set_log_enable` 存在，demo 未调用、无 env 开关）。v3 profile 层只覆盖 Session / GPU 执行器，**不覆盖任何训练路径**。

**相关性结论**：上表主导段全部在 `training/dag_trainer.cpp`（及 `cqglw_taa_assigner.cpp`），v3 没有对应实现（v3 train 连 GPU 路径都没有）。⇒ 这些耗时与 v3 的共享面 **为零**，共享的只有算子内核与 `Optimizer`。

**交叉观察（假设级）**：DX12 训练每图 450 ms 与 v3 推理 demo 单帧 0.42 s 同量级 ⇒ 两边可能都被"逐节点 submit/wait + 批尾 fence"主导（v3 profile 已证 99.6% 帧时在逐节点 wall 上，`gpu_backend.md:400`）。若成立，"训练器的病"与"执行器的病"同构，但**代码不在一处**，修法不能互借。

## 8. 对"训练器优化"立项的含义

三种口径，重叠结论不同：

| 口径 | 与 v3 重叠 | 结论 |
|---|---|---|
| **A. 优化现有 DAGTrainer 吞吐**（DX12 4.5 s/批） | 仅算子内核 + Optimizer | 收益不进 v3；需独立立项，先做逐段归因 |
| **B. 把训练迁到 v3 / 生产化 TrainRunner** | 需补齐 v1-only 的全部语义 | 不是"优化"，是 T10.5 级新立项（GPU 训练、Session 接 train、loss parity、数据/评估/导出/检查点） |
| **C. 只做共享内核**（conv/gemm/BN/DFL 反向、optimizer） | 完全重叠 | 两边同受益，但属执行器/算子专项（阶段 2/3：隐式 GEMM、内存池化），不叫训练器优化 |

建议顺序：先对现有 B 栈做逐段归因（复用 telemetry，只读），拿到 4.5 s/批的 top 段；再在 A / B 之间裁定。裁定前不要动 v3 `TrainRunner` 的语义（`train.md §10` 的边界是有意设计）。

## 9. 待确认

1. 轮内 10 批是否等于一轮（90 张数据集的轮长）——只影响"每轮"换算，不影响每图 ≈ 10×。
2. 是否方便贴一轮的 `[vram-attr]` / `[t5r0-attr]` 行（可直接锁定 4.5 s 的段分布，零代码）。
3. "训练器优化"的目标：吞吐（s/批）还是收敛质量/精度？后者与 v3 loss 的差异直接冲突。

## 10. 证据索引

- `docs/开发手册/ai/neural_network/v3/train.md:25-35, 41-51, 190-245, 267-277, 334-343`
- `include/AI/neural_network/v3/train/train_runner.h:9-18`；`train_plan.h:37-45`
- `src/AI/neural_network/v3/train/train_runner.cpp:223, 250`（节点并行，上限 4）
- `src/AI/neural_network/v3/run/executor.cpp:407`（`V3R1006`）
- `src/AI/neural_network/v3/compile/compile.cpp:623`（`OperatorRegistry::create`）
- `src/AI/neural_network/v3/run/gpu_executor.cpp:389, 423`（`GpuOperator`）
- `src/AI/neural_network/CMakeLists.txt`（`v3_train` 的 `DEPENDS ai_neural_network`）
- `src/AI/neural_network/training/dag_trainer.cpp`（3,582 行）；`training/dag_trainer.md:19, 220-243`
- `src/AI/neural_network/v3/loss/loss.cpp`（无 CIoU / assigner）
- `docs/开发手册/ai/neural_network/v3/data.md:92-112`；`v3/gpu_backend.md:400-403`
