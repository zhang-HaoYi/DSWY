# YOLOv8 训练路径统一 4D + 配置驱动化 实施方案

> 目标：将 `neural_network` 分支的 YOLOv8 训练路径改造为「全程 NCHW 4D 契约 + 彻底配置驱动」，并移植旧分支 `AI::network::compatible::yolov8` 已验证的生产数学（损失梯度 + 检测头反向），替换当前占位实现。
>
> 核心约束：**配置驱动网络**。一切变点（strides / block_order / 分配器 / 权重）进配置，代码不硬编码具体布局。

> **实施状态**：Phase 0-4 已全部落地（2026-08-30）。Phase 3 部分3（TaskAlignedAssigner 接入）已闭环：`Yolov8Loss` 经 `assigner_type/topk/alpha/beta/eps` 配置驱动创建 `TaskAlignedAssigner`（`align=score^α×IoU^β`，topk=13 官方默认），分配器输入统一像素坐标，正样本触发 CIoU/DFL、soft 标签做 cls。**Phase 4（数据流整批 [B,C,H,W] 批化）已落地**：`DAGTrainer::run` 检测损失（yolov8）走整批一次前向（Backbone/BN/C2f/SPPF/DetectHead 均支持 [B,C,H,W]，BN 采用 batch 内跨样本统计——标准训练语义）+ 逐样本损失/梯度切片 + 整批一次反向，新增 `test_yolov8_batch_train` 验证 B>1 整批路径可用、损失有限无 NaN。语义口径更新：**整批 BN 为标准语义，与 batch=1×N 严格不等价**（原「batch>1==batch=1×N」等价性说明以 Phase4 落地为准修正）。

## 1. 背景与问题

新分支 `AI::neural_network` 的 YOLOv8 训练当前存在三类特化/占位，与「配置驱动 + 4D」的主线相悖：

1. **维度翻译特化**：`DAGTrainer::run` 在 3D/4D 间来回 `unsqueeze/squeeze/unsqueeze`（输入喂算子前升 4D、预测对齐 target 压缩回 3D、梯度再升 4D），训练循环成了"维度翻译器"。
2. **类型特化（dynamic_cast）**：多输入算子（Concat/DetectHead）的 `forward_multi`/`backward_multi` 分派靠 `dynamic_cast` 硬编码，且分布在**两处**——`dag_builder.cpp` 的 prepare_fn 与 `dag_trainer.cpp` 的 run 循环；新增多输入算子必须改训练代码。
3. **占位/硬编码实现**：
   - `DetectHeadOperator::backward_multi`：强制假设 `batch_size=1`、靠 `grad_size` 反推 `input_size`、硬编码 `strides={8,16,32}`、**不回传子头权重梯度**（检测头卷积权重永远不更新）。
   - `Yolov8Loss`：CIoU 梯度为简化近似、DFL 损失 `+=0.1` 占位、GT 分配为贪心 IoU、`stride = 640/H` 反推。

## 2. 事实基座（现状确认）

| 项 | 结论 | 依据 |
|---|---|---|
| 配置管道 | 已通：文件 → `ConfigParser`(静态) → `NetworkConfig` → `DAGBuilder::build` → `DAGTrainer::run` | `core/config.h` `ConfigParser` |
| Conv2d 批处理 | `Conv2dOperator::forward/backward` 均支持 4D `[N,C,H,W]` | `conv2d_operator.cpp` forward L145-186 / backward L189-213 |
| 多输入分派 | 存在两处 `dynamic_cast`（dag_builder + dag_trainer） | `dag_builder.cpp` L291-323、`dag_trainer.cpp` L237-264 |
| 布局顺序 | 新分支 `[cls..., reg...]`；旧分支 `[reg..., cls...]` | `detect_head_operator.cpp` fwd/L232-241；旧 detect_head.cpp fwd_training L620-691 |
| 损失数学 | 新分支已有 CIoU/BCE/DFL 解析梯度骨架；缺完整 CIoU 梯度、DFL 真值、TAA | `yolov8_loss.cpp` L346-513 |
| TAA | `TaskAlignedAssigner` + `AssignerRegistry` 已存在，经配置可接 | `training/assigner.h`、`task_aligned_assigner.h`、`registry/assigner_registry.h` |

## 3. 总体原则

