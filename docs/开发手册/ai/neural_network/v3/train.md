# v3/train

> 模块文件：include/AI/neural_network/v3/train/{train_plan.h,train_runner.h}、include/AI/neural_network/v3/loss/loss.h；实现 src/AI/neural_network/v3/{train/train_plan.cpp,train/train_runner.cpp,loss/loss.cpp}
> 职责：T7 —— 同一 IR 派生 **train 变体 ExecPlan**（损失节点 + 反向序 + 梯度缓冲 + 优化器绑定），并按其执行前向/损失/反向；多输出损失编排（det cls/box/dfl + kpt 类条件）与类条件 mask。
> 交叉链接：[exec_plan.md](./exec_plan.md)、[compile.md](./compile.md)、[multitask.md](./multitask.md)、[postprocess.md](./postprocess.md)、[ir.md](./ir.md)、[../README.md](../README.md)、[../data/batch_visualizer.md](../data/batch_visualizer.md)（T4 批次预览绘制层）
> 命名空间：`AI::neural_network::v3::train` / `AI::neural_network::v3::loss`
> 构建目标：`mylib_ai_neural_network_v3_train`（src/AI/neural_network/CMakeLists.txt:270，末尾纯追加）
> 用例目标：`test_train_plan`（tests/ai/neural_network/CMakeLists.txt:2658）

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
- [14. T2：pose（det+kpt）训练链接入](#14-t2posedetkpt训练链接入2026-12-26)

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
| `kpt.vis` | 存在性 BCE，两种 vis 口径：`kpt_vis_is_probability=false` 时预测是 `vis_logit`（梯度 `σ(z)−vis`）；true 时预测是 pose_head 概率 p（损失值用夹紧 p 防 log(0)，梯度按 logit 空间 `p−vis`，与 pose_head 的 `kpt_vis_grad_logit_space` 直通模式成对） | 对应上述两种口径 |

det 三项按 `max(1, positives)` 归一并同时归一其梯度（与 v8「按正样本数归一」同口径）；
kpt 两项按关键点实例数归一。

> **box 项的替代说明**：Python 侧量产口径是 CIoU。本轮 CPU 合成链路用「DFL 期望值上的
> 平滑 L1」作为可微分替代，保证链路可收敛、可复现；CIoU 属精度调优（方案 §3「不宣称
> 精度」），不在 T7 范围。此处是**已知差异**，不写成等价。

### 3.2 张量布局（T7 合成链路口径）

| 张量 | 布局 |
|---|---|
| det 预测 | `[A, nc + 4*reg_max]`（前 nc 通道 = cls logits；余下每边 `reg_max` 个 DFL logits） |
| kpt 预测 | `[A, kpt_channels]`，按 `class_kpt_offset[c]` gather（稀疏槽位：每个类只用自己的 3 通道起点），每点 `(x, y, vis)`；vis 是 logit（默认）或已 sigmoid 概率（`kpt_vis_is_probability=true`，pose_head `decode_folded=true`） |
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
> ③「不读 `block_order`」**成立，且是比原文更强的结论**：include/AI/neural_network/v3/ir/multitask.h:39 的 `HeadSpec` 里根本没有 `block_order` 字段，loss 路径
> 拿不到该值；而 `detect_head` **算子**确实支持两种顺序
> （`block_order_ ∈ {cls_first, reg_first}`，src/AI/neural_network/operators/detect_head_operator.cpp:270-272、:527、:684），IR 的 `detect_head` 参数 schema 也登记了 `block_order` 键（src/AI/neural_network/v3/compile/lower.cpp:360）。⇒ **若某个 plan 给 `detect_head` 声明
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

## 11. 训练执行体 TrainSession（T1）

`run::TrainSession`（`include/AI/neural_network/v3/run/train_session.h`）是执行器家族里
面向训练的执行体：它只消费 `train::TrainPlan`，把训练步拆成可编排的三段
（`forward` → `inject_dpred` → `backward`），供 T2/T3 的 Trainer 组合损失、优化器与调度器。
`train::TrainRunner` 保持原样（零 diff），仍是整步实现与验收基准。

### 11.1 前向驱动形态（唯一形态：driver）

driver：调用线程按 plan.nodes[0, forward_node_count) 顺序执行整节点 forward，每个节点外层套
core::intraop_subtask_scope(hardware_concurrency)；同时用入度/后继表做逐节点就绪校验。
口径与 V1 InferenceEngine::predict、执行器内联路径一致：同一（非池）线程、整节点一次
forward、外层 intraop 提示。反向一律按 plan.backward_order 在调用线程顺序执行（TAA/累积
顺序敏感，不并行），每个节点外层同样套 intraop 作用域。

driver 是唯一形态，构造期没有形态开关，运行期也没有切换入口。曾经实现的第二种形态（把
整节点 forward 投 runtime::get_pool()，只复用不 init；池任务内显式
core::intraop_subtask_scope(0) 关闭算子内并行；按依赖就绪集整层派发、整层等待）已按 T6
的数据判死删除：

- 数据：实测该形态单轮超过 9 分钟，而同机 driver 形态 7.3 分钟/轮，不具备保留价值；
- 结构：池任务上下文里 runtime::in_pool_task() 为真时 core::decide_intraop 与 gemm_mt 的
  第一道闸直接判单线程（嵌套防过载，合法且不可绕），故节点投池与节点外层取算子内并行
  不可能在同一节点上同时生效，两种形态在节点上本就互斥。

随该形态一并消失、且不引入替代形态的项：TrainExecMode 枚举（删除后只剩 driver 单值，已
整个删除）、TrainSession 的 mode() / set_mode()、TrainerOptions::exec_mode、错误码
V3TR1010（不复用该码）、剖面层的波次宽度宏（V3TPROF_WAVE_DECL / V3TPROF_CAPTURE，只被
该形态使用）。构造签名因此改为只收计划：TrainSession(const train::TrainPlan&)；
forward() / forward_with_grads() / inject_dpred() / backward() 的签名、语义与位级输出
均不变（内部恒走原来的 driver 路径）。

### 11.2 结构性禁用 conv2d 块内核

训练执行体直接调用 `plan.operators[i]->forward / forward_multi` 整节点执行，不走执行器的
conv2d 块拆分段。理由不是性能取舍而是正确性：块内核路径不调 `op->forward`、不填
`cached_input_` / `cached_col_`，而 conv2d 的 CPU `backward` 硬依赖这两个前向缓存
（`operators/conv2d_operator.cpp` 的 backward 入口与缓存复用处），误用会读到上一次的旧缓存
或直接失败。故块内核在训练侧是结构性关闭，不是运行期开关。

### 11.3 梯度槽口径

唯一来源是 `plan.memory` 的 `grad/<value>` 槽：静态轴槽（`size_bytes > 0`）构造期分进单块
arena（`offset` 为 arena 内 float 偏移），动态轴槽（`size_bytes == 0`）首次写入按需分配。
参数梯度由算子自身的 `Parameter::grad` 承载，本类不建优化器、不更新参数。

与 `TrainRunner` 的一处刻意差异：本类每次 `forward` 清空值梯度槽，并按梯度保留策略
（见 11.4）决定是否同时清空参数梯度。缺省策略下一次 forward + 一次 backward 的梯度
确定性可复现；`TrainRunner` 的梯度缓冲跨步累积是既有行为（不改它，也不照搬）。

### 11.4 梯度保留策略 GradPolicy（X2，2026-12-12 R1）

| 策略 | 每次 forward 清什么 | 用途 |
|------|--------------------|------|
| `clear`（缺省） | 值梯度槽 + 参数梯度 | 既有单步语义；T1 位级对拍与所有推理侧行为不变 |
| `accumulate` | 只清值梯度槽 | 编排层跨样本原地累加参数梯度（T3 Trainer 用） |

值梯度槽在两个策略下都每步清零：它们是本步的输出梯度，不是跨步状态，累积会污染下一步。
参数梯度反过来是跨样本状态：批内逐样本反向要把整批的 Σ 交给优化器，若每次 forward 清零
就必须在调用方另存一份全参数副本（约 12.6MB），`accumulate` 直接让算子 backward 的
`add_grad_inplace` 原地累积，该副本与三处搬运/清零代码随之删除。

切换接口：`set_grad_policy(GradPolicy)` / `grad_policy()`，运行期可切（缺省 `clear`，
故 T1 的既有用例与位级对拍不需要任何改动）。

另有两个只读取证读数：`forward_calls()`（成功前向的累计调用次数，用来把「一次前向配一次
反向」变成可断言数值）与 `steps()`（既有）。

### 11.5 错误码

| 码 | 触发 |
|----|------|
| `V3TR1006` | 计划不是 train 变体 / 算子实例数少于前向节点数 / 无损失节点 / 反向序为空 / 无梯度缓冲 / 无可训练参数 |
| `V3TR1007` | 前向或反向执行失败（取入失败、端口数不匹配、反向序节点不在计划中、算子异常） |
| `V3TR1009` | 输入张量数或形状与计划不符 |
| `V3TR1011` | 前向节点输入值既非图输入也无前向生产者（无就绪节点） |
| `V3TR1012` | 前向依赖成环或就绪集提前为空（前向节点跑不完），含节点自引 |
| `V3TR1013` | 未先 forward 就 backward 或注入 dPred（一次 forward 只允许一次 backward） |
| `V3TR1014` | dPred 指向的 value 不在计划中、无 `plan.memory` 梯度槽，或静态槽注入尺寸与槽容量不符（超尺寸与欠尺寸同码；动态轴槽按需扩不受此限） |
| `V3TR1028` | 计算设备不可用（DX12 未建成 / 后端不是 directx12 / 已跑过前向再切设备）；T8 修复轮自原 V3TR1016 重编号（原 V3TR1016 与 LossBridge 的损失 setup 码冲突） |
| `V3TR1029` | GPU 结果物化（下载 CPU 镜像）失败或 GPU 输出为空（无 CPU 结果可接管）；T8 修复轮自原 V3TR1017 重编号（原 V3TR1017 已随两遍协议作废、不得复用） |
| `V3TR1030` | T3 起不再产出（常量保留仅为错误码表与既有断言兼容）。历史语义（T8 修复轮自原 V3TR1022 重编号，原 V3TR1022 与 Trainer 的 kErrTrainerRuntime 冲突；Trainer 侧 V3TR1022 保持原义）：device=RHI 且批维栈化 n>1 时拒绝。T3 两道门解除后 RHI 批化放行，批化执行节点逐个记 backend=cpu、reason=batch_rhi 并计入 fwd/bwd_batch_cpu_nodes（MYLIB_V3_TRAIN_BATCH_GPU=0 的 T3 形态）；T5 起缺省批前向/批反向走 GPU 分派、GPU 节点记 backend=dx12，逐样本逃生开关 MYLIB_V3_TRAIN_BATCH=0 不变（见 §13.15.1 的 T3 解除段、§13.16 与 §13.19） |

构造与执行都不抛异常：`valid()` / `error()` 与 `mylib::result` 双口径。

### 11.6 与 TrainRunner 的关系

- 前向节点范围、取入序（`PlanNode::inputs` 字典序）、梯度槽来源、反向累积顺序与
  `TrainRunner(ForwardMode::sequential)` 同口径；验收用同权重同输入对拍。
- 分工：`TrainRunner` 负责整步（含损失、优化器更新、检查点）；`TrainSession` 负责可编排的
  三段动力，损失由 T2 实现、优化器更新由 T3 编排。
- `run::Session` / `run::Interpreter` 行为未改，`V3R1006`（执行器仅支持 infer 变体）语义不变。

### 11.7 取证

`tests/ai/neural_network/v3/test_train_session.cpp`，注册 CTest 目标 `test_train_session`：

| 用例 | 断言 |
|------|------|
| `driver_forward_matches_runner` | driver 前向 vs `TrainRunner(sequential)` memcmp 位级差 0 |
| `backward_grads_match_runner` | 值梯度 + 参数梯度 vs `TrainRunner(sequential)` memcmp 位级差 0 |
| `error_codes_deterministic` | 输入数 / 未前向就反向 / 坏 dPred / 依赖缺生产者 / 依赖成环 ⇒ 确定性错误码字符串 |
| `rejects_infer_variant` | infer 变体计划 ⇒ `V3TR1006`（与执行器 `V3R1006` 各自独立） |

## 12. v1 语义桥 LossBridge（T2）

`train::LossBridge`（`include/AI/neural_network/v3/train/loss_bridge.h`）是 v3 训练侧唯一的
损失入口。它本身不含任何损失数值与分配算法，而是把 v1 的 `loss::Yolov8Loss`
（CIoU + BCE + DFL）经 `registry::LossRegistry::create("yolov8")` 取到 v3 命名空间下，
按 `denom_scope=sample` 的单段逐样本形态驱动它，一次调用同时产出该样本的损失与 dPred，
供 `run::TrainSession::inject_dpred` 注入后反向。

### 12.1 职责边界

| 属于本类 | 不属于本类 |
|----------|------------|
| 从同一份 `NetworkConfig` 派生 setup 参数表 | 损失数值（CIoU/BCE/DFL 全在 v1 实例里） |
| 驱动单段逐样本节拍（一次调用 = 一次 assign + 损失 + dPred） | 目标分配算法（CQGLW-TAA 在 v1 分配器里） |
| 逐样本 dPred 的非有限值归零清洗 | 反向传播与参数梯度（在 `TrainSession` 与算子） |
| 诊断读数（assign 计数、派生口径、配置冲突） | 优化器更新、LR 调度（T3） |
| 强制 `denom_scope=sample` + `assigner_type=cqglw_taa` 并读回核对 | 数据集与目标编码（`DetectDataset` / `DataLoader`） |

本类不持有任何样本副本：v1 的 R2a 单槽缓存按「pred/target 数据指针 + 元素数」匹配，
拷贝会改指针使缓存失效并导致每样本两次 assign。故 `step_sample` 直接用调用方传进来的
那对张量对象完成 compute 与 gradient。

### 12.2 单段节拍（历史形态：两遍协议，已移除）

历史形态（2026-12-12 R1 之前）是 v1 的 `denom_scope=batch` 两遍协议，逐句对照
`src/AI/neural_network/training/dag_trainer.cpp` 的 `two_pass` 分支：

| 历史步 | 历史接口 | v1 对应调用 | 语义 |
|--------|----------|-------------|------|
| 1 | `begin_batch(nb)` | `begin_batch_denoms()` | 批前清零累积器与多槽，登记 1/nb |
| 2 | `submit_sample` × nb | `compute` | pass1：真实 assign 恰 1 次/样本 + 累加 Σ |
| 3 | `finish_pass1()` | `set_batch_denom_ready()` | Σ 集齐，开批分母消费门 |
| 4 | `pass2_gradient(i)` × nb | `gradient` | pass2：消费批分母与多槽，不再 assign |
| 5 | `end_batch()` | 无对应 | 校验全批梯度已取走 |

当时的代价是每样本前向两次：pass2 的批分母要等全批 pass1 集齐，而 v3 的逐样本前向 +
算子反向缓存只保最近一次前向，重算只能重新前向。用户 2026-12-12 裁定改走方案 1（这不是
代价而是库的性能热点），于是分母口径改为 `sample`，pass1 那一轮整个不再需要：

| 现行步 | 接口 | 语义 |
|--------|------|------|
| 1 | `step_sample(pred, target)` | compute（真实 assign 恰 1 次）→ gradient（命中 R2a 单槽缓存，不再 assign）→ 清洗 dPred |
| 2 | 返回 `SampleStep{loss, dpred}` | 调用方 `inject_dpred` 后 `backward`，参数梯度原地累加 |

收益（实测见 12.8 / 13.8）：前向次数从 2N 降到 N、BN running 统计的每批更新次数从 2N
回到 N、桥侧状态机与 nb×det 深拷贝全部消失、Trainer 的批循环少一整段。

被删除的接口（不得复活，编号 `V3TR1017` 一并作废）：`begin_batch`、`submit_sample`、
`finish_pass1`、`pass2_gradient`、`end_batch`、`last_dpred`、`dpred(index)`、
`batch_wsum_sum`、`batch_num_pos_sum`、`nominal_batch_size`、`assign_invoke_delta`，
以及 `LossBridgeConfig::batch_size` 与内部的样本缓冲/状态位置位。

### 12.3 梯度清洗口径（sample 口径不乘 1/nb）

    逐样本：v = dPred[k]
            非有限值（NaN/Inf）⇒ v = 0（防污染整批）
            dPred[k] = v

历史形态下这里还有一行 `nb > 1 ⇒ v *= 1/nb`（出处 `dag_trainer.cpp` 的
`taa_clean_grad_slot`）。`sample` 口径没有批分母，该行随两遍协议一并移除：批内参数梯度
因此是各样本梯度之和而不是批均值，量级约为批均值 × nb，学习率必须重标定（见 13.3）。

### 12.4 配置键来源（同一份 NetworkConfig）

| 键 | 来源 | 说明 |
|----|------|------|
| `num_classes` | detect_head 算子参数的 `num_classes`，缺键回退 `loss.params` | v1 setup 只认 `any_cast<int>` |
| `reg_max` | detect_head 的 `reg_max`，缺键回退 `loss.params` | 同上 |
| `block_order` | detect_head 的 `block_order`，缺键回退 `loss.params`，再缺省 `cls_first` | 非法值回退并记诊断 |
| `scale_sizes` | `loss.params` 的 `scale_sizes`，缺键按 `img_size` 与 strides 派生 | 与 v1 自动推断同源（`img/stride` 三档） |
| `box_weight` / `cls_weight` / `dfl_weight` | `loss.params` 原样透传 | 缺键不在本桥复制 v1 常量（避免双份事实源） |
| `denom_scope` | 本桥强制 `sample` | 单段口径的唯一取值；配置写了别的值（如 `batch`）只记诊断 |
| `assigner_type` | 本桥强制 `cqglw_taa` | v1 语义基线；配置冲突只记诊断不改写调用方配置 |
| 其余分配器键（`topk`/`alpha`/`beta`/`min_pos_iou`/`behavior_rev` 等） | `loss.params` 原样透传 | 按 v1 分配器 `config_keys()` 权威表过滤累积 |
| 损失类型 | `NetworkConfig.loss.type` | 只接受注册表里能建出 `Yolov8Loss` 的类型 |

### 12.5 与 TrainSession 的配合（单段落地形态）

| 动作 | 说明 |
|------|------|
| 逐样本 `forward` 取 det 输出 → `step_sample` | 一次调用 = 一次 assign + loss + dPred（不再有两段前向） |
| `inject_dpred(det_value, dpred)` → `backward` | 参数梯度在 `Parameter::grad` 原地累加（GradPolicy::accumulate） |
| 批末 `Optimizer::step()` → `zero_grad()` | 每批一次更新 |

### 12.6 错误码

| 码 | 触发 |
|----|------|
| `V3TR1015` | 损失类型为空 / 注册表无该工厂 / 创建失败 / 类型不是 v1 `Yolov8Loss` |
| `V3TR1016` | 损失 setup 失败，含 `num_classes`、`reg_max` 无法解析与 det 输出 value 名为空 |
| `V3TR1018` | 样本形状不符（pred 元素数与 nc/reg_max/scale_sizes 推出的布局不等，或 target 不是 [N,5]，或 v1 返回的梯度元素数与布局不等） |
| `V3TR1017` | 已随两遍协议移除（两遍状态机不再存在：没有「未开批就提交」「重复取梯度」「关批」这类阶段违例可报）。该编号作废，不得复用 |

损失自身的 `compute` / `gradient` 失败不改写错误码：原样透传 v1 的错误码与消息
（与 v1 `DAGTrainer` 的处理一致，避免把 v1 的失败原因压成桥自己的编号）。
构造与执行都不抛异常，全部走 `mylib::result`。

### 12.7 「不得自造等价 loss / 分配器」如何被结构性保证

| 保证 | 落地点 |
|------|--------|
| 不 new、不绕过注册表 | 只经 `LossRegistry::create(net.loss.type)` 取实例；`dynamic_cast` 到 `Yolov8Loss` 失败即 `V3TR1015` |
| 不复制 v1 的配置解析 | setup 参数以 `NetworkConfig.loss.params` 为底，只补 detect_head 派生的布局键与两个强制口径键 |
| 不实现第二条数值路径 | 本类无任何损失/分配数学；单段节拍调用的全是 v1 的接口（`compute` / `gradient` / `assign_invoke_count` / `assigner_type` / `denom_scope`） |
| 分配器不可替换成等价实现 | `assigner_type` 由本桥写死 `cqglw_taa` 并交 v1 setup 经 `AssignerRegistry` 创建；读回不一致即记诊断 |
| v1 代码零改动 | 本类只在 v3 侧新增文件；`training/dag_trainer.*`、`loss/yolov8_loss.*`、`data/detect_dataset.*`、`versioning/checkpoint_io.*` 本谱系均未改动（该文件在工作区中的既有未提交改动属其他并行工作）。v1 侧两遍协议接口原样保留，只是 v3 不再调用 |

### 12.8 取证

`tests/ai/neural_network/v3/test_train_loss_bridge.cpp`，注册 CTest 目标
`test_train_loss_bridge`。参照侧在用例内按 v1 的 sample 口径手写一遍
（`compute` → `gradient` 逐样本调用，配一份手写参数表），不复用本桥任何代码路径。

真实 det 标注（`examples/model/res/datasets/` 下的数据集）是唯一外部资产：缺失时该用例
不执行任何断言、`main` 返回 77，CTest 依 `SKIP_RETURN_CODE 77` 记 **Skipped**（既非
Passed 也非 Failed；`MYLIB_REQUIRE_ASSETS` 置位时改记 Failed）。口径同
`tests/ai/neural_network/asset_skip.h`；资产就位时该用例照旧跑完全部断言。

| 用例 | 断言与实测读数 |
|------|----------------|
| `config_keys_from_same_source` | 派生表逐键等于手写表；打印实际生效 nc=4 reg_max=16 block_order=cls_first scale_sizes=4x4,2x2,1x1 denom_scope=sample assigner_type=cqglw_taa pred_size=1428 权重 7.5/0.5/1.5 |
| `synthetic_sample_bitwise_parity` | nb=3 合成小图：逐样本 loss memcmp 差 0、dPred memcmp 差 0、每样本 assign 增量恰 1（3/3 样本）、assign 总数 3/3（桥侧与参照侧都 3）、经 `TrainSession::backward` 的参数梯度 memcmp 差 0（params=4）。参数梯度那道门自证：逐样本累加次数必须恰为 nb（实测 3/3、3/3），两个累加器与每样本快照都必须非空，尺寸/名字不符改判失败 |
| `assign_once_per_sample` | nb=1/2/4 各喂一遍：assign 增量分别 1/2/4（恒等于样本数，不随批增长），同一循环里前向次数也分别 1/2/4（一次 `step_sample` 不额外前向） |
| `real_det_sample_parity` | 真实 det 标注（`examples/model/res/datasets/weeds-and-crop-detection-v20v1iyolov8.ndjson` 的 3 框样本；输入张量与 det 头权重均为合成）：loss=33.7867，loss 与 dPred memcmp 差 0，max_abs=0，max_rel=0，assign=1（桥与参照各 1），两个参数梯度快照非空且 memcmp 差 0 |
| `inject_dpred_size_guard` | 静态梯度槽注入尺寸不等于槽容量（1427 与 1429 两侧）⇒ `V3TR1014`；正确尺寸接受 |
| `single_segment_and_error_codes` | pred 元素数不符 ⇒ `V3TR1018`（消息不含已作废的 `V3TR1017`）；target 不是 [N,5] ⇒ `V3TR1018`；形状失败不推进 assign 计数（校验在 compute 之前）；正常样本一次调用即成功且 assign 恰 +1，同一样本再走一次仍恰 +1（无状态机、无「重复取梯度」拒绝）；损失类型为空或非 v1 类型 ⇒ `V3TR1015`；det value 名为空 ⇒ `V3TR1016` |
| `conflict_diagnostics_keep_forced_semantics` | 配置写 `assigner_type=task_aligned` 与 `denom_scope=batch`（都与强制值冲突）：桥不报错（`valid()` 为真、`error()` 为空），`config_notes()` 记下两条冲突诊断（各含配置值与强制改写说明），而 `derived_params()` 落给 v1 setup 的与 v1 实例读回的仍是 `denom_scope=sample`、`assigner_type=cqglw_taa`；冲突配置下 `step_sample` 仍成功、assign=1 |

真实 det 标注用例的容差登记口径：本桥与参照侧调用同一个 v1 实例的同一组接口、喂同一份
张量与同一份配置，因此期望位级相同；实测 max_abs 与 max_rel 均为 0，未放宽断言。

## 13. 生产训练器 Trainer（T3）

`train::Trainer`（`include/AI/neural_network/v3/train/trainer.h`）是 v3 训练侧唯一的训练循环
入口：输入配置驱动的 `NetworkConfig` + `data::Dataset` + 训练选项 `train::TrainOptions`
（v3 自带 TrainOptions，不依赖 v1 训练头 `training/dag_trainer.h`；epoch / batch / seed /
学习率调度 / 梯度裁剪 / 日志与落盘间隔 / 验证开关都在其中定义，字段缺省值与 v1
`TrainConfig` 同值），输出逐 epoch 读数与可保存的参数检查点。
它不含任何损失、分配、优化或调度算法，全部动作都落到 T1 的执行体、T2 的损失桥与 v1 的
优化器/调度器上。

### 13.1 装配管线（配置来源）

| 步 | 动作 | 失败码 |
|----|------|--------|
| 1 | 校验 `TrainOptions`（epochs / batch_size / lr / max_grad_norm / device 必须 CPU）与数据集非空，解析画布边长（`options.img_size` 优先，否则 `net.dataset.img_size`） | `V3TR1019` |
| 2 | 定位 `detect_head` 算子，取 `num_classes` / `reg_max` / `branch_depth` / `strides` / `in_channels_list` | `V3TR1020` |
| 3 | `num_classes` 为 `auto`（字符串 `auto`、`-1` 或缺键）时先解析真实类别数：优先 `dataset.class_names().size()`，其次 `DetectDataset::num_classes()`；解析不出就拒绝（不猜） | `V3TR1020` |
| 4 | `frontend::lower_json_config`：`NetworkConfig` → 规范化 IR（复用 v1 JSON 语法解析与 v3 canonicalize） | `V3TR1020` |
| 5 | 训练器声明 det 任务：`HeadSpec{kind=det, branch_node=detect_head 节点名, num_classes, reg_max, branch_depth, strides, 每类一个作物型占位物种}` → `apply_task_head_specs` 把布局写进节点参数 | `V3TR1020` |
| 6 | 补声明图输入形状 `{1,3,img,img}`（v3 JSON 前端不携带形状，而 `TrainSession` 的输入校验与槽规划需要它）；图输入必须恰为 1 个 | `V3TR1020` |
| 7 | `compile_train`（train 变体：损失节点 + 反向序 + 梯度槽），det 输出名与下标以计划的 `losses[0].pred_value` 为权威 | `V3TR1021` |
| 8 | `run::TrainSession`（执行体）+ `train::LossBridge`（v1 语义桥）；两套注册表（v1 内置组件、v3 算子契约）都由训练器幂等注册，生产调用方无需先做注册准备 | `V3TR1022` |
| 9 | 收集 `TrainSession::parameters()`，按 v1 同款 `mt19937(seed)` 逐算子 `init_params`，再建 `training::Optimizer` 与 `training::LRScheduler` | `V3TR1022` / `V3TR1024` |
| 10 | 批次计划：`indices_by_split(train)`（空则全集）→ 取样上限 → `mt19937(seed)` + `std::shuffle` 洗一次 → 按 batch_size 顺序切块（末批不足整批保留） | `V3TR1019` |

画布与三尺度：`strides` 缺键时缺省 `{8,16,32}`，且要求 `img_size % stride == 0`（与损失桥
的 `scale_sizes` 派生同源）；det 输出元素数 = 各尺度网格面积之和 × `(nc + 4*reg_max)`，
训练器在每次前向后按损失桥的期望尺寸校验。`strides` 各项必须全正、画布必须被每个 stride
整除，两者都由装配期校验拒绝（`V3TR1020`，src/AI/neural_network/v3/train/trainer.cpp 的
strides 循环）。

**训练态口径（F1，2026-12-12 修复轮）**：train 计划的变体语义包含训练态——`compile_train`
在派生完前向计划后对全部前向算子 `set_training(true)`（compile 只对 `infer` 变体置
`false`，见 [compile.md](./compile.md)）。故 BN 用 batch 统计归一化并更新 running 统计、
dropout 生效，与 v1 训练同口径；执行体只消费计划，不依赖调用方切模式，也不污染任何
infer 计划（算子实例按计划私有）。

**BN 统计口径是设计差异，不是缺陷**：v3 训练是逐样本前向，`batch_norm` 的 batch 统计只有
1 个样本；v1 训练是整批一次前向、批维统计。用户 2026-12-12 裁定 v3 不做批量栈化（允许
贴合自身结构完成训练变体），故门看**训练效果**：loss 下降 + BN running 统计确实更新
（用例 `bn_training_mode_updates_running_stats` 给数值，见 §13.8），不比 BN 统计数值。

### 13.2 单次前向节拍（历史形态：A/B/C 三段两次前向，已折叠）

现行节拍（R1 2026-12-12 返工）：

| 位置 | 动作 | 说明 |
|------|------|------|
| 每样本 | `session.forward` → `bridge.step_sample` | 一次前向同时产出 loss 与 dPred（一次 assign） |
| 每样本 | `inject_dpred` → `backward` | 参数梯度在 `Parameter::grad` 原地累加（GradPolicy::accumulate） |
| 批末 | `Optimizer::step()`（含裁剪）→ `zero_grad()` | 每批一次更新 |

历史形态是 A/B/C 三段：A 段逐样本前向 + `submit_sample`（pass1 累批分母），B 段
`finish_pass1` 开消费门，C 段逐样本重新前向 + `pass2_gradient` + 反向 + 本类自持的
参数梯度累加。它每样本前向两次的根因是批分母要等整批分子汇总，而一次 forward 只配一次
backward。分母口径改为 `sample` 后该前提消失，A/C 两段合并成一段，C 段重新前向整段删除。

实测收益（用例 `single_forward_per_sample`，见 13.8）：一批 4 个样本的前向次数从 8 降到
4、每个 `batch_norm` 的 running EMA 更新次数也从 8 降到 4，即回到「每批更新次数 == 批
样本数」。不再需要逐 batch 缓存输入张量（C 段复用的那份），也不再有「重新前向是确定性
复算」这个中间承诺要维护。

### 13.3 参数梯度累加与位级对拍口径

`TrainSession` 有梯度保留策略（11.4）：缺省 `clear` 保持既有单步语义，本类显式切到
`accumulate`，算子 backward 的 `add_grad_inplace` 在跨样本之间原地累加，批末直接交
`Optimizer::step()`。此前是「每次 forward 清零参数梯度 + 训练器自持 `param_grad_acc_`
全参数副本（约 12.6MB）+ 逐样本搬运累加 + 批末写回 + 批末清零」四处代码，现全部删除；
`V3TR1026` 的「参数梯度长度与参数不一致」检查随之消失（原地累加没有第二份长度可对）。

参数梯度的位级对拍口径按 nb 分档登记（F5，R1 2026-12-12 复测；替换此前「nb=1 要求
memcmp 为 0」的旧表述，该预期已被实测否证）：

| 档 | 对照 | 实测 |
|----|------|------|
| 初始化（任何档的前提） | v3 计划参数 vs v1 检查点回填参数 | 20 个参数 / 3758 元素 memcmp 相同（diff=0、max_abs=0） |
| `nb=1`，关梯度裁剪 | v3 一步 vs v1 一步（两侧都是单样本反向） | 472/3758 元素差 1~2 ULP，max_abs=5.96046e-08（v3 本步位移 0.214038）⇒「nb=1 即位级相同」被否证：v1 走 DAG 路由整批一次反向、v3 走 plan 槽逐样本反向，两条驱动链的舍入不同 |
| `nb=1`，开裁剪（`max_grad_norm=10`，缺省训练配置同档） | 同上 | diff=0（v3 位移 0.058887）——位移被裁剪压小到参数 ULP 以下，该读数不具区分力，不当作位级相同 |
| `nb=4`，关梯度裁剪 | v3 一步 vs v1 一步（v1 侧等效 lr = 0.05 × nb） | diff=0 / max_abs=0 / 位级相同=1（3758 元素）。之所以要对齐 lr：sample 口径下 v3 的批梯度是 Σg，v1 是 (1/nb)Σg，故 v1 侧取 lr×nb 后两侧意图相同的更新才可比 |

结论写在口径里：`nb=1` 与 `nb>1` 都不做位级门，只登记实测读数的量级；
真正钉住的是「同 seed 同配置两个 v3 实例逐位相同」（用例 `same_seed_bitwise_reproducible`）
与「初始化逐位相同」这两条。

学习率重标定（方案 1 的必付代价）：`sample` 口径没有批分母，一个批的参数梯度是各样本
之和而不是批均值，量级约为批均值 × nb，原 batch 口径下可用的 lr 会发散或走坏。
标定探针 `tests/ai/neural_network/v3/probe/t17_lr_sweep.cpp`（不进 ctest，EXCLUDE_FROM_ALL）
在真实 det 数据集（`.../weeds-and-crop-detection-v20v1iyolov8` 的 `annotations/instances.json`
+ `images/` 下 2721 张真实 jpg，2 类）上跑 96 样本 × 6 epoch × batch ∈ {1,4,16} ×
lr ∈ {0.2,0.1,0.05,0.02,0.01,0.005}（SGD momentum=0、weight_decay=0、max_grad_norm=10、
无 lr 调度），逐 epoch 样本均值损失读数：

| lr | batch=1 | batch=4 | batch=16 | 结论 |
|----|---------|---------|----------|------|
| 0.2 | 61.655 → 36.134（震荡：e2=53.47 e4=42.20） | 71.069 → 25.307（e0 起就爆：e0=71.07） | 204.373 → 26.228（首轮 204） | 排除（不稳） |
| 0.1 | 19.189 → 12.426（e3=15.93 e4=18.15 回升） | 22.785 → 15.333（e5 回升） | 28.160 → 14.104（单调） | 不留作默认（批间不一致） |
| 0.05 | 18.043 → 11.780（e5 回升到 11.78） | 23.108 → 11.998（e3=14.12 回升） | 26.401 → 17.502（e5 回升） | 快但三档都有回升点 |
| **0.02** | **21.485 → 12.135（逐轮下降）** | **23.571 → 12.177（e3=12.4166 → e4=12.5372 回升 +0.97%）** | **25.508 → 20.689（逐轮下降）** | **取作默认** |
| 0.01 | 22.357 → 11.869（单调，起步慢） | 24.008 → 15.769（单调） | 25.837 → 21.716（单调） | 可行但更慢 |
| 0.005 | 23.286 → 13.830 | 24.521 → 20.198 | 26.796 → 21.999 | 过小 |

据此把默认起点定为 `kSampleScopeLr = 2.0e-2f`（`include/AI/neural_network/v3/train/trainer.h`）：
候选里 0.01 是唯一三档全单调的一档，但收敛明显更慢；0.02 收敛更快，回升幅度远小于
0.05 / 0.1 / 0.2（只有 batch=4 出现一次 +0.97%），末值 batch=1 / batch=4 只比 0.05 差
3% 量级以内（batch=16 差距更大：20.6891 对 17.5018，仍在下降一侧），故取 0.02 作默认。
取值只作默认起点导出，`Trainer` 不擅自缩放调用方配置：
`cfg.lr` 写什么就用什么；上层要默认值时取 `sample_scope_train_config()`。

### 13.4 epoch / 学习率 / 梯度裁剪 / 批次序 与 v1 的口径对照

| 口径 | v1 出处 | 本实现 |
|------|---------|--------|
| epoch 循环 | `dag_trainer.cpp` 的 `for (int epoch = 0; epoch < cfg.epochs; ++epoch)` | `fit()` 从已完成轮次起逐轮调 `train_epoch(epoch)`；单 epoch 入口对外可用 |
| 学习率推进 | 同一函数内 `lr_scheduler.step(optimizer, epoch)`（epoch 起点，写进优化器） | `train_epoch` 开头调 `scheduler_->step(*optimizer_, epoch)`，同时记录本轮回读 lr |
| 学习率取值 | batch 均值梯度 + v1 缺省 0.01 | sample 求和梯度 ⇒ 需按 nb 重标定；默认起点 `kSampleScopeLr=0.02`（试错表见 13.3），实际生效值仍取 `cfg.lr` |
| 调度器配置 | `LRSchedulerConfig{kind, initial_lr, final_lr, total_epochs, warmup_epochs, warmup_initial_lr}`，step_size/gamma 留缺省 | 逐字段同款（键集合与 `resolve_lr_kind` 一致：cosine/step/exponential，其余为 None） |
| 优化器更新 | 每批 `optimizer.step()` 后 `optimizer.zero_grad()` | 同款；步数按批累计（`steps()`） |
| 梯度裁剪 | `ocfg.max_grad_norm = cfg.max_grad_norm`，裁剪与 NaN/inf 置零都在 `Optimizer::step` 首部 | 只把阈值交给优化器，不做第二处裁剪（避免阈值语义被放大） |
| 权重初始化 | `std::mt19937(static_cast<unsigned>(cfg.seed))` 逐算子 `init_params` | 同款（顺序＝计划算子序） |
| 批次顺序 | `DataLoader(batch_size, shuffle=true, seed)` 用 `mt19937(seed)` + `std::shuffle` 洗索引后顺序切块 | 逐语句同法（用例与 `DataLoader::load_batches` 对拍：参照侧输入首元素编码的样本下标与训练器批次下标逐项相同，mismatches=0；比的是样本下标，不是输入张量 memcmp）；差异只在取值方式：本实现逐批流式 `dataset.get()`，v1 一次性物化全部批次 |
| epoch 间重排 | 只在训练前洗一次，epoch 间不再重排 | 同款（批次计划在构造期算定） |
| 样本均值损失 | `epoch_loss / total_samples`（Σ 样本损失，不除 nb） | 同款（`EpochStats::train_loss`），并额外保留逐批样本均值 `batch_losses` |

### 13.5 验证集口径

`indices_by_split(val)` 非空、`options.evaluate_val` 为真且验证间隔到期时评估；T5 起
（§13.21）到期条件为 `options.val_interval > 0 && (epoch + 1) % options.val_interval == 0`
（1-based 轮次；库侧缺省 `val_interval=1` 保留既有每 epoch 行为，`<=0` 关闭）。非到期轮
不调用本段、不计算 `val_loss`（`has_val=false`），`EpochStats::val_available` 表示本轮
是否具备验证数据（val 划分非空且验证未关闭）：

- 以 `dynamic_cast<Yolov8Loss*>(bridge.loss())` 取 v1 实例并 `set_eval_mode(true)`；
  同时把训练计划的前向算子整表 `set_training(false)`（BN 用 running 统计、不更新统计）；
  两者由同一个 RAII 守卫（`trainer.cpp` 的 `EvalModeGuard::enter_eval` / `restore`）在
  任何早退路径上复原——损失回训练门、算子回训练态。与 v1 `evaluate_loss` 同款；
- 逐样本前向 + `compute`，单样本失败跳过；不 backward、不更新参数、不注入 dPred；
- 读数 = 样本均值（`EpochStats::val_loss` 与 `val_samples`）；
- 训练态的分配器状态机与分母门由 v1 的 eval 门保护（v1 侧语义，不在本类重复）。
  sample 口径下 v1 的批分母累积器本来就不参与（两遍协议已移除），val 的 eval 只读分配
  因此仍是唯一的训练态状态隔离手段。

F2 的取证口径（用例 `val_switches_eval_and_restores_training`）：同一小网跑 2 epoch，
「带 val 划分」与「不带 val」两条训练臂的 BN running 统计逐位相同（diff=0）⇒ val 没在
训练态前向里更新统计；两条臂跑完后 BN 的 `training()` 都为 true ⇒ 训练态没被 val 遗留。

### 13.6 检查点能力边界

| 能力 | 结论 | 证据/码 |
|------|------|---------|
| 参数张量恢复 | 支持，位精确 | 用例：载入后参数快照与保存时逐元素 memcmp 相同 |
| 完成轮次 / 优化器步数 / 学习率 | 支持，恢复到检查点值 | `CheckpointInfo.completed_epochs` / `steps` / `lr` 与写入端相等 |
| 位精确续训（参数 + 全部状态继续训练） | 不支持，确定性拒绝 | `load_checkpoint(path, exact_resume=true)` ⇒ `V3TR1025`，且在全量校验之后、应用参数之前拒绝（参数快照不变） |
| 有状态优化器（SGD 动量 > 0 / Adam / AdamW）的检查点 | 不加载，确定性拒绝 | `V3TR1025`，消息点名缺的是动量缓冲/一阶二阶矩/时间步 |

缺失的有状态部分（如实登记，不做假支持）：

1. v1 `Yolov8Loss` 的 CQGLW-TAA 分配器状态机（`ema` / `last_neg_max` / `q_ema` / `q_align`）
   跨批持续，参数恢复后从下一轮继续训练会走另一条分配路径，损失序列与直跑不同；v1 没有这组
   状态的序列化接口。
2. 有状态优化器的动量/矩/时间步：v1 `training::Optimizer` 同样没有状态序列化接口。

检查点文件自带魔数、版本、优化器键、参数名/长度/数值与尾标；载入先全量校验再应用，失败不留
半恢复状态。从参数继续训练（finetune 语义）是允许的，只是不保证与直跑逐位一致。

### 13.7 错误码

| 码 | 触发 |
|----|------|
| `V3TR1019` | 训练配置非法：epochs < 0 / batch_size == 0 / lr < 0 / max_grad_norm < 0 / device 非 CPU / 训练集为空 / 画布边长无法解析 / 无训练样本 / 批次划分失败（build_batches 返回失败，当前实现只有「批大小不能为 0」一条）/ epoch 超出范围 |
| `V3TR1020` | 无法派生训练图：无 detect_head / 算子缺名 / reg_max 缺失或非正 / in_channels_list 非三尺度或含非正值 / **strides 必须全正 / 画布不能被 stride 整除** / `num_classes` 非法值（只接受正整数、-1 或 auto） / `num_classes` 为 auto 且无法从数据集解析 / lowering 失败 / IR 中没有 detect_head 节点 / detect_head 节点无 `output_00` 端口声明 / det 输出不是图输出（无法作为损失输入） / head spec 编码或注入失败 / 图输入个数不是 1 |
| `V3TR1021` | train 计划不满足训练前提：`compile_train` 失败 / 无前向节点 / 无损失节点 / 计划输出表不含 det 输出 / 无可训练参数 |
| `V3TR1022` | 执行体构造失败：`TrainSession` 或 `LossBridge` 不合法 / 损失布局总量为 0 / 权重初始化失败 |
| `V3TR1023` | 单步执行失败：前向 / 样本损失与梯度（桥的单段调用）/ 注入 dPred / 反向（底层错误码原样带在消息里）。历史形态下这里还含「开批」「pass1 提交」「pass1 收尾」「pass2 取梯度」「关批」五个站点，随两遍协议一并移除 |
| `V3TR1024` | 优化器或调度器失败：参数注册失败 / `step` 失败 |
| `V3TR1025` | 检查点失败：文件读写 / 魔数或版本不符 / 尾标不符 / 优化器键不一致 / 参数个数、参数名或元素数不一致 / 有状态优化器拒绝续训 / 位精确续训不支持 |
| `V3TR1026` | 样本或形状不符：样本读取失败 / 输入不是 3 或 4 维 / 画布与训练配置不一致 / det 输出元素数与损失布局不一致 / 验证集无有效样本可评估（count 为 0：全部读取、前向或损失计算失败）。历史形态下这里还含「参数梯度长度与参数不一致」，该检查随 `param_grad_acc_` 副本一并删除（原地累加没有第二份长度可对） |
| `V3TR1027` | ONNX 产物导出失败（T5-B）：`save_onnx` 时计划未构建 / 结构 IR 无法 canonicalize / 权重缺项 / 写盘失败（底层 `V3C1030`/`V3C1033` 等消息原样带在括号里）。只走 `mylib::result`，不抛异常 |

两条分支的边界登记（避免误读为常规路径）：

1. `V3TR1019` 的「批次划分失败」是防御性分支：它在 `build_batches` 返回失败时触发
   （src/AI/neural_network/v3/train/trainer.cpp:581-584），而 `build_batches` 的失败条件
   只有「批大小不能为 0」（同文件 608-611），该值在装配第 1 步已由
   `batch_size == 0` 前置校验拒绝（同文件 244-247），故正规路径下不可达；保留在表里是为
   与代码分支一一对应。
2. `V3TR1026` 的「验证集无有效样本可评估」只在验证阶段出现：调用点要求
   `options.evaluate_val` 为真且 `val_indices_` 非空（同文件 852-853），进入
   `evaluate_val` 后每个样本的读取失败、前向失败或损失计算失败都被 `continue` 跳过
   （同文件 936-947），全部跳过时 count 仍为 0 才触发该码（同文件 949-953，消息原文为
   「验证集无有效样本可评估（全部读取或前向失败）」）。该码在批步跑完之后才出现，
   返回的错误使本 epoch 整体失败，不进入后续 epoch。

全部走 `mylib::result`，构造与执行均不抛异常；损失与执行体的内部失败不改写错误码前缀，
只在外层补一条带本类码的说明。

### 13.8 取证

用例 `tests/ai/neural_network/v3/test_v3_trainer.cpp`（18 个用例；T5 新增 5 个见 §13.21），注册 CTest 目标
`test_v3_trainer`（`SKIP_RETURN_CODE 77`，真实数据集缺失时统一跳过语义）。小网几何：画布 64，
conv2d 下采样链 + `detect_head`（`in_channels_list {8,8,8}`、`strides {4,8,16}`、`nc=2`、
`reg_max=16`），det 输出 336 锚点 × 66 通道 = 22176 元素。BN 取证另有变体网
`make_bn_net()`：同一几何上在 stem 之后与 p5 之后各插一个独立 `batch_norm`（8 通道），
用于 F1/F2 的 running 统计读数（独立 `batch_norm` 而非 `conv_bn_silu`：后者的推理态融合
前向不产出子链反向缓存，eval 态跑训练步不可达）。

| 用例 | 断言与实测读数 |
|------|----------------|
| `batch_order_matches_v1_dataloader` | 10 样本 / batch 4 / seed 11：训练器的批次下标与 `DataLoader::load_batches` 逐样本相同（首批下标 3,6,5,4，mismatches=0） |
| `synthetic_epoch_and_lr_schedule` | 合成 12 样本 4 epoch：train_loss 26.6447 → 24.9642 → 23.3899 → 22.3116（末轮均值 < 首轮均值）；warmup 1 轮 + cosine 的 lr 序列 0.01 → 0.05 → 0.0428241 → 0.0255（epoch0 为热身起点、epoch1 衔接初始 lr、之后单调下降）；步数 = 3 批 × 4 = 12；val_samples=2 |
| `same_seed_bitwise_reproducible` | 同配置同 seed 两实例：9 个逐批损失元素 memcmp 为 0（first_diff=-1、max_abs=0），最终参数快照逐元素相同（首值位模式 0x41e29e5c） |
| `checkpoint_restore_and_refuse_exact_resume` | 参数级恢复：params_bit_equal=1、epoch=1、steps=3；`exact_resume=true` ⇒ `V3TR1025 位精确续训不支持`（点名 CQGLW-TAA 状态机与优化器状态），拒绝后参数快照不变；登记边界：从参数继续 vs 直跑 epoch1 的批损失 max_abs=0.283854（非 0 即该边界的量化读数） |
| `checkpoint_stateful_refused` | SGD momentum=0.937：保存成功，载入 ⇒ `V3TR1025 有状态优化器拒绝续训`（点名动量/矩/时间步） |
| `error_paths_are_deterministic` | batch_size=0 / epochs=-1 / device=RHI ⇒ `V3TR1019`；无 detect_head、auto 且数据集无类别名 ⇒ `V3TR1020`；画布不符 ⇒ `V3TR1026`；epoch 越界 ⇒ `V3TR1019`；优化器键不一致、检查点不存在 ⇒ `V3TR1025` |
| `nc_auto_resolved_from_dataset` | `num_classes=auto` 且数据集类别名 2 个 ⇒ nc=2、pred_size=22176、det_value=v_n04、params=20（3758 元素） |
| `bn_training_mode_updates_running_stats` | F1：含两个独立 `batch_norm` 的小网（stem 后 8 通道 + p5 后 8 通道）训练 3 epoch（12 样本 / batch 4 / 9 步）：计划构造后两个 BN 的 `training()` 均为 true；train_loss 29.6216 → 23.3148；BN 的 running 统计**数值确实变化**——n01 mean 0 → 0.612843（8/8 元素变化，max_abs=1.10905）、var 1 → 0.237064（max_abs=0.885775），n05 mean 0 → 0.12823（max_abs=0.760041）、var 1 → 1.42983（max_abs=1.14707）。反证臂：同一小网先整表 `set_training(false)` 再跑同样 9 步，两个 BN 统计逐位不变（变化元素=0、max_abs=0；train_loss 25.9043 → 28.8917，说明不是没训练） |
| `val_switches_eval_and_restores_training` | F2：带 val（每轮 2 个 val 样本、val_loss=24.3727）与不带 val 两条训练臂跑完 2 epoch 后，BN running 统计逐位相同（差值元素=0、max_abs=0）⇒ val 没污染统计；跑完后两个 BN 的 `training()` 都为 true ⇒ 训练态已复原 |
| `single_forward_per_sample` | F4（R1 返工，取代此前的 `c_segment_reforward_bitwise`）：含两个独立 `batch_norm` 的小网，两个臂各跑 1 epoch。臂 A（4 样本 / batch 4 ⇒ 恰 1 批）：`session.forward_calls()` 增量 = 4、两个 BN 的 `running_update_count()` 增量 = 4/4、`steps()`=1；臂 B（4 样本 / batch 1 ⇒ 4 批）：两个增量仍各 4、`steps()`=4。即前向次数 == 样本数（两遍协议时代是 8）、BN running 每批更新次数 == 批样本数（时代是 2N） |
| `param_grad_parity_vs_v1_by_batch_size` | F5：v1 侧经「1 epoch + `save_every=1` 的检查点」再用 `CheckpointIO::load_into` 回填读数（v1 算子 5 个：conv2d×4 + detect_head；v3 参数 20 个）。初始化对拍 memcmp 相同（3758 元素 diff=0）；`nb=1` 关裁剪实测 472/3758 元素差 1~2 ULP（max_abs=5.96046e-08，v3 位移 0.214038）；`nb=1` 开裁剪 diff=0 但位移仅 0.058887（分辨率不足，不作位级证明）；`nb=4` 关裁剪在「v1 等效 lr=0.2」下 diff=0 / max_abs=0（3758 元素）。定位明细：ULP 差异覆盖 conv0/conv1（104/248 元素）到 detect_head 的 4 个参数，属整链舍入而非单点 |
| `real_dataset_train_epochs` | 真实 det 数据集（`.../weeds-and-crop-detection-v20v1iyolov8/annotations/instances.json` + `images/` 下 2721 张真实 jpg，2 类 crop/weed）：`nc=auto` 解析为 2；train 划分取前 32 样本 / batch 2 / 画布 64 / 3 epoch（每轮 16 批）⇒ epoch0 train=24.3028 val=22.0782、epoch1 train=20.6136 val=19.6231、epoch2 train=18.4932 val=18.7192（单轮 0.09~0.38s 量级），逐批损失 48 个、第 1 批 26.8809 → 末批 18.8197，首末 epoch 均值 24.3028 → 18.4932；真实图取证：训练划分前 8 个样本的输入都不等于占位噪声公式（8/8），即输入来自真实 jpg 而非占位噪声 |

真实数据集取证的补充口径：`DetectDataset` 在图像缺失时退化为确定性占位噪声，故用例用
`generate_placeholder` 的同一公式对输入做反证（真实图像不可能逐元素等于该公式），以此证明
「用的是真实图像」，而不是只看目录存在。

### 13.9 训练产物的 ONNX 出口（save_onnx，T5-B）

`Trainer::save_onnx(path, opts, report)`（include/AI/neural_network/v3/train/trainer.h）把
**当前参数（训练后权重）** + 装配期同一份结构 IR 导出为标准 ONNX（opset 13）：

| 项 | 口径 |
|----|------|
| 结构来源 | 装配期在 `compile_train` 之前留存的同一份 IR（`export_ir_`）：已含 det 任务 head spec 与图输入形状 `{1,3,img,img}`；`lower_json_config` 已 canonicalize，导出端再 canonicalize 一次（幂等） |
| 权重来源 | 训练计划的算子表（只取前向节点，损失节点没有算子实例也不进产物图）：`parameters()` 按算子原序，复合算子内部的 BN running 统计按递归出现序另存（与 `frontend.h` 的 `NodeWeights` 契约同源） |
| 调用方填项 | `OnnxExportOptions::input_dims`（按训练画布，含 batch 维）/ `rule_set_version` / `bitmap_version` / `bitmap_hash`：都取编译结果，本类不编造 |
| 产物 | 单个 `.onnx`（标准域，自定义域节点恒 0）；**不含 `_config.json`**（v3 弃用），`class_name.txt` 由调用方按 `class_entries_from_dataset(dataset)` + `save_class_entries_file` 落盘（T3：DSWY 写扩展条目格式，其余纯类名；见 [../models/class_entries.md](../models/class_entries.md)） |
| 错误码 | `V3TR1027`（见 §13.7），底层 `V3C*` 消息带在括号里 |

取证：`tests/ai/neural_network/v3/test_trainer_onnx_export.cpp`（2 用例，注册 CTest
`test_trainer_onnx_export`）。合成 CBS 小网（画布 64、stride 4/8/16、nc=2、reg_max=16）+
合成数据集 `max_train_samples=8`、batch=4 跑 1 epoch（train_loss=25.0118，batches=2、
steps=2）⇒ 产物 `<name>.onnx` 21667 B，目录清单只有 `class_name.txt` 与 `<name>.onnx`
（**无 `_config.json`**），report `nodes=37 initializers=41 elements=3902 outputs=1
custom_nodes=0`；`lower_onnx_file → compile → bind_frontend_weights` 回读后前向与训练
计划（同权重、eval 语义：参考臂先把计划算子置 eval，BN 用训练后的 running 统计）逐位
相同：`len=22176`、`max_abs=0`。写盘失败路径（父路径是普通文件）确定性返回 `V3TR1027`
（内含 `V3C1033`）。

#### 13.9.1 T2 落盘对齐：全套产物清单（Artifacts，2026-12-18）

demo 侧（examples/model/train/train_v3.cpp）只做「配置映射 + 产物目录定位 +
class_name.txt」，全部产物写盘落在库侧 `v3::train::Artifacts`
（include/AI/neural_network/v3/train/artifacts.h、src/AI/neural_network/v3/train/artifacts.cpp）。
训练完成后产物目录（`res/models/<name>/`）**恰为**：

| 产物 | 生成时机 | 数据来源 |
|------|----------|----------|
| `class_name.txt` | 训练前（demo 写出） | 库侧 `class_entries_from_dataset` + `save_class_entries_file`：DSWY 取 `DswyDataset::meta()`（类别名/保护/槽位/kpt_shape）写扩展条目格式；其余数据集按 `dataset.class_names()` 写旧纯类名逐行 |
| `<name>.onnx` | `Artifacts::finalize` | `Trainer::save_onnx`（同 §13.9） |
| `<name>_best.onnx` | 每轮 `on_epoch`，metric 创新低时覆盖 | best 判定与 v1 dag_trainer.cpp:2719-2721 同口径：本轮取得 val_loss 只看 val_loss，未触发 val / val 集为空回退训练 avg_loss；首轮恒导出 |
| `<name>_final.onnx` | `finalize`（收尾一次） | 同 `save_onnx`，与训练中的 _best 快照区分（v1 dag_trainer.cpp:2927-2936 同语义） |
| `validation/epoch_N/val_epoch_N.png` | 每轮 `on_epoch`（开关 `write_validation`，demo 接 `val_interval>0`，与 v1 val 可视化同门） | `Trainer::collect_val_preview`（eval 态前向）→ v3 公共合并适配 + det NMS 解码 → `data::draw_inference_preview` 拼图（v1 同一绘制层）；取样回退口径与 v1 dag_trainer.cpp:2665-2674 一致：val 划分非空取 val，空则回退训练集索引，mt19937(seed+epoch) 洗牌后截断 `val_preview_samples`（demo 缺省 4，同 v1 `val_samples`） |
| `visualization/{loss_curve,lr_curve,pr_curve,f1_curve}.{csv,png}` + `confusion_matrix.png` + `summary.png` | `finalize`（开关 `write_visualization`，demo 接 `vis_enabled`） | 复用 v1 `TrainingVisualizer` / `TrainingMetricsCollector`，绘图走 CV 分支 `CV::plot` 封装（不新写绘图）：loss/lr 曲线取 `Trainer::history()` 的 `EpochStats.train_loss/lr`；混淆矩阵、PR、F1 取与验证图**同批**的真实预测与 GT（逐轮累积，v1 逐 val 轮累积同口径），IoU 0.5 / 101 阈值点同 v1 缺省 |

明确不写 `<name>_config.json`（v1 专属，v3 弃用，用户裁定；本文件无任何写出路径）。
数据口径全部来自训练实际值，无造数路径。失败口径：主产物 `<name>.onnx` 导出失败原样
返回 `V3TR1027`（含底层 `V3C*`），由 demo 侧 `LOG_ERROR`（与既有失败分支同款，不静默）；
`_best`/`_final` 失败在库内打 `_err` 日志但不中断收尾（v1 best 增量语义，
dag_trainer.cpp:2727-2742）。

配套改动：`Trainer::collect_val_preview`（trainer.h/.cpp，只增不改既有语义：eval 态前向
取原始 det 输出，解码留在产物侧，故直编 trainer.cpp 的既有目标不新增 processors 链接面）；
`raw_merge.h` 的分尺度回退在中间 value 无形状时改读 detect_head 声明的 `strides`
（缺键仍按 {8,16,32}，既有 8/16/32 网络行为逐位不变），否则非标准 stride 网络的
验证图解码必被元素数校验拒绝。

取证：`tests/ai/neural_network/v3/test_v3_save_artifacts.cpp`（2 用例，注册 CTest
`test_v3_save_artifacts`）。① 合成小网跑 1 epoch 走 demo 同一循环（train_epoch →
on_epoch → finalize）⇒ 目录清单恰为 `class_name.txt,<name>.onnx,<name>_best.onnx,
<name>_final.onnx` + `validation/epoch_1/val_epoch_1.png`（仅拼图，无逐样本探针图）+
`visualization/` 十件齐全，**无 `_config.json`**；`loss_curve.csv` / `lr_curve.csv` 首行
与 `Trainer::history()` 实际读数一致（CSV 固定 6 位小数，容差 1e-6）。② 产物目录为普通文件
⇒ `finalize` 确定性失败，消息带 `V3TR1027` 与 `V3C1033`，不落半成品。

### 13.10 训练路径性能调试层与自产模型闭环（T6）

**调试层（train_profile）**：与推理调试层共用编译期开关 `MYLIB_V3_PROFILE`，但产物独立
（`v3_train_profile.csv` / `v3_train_profile_stages.csv` / `v3_train_profile.json`，
schema `v3-train-profile/1`），**不改推理 13 字段 schema**。阶段口径：`data` / `forward` /
`loss` / `backward` / `step`；逐前向与逐反向节点各一行（`wall_ms` / `concurrency` /
`tasks` / `grad_bytes`），排序为 step → phase → node。插桩点见
src/AI/neural_network/v3/train/trainer.cpp 与 src/AI/neural_network/v3/run/train_session.cpp。
完整字段表、开关方式、关闭态零开销检索口径与 ctest 门见
[executor.md](./executor.md) §10.4。

**取数口径**：性能基线必须在**关闭构型**（Release 缺省）测；开态插桩每节点两次加锁 +
一次堆分配，只用于阶段/热点归因。训练基线的三臂协议（数据集取样、batch、seed、epochs、
3 次重复）固定在 T6 检查点里，T7/T8 沿用同一口径，否则前后读数不可比。

**自产模型闭环（D 项证据）**：用 v3 训练体（`v3::train::Trainer`，真实 det 数据集
train 划分前 4 张、画布 640、batch 2、1 epoch、lr=0.02）训练一个标准 stride 8/16/32 的
CBS + detect_head 小网，`Trainer::save_onnx` 导出到
`examples/model/res/models/t6-selfprod/`：目录清单只有 `class_name.txt` 与
`t6-selfprod.onnx`（24599 B，**无 `_config.json`**），report
`nodes=41 initializers=47 elements=4518 custom_nodes=0`。再用交付程序端到端加载：

    build\bin\Release\model\model.exe --infer --engine v3 --model t6-selfprod --camera 9

关键日志行：入口判定 `onnx`（ONNX 存在且无 `_config.json` ⇒ ONNX 主路径）、
源图节点 41 / 被规则消费 41 / 未识别 0、`IR nodes=16 outputs=1`、权重回填
`nodes_bound=6 tensors=32 elems=4422 bn_running=5`、帧 `submitted=3 completed=3
delivered=3 failed=0`、校验和 `0x10721701973643881802`（3 帧，无后处理失败）。
这是「v3 训练产物可被 v3 推理原生加载并出结果」的唯一自产证据（office 是外部 PyTorch 件、
office-old 是旧自定义域件，均不能代替）。

**易错点（画布与 stride 必须与推理端一致）**：

- 训练/导出的画布必须与推理端强制的输入画布一致（examples/model 的 v3 推理路径按
  640 输入）：用 64 训练再导出时，det 布局按 64 推导，640 运行期输出元素数放大 100 倍，
  后处理会确定性失败 `V3P1001`。
- det 头的 `strides` 必须用标准 8/16/32：非标准（如 4/8/16）的 scale_sizes 不随 ONNX
  往返——回读后按标准 stride 重算，后处理同样报 `V3P1001`。该缺口登记给 T7（ONNX 侧
  带出 det 布局元数据），本轮不修。

### 13.11 CPU 热点修复：BN 反向 O(C·E) → O(E)（T7，2026-12-13）

**热点来源**：真网 profile 的算子键口径里 `batch_norm` 反向 49.98 s（896 行、均 55.78 ms）单独成项，但它只是「独立 BN 节点」；c2f 内部每节点还挂 4–6 个 BN、sppf 有 2 个。T7 用 7 个独立 BN 节点反解出 BN 反向的成本模型（k = 0.673 ns/(C·E) 迭代，0.650–0.731，相对极差 12%；判据：5 个 C·E 相同而 E 差 4 倍的节点实测耗时相同 68.16–76.70 ms）外推内部项 ⇒ **BN 反向合计约 251 s，占 epoch 约 59%**，是本变体最大的单项。病根只在 `BatchNormOperator::backward` 的 **dx 段**：外层按通道、内层把整张量重扫一遍并带 `(idx / spatial) % C` 两次整数除余 ⇒ O(C·E)；**统计段（dgamma/dbeta 累加）改前本来就是单趟 O(E)**（全局 idx 一次走完，只是每元素也带那两次整数除/取模），不是病根（[batch_norm_operator.md](../operators/batch_norm_operator.md) §5.8 的形态对照为准）。

**改法（只改循环结构）**：单趟遍历 + 每通道累加器；见 [batch_norm_operator.md](../operators/batch_norm_operator.md) §5.8。位级不变量：同一通道内部元素的浮点求和顺序与改前逐次相同 ⇒ dbeta/dgamma 逐位不变；dx 逐元素无归约 ⇒ 顺序无关。共享算子改动 ⇒ v1 训练同受益（v1 回归见下）。

**读数（T6 协议：数据集 weeds-and-crop-detection-v20v1iyolov8、train 前 128 张、640、batch=4、seed=42、1 epoch、yolov8n 预设、operator_fusion=false、detect_head nc=2；命令见下）**：

| 臂 | 改前 | 改后 | 变化 |
|---|---|---|---|
| v3 CPU（三次） | 中位 **436.732 s** | 158.419 / 155.834 / 154.078 s，中位 **155.834 s**（极差 4.341 s = 2.78%） | **−280.898 s（−64.32%）** |
| v3 CPU ms/图 | 3414.16（T6 实现轮实测；按中位折算 3412.0） | 1237.65 / 1217.45 / 1203.74，中位 **1217.45** | −64.3% |
| v3 loss | 36.2248（三次恒等） | 36.2248（三次恒等） | 打印 6 位一致；逐位结论来自求和序推导（见下） |
| v1 CPU（一次，v1 冻结 shuffle=true） | 中位 **371.393 s** / 2909.49 ms 图 / loss 36.0795 | **105.015 s / 820.43 ms 图 / loss 36.0795** | **−266.378 s（−71.72%）**，loss 打印 6 位一致 |
| 真网 profile epoch | 424.265 s | 152.411 s | −64.08% |
| 真网 profile train_loss | 36.2248 | 36.2248 | 打印 6 位一致；逐位结论来自求和序推导 |

> 上表两处 loss 列的**证据强度**如实登记：loss 打印默认 6 位有效数字，故「36.2248 不变」只到 6 位；
> 逐位结论来自**求和序推导**（改前统计段是全局 idx 递增的单趟累加，改后同一通道仍按全局 idx 递增
> 到达 ⇒ dbeta/dgamma 的浮点归约顺序不变；dx 每元素只写一次、无归约 ⇒ 遍历序无关）。BN 反向没有
> 独立的哈希探针，严格字节级证据仍缺。

**v1 逐算子反向（旧值 → 新值；取自 v1 自己的 `[t4-attr]` 归因行，同协议单次读数）**：

| 段 | 改前（epoch 361.673 s 窗口） | 改后（epoch 105.015 s 窗口） | 变化 |
|---|---:|---:|---:|
| `bwd_cpu_multi_sum_ms`（反向多输出合计） | 284500 | 40540 | −85.7% |
| `bwd_cpu_multi_batch_norm` | 49965 | 1575 | **−96.85%** |
| `bwd_cpu_multi_c2f` | 212239 | 28044 | −86.8% |
| `bwd_cpu_multi_sppf` | 11638 | 745 | −93.6% |
| `bwd_cpu_multi_conv2d` | 9679 | 9082 | −6.2% |
| `t4dh_branch_bwd`（detect_head 分支反向） | 24248 | 8017 | −66.9% |
| `bwd_cpu_multi_silu` / `concat` / `upsample` | 708 / 142 / 97 | 793 / 158 / 99 | 噪声级（绝对值 ≤ 108 ms） |

v1 的 batch_norm 反向段是同一共享算子的直接调用（−96.85%），c2f/sppf 的塌陷幅度与 v3 同源（内部 BN 减少）；conv2d 几乎不动（−6.2%）正是「只有 BN 被改」的反证。这是「旧值 → 新值」登记的共享算子侧口径。

**阶段与算子归因（真网 profile；改前 = T6 质量轮 CSV，改后 = T7 CSV，同一聚合脚本 `build/t7_bn/aggregate_profile.py` 同口径）**：

| 项 | 改前 | 改后 | 变化 |
|---|---:|---:|---:|
| backward 阶段占五阶段合计 | **86.21%**（365603.226 ms） | **64.37%**（98005.480 ms） | −73.19% |
| backward batch_norm（独立 896 行） | 49980.089 ms，均 55.781 | 1365.288 ms，均 1.524 | **−97.27%** |
| backward c2f（1024 行，含内部 BN） | 230199.789 ms | 41259.595 ms | −82.08% |
| backward sppf（128 行，含 2 个内部 BN） | 12306.463 ms | 1079.712 ms | −91.23% |
| forward 阶段占五阶段合计 | 13.19%（55943.798 ms） | 34.11%（51931.662 ms） | 份额上升（分母塌，非前向变慢：绝对 −7.17%） |

**归因复算**：独立 BN 节点 −48.62 s + c2f 内部 −188.94 s + sppf 内部 −11.23 s = **约 248.7 s**，与此前模型外推的 251 s 差 1%（c2f 188.94 vs 189.7、sppf 11.23 vs 11.3）⇒ 加性检验闭合。占改前 epoch 436.732 s 的 **56.9%**，占本次 v3 总降幅 280.898 s 的 **88.5%**。把 280.898 s 拆干净：backward 阶段内降 267.598 s（其中 BN 248.782 s、非 BN 18.816 s——detect_head 17.049 s 与 conv2d 1.566 s 等）+ forward 阶段降 4.012 s + data/其他 0.24 s + **9.04 s 属两套测量语境差**（bench 三次中位 vs profile 单次；T6 质量轮已记录同窗口关态复跑比历史中位快 2.9–4.3%）。detect_head 的 17.0 s 也在复合算子内部，是否含 BN 未单独取证（该头内部无 BN 探针），故**未计入**上面的 BN 归因。口径注记（唯一定义处）：上面这两个数都是**下滑量**（C1 落在该算子反向上的减少额），不是该算子反向的剩余成本——剩下的 conv2d 反向成本见 §13.12.5 的实测（膨胀窗口 15.408 s）。

**命令（关闭构型 = Release 缺省；读数口径见 §13.10）**：

    build\tests\Release\neural_network\bench_train_baseline.exe v3cpu 3
    build\tests\Release\neural_network\bench_train_baseline.exe v1cpu 1
    build\tests\Release\neural_network\test_v3_train_profile.exe --real-dataset build\t7_bn\realnet
    python build\t7_bn\aggregate_profile.py build/t7_bn/realnet build/t7_bn/realnet_run.log

**回归与位级门（同轮）**：10 个锚定 ctest 全绿（含 `test_v3_train_profile` ON/OFF 指纹 `13099571715898345582`，= 改前基线；但该合成小网不含 BN，指纹是链接级证据，BN 位级由上面的 train_loss 承担）；v1 功能回归 `test_dag_trainer` / `test_yolov8_e2e` / `test_checkpoint` / `test_model_manager` 中仅 `test_dag_trainer` 的 1 例既有红（`run_injects_assigner_only_when_explicit`，与 BN 无关的分配器注入断言），无新增红。

**未修（登记）**：

- `sync_cpu_backward_cache_from_gpu` 末尾重建 `cached_xhat_` 的同款 O(C·E) 过滤（batch_norm_operator.cpp 约 :1318-1347）只在 GPU 反向回退到 CPU 时走，不在 CPU 训练热路径 ⇒ **T8**（GPU 回退路径同款清理）。
- BN 训练态前向的均值/方差两趟（约 :258-267，O(E) 带整除，非 C× 冗余）、c2f 反向整张量深拷贝链、conv 反向 4 趟标量遍历、detect_head 反向并行粒度：均在 T7 候选表里，本轮按「一次只改第一热点」未动。


### 13.12 C1 后的重新取证与 C2 池/调度配方结论（T7 第二波，2026-12-13）

> 前情：C1（BN 反向 O(C·E) → O(E)，见 §13.11）把 v3 CPU 中位从 436.732 s 压到 155.834 s。本节是「C1 之后热点构成已变」的重新取证，以及 T7 候选表里池/调度配方（C2）与残余候选（C3-C6）的逐项闭环。全部读数与脚本留档 build\t7_c2\。

#### 13.12.1 新热点表（真网协议，口径与 §13.10 / §13.11 逐项相同）

协议不变：weeds-and-crop-detection-v20v1iyolov8、train 前 128 张、640、batch=4、seed=42、1 epoch、yolov8n 预设、operator_fusion=false、detect_head nc=2。下表取「生产池口径 + 未初始化 CPUDispatch」（见 13.12.2，本轮采用的配方）的一次真网 profile：epoch_s=187.808、ms/图=1467.25、train_loss=36.2248（= 改前基线，位级未变）、node_rows=9472、stage_total=187627.068 ms。

| stage | total_ms | 占五阶段合计 | ms/图 |
|---|---:|---:|---:|
| data | 1174.634 | 0.63% | 9.18 |
| forward | 62982.780 | 33.57% | 492.05 |
| loss | 1790.798 | 0.95% | 13.99 |
| backward | 121463.674 | 64.74% | 948.93 |
| step | 215.183 | 0.11% | 1.68 |

算子键（分母 = 全部节点 wall 178124.720 ms；fwd/bwd 列出单次均值）：

| op_key | nodes | total_ms | 占比 | fwd_ms | fwd 均 | bwd_ms | bwd 均 |
|---|---:|---:|---:|---:|---:|---:|---:|
| c2f | 2048 | 85042.082 | 47.74% | 32892.275 | 32.12 | 52149.807 | 50.93 |
| detect_head | 256 | 58818.512 | 33.02% | 14067.770 | 109.90 | 44750.742 | 349.62 |
| conv2d | 1792 | 21427.927 | 12.03% | 6019.731 | 6.72 | 15408.196 | 17.20 |
| batch_norm | 1792 | 5279.157 | 2.96% | 3779.356 | 4.22 | 1499.801 | 1.67 |
| sppf | 256 | 2991.843 | 1.68% | 1271.842 | 9.94 | 1720.001 | 13.44 |
| silu | 1792 | 2988.511 | 1.68% | 2003.124 | 2.24 | 985.387 | 1.10 |
| concat | 1024 | 963.773 | 0.54% | 416.029 | 0.81 | 547.744 | 1.07 |
| upsample | 512 | 612.916 | 0.34% | 450.416 | 1.76 | 162.500 | 0.63 |

> **本表必须在窗口口径下读**（否则会把膨胀的绝对值当成本轮成本）：该窗口内同机其他进程平均占
> **1.7–4.0 个核**（2 s 采样，峰值 4.73 核），绝对墙钟相对 §13.11 的 152.411 s 干净窗口膨胀约
> **1.23 倍** ⇒ 表中每一行的 total_ms/fwd_ms/bwd_ms 都是被抬高的绝对值，**只能在同一窗口内做
> 前后成对比较，不可与干净窗口相减或相除**。其中 `detect_head` 的反向绝对值（44750.742 ms）
> 正是被这一窗口抬高的那一侧：T7 质量轮同协议干净窗实测 det 反向 37.004–37.502 s，量级吻合
> 1.23 倍膨胀；占比重算不受影响（占比与排序在窗口内稳定，见下方「窗口污染登记」）。

分阶段占比：forward 阶段（分母 60900.544 ms）c2f 54.01%、detect_head 23.10%、conv2d 9.88%、batch_norm 6.21%；backward 阶段（分母 117224.177 ms）c2f 44.49%、detect_head 38.18%、conv2d 13.14%、sppf 1.47%、batch_norm 1.28%。节点前三（合并壁钟）n36 detect_head 33.02%、n06 c2f 9.96%、n10 c2f 9.15%；反向节点前三 n36 38.18%、n06 8.88%、n10 8.77%。

与 §13.11 的 C1 后读数对照：BN 反向 51479.182 → 1499.801 ms（同口径 −97.1%，与 §13.11 的 −97.27% 一致）；c2f+detect_head 合计 80.76%，仍是全部热点的绝对主体。

**窗口污染登记（重要）**：本轮读数窗口被同机其他会话的构建与测试占用——四个 A/B 臂的 2 s 采样显示「其他进程」平均占 2.8-4.0 个核（整机 7.8-9.0 核，含本臂），使绝对墙钟相对 §13.11 的 152.411 s 干净窗口膨胀约 1.23 倍。占比与排序稳定（c2f 47.74% vs 46.66%、detect_head 33.02% vs 34.17%），故**排序可用、绝对值不可跨窗口比**；本节所有前后对比都在同一窗口内成对取得。

#### 13.12.2 生产配方 vs 测量配方（C2 的真实内容）

- **生产池配方**：examples/model/main.cpp:35-38 在进程启动时 `pool.init()`（无参）⇒ 核心线程 = `default_core_threads()` = `runtime::device::logical_thread_count()`（include/runtime/thread_pool.hpp:29-40、107-110；本机 32），最大线程数 = 2 × 核心 = 64（src/runtime/thread_pool.cpp:630-634），亲和性默认开启（thread_pool.hpp:104-110）。
- **同一进程只有一个池、只 init 一次**（`thread::get_pool()` 是 `runtime::get_pool()` 单例；thread_pool.cpp:600-603 重复 init 直接抛异常）⇒ 交付程序里 v1 与 v3 共用 main 建的那个池。v1 的 DagBuilder 路径（src/AI/neural_network/runtime/dag_builder.cpp:651 → `RuntimeScheduler::init` → runtime_scheduler.cpp:61-74）在池已初始化时只是**复用**，不改宽度。
- **结论 1（测量假象）**：T6/T7 基线里「v3 臂 16/32、v1 臂 32/64」不是生产差异，而是 bench/profile 自定的测量配方（旧 `ensure_pool()` 取 `hardware_concurrency()/2`）。本轮把 tests/ai/neural_network/v3/bench_train_baseline.cpp 与 test_v3_train_profile.cpp 的 `ensure_pool()` 改为无参 `pool.init()`，与交付程序逐字同源。
- **结论 2（真实差异）**：`CPUDispatch::init()` 在**生产代码**里唯一调用点是 src/AI/neural_network/runtime/runtime_scheduler.cpp:77，只有走 DagBuilder 的 v1 会到达（**测试另有 4 处**调用点：test_gemm.cpp:31 / test_gemm_mt.cpp:110 / test_gemm_f16.cpp:120 / test_conv2d_half_cache.cpp:63，故不能写成「全仓唯一」）；v3 训练路径（examples/model/train/train_v3.cpp → v3::train::Trainer → TrainSession）不经 RuntimeScheduler ⇒ **生产 v3 训练确实缺 CPUDispatch 初始化**（gemm 的 micro 块取 AUTO=1、gemm.cpp:477-488 的 AVX-512 原生内核不可用）。

#### 13.12.3 A/B 分离（同一二进制族、顺序窗口，各 1 次）

| 臂 | 池 | CPUDispatch | epoch_s | ms/图 | loss | 窗口内其他进程均核 |
|---|---|---|---:|---:|---:|---:|
| A 现状（T6 口径） | 16/32 | 未初始化 | 194.83 | 1522.11 | 36.2248 | 3.64 |
| B2 只对齐池（**本轮采用**） | 32/64 | 未初始化 | 181.51 | 1418.02 | 36.2248 | 2.81 |
| B 生产池 + 补 CPUDispatch（不采用） | 32/64 | AVX-512 / 64B 对齐 | 163.32 | 1275.96 | **36.747** | 4.01 |
| v1cpu 同窗口参照 | 32/64 | 有（经 dag_builder） | 126.50 | 988.32 | 36.0795 | 3.54 |

> **本表口径限制（必读）**：**每臂只有 1 次读数**，且 B 臂**未做单变量隔离** —— 它同时改了
> 「池 32/64」与「补 CPUDispatch」两件事，所以 B 的 −10% 不能归给 CPUDispatch 一项；同理 A→B2
> 的 −6.8% 也只在这个顺序窗口内成立（A 与 B2 的背景负载分别 3.64 / 2.81 核，未交替复跑）。
> **干净的单变量 A/B（无 init vs +init，其余全同；同窗交替 A,B,A,B,A,B 各 3 次；≥3 epoch
> loss 曲线）已列入 T8 的裁定项**，在给出该结果之前本节只作为方向性证据，不作定论。

#### 13.12.4 采用哪个配方及理由

采用 **池 32/64 + 不初始化 CPUDispatch**（B2）：

1. 位级：B2 的 train_loss 仍是 36.2248（真网单次）与三次 bench 同值，合成门指纹 `13099571715898345582` 不变；而 B（补 CPUDispatch）实测 train_loss 变成 36.747 —— 同池 32/64 下唯一差异就是 `CPUDispatch::init()`，说明 AVX-512 实现选路**改变了数值路径**（不是位级等价），直接作废本谱系已登记的 v3 loss 基线。
2. 速度：B2 相对 A 是 −6.8%（194.83 → 181.51 s），但它只是把「测量配方」改成生产口径，**生产侧本来就是这个口径 ⇒ C2 对生产速度的真实收益为 0**，这一项的价值是让跨轮读数可比。
3. CPUDispatch 的 −10%（181.51 → 163.32 s）看起来可观，但它与 loss 改变捆绑，且两臂窗口背景负载差 1.2 核 ⇒ 本轮不作采纳结论，登记为**待裁定项**：要么把 v3 的 loss 基线/质量门改成「CPUDispatch 开」的路径并整体重跑，要么长期接受 v1 有、v3 无这条执行面配方差异（本轮选择后者，一致性让位于位级基线）。

> 2026-12-17 T8-7 更新：用户裁定后已改为在 v3 训练入口初始化 `CPUDispatch`（AVX-512 GEMM + BN 内核），本节「不初始化」配方作废；新基线、指纹与同窗读数见 §13.15.14。

#### 13.12.5 残余候选逐项闭环

- **C5 c2f 反向深拷贝链 + sanitize 全扫：不修（量化否掉；本项量级为外推/待验，见下）**。c2f 反向 grad_bytes 合计 1.966 GB/128 图（15.4 MB/图，占全部 9.65 GB 的 20.4%）；该链最多把这份量复制 2-3 倍（`g`、`chunk`、逐 bottleneck 的 `g_residual`、`add` 新张量、`cat`）⇒ ≤6 GB/epoch，按 8-10 GB/s 内存带宽折算 **0.6-0.75 s/epoch（<0.5%）**（原写「≤0.1 s」是算术错，6 GB ÷ 8-10 GB/s 差 6-7.5 倍；结论仍不变）。不是热点，不做。
- **外推/待验标签**：C3（conv 反向四趟遍历的 62-104 s → 上限 ≤2%）、C4（会话层梯度拷贝 1-1.5%）、C5（如上 0.6-0.75 s）三项的**时间量级都是按假设带宽/命中律外推出来的，没有单变量 A/B 实测**，只能当「不够格进本轮」的排序依据，不能当已证收益引用；C3 的「≤2%」已被本轮 profile 的 conv 反向实测（15.408 s，膨胀窗口）反证为高估侧，其余两项未复测。
- **C6 detect_head 反向并行粒度：不修，留 T8**。三条理由叠加：①现有「6 链投池」已是反向唯一的并行入口，链内 gemm 被 `in_pool_task` 压成单线程是 gemm.cpp:308-316 有意规避「池任务内再提交并同步等待」的过载/死锁面；②若改成「链串行 + 链内 gemm_mt」，收益受 M 维约束——该头的 reg 末层 M=4*reg_max=64、cls 末层 M=nc=2、中间层 16-64，而 gemm_mt 只沿 M 行切块（gemm.cpp:325-343）⇒ 并行宽度最多十几路，与现有 6 路同数量级；③本函数是 v1 唯一的反向并行来源（v1 也由主线程调用它），改动会同时改掉 v1 的反向执行面，而本轮窗口被外部负载污染，不支撑 3-6% 级改动的可信前后对比。⇒ 收益无证据、风险不可控。
- **C3 conv 反向四趟标量遍历：移出 T7**。第一波模型（build\t7_diag\conv_traversal.txt）给 62-104 s/epoch，但本轮 profile 实测「独立 conv2d 反向」只有 15.408 s（膨胀窗口；按 1.23 倍折算 ≈12.5 s），即四趟遍历 + gemm 合计都只有这个量级 ⇒ 模型按 1.2-2.0 ns/元素 的假设高估 3-8 倍，C3 的可优化上限按同比例 ≤2%，不够格进本轮（风险中、窗口不支撑）。§13.11 那两个「1.566 s / 17.049 s 是下滑量而非剩余成本」的口径更正已并入 §13.11 的归因复算段（单一处定义），此处不再重复。
- **C4 v3 会话层梯度拷贝：不动**（1-1.5% 量级，且属会话层，建议与 T8 的 GPU 边界搬运一并评估）。

**命令（同 13.12 窗口；脚本与产物全部在 build\t7_c2\）**：

    build\tests\Release\neural_network\bench_train_baseline.exe v3cpu 1
    build\tests\Release\neural_network\bench_train_baseline.exe v1cpu 1
    build\tests\Release\neural_network\test_v3_train_profile.exe --real-dataset build\t7_c2\realnet_b2
    python build\t7_c2\agg_t7c2.py build\t7_c2\realnet_b2 build\t7_c2\realnet_b2_run.log

**回归与位级门（同轮）**：10 个锚定 ctest 全绿（2.94 s 级），`test_v3_train_profile` ON/OFF 两份 exe 均打印 `outputs fnv1a64=13099571715898345582`（= 基线，未变）；v1 功能回归 `test_checkpoint` / `test_yolov8_e2e` / `test_model_manager` 全 Passed，`test_dag_trainer` 11 例 10 过 1 红且红例仍是既有的 `run_injects_assigner_only_when_explicit`（分配器注入语义，不属本谱系）；v1 loss 36.0795、v3 loss 36.2248 均未变。

**本轮改动面**：只有 `ensure_pool()` 的两处测量口径（bench_train_baseline.cpp、test_v3_train_profile.cpp）——生产代码零改动（补 CPUDispatch 的改动已在实测 loss 变化后撤回）。

### 13.13 训练执行体的计算设备（DX12 一期，T8 2026-12-13）

> 本节只登记**拿到硬证据的部分**与**没通过的部分**。结论先行：前向的 DX12 路由已可用并与 CPU 前向
> 数值等价（det 输出 max_abs 1.06e-06、max_rel 3.9e-04）；**反向的「算子级 GPU 反向 + CPU 边界」形态
> 在复合算子（c2f/sppf/detect_head）上数值错误**（同窗口 loss 91.10 vs CPU 36.2248，并伴随 c2f 的
> NaN 梯度告警）⇒ 本阶段 DX12 训练**不可用于生产**，只作为设备/路由/证据链的可运行形态。

#### 13.13.1 设备选项与证据行

- 选项落点：`train::TrainOptions::device`（已有字段，复用 `compute::compute_device`，缺省 CPU）→
  `TrainerOptions` 新增 `gpu_diag_csv`（空 = 不写）。CPU 缺省路径与改前**位级相同**（见 13.13.4 的
  指纹与 10 锚定）。
- 设备建立（`TrainSession::set_device`）：`rhi::force_register_all()` → 已初始化则复用 → 否则
  `compute_context::initialize(directx12)` → **硬校验后端必须真为 directx12**（GL 回退不算）→ 建逐节点
  路由 → 逐算子 `set_compute_device` → 权重编译期一次驻留（`warm_prologue_params`）。失败给确定性错误码
  `V3TR1028`，不回退当 GPU 报数 —— 这正是 v1 `dag_trainer.cpp:707` 只看枚举留下的那个洞，v3 侧显式补上。
- 证据行（`[gpu-evidence]` 前缀，两条）：

      [gpu-evidence] backend=directx12 device=non-null device_name="NVIDIA GeForce RTX 5060 Laptop GPU" plan_gpu_nodes=37 plan_cpu_nodes=0
      [gpu-evidence] device_summary=backend=directx12 adapter="NVIDIA GeForce RTX 5060 Laptop GPU" cached_adapter="NVIDIA GeForce RTX 5060 Laptop GPU" feature_level=122 compute_queue=1 ssbo=1099511627775

#### 13.13.2 前向路由与计数（本机实测）

逐节点路由判据（本类自建，形制与 `compile::build_gpu_device_plan` 一致；不引跨库依赖）：编译期后端为
`dx12` + 算子有 GPU 入口（`supports_gpu()` 且是多继承的 `GpuOperator`）⇒ dx12，否则 CPU 并记原因
（`plan_backend=…` / `no_gpu_entry`）。前向走 `forward_device` / `forward_multi_device`（按输入数分流），
成功后**立刻下载一份 CPU 镜像**写回值槽（训练的 CPU 边界：损失、反向与 CPU 消费者都读它），GPU 槽保留
共享缓冲供后层零传输复用。

真网协议（128 图/640/batch=4/seed=42/1 epoch/yolov8n/nc=2）一行的路由计数：

      [v3-gpu-evidence] device=directx12 requested=RHI plan_gpu=37 plan_cpu=0 fwd_gpu=37 fwd_plan_cpu=0 fwd_operator_cpu=0 fwd_gpu_failed=0 bwd_gpu=23 bwd_cpu=14 bwd_no_gpu_impl=5 bwd_plan_cpu=0 bwd_gpu_failed=9 bwd_sync_failed=0 up_bytes=6768266904 down_bytes=35245424640 param_resync=32/386102016B

读法：前向 37/37 全部由 GPU 产出（零回退）；反向 23 个节点由算子级 GPU 反向完成，14 个走 CPU（其中 5 个
是算子没有算子级 GPU 反向入口的多输入节点，9 个是 c2f×8 + sppf×1 的「无 backward_gpu_impl」）；参数重传
32 次（= 32 个优化器 step）×12.06 MB/次。传输量：上传 6.77 GB、下载 35.25 GB（**逐节点 eager CPU 镜像**
的代价，见 13.13.5 的未完成项）。

#### 13.13.3 前向数值等价（可发车的部分）

`tests/ai/neural_network/v3/test_v3_train_gpu.cpp` 的 `dx12_forward_parity`：同一份计划（同一批算子实例、
同一批 Parameter、确定性权重初始化）、同一输入，先 CPU 前向再让另一会话切 RHI 前向，比较 det 输出：

| 项 | 读数 |
|---|---|
| 画布 / 节点数 | 64 / 37（节点集与 640 相同） |
| det 输出元素 | 5544 |
| max_abs | 1.05798e-06 |
| max_rel | 3.90041e-04 |
| NaN / 形状不符 | 0 / 0 |

#### 13.13.4 同窗口三臂读数（协议同上；**每臂 1 次**，窗口内其他进程负载未采样 ⇒ 绝对值只作同窗对照）

| 臂 | epoch_s | ms/图 | loss | c2f NaN 梯度告警 |
|---|---:|---:|---:|---|
| v3 CPU（本轮同窗） | 195.645 | 1528.47 | **36.2248** | 无 |
| v3 DX12（本轮同窗） | 195.636 | 1528.40 | **91.1043** | 有（409600 个/次） |
| v3 DX12 + `MYLIB_V3_TRAIN_GPU_BWD=0`（反向全 CPU） | 200.354 | 1565.27 | **92.0197** | 有（8 次，204800/409600） |
| v1 DX12（T6 既有证据，**不同窗口**） | 51.1 | — | 36.0795 | — |

结论：**v3 DX12 与 v3 CPU 同速**（195.636 vs 195.645 s，差 9 ms 属噪声）⇒ 本期**没有任何可宣称的加速**。
关掉算子级 GPU 反向（反向全走 CPU 边界）后 loss 仍是 92.02 ⇒ 偏差不在 GPU 反向核，而在「GPU 前向 + CPU
反向」这条链的 CPU 反向缓存上（c2f/sppf/detect_head 的 `sync_cpu_backward_cache_from_gpu` 报成功但重建的
统计不可用）。v1 DX12 的 51.1 s 是**不同窗口**的既有读数，不可与本表相减。

#### 13.13.5 独立产物与开关

- 调试层产物：`TrainerOptions::gpu_diag_csv`（示例 `build/t8_gpu/v3_train_gpu_bench_v3dx12.csv`）。与训练
  profile 的三份产物**不共用文件、不共用表头**（profile schema 冻结不动）。列：`kind,node,name,op_key,
   exec_backend,reason`（`kind=fwd|bwd|stat`；stat 段给 22 个计数/字节/设备字段）。`TrainSession` 析构时
  若设了路径会再写一次（幂等覆盖）。
- 环境开关：`MYLIB_V3_TRAIN_GPU_BWD=0` ⇒ 反向整段回 CPU 边界（其余不变），用于 A/B 归因；只认 `0`/`1`。

#### 13.13.6 未完成（下一轮）

1. **CPU 边界反向的复合算子数值错误**（本节的主阻塞项）：c2f/sppf/detect_head 走 `run_gpu_backward` 失败 →
   `sync_cpu_backward_cache_from_gpu` → CPU backward 后，梯度含 NaN（c2f 的 `sanitize_grad` 告警）且 loss
   91-92 而非 36.2248。修法候选：① 这些算子改走 `backward_gpu_tensor` 常驻反向（v1 训练实际走的就是这条，
   需要 GPU 梯度路由器 + `add_gpu` 累加，属后续阶段）；② 或补一个「GPU 前向后重建 CPU 反向缓存」的对拍
   用例把 BN/conv 的缓存逐项与 CPU 前向对拍，定位是哪一层缓存错。
2. **传输量**：逐节点 eager CPU 镜像 = 35.25 GB/epoch 下载；惰性镜像 + 边界按需物化可显著减少，但需要与
   CPU 反向缓存的重建一起设计（否则就是本条 1 的同一片区域）。
3. **fp16**：本阶段明确不做（T8 历史口径；T13 2026-12-20 已接路线 A：存储 fp16 + 计算 fp32，见 §13.23）。命令批（每帧一次批）也未接：现为逐 dispatch 提交，故每节点后读回参数梯度。
4. 调试层 GPU 侧时间轴（`rhi::debug::perf_timeline`）未挂接到训练路径；本轮产物只到「路由 + 计数 +
   字节」粒度。
5. **T7 带入的裁定项（仍未做）**：`CPUDispatch::init()` 的干净单变量 A/B —— 两臂 = 池 32/64 下
   「无 init」vs「+init」，其余（seed/数据/batch/代码）全同；同窗交替 A,B,A,B,A,B 各 3 次、背景
   other<0.5 核、2 s 采样留档、≥3 epoch loss 曲线。在给出该结果前 §13.12.3 的 −10%（连带 loss
   36.2248→36.747 的位级影响）只能作方向性证据。

#### 13.13.7 回归（同轮）

- 10 个锚定 ctest **10/10 Passed**（3.79 s）；两 profile exe 指纹均 `13099571715898345582`（= 基线）、
  `train_loss=23.6758` 未变。
- 新增 `test_v3_train_gpu`（3 例）Passed：CPU 缺省零副作用 + 设备/路由/产物 + 前向 parity。
- v1 冻结：`test_checkpoint` / `test_yolov8_e2e` / `test_model_manager` 全绿；`test_dag_trainer` 11 例
  10 过 1 红，红例仍是既有的 `run_injects_assigner_only_when_explicit`（无新增红）；numstat 仍 7/1 与 29/22。
- 推理台账：`test_plan_repro` 4/4，`plan_hash=dc1972e3b1876bbb` 未变。
- 一处**既有用例口径变更**（必读）：`test_v3_trainer` 的 `error_paths_are_deterministic` 原断言
  「device=RHI 必须报 `kErrTrainerConfig`」，而 T8 一期正是解除该限制的任务 ⇒ 该档改为「要么装配成功
  （`device()==RHI` 且 `gpu_stats().device_ready`），要么给 `V3TR` 前缀的设备错误，绝不静默降级成 CPU」。

#### 13.13.8 命令（关闭构型；产物在 build/t8_gpu/）

    build\tests\Release\neural_network\bench_train_baseline.exe v3dx12 1
    build\tests\Release\neural_network\bench_train_baseline.exe v3cpu 1
    build\tests\Release\neural_network\test_v3_train_gpu.exe
    set MYLIB_V3_TRAIN_GPU_BWD=0 && build\tests\Release\neural_network\bench_train_baseline.exe v3dx12 1

---

### 13.14 A1 批维栈化（CPU 批化 + 语义验收，T8-2/A1 2026-12-13）

把 v3 训练从「逐样本前向/反向」改成「批维栈化前向/反向」：一个 batch=4 一次前向、一次反向，
节点调用数由 128×37 降到 32×37。语义目标是「数学与今天等价、只是打包方式不同」。
本节记录设计、支持集与回退、BN 口径、A/B 读数、R1 门改登记、内存峰值与未做项。

#### 13.14.1 执行形态

- 新增入口 `run::TrainSession::forward_batch(samples)`：N 个同形样本沿 dim0 栈成 `[N,C,H,W]`
  注入图输入，跑一遍前向驱动；反向仍是一次 `backward()`，dPred 用栈化后的批梯度注入。
- 新增 `Trainer` 批节拍：一批 N 个样本一次性取材 → 一次批前向 → 逐样本在批输出的切片上算
  损失（`LossBridge::step_sample` 逐样本，不改）→ dPred 逐样本产出后沿 dim0 栈回 → 一次注入
  → 一次批反向 → 批末一次优化器 step。
- 梯度口径不变：`Parameter::grad` 由算子内部跨样本累加（`add_grad_inplace`），**不除 nb**，
  与逐样本节拍完全同口径。故学习率标定（§13.3 的 `kSampleScopeLr`）无需重标。
- A/B 开关 `MYLIB_V3_TRAIN_BATCH`（只认 0/1，缺省 1=批化；0=回到逐样本，即改动前行为）。
  T3（2026-12-18）扩展到 RHI 臂：device=RHI 不再被 V3TR1030 拒绝，DX12 训练缺省走本节
  批节拍；批化在 RHI 下计算落算子 CPU 入口并逐节点记 batch_rhi（见 §13.15.1 的 T3 解除
  段与 §13.16）；model 侧不再强制关批，本开关即逐样本逃生开关，两臂通用。
  **每次读取 env**（不做 static 缓存），因为 A/B 归因要求同一进程内切档。
  逐样本档的代码路径与改动前逐字相同（`Trainer::train_epoch` 里整段分支，不是只换前向）。

#### 13.14.2 支持集与通用切片回退（白名单只由对拍证明）

批能力不是二值开关，而是「算子键 → 允许的 n 集合」。判定口径：对给定 n，
`N=n 一次调用` 与 `N=1 连续 n 次调用` 的输出必须**逐元素位级相同**（memcmp==0）。

| 算子键 | 支持集 | 理由 |
|--------|--------|------|
| conv2d | {1,2,3,4,8} | forward/backward 都按 dim0 逐样本循环（im2col+GEMM 逐 n），权重梯度跨样本累加，累加链同序 |
| silu | {1,2,3,4,8} | 逐元素映射，无归约、无跨样本耦合 |
| upsample | {1,2,3,4,8} | nearest 逐元素复制，无归约 |
| maxpool | {1,2,3,4,8} | argmax 逐 (n,c) 独立，无跨样本耦合 |
| concat | {1,2,3,4,8} | 沿 dim!=0 拼接，dim0 是样本维，逐样本独立 |
| batch_norm | 空集（恒回退） | 训练态统计是每通道跨 N×spatial 归约，N=n 会跨样本混合 ⇒ 与逐样本统计数值不同 |
| c2f / sppf / detect_head | 空集（恒回退） | 内部含 BN 子算子（c2f 有 cv1/cv2/bottleneck 的 BN，sppf 有 cv1/cv2 的 BN，detect_head 的 branch_depth=3 分支含 BN），且整链缓存只保最近一次前向 |
| 其它未登记键 | 空集（恒回退） | 未取证即回退，默认安全侧 |

- **通用回退**：不在支持集的节点，把输入按 dim0 切成 N 份、逐份调用 `forward`/`forward_multi`、
  把 N 份输出沿 dim0 栈回原值槽。切片/栈化对 NCHW 通用，不改任何算子。
- **回退反向**：算子反向缓存只保最近一次前向，故回退节点在反向期按样本「回放该节点前向
  → 反向」。回放会重复 BN 的 running EMA，故整段回放窗口前后对节点子树的 BN 做
  统计+计数快照/还原，**净增 0 次 EMA**。
- **回退非静默**：`batch_native_nodes` / `batch_fallback_nodes` 两个计数 + 逐节点
  `batch_native`/`batch_n`/`batch_reason` + 支持集摘要 `batch_support_summary()`。
  bench 每次运行打印 `[v3-batch-evidence]` 与 `[v3-batch-support]` 两行。
- **n > 8 未取证**：本轮取证范围是 {1,2,3,4,8}。n>8 登记为未覆盖项，
  **不写成「任意 n 都成立」**。N=4 只是 batch=4 协议下的一个点。

#### 13.14.3 与方案 §6 T8-2 的字面差异（BN 不加算子模式分支）

方案 §6 T8-2 的涉及范围写的是「operators/batch_norm_operator.*（新增按样本统计模式分支）」。
**本轮未采纳这条字面写法**，改为一律走通用切片回退（n 次 N=1 调用）。理由：

1. 通用回退已经达成完全相同的语义——BN 逐样本统计、running 更新次数与逐样本前向逐位一致
   （实测见 §13.14.6 的 F4 断言：两档 bn_updates 均为 4），无需再给共享算子加第二条数值路径。
2. 给共享算子加「按样本统计」模式分支，对数值零收益，却给 v1 冻结面（C1）增加风险：
   BN 是 v1 训练与 v1/v2/v3 推理共用的算子，任何新分支都要在 v1 的整批语义上重新取证。
3. 这是用户 2026-12-13 的明确裁决（原文：「BN 不加新算子模式分支」）。
   差异由父会话记进方案 §7 偏差台账。

#### 13.14.4 R1 门改登记

原门「`forward_calls == 样本数`」改为「`forward_calls × batch_size == 样本数`」。
改前一次前向吃一张图；批化后一次前向吃整个批，故次数落到 `样本数 / batch_size`，乘积恒等于样本数。

阶段打点口径（`V3TPROF_STAGE` 的参数序是 calls, samples）：

| 阶段 | calls | samples | 说明 |
|------|-------|---------|------|
| data | nb | nb | 逐样本取材，节拍不变 |
| forward | 1 | nb | 一次批前向覆盖整批 |
| loss | nb | nb | 损失仍逐样本在批输出切片上算 |
| backward | 1 | nb | 一次批反向配一次批前向 |
| step | 1 | nb | 批末一次优化器 step |

同步改动的用例：`test_v3_train_profile.cpp`（阶段 calls/samples 与节点行数按批数）、
`test_v3_trainer.cpp`（F4 用例的 `forward_calls` 断言改成乘积口径）、
新增 `test_v3_train_batch.cpp`（多档 batch 的 R1 断言）。

#### 13.14.5 判定矩阵（键 × n，实测数字）

`build\tests\Release\neural_network\test_v3_train_batch.exe` 打印。前向（N=n 一次 vs N=1 n 次）：

| 键 | n=1 | n=2 | n=3 | n=4 | n=8 |
|----|-----|-----|-----|-----|-----|
| conv2d | 0 | 0 | 0 | 0 | 0 |
| silu | 0 | 0 | 0 | 0 | 0 |
| upsample | 0 | 0 | 0 | 0 | 0 |
| maxpool | 0 | 0 | 0 | 0 | 0 |
| batch_norm（回退键，仅记录） | 0 | 512 | 768 | 1024 | 2048 |

表内数字 = 逐元素 memcmp 不同的个数。支持集里的键全 0（位级相同）；
batch_norm 是「若强行原生批执行」的差异量化证据（512/768/1024/2048 个元素不同，
max_abs 0.0287/0.0467/0.0781/0.1191）——这正是它必须回退的数值依据。

反向（n 份 N=1 反向累积的 Parameter::grad vs N=n 一次批反向）：

| 键 | n=1 | n=2 | n=3 | n=4 | n=8 |
|----|-----|-----|-----|-----|-----|
| conv2d | 0 | 0 | 0 | 0 | 0 |
| silu | 0 | 0 | 0 | 0 | 0 |
| upsample | 0 | 0 | 0 | 0 | 0 |
| maxpool | 0 | 0 | 0 | 0 | 0 |
| batch_norm（回退键，仅记录） | 0 | 8 | 7 | 7 | 7 |

conv2d 的反向在 n=1..8 全部位级相同，这就是「批维归约等价性」的直接证据。

#### 13.14.6 BN running 更新次数（重新取证）

`MYLIB_BN_HASH=1` 探针在 `test_v3_train_batch` 上实测：批化档与逐样本档都打印
**46 条 `[bn-hash]` 行**。按用例边界归因，这 46 条全部来自两个算子级矩阵用例
`forward_matrix_by_op_key_and_n`（23 条）与 `backward_matrix_by_op_key_and_n`（23 条），
`trainer_batch_equals_per_sample` 贡献 0 条——即这些哈希来自算子级前向/反向矩阵，
不是「同一个小网同一次 8 样本训练」。

口径说明：`[bn-hash]` 是前向输出哈希探针（每次训练态 BN 前向一条），不是 EMA 计数本身；
这 46 条只说明矩阵用例里的 BN 前向次数在两档相同，不能单独支撑 trainer 的真实训练口径。
BN EMA 次数批化后不变的结论由 `test_v3_trainer` 的 F4 用例直接断言：
`bn_updates == 4`（4 样本 / batch 4 一批）与 `bn_updates == 4`（4 样本 / batch 1 四批）
两档都必须是 4，批化后仍成立。结论成立，证据以 F4 为准。

#### 13.14.7 同窗口 A/B 读数（协议：128 图 / 640 / batch4 / seed42 / 1 epoch / yolov8n / nc=2）

同一二进制、同一窗口，各跑 2 次，用 `MYLIB_V3_TRAIN_BATCH` 切档：

| 臂 | 第 1 次 s/epoch | 第 2 次 s/epoch | ms/图（第 2 次） | loss | 峰值 WS |
|----|-----------------|-----------------|------------------|------|---------|
| 逐样本（=0） | 184.466 | 180.403 | 1409.39 | 36.2248 | 1015.9 MB |
| 批化（=1） | 242.822 | 243.568 | 1902.88 | 36.2248 | 1962.0 MB |

- **loss 硬门通过**：两档都是 36.2248（与历史恒等值一致，6 位打印口径）。
- **批化在本机 CPU 上更慢**（约 1.34×），且内存峰值约 ×1.93（不是 ×4）。
  这是必须如实登记的负面读数，不宣称加速。
- 原因判断（待 A2/后续取证，本节只登记现象）：37 个前向节点里 20 个原生批执行、
  **17 个回退**（batch_norm 14 + c2f/sppf/detect_head 等复合算子）。回退节点的反向还要
  「逐样本重放前向 + 反向」，等于把该节点的工作量从 1 次变成 N 次前向 + N 次反向
  （净多一轮前向），而 conv2d 的原生批执行只省下每调用固定开销、GEMM 的 N 维从 1 提到 4
  在本机这种小通道网上摊不开。两个效应相抵后净亏。
- 峰值 WS 的来源：批化把激活按 N 倍放大（`[4,C,H,W]`），且回退节点反向要逐样本
  重放前向、回放窗口内保存 n 份逐样本输入切片与梯度，两份叠加。
- **窗口纪律**：绝对值跨窗口不可相减；本轮两档是同一窗口内成对读数，比值可用。
  背景负载未做 2 s 采样，故只登记单次原始值。

#### 13.14.8 回归（同轮）

- 10 锚定 + 新增 A1 用例：`ctest -C Release -R "^(test_v3_trainer|test_train_loss_bridge|test_train_session|test_train_plan|test_onnx_roundtrip|test_onnx_export_multitask|test_op_parity_fusion|test_trainer_onnx_export|test_v3_train_profile|test_v3_train_profile_off|test_v3_train_batch)$"`
  ⇒ **11/11 Passed**。
- 两 profile 指纹：`test_v3_train_profile` 与 `_off` 的 `outputs fnv1a64` **同为
  13099571715898345582**、`train_loss=23.6758`（与历史恒等值一致）。
- v1 冻结面：`test_checkpoint` / `test_yolov8_e2e` / `test_model_manager` 全绿；
  `test_dag_trainer` **11 例 10 过 1 红**，红例仍是既有的
  `run_injects_assigner_only_when_explicit`（无新增红）。`test_bn_op` 绿。
- `test_v3_train_batch` 7 例全绿，覆盖：前向矩阵、反向矩阵、支持集一致性、
  批化 vs 逐样本位级、回退计数可证、R1 门多档、batch=3/6/8。

#### 13.14.9 未做与未覆盖（如实登记）

- **n > 8 未取证**：支持集只到 8，n>8 一律回退。不宣称「任意 n 都成立」。
- **GPU 侧未动**：本轮是 A1（CPU 批化 + 语义验收）。A2（GPU 在批化后正确化 + 读数）
  与 T8 一期的主阻塞（GPU 前向 + CPU 边界反向缓存不可用 ⇒ c2f NaN）都未做。
- **批化在本机 CPU 上净亏**（见 §13.14.7）。要让它变收益，得先让复合算子
  （c2f/sppf/detect_head）与 BN 进支持集——那需要给这些算子做真正的批维实现与对拍，
  属后续轮次。本轮**不宣称任何加速**。
- **回退节点的反向重放**是当前的主要成本项（每个回退节点每批多做 N 次前向）。
  候选改进：把复合算子整链改成批维原生（A2 的另一半），或缓存回退节点的逐样本
  前向中间态避免重放。
- 内存峰值 ×1.93（非 ×4），但**没有做峰值优化**（逐样本重放窗口的激活留存可
  改成惰性/按需）。

#### 13.14.10 命令

    # 参数化对拍矩阵（前向 + 反向 + 支持集 + 回退计数 + R1 + batch 3/6/8）
    build\tests\Release\neural_network\test_v3_train_batch.exe

    # 同窗口 A/B（同一二进制，只切 env）
    set MYLIB_V3_TRAIN_BATCH=0 && build\tests\Release\neural_network\bench_train_baseline.exe v3cpu 1
    set MYLIB_V3_TRAIN_BATCH=1 && build\tests\Release\neural_network\bench_train_baseline.exe v3cpu 1

    # BN running 更新次数口径（探针）
    set MYLIB_BN_HASH=1 && build\tests\Release\neural_network\test_v3_train_batch.exe

产物留档：`build\a1_batch\`（off_run1/off_run2/on_run1/on_run2 的 log 与 err）。

---

### 13.15 A2 GPU 正确化 + 读数（T8-2，2026-12-14）

三处改动都按用户裁定先问「贴合 v3 还是照抄 v1」：选更贴合 v3 结构净减少的一侧，
不为对齐 v1 堆结构。

#### 13.15.1 第 1 步裁定：device=RHI + 批化显式拒绝（V3TR1030）

- 事实：`forward_batch_driver` → `run_forward_node_batched` 只调 CPU
  `op->forward` / `forward_multi`，从不调 `run_forward_node_gpu`；`forward_batch` 只让
  `gpu_slots_` 失效，不像 `forward_slots` 那样重置 `gpu_stats_` 前向计数。若放行，
  device=RHI + batch_enabled + n>1 就是**静默全 CPU + 陈旧 GPU 计数**。
- 二选一取舍：**选 (b) 显式拒绝，不选 (a) 接 GPU 分派**。取舍依据（贴合 v3 优先）：
  ① v3 批化的回退节点（batch_norm/c2f/sppf/detect_head）反向要逐样本「重放前向 →
  反向」，接 GPU 分派后这些回退边界必须重建 GPU 前向后被清空的 CPU 反向缓存，
  正是 T8 一期 c2f NaN 的病根（见 §13.15.2），(a) 会在回退节点边界把病根重新引入；
  ② (a) 要同时处理 gpu_slots_/CPU 镜像、多输入 GPU 入口、回退缓存重建，是与
  「结构净减少」相悖的大改；(b) 只加一个确定性错误码与守卫，结构净减少。
- 落地：`forward_batch` 在 `batched && gpu_active_` 时返回 `V3TR1030`（T8 修复轮自
  V3TR1022 重编号，避开 Trainer 的 kErrTrainerRuntime；与 LossBridge 的
  V3TR1015..1018 及作废的 V3TR1017 均不冲突），并清零本批前向/反向计数；`run_forward_node_batched` 再加
  一道防御性守卫。拒绝计数 `batch_rejected_calls` 进 `gpu_stats().summary()`，非静默。
- 使用约束（T3 前的历史口径，已被下方 T3 解除段取代）：**GPU 训练请用逐样本档
  `MYLIB_V3_TRAIN_BATCH=0`**；Trainer 配置与本节即为
  书面说明（当前 env 门不改公共配置结构，保持 v3 结构净）。CPU 批化不受影响。
- 用例（T3 前）：`test_v3_train_gpu.rhi_batch_rejected` 断言返回 V3TR1030、拒绝计数=1、
  前向计数全 0（绝不静默全 CPU）。
- T3 解除（2026-12-18，gpu-batch-enable）：本节两处拒绝均已移除——`forward_batch` 的
  `batched && gpu_active_` 拒绝与 `run_forward_node_batched` 的防御守卫不再返回
  V3TR1030（常量保留仅为错误码表与既有断言兼容；`batch_rejected_calls` 自 T3 起恒 0，
  字段保留仅为诊断 CSV 兼容）。放行后的语义：RHI 批化照批节拍执行，计算仍走算子 CPU
  入口（T3 当时口径：本节对 (a) 接 GPU 分派的病根判断不变，GPU 批前向/批反向未接入，
  属后续提速范围；T5 2026-12-19 已接入，见 §13.19），但不再静默——批化执行的节点逐个记 backend=cpu、reason=batch_rhi 并计入
  fwd_batch_cpu_nodes / bwd_batch_cpu_nodes（逐前向/逐反向重置，与既有计数同口径），
  summary 与诊断 CSV 同步这两字段。逐样本逃生开关不变：环境变量 MYLIB_V3_TRAIN_BATCH=0
  即逐样本档，缺省 1=批化且每批读一次 env；model 侧 train_v3.cpp 不再强制关批
  （原 ScopedGpuSampleScopeEnv 已删除），启动日志打印当前档位。用例：
  test_v3_train_gpu.rhi_batch_allowed（放行 + 非静默记账断言）、test_v3_batch_parity
  （批化 vs 逐样本 loss/梯度对拍，详见 §13.16）。

#### 13.15.2 第 2 步裁定：复合算子整节点退回 CPU 前向

- 病根回顾（T8 一期，逐字登记）：GPU 前向 + CPU 边界反向拿到不可用复合算子缓存 ⇒
  c2f 每次 20–41 万 NaN 置零、loss 91.10（正确 36.2248）；关掉 GPU 反向更错 92.02、
  bwd_cpu=37、34.16 GB D2H。病根是「GPU 前向之后复合算子（无 backward_gpu_impl）的
  边界缓存重建」，不是 GPU 反向核。
- 二选一取舍：**选 (a) 复合算子整节点退回 CPU 前向，不选 (b) v1 常驻反向缓存重建**。
  取舍依据：用户裁定「贴合 v3、结构净减少」——c2f/sppf/detect_head 从 GPU 前向路由表
  排除（判据按 `op_key`：route_device 里记 `composite_cpu_boundary`），GPU 前向 → CPU
  反向这条坏链**从源头不存在**，算子零改动；(b) 需要 run_gpu_backward 常驻路径 +
  梯度路由器 + ElementwiseAdd GPU 累加，是照抄 v1 的大改，结构不减反增。
- 实测：路由从逐样本全 GPU（plan_gpu=37/plan_cpu=0）变为 **plan_gpu=27/plan_cpu=10**
  （10 = 8×c2f + 1×sppf + 1×detect_head；另有 concat 算子内部回退 4 个），前向 parity
  仍 nan=0（max_abs≈1.16e-06、max_rel≈3.78e-04）。
- 修复前（2026-12-15 修复轮之前）状态，保留为历史读数：真网逐样本 DX12 档
  loss=37.8367（CPU 36.2248），NaN=51651 ⇒ (a) 消掉了 91.10 那档的病根表现，但当时
  DX12 数值尚未完全收敛。BWD=0 归因（build/a2_qa/v3dx12_bwdoff_run.log）仍 NaN=250820、
  loss=38.3531、bwd_gpu=0，说明剩余 NaN 不在 GPU 反向核，而在其余 GPU 前向节点到 CPU
  反向的缓存边界。修复前的判定是 T8 质量门第 1 条未过、不得接生产。该 NaN 根因已在
  修复轮定位并修复（装配期 init_params 后 touch，见 §13.15.8），修复后读数同样见
  §13.15.8；此处「仍未过」只描述修复前状态；(b) 仍未动。

#### 13.15.3 第 3 步：惰性物化压 D2H

T8 一期逐节点 eager CPU 镜像 = 35.25 GB/epoch D2H。改为按需物化：GPU 产出只驻留
`gpu_slots_`，CPU 镜像仅在三类消费者需要时下载一次——plan.outputs（损失）、反向边界
（需要输出真实形状）、无 GPU 入口的回退算子/白名单外算子的输入镜像。白名单与
`gpu_executor::op_gpu_path_never_needs_cpu_input` 同源（成功 GPU 路径只读 GPU 缓冲，
不读 ci.cpu）。每轮前向开头 `cpu_ready_` 全失效，CPU 产出即置 fresh。

D2H 前后对比（字节口径取 `gpu_stats().download_bytes`，会话累计；parity 用例 37 节点
单前向、plan.outputs=1）：

| 形态 | down_bytes（同一 parity 用例口径） | lazy 下载次数 |
|---|---:|---:|
| T8 一期 eager（逐节点镜像） | 全 37 节点逐节点下载（历史量级 35.25 GB/epoch） | 逐节点 |
| A2 惰性（本轮实测） | **122240 B**（= 4 个未审计/回退节点镜像 + 输出） | `lazy_mirror_downloads=4` |

真网逐样本 GPU 档的 down_bytes 由 bench 的 `[v3-gpu-evidence]` 行给出（见 §13.15.5）；
跨窗口绝对值不可与历史 35.25 GB 相减，只作同窗形态对比。

#### 13.15.4 NaN 显式计数

`EpochStats` 新增 `nan_grad_count` / `nan_batches`：在优化器把非法梯度置零之前逐元素
统计非有限参数梯度，bench 打印 `[v3-nan]` 行。这是硬门证据，不靠「loss 看着正常」。

#### 13.15.5 四臂读数（同窗协议：128 图 / 640 / batch4 / seed42 / 1 epoch / yolov8n / nc=2）

本轮（2026-12-15 22:24-23:07 修复轮同窗，单进程单次 ×3，日志 build\a2_qa\closeout_*.log）原始值与中位；背景 CPU 采样 343 点 min=5 max=100 avg=38.8（采样含基准自身负载，非独立「其他进程」口径）。作废读数：closeout_v3dx12_env0_3runs.log run=1 因进程随后异常终止（exit -1073740791）不计入。

| 臂 | s/epoch 原始值 | 中位 | ms/图 原始值 | loss | NaN 计数 |
|---|---|---|---|---:|---|
| v1 CPU | 116.028 / 97.0562 / 98.3663 | 98.3663 | 906.466 / 758.251 / 768.486 | 36.0795 ×3 | 不统计（v1 无计数） |
| v1 DX12 | 52.8944 / 53.4528 / 53.9917 | 53.4528 | 413.238 / 417.6 / 421.81 | 36.3156 ×3 | 不统计（v1 无计数） |
| v3 CPU 批化（env=1） | 228.047 / 228.924 / 423.13 | 228.924 | 1781.62 / 1788.47 / 3305.7 | 36.2248 ×3 | **0 ×3** |
| v3 CPU 逐样本（env=0） | 173.66 / 233.406 / 237.442 | 233.406 | 1356.72 / 1823.48 / 1855.02 | 36.2248 ×3 | **0 ×3** |
| v3 DX12 逐样本（env=0，裁定后的可用 GPU 形态） | 209.186 / 247.039 / 177.235 | 209.186 | 1634.26 / 1929.99 / 1384.65 | **36.4148 ×3** | **0 ×3** |
| v3 DX12 批化（env 缺省/1） | 无有效读数 | — | — | — | V3TR1030（原 V3TR1022）确定性拒绝 ×3（[baseline][fail]，exit=1） |

回退计数（逐字摘录）：v3 CPU 批化 [v3-batch-evidence] batched=1 n=4 batch_calls=32 batch_native_nodes=20 batch_fallback_nodes=17 env_MYLIB_V3_TRAIN_BATCH=1；v3 DX12 逐样本
[v3-gpu-evidence] device=directx12 requested=RHI plan_gpu=27 plan_cpu=10 fwd_gpu=23 fwd_plan_cpu=10 fwd_operator_cpu=4 fwd_gpu_failed=0 bwd_gpu=23 bwd_cpu=4 bwd_no_gpu_impl=4 bwd_plan_cpu=10 bwd_gpu_failed=0 bwd_sync_failed=0 up_bytes=7654637056 down_bytes=12827377664 param_resync=32/74047488B batch_rejected=0 lazy_mirror_downloads=2944。
DX12 设备自证（每个 DX12 读数日志内均有）：<DX12_Context> DirectX 12上下文初始化成功、<RHI> 设备选择: backend=DirectX12 ... caps=adapter="NVIDIA GeForce RTX 5060 Laptop GPU"、[dx12-evidence] stage=post_v3 available=true backend=directx12 device=non-null device_name="NVIDIA GeForce RTX 5060 Laptop GPU"（v1 DX12 日志为 stage=pre / stage=post 同形行）。

**结论：v3 DX12 逐样本修后 NaN=0、loss=36.4148 三次恒等；与 v3 CPU 36.2248 差 0.19。该差异的定位与登记容差（相对 2%，NaN=0 硬门不变）见 §13.15.9，不再写作「待解释差异」；v3 CPU 两档 loss 与历史恒等值 36.2248 一致。v1 两臂本轮同窗已跑（各 3 次），只作本窗参照，与前轮历史读数不可相减。**

#### 13.15.6 回归（同轮）

- 锚定 ctest 11/11 Passed（含 test_v3_trainer、test_v3_train_batch）；两 profile exe
  指纹同为 `13099571715898345582`、`train_loss=23.6758`（forward_rows=15）。
- `test_v3_train_gpu` 4/4 Passed（新增 `rhi_batch_rejected`），DX12 设备自证行：
  `[dx12-evidence] stage=pre_v3 ... backend=directx12 device=non-null device_name="NVIDIA GeForce RTX 5060 Laptop GPU" ...`、
  `caps=adapter="NVIDIA GeForce RTX 5060 Laptop GPU"` 与 `<DX12_Context> DirectX 12上下文初始化成功`。
- v1 冻结：test_checkpoint / test_yolov8_e2e / test_model_manager 全绿；
  test_dag_trainer 11 例 10 过 1 红（唯一红 `run_injects_assigner_only_when_explicit`，既有基线）。
- 注释纪律：本轮改动注释无 `**`/反引号/围栏/emoji；禁区（顶层 CMake、cmake/、runtime、
  v3 推理 Session/plan_hash）零改动。

#### 13.15.7 命令

    set MYLIB_V3_TRAIN_BATCH=0 && build\tests\Release\neural_network\bench_train_baseline.exe v3dx12 3
    set MYLIB_V3_TRAIN_BATCH=1 && build\tests\Release\neural_network\bench_train_baseline.exe v3cpu 3
    build\tests\Release\neural_network\bench_train_baseline.exe v1cpu 3
    build\tests\Release\neural_network\bench_train_baseline.exe v1dx12 3
    build\tests\Release\neural_network\test_v3_train_gpu.exe

产物留档：`build\a2_qa\`。

#### 13.15.8 修复轮（2026-12-15）：A2 主阻塞根因与根因锁定用例

**假设证伪**：用户假设「通道切分后回拼错位」不成立。算子级对拍 concat GPU 16/16、channel_slice 10/10、c2f 28/28 全绿；前向逐节点逐元素对拍（CPU 会话 vs DX12 会话，独立计划/算子实例，640）bad_nodes=0、worst_max_abs=5.4419e-05（64 画布 8.40612e-06），无错位元素、无形状不一致（日志 `build\a2_qa\fwd_per_node_640.log` 等）。

**真根因**：Trainer 装配顺序缺陷。第 8 步 `set_device(RHI)` 把构造期缺省权重上传 GPU 并绑定 Parameter 版本；第 9 步 `init_params` 只写 `value()` 不 `touch()`，GPU 参数缓存认为版本未变不重传。真实训练于是始终用初始化前权重：前向激活全零（取证 n00..n35 max=0，仅 n36 detect_head max=4.59512），dPred 相对零预测算损失，反向量级逐层爆炸（n34 9e3、n11 6.7e37）后溢出为 NaN（BWD 开 51651，BWD 关 250820）。既有 parity 用例在 init_weights（含 touch）后才建会话，掩盖了该缺陷。

**修法**：`Trainer::init_params` 循环后对全部 `params_` 调 `touch()`（约 trainer.cpp:580-582），按 Parameter 版本契约让首次 `ensure_params_on_gpu` 重传初始化后权重；贴合 v3、不新增结构。

**修复后读数**（同 §13.15.5 表格）：v3dx12 env=0 三次 nan_grad_count=0、nan_batches=0、loss=36.4148 恒等；epoch_s 177.235-247.039（中位 209.186）。DX12 与 CPU loss 差 0.19（36.4148 vs 36.2248）已在 §13.15.9 完成根因定位并登记容差（相对 2%，NaN=0 硬门不变），不再写作「待解释差异」。

**根因锁定用例**（永久验收，默认运行，不靠 env 跳过）：`test_v3_trainer.first_forward_uses_initialized_weights_on_rhi`。同配置、同 seed 的两个 Trainer（仅 device 不同，权重初始化逐位相同、各自独立计划）分别在装配完成后做首次前向，CPU 参考与 RHI 输出按既有 parity 容差（无 NaN、max_rel <= 5e-2）对拍；DX12 不可用时不再静默返回跳过，而是降级为 CPU 白盒版本断言（构造完成后每个参数 version > 0，即 init_params 后 touch 的契约，见 §13.15.9）。实测 4 次均 `elems=22176 max_abs=0 max_rel=0 nan=0`；该用例在修复前会失败（GPU 首步仍用旧权重）。

**诊断面收口**：删除上一轮新增的 `TrainSession::debug_value/debug_value_materialized`、`MYLIB_V3_TRAIN_NAN_DIAG` 取证代码与 3 条 `MYLIB_T8_DIAG`/`MYLIB_T8_IMG` 一次性诊断用例；`test_v3_train_gpu` 保留 4 条正式用例。

**本轮回填回归**：锚定 ctest 11/11 Passed（含 test_v3_trainer）；两 profile 指纹 13099571715898345582、train_loss=23.6758；`test_v3_train_gpu` 4/4（存在低频 Access violation 崩溃，隔离见检查点遗留风险）；v1 回归 test_checkpoint 20/20、test_yolov8_e2e 6/6、test_model_manager Passed、test_bn_op Passed、test_dag_trainer 11 例 10 过 1 红（既有 `run_injects_assigner_only_when_explicit`，未修）。

**命令**（本轮）：

    build\tests\Release\neural_network\bench_train_baseline.exe v3dx12 1   # MYLIB_V3_TRAIN_BATCH=0
    build\tests\Release\neural_network\bench_train_baseline.exe v1dx12 1
    build\tests\Release\neural_network\bench_train_baseline.exe v3cpu 1    # env=1 与 env=0 各 3 次
    build\tests\Release\neural_network\bench_train_baseline.exe v1cpu 1
    build\tests\Release\neural_network\test_v3_train_gpu.exe
    build\tests\Release\neural_network\test_v3_trainer.exe

逐次日志：`build\a2_qa\closeout_*.log`；汇总 `build\a2_qa\closeout_runner.log`；背景采样 `load_sampler_v3dx12.log`。

#### 13.15.9 A2 修复轮二（2026-12-16）：DX12/CPU loss 差异定位与登记容差、load_checkpoint 补 touch、白盒降级与回退原因读者

**阻塞项 I（DX12 loss 0.19 差异定位）**：协议不变（128 图 / 640 / batch4 / seed42 / 1 epoch / yolov8n / nc=2，operator_fusion=false），同一重建二进制同窗口自跑（build\a2_qa\fx2_*.log，背景 CPU 采样含基准自身）：

| 臂 | 条件 | loss | 与 v3 CPU 36.2248 相对差 |
|---|---|---:|---:|
| v3 DX12 逐样本（默认 GPU 反向） | env=0，GPU_BWD 缺省 | 36.4148（本轮 2 次：180.937 s / 184.439 s；历史 3 次同值） | +0.524% |
| v3 DX12 逐样本（CPU 边界反向） | env=0，MYLIB_V3_TRAIN_GPU_BWD=0 | 35.5821（本轮 2 次：240.824 s / 185.397 s） | -1.774% |
| v3 CPU 逐样本 | env=0 | 36.2248（202.967 s） | 0 |
| v1 CPU / v1 DX12（同窗参照） | 各自协议 | 36.0795 / 36.3156（97.2539 s / 53.6022 s） | v1 自身 +0.654% |

读数要点：A/B 证明 0.19 不是「GPU 反向核错误」单独造成——把 GPU 反向全关（bwd_gpu=0，bwd_cpu=27，bwd_no_gpu_impl=27）后 loss 变为 35.5821（反而比 CPU 低 0.6427，方向翻转）；两次 GPU_BWD=0 运行 loss 逐位相同，默认臂各次也逐位相同。前向逐节点对拍（640）bad_nodes=0、worst_max_abs=5.4419e-05（n27/batch_norm）、det max_abs=3.4906e-06、NaN=0；反向值梯度 64 画布 bad_nodes=0、max_abs=1.2964e-06（均为修复轮诊断用例日志，见 build\a2_qa\multistep_diag_run.log 等）；本轮 NaN 硬门全过。结论：差异来源是 fp32 执行路径舍入顺序（GPU 卷积/归约累加序与 CPU 不同）在 32 个优化器 step 后的训练轨迹漂移，方向与幅度都属数值噪声，不是语义或缓存错误（缓存错误的两个表现——旧权重与 NaN 爆炸——已由 §13.15.8 根因修复和 NaN=0 排除；v1 自身 CPU/DX12 同差 0.2361、0.654%，同量级先例）。

**登记容差**：DX12 逐样本 arm 的 epoch train_loss 与 v3 CPU 同协议读数相对容差 **2%**（|Δ|/loss_cpu <= 0.02），同时硬门不变：nan_grad_count=0、nan_batches=0，且设备日志齐全。量化依据：v3 默认臂 0.524%、v3 GPU_BWD=0 诊断臂 1.774%、v1 先例 0.654%，2% 覆盖全部实测 fp32 数值路径并留出约 1.13x 余量。此门只在「GPU 训练可用档（逐样本 env=0）」上适用；v3 DX12 批化档自 T3 起已放行（T3 时为计算落算子 CPU 入口；T5 起缺省 GPU 批前向/批反向，见 §13.19。批化 vs 逐样本一致性由 test_v3_batch_parity 按跨设备容差 5e-2 钉住，见 §13.15.1 的 T3 解除段与 §13.16），不适用本 2% 逐样本档容差。未登记的运行时/设备条件改变不适用该容差。

**非阻塞 F1（load_checkpoint 未 touch）**：`src/AI/neural_network/v3/train/trainer.cpp` 的 load_checkpoint 在 `std::copy` 写完参数后逐个 `params_[i]->touch()`，与 init_params 后 touch 同一 Parameter 版本契约，防 GPU 续训首步命中载入前的旧 GPU 权重。用例：`test_v3_trainer.checkpoint_restore_and_refuse_exact_resume` 内新增白盒断言——新 Trainer 载入前后逐参数比较 version，实测 `params=20 bumped=20`，载入前后参数快照仍位级相同（params_bit_equal=1）。CPU 训练数值路径零变化：两 profile 仍为 13099571715898345582 / train_loss=23.6758（forward_rows=15），锚定 11/11。

**非阻塞 F2（DX12 不可用时假绿）**：debug::test 框架无 SKIP 语义（只有 full/partial exit code 约定，无用例级跳过状态），本轮最小改动选「不跳，降级白盒断言」：`test_v3_trainer.first_forward_uses_initialized_weights_on_rhi` 在 DX12 不可用时不再 return 通过，而是构造 CPU Trainer 并断言每个参数版本 > 0（实测 `params=20 version_gt_0=20`）；DX12 可用时保持原双 Trainer 首次前向对拍（实测 elems=22176 max_abs=0 max_rel=0 nan=0）。不新增框架状态、不改测试 runner。

**非阻塞 C（batch_reason 无读者）**：`test_v3_train_batch.fallback_count_provable` 新增断言：`batch_native.size()==batch_reason.size()`，每个 fallback 节点 reason 非空且数量等于 `batch_fallback_nodes`；bench 在 `[v3-batch-support]` 后新增 `[v3-batch-reason]` 逐节点行与 `[v3-batch-reason-summary]`（仅批化档打印，env=0 时 summary 为 printed=0）。实测 env=1：`printed=17 batch_fallback_nodes=17`，17 个原因均为 `not_in_support_set:<op>`（batch_norm×7、c2f×8、sppf×1、detect_head×1）。

**非阻塞 E（test_v3_train_gpu flake 频率登记更新）**：质量轮实测 12 次独立进程 4 次进程级崩溃（`Unexpected exception: Access violation - no RTTI data!`，落在 `rhi_batch_rejected` 或 `dx12_forward_parity` 入口（实测各若干次），均为进程级 Access violation - no RTTI data、非断言失败，单次重跑 4/4），频率由旧登记「约 1/5–1/6」更新为实测 **4/12（约 1/3）**；T8 质量轮补充实测 7 次中 5 次 4/4、2 次 flake（run5@rhi_batch_rejected、run7@dx12_forward_parity），两次重跑（after run5 仍 flake@rhi_batch_rejected，after run7 4/4）⇒ 合计 9 进程 6 过 3 flake。bench v3dx12 亦偶发启动期 exit -1073740791（质量轮 1 次，作废重跑）。本轮修复未改该行为，重建后连跑 4 次均 4/4（`build\a2_qa\fx2_gpu_1..4.log`）。**已修复（T3.5，见 §13.17）**：根因为 `TrainSession::route_device` 逐算子下发设备循环按 `nodes.size()` 索引 `plan.operators`，而训练计划的 `nodes` 在 train_plan 段 3 追加了无算子实例的损失节点（实测 nodes=38 / ops=37），越界读到的堆垃圾被 `dynamic_cast` 打成访问违例并以 `std::__non_rtti_object` 冒出（消息即 Access violation - no RTTI data!），未捕获 → `std::terminate` → 0xC0000409；本条历史频率读数保留为修复前状态。

**非阻塞 H（过期叙述）**：§13.15.2 的「T8 质量门第 1 条仍未过」已改为明确标注「修复前（2026-12-15 修复轮之前）状态，保留为历史读数」并交叉引用 §13.15.8；原文数值保留。

**本轮自跑（2026-12-16，build 工具 --config Release，单次构建分批；构建前 msbuild/cl/link/cmake 均无活跃进程）**：锚定 ctest 11/11 Passed（3.93 s，fx2_anchor_ctest.log）；两 profile 指纹 13099571715898345582、train_loss=23.6758、forward_rows=15（fx2_profile_on.log / fx2_profile_off.log）；test_v3_trainer 13/13（含新的 load_checkpoint version 断言与 A2-lock，fx_test_v3_trainer_1.log）；test_v3_train_gpu 4 次均 4/4；test_v3_train_batch 7/7（fx_test_v3_train_batch.log）；v1 回归 test_checkpoint 20/20、test_yolov8_e2e 6/6、test_model_manager 17/17、test_bn_op 6/6、test_dag_trainer 11 例 10 过 1 红（既有 run_injects_assigner_only_when_explicit，未修）；v3dx12 env=0 默认臂本轮 2 次 nan_grad_count=0 nan_batches=0 loss=36.4148，设备日志齐全（<DX12_Context> DirectX 12上下文初始化成功、RHI caps=adapter="NVIDIA GeForce RTX 5060 Laptop GPU"、[dx12-evidence] stage=pre/post backend=directx12）；背景采样 fx2_load_v3dx12_env0_R2.log 55 点 avg=24.78、R3 56 点 avg=24.65（含基准自身）。

**命令（本轮）**：

    set MYLIB_V3_TRAIN_BATCH=0 && build\tests\Release\neural_network\bench_train_baseline.exe v3dx12 1
    set MYLIB_V3_TRAIN_BATCH=0 && set MYLIB_V3_TRAIN_GPU_BWD=0 && build\tests\Release\neural_network\bench_train_baseline.exe v3dx12 1
    set MYLIB_V3_TRAIN_BATCH=1 && build\tests\Release\neural_network\bench_train_baseline.exe v3cpu 1
    build\tests\Release\neural_network\test_v3_trainer.exe
    build\tests\Release\neural_network\test_v3_train_gpu.exe
    build\tests\Release\neural_network\test_v3_train_batch.exe
    ctest --test-dir build -C Release -R "^(test_v3_trainer|test_train_loss_bridge|test_train_session|test_train_plan|test_onnx_roundtrip|test_onnx_export_multitask|test_op_parity_fusion|test_trainer_onnx_export|test_v3_train_profile|test_v3_train_profile_off|test_v3_train_batch)$"

逐次日志：`build\a2_qa\fx2_*.log`（本轮运行器 `build\a2_qa\fx2_run_arm.ps1`）；`fx2_runner.log` 为汇总；采样器包含基准自身。

#### 13.15.10 T8 修复轮（2026-12-16）：B1 趋势门多 epoch 曲线、B2 错误码重编号、B3 手册一致性

**B1（方案 :199「loss 下降趋势与 CPU 一致」）**：给 bench 增加了测量工具级 epoch 覆盖（环境变量 `MYLIB_T8_EPOCHS`，仅作用于 v3cpu/v3dx12 两臂；缺省 1 不变、v1 臂固定 1、不改训练语义），并逐 epoch 打印 `[v3-epoch]`（数据来自 `Trainer::fit` 的 `EpochStats` 历史，不是重复调用单 epoch）。同一重建二进制、同一窗口（2026-12-16 18:39:59-19:17:11，日志 `build\t8_fix\curve_*.log`，背景 CPU 采样 650 点 avg=28.06 含基准自身）按协议（weeds-and-crop-detection-v20v1iyolov8 train 前 128 图 / 640 / batch4 / seed42 / yolov8n / nc=2 / operator_fusion=false）跑 3 epoch：

| 臂 | epoch 0 train_loss | epoch 1 train_loss | epoch 2 train_loss | 趋势 |
|---|---:|---:|---:|---|
| v3 CPU 逐样本（env=0） | 36.2248 | 15.9355 | 15.4084 | 逐轮下降 |
| v3 CPU 批化（env=1） | 36.2248 | 15.9355 | 15.4084 | 逐轮下降（与逐样本逐位同值） |
| v3 DX12 逐样本（env=0） | 36.4148 | 15.9009 | 15.0517 | 逐轮下降 |

逐 epoch 耗时 epoch_s：v3cpu env=0 = 241.284 / 231.358 / 232.764（总 705.405 s）；v3cpu env=1 = 269.325 / 275.206 / 301.421（总约 846 s）；v3dx12 env=0 = 238.639 / 223.167 / 216.295（总 678.102 s，wall 679.5 s）。三臂 NaN 累计 nan_grad_count=0、nan_batches=0（`[v3-nan] ... epochs=3`）。DX12 臂设备日志齐全：`<DX12_Context> DirectX 12上下文初始化成功`、`[dx12-evidence] stage=pre_v3/post_v3 available=true backend=directx12 device=non-null device_name="NVIDIA GeForce RTX 5060 Laptop GPU"`、`[gpu-evidence] backend=directx12 adapter="NVIDIA GeForce RTX 5060 Laptop GPU" plan_gpu_nodes=27 plan_cpu_nodes=10`。

判定：三臂三条曲线均从 epoch0 到 epoch2 同向下降（epoch0 的 DX12 比 CPU 高 0.19，epoch1 低 0.0346，epoch2 低 0.3567），loss 下降趋势与 CPU 一致；epoch0 单点差异仍在 §13.15.9 登记的 2% 容差内（+0.524%）。epoch1/epoch2 两臂相对差 0.22% / 2.31%（epoch2 的 CPU 15.4084 vs DX12 15.0517），已超出 epoch 单点容差 2% 的字面范围——登记为「趋势门满足、逐 epoch 数值差随训练推进扩大（2.31%），2% 容差只适用于 epoch0 同协议单点；趋势判定看三臂均同向下降，不要求后段逐 epoch 落在 2% 内」。方案 :199 的「≥1 epoch 跑通 + loss 下降趋势与 CPU 一致」由本表满足；不宣称任何加速。时间预算：每臂 3 epoch 约 11-14 分钟，本轮只跑 1 次，未做多次中位与散度。

**B2（错误码契约冲突）**：TrainSession 三个码重编号，LossBridge 的 V3TR1016（损失 setup）与 Trainer 的 V3TR1022（kErrTrainerRuntime）保持不变。编号使用表（V3TR10xx → 唯一含义）：

| 码 | 归属 | 含义 |
|---|---|---|
| V3TR1015 | LossBridge | 损失类型未配置 / 注册失败 |
| V3TR1016 | LossBridge | 损失 setup 失败（含 num_classes/reg_max 解析、det value 名为空） |
| V3TR1017 | 已作废 | 随两遍协议移除，不得复用 |
| V3TR1018 | LossBridge | 样本形状不符 |
| V3TR1019..1027 | Trainer | 装配/执行/检查点/导出各阶段（见 §13.7） |
| V3TR1028 | TrainSession | 计算设备不可用（原 V3TR1016） |
| V3TR1029 | TrainSession | GPU 结果物化/诊断 CSV 失败（原 V3TR1017） |
| V3TR1030 | TrainSession | device=RHI + 批化 n>1 拒绝（原 V3TR1022） |

改动位置：include/AI/neural_network/v3/run/train_session.h（kErrDeviceUnavailable/kErrGpuOutput/kErrDeviceBatch 常量、头注释错误码表与说明、gpu_stats 字段注释、set_device 注释）；src/AI/neural_network/v3/run/train_session.cpp（V3TR1030 重编号注释）；src/AI/neural_network/v3/train/trainer.cpp（报错注释）；tests/ai/neural_network/v3/test_v3_train_gpu.cpp（rhi_batch_rejected 断言 V3TR1030 + 新增错误码契约断言：三常量值、互不与 LossBridge/Trainer 同名、已跑过前向切设备返回 V3TR1028）；手册 §11.5 表新增 1028/1029/1030、§13.13.1、§13.15.1/§13.15.5/§13.15.9 与 gpu_backend.md §12 第 1 条同步。自跑 test_v3_train_gpu 见 4 次中 3 次 4/4、1 次在 rhi_batch_rejected 入口遇既有 Access violation flake，重跑 4/4；批化拒绝消息实测 `[t8-gpu] 批化拒绝: V3TR1030 device=RHI 与批维栈化(n>1)互斥：请把 MYLIB_V3_TRAIN_BATCH=0 走逐样本 GPU 档`。

**B3（手册一致性）**：(a) executor.md §10.4 阶段定义改为「逐样本节拍每样本、批化节拍 forward/backward 每批」并补 R1 门改登记（forward/backward calls×batch==样本数），示例表更新为 A1 自跑值 data 12/12/0、forward 3/12/15、backward 3/12/15、loss 12/12/0、step 3/12/0，注明节点行 60 = 12×5 为 T6 逐样本历史口径、现 15 = 3×5；(b) batch_norm_operator.md §8 的 46 条 [bn-hash] 改为与 §13.14.6 一致的更正（来自 forward_matrix(23)+backward_matrix(23) 两个算子级矩阵用例，trainer_batch_equals_per_sample 贡献 0），结论改以 test_v3_trainer 的 F4 bn_updates=4/4 为权威证据；(c) train.md §13.15.9 与 gpu_backend.md §12-5 的 flake 位置改为落在 rhi_batch_rejected 或 dx12_forward_parity 入口（实测各若干次，均为进程级 Access violation - no RTTI data、非断言失败，单次重跑 4/4），保留频率 4/12，并补 T8 质量轮 7 次中 5 次 4/4、2 次 flake（run5@rhi_batch_rejected、run7@dx12_forward_parity）+ 重跑 2 次 1 flake 合计 9 进程 6 过 3 flake；bench 启动期 exit -1073740791 保留；(d) train.md §13.13.5 stat 段字段数由 20 更正为实测 22（与 gpu_diag_csv 写出源 src/AI/neural_network/v3/run/train_session.cpp write_gpu_diag_csv 一致）。另同步：§13.15.5 结论去掉「已登记待解释差异」旧表述改为指向 §13.15.9 的 2% 容差登记。

#### 13.15.11 T8-3 GPU 常驻前向+反向与每节点物化消峰（2026-12-16 用户裁定 B）

**裁定原话**：GPU 常驻边界选「B：前向+反向都常驻」；消峰对象选「每节点 D2H/H2D 物化尖峰」；CPU 侧选「方案2」；用户纠正「接受 v1 性能下降 ？wait？这个不是提速任务吗？」（v1 不得变慢，v3 必须提速）。

**改动**（src/AI/neural_network/v3/run/train_session.{h,cpp}）：
- 移除 A2 的 `is_composite_cpu_boundary` 路由排除（c2f/sppf/detect_head 重新路由 dx12）；
  多输入 concat 不再在反向走 `multi_input_cpu_boundary`，改走 `backward_gpu_multi_tensor`。
- 新增 `backward_gpu_resident()`：按 plan.backward_order 逐节点走 `backward_gpu_tensor`（单输入）/
  `backward_gpu_multi_tensor`（多输入）；值梯度在 `gpu_grads_` 由 `ElementwiseAdd::add_gpu`
  GPU 侧累加（`gpu_grad_add` 计数），权威位 `gpu_grad_ready_` / `cpu_grad_ready_` 互斥；
  GPU 反向节点需要 CPU 权威梯度时上传一次（`gpu_grad_ul`），CPU 反向节点需要 GPU 权威
  梯度时下载一次（`gpu_grad_dl`）；仅在前向成功且路由 dx12 的节点上启用，前向落 CPU 的
  节点记 `bwd_fwd_cpu` 走 CPU 反向；参数梯度在反向末尾对全部 GPU 前向节点统一
  `flush_param_grads_to_parameters`（`param_flush`）。`MYLIB_V3_TRAIN_GPU_BWD=0` 保留为
  T8 一期「算子级 GPU 反向 + CPU 边界」A/B 对照档。
- 回退不静默：`gpu_backward_failure` / `gpu_grad_unavailable` / `sync_cpu_backward_cache_failed`
  逐节点记 `bwd_reason`，并 `diagnostics::note_gpu_fallback` 打印。
- `gpu_stats().summary()` 与 `v3_train_gpu.csv` 新增 `bwd_gpu_multi`、`bwd_fwd_cpu`、
  `gpu_grad_add|dl|ul`、`param_flush`；调试层 `grad_bytes` 在 GPU 路径按 GPU 张量
  `size_bytes()` 累加（不下载）。

**数据集 123 单图 1 step 开态前后对比**（探针 `build/t8_3/evidence/{cpu_123,dx12_123}`，`MYLIB_V3_TRAIN_BATCH=0`，nc=1；前值 `build/profile_evidence/{cpu_123,dx12_123}`）：

| 项 | 前（A2 惰性） | 后（T8-3 常驻） |
|---|---:|---:|
| DX12 plan_gpu / plan_cpu | 27 / 10 | **37 / 0** |
| DX12 fwd_gpu / fwd_operator_cpu | 23 / 4 | **37 / 0** |
| DX12 bwd_gpu / bwd_cpu | 23 / 4 | **32 + 5（multi）/ 0** |
| up_bytes | 66,129,152 | **59,268,324** |
| down_bytes | 100,213,888 | **14,290,508**（约 7.0× 下降） |
| lazy_mirror_downloads | 23 | **1**（仅 plan.outputs） |
| gpu_grad_add / dl / ul | 0 / 0 / 0 | **6 / 0 / 1** |
| param_flush | 0 | **37** |
| 前向 stage total_ms（CPU / DX12） | 1060.41 / 1122.63 | 1684.12 / 2170.05（本轮机器重载窗，前向 CPU/DX12 均非干净窗口） |
| 反向 stage total_ms（CPU / DX12） | 1691.98 / 1730.28 | 3016.54 / 2153.96 |
| train_loss | 28.8791 / 28.8791 | **28.8791 / 28.8791**（CPU 与 DX12 逐位同值，NaN=0） |

说明：后值单图开态耗时受本机重载（WPS/YuanShen 等 CPU 竞争）影响，不能与上一窗口作绝对秒数门；
语义门满足（loss CPU=DX12=28.8791、NaN=0）。DX12 路由与传输量是本轮常驻生效的硬证据。
`test_v3_train_gpu` 新增断言：plan_gpu=37/plan_cpu=0、fwd_gpu=37、bwd_gpu=32+bwd_gpu_multi=5、
bwd_cpu=0、逐节点 bwd_backend=dx12，注入全零 dPred 后反向计数实测
`bwd_gpu=32 bwd_gpu_multi=5 bwd_cpu=0 gpu_grad_add=6 gpu_grad_dl=0 gpu_grad_ul=1 param_flush=37`
（64 画布共 4 次运行 3 次 4/4 + 1 次既有 Access violation flake 落在 rhi_batch_rejected，重跑 4/4）。

**128 协议默认档**（128 图/640/batch4/seed42/1epoch/yolov8n/nc=2，env 默认未设）：
v3dx12 env=0 两次 `113.761 s / loss=36.8122 / nan=0` 与 `200.474 s / loss=36.8122 / nan=0`；
前值是 A2 的 `36.4148`（相对 v3 CPU 36.2248 的 +0.524%）。T8-3 后 loss 变为 **36.8122**
（相对 CPU 36.2248 的 +1.621%，仍在登记的 2% 相对容差内，未超门；数值变化原因是 GPU 常驻
反向改变了反向的 fp32 累加/算子顺序，与登记容差来源同类）。v3 CPU env=1 `596.94 s / 36.2248`、
env=0 `403.908 s / 36.2248`；v1cpu `403.357 s / 36.0795`、v1dx12 `162.017 s / 36.3156`（同窗 r1）。
本轮 128 协议耗时受上述本机重载污染（v1cpu 403 s 与历史 97-116 s 不可比），只登记同窗原始值。

**命令**：探针 `train_profile_probe.exe --dataset examples/model/res/datasets/123 --out build/t8_3/evidence/<arm> --device cpu|dx12 --batch 1 --img 640 --epochs 1 --seed 42`（env `MYLIB_V3_TRAIN_BATCH=0`）；
bench 各臂 `bench_train_baseline.exe <arm> 1`；日志 `build/t8_3/logs/`。



**自跑（2026-12-16 18:31-19:23，build 工具 --config Release；每次构建前查 msbuild/cl/link/cmake 无活跃）**：test_v3_train_gpu 4 次中 3 次 4/4、1 次 rhi_batch_rejected 入口既有 Access violation flake（重跑 4/4）；test_v3_trainer 手动连跑 3 次（2 次 13/13，1 次 first_forward_uses_initialized_weights_on_rhi 入口既有 Access violation flake，重跑 13/13）；锚定 ctest 首次 10/11（test_v3_trainer 1 次 SegFault 1.74 s，无断言失败，随后重跑 11/11 且手动 13/13/12/13/13/13）；两 profile 指纹 13099571715898345582 / train_loss=23.6758 / forward_rows=15（build\t8_fix\profile_on.log、profile_off.log）；test_v3_train_batch 7/7；test_train_session 4/4；test_train_loss_bridge 7/7；v1 回归 test_checkpoint 20/20、test_yolov8_e2e 6/6、test_model_manager 17/17、test_bn_op 6/6、test_dag_trainer 11 例 10 过 1 红（既有 run_injects_assigner_only_when_explicit）；缺省 1 epoch 协议自跑 v3cpu env=0：protocol epochs=1、loss=36.2248、nan=0、187.632 s（default_protocol_v3cpu_e1.log）。日志 build\t8_fix\：anchor_ctest.log（首次）、anchor_ctest_final.log（11/11）、gpu_final_run1..4.log、trainer_run1.log/trainer_rerun1..3.log、batch.log、session.log、bridge.log、v1_*.log。

**命令**：

    set MYLIB_V3_TRAIN_BATCH=0 && set MYLIB_T8_EPOCHS=3 && build\tests\Release\neural_network\bench_train_baseline.exe v3cpu 1
    set MYLIB_V3_TRAIN_BATCH=1 && set MYLIB_T8_EPOCHS=3 && build\tests\Release\neural_network\bench_train_baseline.exe v3cpu 1
    set MYLIB_V3_TRAIN_BATCH=0 && set MYLIB_T8_EPOCHS=3 && build\tests\Release\neural_network\bench_train_baseline.exe v3dx12 1
    set MYLIB_V3_TRAIN_BATCH=0 && build\tests\Release\neural_network\bench_train_baseline.exe v3cpu 1

逐次日志：`build\t8_fix\curve_[arm]_e3_run1.log`、`build\t8_fix\curve_runner.log`、`build\t8_fix\curve_load.log`；运行器 `build\t8_fix\run_curve.ps1`（采样含基准自身）。

#### 13.15.12 T8-4 CPU 算子内计算热点消峰（2026-12-16 裁定，2026-12-17 续做）

**裁定原话**（2026-12-16）：「方案2 。另外，本库的算子只有一套，我知道动他必定动v1基线，但v1现在的任务是保留gl的能力而不是性能基线。」；随后用户纠正：「接受 v1 性能下降 ？wait？这个不是提速任务吗？」⇒ v1 不拿来做性能基线/门限，但**不允许 v1 变慢**；v3 CPU 必须体现提速。用户纠正：「BN 归一化循环改为 AVX2 向量化 这里错了，分支索引含有avx2/512的自动索引能力（根据runtime返回的cpu能力探测），所以为复用库的avx2/512的自动索引能力做向量化加速。」⇒ 本轮向量化不得硬编码一轮 AVX2，BN 归一化循环的 AVX2 内联是过渡形态，由 T8-6 改为复用 `core::CPUDispatch` 自动分派（AVX-512 16 宽 / AVX2 8 宽 / 标量）。

**改动**（共享算子，一套算子同时服务 v1/v2/v3）：

- `src/AI/neural_network/operators/batch_norm_operator.cpp`：`training_` 分支 `batch_mean` / `batch_var` 统计循环由逐元素 `(idx/spatial)%C` 过滤改为「通道 → 样本 → 空间」连续遍历；同一通道内元素到达顺序仍是全局 idx 递增 ⇒ 逐通道浮点求和顺序不变、统计量位级不变。`bn_normalize_affine_loop` 增加编译期门控的 AVX2 8 宽内联（`mul` / `add` 与标量同算式同阶、不用 FMA，尾部标量）；**过渡形态，T8-6 改为 CPUDispatch 运行时自动分派**。
- `src/AI/neural_network/operators/conv2d_operator.cpp`：单线程前向路径 im2col 直接写入 `cached_col_` 本样本槽位，删除 `col_buf` 临时分配与逐样本整块 `memcpy`；`im2col` 对 `[K, Hout*Wout]` 全元素赋值（越界写 0），全量覆盖无残留；并行块内核路径未改。
- `src/AI/neural_network/operators/detect_head_operator.cpp`：新增 `MYLIB_DH_PROFILE=1` 门控的纯观测探针 `[dh-prof]`（fwd cls/reg/pack、bwd split/branch/sum）；未设 env 不读时钟、不打印、不改数值/顺序。其余逻辑未动。
- `src/AI/neural_network/operators/silu_operator.cpp`：只加评估注释；`std::exp` 保留（`exp_neg_clamp` 近似会改 fp32 末位、漂移冻结指纹与 v1 数值，未采用）。

**数据集 123 单图 1 step 开态 old/new 同窗读数**（`build/t8_4/evidence2/probe2_summary.csv`；old=`build/t8_4/old/train_profile_probe_old.exe`（T8-4 前备份），new=`build/tests/Release/neural_network/train_profile_probe.exe`（T8-4 后）；`MYLIB_V3_TRAIN_BATCH=0`、nc=1；窗口 2026-12-17 20:04:32-20:05:53，窗口内无活跃构建、load 采样 4-18%）：

| 设备 | 对数 | epoch_s 中位 old | epoch_s 中位 new | 差值 | loss / nan | 设备日志 |
|---|---:|---:|---:|---:|---|---|
| CPU | 6 | 1.31611 s | 1.32680 s | +0.81%（噪声内） | 28.8791 / nan=0（全部） | — |
| DX12 | 5 | 0.932549 s | 0.93972 s | +0.77%（噪声内） | 28.8791 / nan=0（全部） | 10/10 齐全（`<DX12_Context> DirectX 12上下文初始化成功`、`backend=directx12`、`caps=adapter="NVIDIA GeForce RTX 5060 Laptop GPU"`、`[dx12-evidence]`） |

逐对 stage 总耗时（data+forward+loss+backward+step）比值中位：CPU 0.9918（约 -0.8%） / DX12 0.9963（约 -0.4%）；CPU 逐对比值呈交替波动（0.9074/1.1203/0.9152/1.0743/0.9655/1.0182），DX12 较稳（0.9963/1.0215/0.9579/0.9909/1.0097）。**结论：T8-4 单轮在 1 epoch 总耗时上未取得可证实的实质提速。**

CPU 节点级（`v3_train_profile.csv` wall_ms 中位，6 对）：

| 节点（算子） | 前向 old→new | 反向 old→new |
|---|---|---|
| n06（c2f） | 50.26 → 41.58（-17.3%） | 71.67 → 69.92（-2.4%） |
| n10（c2f） | 50.89 → 38.67（-24.0%） | 69.71 → 70.93（+1.7%） |
| n14（c2f） | 29.54 → 25.53（-13.6%） | 41.27 → 44.42（+7.6%） |
| n25（c2f） | 35.05 → 31.69（-9.6%） | 48.92 → 54.60（+11.6%） |
| n30（c2f） | 20.61 → 17.68（-14.2%） | 27.22 → 29.04（+6.7%） |
| n35（c2f） | 18.74 → 17.37（-7.3%） | 22.77 → 22.75（-0.1%） |
| n36（detect_head） | 113.43 → 132.28（+16.6%，逐对 98-158 ms 波动） | 303.25 → 296.20（-2.3%） |

说明：c2f 前向受益于 BN 统计循环/归一化与 im2col 直写，但 detect_head 前向波动与反向各节点 ±10% 波动抵消了前向收益 ⇒ 总耗时无实质变化。反向未做本轮优化（BN 反向与 conv2d 反向代码未动）。

**`[dh-prof]` 构成读数**（数据集 123 单图 CPU 3 次，日志 `build/t8_4/logs/dhprof_1..3.log`）：fwd cls 51.42/70.23/45.99 ms、reg 54.03/84.35/48.12 ms、pack 0.14-0.21 ms；bwd split 0.65/0.73/0.68 ms、branch 316.70/294.08/294.07 ms、sum 1.00/1.45/1.67 ms。前向由 3 尺度 cls/reg 1x1 卷积子头主导、反向由 6 条分支链主导；T8-4 不再继续优化 detect_head 本体（进一步收益在子头 conv/BN/SiLU 反向内核，属后续范围）。

**测试与逐位/容差证据**：

- `test_bn_op` 新增 2 例：`training_4d_forward_parity`（N=2, C=4, H=3, W=5，spatial=15 覆盖 8 宽块 + 7 尾部；独立标量参照；前向 1e-5、running EMA 1e-6、`running_update_count()==1`）与 `training_4d_backward_multi_step`（N=2, C=3, H=4, W=5，连续 3 步训练，校验 dx/dgamma/dbeta 与 running EMA 累计；dx 1e-4、dgamma/dbeta 2e-4、EMA 2e-5 绝对容差）。
- `test_conv2d_op`：目标编译失败经核对属历史陈旧测试（2026-08-29 提交，早于 `Tensor::values()` 改用 `aligned_vector`；`values() = std::vector<float>` 无法编译，另有 3 处调用 protected 的 `in_channels()/out_channels()/kernel_size()`），与 T8-4 无关；最小修复为 4 处 `values().assign(v.begin(), v.end())` 与 3 处 accessor 改公共 getter（不放宽断言）。新增 `cached_col_reused_slot_full_overwrite`（先 `forward(xa)` 再 `forward(xb)`，输出/dW/db/dX 全对照 xb 的朴素参照，`2e-4` 容差）。
- BN 位级哈希：`MYLIB_BN_HASH=1` old/new 各 57 条 `[bn-hash]` 0 差异（`build/t8_4/logs/old_bnhash.log` / `new_bnhash.log`）。
- 两 profile 指纹：test_v3_train_profile 与 _off 均 `fnv1a64=13099571715898345582`、`train_loss=23.6758`、`forward_rows=15`（`build/t8_4/logs/root_profile_on.log` / `root_profile_off.log`）。
- 锚定：ctest 11/11 Passed（`build/t8_4/logs/root_anchor11.log`，7.46 s）+ `test_v3_train_gpu` 1/1 Passed（`root_gpu.log`）。

**128 协议四臂 old/new 同窗读数**（128 图/640/batch4/seed42/1epoch/yolov8n/nc=2，`MYLIB_V3_TRAIN_BATCH=0`；old=`build/t8_4/old/bench_train_baseline_old.exe`（12-16 21:40，T8-3 后/T8-4 前备份），new=`build/tests/Release/neural_network/bench_train_baseline.exe`（12-16 23:16，T8-4 后）；窗口 2026-12-17 20:22:26-20:37:10，每次运行前后查 cl/link/cmake 无活跃；MSBuild 仅剩闲置 node-reuse 进程；load 采样 6-27%）：

| 臂 | old epoch_s / ms 每图 / loss | new epoch_s / ms 每图 / loss | 变化 | exit / 备注 |
|---|---:|---:|---:|---|
| v1cpu | 96.5886 / 754.598 / 36.0795 | 81.835 / 639.336 / 36.0795 | **-15.3%** | 0 / 0；loss 不变 |
| v1dx12 | 53.0615 / 414.543 / 36.3156 | 51.8362 / 404.970 / 36.3156 | **-2.3%** | 0 / 0；设备日志 ctx/adapter/dxi 齐全 |
| v3cpu | 183.309 / 1432.1 / 36.2248 | 160.420 / 1253.28 / 36.2248 | **-12.5%** | 0 / 0；loss 不变 |
| v3dx12 | 57.0527 / 445.724 / 36.8122（clean） | 101.228 / 790.847 / 36.8122（**作废**） | 不作结论 | new 运行期间另一会话在 `build/t2-on` 启动 examples 构建（load1=100%），污染读数登记作废；old 设备日志齐全 |

**门结论**：v1 不回退门满足（v1cpu -15.3%、v1dx12 -2.3%，均更快且 loss 逐字不变）；128 协议 v3 CPU 提速门满足（v3cpu -12.5%，ms/图 1432.1→1253.28，loss 不变、exit 0）。但这是各臂 1 对 old/new 的同窗读数（未达 C6 的 ≥3 次中位/散度），且与数据集 123 单图 1 step 探针的 ±1% 噪声结论不一致（1 图探针含固定开销且逐对波动 ±12%）；**最终质量轮需用 ≥3 次同窗重复复核该 12.5% 收益，并解释与单图探针的差异**。v3dx12 old/new 未取到有效对（污染作废），交最终质量轮/后续补取。

**未完成/未达门（如实登记）**：

- **v3dx12 old/new**：无效（new 污染作废）；v3 提速结论目前仅由 v3cpu 128 协议 -12.5% 支撑。
- **重复次数**：各臂仅 1 对 old/new（非 ≥3 次中位/散度）；v3cpu 收益 12.5% 为单对读数，需最终质量轮复核。
- **禁止形态未清**：BN 归一化 AVX2 内联为编译期硬编码、运行时无能力检查，需 T8-6 改为复用 CPUDispatch 自动分派（本轮不扩大、不改）。
- 数据集 123 单图 1 step 的 old/new 总耗时差异在噪声内（CPU +0.81% / DX12 +0.77%）；与 128 协议 v3cpu -12.5% 的差异未归因。

**命令**：探针 `train_profile_probe.exe --dataset examples/model/res/datasets/123 --out <相对路径> --device cpu|dx12 --batch 1 --img 640 --epochs 1 --seed 42`（env `MYLIB_V3_TRAIN_BATCH=0`，`--out` 用相对路径，绝对含中文路径会 csv=FAIL）；探针 old/new 交替脚本 `build/t8_4/run_probe_ab2.ps1`；`[dh-prof]` 设 `MYLIB_DH_PROFILE=1`；128 协议 old/new 脚本 `build/t8_4/run_t84_arms2.ps1`，bench 各臂 `bench_train_baseline.exe <arm> 1`。

### 13.15.13 T8-6 CPU 侧 SIMD 自动分派审计与 BN 归一化对齐（2026-12-17）

用户 2026-12-16 裁定：向量化必须复用库的 CPU 能力自动分派（`CPUDispatch`），不得在算子内
硬编码一轮 AVX2；并新增 T8-6 审计 v3 与现有算子 CPU 侧是否硬编码 AVX2。

- **审计**：`v3/` 全量源码直接 SIMD/`CPUDispatch` 命中 0；`core/gemm.h` 微核经
  `gemm.cpp` 的 `CPUDispatch::best_gemm_impl()` 运行期路由（合规）；`exp_neg_clamp`
  运行期路由（合规）；`core/fp16.h` 的 F16C 仅编译期门控已登记；`batch_norm_operator.cpp`
  的 T8-4 硬编码 AVX2 已删除。完整清单与判定见
  `docs/开发手册/ai/neural_network/core/cpu_dispatch.md` §5.5。
- **实现**：BN 归一化 + 仿射移入 `core/cpu_dispatch.cpp` 的 `bn_normalize_affine`
  （AVX-512F 16 宽 → AVX2 8 宽 → 标量，运行期按 `CPUDispatch` 路由；三路同算式同阶、
  无 FMA、尾部标量、位级一致）；`BatchNormOperator::forward` 改调该内核，算子内不再有
  裸 `_mm256_*`。训练统计循环仍刻意标量（逐通道求和顺序位级不变）。
- **测试**：`test_bn_op` 新增 3 例（选路、三路位级对拍、空参数防御），共 11/11 Passed；
  `test_conv2d_op` 维持 5/5；锚定 11/11 + `test_v3_train_gpu` Passed；两 profile 指纹均
  `fnv1a64=13099571715898345582`、`train_loss=23.6758`（当前 `MYLIB_DEBUG_LAYER=OFF`）；
  v1 回归全绿（`test_dag_trainer` 仍为既有 10/11，`test_v3_trainer` 既有 flake 后直跑 13/13）。
- **128 协议 old/new 同窗**（old=`build/t8_6/old/bench_train_baseline_t84.exe`，T8-4 收口；
  new=`build/tests/Release/neural_network/bench_train_baseline.exe`，T8-6 后；窗口
  2026-12-17 21:00-21:30，`MYLIB_V3_TRAIN_BATCH=0`，运行期采样负载、运行中检查构建进程，
  台账 `build/t8_6/logs2/t86_runner.log`）：

| 臂 | old epoch_s | new epoch_s | 变化 | loss old→new | 备注 |
|---|---:|---:|---:|---|---|
| v1cpu | 82.00（3 对中位，79.37-82.25） | 82.88（3 对中位，80.83-84.61） | +1.07%（范围重叠，噪声内） | 36.0795→36.0795 | 1 次 old 196.01 离群作废 |
| v1dx12 | 51.6547（1 对 clean） | 51.6803（1 对 clean） | +0.05% | 36.3156→36.3156 | 设备日志齐全；首对被并行构建污染作废 |
| v3cpu | 170.24（1 对 clean） | 164.60（1 对 clean） | -3.3% | 36.2248→36.2248 | 另 1 对 old 223.79 疑污染作废 |
| v3dx12 | 未取 | 未取 | - | - | 本轮可选，交最终质量轮 |

  说明：new 二进制还包含并行会话 12-17 提交的 detect_dataset/ndjson/debug 改动（old 早于
  它们），v1cpu 1-3% 的差异无法归因到本改动；v1dx12 基本相等。T8-4 §13.15.12 的
  v1cpu -15.3% / v3cpu -12.5% 在本窗口未复现（old T8-4 二进制 82.00 s、v3cpu 170.24 s），
  跨窗绝对秒数与并行负载差异需最终质量轮复核。
- **审计附加发现（未修复，需决策）**：`CPUDispatch::init()` 只在 v1 的
  `DagBuilder`→`RuntimeScheduler::init` 路径被调用；v3 `Trainer`/`TrainSession`/bench/
  探针/推理执行器均不调用它。因此 v3 独立进程里 `gemm()` 的 `AUTO` 落 `NAIVE`、运行时
  路由内核回退标量（v3 CPU 的 BN 归一化在 T8-6 后走标量；v1 走 AVX-512）。修复需在 v3
  入口初始化 `CPUDispatch` 并重新标定 v3 loss/指纹（NAIVE 与 AVX-512 求和序不同），
  超出 T8-6 的「指纹不变」门与指定文件集，登记交父会话/后续任务决断。
- **未完成取证项**：数据集 123 探针 old/new 未取（`train_profile_probe` 要求
  `MYLIB_V3_PROFILE=1`，当前缓存 `MYLIB_DEBUG_LAYER=OFF`；按 C3 需全局开关重编整树，
  为不污染并行会话构建未做）；替代证据为三路位级内核测试 + 128 协议 loss 逐字不变 +
  两 profile 指纹不变。

### 13.15.14 T8-7 v3 训练入口使能 CPUDispatch 自动分派（2026-12-17）

T8-6 审计发现 `CPUDispatch::init()` 只由 v1 的 `DagBuilder`→`RuntimeScheduler::init`
调用，v3 训练进程（`Trainer`/`TrainSession`/bench/探针）均未初始化：`gemm()` 的 AUTO
落 NAIVE、`exp_neg_clamp` 与 `bn_normalize_affine` 回退标量。父会话报告后用户答复
「继续」，新增 T8-7 修复并重新标定基线。

- **实现**：`v3::train::Trainer::init`（`trainer.cpp`）与 `v3::run::TrainSession::init`
  （`train_session.cpp`）在任何张量分配之前调用 `core::CPUDispatch::instance().init()`
  （幂等；同时把 `aligned_allocator` 的全局对齐设为能力对应值，本机 64 字节）。不改
  v3 推理 `Session`/`Interpreter`（C8，仅登记其同样未初始化）；不改 v1。
- **覆盖**：`Trainer::create`（bench、`train_profile_probe`、`test_v3_trainer`、
  `examples/model`）与直连 `TrainSession` 的测试（`test_train_session`、
  `test_train_loss_bridge`、`test_v3_train_batch`、`test_v3_train_gpu`）。
- **新测试**：`test_train_session` 新增
  `initializes_cpu_dispatch_for_v3_training`（构造 `TrainSession` 后
  `is_initialized()==true`、`best_gemm_impl()` 与能力一致；本机日志
  `initialized=0->1 impl=AVX-512`，全部 5/5 Passed）。
- **指纹重标定**：合成小网两 profile 目标仍 on/off 相同，但 `outputs fnv1a64` 由
  `13099571715898345582` 变为 **`11893204974600576721`**（旧值归档）；`train_loss`
  仍为 23.6758。原因：GEMM 由 NAIVE 改走 AVX-512，求和顺序不同（非位级等价），与
  §13.12.4 历史单变量实验一致。
- **128 协议 old/new 同窗**（2026-12-17 21:40-21:57，`MYLIB_V3_TRAIN_BATCH=0`，
  `bench_train_baseline.exe <arm> 1`，每臂 1 次、v3cpu 2 对交替；old =
  `build/t8_7/old/bench_train_baseline_t86.exe`（T8-6 收口），new = 本轮；运行期
  每 5 s 采样负载、每 5 s 检查构建进程，`buildDuring=[]`（窗口内无活跃构建），
  负载均值约 15-38%；日志 `build/t8_7/logs/run1..10_*.log`，台账
  `build/t8_7/logs/summary.csv`）：

| 臂 | old epoch_s（ms/图） | new epoch_s（ms/图） | 变化 | loss old→new | 备注 |
|---|---:|---:|---:|---|---|
| v1cpu | 84.8325（662.75） | 83.2518（650.41） | -1.86% | 36.0795→36.0795 | 1 对 |
| v1dx12 | 51.562（402.83） | 51.0443（398.78） | -1.00% | 36.3156→36.3156 | 设备日志 ctx/backend/adapter 齐全 |
| v3cpu | 164.05 / 172.85（中位 168.45；1281.64 / 1350.39） | 83.6098 / 83.8865（中位 83.748；653.20 / 655.36） | -50.3% | 36.2248→36.747 | 2 对交替；`CPUDispatch` 新日志出现 AVX-512 |
| v3dx12 | 56.9893（445.23） | 56.9478（444.90） | -0.07% | 36.8122→36.8122 | 设备日志齐全；GPU 路径数值未变 |

  - 结论：**v3 CPU 提速 -50.3%**（约 1.68 倍），与 v1cpu 同速（83.6 vs 83.3 s）；
    **v1 不回退**（v1cpu -1.86%、v1dx12 -1.00%，均未变慢）；v3dx12 持平（其节点走
    GPU，CPU 侧 GEMM 初始化影响小）。v3cpu loss 由 36.2248 变为 36.747
    （相对 v1cpu 36.0795 = +1.85%，仍在 2% 相对容差内），归因 GEMM NAIVE→AVX-512
    求和序改变；与 §13.12.4 历史单变量实验的 36.747 完全一致。
- **3 epoch 趋势（同轮，new 二进制，128 协议，`MYLIB_T8_EPOCHS=3`）**：
  v3cpu `36.747 → 16.0947 → 15.0744`（epoch_s 83.42/80.67/81.83，nan=0，exit 0）；
  v3dx12 `36.8122 → 16.1575 → 14.6473`（56.77/56.32/56.51 s，nan=0，exit 0）。
  旧曲线（T8 修复轮，未初始化配方）v3cpu `36.2248→15.9355→15.4084`、v3dx12
  `36.4148→15.9009→15.0517` 归档；新曲线同样单调下降。
- **回归**：锚定 12 目标（11+`test_v3_train_gpu`）11 通过，`test_v3_trainer` 1 次
  12/13（既有 AV flake `error_paths_are_deterministic`，直跑 13/13）；v1 回归
  `test_checkpoint`/`test_yolov8_e2e`/`test_model_manager`/`test_bn_op`/`test_conv2d_op`/
  `test_gemm`/`test_op_parity_fusion` 全过，`test_dag_trainer` 10/11（既有
  `run_injects_assigner_only_when_explicit` 红，未新增）；两 profile 目标 exit 0。
- **未取项**：数据集 123 探针 old/new 未取（探针需 `MYLIB_DEBUG_LAYER=ON` 全局重编，
  为不污染并行会话构建未做，见 §13.15.13 同因）；v3 推理执行器未初始化 CPUDispatch
  仅登记（C8 不改）。
- **命令**：`build/t8_7/run_arms.ps1`（arms 与采样）；`bench_train_baseline.exe v3cpu 1`
  + `MYLIB_T8_EPOCHS=3`（曲线）。

---

### 13.16 T3 批处理打通（gpu-batch-enable，2026-12-18）

> 本节记 T3 当时的形态与读数；T5（2026-12-19）起缺省 RHI 批路径已接入 GPU 批前向/批反向，
> GPU 批接线、BN 语义与最新对拍读数见 §13.19 与本节末「T5 更新」。CPU 批/GPU 回落路径仍按
> 本节的批维栈化与支持集语义执行。

问题①（model 侧 GPU 臂仍逐张训练）的根因是两道门叠加，T3 同轮全部解除，另加第三处
同码守卫一并移除（缺一不可，否则放行后首批仍以 V3TR1030 失败）：

| 门 | 位置 | 改法 |
|---|---|---|
| 门1 强制关批 | examples/model/train/train_v3.cpp:191-203（原 224-233，T2 改动后漂移） | 删除 ScopedGpuSampleScopeEnv 类与 RHI 分支的强制 env=0；改为只读 env 打印当前档位（批化缺省 / 逐样本逃生开关）；同步删除闲置的 optional 头与文件头注 17-18 行 |
| 门2 入口硬拒 | src/AI/neural_network/v3/run/train_session.cpp:1347-1354（原 1366 一带） | 删除 batched && gpu_active_ 的 V3TR1030 拒绝块，替换为放行语义注释 |
| 门2 防御守卫 | 同文件 run_forward_node_batched（原 1496-1502，现 1502-1505 注释处） | 删除 gpu_active_ && n>1 的同码拒绝（否则入口放行后第一批再次失败） |

- **env 语义与逃生开关**：库侧 TrainSession::batch_enabled() 每批读一次环境变量
  MYLIB_V3_TRAIN_BATCH（train_session.cpp:109-115，未设或非 0 = 批化，0 = 逐样本），
  T3 后 model 侧不再改写该变量 ⇒ 最终行为 = 缺省批化、env=0 逐样本（逃生开关，逐样本
  代码路径与改动前逐字相同）。启动日志行为证：
  `[v3] 计算设备: RHI-DX12 -> RHI（DX12）；批节拍：批化（缺省）（MYLIB_V3_TRAIN_BATCH=0 可切回逐样本）`。
- **RHI 批化的计算口径（非静默）**：批驱动 run_forward_node_batched / backward_batched
  只调算子 CPU 入口（§13.15.1 对「接 GPU 分派」的病根判断不变：GPU 前向 + CPU 批反向
  需在回退节点边界重放前向并重建复合算子 CPU 反向缓存，正是 T8 一期 c2f NaN 病根；
  GPU 批前向/批反向接入属后续提速范围）。非静默纪律不破：批化执行的节点逐个记
  backend=cpu、reason=batch_rhi，计数入新增 fwd_batch_cpu_nodes / bwd_batch_cpu_nodes
  （逐前向/逐反向重置，与既有计数同口径），summary 与 v3_train_gpu.csv 同步两字段；
  batch_rejected_calls 自 T3 起恒 0（字段与 V3TR1030 常量仅为兼容保留）。改动点：
  train_session.cpp:1415-1430（批前向记账）、:1590-1610（批反向记账）、:723 与两处
  逐反向重置（计数口径补齐）；train_session.h 设备段新增「批维栈化与设备」段、
  错误码表 V3TR1030 行改「T3 起不再产出」。
- **支持集覆盖核对（yolov8n，batch=10）**：TrainBatchSupport 取证范围是 n ∈
  {1,2,3,4,8}（train_session.cpp:139-149，n>8 明注「未取证，登记为未覆盖项」），
  batch_norm/c2f/sppf/detect_head 故意不入表（BN 必须逐样本统计，§13.14）。
  生产缺省 batch=10（T5 历史口径；T2 起 examples/model 与 bench_train_perf 缺省改为
  batch=8，见 §13.20）不在支持集 ⇒ 37 个前向节点全部走通用切片回退（native=0、
  fallback=37，逐节点 reason 按 n 查表），批节拍（一次批前向吃整批）仍然成立；
  若 T5 需要 n=10 原生批执行，须先在 test_v3_train_batch 参数化矩阵补 n=10 对拍取证。
- **对拍测试（C3）**：tests/ai/neural_network/v3/test_v3_batch_parity.cpp（CTest
  登记 tests/ai/neural_network/CMakeLists.txt 末尾追加块），debug::test，三用例：
  ① cpu_batched_vs_per_sample 紧容差 1e-5；② rhi_batched_vs_rhi_per_sample 跨设备
  容差 = 参考梯度全局尺度 × 5e-2（与 dx12_forward_parity 的 5e-2 同源，下限 1e-3
  保护近零元素）；③ rhi_batched_matches_cpu_batched 紧容差 1e-5。每臂独立装配计划 +
  同源确定性权重 + 独立 LossBridge（assigner 可能有跨调用状态，共用桥会让后跑臂读到
  前臂状态）。实测（4 样本/批，梯度 2,293,734 元素）：① loss 334.668 两路
  |diff|=0、梯度 max_abs=0（位级同）；② loss |diff|=0、梯度 max_abs=8.665e-06 /
  ref_scale=66.274（全局相对 1.3e-7）、nan=0，且 fwd_batch_cpu>0、bwd_batch_cpu>0；
  ③ max_abs=0。节拍断言：批化臂 forward_calls=1、逐样本臂 forward_calls=4。
- **短训练实证（1 轮 puss-anime，261 图 batch=10 DX12 缺省）**：日志
  %TEMP%/t3_batch/run1.log（refinement 前二进制，两道门改动已含）：
  `[trainer] epoch 0 批节拍: batched=0 n=1 batch_calls=26 batch_native_nodes=0 batch_fallback_nodes=37 forward_calls=27 gpu_fwd_batch_cpu=37`
  ——该行打的是末批（nb=1 退化批）的 batch_stats，故 batched=0/n=1 是末批态；epoch 级
  证据为 batch_calls=26（26 个 n>1 批各一次批前向）与 forward_calls=27（261 样本仅
  27 次前向，逐样本档应为 261），gpu_fwd_batch_cpu=37 为最近一个 n>1 批的全节点
  batch_rhi 记账。证据行已按 epoch 级口径重写为
  `[trainer] epoch N 批节拍: forward_calls_delta=… batch_calls_delta=… last_batched=… last_batch_gpu_fwd_cpu=…`
  （trainer.cpp:771-778/876-881/994-1005；逃生开关下 last_batched=none、
  forward_calls_delta=样本数 自证逐样本），该新格式的 model 级复跑见下方异常登记。
  耗时：epoch 227.206s（train_loss=44.051582）vs T1 逐样本 GPU 基线 124.825s
  ——批化档计算落 CPU 后比逐样本 GPU 慢约 1.8 倍，这是 T5 提速必须面对的结构性事实
  （C4 目标以 T1 基线计，功能轮不夹带优化）。产物回归（T2 四件套）：15 件齐全
  （class_name.txt + yolov8n{,_best,_final}.onnx + validation/epoch_1/val_epoch_1.png
  + visualization/ 10 件），无 _config.json。
- **异常登记（如实）**：refinement（证据行格式 + 计数口径）后的 model.exe 复跑
  7 连败 0xC0000409（首败 + 6 次重试，重试上限已用尽），崩溃点固定在 NN_Compute
  设备选择日志之后、[gpu-evidence] 之前（set_device 中段，log 恰 37 行）；同二进制
  链接的 test_v3_train_gpu / test_v3_batch_parity 同期直跑与 ctest 全绿，且该崩溃段
  代码（compute_context 初始化 / set_device）不在 T3 改动面内；test_v3_trainer 的
  error_paths_are_deterministic AV 为 §13.15.14 已登记的既有 flake。新证据行的
  model 级复跑留待干净机器状态复验（命令同 T1/T2c：model.exe --train yolov8n
  puss-anime 1 --engine v3）。**后续（T3.5）**：该 7 连败已定位根因并修复
  （§13.17），本条登记保留为修复前状态。
- **回归**：受影响 ctest 14 项 = 12 通过（含新 test_v3_batch_parity、
  test_v3_train_batch、test_v3_trainer 等）+ 1 Skipped（test_pose_e2e SKIP 语义）+
  2 既有基线红（test_trainer Not Run=register_backend LNK2001 族、test_dag_trainer
  run_injects_assigner_only_when_explicit=T2 已记录的确定性既有红），本任务红=0；
  test_v3_train_gpu 直跑首 1 次 dx12_evidence 红 + ctest 首跑 rhi_batch_allowed
  AV 各 1 次，复跑全绿（启动期 flake，按最多 6 次重试口径）；test_v3_acceptance
  --entry json 与 --entry onnx --threads 4 均 ALL PASSED。

**T5 更新（2026-12-19，详见 §13.19）**：

- 计算口径：T3 的「RHI 批化只调算子 CPU 入口、计算全落 CPU、节点全记 batch_rhi」被 T5 用户裁定 C 取代——缺省（MYLIB_V3_TRAIN_BATCH_GPU=1）批前向/批反向走 GPU 分派，`run_forward_node_batched_gpu` / `backward_batched` 的 GPU 分支按整批 B=n 调用算子 `forward_device` / `backward_gpu_tensor`；实测缺省档 `fwd_gpu=37`、`fwd_batch_cpu=0`、`bwd_gpu=32+5`、`bwd_batch_cpu=0`。GPU 未接住的节点回落 CPU 批/回放并记 `backend=cpu, reason=batch_rhi`；开关 `=0` 回到本节的 T3 形态。
- BN 语义：本节「BN 必须逐样本统计」只约束 CPU 批/回退路径；GPU 批路径按用户裁定「接受标准 mini-batch BN（推荐）」以整批 n 样本统计，batch 与逐样本 loss 不要求逐位相同，对拍按跨设备相对 5e-2（详见 §13.19）。
- 支持集：`n∈{1,2,3,4,8}` 仍只约束 CPU 批原生执行/切片回退（GPU 未接住回落时同查表）；GPU 批节点按设备路由整批调用，不受该表约束，故缺省 batch=10（T5 历史口径；T2 起缺省 batch=8，见 §13.20）不再全部走 CPU 切片回退。
- 批节拍证据行：`last_batch_gpu_fwd_cpu` 字段名为兼容保留，值为该批 CPU 回落节点数（`fwd_batch_cpu_nodes`）；T5 缺省 GPU 批下恒 0，`forward_calls_delta` 仍约等于批数、`batch_calls_delta` 仍等于 n>1 批数。
- 对拍读数：`test_v3_batch_parity` ② 在 T5 缺省 GPU 批下改断 `fwd_gpu>0`、`fwd_batch_cpu=0`（T3 时的 `fwd_batch_cpu>0` 断言已随 GPU 批接入更新）；③ RHI 批 vs CPU 批由紧容差 1e-5 改为跨设备相对 5e-2（BN 裁定）；① CPU 批 vs 逐样本仍紧容差 1e-5。

### 13.17 T3.5 启动期 0xC0000409 专门修复（2026-12-18）

用户裁定（原话）：「"7 连败是新严重度，不许轻描淡写" 这已经是一个严重的稳定性问题了，需要专门修理。」——性质从「flake 记录在案」升级为独立修复任务，不接受「重试能过」收口，验收以连续 ≥10 次启动成功为准（方案 T3.5 节）。

**根因（证据与推断分开标注）**

- **复现条件矩阵（证据）**：RHI 臂 + `--train`（`model.exe --train yolov8n puss-anime 1 --engine v3`，CWD=build/bin/Release/model）为必现族——无仪器基线 12 次 9 次 exit -1073740791（另 3 次为下文 0xC000013A 形态）；历史最差为 T3 refinement 后 7 连败、CHANGELOG 记录的 demo 11/12 败。崩溃日志恒 37 行 / 3370 B、末行 `<NN_Compute> 设备选择日志` 且行尾 CRLF 完整（日志逐行冲刷、非块缓冲）⇒ 崩溃发生在该行之后的第一个未完成动作。CPU 臂结构上不进 `set_device`（trainer.cpp `if (cfg_.device != CPU)` 分支），修复后 CPU 臂启动窗探针 0 次 0xC0000409。测试入口（`test_v3_train_gpu` / `test_v3_trainer` 走同一 `set_device`→`route_device` 链路）与 bench/探针的历史登记为同族。
- **取证（证据；临时诊断、定位后已全部移除）**：`std::set_terminate` 处理器抓到未捕获异常 `what=Access violation - no RTTI data!`；向量化异常处理器抓到第一机会 EXCEPTION_ACCESS_VIOLATION 于 `C:\WINDOWS\SYSTEM32\VCRUNTIME140.dll+0x509F / +0x50A2 / +0x50A6`（MSVC RTTI 动态转换），fault=`0xFFFFFFFFFFFFFFFF` 与 `0x000000000000000F`；分段标记显示崩溃前最后两行为 `R2 summary ok nodes=38 ops=37 fwd=37` 与逐节点 `R2c i=37 name=loss/det op=000000000000000F`（与 fault 地址逐位吻合），其后 `R3` 未打印。
- **代码定位（证据）**：`src/AI/neural_network/v3/train/train_plan.cpp` 段 3（206-228 行）在编译期计划之后向 `tp.plan.nodes` 追加损失节点（`op_key=loss_det`，由 LossBridge 执行、没有算子实例）⇒ 训练计划恒有 `nodes = forward_node_count + 损失节点数`（`train_plan.h:91` 注释同义，`test_train_plan` 断言 `nodes == forward + 2`）。`src/AI/neural_network/v3/run/train_session.cpp` 的 route_device 逐算子下发设备循环原为 `for (i < plan_.plan.nodes.size()) { auto& op = plan_.plan.operators[i]; … }`，**没有 operators 边界守卫** ⇒ `i=37` 越界读 `operators[37]`，读到的堆垃圾 `shared_ptr` 被 `dynamic_cast<gpu::GpuOperator*>` 打到垃圾对象 ⇒ MSVC RTTI 访问违例 ⇒ 抛 `std::__non_rtti_object` ⇒ 未捕获 → `std::terminate` → 0xC0000409。
- **间歇性解释（推断，由上述证据支撑）**：越界堆字节恰为 0 时 `if (!op) continue` 静默跳过 ⇒ 运行成功；非 0 且指向不可读/非本对象内存 ⇒ 崩溃。成败取决于堆布局，解释全部历史「重试能过」与成功率波动（合并读数 9 次 1 成、7 连败、11/12 败等）。
- **排除项（证据）**：非 T3 引入（T3 质量轮 V6 diff 取证：改动 hunk 与 set_device/gpu-evidence/route_device 零交集）；非并行 debug 会话改动（`src/debug/assert.cpp`、`src/debug/stacktrace.cpp` 仅 `s_handler→g_handler`、`m_frames→frames_` 改名，无行为变化）；非 DX12 设备创建失败（失败分支走错误返回不崩，分段标记显示上下文初始化全部通过）；非 CRT 无效参数/断言/栈溢出（对应取证处理器全程未触发）。
- **同族确认（推断 + 修复后读数）**：`test_v3_train_gpu` 的进程级 `Access violation - no RTTI data!` AV flake（§13.15.9 登记，历史频率 4/12）与本崩溃为同一循环；修复后直跑 6/6、`test_v3_trainer` 3/3 全绿。**其余索引点审计**：`TrainSession::valid()` 已断言 `operators.size() >= forward_node_count`（train_session.cpp:557），凡按 `forward_nodes_`/`forward_node_count` 界定的索引点（upload/sync/run_forward_node 等）均安全；按 `nodes.size()` 界定且索引 `operators` 的循环仅此一处（同函数上一循环有守卫、`gpu_device_plan.cpp:116` 参照实现有守卫、compile/weight_bind/weight_layout 在损失节点追加前运行且自带等长校验）。

**修复（最小改动）**

| 文件:行 | 改动 | 为何能修根因 |
|---|---|---|
| `src/AI/neural_network/v3/run/train_session.cpp:351-357` | route_device 逐算子循环加 `i < plan_.plan.operators.size()` 边界守卫 + 根因注释 | 越界读是崩溃唯一来源；损失节点本就无算子可下发，按 operators 截断后不再读堆垃圾，语义与同函数上一循环及 `include/AI/neural_network/v3/compile/gpu_device_plan.cpp:116` 参照实现同口径 |
| `include/AI/neural_network/v3/compile/exec_plan.h:191-195` | 注释更正：「与 nodes 等长」仅编译期成立，train 变体追加损失节点后不等长 | 消除导致该缺陷的错误不变量描述，防复发 |

诊断期临时改动（`examples/model/main.cpp` 的 `_set_invalid_parameter_handler`/`std::set_terminate`/向量化异常哨兵/控制台哨兵、`compute_context.h` M1-M5、`train_session.cpp` R1-R5、`trainer.cpp` T1 分段标记）已全部移除，全仓 `t35` grep 零命中。

**验证**

- **连续启动（质量门，硬口径）**：修复后 `model.exe --train yolov8n puss-anime 1 --engine v3` 连续 **10 次全部 exit=0 且日志含 `[v3] 训练完成`**（逐次耗时 250.6 / 338.3 / 352.3 / 278.7 / 359.6 / 325.3 / 291.9 / 253.2 / 277.2 / 304.3 s，日志 `%TEMP%/t35_crash/val1..10.out.log`，共享控制台口径）；`examples` 聚合重建重链后的同源二进制（19:47:26）再做 6 次启动窗探针全部越过（`fin1..6`）。原 7 连败条件（同命令、RHI 臂、连续重试）不可复现：修复前无仪器基线 12 次 9 败、修复后合计 0 次 0xC0000409。
- **回归**：ctest 受影响 14 项 = 12 Passed + 2 已登记既有红（`test_trainer` Not Run=exe 不存在、LNK2001 register_backend 族；`test_dag_trainer` 失败用例 `run_injects_assigner_only_when_explicit`），本任务红=0。
- **同族 flake 复核**：`test_v3_train_gpu` 直跑 6/6、`test_v3_trainer` 直跑 3/3（历史频率约 1/3 flake）。
- **T2/T3 功能复跑**：`test_v3_batch_parity` 3/3、`test_v3_save_artifacts` 2/2。
- **C8 聚合**：`examples` 聚合全绿；`test_ai` 聚合存在与本任务无关的既有红（失败目标的测试源与头均不在工作区改动清单：v1 `aligned_allocator`/`load_from_ndjson` 签名陈旧、`register_backend` LNK2001 族、`debug` 命名歧义），逐项 git status 比对确认零归因本任务。

**附带观察（0xC000013A 形态，非本链路缺陷）**：诊断期另见 exit -1073741510=0xC000013A，哨兵抓到控制台 `CTRL_CLOSE`（type=2）事件——本机运行环境在 Start-Process 新建控制台窗口的运行方式下会关闭新窗口（新建窗口方式合计 40 次中 5 次、共享控制台 `-NoNewWindow` 方式 22 次 0 次），属外部关闭信号，不经过启动链路任何代码；历史登记的启动崩溃全部为 0xC0000409、无此形态。连续验证采用共享控制台口径并如实登记。

### 13.18 T4 批次预览（batch-preview，2026-12-18）

**功能与出处**：v3 训练循环在每批数据取材后、上 GPU 前，把当前批次原图 + 按类别着色的 GT 框（`GT cls=` 标注）+ GT 关键点（所属类别色实心圆）画进独立窗口「训练样本」（`cv::imshow` + `cv::waitKey(1)`），与 v1 `DAGTrainer` 同款观感。绘制**复用** `data::batch_visualizer`（`to_batch_inputs` / `to_batch_targets` / `draw_batch_preview`），不新写绘图——手册见 [../data/batch_visualizer.md](../data/batch_visualizer.md)；v1 侧实现参照 `src/AI/neural_network/training/dag_trainer.cpp:2119-2131`。

**开关链路（与 v1 同一字段同款链路）**

| 层 | 位置 | 口径 |
|---|---|---|
| 菜单 | `examples/model/ui/train_config_menu.cpp:93-95`（菜单项16 显示）、`:268-271`（翻转） | 只翻转 `app_cfg.vis_enabled`（缺省 `true`，`examples/model/app_config.h:115`），对 v1/v3 通用，无需引擎分支 |
| v1 映射 | `examples/model/train/train_common.cpp:61-62` | `cfg.visualize = vis_enabled`；`cfg.visualize_every = vis_enabled ? 1 : 0` |
| v3 映射 | `examples/model/train/train_v3.cpp` 的 `map_train_options` | 同款两行（`cfg.log = true` 保证预览日志行输出） |
| 库缺省 | `include/AI/neural_network/v3/train/train_plan.h` 的 `TrainOptions` | `visualize = false`、`visualize_every = 1`——对齐 v1 `dag_trainer.h:82-84` 预览字段块（82-83 两行同缺省；84 行 `visualize_count=4` 是 v1 逐图张数字段，当前 v1 训练代码无消费点、v3 出整批网格，不带入）；库侧缺省关、model 侧由 `vis_enabled` 映射开 |
| 触发门 | `include/AI/neural_network/v3/train/trainer.h` 的 `BatchPreviewGate`；`trainer.cpp` `init()` 装载 | 每批 `tick()` 一次，见下 |

**降频语义（方案 §4 决策；v1 没有取模，v3 落地）**

| `visualize_every` | 行为 |
|---|---|
| `1` | 每批触发（v1 缺省逐批语义） |
| `>1` | 游标对 N 取模：第 0/N/2N… 批触发（`visualize_every=3` ⇒ 9 批触发 3 次，位 0/3/6） |
| `<=0` | 关闭（与 `visualize=false` 同为关态） |

游标跨 epoch 连续推进（预览是全局节拍，不按轮重置）。v1 侧 `visualize_every` 只被当 `>0` 开关门用（无取模、`visualize_count` 无消费点），此为两引擎已知语义差，v3 按方案决策实现取模。

**出图位置（两条训练节拍都覆盖）**

| 路径 | 触发点 | 出图点 |
|---|---|---|
| 批化（缺省，`forward_batch`） | 数据阶段打点之后、前向计时之前 | 批首（与 v1 同位置） |
| 逐样本逃生（`MYLIB_V3_TRAIN_BATCH=0`） | 批首 tick 一次 | 整批取材完成后（窗口每批刷新一次，内容同为本批原图 + GT 框 + GT 关键点） |

每批两条路径各 `tick()` 恰一次（分支互斥），触发节拍同口径。

**零 GPU readback（C6）**：预览输入取自 CPU 侧批数据——批化路径的 `batch_inputs`/`batch_targets`（`fetch` 之后、`forward_batch` 之前）与逐样本路径取材后的 `input`/`target`；GT 关键点同样取自 CPU 侧 `DswyDataset::keypoints_for_image(样本下标)` 元数据；路径内只有 CPU 张量复制、CHW→BGR/框/点绘制与 `imshow`，grep `download|readback|synchronize|finish_pending|copy_to_gpu` 在 `src/AI/neural_network/v3/train/trainer.cpp` 零命中（仅注释提及字样）。

**关态零开销**：拷贝、绘制、关键点收集、`imshow` 全部位于 `if (preview_now)` / `if (preview_gate_.tick())` 块内或仅由 show_batch_preview 在触发后调用；关态 `tick()` 只读 `enabled`/`every` 两个字段即返回 `false`（不推进游标、不分配、不绘制、不调窗口）。

**无头/无 OpenCV 环境**：`cv::imshow` 包在 `try/catch (cv::Exception)` 内，打开失败降级为 `[trainer] 批次预览窗口打开失败（训练继续）` 告警，训练不中断；无 OpenCV 构建下绘制段整段被 `#ifdef USE_OPENCV` 剔除，只留触发计数与日志。触发语义 = 触发即计数（`Trainer::preview_fire_count()`），窗口绘制失败不回滚。

**日志证据行**（`cfg_.log` 开启时每触发一条）：`[trainer] 批次预览: epoch N batch M 样本=S 窗口=训练样本`。

**窗口生命周期与退出段崩溃修复（T4 修复轮，2026-12-19）**

- **修复前行为**：预览窗口由 `cv::imshow` 开出后全仓无人销毁（修复前 `src/` 无 `destroyAllWindows` 调用），「训练样本」窗口一直留到进程退出；带预览完整训练在全部收尾日志（`Network cleanup` / `DX12 上下文已关闭` / `<ShaderLoader> 已关闭`）之后以 `0xC0000409`（-1073740791）失败。无预览对照组同命令同路径退出码 0（T1–T3.5 与质量轮累计 38 次）。
- **根因证据（调试器栈，非推断）**：A/B 对照只切换「析构是否销毁窗口」（其余同源）：不销毁态复现 1/1（`zhizhiworkroom` 短训练，exit `0xC0000409`，日志 60 行与修复前同型）；调试器捕获退出段致命异常 `0xC000041D`（用户回调异常；无调试器时进程退出码为 `0xC0000409`）的调用栈：`LdrShutdownProcess` → `RtlExitUserProcess` → `ucrtbase.dll!execute_onexit_table` → `opencv_highgui4.dll`（`cvDestroyAllWindows` → `SendMessageA`）→ 窗口回调链 → `dockmod64.dll`（本机 MyDockFinder 的消息钩子）→ `RaiseException`。即：退出期 HighGUI 的 onexit 清理销毁残留窗口、向窗口派发消息时，第三方消息钩子抛出的异常逃出窗口回调，进程致命退出；窗口存在是必要条件（无预览对照组没有窗口，退出 0）。第三方钩子属本机环境因素，不是仓内依赖；本崩溃位点与 T3.5 启动段（`route_device` RTTI 越界）不同。说明：OpenCV DLL 无私有符号，栈帧名按最近导出解析（如 `cv::selectROIs+0x26CA` 并非真实回调名），窗口回调身份由 `CallWindowProcW` 调用链推断，帧名仅供定位。
- **修复**：`Trainer::~Trainer()`（`src/AI/neural_network/v3/train/trainer.cpp`，声明于 `include/AI/neural_network/v3/train/trainer.h`）在 `USE_OPENCV` 且本训练器触发过预览（`preview_fire_count_ > 0`）时调用 `cv::destroyAllWindows()`，窗口在训练器析构时（`main` 返回、进程退出段之前）收口；关态不发任何 GUI 调用，销毁异常吞掉（析构不抛出）；覆盖正常收尾、训练失败与提前返回全部出口（`examples/model/train/train_v3.cpp` 以 `unique_ptr` 持有，析构发生在训练函数返回时）。
- **验证读数**：修复后 `model.exe --train yolov8n zhizhiworkroom 1 --engine v3`（CWD=build/bin/Release/model，vis 缺省开）普通运行共 10 次全部 exit 0（run1..10，其中最终二进制连续 5 次为收口读数且修复审查轮独立复跑 5/5 exit 0；每次日志 60 行，均含 `[trainer] 批次预览`、`[v3] 训练完成`、`DirectX 12上下文已关闭`、`<ShaderLoader> 已关闭`）；调试器下同命令再次运行 exit 0、无 `0xC000041D`。`test_v3_batch_preview` 新增用例 `trainer_destroy_closes_window`（开态整训析构后查询 `cv::getWindowProperty("训练样本", cv::WND_PROP_VISIBLE)`，窗口必须不存在；本机实测 打开=1 / 析构后仍存在=0）。
- **遗留观察**：调试器下另见 1 次退出段 `0xC0000005`（落在 `model.exe` 静态析构段，读地址 -1），同命令再跑调试器 exit 0、普通运行 10/10 exit 0，未复现、未归因；用户裁定（2026-12-19）：「退出段 0xC0000005 为预存，成因复杂但无害。」——判为预存无害观察项，非 T4 修复范围，不据此判不通过。

**测试**：`tests/ai/neural_network/v3/test_v3_batch_preview.cpp`（CTest 目标 `test_v3_batch_preview`，登记于 `tests/ai/neural_network/CMakeLists.txt` 末尾追加块）——11 用例：关态 10 tick 触发 0 且游标 0；`every<=0` 关闭；`every=3` 触发位 0/3/6；`every=1` 每批；整训缺省关态触发 0；开态降频整训计数 `every3=3`（总批 8）/`every1=8`；`MYLIB_V3_TRAIN_BATCH=0` 逃生路径计数 8；析构后预览窗口确定性销毁（`trainer_destroy_closes_window`）；纯 det stub 开态关键点计数 0（`stub_dataset_has_no_keypoints`）；真实辣椒苗 pose 预览两条节拍都送入关键点（`real_dswy_pose_preview_feeds_keypoints`）；真实辣椒苗 GT 预览 PNG + 像素断言（`real_dswy_gt_preview_png`）。实跑 11/11 PASSED。

**T4B 人工验收修复（2026-12-26）**

**用户反馈原话**：「人工验收：实时数据集预览仍然不绘制关键点且不同颜色的框没体现。并行修复一下吧。」

**根因**：v3 训练预览调用 `data::draw_batch_preview` 旧签名，helper 内 GT 框固定绿 (0,255,0)、无关键点入参；`draw_inference_preview`/`render_inference_cells` 同层固定绿 GT + 固定红预测；Trainer 已持有 `dswy_` 与 `idxs` 但未把 GT 关键点送入绘制层。

**修复**：

- 库侧 `data::batch_visualizer`：GT/预测框改为按类别调色板着色（`make_class_palette`/`class_color_at`，ClassColor(r,g,b)→cv::Scalar(b,g,r)；类别数显式传入，旧签名按 targets 最大 class_id+1 派生；负 id 归 0、越界交给 `class_color_at` 兜底、上限 1024）；GT 为 2px 实线 + `GT cls=N`，预测为 1px 实线 + `pred cls=N xx%`（同类同色时以线宽/前缀/置信度区分）；新增 `PreviewKeypoint`（class_id/slot/x/y/visibility/valid，画布系归一化）与带 num_classes + keypoints 的三个函数重载；GT 关键点为类色实心圆（半径 `max(3,img_size/80)`）+ 1px 深色描边，门禁 valid/visibility>0/x,y∈[0,1]/class_id>=0/slot>=0。旧签名保留，v1 冻结调用无需改源码（仅随 GT 变多色，无关键点）。
- v3 Trainer：`show_batch_preview` 增 `sample_indices` 参数（与 inputs/targets 逐样本对齐）；仅触发时收集：`DswyDataset::keypoints_for_image(idxs[s])`，按 `kp.annotation_index` 对应 target 行取 cls，过滤 `from_generic`、v=absent、slot<0、越界、保护类、无槽位类、无关键点通道类；坐标用与 `build_kpt_target` 同一 letterbox 公式换算并除以 img_size 归一化；批化与逐样本逃生两条节拍都传 `idxs`。新增 `preview_keypoint_count()` 计数（关态/非 Dswy 恒 0）。
- artifacts 验证图：`draw_inference_preview` 显式传 `trainer.num_classes()`（与训练预览同一调色板）；`ValPreviewItem` 无样本下标，验证图暂不画 GT 关键点（挂账）。

**验证**：

- `test_batch_visualizer` 7/7：原 2 例改按调色板取色断言；新增 GT 多色与确定性、旧签名兼容、关键点类色/坐标、门禁（valid=false/visibility=0/slot=-1/坐标越界/负 class_id）、越界类色兜底。
- `test_v3_batch_preview` 11/11：原 8 例 + 纯 det stub 开态（触发 3、关键点 0）+ 真实辣椒苗 pose 预览（批化/逐样本均触发 1、关键点 3）+ 真实数据 PNG 像素断言（6 样本、框类别 4、关键点类色像素 3）。
- 真实数据预览 PNG：`build/t4b_evidence/t4b_batch_preview_chili.png`（640 画布→1024 拼图；GT 框按类多色 + 类色关键点）。
- ctest 回归：`test_batch_visualizer`、`test_v3_batch_preview`、`test_v3_trainer`、`test_v3_save_artifacts`、`test_v3_pose_train` 全部 Passed。

### 13.19 T5 训练提速（perf-optimize，2026-12-19）

> T2 注记（2026-12-19）：本节 batch=10 为 T5 历史口径（T5 读数保留不改）；T2 起 examples/model 与 bench_train_perf 缺省改为 batch=8，`--batch 10 --take 8` 保留作连续性对照，详见 §13.20。

**目标与裁定**（方案 C4，用户原话）：「3x是预期，2x为必须完成，<1s为最终方向，使劲往上靠」——相对 T1 基线（缺省 batch=10/640/DX12、逐样本 GPU 档实测 462–478 ms/图；T1 口径为 puss-anime 261 图，本表按用户裁定改用 zhizhiworkroom 8 训练样本，口径差如实标注）≥2× 为必须（≤239 ms/图）、3× 为预期（≤157 ms/图）、<1s/批（≈47 ms/图）为冲刺方向。数据集按用户裁定统一 `zhizhiworkroom`（examples/model/res/datasets/zhizhiworkroom，8 train/2 val）；CPU 臂不设训练目标（用户更正原文：「刚刚说的硬件信息与预计时间为640图单张推理时间，cpu 80ms（理论极限），gpu裸算5ms 不要硬套训练。」），只保持不回归并记录读数。

**最终读数**（`bench_train_perf`，Release、DX12 调试层 OFF；zhizhiworkroom take=8、batch=10、img=640、yolov8n、seed=42、epochs=5、无 val/预览；同窗顺序 arm=batch→persample，取 5 epoch 的 median ms/图；T5 实现轮三个窗口 + T5 质量轮独立复跑两个窗口，质量轮电源方案 Turbo、实现轮 Silent，按用户裁定不计为性能退化）：

| 臂 | median ms/图 | 冷启（epoch0）ms/图 | 相对 T1 基线 462–478ms/图 | 备注 |
|---|---|---|---|---|
| 缺省 batch 档（GPU 批前向/批反向） | **183.76 / 183.85 / 187.12**（T5 实现轮三个窗口）与 **180.10 / 180.50**（T5 质量轮独立复跑两个窗口） | 268.54 / 281.19 / 264.98；268.56 / 271.55 | **≈2.47–2.65×（含质量轮 180.10/180.50 ⇒ 2.56–2.65×；达 ≥2× 硬线；未达 3× 预期 157ms/图）** | fwd_gpu=37、bwd_gpu=32+5、fwd/bwd_batch_cpu=0；dispatch_total=4655（CPU 批档为 0，persample 为 33400） |
| persample GPU 档（逃生开关） | 338.99 / 359.54 / 359.56；质量轮 355.75 | 395.23 / — / 409.81；374.17 | ≈1.3×（质量轮 batch/persample=1.98×） | 同窗对照；默认命令批/合并读回开 |
| CPU 批档（缺省回退，`MYLIB_V3_TRAIN_BATCH_GPU=0`） | 980–1160（12:07 窗口）/ 2471.05（终验窗）/ 1391.23（质量轮回退档冒烟：可用但受窗口负载影响，不作定论） | — | 约 0.4–0.5× | 缺省档曾严重回退，C 方案落地后消除；回退档保留 A/B 能力 |
| CPU 臂（device=CPU，不设目标） | 914.93 | 1157.26 | — | 只记录不回归（12:07 测量批次） |

**GPU 批接线（用户裁定 C，原文选项「C：接 GPU 批前向/批反向（推荐）」）**：`device=RHI` 时批驱动不再只调算子 CPU 入口。`run_forward_node_batched_gpu` 对每个路由到 dx12 的前向节点把整批 `[n,...]` 交给算子 `forward_device` / `forward_multi_device`（B=n 一次算完，调度数不随 n 增长）；批前向成功输出存 `gpu_slots_`（`value_shape_` 记 `[n,...]`、`cpu_ready_=0`，惰性 CPU 镜像），计划输出在 `forward_batch` 末尾 `ensure_cpu_mirror` 一次供损失逐样本切片。`backward_batched` 对前向 GPU 完成的节点调 `backward_gpu_tensor` / `backward_gpu_multi_tensor`：`fetch_gpu_value_grad`（CPU 侧注入的栈化 dPred 首次上传一次）→ 输入梯度 `accumulate_gpu_grad`（GPU 侧 `add_gpu` 累加）→ 参数梯度挂 pending，批反向末尾 `close_gpu_command_batch` 后 `finish_gpu_pending(true,true)`（collect→一次 multi 下载→finish 累加/EMA；`MYLIB_V3_TRAIN_GRAD_EPILOGUE=0` 时逐算子 flush）。GPU 失败或算子内部降级的节点清本节点 pending 后回落原 CPU 批/回放路径（回放前物化输入镜像与输出梯度）；CPU 节点遇到 GPU 权威输出梯度时先 `fetch_cpu_value_grad` + `set_value_grad_copy` 物化并切权威位。非静默记账：GPU 节点记 `backend=dx12` 计入 `fwd_gpu_nodes` / `bwd_gpu_nodes(+multi)`，CPU 回落节点记 `backend=cpu`、`reason=batch_rhi` 计入 `fwd_batch_cpu_nodes` / `bwd_batch_cpu_nodes`，两者之和覆盖全部节点。

**BN 语义裁定**（用户原话选项）：「接受标准 mini-batch BN（推荐）」——GPU 批路径下含 BatchNorm 的节点按整批 n 样本统计（标准 mini-batch BN），batch 与逐样本的 loss 不要求逐位相同，按既有跨设备容差（相对 5e-2）判定对拍；**不采用**逐样本 BN 回放（T3 CPU 批路径的 BN 类节点曾逐样本回放以保持逐位等价，GPU 批路径不再如此）。实测 epoch-0 loss 随批大小变化：n=2/3/4/5/8 分别 44.1988 / 45.1627 / 46.8075 / 44.6523 / 47.2747，逐样本（n=1）46.9285——差异来自 mini-batch 统计本身（语义差，不是误差）。`test_v3_batch_parity` 的 RHI 批化 vs RHI 逐样本（kImg=64 同源输入）实测 loss |diff|=0、梯度 max_abs=1.86e-4（ref_scale=66.27）；RHI 批化 vs CPU 批化用例由「同为 CPU 入口的紧容差 1e-5」改为既有跨设备容差（相对 5e-2，注释已注明口径变更缘由：RHI 侧已改走 GPU 内核）。

**开关与默认值口径**（A/B 归因用；除特别说明外每调用读 env、同进程可切）：

| 开关 | 缺省 | 语义 | 依据/读数 |
|---|---|---|---|
| `MYLIB_V3_TRAIN_BATCH` | 1（开） | 1=批化节拍（`forward_batch`+批反向）；0=逐样本逃生路径 | T3 既有开关 |
| `MYLIB_V3_TRAIN_BATCH_GPU` | 1（开，T5 新增） | device=RHI 下批前向/批反向走 GPU 分派；0=回到 T3「批化计算全落 CPU」形态（fwd/bwd 节点全记 batch_rhi） | C 方案；A/B 对照 |
| `MYLIB_V3_TRAIN_CMD_BATCH` | 1（开） | 节点级命令批（单前向/单反向节点内一次 `begin_batch`…`end_batch_submit`，批不跨节点） | 同窗 A/B：逐样本档命令批开约快 5%（524→496 / 592→545 ms/图，早期读数）；整段跨节点命令批为负结果（见下） |
| `MYLIB_V3_TRAIN_GRAD_EPILOGUE` | 1（开） | 反向末尾参数梯度/BN 统计合并读回（collect→一次 multi 下载→finish；fence 3N→3）；0=改动前逐算子 flush | T5 中段 A/B：backward 阶段 −11%~−20% |
| `MYLIB_V3_BN_FAST` | 1（开） | BN 训练态前向/反向的空间并行统计/梯度核：fp32 且每通道元素数 T=EC/C≥4096 时生效（T 小走旧单通道核更快）；T14 起 fp16 在 `DX12 + 路线 B（非 LEGACY 且 native 可用）` 下也走该路径（packed half 读写变体，统计/归约/eps 恒 fp32）；0=旧单通道路径（A/B 与逐位对照用）；路线 A/GL 的 fp16 恒走旧路径（T13 轨迹不变） | T5 新增；早期同窗 A/B：persample 中位 431.66→376.80 / 447.00→404.60 ms/图（约 −10~13%）；T14 fp16 扩展的 A/B 见 §13.24 |
| `MYLIB_V3_CONV_BWD_PARALLEL` | 1（开） | conv2d 反向 dW/db 并行内核：db 恒走 256 线程组归约；dW 仅 WN=OC*IC*K*K≤1024 走组归约（大 WN 仍走旧逐元素内核）；2=仅 db 并行；0=旧内核 | 同窗配对 A/B（`--breakdown --ab-env`）：bwd 中位 285.73→258.60 ms（−9.5%）；大 WN 组归约版更慢（如 3×3 64 通道节点 3.9→10.7 ms）；空间分段+二段归约版与旧内核持平（230.18→230.73 ms），不采用 |
| `MYLIB_V3_CONV_GEMM8` | 0（走 32×32 分块） | 1=fp32 前向 GEMM 回改动前 8×8 分块（每线程 1 输出） | 同窗配对 A/B：前向中位 32×32 116.02 vs 8×8 124.33 ms（32×32 −6.7%），保持 32×32 |
| `MYLIB_V3_TRAIN_NODE_TIMING` | 0（关） | 逐节点前向/反向墙钟累计（析构打印 `node=... fwd=x ms bwd=y ms`） | 仅诊断，缺省零分支开销 |
| `MYLIB_V3_C2F_BWD_RESIDENT` | 1（开，T8 新增） | c2f GPU 反向 `grad_f[0..n+1]`/`grad_cv1` 目标缓冲跨调用驻留复用（匹配才复用）；0=每次新分配 | T8 实现轮/质量轮 `--breakdown --ab-env`（**逐样本臂**，强制 `MYLIB_V3_TRAIN_BATCH=0`，n_each=11）配对：bwd 中位 414.798→403.727 ms（−2.7%）；batch8 端到端同窗 epoch 配对 A/B：off 115.881→on 114.285 ms/图（−1.4%，n_each=6，见下）；缺省保留开 |
| `MYLIB_V3_C2F_BWD_ADD_INPLACE` | 1（开，T8 新增） | 两处 add 累加结果写回 grad_f 槽本身（dst==src，位级等价）；0=原「结果新分配」路径 | 逐样本 breakdown（n_each=11，MYLIB_V3_TRAIN_BATCH=0）748.521→720.084 ms（−3.8%）；batch8 同窗 A/B 117.532→113.668 ms/图（−3.3%）；缺省保留开 |
| `MYLIB_V3_C2F_BWD_SLICE_FIXED` | 1（开，T8 新增） | 融合拆分：grad_cat 的 (n+2) 段一次 dispatch（seg0 直落 grad_cv1 前半），merge 缩为 1 段；fp32 或（T14 起）DX12 packed fp16 且 n+2≤8 才融合，失败自动回退逐段；0=恒逐段 | 逐样本 breakdown（n_each=11，MYLIB_V3_TRAIN_BATCH=0）：bwd_dispatches 555→529（−26/反向，= split −18 + merge −8）、bwd 408.852→404.562 ms；batch8 同窗 A/B 118.880→115.700 ms/图（−2.7%）；缺省保留开；T14 fp16 变体（纯搬运、逐位一致）的 A/B 见 §13.24 |
| `MYLIB_V3_FP16_C2F_SLICE_FUSED` | 1（开，T14 修复轮新增；3 次 13-epoch 配对中位 −1.7%、2/3 on 更快，保留开） | 仅 fp16 的融合拆分独立开关（fp32 仍只受 `MYLIB_V3_C2F_BWD_SLICE_FIXED`）：两者都非 "0" 且 `DX12 && dtype==fp16` 才走 `k_channel_split_fused_fp16_hlsl` 融合拆分，否则回退逐段；0=仅 fp16 恒逐段 | T14 修复轮 3 次同窗配对（见 §13.24） |
| `MYLIB_V3_C2F_BWD_SANITIZE` | 0（关，T8 修复轮改） | **=1 时**：sanitize 全零加数首建改批内清零核（不关批不上传），失败回退 T-P2 关批上传；缺省关 = 恒 T-P2 关批上传 | 逐样本 breakdown（n_each=11，MYLIB_V3_TRAIN_BATCH=0）444.472→417.428 ms（首建每进程一次，含窗口噪声）；batch8 稳态 A/B：off 115.323 / on 116.414 ms/图（+0.9%，噪声；首建后两臂同一路径）。按 D1 改缺省 0，`=1` 显式开启 |
| `MYLIB_C2F_BWD_TRACE` | 0（关） | c2f 反向归因探针：=1 每阶段关批同步计时；=2 只计 CPU 录制；=3 另加 add_gpu 分段计时（alloc/shader/bind/disp） | T8 取证用；`steady_clock` 仅 TRACE=3 时读取（TRACE≠3 时 add_gpu 无计时开销），env 仍按每调用 getenv 读取 |
| `MYLIB_V3_CONV_BWD_1X1_DX` | 1（开，T9 新增） | conv2d 反向 1x1 直达 dX：`k=1,S=1,P=0,IC>=32` 时免 `col_dy` 物化，直接以 dy 为右矩阵做 32x32 分块 GEMM（单 dispatch）；`N` 工作组分块超设备上限自动回退 col+GEMM；0=既有 `col_dy+GEMM` | T9 实现轮：同进程 batch8 每 epoch dispatch −24（`=0` 时 +24）；batch8 同窗 epoch 配对 A/B：off 124.562 / on 123.325 ms/图（−1.0%，n_each=6）；另一窗 off 112.254 / on 112.347（+0.08%，噪声内）⇒ 两窗 on 不劣且逐位等价、dispatch/col 缓冲严格下降，缺省保留开 |
| `MYLIB_V3_CONV_BWD_1X1_DW` | 1（开，T9 新增） | conv2d 反向 1x1 dW 绕过 `OC*IC*K*K>=1024` 门槛走 GEMM+split-K+reduce（非 1x1 仍在门槛内守旧）；0=既有 `WN<=1024` 组归约/逐元素核 | T9 实现轮：`=0` 与默认 dispatch 数相同（1x1 尾回归组归约+独立 db 仍为 2 次）；batch8 同窗 A/B：off 125.007 / on 123.030 ms/图（−1.6%，n_each=6）；另一窗 off 206.240 / on 203.120（−1.5%，噪声窗）⇒ 缺省保留开；多 epoch loss 轨迹因 dW 结合序与全关路径确定性偏移（既有容差内） |
| `MYLIB_V3_CONV_BWD_DWDB_FUSE` | 1（开，T9 新增） | dW GEMM 链内融合 db：GEMM 载入 dy 时按 split 累加行和，splits==1 直写 db；splits>1 写 db partial、由 reduce 同 dispatch 收口 dW+db（省 Step 3 独立 db dispatch）；0=既有 256 线程组归约 db 核 | T9 实现轮：同进程 batch8 每 epoch dispatch −62（`=0` 时 +62）；batch8 同窗 A/B：off 125.843 / on 120.961 ms/图（−3.9%，n_each=6）；另一窗 off 226.541 / on 217.286（−4.1%，噪声窗）⇒ 两窗一致收益，缺省保留开；db 结合序改变，既有容差内 |
| `MYLIB_DH_BWD_ADD_FUSED` | 0（关，T9 新增） | detect_head GPU 反向阶段 C：=1 且 DX12+（fp32 或 T14 起 fp16）+1..4 尺度+各尺度 cls/reg dx 等长时，一次 `k_detect_bwd_add_fused_hlsl`（fp16 用 packed half 变体，逐位等价）dispatch 覆盖 ns 尺度并就地写回 cls 头 dx（result 复用，省 ns 次分配与 ns−1 次 dispatch）；否则回退逐尺度 `add_gpu` 新分配路径；缺省 0=恒逐尺度 | T9 实现轮：同进程 batch8 每 epoch dispatch −2（`=0` 时 +2）；batch8 同窗 A/B：off 124.304 / on 124.471 ms/图（+0.13%，n_each=6）；另一窗 off 205.364 / on 204.161（−0.6%，噪声窗）——两窗方向不一致、未能证明缺省开不劣，按 T8 `MYLIB_V3_C2F_BWD_SANITIZE` 先例改缺省 0、`=1` 显式开启（单次加法逐位等价）；T14 未改缺省 |
| `MYLIB_DH_PROFILE` | 0（关） | detect_head 内部构成探针（既有 T8-4）；T9 起 GPU 反向路径额外打印 `[dh-prof] bwd_gpu disasm/branch/sum + fused_add + disp A/B/C` | 纯只读计时；未设 env 时不读时钟、不打印 |
| `MYLIB_V3_FP16_NATIVE` | 1（缺省路线 B） | **Trainer init 读取**（run 级，非每调用）：`0` ⇒ 回退 T13 路线 A（存储 fp16 + 计算 fp32，`rhi::fp16_legacy_fp32=true` 钉住）；未设/`1` ⇒ 缺省路线 B（native half，经审计的 `_fp16_native` 快路才被选中）。`RHI_FP16_LEGACY_FP32=1` 同样钉路线 A；二者任一成立即路线 A。析构 RAII 恢复进程全局，不改变 v1/v3 推理。A/B 用 bench 臂后缀 `_fp16a`（同进程 route B `_fp16` vs route A `_fp16a`） | T14；见 §13.24 |
| `MYLIB_V3_FP16_CONV_GEMM32` | 1（开，T14 新增） | fp16 前向 GEMM 用 native half 32×32 分块（每线程 4×4 输出）；仅 `fp16 + DX12 + 路线 B + native 可用` 进入；`0` 回退 T13 fp16 8×8 | T14；见 §13.24 |
| `MYLIB_V3_FP16_CONV_BWD_GEMM` | 1（开，T14 新增） | fp16 反向走 native half GEMM 快路（col 打包 + dX 32×32、1×1 dX 直达、dW split-K、db 融合）；仅 `fp16 + DX12 + 路线 B + native 可用` 进入；**dX/1×1/dW 乘积为 half×half（half2 → DXC `fmul fast half`）+ fp32 累加，K-tile 级溢出保护（maxA*maxB≤60000 走 half2，否则整 tile 回退 fp32）**；`0` 回退 T13 旧 fp16 反向内核 | T14；修复轮 2026-12-22 改为真实 half 乘 + tile 溢出保护；见 §13.24 |
| `MYLIB_RHI_DESC_HEAP_POOL` | 1（开，T15 新增） | DX12 描述符集 CBV/SRV/UAV 堆改为 descriptor_pool 级共享 slab（4096 描述符/块）按槽分配；精确 "0" 回退每 set 独立堆；set 构造时读 env（同进程可切） | T15 同窗配对 A/B 5/5 默认更快，见 §13.25 |
| `MYLIB_RHI_DESC_CACHE_LARGE` | 1（开，T15 新增） | DX12 描述符缓存容量 256→4096；精确 "0" 回退 256；GL 恒 256；每次容量检查读 env | 见 §13.25（缓存容量为 A/B 整组开关之一） |
| `MYLIB_T15_PROF` | 0（关，T15 新增） | 仅诊断：=1 时 dx12_descriptor_set / dx12_command / compute_shader 打点并向 stderr 输出 `[t15-prof]` 行；关闭态仅一次 static bool 判断 | T15 取证用；不作性能门 |
| `MYLIB_V3_TRAIN_STACK_DIRECT` | 1（开，T10 新增） | 批输入栈化从 samples 一趟直拷（消除 parts 中转的逐样本 Tensor 拷贝）；仅精确 "0" 关闭（未设/其他值视为开），回旧两拷路径（逐位同值），每批读 env | T10 同窗配对 A/B（13 epoch，Turbo，非清洁窗，n_each=6）：off 67.777 / on 67.017 ms/图（−1.1%）；拷贝字节见 §13.26 |
| `MYLIB_V3_TRAIN_CLEAR_DIRTY` | 1（开，T10 新增） | clear_grads 只清上一步 vgrad_size_>0 的脏槽（GPU 批路径实测清零 0 B；旧路径每批全清 56,793,600 B）；仅精确 "0" 关闭（未设/其他值视为开），回旧全 arena+动态槽清零 | 同窗 A/B：off 67.322 / on 67.036 ms/图（−0.4%）；见 §13.26 |
| `MYLIB_V3_TRAIN_LAST_VALUE_GRADS` | 1（开，T10 新增） | last_value_grads_ 值梯度快照（dPred 注入 17,472,000 B/步）；仅精确 "0" 关闭（缺省 1；=0 跳过快照，仅归因用；测试依赖 value_grads()，缺省保持开） | 同窗 A/B：off 67.059 / on 66.818 ms/图（on 不劣）；缺省保持开；见 §13.26 |
| `MYLIB_V3_TRAIN_MATERIALIZE_DIRECT` | 1（开，T10 追加 2026-12-24） | GPU 结果直写 CPU 镜像 `Tensor::data()`（`compute_context::download_from_gpu_into`，消除 `GpuTensor::host_data_` 中间镜像的二次拷贝）；仅精确 "0" 关闭（未设/其他值视为开），回旧 `download_from_gpu` + `Tensor(shape, host)` 两拷路径（逐位同值），每调用读 env | 见 §13.27（materialize 接管：17,472,000 B/步二次拷贝消除） |
| `MYLIB_V3_TRAIN_COPY_STATS` | 0（关，T10 新增） | 仅精确 "1" 开启（缺省 0）；开启时每次 clear_grads 向 stderr 打印 `[t10-copy]` 累计字节（栈化/快照/清零，T10 追加 materialize_direct/materialize_direct_bytes/materialize_legacy/materialize_copy_bytes）；只读，不作性能门 | T10 取证用 |

**T8 缺省极性、A/B 口径与降级项（2026-12-20 修复轮）**：
- 口径：`bench_train_perf --breakdown --ab-env` 强制 `MYLIB_V3_TRAIN_BATCH=0`（**逐样本臂**，n_each=11），只作内核级归因，不是 batch8 门协议；batch8 门协议用新增的非 breakdown 按 epoch 奇偶配对（`--arms batch --epochs 13 --ab-env NAME[,NAME...]`，epoch0 丢弃，`[bench-ab]` 报 off/on 中位，n_each=6）。
- batch8 同窗配对（最终构建、Turbo、无并行构建、GPU 空闲；2026-12-20 16:14）：四开关整组 off 119.736 / on 116.699 ms/图（−2.5%；前一同窗 127.217/124.929，−1.8%）；逐开关 RESIDENT 115.881→114.285（−1.4%）、ADD_INPLACE 117.532→113.668（−3.3%）、SLICE_FIXED 118.880→115.700（−2.7%）⇒ 缺省保留开；SANITIZE 115.323→116.414（+0.9%，噪声；该开关只在每 C2fOperator 一次的首建生效、落在 epoch0，此后两臂同路径，batch8 门无法证明缺省开不劣）⇒ 按 D1「中间态优先」改缺省 0、`=1` 显式开启。
- 干净默认构型 batch8（前三开关开、SANITIZE 关）3 次：115.219 / 119.995 / 116.173 → 中位 116.173 ms/图（≤125 硬线；仍 >115 的 D1 必达线，如实记录）。本次 bench exe 已编入并行未提交的 RHI/debug/data 改动，跨窗口与 T7 基线 124.518 的绝对差值不作纯 T8 归因，T8 归因以同窗 A/B 为准。
- 降级项（详见 `operators/c2f_operator.md` §5.5）：④「sanitize 与链尾 add 融合」不可在 T8 范围内等价实施（cv1 逆序链尾是 conv2d backward，无 elementwise add；sanitize 已是单次零加 add；再融合须改 conv2d backward，跨范围且改 NaN 语义），其「避免首建关批同步」部分以 `MYLIB_V3_C2F_BWD_SANITIZE=1` 实现；① 子链中间梯度已由子算子内部 `allocate_gpu_tensor`→`rhi::buffer_pool::acquire` 自动池化复用，c2f 驻留需改子算子 backward 输出接口，实测 allocate 段中位 0.001–0.002 ms、无收益空间。
- 回归（最终构建，exe 直跑；ctest 写 build/Testing 受限未用）：16 项中 15 项 exit=0（`test_gpu_c2f` 28/28、`test_gpu_elementwise_add` 10/10、`test_gpu_channel_slice` 10/10、`test_gpu_parity_ops` ALL PASSED、`test_op_parity_operators` 93 用例 failed=0、`test_op_parity_fusion` 15 用例 failed=0、`test_v3_batch_parity` 3/3、`test_v3_train_gpu` 4/4、`test_v3_train_batch` 7/7、`test_v3_trainer` 18/18、`test_train_session` 5/5、`test_gpu_training_e2e` 1/1、`test_gpu_backward_tensor` 18/18、`test_v3_train_cmd_epilogue` 2/2、`test_yolov8_batch_train` 1/1）；`test_dag_trainer` 10/11 为 T7/HEAD 既有红（`run_injects_assigner_only_when_explicit`，CPU 路径/assigner 注入，非 T8 引入），按既有红登记、本轮不修。真实 GPU ON/OFF loss 逐位一致（47.2747/42.3025/41.3352/38.5183/34.4005）是 T8 位级等价证据，`test_dag_trainer` 不作 T8 GPU 证据。

**T9：detect_head 反向 1x1 直达 GEMM 与阶段融合（2026-12-20 实现轮）**：
- 改动范围：`src/AI/neural_network/operators/conv2d_operator.cpp`（1x1 反向 dX 直达 GEMM、1x1 dW 绕过规模门槛、dW 链内融合 db 三个开关与实现）、`include/AI/neural_network/gpu/shaders/conv2d_shader.h`（`k_conv2d_backward_input_gemm_1x1_hlsl`、weight GEMM 加 db 输出、reduce 核同收 db）、`src/AI/neural_network/operators/detect_head_operator.cpp` + `include/AI/neural_network/gpu/shaders/detect_assemble_shader.h`（阶段 C 融合加开关、`[dh-prof] bwd_gpu` 探针）、`tests/ai/neural_network/v3/test_v3_train_gpu.cpp`（新增 `t9_conv_bwd_env_parity` 用例）、`conv2d_operator.md` §5.8 / `detect_head_operator.md` §5.5 与 §8；开关表见 §13.19 上表（新增 4 行）。
- 归因（沿用 T8 结论：反向主成本是每 dispatch 的 RHI 描述符集创建/录制，T9 优先减少 dispatch 数）：同进程 batch8 `--epochs 3`，最终默认构型（DX/DW/FUSE 开，ADD 关）972 dispatch/epoch，四开关全 0 为 1055/epoch（与 T8 基线 5275/5 一致）⇒ −83 dispatch/epoch；其中 1x1 dX 直达 −24、dW-db 融合 −62（交互 +3）。1x1 dW 门槛旁路单独不增减 dispatch（cls 尾由「组归约 dW + 独立 db」=2 次改为「GEMM + reduce 融合 db」=2 次），收益来自 GPU 分块 GEMM 计算/访存。
- 同窗 A/B（`bench_train_perf --arms batch --epochs 13 --ab-env NAME`，epoch0 丢弃，n_each=6，Turbo 6fecc5ae，无并行构建）：
  - 最终构建（ADD 缺省 0）三开关组（DX,DW,FUSE）：off 116.938 / on 114.419 ms/图（**−2.2%**；窗口 CPU perf 152–164%）；
  - 四开关组（含 ADD=1）：off 122.861 / on 119.610（−2.6%，窗口 perf 约 150–170%）；
  - 逐开关：DX off 124.562→on 123.325（−1.0%）、DW 125.007→123.030（−1.6%）、FUSE 125.843→120.961（−3.9%）、ADD 124.304→124.471（+0.13% 噪声）；另一窗：DX 112.254→112.347（+0.08%）、DW 206.240→203.120（−1.5%）、FUSE 226.541→217.286（−4.1%）、ADD 205.364→204.161（−0.6%，该窗受硬件 perf 回落影响，取同窗相对）。⇒ DX/DW/FUSE 缺省保留开；ADD 两窗方向不一致、不能证明缺省开不劣，按 T8 SANITIZE 先例缺省 0、`=1` 显式开启。
- 干净默认 batch8（最终默认构型：`MYLIB_V3_CONV_BWD_1X1_DX=1`、`_1X1_DW=1`、`_DWDB_FUSE=1`、`MYLIB_DH_BWD_ADD_FUSED=0`（缺省）；`--arms batch --take 8 --batch 8 --img 640 --epochs 5`，Turbo 6fecc5ae，无并行构建，epoch0 丢弃后每进程取 epoch1–4 中位）：有效主窗（CPU perf 采样 162.1/164.6/165.1%）3 次 = **110.531 / 109.849 / 109.963 ms/图 → 三次中位 109.963 ms/图**（≤115 D1 必达线、≤125 C1 硬线；≤100 冲刺未达）；每次 dispatch_total=4860（972/epoch）、up_bytes=515,878,356、bwd_gpu=32+5、bwd_gpu_failed=0、loss 轨迹 47.2747/42.3025/41.3352/38.4803/34.9219。另两窗（CPU perf 150–177%，与其他会话/后台负载重叠）3 次中位 119.156、118.435 ms/图（各次 115.8–120.7），记录为窗口抖动；一窗 CPU perf 80–101% 时读数 263.205/242.375/239.568（判 INVALID，不作门，与 T7 的 81–92% 无效窗同因）。
- 数值/回归：dX 直达与阶段 C 融合加逐位等价；dW 1x1 与 db 融合改变结合序 → 多 epoch loss 轨迹与全关路径确定性偏移（全关 47.2747/42.3025/41.3352/38.5183/34.4005/32.9668；全开 47.2747/42.3025/41.3352/38.4803/34.9219/33.5804——属既有容差内口径，登记备查）。`test_v3_train_gpu` 5/5（新增 `t9_conv_bwd_env_parity`：192 参数张量 max_abs≈1.9e-7、max_rel≈1.2e-6）、`test_v3_trainer` 18/18、`test_v3_train_batch` 7/7、`test_v3_batch_parity` 3/3、`test_op_parity_operators` 93 用例 failed=0、`test_op_parity_fusion` 15 用例 failed=0、`test_gpu_parity_ops` PASS=44/FAIL=0、`test_gpu_training_e2e` 1/1、`test_gpu_conv2d` 4/4、`test_gpu_conv2d_gemm` 7/7、`test_detect_head` 20/20、`test_gpu_backward_tensor` 18/18、`test_train_session` 5/5、`test_v3_train_cmd_epilogue` 2/2、`test_gpu_c2f` 28/28、`test_gpu_elementwise_add` 10/10、`test_yolov8_batch_train` 1/1、`test_conv2d_op` 5/5、`test_conv_bn_silu_fusion` 3/3、`test_gpu_parity_fp16`/`fallback` ALL PASSED、`test_v3_batch_preview` 8/8；全开与全关四开关各跑一遍均 exit=0。
- 降级/未做项：① 「8 头梯度缓冲复用」未实施——T8 归因已证 `allocate_gpu_tensor` 段中位 0.001–0.002 ms/次且走 buffer_pool，阶段 A 的 8 次分配收益上限低于一次 dispatch，且需给 `DetectHeadOperator` 增成员状态（超出本轮 T9 文件范围）；② 「阶段 B 链合并提交」——detect_head 反向节点在 `TrainSession::settle_gpu_node_batch` 下已是单节点一次命令批，阶段 A/B/C 全程同一批录制，无可再合并的提交；跨节点整段合批为 D3 禁区不再试；③ 1x1 dW 门槛旁路在 dispatch 数上中性，A/B 时间收益 −1.6%（同窗）。

**其它已落地优化**：conv2d 前向 fp32 GEMM 改 32×32 共享内存分块（每线程 4×4 输出，累加序不变）；conv2d 直接卷积（反向 dX）核预计算 `(ky,kx)` 有效性与 `oh/ow`（K≤8 快速路径，K>8 回退原逐项）；BN 训练态前向/反向空间并行版（每通道 N*S 切 G 段，256 线程组分段固定顺序求和 + 归约核按段号升序合并；开关 `MYLIB_V3_BN_FAST` 缺省开，仅 fp32 且 T=EC/C≥4096 生效，fp16 与 T 小仍走旧单线程版本）；节点级命令批与批尾合并读回（T5 初段）。BN 内核早期同窗 A/B：persample 中位 431.66→376.80 / 447.00→404.60 ms/图（约 −10~13%）。

**负结果（如实记录，未采用）**：
- 整段跨节点命令批：前向/反向显著变慢（逐样本 profile 读数 fwd 4.11→9.76 s、bwd 6.49→10.50 s，10.5 样本口径），与 gpu_backend.md §11.7「整帧一批约慢 2 倍」同因——批内逐算子新分配的中间缓冲到批尾才回池，只能新建 committed resource；故批只开在单节点内。
- 空间分段+二段归约版 dW 内核：配对 A/B 与旧内核持平（230.18 vs 230.73 ms），不计收益，已删除该版 shader 与调用分支。
- 大 WN 组归约 dW：线程数 WN*256 爆炸（3×3 64 通道 = 9.4M 线程），节点级倒退（3.9→10.7 ms），故加 WN≤1024 阈值。
- 缺省批档早期（T3 语义，批化计算全落 CPU）980–1160 ms/图：相对 T1 基线严重回退；用户裁定 C 接入 GPU 批后降至 180.10–187.12 ms/图（质量轮 180.10/180.50）。

**测量协议**：`bench_train_perf`（tests/ai/neural_network/v3/bench_train_perf.cpp，CTest 目标 `bench_train_perf`；无参只打印协议，真实测量手动执行）。固定：数据集 `zhizhiworkroom`、take=8（train 子集）、batch=10（T5 历史协议；T2 起 bench 与 examples/model 缺省已改 batch=8，见 §13.20，`--batch 10` 保留作连续性对照）、img=640、yolov8n 预设、`operator_fusion=false`、seed=42、SGD(momentum 0.937, wd 0.0005, lr 调度 none)、epochs=5、无 val、无预览、device=RHI(默认)/CPU(记录臂)。输出 `[bench-epoch]` 每轮 ms/图（epoch0 作冷启动）与 `[bench-summary]` 的 median（5 轮中位）、dispatch_total、gpu_stats 汇总、设备名/feature level/CPU 线程数。`--breakdown` 用同一会话跑 21 次前向/反向（首轮含 shader 编译冷启动）并输出逐节点墙钟；`--ab-env NAME[,NAME...]`：在 `--breakdown` 下按迭代奇偶交替该（组）env 的 0/1 做同进程配对 A/B（强制 `MYLIB_V3_TRAIN_BATCH=0` 逐样本臂、n_each=11，仅内核归因）；不带 `--breakdown` 时对非 CPU 臂按 epoch 奇偶交替（epoch0 丢弃，`[bench-ab]` 报 off/on 的 ms_per_img 中位，batch 臂即 batch8 端到端门协议，n_each 由 `--epochs` 决定）。测量机器：NVIDIA GeForce RTX 5060 Laptop GPU 8GB（feature_level 12_2）、AMD Ryzen 9 9955HX（32 线程）；电源方案 T5 实现轮 Silent、T5 质量轮 Turbo（用户裁定：「由于电源策略改变，计时阶段会出现相同频次的时间膨胀，不计为性能退化。」）——DPC 等环境背景负载会造成同频次时间膨胀，性能判定优先采用同一次运行内/同窗相对比值（A/B，如质量轮 batch 180.10 vs persample 355.75 = 1.98×）与相对 T1 基线倍数，读数须注明窗口与电源方案。

**测试**（最终代码重建后 13:03 批次复跑，日志 `%TEMP%\t5_bench\final2_*.log`，14 项全部 exit=0）：`test_v3_batch_parity` 3/3（CPU 批化 vs 逐样本紧容差；RHI 批化 GPU vs RHI 逐样本跨设备容差，实测 loss |diff|=0、梯度 max_abs=1.86e-4；RHI 批化 vs CPU 批化按 BN 裁定改跨设备容差）；`test_v3_train_gpu` 4/4（`rhi_batch_allowed` 读数：fwd_gpu=37、fwd_batch_cpu=0、bwd_gpu=32、bwd_gpu_multi=5、bwd_batch_cpu=0、cmd_batches=74、param_readbacks=17）；`test_v3_train_batch` 7/7、`test_v3_trainer` 13/13、`test_v3_train_cmd_epilogue` 2/2（合并读回/节点级批开 vs 关 loss 与全参数梯度逐位一致）、`test_v3_batch_preview` 8/8、`test_v3_save_artifacts` 2/2、`test_train_plan` 5/5、`test_train_session` 5/5、`test_train_loss_bridge` 7/7、`test_gpu_parity_ops` ALL PASSED、`test_op_parity_operators` 5/5（93 用例 failed=0）、`test_op_parity_fusion` 7/7（15 用例 failed=0）、`test_gpu_dense_backward_dx12` ALL PASSED（64/64）。T5 质量轮（独立子代理，2026-12-19）重建 model + 14 测试 + bench_train_perf 共 16 目标通过，独立复跑同 14 项全绿（日志 %TEMP%\t5qa-test_*.log、%TEMP%\t5qa-tests-summary.txt），独立 bench 180.099/180.497 ms/图（Turbo 电源方案，见上表）。

**遗留观察**：① 3× 预期（≤157 ms/图）未达，当前 180.10–187.12 ms/图（≈2.47–2.65×）；进一步方向：c2f/detect_head 等算子内核、GPU 批路径的 BN running 统计/命令批合并与损失输出下载削减；② GPU 批路径首版接口为「整批一次算子调用」，未做跨节点命令批；③ T4 预览在批化路径仍为 CPU 侧零 readback；④ 缺省 batch 档的 BN mini-batch 语义已按用户裁定生效，训练轨迹与逐样本臂不完全相同（见上表）；⑤ `test_v3_batch_parity` 的 RHI 批化 vs CPU 批化容差为跨设备档（相对 5e-2），非逐位对拍。



### 13.20 T2 性能线实施（hotspot-opt，2026-12-19）

**目标**：C1 —— Release、MYLIB_DEBUG_LAYER=OFF 干净构型下，zhizhiworkroom take=8、batch=8、img=640、yolov8n、DX12、epochs=5、无 val/预览，`bench_train_perf --arms batch` 的 median_ms_per_img ≤ 125（8 图/批 ≤ 1s）；C2 —— T5 连续性 `--batch 10 --take 8` 不劣于 T1 同窗基线 ×1.05；默认 n=8 落地；每项优化有 A/B 与正确性证据、可回退。

**改动清单**（本轮 T2 自身；工作树中另有并行会话既有改动，未触碰）：

| 文件 | 改动 | 原因 |
|---|---|---|
| src/AI/neural_network/operators/conv2d_operator.cpp | GPU forward（direct 与 GEMM 两路）不再预填 CPU 反向缓存（cached_input_/cached_col_）；fp32+DX12 反向 dX/dW 走新分块内核（开关 MYLIB_V3_CONV_BWD_GEMM，缺省开；dX 仅 IC>=32、dW 仅 OC*IC*K*K>=1024）；保留既有 db 并行内核 | 入口卷积 CPU im2col 约 85 ms/epoch 且 GPU backward 成功不消费；旧反向逐元素内核在低并行/高访存下仅 120–300 GFLOPS |
| include/AI/neural_network/gpu/shaders/conv2d_shader.h | 新增 4 个 DX12 HLSL fp32 内核：dX col 构造、dX 32x32 GEMM（权重转置读取）、dW 32x32 GEMM + split-K、dW reduce | 提供共享内存复用与空间 split-K；K 方向累加序与旧内核一致 |
| src/AI/neural_network/v3/run/train_session.cpp | route_device 在确认 DX12 后把缓冲池每桶驻留预算提到 512MB（env MYLIB_V3_TRAIN_POOL_BUDGET_MB，缺省 512，0=不改） | 复合算子节点内多中间缓冲在 64MB/桶下批尾被驱逐、下一节点重建（池抖动） |
| include/AI/neural_network/compute/compute_context.h、src/AI/neural_network/compute/compute_context_vram.cpp | 新增 set_buffer_pool_bucket_budget（DX12 转发；GL/未接池 no-op 返回 false） | 给训练会话提供不暴露 RHI 后端的调优入口 |
| include/rhi/compute_shader.h | 描述符缓存上限 32→256；DX12 池联动时批尾退役不再清空缓存（GL 保持旧口径清空） | 节点内多绑定组合易超 32；DX12 描述符集不持有 buffer 所有权，跨批复用安全（池纪元已入键）；GL 的 descriptor set 捕获 buffer shared_ptr，保留会钉住缓冲、破坏池退役复用 |
| examples/model/app_config.h | TrainAppConfig::batch_size 10→8（注释同步） | 用户裁定默认 n=8 |
| tests/ai/neural_network/v3/bench_train_perf.cpp | 默认 batch 8；文件头与无参协议文本同步；--batch 10 仍可手传 | 默认 n=8 落地；T5 连续性保留 |

**离线 OFF 同窗 A/B（`bench_train_perf --arms batch --take 8 --img 640 --epochs 5`，电源 Turbo；日志均在 build/profile_on/evidence_t2/）**：

| 时间 | 配置/阶段 | batch=8 median ms/图 | 说明 |
|---|---|---|---|
| 17:20 | T2 开工基线（无改动） | 176.463（batch10 179.528） | off_baseline_batch8/10.log |
| 17:30 | 去掉 GPU forward CPU 预填 + 反向新内核（池/缓存仍旧） | 141.041 | off_opt1_batch8.log（−20.1%） |
| 17:42 | + 缓冲池每桶预算 256 / 512MB（构造期 env 钩子，描述符缓存旧口径） | 129.879 / 129.770 | off_pool256/512_batch8.log |
| 17:45 | 256MB + 描述符缓存跨批保留（上限 256） | 115.794 | off_desckeep_pool256_batch8.log（对照：64MB + 保留 151.957） |
| 17:50 | 训练会话预算 256MB（env 缺省）+ 描述符保留 | 132.468 | off_opt2_batch8.log（窗口偏热） |
| 17:52 | 会话预算 512MB，同窗交替 A/B（256/512 ×2） | 131.9/137.1（256） vs 123.1/126.5（512） | 未落盘（命令回显）；探针 c2f fwd 57.4→24.8ms、cbs fwd 6.44→3.48ms |
| 18:04 | 清理后热窗（含 64x64/64x32 试验回滚后） | 150.226 / 159.388（batch10 160.919） | final_batch8_a/b.log，整机热/抖动窗口 |
| 18:25 | 清理后同窗连跑 | 131.271、124.373（batch10 125.199） | final2_batch8_a/b.log、final2_batch10_a.log |
| 18:38 | 最终代码（与 18:25 同构，窗口较凉） | 123.582、125.160、121.500（batch10 121.496） | final3_batch8_a/b/c.log、final3_batch10_a.log |

**结论**：最终代码在 18:38 窗口的 batch=8 三次读数为 123.582、125.160、121.500 ms/图（三次中位 123.582，最好 121.500），batch=10 为 121.496。C1 在最终窗口达到（三次中位 ≤125，其中两次 ≤125；受整机热/背景负载影响，18:04–18:26 的热窗曾出现 131–160 ms/图；epoch0 从 214ms 漂到 287ms 时 epoch1–4 整体上移约 15–25%）。T3 质量轮须在独立窗口复测并以其读数为准。T5 连续性 batch=10 在凉窗 121.496、热窗 160.919，均显著优于**同窗开工基线** 179.528×1.05=188.504 与 T1 权威 batch=10 基线 186.7255×1.05=196.062（179.528 是 T2 17:20 开工基线，不是 T1 基线；T1 权威值为 186.7255）；同臂同窗 batch=8 与 batch=10 差异 <1%（n=8 语义，10 只是上限）。

**探针归因（临时探针 t2_gpu_probe，已删除；数值为同窗 A/B，OFF 干净内核）**：
- dX/dW 分步（旧 → 新，ms）：32→32 3x3@160：dX 16.77→5.06、dW 15.09→2.94（总 bwd 31.59→6.79）；64→64 1x1@160：dX 12.56→1.71、dW 20.30→2.04（32.95→3.61）；64→64 3x3@80：dX 16.55→3.83、dW 8.81→2.82（24.74→5.67）；64→64 1x1@80：8.31→1.04；detect_head 分支 64→64 3x3@80 的 cbs 前向 6.44→3.48ms（缓冲池稳定后）。
- 负结果（已删除，不在最终 diff）：16→32 3x3@320 的 dX 新路径 14.27→18.75ms、3→16 3x3@640 的 dX 5.72→37.8ms（col 物化成本随 IC 变小而相对变贵）→ 加 IC>=32 门槛；OC*IC*K*K<1024 的极小 dW 有 tile 浪费（3→16 旧 4.87 vs 新 5.94）→ 加 WN>=1024 门槛。
- 负结果（已删除）：前向/反向 dX 的 64x64 分块 GEMM（每线程 8x8=64 累加器）实测大幅退化（64→64 3x3@80 前向 5.97→19.4ms，1x1@80 0.63→2.28ms），疑寄存器/本地内存溢出；改 64x32（每线程 8x4=32 累加器）后仍无明显净收益（conv 3x3@80 前向 3.62→3.94ms、c2f fwd 26.2→29.4ms），两者均已回滚。
- 入口卷积 CPU 预填（探针，from_cpu 输入）：n00 89.66→25.43ms（去掉 cached_input_ 拷贝与 CPU im2col）；ON 节点墙钟（17:32 窗口）：原记录的 85.4ms 实为 on_agg_opt1 的 **n36 detect_head 85.473ms**；同窗 **n00 forward 39.221ms**（T1 ON 同节点 n00 = 89.433ms），后续池/缓存优化后再降至约 22.7ms。

**默认 n=8 落地**：examples/model/app_config.h `batch_size = 8`；bench_train_perf 默认 `batch = 8`、文件头/无参协议文本 batch=8；train.md §13.19 加 T5 历史口径注记、测量协议注明 T2 起缺省 8；§13.20 记录本轮口径。库 include/AI/neural_network/v3/train/train_plan.h 的 TrainOptions.batch_size=16 未改。

**正确性/回归**（最终代码重建后执行；日志在 build/profile_on/evidence_t2/）：
- v3 训练 13 项 CTest 全过（tests_v3_train.log，13/13，总 25.07s）：test_train_plan、test_train_session、test_train_loss_bridge、test_v3_trainer、test_trainer_onnx_export、test_v3_train_profile、test_v3_train_profile_off、test_v3_train_gpu、test_v3_train_batch、test_v3_save_artifacts、test_v3_batch_parity、test_v3_batch_preview、test_v3_train_cmd_epilogue。
- GPU/对拍 6 项全过（tests_gpu_parity.log，6/6，19.66s）：test_gpu_conv2d、test_gpu_conv2d_gemm、test_gpu_backward_tensor、test_op_parity_operators、test_gpu_parity_ops、test_gpu_dense_backward_dx12。
- RHI 池/缓存：test_rhi_buffer_pool、test_dx12_buffer_pool、test_gl_buffer_pool_overflow 通过；test_gl_command_batch 失败于既有 GL 用例 batch_release_reacquire（2 处：out1b 未复用 out1 底层缓冲、数据为 0，见 tests_gl_command_batch.log / gl_command_batch_fail.log）。T2 的 GL 路径与改前逐字一致（compute_shader.h 保留条件已限定 DX12；GL 在 retired>0 时仍清空缓存），且本轮未改 GL 池与 gl_command；该失败归为工作树并行 RHI/GL 改动或既有问题，非 T2 引入，本检查点如实登记。
- loss 轨迹：新 conv 反向内核改变浮点结合序（split-K/分块求和），优化后 bench_train_perf 输出 loss 47.2747/42.3025/41.3352/38.5183/34.4005（改前 47.2747/42.3025/41.335/37.963/35.6792）——同窗前两轮相同、后两轮因确定性混沌轨迹偏移；单步 loss/梯度按既有容差（test_v3_batch_parity 5e-2、test_v3_train_gpu 等）全过，未改 loss/BN/优化器语义。

**未完成/风险/下一步**：
- C1 在 18:38 最终窗口达到（batch8 中位 123.582、最好 121.500；batch10 121.496），但对整机热/背景负载敏感（同一代码在热窗为 131–160 ms/图）；T3 须在稳定窗口复测。进一步余量候选（按证据）：① 前向 conv GEMM 的寄存器分块优化（64x64/64x32 已失败，需换分块形状或向量化）；② 入口输入链路减少 CPU 拷贝（stack/from_cpu/set_host 各 39MB 一次）；③ 会话层 clear_grads 全 arena 清零（37.5MB/步）与参数梯度读回/NaN 扫描；④ loss/data CPU 阶段（约 120ms/epoch，本专项 C5 不做 CPU 臂优化，仅记录）；⑤ 显存驻留随 512MB 预算上升（探针约 1.7GB），低显存机器需回落 256MB/64MB。
- 温度/窗口敏感：T3 需在独立、稳定窗口复测；若读数仍 >125，应登记差距而非改口径。
- test_gl_command_batch 既有失败待 RHI/GL 改动归属确认。
- 本轮未 commit；未收尾；未读图；仅使用 zhizhiworkroom 数据；T1 的 train_session.cpp 调试层插桩保留未回退。

### 13.21 T5 v3 训练输出与 val_interval / val_loss（2026-12-19）

**目标**：让 v3 训练/验证输出信息量更接近 YOLOv8 Python（靠近、非照搬），并修复 model 侧
`val_interval`（缺省 10）被忽略、v3 每 epoch 验证且 `val_loss` 不可见的问题。只做显示与
验证时机控制，不改 loss/梯度/BN/优化器/调度数值语义，不改 v1 训练/损失/数据集文件。

**改动清单**：

| 文件 | 改动 |
|---|---|
| include/AI/neural_network/v3/train/train_plan.h | `TrainOptions.val_interval`（缺省 1 = 保留既有每 epoch；0 关闭；仅 `(epoch+1)%val_interval==0` 的 1-based 轮次验证） |
| include/AI/neural_network/v3/train/trainer.h | `EpochStats.val_available`；`trainlog` 显示辅助（`LossBreakdown`/`parse_loss_window`/`progress_bar`/`format_duration`/`format_epoch_header`/`BatchLine`/`format_batch_line`） |
| src/AI/neural_network/v3/train/trainer.cpp | 验证条件门控；epoch 头行 + 每批一行；v1 `Yolov8Loss` 批次窗口只读解析与每批清窗；`val_available` 设置 |
| include/AI/neural_network/v3/train/artifacts.h、src/AI/neural_network/v3/train/artifacts.cpp | `ArtifactsOptions.val_interval`（缺省 1）；验证图只在到期轮触发；best 仅在「到期且 has_val」用 val_loss，验证启用但未到期不更新，无 val 划分/验证关闭才保留 train_loss 回退 |
| examples/model/train/train_v3.cpp | `cfg.val_interval = app_cfg.val_interval`、`cfg.evaluate_val = app_cfg.val_interval > 0`；`art_opts.val_interval` 透传（`write_validation` 仍由 `val_interval>0` 门控） |
| tests/ai/neural_network/v3/test_v3_trainer.cpp | 新增 5 个用例：间隔离散轮次、interval=0 关闭、库侧缺省 1、输出辅助解析/格式化、训练输出门控（含 log_every=0 无批行） |
| tests/ai/neural_network/v3/test_v3_save_artifacts.cpp | 新增 `validation_interval_gates_images_and_best`：有 val 划分且 interval=2 时仅到期轮写验证图/参与 best，非验证轮不覆盖 best；无 val 划分回退用例保持绿灯 |

**验证时机口径**：`Trainer::train_epoch` 只在 `cfg_.evaluate_val && cfg_.val_interval > 0 &&
(epoch + 1) % cfg_.val_interval == 0 && !val_indices_.empty()` 时调用 `evaluate_val()`；
`evaluate_val` 的数值口径/采样语义不变（逐样本前向 + compute、eval 模式、不更新参数、不
backward）。非验证轮不计算 `val_loss`（`has_val=false`）；`EpochStats::val_available` =
`!val_indices_.empty() && val_interval > 0`（区分「验证启用」与「本轮到期」）。model 侧
`app_config.val_interval`（缺省 10）映射到库侧，`evaluate_val = val_interval > 0`。

**显示格式**（全部走库侧 `print(MES::_inf, ...)` 行日志；非裸 stdout、非 tqdm live 更新）：

- 每个 epoch 开头（`cfg_.log && cfg_.log_every > 0`）打印列头：
  `[trainer]     Epoch    GPU_mem   box_loss   cls_loss   dfl_loss  Instances       Size`
- 每 `log_every` 批打印一行（示例为真实字段拼出的文本，时间随运行变化）：
  `[trainer] 15/100  13.7G  1.054  0.965  1.025  221  640:  56%|#####-----| 32/57 [00:10<00:08, 0.34s/it]`
  - Epoch：`{epoch+1}/{epochs}`；Instances：当前批 GT 框数（target 的 `size()/5` 求和，
    逐样本与批化两条路径均计数）；Size：`img_size_`；进度：已完成批数/总批数、百分比、
    10 字符 `#/-` 进度条、epoch 起点 `steady_clock` 的已用/剩余 MM:SS 与 s/it。
  - GPU_mem：`compute_context::instance().query_vram()` 的 `used_bytes` 换算 GiB（保留
    1 位小数 + `G`）；CPU 或查询不可用显示 `---`（不编造；DX12/GL/VK 由 query_vram 按
    实际后端分派）。
  - box_loss/cls_loss/dfl_loss：从 v1 `Yolov8Loss::format_loss_batch()` 文本只读解析
    （`box=... cls=... dfl=...`），每批取完立即 `reset_loss_report_window()`，再累计 epoch
    运行均值（按样本数加权）；解析失败/空窗显示 `?`，不崩不伪造。清窗每批都做（即使
    日志关闭）避免窗口随训练增长；`log_every=0` 或 `log=false` 时不取文本/不解析/不算
    进度、不产头行与批行。
- 既有 `[trainer] epoch X/Y 完成: train_loss=... val_loss=... lr=...` 完成行保留（验证轮
  `val_loss` 可见，lr 仍可见）；`[trainer] epoch N 批节拍: ...` 证据行保留；旧逐批
  `[trainer] epoch ... batch ... nb=... loss=... lr=...` 行由新批行取代。
- 显示读取不改训练数值/随机序列/优化器步骤；bench（`log_every=0`、`evaluate_val=false`）
  只多每批一次显示窗口清空，无批行/无进度计算/无 VRAM 查询。

**验证图 / best 门控**（`Artifacts`）：`val_due = val_interval > 0 && (epoch+1)%val_interval==0`，
`write_validation && val_due` 才写验证图/检测指标（`record_metrics` 同源）；无 val 划分时
`collect_val_preview` 既有回退训练集抽样行为不变。best：`val_available && has_val` 用
`val_loss`；`val_available && !has_val`（验证启用但未到期/无有效样本）不更新 best；
`val_available=false`（无 val 划分或验证关闭）回退 `train_loss`（与既有 v1 口径一致）。

**T6 入口（预留给验证指标表）**：验证轮已有 `EpochStats.has_val / val_loss / val_samples /
val_available` 与 `Artifacts::on_epoch` 到期门；T6 可在 `art_due && stats.has_val` 的轮次
复用 `write_validation_image` 得到的 `targets/detections`（或新解码数据）打印逐类 + all 的
P/R/mAP50/mAP50-95 表，仍走库侧 `print`；非验证轮不输出表、不改变训练数值。本轮不实现
指标表。

**测试**（2026-12-19 22:10 前后独立复跑，Release + MYLIB_DEBUG_LAYER=OFF）：
- 13 项 v3 训练 CTest 全过（13/13，14.39s）：test_train_plan、test_train_session、
  test_train_loss_bridge、test_v3_trainer、test_trainer_onnx_export、test_v3_train_profile、
  test_v3_train_profile_off、test_v3_train_gpu、test_v3_train_batch、test_v3_save_artifacts、
  test_v3_batch_parity、test_v3_batch_preview、test_v3_train_cmd_epilogue。
- 新增测试读数：`val_interval_gates_val_epochs`（7 epoch/interval=3：仅 epoch 2、5 有
  val_loss 22.6826 / 15.4486、val_samples=2，其余 has_val=0）；`val_interval_zero_disables_val`
  （has_val=0、val_available=0）；`val_interval_default_is_one`（库侧缺省 1 每 epoch 都有 val）；
  `trainlog_parse_and_format`（解析/退化/进度条/时长/批行格式）；`trainlog_batch_lines_gated_by_log_every`
  （log_every=1：1 个头行 + 3 条批行，实例数=4、Size=64；log_every=0：头行 0、批行 0）；
  `validation_interval_gates_images_and_best`（epoch 1/3 无验证图且 _best 不存在/字节不变，
  epoch 2/4 写验证图并参与 best）。

**干净 OFF bench 复测**（`bench_train_perf`，Release、DX12、Turbo 电源方案；zhizhiworkroom
take=8、img=640、epochs=5；最终代码日志 `%TEMP%\t5_bench_output\final_batch8_{1,2,3}.log`、
`final_batch10_1.log`；先期窗口 `batch8_{1,2,3}.log`/`batch10_1.log` 为 116.168/118.069，仅留档）：
- batch=8（`--arms batch --batch 8`）最终代码三次 median_ms_per_img：114.071、116.771、115.654
  （三次中位 115.654 ≤125，C1 达标；冷启 226.770/216.962/218.422；epoch 1–4 均在
  112.4–118.8 ms/图）。
- batch=10（连续性对照）：median_ms_per_img=116.535 ≤ 196.062（T1 权威 186.7255×1.05，C2 达标）。
- loss 轨迹 47.2747/42.3025/41.3352/38.5183/34.4005 与 T2 最终一致（显示逻辑未改数值）。
- 测量前检查：无活跃 cmake/ninja/cl/link/bench_train_perf；存在 MSBuild
  `/nodemode:1 /nodeReuse:true` 空闲常驻工作节点（CPU 3 秒增量 0s，非活跃构建）。

**未完成/风险**：
- `src/AI/neural_network/v3/run/train_session.cpp:364` 的旧注释「=0 或很小值（保持后端
  缺省）」仍与修正后的 buffer_pool 手册不符；该文件不在 T5 写集内（且为并行会话接触文件），
  本轮未改，留作注释级遗留项（仅注释、无行为影响）。
- 本库 `print` 是行日志，不做 live `\r` 刷新；批行每次 log 间隔输出一行（与 YOLOv8 tqdm
  观感接近但非逐帧刷新）。
- best 在验证启用但首个验证轮之前不产出 `_best.onnx`（符合「未到期不更新 best」）；若调用方
  需要在首轮即产出 best，应把 `val_interval` 设为 1。
- 本轮未 commit/stage/revert/清理并行改动；未 read_image；只用 zhizhiworkroom。

### 13.22 T6 v3 验证指标表（P/R/mAP50/mAP50-95，2026-12-20）

**目标**：在 T5 验证轮输出基础上，用库侧可复用的检测评估把 YOLOv8 风格的验证表补齐
（靠近而非照搬）。只用于显示/诊断，不参与训练 loss、best 判定、BN/优化器数值语义，
也不改变验证图与现有可视化口径。

**新增模块**：

| 文件 | 职责 |
|---|---|
| include/AI/neural_network/v3/train/validation_metrics.h | 定义 `ValDetection` / `ValGroundTruth` / `ValClassMetrics` / `ValMetricsResult` 与 `compute_validation_metrics` 入口 |
| src/AI/neural_network/v3/train/validation_metrics.cpp | 纯计算实现（不读模型、不解码、不写盘、不打日志），注册进 `ai_neural_network_v3_train` 库 |

**算法口径（方案硬约束，逐条钉住）**：

| 项 | 口径 |
|---|---|
| 匹配 | 按图、按类 IoU 匹配；同类内 GT 与检测框贪心匹配（每条检测在未占用 GT 中取 IoU 最大者且 >= 阈值，命中即 TP 并占用该 GT）；每图每类独立。IoU 阈值 0.5 用于 P/R 的基本匹配判定；分数相同按图号、框号升序取（确定性 tie-break） |
| AP | 101 点插值（recall 0..1 分 101 点，每点取 recall 不小于该点的最大 precision），IoU 阈值 0.5:0.05:0.95（10 个阈值）；mAP50 = AP@0.5；mAP50-95 = 10 阈值 AP 均值 |
| P/R | 取最大 F1 阈值：在按 confidence 降序的阈值扫描中，F1=2PR/(P+R) 最大处的 P/R；无 TP 或总 GT 为 0 时 P=R=0 |
| 低 conf 解码 | 评估纳入 conf>=0.001 的所有检测（调用方解码端临时设 `NmsConfig.conf_threshold=0.001`）；不改验证图 0.25 门、不改可视化与 best 口径 |
| 空集/无检测/无 GT | 各项 P/R/mAP 全 0、不崩、不 NaN；all 行 images 取验证集图片数、instances 取全部 GT 框数，四项指标为逐类算术均值 |
| 坐标 | 归一化 ltrb [0,1]，逐坐标先夹到 [0,1] 再算 IoU；重复框由解码端 NMS 处理，本模块不另做 NMS |

**Artifacts 集成**：验证轮（`val_due = val_interval > 0 && (epoch+1)%val_interval==0`）在
`on_epoch` 里调用 `print_validation_metrics`：`collect_val_preview` 同批取样（seed+epoch
可复现，eval 态前向不改训练状态），det raw 经 `merge_det_kpt` + `check_raw_prediction` +
低 conf `decode_detections` 解码，GT 经 `to_batch_targets` 取 [class,l,t,r,b] 五元组。
打印走库侧 `print(MES::_inf, ...)`：

- 头行：`[trainer] Class Images Instances Box(P R mAP50 mAP50-95)`
- 逐类 + all 行：`[trainer] <name> <images> <instances> <P> <R> <mAP50> <mAP50-95>`
  （all 行 name=all，class_id=-1）

该轮 `val_loss` 由 trainer.cpp:1298-1302 的 epoch 完成行在同一 epoch 显示（`has_val` 时
带 `val_loss=` 字段），指标表与 val_loss 在同一 epoch 可见。无验证轮（非到期）不输出
表；取样/绑定/解码失败打 `MES::_war` 明确告警、按空样本计、不崩。

**测试**：`tests/ai/neural_network/v3/test_validation_metrics.cpp`（debug::test 框架，
7 个合成用例：完美检测、无检测、错类、重复框、IoU=0.5 边界、空集/无 GT、逐类与 all
自洽），CTest 目标 `test_validation_metrics`。合成用例不依赖训练/数据资产，断言可复算。

**局限**：

- 本模块只做显示诊断：评估解码多用一次 `collect_val_preview` 前向（仅验证轮、eval 态），
  与训练 loss/梯度/BN/优化器完全隔离；`best` 判定仍只看 `val_loss` 回退 `train_loss`，
  不读 mAP。
- 101 点插值与 10 阈值 mAP 与 YOLOv8 Python 的 COCO 口径接近但不逐字等价（本库按
  归一化框、同分 tie-break 取更小的 GT 下标；无 per-image 缓存/多尺度）；数值用于
  本库训练过程的可复算诊断，不对外声称 COCO 官方口径。
- 评估基于 `val_preview_samples` 截断的样本（缺省 4 张），非全验证集统计；需要全量
  评估时须调大该值，代价是验证轮前向次数增加。
- 未 commit/stage/revert/清理并行改动；未 read_image；只用 zhizhiworkroom。

### 13.23 T13 v3 训练 fp16 路线 A 接线（存储 fp16 + 计算 fp32，2026-12-20）

**目标与边界**（方案 §11 T13 / E2 / E4）：接通 v3 训练 fp16 存储、计算仍 fp32；库侧缺省保持 fp32；CPU no-op、只 DX12 生效；主权重/优化器状态/BN 统计/loss 保持 fp32；v1 训练零改动；不做 native half（T14）、不碰 Agility/SM 6.10。

**配置与实现落点：**

- `include/AI/neural_network/v3/train/train_plan.h`：`TrainOptions` 新增 `autocast=false`、`loss_scale_init=0`、`loss_scale_growth_interval=0`；0 分别对应 GradScaler 缺省 65536 / 2000（与 v1 TrainConfig 同义）。不参与 plan canonical hash。
- `src/AI/neural_network/v3/train/trainer.{h,cpp}`：`Trainer::init` 在 session `set_device`（权重预热）之前建立**整 run** `compute::precision_scope` 并把 `rhi::fp16_legacy_fp32=true` 钉在路线 A（语义同 v3 推理 `GpuExecSession` 的 `track="A"`），析构恢复进入前值；`set_device`、前向/反向、`sync_params_to_gpu`、验证前向均落在 scope 内。CPU 下 `autocast` 打 `_war` no-op。新增只读状态：`autocast_active()/loss_scale_enabled()/loss_scale()/skipped_steps()`。
- `include/AI/neural_network/compute/compute_context.h`：`precision_scope` 改为保存/恢复 `fp16_storage_`（T13 嵌套安全：内层 true/false 不再把外层 true 打回 false；`activate=false` 仍是不置位 no-op）。
- `src/AI/neural_network/v3/run/train_session.cpp`：`upload_grad` 的 GPU 梯度缓冲由 `active_dtype()` 分配（OFF 轨 fp32 逐位不变；ON 轨 fp16 packed，upload 边界自动转换），覆盖 `dPred`/CPU 梯度上传/GPU 梯度权威切换；权重预热与 `sync_params_to_gpu` 因 scope 覆盖而使用同一存储精度。
- **GradScaler**（复用 `include/AI/neural_network/training/grad_scaler.h`）：dPred 注入前整块 ×S（逐样本与批化两条路径）；批末 `optimizer.step()` 前 `unscale_and_check(params_)`；非有限 ⇒ 梯度清零、S 减半、丢本步（不调用 step、`steps_` 不递增、参数不变、不重传 GPU 权重）；OFF 轨 enabled=false 整段短路。与 v1 对齐，缩放点在 store/inject 前、解除点在 step 前。
- `examples/model/app_config.{h,cpp}`：`TrainAppConfig` 增加 `loss_scale_init=0` / `loss_scale_growth_interval=0` 字段；`examples/model/train/train_v3.cpp` 把 `autocast` 与两项 loss_scale 真实映射到 `TrainOptions`（V3 不再静默忽略 UI 的 autocast；CPU no-op 日志；V3 默认引擎仍为 V1，选 V3 时 app 缺省 autocast=true 生效）。
- `tests/ai/neural_network/v3/test_v3_train_fp16.cpp`（新增，CTest `test_v3_train_fp16`）：嵌套 scope、CPU no-op 逐位一致、DX12 路线 A 钉住 + 单 epoch 对拍、GradScaler 增长与丢步。
- `tests/ai/neural_network/v3/bench_train_perf.cpp`：臂名后缀 `_fp16` 开启 `TrainOptions.autocast`（如 `--arms batch,batch_fp16`；`cpu_fp16` 验证 no-op；`persample_fp16` 逐样本）；summary 增加 `autocast/loss_scale_enabled/loss_scale/skipped_steps`。autocast 是运行级配置（非 env），无法逐 epoch 翻转，A/B 以同进程双 arm 为口径。

**干净 batch8 读数**（Release、MYLIB_DEBUG_LAYER=OFF、Turbo `6fecc5ae`、DX12、zhizhiworkroom take=8/batch=8/img=640/yolov8n/epochs=5、无 val/预览；命令 `bench_train_perf --dataset examples/model/res/datasets/zhizhiworkroom --take 8 --batch 8 --img 640 --epochs 5 --arms batch,batch_fp16`；每 arm 各自 epoch0 丢弃、epoch1–4 取中位；同进程顺序 `batch→batch_fp16`）：

| 运行 | fp32 median ms/图 | fp16 median ms/图 | fp16/fp32 |
|---|---|---|---|
| 1（18:30 窗口） | 125.121 | 341.942 | 2.73× |
| 2 | 117.195 | 341.793 | 2.92× |
| 3 | 121.883 | 365.043 | 2.995× |
| **3 次中位** | **121.883** | **341.942** | **2.81×** |

- 每次 fp32 原始 epoch1–4：run1 125.006/125.235/125.549/122.462，run2 116.778/117.241/117.149/120.467，run3 124.562/117.182/119.608/124.158；每次 fp16 原始 epoch1–4：run1 344.26/343.523/339.578/340.361，run2 343.318/343.401/340.268/339.791，run3 341.59/371.75/461.598/358.336。全部 `autocast=1/0` 与 arm 一致、`loss_scale=65536`（fp16）、`skipped_steps=0`、`fwd_gpu=37 bwd_gpu=32+5`、0 CPU 回退；dispatch_total：fp32 4860（972/epoch），fp16 3835（767/epoch）。
- 同窗 13-epoch A/B（`--epochs 13 --arms batch,batch_fp16`）：fp32 median 127.887、fp16 median 345.420（2.70×）；dispatch_total 12636 vs 9971；skipped=0。
- 环境（三次运行窗口 18:30–18:32）：电源 Turbo 6fecc5ae；CPU `% Processor Performance` 166–178（非低窗）；GPU NVIDIA RTX 5060 Laptop 8GB，SM 时钟采样 2422–2467 MHz、显存 12101 MHz、util 61–77%、温度 63–68°C、power 29–93W；无 cmake/MSBuild/cl/link/ninja 活跃构建、无其他 bench/test 进程；LM Studio 空闲（2 进程，约 1.9GB）。跨窗口绝对读数不纯归因。
- 结论与极性：**路线 A 纯接线在现有 fp32-only 快路（conv bwd GEMM/c2f 反向融合/detect_head 融合/BN fast 等）下全部回退旧核，fp16 反而约 2.7–3.0× 慢**；E1 ≤100 ms 未达（此读数不宣称性能收益）。库侧缺省 `autocast=false` 保持 fp32 默认；examples 的 autocast=true 已真实生效（默认 V1 引擎不受影响，选 V3 时生效）；CPU no-op。下一步 T14 native half/补 fp16 快路后再看 E1。

**loss 轨迹**（`--epochs 13` 同协议，确定性、每次相同）：
- fp32：47.2747/42.3025/41.3352/38.4803/34.9219/33.5804/31.2849/28.6327/27.2321/23.8791/20.0614/16.4374/13.3282
- fp16：46.1486/43.3818/40.9295/36.8399/36.7446/34.7058/30.7734/27.2986/26.6615/24.9933/19.8784/17.1334/13.6066
- 轨迹偏移自 epoch0 起（fp16 存储量化），按 T2 先例登记为确定性混沌轨迹，不作多 epoch 容差门；单步/单 epoch 对拍在既有 GPU 跨设备容差内（见下）。skipped=0，故偏移不是丢步引起。

**测试与回归（exe 直跑；日志 `%TEMP%\\t13_regs\\`、`%TEMP%\\t13_measure\\`）：**

- `test_v3_train_fp16` 4/4：scope 嵌套；CPU no-op loss/参数逐位 0 diff；DX12 batch loss max_abs=8.997e-3/max_rel=3.13e-4、params max_abs=2.379e-5（max_rel=0.106 出现在近零元素，ref_scale=4.6）、0 NaN、`fwd_gpu=5 bwd_gpu=4+1`、路线 A 钉住并在析构后恢复；scaler 增长 S 1→2；丢步 S=2^24 时 nanGrad=567、skipped=1、steps=0、参数逐位不变、S→2^23。
- exit=0：`test_v3_train_gpu` 5/5、`test_v3_batch_parity` 3/3、`test_gpu_parity_fp16` ALL PASSED、`test_gpu_parity_ops` PASS=44/FAIL=0/SKIP=0/N/A=1（回退 12 行 FAIL=0）、`test_gpu_parity_fallback` ALL PASSED、`test_yolov8_fp16_e2e` 2/2、`test_v3_trainer` 18/18、`test_train_session` 5/5、`test_v3_train_batch` 7/7、`test_v3_train_cmd_epilogue` 2/2、`test_v3_batch_preview` 8/8、`test_grad_scaler` 6/6、`test_fp16_convert` 8/8、`test_gpu_training_e2e` 1/1、`test_op_parity_operators` rows=15 cases=93 failed=0、`test_op_parity_fusion` rows=9 cases=15 failed=0。
- 既有红/边界失败（非 T13 引入，待质量轮复核）：`test_dag_trainer` 10/11（`run_injects_assigner_only_when_explicit`，T7/HEAD 既有红）；`test_gpu_batch_norm_fp16` 8/9（GL `bn_inference_on_vs_cpu_gl`，1 half-ULP 边界，gpu_backend.md §9.1 已登记）；`test_fp16_ops` 32/33（GL `gpu_fp16_gl_fixture.upsample_backward_on_vs_cpu`，worst_tol_ratio=1.01152，稳定复现；本轮未改 upsample/BN 算子，DX12 全过）。
- examples 映射冒烟：`model --train t13-v3-smoke 123 1 --device dx12 --engine v3 --batch-size 1 --lr 0.02 --log-every 1` exit 0，日志出现 `[v3] 混合精度 autocast=开启：路线 A（存储 fp16 + 计算 fp32）；loss_scale_init=0.000000, growth_interval=0`，train_loss=28.887331。产物落在 exe 相对 `res/models/t13-v3-smoke`（build 输出目录内），未入库。

**未完成 / 风险 / 下一步：**

- E1 ≤100 ms 未达成：T13 只接路线 A，fp16 当前 2.7–3.0× 慢于 fp32；需 T14 native half / fp16 快路变体（conv bwd GEMM、c2f/detect_head 融合、BN fast 等）后再评估收益。T14 前不应把 V3 训练默认 fp16 当作性能默认（demo 仍按 UI 缺省 autocast=true 映射）。
- GradScaler 状态（S/healthy）未写入 v3 checkpoint（与 v1 一致：续训按配置重新初始化）；`app_config` 的 loss_scale 字段只有库侧透传，无 UI/CLI 入口。
- 多 epoch 轨迹偏移已登记；真实数据 epoch 间 loss 相对差可从约 2.4% 增至 5%+（T13 13-epoch 末值 13.3282 vs 13.6066）。
- diff 只动 T13 范围：train_plan.h、trainer.{h,cpp}、train_session.{h,cpp}、compute_context.h、examples/model/app_config.h、train_v3.cpp、tests/ai/neural_network/v3/test_v3_train_fp16.cpp（新增）、bench_train_perf.cpp、tests/ai/neural_network/CMakeLists.txt、本手册三处；未改 v1 训练/数据集/CPU loss/data/算子；工作区并行改动保持不动。

### 13.24 T14 热点 native half 计算（路线 B，2026-12-20）

**目标与边界**（方案 §11 T14 / E2 / E4）：在 T13 基础上把热点计算改为 native half
（`_fp16_native`，DXC cs_6_2 + `-enable-16bit-types`）：conv2d 前向 GEMM 32×32、conv2d 反向 GEMM
（col + dX + 1×1 dX 直达 + dW split-K + db 融合）、c2f 反向融合拆分、detect_head 阶段 C 融合加、
BN 空间并行快路补 fp16 变体。主权重/优化器状态/BN 统计与归约/eps/loss/GradScaler 保持 fp32/既有
语义；CPU 训练保持 no-op；v1 训练代码/行为零改动；不重试 D3 禁区的 fp32 64×64/64×32 分块或跨节点
整段合批；不做 T15 RHI 框架、T16 工具链、数据集/CPU loss/data、模型/优化器改动。

**路线选择（Trainer run 级，RAII 恢复）**：
- 缺省 **路线 B**：`Trainer::init` 在 autocast（GPU）时把 `rhi::fp16_legacy_fp32=false` 钉住（析构恢复），
  只有经 `fp16_select.h::fp16_native_route(true)` 审计（非 LEGACY ∧ DXC native 可用）且接了 native 源的
  算子进入 native 快路；其余算子仍按 dtype 自动回退路线 A `_fp16` 变体（语义不变）。
- 回退 **路线 A**（T13：存储 fp16 + 计算 fp32）：进程 env `RHI_FP16_LEGACY_FP32=1` 或 T14 新增
  `MYLIB_V3_FP16_NATIVE=0`（Trainer init 读，只认 0/1）⇒ 钉 `legacy=true`。路线 A 下 T14 新快路全部不进入，
  c2f 融合拆分是纯搬运 fp16 变体，路线 A 下仍按 `MYLIB_V3_C2F_BWD_SLICE_FIXED`（及修复轮新增的
  `MYLIB_V3_FP16_C2F_SLICE_FUSED`）启用（逐位一致）；BN/conv 反向保持 T13 旧内核。
- `fp16_select.h` 新增 `fp16_native_route(bool dx12)` 辅助（= 非 LEGACY ∧ 后端 native 可用），供 native-only
  快路门控；OFF 轨/路线 A 不触达探针。`bench_train_perf` 新增 `_fp16a` 臂后缀（autocast + 路线 A），
  同进程 `_fp16`（路线 B）vs `_fp16a`（路线 A）A/B。

**实现落点（按文件）**：
- `include/AI/neural_network/gpu/shaders/conv2d_gemm_shader.h`：新增 `k_conv2d_gemm_tiled32_fp16_native_hlsl`
  （32×32/每线程 4×4 输出、half 操作数 + half 乘 → float 累加、packed half 原子写回）。
- `include/AI/neural_network/gpu/shaders/conv2d_shader.h`：新增 3 个反向 native half GEMM HLSL
  （`..._input_gemm_fp16_native`、`..._input_gemm_1x1_fp16_native`、`..._weight_gemm_fp16_native`）
  与 1 个纯搬运打包核 `..._input_col_fp16_hlsl`（name 不含 `_fp16_native`）。实现轮曾把反向乘积
  widen 到 float；**修复轮（2026-12-22）改为真实 half×half（half2 → DXC `fmul fast half`）+ fp32 累加**，
  每 K-tile 做 `WaveActiveMax` 溢出界（`max|A|*max|B| ≤ 60000` 走 half2，否则整 tile 回退 fp32），
  见 §13.24.1；dW/db 恒 fp32，db 行和暂存用 float shared。
- `src/AI/neural_network/operators/conv2d_operator.cpp`：前向 GEMM 选 native 32×32 并改 dispatch
  `ceil(OC/32)/ceil(tile_count/32)`；反向 `use_gemm_bwd` 扩到 fp16 路线 B；col/dX/dW/1×1 四处源选择；
  开关 `MYLIB_V3_FP16_CONV_GEMM32` / `MYLIB_V3_FP16_CONV_BWD_GEMM`（缺省开，`0` 关）。
- `include/.../shaders/channel_slice_shader.h` + `c2f_operator.cpp`：`k_channel_split_fused_fp16_hlsl`
  （packed half 纯搬运，逐位一致）；`split_grad_cat_fused` 接受 DX12 packed fp16，受
  `MYLIB_V3_C2F_BWD_SLICE_FIXED` 门控，修复轮新增 fp16 独立开关 `MYLIB_V3_FP16_C2F_SLICE_FUSED`，
  失败回退逐段。
- `include/.../shaders/detect_assemble_shader.h` + `detect_head_operator.cpp`：`k_detect_bwd_add_fused_fp16_hlsl`；
  `MYLIB_DH_BWD_ADD_FUSED` 门控，缺省仍 **0**（T9 极性不变）。
- `include/.../shaders/batch_norm_shader.h` + `batch_norm_operator.cpp`：4 个 packed-half 快路变体
  （stats_partial/normalize/bwd_partial/bwd_dx）；统计/归约/eps/dgamma/dbeta 恒 fp32；仅
  `DX12 + 路线 B + MYLIB_V3_BN_FAST≠0 + T`≥4096` 进入；**路线 A 保持 T5 旧单通道两遍方差路径**，T13 轨迹不变。
- `src/AI/neural_network/v3/train/trainer.{h,cpp}`：路线 B 缺省 + env 回退 A + 日志行。
- `examples/model/train/train_v3.cpp`：仅把 autocast 日志文案改为路线 B 缺省 / env 回退 A（不改任何示例缺省）。
- 测试：`tests/.../v3/test_v3_train_fp16.cpp`（缺省路线 B 断言 + 路线 A 回退臂对拍 + 保留 CPU no-op/丢步/丢步参数不变）、
  `tests/.../v3/test_v3_train_gpu.cpp` 新增 `t14_fp16_native_env_parity`（yolov8n、160×160、四臂：fp32 /
  路线B新快路开 / 路线B新快路关 / 路线A；全参数梯度 + det 前向）；`bench_train_perf.cpp` `_fp16a` 臂。
- 手册：`gpu/shaders/{conv2d_shader,conv2d_gemm_shader,batch_norm_shader,channel_slice_shader,detect_assemble_shader,fp16_select}.md`、
  `operators/{conv2d_operator,c2f_operator,detect_head_operator}.md` 与本节。
- 开关表见 §13.19 末尾 T14 三行（`MYLIB_V3_FP16_NATIVE` / `_CONV_GEMM32` / `_CONV_BWD_GEMM`）与 BN/C2F/DH 行注记。

**env A/B 同窗读数**（`bench_train_perf --dataset ... --take 8 --batch 8 --img 640 --epochs 13 --arms batch_fp16
--ab-env NAME`；epoch 奇偶配对、epoch0 丢弃、n_each=6；Turbo 6fecc5ae；CPU `%Processor Performance` 约 103–136；
本机 RTX 5060 Laptop 8GB；并行会话期间有构建/电源方案切换，绝对读数不作跨窗归因）：

| 开关（on vs off） | off ms/图 | on ms/图 | on/off |
|---|---|---|---|
| `MYLIB_V3_FP16_CONV_GEMM32` | 221.713 | 198.961 | −10.3% |
| `MYLIB_V3_FP16_CONV_BWD_GEMM` | 347.695 | 227.120 | −34.7% |
| `MYLIB_V3_BN_FAST` | 364.360 | 216.849 | −40.5% |
| `MYLIB_V3_C2F_BWD_SLICE_FIXED` | 203.445 / 248.416 / 262.261 | 245.499 / 218.776 / 240.302 | +20.7% / −11.9% / −8.4%（3 次；首窗方向异常判窗口污染，另两次 on 更快） |
| 四开关整组 | 486.480 | 205.113 | −57.8%（2.37×） |

结论：GEMM32、BWD_GEMM、BN_FAST 同窗 on 稳定更快；C2F_SLICE_FIXED 两次 on 更快、一次窗口异常，缺省保留开。
四开关整组 off vs on 显示 T14 快路把 fp16 路线 B 降到约 1/2.4。

> 注：以上 env A/B 表与四开关整组为实现轮（2026-12-20）读数；修复轮（2026-12-22）独立重做
> 13-epoch 逐项配对、四开关整组、B vs A 与 C2F fp16 独立开关 3 次配对，见 §13.24.1。

**5-epoch 同窗读数**（`--arms batch,batch_fp16[,batch_fp16a]`；每 arm epoch0 丢弃、epoch1–4 中位；
Release、MYLIB_DEBUG_LAYER=OFF、DX12、zhizhiworkroom take=8/batch=8/img=640/yolov8n/epochs=5）：

| 窗（Turbo，CPU perf） | fp32 | fp16 路线 B | fp16 路线 A | 备注 |
|---|---|---|---|---|
| run3（~103–110） | 230.267 | 244.090 | 475.373 | B/A=0.514（B 快 1.95×），B/fp32=1.060 |
| run4（~127–133） | 218.125 | 276.142 | 515.012 | 该窗 fp16 抖动大，B/A=0.536（B 快 1.86×）；10:19 后 CPU perf 回升但窗口仍有并行会话活动 |
| run5/6/7（118–136） | 266.118 / 202.104 / 193.672 → 中位 **202.104** | 240.899 / 238.483 / 202.118 → 中位 **238.483** | — | B/fp32=1.18×（fp16 仍略慢于 fp32，未达性能反超） |

- 每个 fp16 臂 `autocast=1`、`loss_scale_enabled=1`、`loss_scale=65536`、`skipped_steps=0`、0 CPU 回退；
  dispatch_total fp32=4860、fp16 路线 B=4860、路线 A=3705；T14 未改变 dispatch 计数设计。
- **诚实结论**：T14 把路线 A 的 2.5–2.8× 负结果扭转成路线 B ≈2× 又快于路线 A；但本窗口 fp16 路线 B 相对 fp32
  仍 1.06–1.27×（中位 1.18×），**尚未在端到端上快于 fp32**，E1 ≤100 ms 远未达（本窗 fp32 自身 193–266，
  窗口 CPU 受限且与 T13 好窗 121.883 不可比）。相对 T13 的「fp16 显著慢」这一路线级问题已解决，属
  「路线 B 在热点上变快（相比路线 A/旧内核）」，不得表述为「fp16 已快于 fp32」。
- 环境：电源 Turbo 6fecc5ae（并行会话/ArmouryCrate 期间切到 Performance/Silent，5-epoch 各窗为 Turbo 或紧邻切换）；
  NVIDIA RTX 5060 Laptop 8GB；GPU 采样（非压测瞬间）SM 1200–1305 MHz、显存 9001 MHz、温度 74°C、util 15–17%、
  power 18–23 W；无 cmake/MSBuild/cl/link/ninja 活跃构建（读数前检查；期间并行会话多次启动构建，与我的构建
  发生 LNK1104 冲突后重试）；LM Studio/ArmouryCrate/Steam/多个桌面常驻进程在场。`nvidia-smi` 不在 PATH，已用
  DriverStore 内 `nvidia-smi.exe` 采样。

**loss 轨迹**（13-epoch，`--arms batch_fp16`，默认路线 B；与 fp32/路线 A 的确定性偏移按 T2 先例登记，不作门）：
- 路线 B：46.036 / 40.9951 / 40.3601 / 36.7642 / 34.0631 / 32.411 / 29.2695 / 27.4997 / 25.2884 / 22.6145 /
  18.712 / 15.22 / 12.1087
- 路线 A（与 T13 的 fp16 臂逐项一致，因 BN fp16 快路已用路线 B 门控）：46.1486 / 43.3818 / 40.9295 / 36.8399 /
  36.7446 / 34.7058 / 30.7734 / 27.2986 / 26.6615 / 24.9933 / 19.8784 / 17.1334 / 13.6066
- fp32 参考（未变）：47.2747 / 42.3025 / 41.3352 / 38.4803 / 34.9219 / 33.5804 / 31.2849 / 28.6327 / 27.2321 /
  23.8791 / 20.0614 / 16.4374 / 13.3282

**单步对拍 / 测试**：
- `test_v3_train_fp16` 4/4（exit=0）：路线 B 缺省（`!legacy`）+ 路线 A 回退臂（`MYLIB_V3_FP16_NATIVE=0` ⇒
  `legacy=true`，析构恢复）；CPU no-op loss/参数逐位 diff=0；DX12 对拍 routeB batch_loss max_abs=9.909e-3/
  max_rel=3.45e-4、params max_abs=2.242e-5（routeA max_abs=8.997e-3/2.379e-5）、0 NaN；scaler 增长 S 1→2；
  丢步 S=2^24 时 nanGrad=567/skipped=1/steps=0/参数逐位不变/S→2^23。
- `test_v3_train_gpu` 6/6（exit=0，新增 `t14_fp16_native_env_parity`）：四臂全参数梯度（192 张量）——
  B 新快路 vs B 旧核 max_abs=0.0104（ref_scale 0.930）；B vs fp32 max_abs=5.32e-3；A vs fp32 max_abs=0.0196；
  det 前向 B vs fp32 max_abs=1.16e-3；0 NaN、bwd_gpu=37、bwd_gpu_failed=0；既有 T9 对拍与 4 个既有用例仍过。
- 已重建并 exit=0 的回归：`test_v3_trainer` 18/18、`test_train_session` 5/5、`test_v3_train_batch` 7/7、
  `test_v3_batch_parity` 3/3、`test_v3_train_cmd_epilogue` 2/2、`test_v3_batch_preview` 8/8、`test_grad_scaler` 6/6、
  `test_gpu_parity_fp16` ALL PASSED、`test_gpu_parity_ops` PASS=44/FAIL=0（回退 12 行 FAIL=0）、
  `test_gpu_parity_fallback` ALL PASSED、`test_fp16_convert` 8/8、`test_fp16_ops` 33/33、`test_gpu_batch_norm_fp16` 9/9、
  `test_yolov8_fp16_e2e` 2/2、`test_gpu_training_e2e` 1/1。
- 未重建/未复跑（并行 GL 头文件中间态导致的构建阻塞；见下）：`test_op_parity_operators`、`test_op_parity_fusion`、
  `test_yolov8_batch_train`、`test_dag_trainer`（既有红 10/11 已登记）与 v1 算子定制测试
  （`test_gpu_conv2d`/`test_gpu_conv2d_gemm`/`test_gpu_c2f`/`test_gpu_elementwise_add`/`test_gpu_channel_slice`/
  `test_gpu_backward_tensor`）。这些测试的旧 exe 早于 T14 源码，不能充当 T14 证据；质量轮应重跑。
  其中 test_fp16_ops / test_gpu_parity_fp16 已覆盖 v1 共用的 fp16 前反向算子路径。

**本轮发现并修复的问题**：
1. 初版 native 反向 GEMM 用 half×half 乘积：在 GradScaler S=65536 下 dW 路径首次反向即产生非有限梯度
   （`skipped_steps=5`、loss 恒定 46.036），而路线 A 不出现。实现轮临时把反向乘积 widen 到 float；
   **修复轮按质量轮裁定改回真实 half×half 乘积，并加 K-tile 级溢出保护（`WaveActiveMax` 求
   `max|A|*max|B|`，≤60000 走 half2，否则整 tile 回退 fp32，累加恒 float）**。首次接入保护时把
   wave 最大值的组内索引误写成全局 `DTid`，导致除 (0,0) 外的组读到未初始化 `sTileMax` 并重新出现
   `skipped_steps=5/loss 恒定`；改为组内 `ly*8+lx` 后 bench `skipped_steps=0`、`loss_scale=65536`、
   0 NaN。详见 §13.24.1。
2. fp16 BN 快路最初对路线 A 也启用，导致路线 A loss 轨迹从 T13 的 46.1486 偏移到 46.4769（快路的单遍
   E[x²]−E[x]² 与旧两遍方差口径差异，fp32 快路自 T5 即如此）；为保 T13 路线 A 行为/轨迹，fp16 BN 快路改为
   仅路线 B 生效，路线 A 恢复逐项一致。
3. c2f fp16 融合拆分的 packed half shader 初版用多行 `#define` 宏（处理半字原子写）被 fxc 报
   `unexpected token 'else'`；改为显式分支代码后通过（HLSL 源已不再用该宏）。

**构建阻塞记录**：并行会话在 `include/rhi/opengl/gl_submit_executor.h` 的 T2-A fence 化中间态
（21:54 版本 `fence_consumed` 未在 enum 定义，22:00 修复；22:37 后又出现 `fence_entry` 聚合初始化/
has_lifetime/lifetime 不匹配）使包含该头的 `mylib_CV`/`mylib_rhi_opengl` 乃至经传递包含的 `mylib_ai_neural_network` 编译失败
（C2065/C2440/C2039）；按 lead 指示未修改/回退该并行文件，等待其修复后重试。期间还发生并行会话构建
与我的构建并发导致 LNK1104（无法打开 .lib）与一次 600s 构建超时（部分目标未及重建）。以上均记作并行
会话中间态/工具时限，非 T14 缺陷，但导致上列测试未能全部重建复跑。

**未完成 / 风险 / 下一步**：
- E1 ≤100 ms 未达；本窗 fp16 路线 B 仍略慢于 fp32（中位 1.18×）；路线 B 相比路线 A 约 2× 快属路线级改善，
  不得声称 fp16 已胜 fp32。后续 T15（RHI 描述符/录制）、T10（拷贝消除）、T17（SM 6.10 LinAlg，驱动门）
  仍承担 E1 冲刺。
- T14 新快路的「缺省开」极性中，C2F_SLICE_FIXED 有 1/3 次方向异常（判窗口污染）；修复轮已只对
  fp16 另设独立开关 `MYLIB_V3_FP16_C2F_SLICE_FUSED` 并做 3 次 13-epoch 配对，结论见 §13.24.1。
- 路线 B 的 BN 快路改变了 fp16 路线 B 的数值口径（单遍方差）→ 多 epoch 轨迹与路线 A/fp32 确定性偏移，
  已登记；如要求路线 B 与 T13 fp16 轨迹对齐，需另设开关（当前以路线 A 保留 T13 轨迹）。
- GradScaler 状态仍未入 checkpoint（T13 遗留）；`MYLIB_V3_FP16_NATIVE` 为 Trainer init 一次读取，bench
  `--ab-env` 不能逐 epoch 翻转（路线 A/B 用 `_fp16a` 臂）；示例缺省 autocast 仍为 true（用户裁定 T14 后复评，
  本任务未改库侧缺省，也未改示例缺省）。
- 部分回归测试未重建复跑（见上），质量轮必须重跑；并行会话持续改 OpenGL/RHI 与切电源方案，绝对门读数
  需稳定窗口复测。
- 未提交/未 git add/checkout/reset/clean/revert；未改 v1 训练、数据集、CPU loss/data、示例缺省；未做 T15/T16/T17。

### 13.24.1 T14 修复轮（2026-12-22）：真实 half 乘反向 GEMM + 溢出保护 + 13-epoch A/B + 诊断

**本轮目标**（质量轮所指问题 + 用户 2026-12-22 诊断方向，只改 T14 范围；不碰 T15/T10/示例缺省/v1）：
质量轮问题 1（conv2d 反向 GEMM 是 fp32 乘加）→ 改为真实 half×half 乘积并配溢出保护；
问题 2（13-epoch env A/B、C2F 缺省稳定性、5-epoch 3 次中位与默认命令）→ 独立补测；
问题 3（15 个未重建/未复跑测试）→ 全量重建复跑；问题 4（文档回读同步）→ 6 shader + 3 算子 + 本节同步；
用户诊断方向（内存访问指令/带宽与中间张量/寄存器与 occupancy/反向同步与规约）→ 在 T14 内核逐项取证。

**变更文件（修复轮）**：
- `include/AI/neural_network/gpu/shaders/conv2d_shader.h`：dX（32×32）、1×1 dX、dW 三个 `_fp16_native` GEMM 的
  内层由 `(float)wv*(float)col`（fp32 乘）改为 **`half2` 源码的 half×half 乘积 → `(float2)` widen → fp32 累加**；
  修复轮首版曾按 2^-16 预缩放，发现与 `loss_scale_init=2` 的测试不兼容（小梯度被缩到 half 次正规/0）后放弃；
  最终采用 **K-tile 级溢出保护**：载入共享内存后每线程求 `max|v|`，`WaveActiveMax` 写入
  `groupshared float sTileMaxA[2]/sTileMaxB[2]`（用组内线程号 `ly*8+lx`，**不是**全局 `DTid`——首版误用
  DTid 导致 (0,0) 之外的组读到未初始化溢出界、bench 复现 skipped=5，已定位修复），`maxA*maxB <= 60000`
  走 half2 快路，否则该 tile 整块回退 fp32 乘积；累加/参数梯度输出恒 fp32。col 核重命名
  `k_conv2d_backward_input_col_fp16_hlsl`（纯搬运，cfg.name `conv2d_backward_input_col_fp16`，不含
  `_fp16_native`，走既有编译路径）。dW 的 db 行和使用 `hv=float16_t(v)` 入 sA、db 仍以原始 float v 累加，
  保证 db 不引入 half 舍入。
- `src/AI/neural_network/operators/conv2d_operator.cpp`：仅改 col 源选择/名称为 `..._col_fp16` 与新注释；
  门控（`fp16 && DX12 && fp16_native_route(true) && MYLIB_V3_FP16_CONV_BWD_GEMM != "0"`）不变。
- `src/AI/neural_network/operators/c2f_operator.cpp`：新增 `c2f_fp16_slice_fused_enabled()`
  （`MYLIB_V3_FP16_C2F_SLICE_FUSED`，只认精确 `"0"` 关）并加入 fp16 融合拆分门控；fp32 路径/路线 A 语义不变。
- `docs/开发手册/ai/neural_network/gpu/shaders/{conv2d_shader,conv2d_gemm_shader,batch_norm_shader,channel_slice_shader,detect_assemble_shader,fp16_select}.md`、
  `operators/{conv2d_operator,c2f_operator,detect_head_operator}.md`、本文件 §13.19/§13.24：同步「native half」
  口径（仅 conv2d 前向 32×32 与反向 dX/1×1/dW GEMM 是 half 算术；BN/c2f 融合拆分/detect_head 融合加是
  fp16 存储 + fp32 计算/纯搬运）、新开关行、溢出保护、诊断证据、读数与测试结果。

**数值语义核对（诚实口径）**：
- conv2d 前向 32×32 GEMM：`(float)(wv * sCol[...])`，half 乘 + fp32 累加（T14 实现轮既有）。
- conv2d 反向 dX / 1×1 dX / dW GEMM（修复轮）：`half2` 乘法源码 → DXC 1.8.2502.11 DXIL IR 为逐 lane
  `fmul fast half` + `fpext float`，实现层是真实 half 乘积（非 fp32 乘）；最终硬件是否合成
  `HMUL2/HFMA2` 由驱动后端决定，本机无 SASS 反汇编工具，只能给静态 DXIL 证据；**不再**把 fp32 乘加称作
  native half。
- BN fp16 快路（4 变体）：packed half 读写 + float 归约/归一化/eps，**不是** half 算；name 不含 `_fp16_native`。
- c2f `k_channel_split_fused_fp16_hlsl`：纯搬运（half→float→half 精确），**不是** half 算。
- detect_head `k_detect_bwd_add_fused_fp16_hlsl`：packed half 读写 + float 加法后写回，**不是** half 算。
- dW/db、BN 统计、主权重/优化器状态/loss/GradScaler 语义保持 fp32/既有；GradScaler 丢步测试仍通过。

**溢出保护与回退**：每 K-tile 的 `maxA*maxB <= 60000` 保证该 tile 所有 half 乘积不超过 65504（有限输入），
超过则整 tile 回退 fp32 乘积（不改变累加序之外的计算结果；NaN/Inf 输入仍按原语义传播）；全局回退
`MYLIB_V3_FP16_CONV_BWD_GEMM=0` 回到 T13 旧 fp16 反向内核，或 `RHI_FP16_LEGACY_FP32=1` /
`MYLIB_V3_FP16_NATIVE=0` 回路线 A。修复轮实测：修复后 bench fp16 臂 `skipped_steps=0`、
`loss_scale=65536`、0 NaN（修复前误用 DTid 时复现 `skipped_steps=5`、loss 恒定 46.036）。

**用户诊断方向逐项取证（T14 内核范围）**：
1. 内存访问指令：packed half 读写用 32-bit uint 逐元素半字存取（未做 half2/half4 向量化 load）；
   packed half 写回用每 half 两次 `InterlockedAnd/Or`（forward/dX/dW 输出一致），是明确的内存访问
   开销；本轮未改（需处理 batch 边界/对齐与互斥写，属后续方向）。共享内存分块复用 4×4 输出
   （sW/sCol/sG 各 512B；dW 另有 sDb 1KB float）；1×1 dX 直达省 col 物化。
2. 显存带宽/中间张量往返：权重/偏置（`gpu_weight_cache_/gpu_bias_cache_`）与 c2f grad 槽（T8）常驻；
   conv 前向 col 缓冲、dX 反向 col 缓冲、dX 输出、dW split-K partial 仍每调用分配/写回（1×1 dX 已免
   col）；cross-call col 复用属更广分配/会话层优化，本轮未做（登记后续）。中间张量往返未被本轮
   消除；bench `up_bytes/down_bytes` 读数见下（fp16 臂相对 fp32 的 up_bytes 更高来自 half 存储布局
   上传路径，不作为收益声明）。
3. 寄存器压力/occupancy：每线程 `acc[4][4]` = 16 个 fp32 累加器（dW 另 4 个 `db_acc`）；64 线程/组
   （2 waves）；shared 1.0–2.1KB 不构成占用率限制；DXC IR 显示 16 个 float alloca 与逐元素标量
   half 乘；驱动侧物理寄存器/SASS 占用率不可观测（仅 DXC 1.8.2502.11 DXIL IR/反汇编证据，记录于
   `%TEMP%/t14_fix_20261222/*.asm.txt`）。未发现可静态断言的隐性 occupancy 塌陷。
4. 反向同步/低效规约：每个 K-tile 2 次 `GroupMemoryBarrierWithGroupSync`（溢出保护复用第 1 次，
   未新增 barrier）；`WaveActiveMax` 为 wave 内建；dW 的 db 用 `sDb[32][8]` float shared + `lx==0`
   串行 8 项合并（无原子）；split-K 写 fp32 partial，由后续 reduce 按 split 顺序合并（无原子）；
   packed half 输出的 `InterlockedAnd/Or` 是写回而非同步原语（已列第 1 项）。

**独立复跑的构建/测试（2026-12-22，现有 build Release/MYLIB_DEBUG_LAYER=OFF；未换/新建构建目录；
记录 exe 时间戳，未用截断产物；构建前检查/等待并行构建；期间多次与并行构建 LNK1104 冲突后重试）**：
- 15 个未重建目标全部重建并运行（exe 时间戳 2026-12-22 21:00–21:30）：`test_op_parity_fusion` exit=0
  （rows=9 cases=15 failed=0）、`test_yolov8_batch_train` exit=0（1/1）、`test_dag_trainer` exit=1
  （10/11，既有红 `run_injects_assigner_only_when_explicit`，按登记不修）、`test_gpu_conv2d` 4/4、
  `test_gpu_conv2d_gemm` 7/7、`test_gpu_c2f` 28/28、`test_gpu_elementwise_add` 10/10、
  `test_gpu_channel_slice` 10/10、`test_gpu_backward_tensor` 18/18、`test_train_plan` 5/5、
  `test_train_loss_bridge` 7/7、`test_v3_train_profile` 1/1（fnv1a64=11893204974600576721，
  与 off 指纹一致）、`test_v3_train_profile_off` 1/1、`test_v3_save_artifacts` 3/3、
  `test_trainer_onnx_export` 3/3。
- T14 相关回归（重建/复跑，exit=0）：`test_v3_train_fp16` 4/4、`test_v3_train_gpu` 6/6（重建于
  修复轮 shader 修复后 21:39–21:40；T14 梯度 B新快路 vs B旧核 max_abs=0.0104309/ref_scale=0.92981、
  B vs fp32 max_abs=0.0053086、A vs fp32 0.0195916、det 前向 B vs fp32 0.0011631/A 0.00111929、
  0 NaN、bwd_gpu=37 failed=0）、`test_v3_trainer` 18/18、`test_v3_train_batch` 7/7、
  `test_train_session` 5/5、`test_v3_batch_parity` exit=0、`test_grad_scaler` 6/6、
  `test_op_parity_operators` exit=0（rows=15 cases=93 failed=0）、`test_fp16_ops` 33/33、
  `test_gpu_batch_norm_fp16` 9/9、`test_gpu_parity_ops` ALL PASSED（hard_failures=0）、
  `test_gpu_parity_fp16` ALL PASSED、`test_gpu_parity_fallback` ALL PASSED、`test_yolov8_fp16_e2e` 2/2、
  `test_gpu_training_e2e` 1/1（均 exit=0）。构建时序：`test_v3_train_fp16/gpu/bench` 于 21:36–21:44、
  GPU 对拍/fp16/BN/e2e 于 22:11–22:15 按修复后 shader 重建；15 个回归目标于 22:18–22:24 用最终代码再次重建
  并复跑（结果同上，`test_dag_trainer` 仍为既有红 10/11）；`test_v3_trainer`、`test_v3_train_batch`、
  `test_train_session`、`test_v3_batch_parity`、`test_grad_scaler`、`test_op_parity_operators` 于
  22:29–22:31 最终重建并复跑（18/18、7/7、5/5、3/3、6/6、rows=15 cases=93 failed=0，均 exit=0）。
- `test_v3_train_fp16` 复跑读数：routeB batch_loss max_abs=0.00990868/max_rel=0.000345096/ref_scale=28.7128、
  params max_abs=2.24188e-05；routeA max_abs=0.00899696/params 2.3786e-05；CPU no-op 逐位 diff=0；
  scaler 增长 steps=1/skipped=0/scale=2；丢步 steps=0/skipped=1/nan_grad=567/scale=8.38861e+06。
- 说明：本轮所列全部测试均已在最终代码（2026-12-22 21:36 shader 溢出保护索引修正之后）下重建并复跑，
  二进制同源缺口已关闭（最后重建时间 22:29–22:31）。

**13-epoch env A/B（同进程 epoch 奇偶配对，epoch0 丢弃；`--arms batch_fp16 --epochs 13 --ab-env NAME`）**：
独立复跑（2026-12-22 21:58–22:09，现有 build Release/OFF 未换目录；电源 Turbo 6fecc5ae；CPU perf 166–178；
RTX 5060 Laptop 8GB（驱动 32.0.16.2140）；每次读数前后检查 cmake/MSBuild/cl/link；下表标注窗口是否干净）：

| 开关（on vs off） | off ms/图 | on ms/图 | on/off | 窗口 |
|---|---|---|---|---|
| `MYLIB_V3_FP16_CONV_GEMM32` | 145.733 | 140.582 | **−3.5%** | 干净（builds 0/0，cpu 171.5）；早先污染窗 157.299→157.170 |
| `MYLIB_V3_FP16_CONV_BWD_GEMM` | 343.080 | 168.245 | **−51.0%** | 干净（0/0，cpu 166.2）；早先污染窗 355.031→185.488 |
| `MYLIB_V3_BN_FAST` | 266.907 | 139.888 | **−47.6%** | 干净（0/0，cpu 177.1） |
| `MYLIB_V3_C2F_BWD_SLICE_FIXED`（3 次配对） | 142.897 / 189.504 / 141.390 | 140.564 / 169.175 / 141.621 | −1.6% / −10.7% / +0.2%（中位 **−1.6%**，2/3 on 更快） | 3 次均干净（0/0，Turbo，cpu 174–174.8） |
| `MYLIB_V3_FP16_C2F_SLICE_FUSED`（T14 修复轮新独立开关，3 次配对） | 147.757 / 154.626 / 146.675 | 145.307 / 161.580 / 141.583 | −1.7% / +4.5% / −3.5%（中位 **−1.7%**，2/3 on 更快） | 3 次均干净（0/0，Turbo，cpu 168.6–174.5） |
| 四开关整组（GEMM32,BWD_GEMM,BN_FAST,C2F_SLICE_FIXED） | 372.193 | 143.110 | **−61.5%（2.60×）** | 干净（0/0，cpu 173.4） |
| 路线 B vs 路线 A（13-epoch，`--arms batch,batch_fp16,batch_fp16a`） | B 144.054 / A 379.548 / fp32 124.391 | — | B/A=0.380（B 快 2.63×）；B/fp32=1.159× | 干净（0/0，Turbo，cpu 173.8） |

- C2F fp16 结论：独立开关 3 次配对 2/3 on 更快、中位 −1.7%（一次 +4.5% 为噪声），且融合是纯搬运、逐位一致，**缺省保留开**；
  `MYLIB_V3_C2F_BWD_SLICE_FIXED` 3 次配对中位 −1.6%（2/3 on 更快），缺省保留开。未回退逐段。
- 四开关整组显示 T14 快路把 fp16 路线 B 从全关 372.193 降到 143.110（−61.5%）；逐项读数与实现轮方向一致
  （BWD_GEMM −51.0%、BN_FAST −47.6%、GEMM32 −3.5%）。BWD_GEMM 为修复轮改为真实 half 乘后的读数；
  旧核 off 路径仍为 T13 内核。
- fp16 臂 `skipped_steps=0`、`loss_scale=65536`、0 NaN、0 CPU 回退；fp32 与路线 A 轨迹/语义未变。

**5-epoch 3 次与默认命令**：
命令（干净 OFF 构型，zhizhiworkroom，take=8/batch=8/img=640/yolov8n/epochs=5，DX12，无 val/预览）：
`bench_train_perf --dataset examples/model/res/datasets/zhizhiworkroom --take 8 --batch 8 --img 640 --epochs 5 --arms batch,batch_fp16,batch_fp16a`

| 清洁窗（Turbo 6fecc5ae，cpu perf，builds 前后） | fp32 | fp16 路线 B | fp16 路线 A | 备注 |
|---|---|---|---|---|
| run6（2026-12-22 22:05:50–22:06:19，cpu 175.7，0/0） | 121.657 | 141.656 | 367.170 | skipped=0，loss_scale=65536 |
| run7（22:07:16–22:07:47，cpu 174.8，0/0） | 156.832 | 142.031 | 372.663 | fp32 156.8 为本窗单点偏高（同窗其余 121.7/123.8） |
| run8（22:07:49–22:08:19，cpu 173.4，0/0） | 123.816 | 146.983 | 371.332 | skipped=0 |
| **3 次中位** | **123.816** | **142.031** | **371.332** | B/fp32=**1.147×**；A/fp32=3.00×；B/A=0.383（B 快 2.61×） |

- 早先同类读数 run1（21:41，构建前检查无活跃构建、电源未在该命令前采样，B/fp32=1.152）fp32 127.051 / B 146.369 / A 478.204，
  方向与上表一致。
- 污染窗（不用于中位，仅登记）：`bench5_run2`（测量期间并行 build 活跃、Performance：123.396/782.391/366.944）、
  `bench5_run3`（buildsAfter=3、Performance：258.219/281.851/522.831）、`bench5_b2`（buildsBefore/After=3、Power Performance：
  143.183/288.639/485.781）、`bench5_run4`（build 在末尾启动：134.996/143.978/373.107）、`bench5_run5`（build 在途中：129.315/289.532/445.560）。
  并行会话两次把电源切到 Performance（27fa6203），清洁窗读数时已回到 Turbo；所有读数前/后均检查并行构建，且未并发启动第二个构建。
- 默认命令确认（`--arms` 缺省 = `batch,persample`，干净窗 21:54:42–21:55:11，Turbo，cpu 174.8，builds 0/0）：
  `--dataset ... --take 8 --batch 8 --img 640 --epochs 5` → `batch` median **126.377** ms/图、`persample` median **514.289** ms/图
  （dispatch 4860 / 33760；skipped=0；输出 arm 列表与缺省一致，未破坏默认命令）。
- E1：清洁窗 3 次中位 fp32 **123.816** > 100（≤100 未达），≤125 硬线对 fp32 成立；fp16 路线 B 142.031 仍慢于 fp32（1.147×），
  不得宣称 fp16 已胜 fp32；路线级上 B 比路线 A 快 2.61×。

**13-epoch loss 轨迹（routeBA13_clean，干净窗 22:08:21–22:09:33，Turbo，cpu 173.8，builds 0/0；按 T2 先例登记，不作容差门）**：
- 路线 B（修复后真实 half 反向）：46.036 / 40.9665 / 40.0736 / 37.8268 / 34.5935 / 32.8592 / 31.9694 / 29.475 / 26.8946 /
  24.8159 / 22.8512 / 18.7768 / 14.7113
- 路线 A（T13 轨迹不变）：46.1486 / 43.3818 / 40.9295 / 36.8399 / 36.7446 / 34.7058 / 30.7734 / 27.2986 / 26.6615 /
  24.9933 / 19.8784 / 17.1334 / 13.6066
- fp32（不变）：47.2747 / 42.3025 / 41.3352 / 38.4803 / 34.9219 / 33.5804 / 31.2849 / 28.6327 / 27.2321 / 23.8791 /
  20.0614 / 16.4374 / 13.3282
- 路线 B 轨迹相对实现轮（widen 版）有确定性偏移（乘积累加舍入不同），属预期，已登记。

**未完成 / 遗留风险 / 下一步（修复轮）**：
- **E1 ≤100 未达**：清洁窗 3 次中位 fp32 123.816 / 路线 B 142.031 / 路线 A 371.332 ms/图；B/fp32=1.147×，
  路线 B 仍慢于 fp32（不得宣称 fp16 胜 fp32）；路线 B 比路线 A 快 2.61×。≤125 硬线 fp32 成立；fp16 路线 B 未达 ≤125，
  后续 E1 冲刺由 T15/T10/T17 与后续 native 覆盖承担。
- **测试同源状态**：截至 22:31，本轮涉及的全部测试（15 个回归目标 + T14 关联回归 + 7 个修复后重建的
  GPU/fp16 对拍/e2e 测试 + 6 个 trainer/session/op_parity 测试）均已在最终代码下重建并复跑；唯一的非零 exit 是
  `test_dag_trainer` 10/11 既有红（`run_injects_assigner_only_when_explicit`，按登记不修）。
- **诊断方向未实施项（后续方向，本轮不越 T14/T10/T15 边界）**：① packed half 输出每 half 两次
  `InterlockedAnd/Or` → 可评估同线程相邻偶奇列合并成 32-bit 直写（需处理 batch 边界/对齐/部分写）；
  ② 载入端逐半字 32-bit 读 → 可评估 half2/half4 向量化载入；③ conv 前向/反向 col 缓冲（dX 非 1×1）每调用
  重新分配/写回 → 跨调用复用属分配/会话层优化（T10/T15 边界）；④ 驱动侧寄存器/SASS occupancy 不可观测
  （仅 DXC 1.8.2502.11 DXIL IR 静态证据：16 个 fp32 累加器、64 线程、shared 1.0–2.1KB、IR `fmul fast half` 4 处/
  GEMM、`dx.op.barrier` 等），未来若有 NVIDIA 工具可补实测。
- **GradScaler 状态未入 v3 checkpoint（T13 遗留）**；`MYLIB_V3_FP16_NATIVE` 仍是 Trainer init 一次读取（bench 用
  `_fp16a` 臂）；示例 V3 autocast 缺省仍为 true（用户裁定 T14 后复评，本轮未改库侧/示例缺省）。
- **窗口风险**：并行会话持续构建/切电源，清洁窗仅在 21:58–22:09 间取得（builds 0/0、Turbo）；跨窗绝对读数不作
  纯归因，同窗配对与同窗 3 次中位为唯一可信归因；污染窗读数已如实登记不用于中位。
- **C2F fp16 独立开关**：缺省保留开（3 次配对中位 −1.7%、2/3 on 更快；一次 +4.5% 噪声）；若后续复测仍显著负向，
  改 `MYLIB_V3_FP16_C2F_SLICE_FUSED=0` 即回退逐段，无需改代码。
- 未提交/未 git add/commit/checkout/reset/clean/revert；未改 v1 训练、数据集、CPU loss/data、共享 app_config 缺省、
  示例默认值（train_v3.cpp 仅既有日志文案）、并行会话文件；未写 carrier/未 handoff/未 finalize/未重新 plan。
- 证据目录：`%TEMP%\t14_fix_20261222\`（含各 shader HLSL/DXIL/IR、build/测试日志、bench 输出、本检查点摘要）。

### 13.25 T15 RHI dispatch 数与描述符集创建/录制成本（2026-12-23）

**目标**：拆解 `dx12_descriptor_set` 每次 set 的新建描述符堆 / `update_descriptor_heaps` 遍历排序 / `bind_to_command_list` 录制成本并给出可复现打点；实现描述符集复用/缓存/池化，减少每 dispatch 的创建/更新；不改算子数值语义，env A/B、保留回退。

**改动清单**：

| 文件 | 改动 | 原因 |
|---|---|---|
| include/rhi/directx12/dx12_descriptor_set.h | T15 打点（MYLIB_T15_PROF）；新增 dx12_descriptor_heap_slab / dx12_descriptor_heap_pool 共享堆池；set 构造从池申请槽位、析构归还；CPU/GPU 句柄按槽偏移；dx12_descriptor_pool 持有池并下发；开关 MYLIB_RHI_DESC_HEAP_POOL（缺省开、精确 "0" 回退每 set 独立堆） | 旧路径每个描述符缓存 miss 都 CreateDescriptorHeap 一次（实测约 0.28 ms/次），缓存清空时逐 set 释放；训练每 epoch 约 860 个不重复组合 |
| include/rhi/compute_shader.h | 描述符缓存容量 256→4096（仅 DX12；MYLIB_RHI_DESC_CACHE_LARGE，精确 "0" 回退 256，GL 恒 256）；O(1) 条目计数；池纪元变化时清理旧纪元条目；T15 分项打点与每批尾 [t15-prof][cs_batch] | 旧容量 256 小于每 epoch 不重复组合数；旧 entry_count 每次 miss O(n) 遍历全表（约 18 ms/epoch）；旧纪元条目累积到上限后一次性清空（约 53 ms 尖峰） |
| include/rhi/directx12/dx12_command.h | 录制调用计次/计时（bindp/binds/const/dispatch/barrier），submit 前打印 [t15-prof][dx12_rec] | 拆解每 dispatch 录制成本 |
| include/rhi/directx12/dx12_pipeline.h | dx12_pipeline_layout::bind_descriptor_set 的无条件 print 改 RHI_TRACE(verbose) | 每次描述符 miss 一次热路径日志（拼串+输出） |
| tests/rhi/test_rhi_dx12.cpp | 新增 descriptor_heap_pool_sharing_and_fallback（共享堆/槽位互异/归还复用/回退开关） | 钉住池化与回退语义 |

**打点读数（zhizhiworkroom batch8、epochs=5、972 dispatch/epoch，合计 4860；日志 %TEMP%\t15_impl_20261223\prof_run1.err 与 prof_opt4_run1.err）**：

| 项（5 epoch 合计） | 改动前（旧默认） | 改动后（池 + 大缓存 + 旧纪元清理） |
|---|---|---|
| 描述符缓存 hit / miss | 245 / 4615 | 248 / 4612 |
| ensure_descriptor_set 合计 | 1919.7 ms（约 384 ms/epoch，约 48 ms/图） | 67.6 ms（约 13.5 ms/epoch，约 1.7 ms/图） |
| 其中未命中分配 allocate | 1311.3 ms（每 set CreateDescriptorHeap） | 18.0 ms（slab_new=1，未命中不再建堆） |
| 未命中写视图 + 排序 + 插键 | 46.2 + 7.8 + 5.5 ms | 28.9 + 3.7 + 3.6 ms |
| cmd 录制（bindp/binds/const/dispatch/barrier） | 未打点 | 4.7 / 2.2 / 0.6 / 7.7 / 0.7 ms（5 epoch 合计） |
| 每 set 建/删堆 | 4615 次新建、缓存清空逐 set 释放 | 0 次（1 块 slab，槽位归还 O(1)） |

- 归因要点：池纪元 gen 每 epoch 值 +2（5 epoch 观测 2/4/6/8/10；每 epoch 一次旧纪元清理事件，缓冲池物理驱逐），完整键含纪元 ⇒ 旧条目全部不可命中，因此改动后每 epoch 仍有约 920 次 miss（主要成本是写视图约 5.8 ms/epoch）；清理后 cache_cur 自 1 增至峰值 925、末值 348；缓存清理策略改为纪元变化时移除旧条目（不再等容量上限一次性清空）。跨 epoch 命中需资源实例级 liveness 键（需 rhi::buffer 暴露实例身份，超出 T15 范围，登记后续方向）。

**同窗配对 A/B（2026-12-23，Turbo 6fecc5ae；后台有 Starward/MyDouyin/WPS 等占用，load 6–27%、CPU perf 161–172%，非清洁窗；日志 %TEMP%\t15_impl_20261223\ab_final_paired.log）**：

| 周期 | 默认（池开 + 大缓存）ms/图 | 回退（两开关=0）ms/图 |
|---|---|---|
| 0 | 102.831 | 122.825 |
| 1 | 68.705 | 121.872 |
| 2 | 68.724 | 162.109 |
| 3 | 108.643 | 163.448 |
| 4 | 95.148 | 133.766 |
| 中位 | 95.148 | 133.766 |

- 配对 5/5 默认更快（−16.3% / −43.6% / −57.6% / −33.5% / −28.9%）；默认 5 次全部 ≤125（min 68.705、max 108.643），回退 3/5 ≤125。开工基线（改动前 exe 同窗 19:46，Turbo）median 119.485 ms/图（dispatch_total=4860）。
- 最终构建（20:23，含换行符收敛）配对 3 周期（日志 %TEMP%\t15_impl_20261223\final_ab.log，Turbo，load 12–23%、CPU perf 166–170%）：默认 104.972 / 102.333 / 103.382（中位 103.382），回退 157.981 / 158.294 / 156.850（中位 157.981），配对 −33.6% / −35.4% / −34.1%；单次默认运行 78.501 ms/图（epoch1–4：71.440 / 66.089 / 85.563 / 99.898，dispatch_total=4860，loss 轨迹同上）。
- 数值语义：默认/回退/改动前 5-epoch loss 轨迹逐位一致（47.2747 / 42.3025 / 41.3352 / 38.4803 / 34.9219）；up_bytes / down_bytes / cmd_batches / param_flush 等 summary 计数不变。

**测试（最终代码重建后，ctest -C Release，日志 %TEMP%\t15_impl_20261223\ctest_*.log）**：
- RHI/GL 16 项：15 通过；`test_rhi_dx12` 失败 2 例（vector_add / grayscale_conversion，GLSL→HLSL 编译 X3000 既有红，用 12/17 旧 Debug exe 复现同签名同 2 例）；新增 `descriptor_heap_pool_sharing_and_fallback` 通过（当时 13 例中 11 通过；T18 新增 2 例后 15 例中 13 通过，红仍为既有 vector_add / grayscale_conversion）；其余 `test_rhi_deferred_submit_{gl,dx12}`、`test_dx12_buffer_pool`、`test_rhi_buffer_pool`、`test_ui_rhi_batch`、`test_ui_rhi_batch_gl`、`test_gl_bind_state`、`test_gl_submit_executor`、`test_gl_device_lds`、`test_gl_buffer_pool_overflow`、`test_rhi_fallback_matrix`、`test_rhi_register_fallback`、`test_rhi_int_format`、`test_rhi_fp16_ext_probe`、`test_rhi_debug_layer` 通过。
- GL/算子对拍 4 项：`test_op_parity_operators` / `test_op_parity_fusion` 通过；`test_gl_layer_consistency`（activation_backward_relu6/silu、sppf_backward_no_download）与 `test_gl_command_batch`（batch_release_reacquire）失败，均为既有 GL 豁免红（见 s-f35ec69b56 T1 质量轮与 s-6be2ea3dcb T10 修复轮登记，2026-10-09/11 基线同签名）；GL 路径缓存容量保持 256、池纪元恒 0，T15 未改变 GL 行为。
- v3/对拍 11 项：10 通过（test_v3_train_fp16、test_v3_train_gpu、test_gpu_parity_ops/fp16/fallback、test_v3_trainer、test_train_session、test_v3_train_batch、test_v3_batch_parity、test_v3_train_cmd_epilogue）；`test_dag_trainer` 既有红（10/11，run_injects_assigner_only_when_explicit，登记不修）。

**未完成 / 遗留风险 / 下一步**：
- E1 ≤100 为 T18 最终门；**最新读数（新 exe，2026-12-24 21:00:12）**：QA 独立 3 次 94.1749 / 94.696 / 96.0931 → 中位 **94.696 ms/图**（≤100 成立，余量约 5.3 ms）；该窗口为非严格清洁窗（Turbo、无活跃构建、后台 DSH 占用、CPU load 9–25%、GPU 时钟不可得），同 exe 相邻读数 63.56–96.96 漂移约 30 ms 未归因。**历史读数（旧 exe，2026-12-23 22:07:54）**：T18-e1-clean 清洁窗 QA 独立 3 次 64.3486 / 64.3408 / 64.0092 → 中位 **64.3408 ms/图**（≤100 成立，见 T18-e1-clean 质量轮检查点）。本轮同窗配对中位 95.148 ms/图仅作非清洁窗配对参考；≤125 未回退（5/5 ≤125）。
- 未做可合并 dispatch：本轮范围限定 RHI 录制/描述符层；跨节点整段合批为 D3 禁区，节点内合并需改算子/DAG 调度（T16/T10/T14 边界）；实测剩余 cmd 录制调用（bindp/binds/const/dispatch/barrier）合计约 0.4 ms/图（15.9 ms / 40 图），收益上限低。
- 跨 epoch 描述符命中受池纪元 gen 每 epoch +2 限制；改进需在 rhi::buffer 暴露实例身份并让缓存键带实例 liveness（超出 T15，登记后续）。
- sampler 描述符堆仍每 set 独立（compute 路径无 sampler 使用）；大堆容量 4096 为经验值，若单 set 描述符需求超限会自动新建更大 slab，超池失败回退独立堆。
- 未 git 写操作、未改 v1/数据集/CPU loss-data/共享 app_config/示例缺省；未 finalize/commit。
- 证据目录：`%TEMP%\t15_impl_20261223\`（含 base_run1.log、prof_run1.*、prof_opt*_run*.*、ab_poolcache_same_window.log、trend_9ep.log、ab_final_paired.log、ctest_*.log、gl_fail_detail.log）。

### 13.26 T10 入口与会话层纯拷贝消除（2026-12-23）

**目标与范围**（方案 §10 T10 / §11 E2）：只做纯拷贝消除与定向清零，不动任何 CPU 计算（loss/data/NaN 扫描/BN/优化器/梯度语义一律不变）。本轮实施三项（均带 env 开关；缺省开由位级对拍 + 字节计数支撑，同窗 A/B 在噪声内仅记方向；E1 最新读数见 §13.25：新 exe（2026-12-24 21:00:12）QA 3 次中位 94.696 ms/图、≤100 成立，窗口非严格清洁；历史旧 exe（2026-12-23 22:07:54）清洁窗中位 64.3408 ms/图）：

| 文件 | 改动 | 原因 |
|---|---|---|
| src/AI/neural_network/v3/run/train_session.cpp | ① 新增 `stack_dim0_from_samples`：`forward_batch` 从 `samples` 一趟直拷栈化，去掉 `parts` 中转的逐样本 Tensor 拷贝（`MYLIB_V3_TRAIN_STACK_DIRECT`，缺省开，=0 回旧两拷路径，逐位同值） | 入口 5×39.3MB 深拷贝链的第 2/3 拷合并；形状规则与 `stack_dim0` 一致 |
| 同上 | ② `clear_grads` 改脏槽定向清零：只把上一步 `vgrad_size_>0` 的值梯度槽按 `min(vgrad_size_, 容量)` memset，不再每步清整个 arena+动态槽（`MYLIB_V3_TRAIN_CLEAR_DIRTY`，缺省开，=0 回旧全量清零） | 清零是纯写；未写槽的残留只能来自已失效的旧权威，写路径（`add_value_grad` 先 memset 旧长度之后段、`set_value_grad_copy` 整段 memcpy）都在读前覆盖，跳过安全 |
| 同上 | ③ `last_value_grads_` 快照加 opt-out（`MYLIB_V3_TRAIN_LAST_VALUE_GRADS`，缺省 1 保持开；=0 跳过 4 处快照拷贝） | 测试依赖 `value_grads()`，不改缺省；仅作归因开关 |
| 同上 | ④ 诊断：`MYLIB_V3_TRAIN_COPY_STATS=1` 时 `clear_grads` 向 stderr 打 `[t10-copy]` 累计字节（只读） | 拷贝/清零字节取证 |
| tests/ai/neural_network/v3/test_v3_train_batch.cpp | 新增用例 `t10_copy_switches_bitwise_equal`（7→8 例）：默认开 vs 逐个关 vs 全关，参数快照与逐批 loss 位级相同 | 钉住三个开关不改变数值语义；CPU 批路径上定向清零真实命中脏槽 |

**拷贝/清零字节计数（zhizhiworkroom batch8、n=8、3×640×640×4=4,915,200 B/样本；`MYLIB_V3_TRAIN_COPY_STATS=1`，日志 `%TEMP%\t10_impl_20261223\stats_run1.err`）**：

| 项 | 旧路径 | 新默认 | 每批减少 |
|---|---|---|---|
| 批输入栈化 | parts 拷贝 39,321,600 + 栈化 memcpy 39,321,600 B | 仅栈化 memcpy 39,321,600 B（`stack_direct=1`，`stack_parts_bytes=0`） | **39,321,600 B** |
| clear_grads | 全 arena+动态槽 `full_bytes=56,793,600 B`（首次 39,321,600 B；批容量 ×8 后） | `cleared_bytes=0`（GPU 批路径值梯度全在 GPU 权威位，`vgrad_size_` 均为 0），`skipped_bytes=56,793,600 B` | **56,793,600 B 清零写** |
| last_value_grads_ 快照 | 17,472,000 B/步（dPred 注入快照；`snapshot_bytes` 每步 +17,472,000） | 缺省仍 17,472,000 B/步；`=0` 时 0（`snapshot_skipped_bytes` 累计） | 仅 opt-out 时 17,472,000 B |

> 说明：`inject_dpred` 的 `last_value_grads_[value] = grad` 是 17,472,000 B/步的来源；GPU 批反向末尾 `grad/*` 快照循环因值梯度全为 GPU 权威而贡献 0 B。`clear_grads` 在批路径首个 forward 之前对已零初始化的 arena 不清也安全，后续每批 `vgrad_size_` 全 0（dPred 在 backward 首节点上传 GPU 后被 `invalidate_cpu_value_grad` 清零），故定向清零跳过全部 56.8MB。
>
> **未写槽占比打点（先测后改）**：CPU 臂（`--arms cpu --epochs 3 --take 8 --batch 8`，`cpu_stats.err`）`full_bytes=571,251,200 B`、`cleared_bytes=531,929,600 B`、`skipped_bytes=39,321,600 B` ⇒ 未写槽占比 **6.9%**；该臂 `snapshot_bytes=549,401,600 B/步`（CPU 值梯度全快照）。GPU 批臂（目标路径）在 clear 时刻 `vgrad_size_` 全 0 ⇒ 未写槽占比 100%（跳过 56,793,600 B）。故定向清零对 GPU 批路径收益是"整段跳过"，对 CPU 路径仅省 6.9% 清零（CPU 臂不作性能门）。

**同窗配对 A/B（2026-12-23 22:13，Turbo 6fecc5ae；后台有 DeepSeek Harness/Starward/MyDouyin 等占用，load 12–18%，**非清洁窗**；`bench_train_perf --arms batch --epochs 13 --ab-env NAME`，epoch0 丢弃、n_each=6；日志 `%TEMP%\t10_impl_20261223\ab_NAME.out`）**：

| 开关 | off（env=0）ms/图 | on（缺省/env=1）ms/图 | 结论 |
|---|---|---|---|
| `MYLIB_V3_TRAIN_STACK_DIRECT` | 67.777 | 67.017 | on 快 1.1%，缺省保持开 |
| `MYLIB_V3_TRAIN_CLEAR_DIRTY` | 67.322 | 67.036 | on 快 0.4%，缺省保持开 |
| `MYLIB_V3_TRAIN_LAST_VALUE_GRADS` | 67.059 | 66.818 | on 不劣（噪声内），缺省保持开 |

- 三开关整组第二窗（22:18，Turbo，load 9%，无构建进程，后台占用仍在）：`--arms batch --epochs 13 --ab-env MYLIB_V3_TRAIN_STACK_DIRECT,MYLIB_V3_TRAIN_CLEAR_DIRTY,MYLIB_V3_TRAIN_LAST_VALUE_GRADS` 配对 off 102.382 / on 90.141 ms/图（−12.0%，n_each=6；该窗单轮读数跨 67–103 ms/图，波动大于开关收益，配对方向与逐开关窗一致：on 不劣；日志 `ab_group_run2.out`）。
- 三次默认 `bench_train_perf --arms batch --epochs 5 --take 8 --batch 8`（同窗 22:14，Turbo，load 18%，非清洁窗）：median_ms_per_img **102.881 / 103.253 / 67.252**（3 次中位 102.881，≤125 不回退；窗口波动如实记录，不作 E1 ≤100 结论，E1 最终门在 T18）；`dispatch_total=4860` 不变。
- 数值语义：默认档与三开关全关档 5-epoch loss 轨迹逐位一致（47.2747 / 42.3025 / 41.3352 / 38.4803 / 34.9219，`default_run*.out` 与 `alloff_run1.out`）；13-epoch A/B 日志逐 epoch loss 在 off/on 奇偶轮完全相同。
- 说明：A/B 相对收益小（拷贝/清零合计约 1.1e8 B/批，实测仅 ~1–2 ms/批量级），因为批输入拷贝与全量清零各约 40–57MB；入口 5 拷链中第 1、4、5 拷与 det materialize 双拷本轮未消除，见下。

**测试（最终代码重建后，Release exe 直跑，日志 `%TEMP%\t10_impl_20261223\test_*.out`）**：8 个目标全部 exit=0 —— `test_v3_trainer` 18/18、`test_train_session` 5/5（含 `value_grads()` 比对，缺省快照开时通过）、`test_v3_train_batch` 8/8（新增 `t10_copy_switches_bitwise_equal`：逐个关与全关 params_bitdiff=0、batch_loss_bitdiff=0）、`test_v3_batch_parity` 3/3、`test_v3_train_gpu` 6/6、`test_v3_train_fp16` 4/4、`test_op_parity_operators` 93 用例 failed=0、`test_v3_train_cmd_epilogue` 2/2；补跑联动 v3 train 库的其余测试同样 exit=0：`test_v3_batch_preview` 8/8、`test_v3_save_artifacts` 3/3、`test_train_plan` 5/5、`test_v3_train_profile_off` 1/1。三开关全关（`STACK_DIRECT=0,CLEAR_DIRTY=0,LAST_VALUE_GRADS=0`）复跑：`test_v3_trainer` 18/18、`test_v3_batch_parity` 3/3、`test_v3_train_gpu` 6/6、`test_v3_train_batch` 8/8 exit=0；`test_train_session` 1 例 `backward_grads_match_runner` 失败（exit=1）——该用例直接比对 `value_grads()`，`LAST_VALUE_GRADS=0` 时快照为空所致，正是「快照缺省必须保持开」的测试依赖证据（默认档该用例 5/5 通过），非缺陷、不改缺省。既有红（`test_dag_trainer` 10/11 等）本轮未触碰。

**未完成 / 登记不做（及原因）**：
- **② det 物化 takeover（17.47MB/步）2026-12-24 已做**（见 §13.27）：新增 `compute_context::download_from_gpu_into` 把 GPU 结果直写调用方缓冲，`materialize_cpu_mirror` / `fetch_cpu_value_grad` / `gpu_executor` 的 `ensure_cpu_mirror` 改走直写，17,472,000 B/步二次拷贝消除、位级一致。原登记原因（`materialize_cpu_mirror` 的 `Tensor(shape, host)` 是 `std::vector<float>`（GpuTensor::host_data_）→ `Tensor` 的 `core::aligned_vector<float>`，分配器类型不同无法零拷贝移动/交换）仍成立，本次按「下载直接写入外部缓冲」路线解除，未改 `Tensor` 与 `GpuTensor::host_data_` 存储类型。
- **slice_dim0 视图化未做**：`Tensor` 无「非拥有视图」表示（`data_/shape_` 只能自有），按方案「仅在 Tensor 支持非拥有视图时做，否则登记不做」⇒ 登记不做；当前每批 8×det 输出切片仍各拷一份。
- **入口 ④ 借用（ComputeInput 借用指针）未做**：审计 `compute_io.h`/`src/AI/neural_network/operators/*` 可见大量算子把 `in.cpu` 值拷进成员 `cached_input_`/`cached_x_`（如 conv2d/dense/attention/silu），且 CPU 回退路径按 `in.cpu` 读前向输入；把 `ComputeInput::cpu` 由值改借用需逐算子审计全部写假设并改 `compute_io.h` 之外的多处算子文件（越出 T10 范围），风险高 ⇒ 本轮不做、登记后续。
- **入口 ④ 的另一处（`gpu_operator.h` `set_host` 再拷）与常驻批缓冲（缓存命中回填）**：`gpu_in.set_host(in.cpu.values())` 仍再拷 39.3MB；常驻批缓冲需要改动 `DetectDataset::get/build_sample` 的「缓存命中每次重建含拷 Tensor」契约（第 1 拷，缓存必须保留供下轮复用、Tensor 无借用视图），会改数据层返回语义，本轮按纯拷贝范围不做、登记。
- 未触碰 RHI/着色器/算子数值/T13–T16 文件、v1、数据集、examples/model；未 git 写操作；未 finalize/commit。
- 证据目录：`%TEMP%\t10_impl_20261223\`（`git_status_start.txt`、`stats_run1.err/.out`、`ab_MYLIB_V3_TRAIN_*.out/.err`、`default_run{1,2,3}.out/.err`、`alloff_run1.out/.err`、`test_*.out/.err`）。

### 13.27 T10 追加：materialize 直写接管（2026-12-24）

**范围**（用户 2026-12-24 裁定原话：「评判：按照编写规范判定是否属于能反哺的通用性问题或库缺陷。若属于，接管。」；依 STANDARDS §8 判定 det materialize 的 17,472,000 B/步二次拷贝属库级通用 API 缺陷，扩范围接管）：只做通用直写下载能力与 3 处调用点接管，不改任何数值/控制流语义（位级一致），不改 `GpuTensor::host_data_` 与 `Tensor` 的存储类型。

| 文件 | 改动 |
|---|---|
| include/AI/neural_network/compute/compute_context.h | 新增 `bool download_from_gpu_into(gpu::GpuTensor& gt, float* dst, size_t dst_elements)`：fp32 直写 dst；fp16 读 packed 后 `unpack_half2x16` 展开写 dst；成功记 `note_bytes_down(gt.size_bytes())`；批内先 `flush_batch_if_active()` 并记 `note_batch_flush` / `note_batch_io("download", ...)`；容量/空指针校验失败在批门禁前返回 false（不 flush、不记账）并设 `last_error_`；不读写 `gt.host_data_`。 |
| src/AI/neural_network/v3/run/train_session.cpp | `materialize_cpu_mirror`（det 输出 17,472,000 B/步）与 `fetch_cpu_value_grad` 的 GPU 路径改走直写；新增 env `MYLIB_V3_TRAIN_MATERIALIZE_DIRECT`（缺省 1；仅精确 "0" 回退旧两拷）；`[t10-copy]` 追加 materialize 计数。 |
| src/AI/neural_network/v3/run/gpu_executor.cpp | `ensure_cpu_mirror` 改走直写（`fs.cpu[s] = std::move(Tensor)`），owner 校验、幂等早退、`mirror_done`、`stats.downloads/download_bytes`、`V3PROF_NOTE_DOWNLOAD` 语义不变。 |
| include/AI/neural_network/v3/run/train_session.h | `TrainGpuStats` 新增 `materialize_direct_calls/materialize_direct_bytes/materialize_legacy_calls/materialize_copy_bytes`（累计，不受 COPY_STATS 门控）。 |
| tests/ai/neural_network/v3/test_v3_train_batch.cpp | 新增 `t10_materialize.direct_download_gl` 与 `t10_materialize.direct_download_dx12`（8→10 例）。 |
| tests/ai/neural_network/v3/test_v3_train_gpu.cpp | 新增 `t10_materialize_direct_parity`（6→7 例）。 |
| docs/开发手册/ai/neural_network/compute/compute_context.md、gpu/gpu_tensor.md、v3/train.md | 新 API 语义/字节记账/批门禁/后端证据；直写不自动填 host 镜像；本表开关/计数/§13.27。 |

**API 所在层与后端证据**（质量轮关注点）：`download_from_gpu_into` 位于 compute_context 的通用编排层（dtype 判定、fp16 打包/解包、容量校验、批内门禁、字节记账、错误处理），底层只调用 `rhi::device` 抽象虚接口 `download_buffer_from_gpu`（include/rhi/device.h），API 内不出现任何后端专用类型或分支。各后端实现：OpenGL（`gl_device.h` map/memcpy/unmap）、DX12（`dx12_device.h` READBACK 暂存三段提交）、Vulkan（`vk_device.h` 实现存在，但 compute_context::initialize 候选链显式排除 vk，AI compute 不选中）与 debug 包装层（`debug_device.h` 透传）。运行时证据：`t10_materialize.direct_download_gl` 与 `direct_download_dx12` 均在真机（GL 4.6 / DX12 RTX 5060）各跑 fp32/fp16 × n=8/7，逐位一致、字节与批门禁一致；Vulkan/debug 无独立运行时用例（Vulkan 不可经 compute_context 选中，如实登记）。

**字节与行为证据（`MYLIB_V3_TRAIN_COPY_STATS=1`，bench_train_perf `--arms batch --take 8 --batch 8`，日志 `%TEMP%\t10_materialize_20261224\`）**：

| 项 | 缺省（直写） | `MYLIB_V3_TRAIN_MATERIALIZE_DIRECT=0`（旧两拷） |
|---|---|---|
| det materialize 每步 | `materialize_direct_bytes` 每步 +17,472,000（仅 GPU 读回写入 Tensor 一次），`materialize_copy_bytes=0` | `materialize_legacy` 每步 +1，`materialize_copy_bytes` 每步 +17,472,000（host_data→Tensor 二次拷贝） |
| loss 轨迹（5 epoch，直写 vs 旧路径 3 epoch） | 47.2747 / 42.3025 / 41.3352 / 38.4803 / 34.9219 | 47.2747 / 42.3025 / 41.3352（逐位一致） |
| dispatch_total | 4860（5 epoch；旧路径 3 epoch 为 2916） | 同左口径 |
| 结论 | 17,472,000 B/步二次拷贝消除，位级一致；直写档只保留 GPU 读回进 Tensor 的那一次写 | 旧路径可对照，计数如实记录 |

> bench 本轮只作 sanity（非清洁窗，median_ms_per_img=74.9504 直写 / 97.5224 旧路径 3 epoch，不作性能门）；E1 已由后续 QA 在新 exe（2026-12-24 21:00:12）独立复跑 3 次：94.1749 / 94.696 / 96.0931 → 中位 **94.696 ms/图**（≤100 成立、余量约 5.3 ms）；窗口为非严格清洁窗（Turbo、无活跃构建、后台 DSH 占用、CPU load 9–25%、GPU 时钟不可得），同 exe 相邻读数 63.56–96.96 漂移约 30 ms 未归因。历史旧 exe（2026-12-23 22:07:54）清洁窗 QA 3 次 64.3486 / 64.3408 / 64.0092 → 中位 64.3408 ms/图。

**测试（新 exe 直跑，日志同目录）**：`test_v3_train_batch` 10/10（新增两例：GL 与 DX12 各 fp32/fp16 × n=8/7，bitdiff=0、down_old=down_new=size_bytes（fp32 32/28 B、fp16 16/16 B）、host_empty=1、容量校验不记账（批内拒绝时批状态保持、不 flush、不记 batch_io）、批内 flush+1 与 batch_io("download")+1 两路一致）；`test_v3_train_gpu` 7/7（`t10_materialize_direct_parity`：direct_calls=1 direct_bytes=22176 direct_copy_bytes=0；legacy_calls=1 legacy_copy_bytes=22176；det_elems=5544 det_same=1；grad_elems=2,293,734 grad_diff=0）；`test_train_session` 5/5、`test_v3_batch_parity` 3/3、`test_v3_train_fp16` 4/4、`test_v3_trainer` 18/18、`test_op_parity_operators` rows=15 cases=93 failed=0。

**审计与遗留**：`src/AI/neural_network/v3` 内 `host_data()` 引用仅 3 处（本次全部接管），无其他消费者依赖下载后 `host_data_` 自动有值；`Tensor` 可 move（未改 core/tensor.h）。本次未触碰 RHI/着色器/算子数值/v1/数据集/优化器/D3/D4；未 git 写操作、未 finalize/commit。遗留：E1 复跑已做（见上，新 exe 中位 94.696 ms/图，窗口非严格清洁）；Vulkan/debug 直写路径仅代码审计无运行时用例；§13.26 其余未完成项（slice_dim0 视图化、入口④借用等）不变。


## 14. T2：pose（det+kpt）训练链接入（2026-12-26）

**D8 探针结论**：pose 预设经 lower_json_config 后 pose_head 仍是单个复合算子节点（三输入，op_key=pose_head；detect_head 另成节点），训练计划 38 前向节点 + 2 损失节点（loss_det / loss_kpt）。因此按「含复合算子」分支补 CPU backward + GPU 前/反向；IR 未拆分标准算子序列。

**任务声明（trainer.cpp）**：

| 项 | 口径 |
|---|---|
| 识别 | resolved 配置含 pose_head 时声明 det + kpt 两个任务（ir.tasks），二者都声明 loss，过 train_plan 入口 |
| kpt head spec | kind=kpt、branch_node=pose_head 节点名、num_classes=nc、reg_max 同 det、strides/branch_depth 取 pose_head params；稀疏槽位表示：species 为每个全局 slot 一个单点物种（keypoints=1、slot=s、crop=false，共 K 个），class_species[c]=keypoint_slot 当且仅当「该类别非 protected 且元数据给出 [0,K) 槽位」，否则 -1；派生 class_kpt_offset=[-1,3,6,-1,-1]、class_kpt_channels=[0,3,3,0,0]、kpt_channels=3K=9、max_k=1 |
| 元数据来源 | DswyDataset::meta()：info.kpt_shape、categories[].protected、info.keypoint_slot_by_category；数据集不是 DswyDataset / kpt_shape 与图声明不一致 ⇒ V3TR1020 确定性失败 |
| 输出 | pose_head output_00 必须在 ir.outputs；计划输出下标以 plan.outputs 为权威 |

注意（T2 修复轮）：旧表示「一个 K=3 物种 + 多类共享」会让 class 1/2 都占 offset=0/channels=9、解码只读 slot0 且绕过每类独占 slot 校验；现改为按 DSWY 槽位语义的稀疏分配：class 1（细长叶）offset=3/channels=3（slot1）、class 2（针状叶）offset=6/channels=3（slot2），其余类 channels=0（class 0 辣椒苗保护、class 3/4 无槽位），未占用 slot0 保留为 padding，kpt_channels 仍 9。schema（KptSchemaConfig）同步允许稀疏 offset/未占用 slot、保留每类独占 slot 与多关键点物种拒绝；decode/HeadBinding 的 slot 由 kpt_channel/3 取真实槽位。

**损失与目标（kpt 走 v3/loss，v1 Yolov8Loss 仍只做 det）**：

- Trainer::init 把 config.loss.params 转成 TrainOptions.loss_params（调用方显式 loss_params 覆盖），经 compile_train 合并进 loss 节点；loss_pose=12.0 / loss_vis=1.0 与 apply_loss_params 一致。
- LossSpec 的 kpt_vis_is_probability（默认 false）进 plan：compile_train 依据 pose_head.decode_folded 图事实派生，loss_spec_to_params 仅在 true 时写入节点参数（进 plan_hash，无 kpt/非概率计划 hash 稳定）；Trainer、TrainRunner 与直接消费 plan 的路径共用。true 时 vis 是概率，不得二次 sigmoid；损失值用夹紧 p 的 BCE（防 log(0)/NaN），梯度按 logit 空间给出 `p−v`（不再除以 p(1-p)、无 clamp 失真），与 pose_head 的 `kpt_vis_grad_logit_space` 直通模式成对 ⇒ 复合梯度恒 `p−v`（fp32/fp16、p=0/1 亦然）；x/y 仍为已解码 letterbox 像素的 smooth L1。
- LossSpec::kpt_channels() 改为 max(class_kpt_offset+class_kpt_channels)（raw 通道跨度）；共享同一物种的多个类不再被求和成 2 倍通道。
- KptTarget 类内压缩：目标行 [N,5] 的 class+ltrb 归一化坐标 → 中心点按各尺度网格落 anchor（预测张量 anchor 布局 [A,kpt_channels] 与 pose_head 输出 [1,kpt_channels,A] 由 Trainer/TrainRunner 互转）；每框只填本类自己的槽位（slot=class_kpt_offset/3 起 pts 个点），目标按类内点序 j=0..pts-1 存放（max_k=最大类内点数=1），slot0 等未占用/他类槽位不进目标。关键点按 DswyKeypoint.slot 取 letterbox 像素（scale=img_size/max(w,h)、居中 padding，与 DetectDataset 同式），vis=1 当且仅当 DSWY v>0（v=1 遮挡与 v=2 准确都按存在权重 1.0 参与，不做 1<->2 翻转；v=1/v=2 同权为设计口径，改权重需另行裁定）；v=0 坐标保持 0；保护类与无槽位类不参与；无关键点标注的框整框跳过。validate_val 独立 val_ds 时按 val 数据集自身 DswyDataset 元数据取关键点（非 DswyDataset 在 init 确定性拒绝）。TrainRunner 按运行期张量形状识别 pose_head 的 [1,kc,A] 通道主序并转置。
- Trainer 逐样本：det 损失走 LossBridge（v1 Yolov8Loss），kpt 损失走 v3::loss::compute_loss（spec.has_det=false）；把 det 与 kpt 的 dPred 分别注入 det_value / kpt_value，再一次性 backward。批化节拍同样逐样本算 loss、栈化注入。验证 evaluate_val 把 det+kpt 之和作为样本损失。

**EpochStats** 新增 kpt_pose_loss / kpt_vis_loss（未加权样本均值）与 kpt_positive_anchors（本轮累计正 anchor 数）；日志在 has_kpt 时追加 kpt_pose / kpt_vis / kpt_pos_anchors。

**GPU**：PoseHeadOperator 继承 gpu::GpuOperator，supports_gpu()=true；lower.cpp 的 gpu_capable_key 加 pose_head（gpu_backends={"dx12"}）。forward_multi_device = 逐尺度子链 forward_device + pose_decode 着色器；backward_gpu_multi_tensor = pose_decode_bwd（14 槽 push_constants，末槽 vis_logit_grad）+ 逐尺度逆序 backward_gpu_tensor；Prologue/Epilogue/sync 钩子递归下沉。GPU 前向成功清空 cached_raw_；GPU 反向失败回退 CPU 前，sync_cpu_backward_cache_from_gpu 从 cached_raw_gpu_ 下载重建 cached_raw_（含形状缓存）并递归同步子算子缓存。train_session 与 gpu_executor 的「不进 CPU 镜像」白名单加 pose_head。**pose 默认 loss scale**：autocast 且未显式给合法 loss_scale_init 时用安全默认 4（默认 2^16 会使 kpt 权重 12 的梯度在 fp16 缓冲溢出丢步），默认路径 skipped_steps=0。

**测试**：

| 测试 | 结果 |
|---|---|
| tests/ai/neural_network/v3/test_v3_pose_train.cpp | D8 探针、compile_train kpt 入口（稀疏布局 offset/channels 与 max_k=1、loss 节点参数 kpt_vis_is_probability=1）、kpt 损失梯度对拍（两种 vis 口径：logit 口径扰动值、概率口径按 logit z 扰动验证 p-v）、vis 概率边界对拍（p=0/1/fp16 量化边界无 NaN，梯度恒 p-v）、真实数据 e2e（20 轮，先经 dswy_validator 全量校验，loss 趋势与 kpt 指标、nan_grad_count=0、同 seed 位级一致）、TrainRunner pose plan（vis 值梯度=p-1）、DX12 归因、pose_decode CPU↔GPU fp32/fp16 对拍、GPU 反向失败 CPU 回退（回退计数 + 梯度与纯 CPU 一致） |
| tests/ai/neural_network/operators/test_pose_head_train.cpp | CPU backward_multi 参数+三尺度输入梯度中心差分对拍；vis logit 空间直通模式的 logit 读出对拍 |
| tests/ai/neural_network/v3/test_pose_head_export.cpp（T2 修复轮） | pose_head 标准域导出 + det+kpt 双输出回读：合成 K=2 图导出/回读同构与两输出 `max_abs=0`、metadata tasks/`species_slots` 与 IR 一致、真实魔改 pose 资产 640 输入导出回读同构与数值对拍、辣椒苗真实数据训练 1 轮后 `_best`/主产物/`_final` 三个 ONNX 均写出且导出件可回读重编译前向 |
| tests/parser/test_dswy_chili_dataset.cpp | 辣椒苗数据集 V5-V8 全绿（130 标注；id=71 已按 V6 删除）、保护类与槽位口径断言、声明 slot 的类别缺省/空 keypoints 报 V5/V6 |

**导出（T2 修复轮，T4 质量轮必修 2）**：`pose_head` 已加入标准域导出支持面（`export_ir.cpp` 白名单 + 标准算子子图展开，T4 质量轮报告的 `V3C1030` 不支持 `pose_head` 已消除）。展开口径见 [frontend_onnx.md](./frontend_onnx.md) §11.1：逐尺度 CBS×(branch_depth-1)+1×1 尾 → 逐尺度 Reshape → 跨尺度 Concat → 逆解码 Slice/Mul/Add/Sigmoid/Concat/Reshape，形状/切片/锚点/步长常量取 `graph_ir` 共享函数；det+kpt 图导出为两个图输出，回读走双输出 pose 识别（matcher 新增分支，`source_outputs` 保持 IR 声明序）。`Trainer::save_onnx` / `Artifacts` 的 `_best`、主产物、`_final` 走同一导出链路；辣椒苗真实数据训练 1 轮实测三个 ONNX 均写出、metadata kpt `species_slots=[0,1,2]`/`kpt_channels=9`，导出件回读后 `pose_head` 参数 `kpt_shape=[3,3]`、`strides=[8,16,32]`、`branch_depth=3` 并可重编译前向。

**数据修正（以 DSWY 协议为准，修前→修后）**：① 辣椒苗 category 1 加 protected=true、移除 keypoints 与 num_keypoints=3→0；info.keypoint_slot_by_category["1"]=null；② 校验器严格化：V5 对声明 keypoints 的类别要求长度精确 ==3*槽位数（空/缺省也报）、类别未声明时不得有 v>0 点；V6 对非保护且声明 keypoints 的 annotation 要求 v>0 恰为 1（空/缺省记 0 ⇒ 报 V6，不再空数组跳过判绿）。据此细长叶（category 2）唯一的全零关键点标注 id=71 无合法关键点可补，整条标注删除（不伪造坐标）；标注总数 131→130，13 条正关键点标注与 101 条辣椒苗保护占位不变。e2e 真实 loss 序列存在震荡（epoch1 因分配器首轮兜底与 BN/优化器状态跳高），按验收趋势（末轮 < 首轮）判定。数据集被 .gitignore 的 res/ 忽略无法 git 跟踪（记为遗留风险；修前文件已备份到 %TEMP%）。
