# v3/train

> 模块文件：include/AI/neural_network/v3/train/{train_plan.h,train_runner.h}、include/AI/neural_network/v3/loss/loss.h；实现 src/AI/neural_network/v3/{train/train_plan.cpp,train/train_runner.cpp,loss/loss.cpp}
> 职责：T7 —— 同一 IR 派生 **train 变体 ExecPlan**（损失节点 + 反向序 + 梯度缓冲 + 优化器绑定），并按其执行前向/损失/反向；多输出损失编排（det cls/box/dfl + kpt 类条件）与类条件 mask。
> 交叉链接：[exec_plan.md](./exec_plan.md)、[compile.md](./compile.md)、[multitask.md](./multitask.md)、[postprocess.md](./postprocess.md)、[ir.md](./ir.md)、[../README.md](../README.md)
> 命名空间：`AI::neural_network::v3::train` / `AI::neural_network::v3::loss`
> 构建目标：`mylib_ai_neural_network_v3_train`（src/AI/neural_network/CMakeLists.txt:259，末尾纯追加）
> 用例目标：`test_train_plan`（tests/ai/neural_network/CMakeLists.txt:2645）

## 目录

- [1. 模块定位](#1-模块定位)
- [2. train|infer 变体](#2-traininfer-变体)
- [3. 损失编排与张量布局](#3-损失编排与张量布局)
- [4. 类条件 mask 语义](#4-类条件-mask-语义)
- [5. plan 驱动反向与训练执行](#5-plan-驱动反向与训练执行)
- [6. CPU 收敛口径（只验链路与可复现）](#6-cpu-收敛口径只验链路与可复现)
- [7. 检查点与断点续训](#7-检查点与断点续训)
- [8. 错误码](#8-错误码)
- [9. 测试与取证](#9-测试与取证)
- [10. 范围与边界](#10-范围与边界)

## 1. 模块定位

T7 是「训练侧」在 v3 的落地：**不新造图、不新造执行器**，而是让训练成为同一 IR 的另一个
编译变体，并让反向序由计划本身给出。三块职责：

| 能力 | 归属 | 说明 |
|---|---|---|
| train 变体派生 | `v3::train::compile_train` | 编译期 pass：先按 infer 编出前向计划，再追加损失节点/反向序/梯度槽/优化器绑定 |
| 损失编排 | `v3::loss::compute_loss` | det 的 cls/box/dfl + kpt 的类条件 pose/vis，加权求和为标量 + `dPerOutput` 分路梯度 |
| 训练执行 | `v3::train::TrainRunner` | 按 plan 前向（顺序/节点并行两驱动）→ 损失 → 按 `backward_order` 反向 → 优化器 step |

红线（沿用方案 §1）：执行期不做图变换；`compile` 的 infer 行为一字未改（既有
`test_plan_repro` / `test_compile_passes` 断言不变）；不引用 v1 图构建器与算子内调度器。

## 2. train|infer 变体

### 2.1 派生方式（编译期 pass，不是运行期分支）

`compile_train`（src/AI/neural_network/v3/train/train_plan.cpp:64）步骤固定：

1. 以 `CompileOptions{variant=infer}` 调 `compile::compile`，得到**推理计划**——train 计划的
   前向节点/端口/参数/权重重排逐字复用该结果（C11「同一 IR 派生两份 plan」）；
2. 遍历 `IR.tasks` 中 `loss` 非空者，用 task 的 head spec 派生 `loss::LossSpec`
   （nc / reg_max / class_kpt_offset / class_kpt_channels / 权重）；
3. 在 `plan.nodes` 末尾追加损失节点（`loss/<task>`），并追加标量 loss value；
4. 由 plan 的依赖图生成**反向序**：对损失输入求上游闭包，按前向节点序逆序输出；
5. 追加**梯度缓冲**：为贡献子图内每个 value 追加 `grad/<value>` 内存槽（来自内存计划；
   `TrainRunner` 执行期直接用这些槽作为值梯度缓冲，见 §5.1）；
6. 绑定优化器/调度器参数（`TrainBinding`）。

`TrainPlan`（include/AI/neural_network/v3/train/train_plan.h:74）承载：`plan`（ExecPlan）、
`losses`、`forward_node_count`、`grad_buffers`、`binding`；`plan_hash()` 即 `plan.plan_hash()`。

### 2.2 plan_hash 可区分（C11 断言口径）

`variant` 与 `backward_order` 本来就在 `ExecPlan::canonical_json()` 里（exec_plan.cpp），
损失节点与梯度槽又进 nodes/memory ⇒ train 计划 hash 与 infer 计划必然不同。用例实测：

```
infer_hash=086f8106fbc8758e  train_hash=910f0b95040c752a   (test_train_plan two_plans_and_ir_no_mode)
```

### 2.3 IR 无模式字段（不是人工检查）

C11 的判据是**断言**：`dump_json(ir)` 全文不得出现 `"mode"` / `"fusion"` /
`"operator_fusion"` / `"variant"` / `"train"` / `"infer"` 任一 JSON 键。用例对合成 IR
（序列化 2639 字节）逐项断言无命中；`variant` 只出现在 plan 侧（infer 计划
`"variant":"infer"`、train 计划 `"variant":"train"`）。

### 2.4 前向节点复用（可断言）

`forward_node_count == infer_plan.nodes.size()`，且 train 计划前向段与推理计划逐节点
同名 / 同 op_key / 同输入端口 / 同输出端口 / 同 `weight_axis_perm`（用例逐项断言）。

## 3. 损失编排与张量布局

### 3.1 每任务损失

「每任务一个损失节点」：det 任务 → `cls/box/dfl` 三项；kpt 任务 → 类条件关键点 `pose` 项
+ `vis` 存在性项。分项（未加权）与加权分项分别记录，`total = Σ wᵢ·partᵢ`。

| 分项 | 定义 | 梯度 |
|---|---|---|
| `det.cls` | BCE-with-logits，**全部 anchor** 参与（负样本目标全 0） | `σ(z) − t` |
| `det.dfl` | 每正样本每边 `reg_max` 个 bin 的 softmax 交叉熵（软标签） | `p_b − q_b` |
| `det.box` | DFL 期望值 `e = Σ p_b·b` 与目标距离的平滑 L1（beta=1） | 经 softmax 雅可比 `p_b(b−e)` |
| `kpt.pose` | 类条件 gather 后逐点 (x,y) 平滑 L1，按 `vis∈{0,1}` 加权 | `vis·∂smooth_l1` |
| `kpt.vis` | `vis_logit` 与 0/1 的 BCE（存在性项） | `σ(v) − vis` |

det 三项按 `max(1, positives)` 归一并同时归一其梯度（与 v8「按正样本数归一」同口径）；
kpt 两项按关键点实例数归一。

> **box 项的替代说明**：Python 侧量产口径是 CIoU。本轮 CPU 合成链路用「DFL 期望值上的
> 平滑 L1」作为可微分替代，保证链路可收敛、可复现；CIoU 属精度调优（方案 §3「不宣称
> 精度」），不在 T7 范围。此处是**已知差异**，不写成等价。

### 3.2 张量布局（T7 合成链路口径）

| 张量 | 布局 |
|---|---|
| det 预测 | `[A, nc + 4*reg_max]`（前 nc 通道 = cls logits；余下每边 `reg_max` 个 DFL logits） |
| kpt 预测 | `[A, kpt_channels]`，按 `class_kpt_offset[c]` gather，每点 `(x, y, vis_logit)` |
| det 目标 | `obj[A]` / `cls[A*nc]` one-hot / `dist[A*4]` (l,t,r,b) / `dfl[A*4*reg_max]` 软标签 |
| kpt 目标 | `cls[A]` / `has[A]` / `xy[A*2*max_k]` / `vis[A*max_k] ∈ {0,1}` |

`DetTarget`（include/AI/neural_network/v3/loss/loss.h:50）与 `KptTarget`
（include/AI/neural_network/v3/loss/loss.h:61）只做内存载体，**不进 IR**（标签不是图值；
IR 只承载结构）。`compute_loss`（include/AI/neural_network/v3/loss/loss.h:110）返回
`d_outputs`：输出 value 名 → 与预测等长的梯度（分路回写）。

> **det 输出宽度口径（T7 合成链路的 68 通道，T11 集成必须复核）**：本轮的 det 预测是
> `HeadSpec` 的 **raw cls_first** 宽度 `cls_channels(=nc=4) + reg_channels(=4*reg_max=64) = 68`
> （`detect_head` 原始输出：前 nc 通道 cls、后 64 通道 DFL）。这与 T5
> `HeadLayout::det_channels` 的 `4 + nc = 8` **不是同一口径**（后者是 decoded/单输出
> 拼接视图）。**当前 loss 未读取 `detect_head` 的 `block_order`**（按 cls_first 固定切片）；
> T11 接真实 `detect_head` 时必须复核 `block_order` 与 loss 的 cls/DFL 切片是否一致，并补
> 「raw 68 布局 vs `HeadLayout` 派生」的对照断言。登记为 T11 移交项（方案 §7 同步登记）。

> **T12 核对结论（2026-11-18，逐行比对实现，不改代码）**：
> ①「det 68 = cls(4) + reg(64)」**成立** —— `LossSpec::det_channels()` 即 `nc + 4*reg_max`
> （include/AI/neural_network/v3/loss/loss.h:85），T7 合成链路 nc=4 / reg_max=16 ⇒ 68，
> 与 `dense(8→68)` 分支宽度一致（tests/ai/neural_network/v3/test_train_plan.cpp:14）。
> ②「按 cls_first 固定切片」**成立** —— cls 取 `a*dc + k`（k∈[0,nc)）、DFL 取
> `a*dc + nc + s*reg_max`（src/AI/neural_network/v3/loss/loss.cpp:223-259），即
> `[cls(nc) | reg(4*reg_max)]`，与 include/AI/neural_network/v3/loss/loss.h:15 的声明口径一致。
> ③「不读 `block_order`」**成立，且是比原文更强的结论**：include/AI/neural_network/v3/ir/multitask.h:38 的 `HeadSpec` 里根本没有 `block_order` 字段，loss 路径
> 拿不到该值；而 `detect_head` **算子**确实支持两种顺序
> （`block_order_ ∈ {cls_first, reg_first}`，src/AI/neural_network/operators/detect_head_operator.cpp:270-272、:527、:684），IR 的 `detect_head` 参数 schema 也登记了 `block_order` 键（src/AI/neural_network/v3/compile/lower.cpp:206）。⇒ **若某个 plan 给 `detect_head` 声明
> `block_order="reg_first"`，current loss 会把 reg 当 cls 读、结果静默错位**（本轮合成用例
> 全部是缺省 cls_first，故未暴露）。这是 T11 接真实检测头时的必核项，也是 §8 的移交项。

### 3.3 表驱动（改配置零代码）

权重与类别布局全部来自配置/head spec，代码里**没有类别索引或草种数常量**：

- 全局配置 `TrainOptions.loss_params` 键：`loss_cls` / `loss_box` / `loss_dfl` /
  `loss_pose` / `loss_vis`（double，可写整数）；
- 任务级覆盖：task.head_spec 里以 `loss_` 开头的键按任务覆盖；
- 布局键 `nc` / `reg_max` / `max_k` / `class_kpt_offset` / `class_kpt_channels` 由
  `derive_head_layout` 派生后写入同一张表。

缺省权重 = Python 侧 ultralytics 口径：`cls 0.5 / box 7.5 / dfl 1.5 / pose 12.0 /
vis 1.0`（`LossWeights`，include/AI/neural_network/v3/loss/loss.h:41）。改配置只改权重时
`plan_hash` 也随之变化（用例实测 `910f0b95040c752a → 372145a650365ae8`）。

### 3.4 数据层 target 适配器（T9 前置，已实现）

数据层按全局 slot 产出目标（真 schema `[4,9]`），T7 按类内点序号 j 消费；两者之间必须过
`data::build_class_targets`（include/AI/neural_network/v3/data/target_adapter.h）：
把本类 slot 的三元组**压缩到 j=0**，行宽 = `HeadLayout::loss_mask_shape[1] = 3*maxK`
⇒ 真 schema `[4,3]`、T7 夹具（K_s=3）`[4,9]`。规则是单一公式 `j = slot - class_slot_base[c]`，
**没有 K=1/K>1 分支**；作物整行 0、非本类 slot 忽略（跨类不互通，与 V3D3003 双防线）、
实例 vis=0 整行 0。用例 `test_target_adapter` **6/6 PASSED**（真实点真值、跨类/不压缩两条反证、
K_s=3 下与既有 [4,9] 口径 **xy/mask/T7 mask 差异均为 0**）。未做：真实训练接入、T9 parity 框架。

## 4. 类条件 mask 语义

### 4.1 结构 + mask 双口径

- **结构口径**：作物物种（`crop=true`）与 `keypoints==0` 的物种在 head 布局中**没有关键点
  通道**（`class_kpt_channels[c] == 0`、`class_kpt_offset[c] == -1`）。不是运行时过滤。
- **mask 口径**：`LossSpec::kpt_class_mask()`（include/AI/neural_network/v3/loss/loss.h:90）
  返回 `[nc × 3*max_k]`，类 c 的第 j 点三元组参与为 1、否则 0；作物类整行为 0。
- **形状同源**：`LossSpec::kpt_mask_shape()` 返回 `{nc, 3*max_k}`，与 T5
  `HeadLayout::loss_mask_shape` **同形同值**（用例断言两者相等，nc=4 / maxK=3 ⇒ `[4,9]`）。

### 4.2 梯度恒为 0 的三类实例（数值断言，不是口头声明）

在 nc=4 真 schema（0 asparagus 作物 / 1,2,3 grass_a/b/c 各 1 个 slot、KPT_SHAPE=(3,3)、
vis 只用 0/1）下，用例 `class_conditional_mask_zero_grad`
（tests/ai/neural_network/v3/test_train_plan.cpp:581）逐通道断言：

| 实例 | 条件 | 关键点梯度 |
|---|---|---|
| anchor0 = grass_a（class 1） | 本 slot 0..8 | 非零（实测 7 个非零通道） |
| anchor0 的非本类 slot（9..26） | 类条件 gather 之外 | **全 0 精确断言** |
| anchor1 = asparagus（class 0） | 作物 + 带 has=1 标注 | **全 27 通道 0** |
| anchor3 = grass_b（class 2） | `has=0`（无关键点标注） | **全 27 通道 0** |
| anchor0 第 3 点 | `vis=0` | `x,y` 梯度 0，`vis_logit` 梯度非 0（存在性项） |

实现上「梯度为 0」不是靠跳过循环的口头声明：`d_outputs` 初始化为全零，未命中 mask 的
通道从不被写入，反向也只按 `backward_order` 传播已有梯度的节点。

## 5. plan 驱动反向与训练执行

### 5.1 反向序来自 plan

`plan.backward_order` 由 `compile_train` 从依赖图生成（贡献子图逆序），`TrainRunner::step`
（src/AI/neural_network/v3/train/train_runner.cpp:318）**只按该序循环**：

```
dPerOutput → 梯度槽 → for node in plan.backward_order:
    grad_out = 该节点输出的累积梯度（空则跳过）
    gin = op->backward(grad_out) / op->backward_multi(grad_out)
    按节点端口序把 gin 累加回输入 value 的梯度
→ optimizer->step()
```

不是手写逆序循环：换成任何节点集合/拓扑，只要 plan 变、序就变，执行器代码不动。

**梯度缓冲的执行期来源（M1 修复后）**：反向不使用 step 内临时分配的 `vgrad`，而是直接
使用 `plan.memory` 的 `grad/<value>` 槽——静态轴槽按 `MemorySlot::size_bytes` 在构造期
分配进单块 arena（指针落在计划声明的槽区间内），动态轴槽（`size_bytes==0`）首次写入时
按需分配（T2「动态轴执行期分配」同口径）。用例在执行期断言「槽号/字节以 plan.memory 为
权威、缓冲指针在槽区间内、执行后槽内容 == 对外记录的值梯度（逐字节）」
（`test_train_plan` 用例 `loss_orchestration_and_mask_shape` 的 M1 段）。

> **参数梯度不进 plan**：`plan.memory` 的 `grad/<value>` 槽承载的是**值梯度**；权重/偏置
> 的参数梯度由算子自己的 `Parameter::grad` 承载并交给 v1 `training::Optimizer`（只读复用，
> 未改 v1 训练基建）。这样 `train_runner.h` 的注释与实现一致：来自内存计划的是值梯度槽。

### 5.2 两种前向驱动与梯度位级一致

| 驱动 | 语义 | 用途 |
|---|---|---|
| `sequential` | 单线程按 `plan.nodes[0, forward)` 顺序执行（与 `run::Interpreter` 同语义） | 解释器口径训练 |
| `parallel` | 按 plan 依赖构建就绪集，**整节点 forward** 派发到线程（不切分块） | 执行器口径训练 |

整节点 forward 派发 ⇒ 每个节点的数值结果与顺序路径逐位相同；反向驱动是同一份代码 ⇒
梯度逐字节一致。用例 `backward_grad_parity_bitwise`
（tests/ai/neural_network/v3/test_train_plan.cpp:637）实测：

```
forward bit-diff=0   param_grad bit-diff=0   value_grad bit-diff=0   params=6
```

> **执行器口径的边界（必须写清）**：`v3::run::Session` 对 `train` 变体显式拒绝
> （executor 的 `V3R1006`，设计如此：执行器只跑推理计划）。因此「执行器训练」在本轮的含义是
> **执行器派发语义的前向**（整节点、依赖就绪集、可并行的分支并行），而非把训练塞进
> `run::Session`。执行器前向与顺序前向的位级一致由 T4 质量门另行取证；本用例在同一计划上
> 直接断言两条训练路径的梯度逐字节相同（差异计数 0）。

> **门槛改写（用户 2026-11-15 裁定，按 T4 先例）**：方案 §6 T7 质量门原文「反向由 plan 驱动：
> 解释器训练与执行器训练各跑一遍，梯度位级一致」按下列口径成立 ——
> 1. **反向驱动唯一**：反向序由同一份 `train` plan 的依赖图生成，两条路径共用同一反向代码；
> 2. **两种前向驱动**：`sequential`（与 `run::Interpreter` 同语义）与 `parallel`（执行器派发语义：
>    依赖就绪集 + 整节点 forward + 可并行分支并行），二者 `forward / param_grad / value_grad`
>    必须**逐字节**一致（差异计数 0，不得用 eps 容差）；
> 3. **原字面表述作废**：原文的「执行器训练」容易被读成「训练经 `run::Session` 执行」，本轮明确
>    不是。把 `train` 变体真正接入 `run::Session`（暴露激活/训练期交付/帧槽语义）**不属于 T7**，
>    登记为后续独立任务，不得据此把 T7 判未达成。
>
> 该改写同时记入方案 §7 台账（2026-11-15 T7 条），后续任务若要做「Session 内训练」须先改这条口径。

## 6. CPU 收敛口径（只验链路与可复现）

用例 `cpu_convergence_repro_and_resume`（tests/ai/neural_network/v3/test_train_plan.cpp:713）
在合成小图上验证**链路**：

- 图：`x{4,4} → dense(4→8) → silu → {dense(8→68)=v_det, dense(8→27)=v_kpt}`；
  A=4 anchors、nc=4、reg_max=16、kpt_channels=27（真 schema 的通道口径）；
- 目标：3 个正样本（grass_a / asparagus 作物 / grass_b 无标注）+ 1 个负样本；
- 优化器：`sgd`，`lr=0.01`，`momentum=0`，全批确定性；
- 300 步：`loss[0]=204.944 → loss[149]=17.3397 → loss[299]=14.9515`，**逐步严格非增**
  （容差 0：`l1[i] > l1[i-1]` 即判失败，不允许用 1e-12 之类数值噪声容差掩盖回升）；
- 复现：同 IR 同配置再跑一遍，loss 序列**逐位相同**（差异 0）；
- 断点续训：12 步存 → 新计划回载 → **再跑 288 步（合计 300 步）**，loss 序列与不间断
  300 步逐位相同（差异 0）⇒ 参数轨迹相同 ⇒ 回载计划的权重就是 300 步权重；
- 权重回载推理：把上述 **300 步**权重搬进推理计划，解释器输出最大绝对差 0.491579
  （≠ 0 ⇒ 链路闭环）。

> **口径声明**：以上只证明「损失可下降、链路闭合、同种子可复现」，**不宣称精度**、
> 不宣称能在真实数据上收敛到可用模型；合成数据分布与田间数据无关（方案 §3/§5）。

## 7. 检查点与断点续训

`save_checkpoint`（src/AI/neural_network/v3/train/train_runner.cpp:498）落盘格式
`v3-train-ckpt/1`：`plan_hash` + `steps` + `stateful` + 每个参数的 **uint32 位模式十六进制**
（往返位精确）。`load_checkpoint` 校验头部、参数数、`plan_hash` 一致后才写入；参数写入后
`touch()` 置脏。

**无状态约束（本轮明确）**：`TrainBinding.stateful = (optimizer != "sgd" || momentum != 0)`。
有状态优化器（动量 / Adam 矩）**不在检查点内**，`load_checkpoint` 对其返回 `V3TR1008`
而不是假装精确续训。用例以无状态 SGD 验证：12 步 → 存 → 新计划回载 → 再 288 步，
与不间断 300 步的 loss 序列**逐位相同**（差异 0）。

## 8. 错误码

确定性前缀（测试按前缀断言）：

| 前缀 | 含义 |
|---|---|
| `V3TR1001` | train 变体缺少可训练任务（IR 无 `loss` 声明）——src/AI/neural_network/v3/train/train_plan.cpp:175 |
| `V3TR1002` | 任务 head spec 非法 / 缺 `branch_node`——src/AI/neural_network/v3/train/train_plan.cpp:100 |
| `V3TR1003` | 任务输出 value 不在计划中——src/AI/neural_network/v3/train/train_plan.cpp:95 |
| `V3TR1004` | 损失布局非法（nc/reg_max/class_kpt_* 不匹配）；kind 同时含 det+kpt（要求拆任务）——src/AI/neural_network/v3/train/train_plan.cpp:110 |
| `V3TR1005` | 反向序为空（损失输入无生产者）——src/AI/neural_network/v3/train/train_plan.cpp:232 |
| `V3TR1006` | 计划不是 train 变体 / 算子实例少于前向节点 / 无损失节点 / 无可训练参数——src/AI/neural_network/v3/train/train_runner.cpp:63 |
| `V3TR1007` | 前向/损失/反向执行失败（含输入梯度数与端口数不匹配）——src/AI/neural_network/v3/train/train_runner.cpp:196 |
| `V3TR1008` | 检查点格式错误 / plan_hash 不符 / 有状态优化器拒绝续训——src/AI/neural_network/v3/train/train_runner.cpp:523 |
| `V3TR1009` | 输入数或目标形状不符——src/AI/neural_network/v3/train/train_runner.cpp:175 |
| `V3L2001` | 损失布局非法（anchors/nc/reg_max/max_k 与 spec 不符）——src/AI/neural_network/v3/loss/loss.cpp:168 |
| `V3L2002` | 预测/目标尺寸与布局不符——src/AI/neural_network/v3/loss/loss.cpp:174 |

> 锚点口径：以上行号是**错误码首次抛出的消息行**（`src/AI/neural_network/v3/` 下
> `train/train_plan.cpp`、`train/train_runner.cpp`、`loss/loss.cpp`），
> `check_anchors.ps1 -Md v3/train.md` 按「错误码 token ±1 行」核对。
> T11 移交项：接真实 `detect_head` 时必须复核 **loss 未读 `block_order`**（§3.2 的
> 68=4+64 raw cls_first 口径），并补「raw det 宽度 vs `HeadLayout.det_channels`」对照断言。
>
> **T12 核对结论（2026-11-18）**：上述口径与实现一致（复核细节见 §3.2 引用块），并且
> **差异风险比原登记更大**：`detect_head` 算子支持 `reg_first`（src/AI/neural_network/operators/detect_head_operator.cpp:270），
> 而 `HeadSpec`/loss 完全没有读取该键的入口 ⇒ 一旦接入声明 `reg_first` 的真实检测头，
> loss 会静默错位（本轮无此配置，故所有用例仍绿）。**结论：需求侧若出现 `reg_first`，
> 必须先扩 `HeadSpec`/`LossSpec` 或在前端确定性拒绝，不可直接接读。**

## 9. 测试与取证

`test_train_plan`（单个可执行文件覆盖全部门，5 个用例）：

| 用例 | 覆盖 |
|---|---|
| `two_plans_and_ir_no_mode`（tests/ai/neural_network/v3/test_train_plan.cpp:319） | 两份 plan hash 可区分 / IR 无模式字段 / 前向节点复用 / 梯度槽 / 反向序生成 |
| `loss_orchestration_and_mask_shape`（:429） | det cls/box/dfl + kpt pose/vis / 加权和 / dPerOutput 形状 / mask 形状与 HeadLayout 同形 / 表驱动改权重 |
| `class_conditional_mask_zero_grad`（:581） | 作物类、无标注实例、非本类 slot 的 kpt 梯度 == 0 |
| `backward_grad_parity_bitwise`（:637） | 顺序 vs 并行前向的梯度逐字节一致（差异计数 0） |
| `cpu_convergence_repro_and_resume`（:713） | loss 单调下降 / 同种子复现 / 断点续训位精确 / 权重回载推理输出改变 |

取证命令（工作区根）：

```
cmake --build build --config Release --target test_train_plan -- /p:BuildProjectReferences=false
build\tests\Release\neural_network\test_train_plan.exe
```

零回归：同轮重链并跑 `test_plan_repro`（4）、`test_compile_passes`（11）、`test_ir_hash`（6）、
`test_ir_model`（5）、`test_ir_registry`、`test_ir_validate`、`test_multitask_head_spec`、
`test_postprocess_decode` 全部通过（infer 计划 hash 行为未改）。

## 10. 范围与边界

- **只做 CPU 链路**：不做量产训练、不做指标（mAP/OKS/PCK 属 T8）、不做 CIoU 精度对齐；
- **不做 v1/v2 路径改动**：`training::Optimizer` 只读复用，不修改；`DAGTrainer` 不动；
- **不做执行器改训练**：`run::Session` 保持只跑 infer 变体（`V3R1006` 是有意拒绝）；
- **不做多值合并损失**：单个预测张量不能同时作 det 与 kpt 项，要求分任务声明
  （`V3TR1004`）；
- **不做分布式/多机**；不做动态 batch>1（本轮 batch 由目标 anchor 数表达）；
- 合成图的分支节点是 dense 替身：真实 detect_head/conv2d 分支几何属 T5 面，故用例显式关闭
  IR 校验，并在用例内**断言校验开启时该 IR 被拒绝**（`bad_head_spec`）——没有绕过生产校验；
- 目标 spec 的字段以用户 Python 侧交付格式为准（T8 对齐），本轮字段是本实现的最小集，
  不宣称已冻结。