1. **全程 NCHW 4D 契约**：算子、损失、数据统一 4D（batch 维一等公民）；只有 DetectHead 的内部 1D flatten 输出例外（由损失按配置解析）。
2. **变点进配置**：strides、block_order、assigner、scale_sizes 等全部配置字段，单一事实源，代码不出现硬编码布局。
3. **契约化多输入**：多输入能力声明在 `OperatorBase` 基类（默认实现），训练代码统一调用，消灭 `dynamic_cast`。
4. **数学从生产旧分支移植**：CIoU 完整梯度、TAA、DFL 真值梯度——避免在新分支重造验证成本，布局以旧分支 `[reg|cls]` 为基准并可配置。
5. **batch 语义**：损失归约 `loss = Σ per_sample / N`；检测（yolov8）整批 BN 为标准训练语义（batch 内跨样本统计），**与 batch=1×N 严格不等价**（以 Phase4 落地口径为准，原「batch 等价」约束按此修订）；通用/回归路径保持逐样本前向+反向不变。

## 4. 配置字段增量（单一事实源）

### 检测头（`OperatorConfig.params`，type=detect_head）

| 字段 | 类型 | 说明 |
|---|---|---|
| `in_channels_list` | `[int]` | 各尺度输入通道（已有） |
| `num_classes` | `int` | 类别数（已有） |
| `reg_max` | `int` | DFL 分布桶数（已有） |
| `strides` | `[int]` | 各尺度步长，**替代硬编码 `[8,16,32]`** |
| `block_order` | `"reg_first"\|"cls_first"` | raw 输出块顺序，`forward_multi` 拼序与损失解析同读 |

### 损失（`LossConfig.params`，type=yolov8）

| 字段 | 类型 | 说明 |
|---|---|---|
| `box_weight`/`cls_weight`/`dfl_weight` | `float` | 子损失权重（已有） |
| `num_classes`/`reg_max` | `int` | 元数据（已有） |
| `scale_sizes` | `[[int,int]]` | 各尺度 H×W（已有，改由配置/Builder 显式算） |
| `block_order` | `string` | 与检测头一致的块顺序（新增） |
| `strides` | `[int]` | 各尺度步长（新增，替代 `640/H` 反推） |
| `assigner` | `string` | 目标分配器类型，走 `AssignerRegistry`（⚠️ 现默认 `cqglw_taa`，2026-09-26 起；`task_aligned` 仍可显式指定） |
| `assigner_params` | `map` | 分配器参数，**白名单 24 键（19 分配器 + 5 loss 侧）跨 setup 累积**（缺键保留旧值；2026-10-11 `43237790` 现行）：分配器侧 `topk, alpha, beta, eps, top_boost_negmax, top_boost_ema, top_boost_gtmin, greedy_fallback, boost_ema, soft_gamma, soft_floor, align_ema, stage_a_score_ema, conflict_rule, falloff_boost, falloff_skip_starved_gt, monitor_interval, min_pos_iou, size_select_gamma`，loss 侧 `cls_monitor_interval, pos_cls_denom, neg_cls_denom, denom_scope, size_weighted_loss`；优先级 assigner_params > TrainConfig optional > JSON > 默认（⚠️ 2026-09-26：center_weight/min_iou/预测框中心门控已还原移除、top_boost 并入 cqglw_taa，现行见 10_training_inference.md） |
| `cls_loss_on_negatives` | `bool` | 负锚 BCE 参与开关（默认 `true`；只控负项参与，正/负锚分母已由下两键独立控制） |
| `pos_cls_denom` | `float` | 正锚 cls 分母：缺省 `0` → 动态 `÷max(num_pos,1)`（91a1dcb7）、`>0` 固定、`<0` 拒收保 0 |
| `neg_cls_denom` | `float` | 负锚 cls 分母三态（`954c691f` 修 negMax 卡门）：缺省 `-1` → 动态 `÷max(num_pos,1)`、`0` → 回退÷na（旧行为）、`>0` 固定、负值拒收保 -1；报告/梯度同口径 |
| `top_boost`/`top_boost_negmax`/`top_boost_ema` | `bool`/`float`/`float` | 最佳锚点开顶（默认 `true`/`0.5`/`0.9`）：negMax 的 EMA（惯性系数 `top_boost_ema`）低于 `top_boost_negmax` 时，每 GT 对齐度最高（target_scores 最大）的正样本 anchor 正类分类 target 提为 `1.0`，其余样本 soft×w 衰减曲线不变；EMA 门控防多图反弹振荡/偶发「诈0」误开门，`DAGTrainer::run` 默认注入（⚠️ 2026-09-26：center_weight/min_iou/预测框中心门控已还原移除、top_boost 并入 cqglw_taa，现行见 10_training_inference.md） |

> 检测头与损失**必须同读同一 `block_order`/`strides`**，否则解析错位。两者由 `NetworkConfig` 提取并注入。

## 5. 分阶段实施（顺序依赖，可独立验收）

### Phase 0 — 基类多输入契约（去类型特化）

- `OperatorBase`（`core/operator.h`）新增两个**非纯虚**默认实现：
  - `virtual result<Tensor> forward_multi(const vector<Tensor>& inputs)`：默认 `return forward(inputs[0]);`
  - `virtual result<vector<Tensor>> backward_multi(const Tensor& g)`：默认 `backward(g)` → 单元素序列
- `ConcatOperator` / `DetectHeadOperator` 以现有 `forward_multi`/`backward_multi` 为 `override`。
- 清理两处分布的多输入分派：`dag_builder.cpp`（prepare_fn L291-323）与 `dag_trainer.cpp`（run 循环 L237-264 及反向 L335-378）统一改调 `forward_multi`/`backward_multi`，删除全部 `dynamic_cast` 与临时 `fprintf` 诊断。
- **验收**：编译通过，`test_dag_trainer` 现有用例转绿；前向/反向行为与现状一致。

### Phase 1 — 布局配置化

- `DetectHeadOperator::setup` 增读 `strides`、`block_order`（替代硬编码 stride 与写死拼序）。
- `DetectHeadOperator::forward_multi` 按 `block_order` 拼序，**并缓存各尺度输入形状 + 子头输出布局**（消灭 backward 的 `grad_size` 反推）。
- `Yolov8Loss::setup` 增读 `block_order`、`strides`，不再 `640/H` 反推 `scale_sizes`。
- **验收**：改 `strides`/`block_order` 配置即切换行为，无需改码。

### Phase 2 — DetectHead 反向重写（4D 批处理 + 权重梯度回传）

- 删除占位 `backward_multi`（batch=1/反推/不回传权重）。
- 重写为：按 4D grad 块对**每个尺度**调用子 `Conv2dOperator::backward`，得子头权重梯度（子头自身 `Parameter` 累积）+ 上游 4D 特征图梯度，按 `block_order` 拆分分发上游。依赖 Phase 0 的 `backward_multi` 被 `DAGTrainer` 调用的契约。
- **验收**：子头参数梯度非零；新增单尺度+多尺度梯度数值对拍；batch>1 与 batch=1×N 单步梯度等价。

### Phase 3 — 损失数学移植

> ✅ **已全部落地（2026-08-30）**，部分1（CIoU 完整梯度）、部分2（DFL 真值梯度）、部分3（TaskAlignedAssigner 接入）均完成。

- `Yolov8Loss` CIoU 梯度由「简化」替换为旧分支完整解析梯度推导（旧 `detect_head.cpp` `ciou_loss`，L931-1029）。
- GT 分配由贪心 IoU 替换为 `TaskAlignedAssigner`（`AssignerRegistry` 按配置创建，默认 `task_aligned`）。
- 修掉 DFL 占位 `+=0.1`，接入真实 DFL 梯度（复用算子 `DflLoss`）。
- **部分3 落地细节**：`AssignerBase::assign` 改为 `vector` 输入（`anchor_centers`/`pred_boxes`/`pred_scores`/`gt_targets`），`AssignerResult` 新增 `target_gt_inds`；`TaskAlignedAssigner`（topk=13、α=0.5、β=6.0，`align=sigmoid(score)^α×IoU^β`，center-in-GT 过滤 `select_candidates_in_gts`，**预测框中心也必须 ∈ GT**（2026-09-22 `948a3e7d`），可选 **`min_iou`**（默认 0 关，`c9ac8072`），soft = `align × max_iou / max_align`）；`Yolov8Loss` 新增 `assigner_` 成员，`setup()` 由 `assigner_type`/`topk`/`alpha`/`beta`/`eps`/`min_iou` 配置驱动创建；`compute_loss_impl(_with_grad)` 统一像素坐标（由最粗尺度推导输入边长 S 替代硬编码 640、`stride=S/H`、GT 归一化 [0,1] 缩放像素与 anchor 同系）、soft 标签做 cls、正样本触发 CIoU/DFL，修复 with_grad 分支 `block_order` 忽略 `reg_first` 的 bug，无正样本时贪心 IoU 兜底；`DAGTrainer::run` 下发 `cfg.assigner/assigner_params`。`format_loss` 另含只读诊断 `pos`/`negHi`/`negMax`（高置信负样本排查；单图长跑 ep300 可压到 `negMax≈0.26`）（⚠️ 2026-09-26：center_weight/min_iou/预测框中心门控已还原移除、top_boost 并入 cqglw_taa，现行见 10_training_inference.md）。
- **验收**：loss 从初值明显下降；NaN/inf 守卫；单图数值对拍旧分支人工/自动测试。

### Phase 4 — 数据流统一 4D + 训练循环批化

> ✅ **已落地（2026-08-30）**。

- `DAGTrainer::run` 重构训练循环：新增三个复用 lambda——`forward_once`（按 DAG 拓扑一次前向，输入可为 `[1,C,H,W]` 或整批 `[B,C,H,W]`）、`backward_once`（按逆拓扑一次反向）、`stack_batch_inputs`（批内样本堆叠为 `[B,C,H,W]`）。
- **检测（yolov8）整批路径**：损失 `type=="yolov8"` 时整批一次前向（Backbone 卷积/BN/C2f/SPPF/DetectHead 已支持 `[B,C,H,W]`，BN 采用 batch 内跨样本统计——标准训练语义）→ 输出 `[B*total_per_sample]` → 逐样本按边界切片调 `loss_fn compute/gradient`（保持 TAA 逐图分配语义）→ 整批梯度一次 `backward_once` → 梯度切片做 NaN/inf 清洗置 0。删除了原逐样本 `unsqueeze([1,C,H,W])` + 反复前向/反向。
- **通用/回归路径**：其余损失保持逐样本前向+反向（语义不变，仅用 `forward_once`/`backward_once` 复用）。
- **语义口径**：整批 BN 为标准语义（batch 内共享统计），与 batch=1×N 严格不等价（**这是 Phase4 的目标特性，非回归**；对应批次 >1 时的「batch 等价」说明以本段为准更新）。
- **验收**：新增 `tests/ai/neural_network/test_yolov8_batch_train.cpp`——用 YOLOV8n 预设 + 合成双样本（64×64，各含一个归一化框），batch_size=2，训练 1 epoch；`mylib_AI` 编译通过，测试通过（整批 nb=2 单 epoch avg_loss=50.997，有限非 NaN；box=0.886 / dfl=11.09 表明 CIoU/DFL 正样本触发）。

### 依赖关系与文件清单

```
Phase 0: core/operator.h · operators/concat_operator.h · operators/detect_head_operator.h
         runtime/dag_builder.cpp · training/dag_trainer.cpp · 对应 .cpp
Phase 1: operators/detect_head_operator.{h,cpp} · loss/yolov8_loss.{h,cpp}
         config/yolov8_presets.h(样例配置)
Phase 2: operators/detect_head_operator.{h,cpp}
Phase 3: loss/yolov8_loss.{h,cpp} · training/assigner.*（复用）
Phase 4: training/dag_trainer.cpp · tests/ai/neural_network/test_yolov8_batch_train.cpp
```

## 6. 硬约束与规避

- 改动**全部位于新分支** `AI::neural_network`，不触碰旧分支 `AI::network` 生产代码，不踩「基本组件不可改」红线。
- 布局遵守记忆约束 **`sample outer, scale inner`**；`block_order` 默认对齐官方/旧分支 `reg_first`。
- 损失归一化 `Σper_sample/N`；detect 整批 BN 为标准语义（batch 内共享统计），梯度路径补 NaN/inf 清洗。
- 全程 `mylib::result`，不抛异常；注释与命名全中文（专有名词/代码语法除外）。

## 7. 验收与测试

- 每 Phase 独立编译 + 对应测试转绿（`test_dag_trainer` / `test_detect_head` / `test_yolov8_loss` / `test_yolov8_real_train` / `test_yolov8_batch_train` 等）。
- 配置驱动测试：仅改配置字段（block_order/strides/assigner）即切换，不改代码。
- 整批训练验证：`test_yolov8_batch_train` 用合成双样本（batch_size=2，B>1 整批 BN 路径）单 epoch 断言 `run ok`、损失有限且非 NaN（标准 BN 语义，不与 batch=1×N 做严格等价对拍）。
- 数值对拍：迁移后 `Yolov8Loss` 梯度 vs 旧分支生产实现。

## 8. 文档联动

落地过程中同步更新 `README.md`（模块文档列表 + 本方案条目）、根 `CONTEXT.md`、`CHANGELOG.md`。