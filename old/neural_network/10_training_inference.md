# 训练与推理框架

## 概述

在核心接口（算子 / 张量 / 注册表 / 运行时）之上，`neural_network` 补齐了从数据到训练到部署的完整闭环，包括：`Optimizer`（优化器）、`LRScheduler`（学习率调度）、`Trainer`（训练器）、`DAGTrainer`（DAG 训练器）、`DataLoader`（数据加载）、`NdjsonDataset`（数据集合集）、`DetectDataset`（检测数据集）、`InferenceEngine`（推理引擎）、`CheckpointIO`（检查点导入导出）、`Yolov8Loss`（YOLOv8 联合损失）、`AssignerBase` / `TaskAlignedAssigner`（目标分配器）。

所有组件遵循统一约束：全程 `mylib::result`、不抛异常、无裸 `new` 持有、全中文注释与命名。

## 有状态化改造（Operator / Tensor / Parameter）

本轮改动核心是把算子与张量迁移为**有状态可训练模型**，为自动微分与实际反向传播铺路：

- **Tensor**（`core/tensor.h`）增强：新增 `grad_` 梯度字段（`grad()`/`set_grad`/`add_grad_inplace`）、形状重排（`reshape`/`flatten`）、逐元素与归约运算（`add`/`mul`/`scale`/`dot`/`sum`）、数值稳定辅助（`abs`/`clip`/`reciprocal_safe`/`sqrt_add_eps`）。
- **Parameter**（`basic/parameter.h`）：可训练参数容器，持有权重张量（`value()`）+ 累计梯度（`grad()`/`add_grad_inplace`），并提供 `dec_inplace` 供优化器回调；`zero_grad` 清零梯度。
- **OperatorBase**（`core/operator.h`）契约：`forward(input)` / `backward(grad_output)` / `parameters()` / `init_params(rng)`，**废弃旧签名 `forward(input, config)`**。权重内建于算子，不再由 config 传入。
- **算子实现**：`dense_operator` / `conv2d_operator` 重写为有状态真实前反向（conv 用 `im2col + core::gemm`）；`activation_operator` 真实 ReLU/Sigmoid 前反向；新增 `batch_norm_operator`（3D/2D 布局自适应，训练/推理两态）。算子注册新增 `batch_norm`。
- **优化器状态外部维护**：Adam 的 m/v/t 与 SGD 动量存于 Optimizer 内部 `unordered_map`，不写入算子；配合 Trainer 的 `zero_grad` 与梯度积累，实现多批 backward 后统一 `step()`。

> 修复：`im2col/col2im` 步长 bug——`row_stride` 应为 `col_h * col_w`。

## 组件职责与关键接口

### Optimizer（`training/optimizer.h`）

| 算法 | `OptimizerKind` | 说明 |
|------|-----------------|------|
| SGD | `SGD` | 可选动量（`momentum`），动量缓冲 velocity |
| Adam | `Adam` | 一阶/二阶矩（beta1/beta2/eps） |
| AdamW | `AdamW` | 解耦权重衰减（`decoupled_weight_decay=true`） |

- 权重衰减支持解耦（AdamW 风格，权重先按 `weight_decay` 衰减再更新）与耦合（L2）两种风格。
- 梯度裁剪：按全局 L2 范数（`max_grad_norm>0`）计算裁剪缩放；同时内置 NaN/inf 梯度置零防御。
- 关键接口：`add_parameters(params)`（注册训练参数；**累加注册**，可多次调用——既有登记不被清空、空表调用为 no-op，故调用方需自行去重）、`step()`（裁剪 → 衰减 → 更新，**不清零梯度**）、`zero_grad()`、`set_learning_rate()`。

### LRScheduler（`training/lr_scheduler.h`）

`LRSchedulerKind{ None, Step, Cosine, Exponential }`：`step(opt, epoch)` 依当前 epoch 计算学习率并写入 Optimizer，`current_lr()` 返回最近值。

### DataLoader / Dataset（`data/dataset.h`）

- `Sample{ input, target }`、`Batch{ inputs, targets }` 基础数据结构。
- `Dataset`（`size()` / `get(index)`）抽象 + `supports_visualization()` 虚方法（默认 false，DetectDataset override 返回 true）+ `indices_by_split(split)` 虚方法（默认返回空，DetectDataset override 按 split 字段过滤索引）。
- `DataLoader(batch_size, shuffle, seed)`：`load_batches(ds)` 依批划分全数据集，可选打乱与增强。

### NdjsonDataset（`data/ndjson_dataset.h`）

逐行用 `nlohmann::json` 解析 NDJSON 文件，支持两种行格式：`{"input":[...], "target":[...]}`（显式键）或纯数组 `[features..., label]`（末元素为目标）。`parse_line` 静态方法供复用/测试。

### Trainer（`training/trainer.h`）

- `Trainer(TrainConfig)` 自持算子链（`vector<shared_ptr<OperatorBase>>`，不依赖 `BasicNetwork`）。
- 训练循环：`run(ops, batches)` → 前向 → MSE 损失（含 compute/gradient）→ 逆序 backward → 多批梯度积累 → `Optimizer.step`。
- `TrainConfig` 支持 batch_size / gradient_accumulation / learning_rate / weight_decay / max_grad_norm / save_every + checkpoint_dir/format（json/yaml/onnx）/ shuffle / seed。
- `save` / `load` 落盘算子参数（复用 CheckpointIO），`operators()` 暴露训练结果。

### InferenceEngine（`inference/inference_engine.h`）

- 依据算子配置 `create+setup` 内部算子链（不随机初始化，可复现，可用 `load` 加载权重）。
- `forward`（单样本，`[C,H,W]` 或 `[features]`）、`forward_batch`（批量，逐样本，纯 CPU）、`postprocess`（softmax + top-k 分类）。
- `save` / `load` 复用 CheckpointIO；`set_training(bool)` 透传 BatchNorm 推理态（用 running 统计）。

### CheckpointIO（`versioning/checkpoint_io.h`）

三格式检查点，save→load 回环一致：

| 格式 | 说明 |
|------|------|
| JSON | `save_json`，nlohmann::json 文本 |
| YAML | `save_yaml`，自研对称格式（parser/yaml 仅有解析无写入，故自研文本写出/读回） |
| ONNX | `save_onnx`，**标准 ONNX protobuf**（复用 `parser/onnx`：ir_version=7、完整节点图 NodeProto + 权重 initializer、opset/metadata_props；BN 的 running_mean/var 也持久化为 `op_{i}_running_mean/_var` initializer——不挂节点 input）。旧 MYONNX 魔数协议已废弃：`load_into` 遇 `MYONNX` 开头直接报「已废弃，请重新导出」。支持自定义算子域 `mylib` |

- `save(ops, path)` 按扩展名路由；`load_into(path, ops)` 按扩展名/魔数路由，回填各算子 weight 参数（算子须已按相同结构与顺序 setup 过）。

## CPU 训练/推理闭环示例

```cpp
#include "AI/neural_network/training/trainer.h"
#include "AI/neural_network/training/optimizer.h"
#include "AI/neural_network/inference/inference_engine.h"
#include "AI/neural_network/data/ndjson_dataset.h"

using namespace AI::neural_network;

// 1. 定义网络（有状态算子配置，仅结构/超参，权重内建于算子）
std::vector<OperatorConfig> ops = {
    { "dense", {{"in_size", int(2)}, {"out_size", int(8)}},  "fc1" },
    { "relu",  {},                                           "relu1" },
    { "dense", {{"in_size", int(8)}, {"out_size", int(1)}},  "fc2" },
};

// 2. 数据：NDJSON 数据集 + DataLoader 分批
data::NdjsonDataset ds("data.ndjson");
data::DataLoader loader(32, /*shuffle=*/true, /*seed=*/42);
auto batches = loader.load_batches(ds).value();

// 3. 训练
training::TrainConfig cfg;
cfg.epochs = 10;
cfg.checkpoint_format = "json";
training::Trainer trainer(cfg);
auto result = trainer.run(ops, batches).value();

// 4. 推理 + 后处理
inference::InferenceEngine engine(ops);
for (auto& p : trainer.operators()) { /* 权重已训练进 ops */ }
engine.load("checkpoint.json").ok();   // 或用 trainer.operators() 权重
auto out = engine.forward(sample_input).value();
auto post = engine.postprocess(out).value();   // top_class / confidence / probabilities
```

训练侧同理可配合 `Optimizer` + `LRScheduler`（Trainer 内部已集成）；`set_training(false)` 切换 BatchNorm 到推理统计。

## 与版本管理的衔接

- `CheckpointIO` 提供统一的**权重持久化**通道，`Trainer.save/load` 与 `InferenceEngine.save/load` 复用同一实现，保证「训练落盘 → 推理加载」的格式一致。
- 检查点格式覆盖 json / yaml / onnx，`load_into` 按扩展名/魔数自动路由，`save→load` 回环一致便于回归验证。
- 结构信息（算子配置 `seritalize/deserialize`）与权重信息（`parameters()`）分离：配置描述图结构，权重描述可训练数值，两者分工使版本路由（`VersionRouter`）可按结构版本迁移、检查点仅依赖权重字段。

---

## DAG 训练流水线

### DAGTrainer（`training/dag_trainer.h`）

`DAGTrainer` 是面向检测任务的训练器，基于 DAG 构建流水线（`DAGBuilder`）构建计算图，支持 YOLOv8 等复杂多输入/多输出拓扑结构。

**核心流程**：
1. `build(config, dataset=nullptr)`：调用 `DAGBuilder::build()` 进行拓扑排序 + 算子实例化 + 调度器初始化；传入 dataset 时自动解析 `num_classes: "auto"`
2. `run(dataset, cfg)`：执行训练循环——前向 → 损失 → 手动逆序 backward → 优化器更新

**关键结构**：

| 结构 | 说明 |
|------|------|
| `TrainConfig` | DAG 训练配置（epochs/batch_size/optimizer/lr_scheduler/assigner/NMS/可视化/验证 等） |
| `NMSConfig` | NMS 配置（conf_threshold/iou_threshold/max_detections） |
| `TrainResult` | 训练结果（final_loss + losses + val_losses/val_epochs + test_loss） |

**TrainConfig 关键字段**：

| 字段 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `epochs` | int | 100 | 训练轮数 |
| `batch_size` | size_t | 16 | 批大小 |
| `optimizer` | string | "sgd" | 优化器类型（sgd/adam/adamw） |
| `learning_rate` | float | 0.01 | 初始学习率 |
| `momentum` | float | 0.937 | SGD 动量系数 |
| `weight_decay` | float | 0.0005 | 权重衰减 |
| `max_grad_norm` | float | 10.0 | 梯度裁剪阈值 |
| `lr_scheduler_type` | string | "cosine" | 学习率调度器（cosine/step/exponential/none） |
| `warmup_epochs` | int | 3 | Warmup 轮数 |
| `warmup_lr` | float | 0.001 | Warmup 起始学习率 |
| `final_lr` | float | 0.0001 | 余弦退火最终学习率 |
| `assigner` | `optional<string>` | 空 | 目标分配器类型；空=不覆盖（网络/loss 内建缺省为 `cqglw_taa`，2026-09-26 新默认；旧默认 `task_aligned` 仍可显式指定） |
| `assigner_params` | `optional`（map） | 空 | 分配器参数整表覆盖（白名单 **24 键 = 19 分配器键 + 5 loss 侧键**（2026-10-11 `43237790` 口径）：分配器侧 `topk, alpha, beta, eps, top_boost_negmax, top_boost_ema, top_boost_gtmin, greedy_fallback, boost_ema, soft_gamma, soft_floor, align_ema, stage_a_score_ema, conflict_rule, falloff_boost, falloff_skip_starved_gt, monitor_interval, min_pos_iou, size_select_gamma`，loss 侧 `cls_monitor_interval, pos_cls_denom, neg_cls_denom, denom_scope, size_weighted_loss`；空=不注入） |
| `top_boost_negmax` | `optional<float>` | 空 | cqglw 阶段A→阶段B 的 negMax EMA 门控阈值（显式覆盖；空=不注入，用模块内建默认 0.5） |
| `top_boost_ema` | `optional<float>` | 空 | negMax EMA 惯性系数 α（显式覆盖；空=不注入，默认 0.9） |
| `top_boost_gtmin` | `optional<float>` | 空 | q_ema 顶升阈值（`soft_B=min(1, q_ema/gtmin)`；空=不注入） |
| `boost_ema` | `optional<float>` | 空 | 非正样本 q 记忆的 β 衰减系数（空=不注入） |
| `soft_gamma` | `optional<float>` | 空 | 阶段A 质量分层指数（`soft=pow(iou/iou_best, soft_gamma)×iou_best`，模块内建默认 6.0；空=不注入） |
| `soft_floor` | `optional<float>` | 空 | 阶段A soft 线性下限系数（R5 方案甲，`soft=max(幂律, soft_floor×iou)`，模块内建默认 0.5，[0,1] 合法、0=关闭逐位退化 R4、<0/>1 拒收；空=不注入） |
| `align_ema` | `optional<float>` | 空 | 阶段B 选样键滑窗惯性 λ（R6，模块内建默认 0.9，[0,1) 合法、0=关闭；空=不注入） |
| `falloff_boost` | `optional<float>` | 空 | 负样本 q_ema 加权系数 k（R6，`w_neg=1+(k−1)×q_ema`，模块内建默认 5.0，≥1 合法、1=关闭；空=不注入） |

> 旧 `bool top_boost` 字段（2026-09-24）**已删**，门控语义由 cqglw_taa 承接、键名沿用 `top_boost_negmax/ema/gtmin`。**优先级链**：`cfg.assigner_params` > TrainConfig 显式（optional 非空）> 网络 JSON `loss.params` > 模块内建默认；`assigner_type` 与白名单键跨 setup **累积**（缺键保留旧值）。

| 字段 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `nms` | NMSConfig | - | NMS 配置 |
| `visualize` | bool | false | 是否在训练中可视化预览（需数据集支持） |
| `visualize_every` | int | 1 | 可视化开关（1=每次传入网络的 batch 都可视化，0=关闭） |
| `visualize_count` | int | 4 | 每次可视化几张图（0 全部） |
| `val_interval` | int | 0 | 每 N epoch 做一次 val 评估（0=关闭） |
| `val_samples` | int | 4 | val 随机抽样数（0=全部 val） |
| `val_conf` | float | 0.25 | val 推理置信度阈值（仅检测数据集可视化用） |
| `test_on_finish` | bool | false | 训练结束后自动跑 test 评估 |
| `test_samples` | int | 0 | test 抽样数（0=全部） |
| `test_conf` | float | 0.25 | test 推理置信度阈值（仅检测数据集可视化用） |
| `vis_dir` | string | "" | 可视化保存目录（空=不保存；检测数据集可从 COCO 路径推导） |

### 使用示例

```cpp
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/config/yolov8_presets.h"

using namespace AI::neural_network;

// 1. 加载预设配置（num_classes 设为 "auto"）
const char* json = yolov8::presets::YOLOV8N_JSON;

// 2. 解析为 NetworkConfig
auto cfg_result = builder::ConfigParser::parse(json);
auto& net_cfg = cfg_result.value();

// 3. 准备数据集
auto ds = data::DetectDataset::create(ndjson_path, 640, 32, true);

// 4. 构建 DAG（传入 dataset 自动解析 auto num_classes + loss params）
training::DAGTrainer trainer;
trainer.build(net_cfg, &ds.value()).value();

// 5. 配置训练参数
training::TrainConfig train_cfg;
train_cfg.epochs = 50;
train_cfg.batch_size = 8;
train_cfg.optimizer = "adamw";
train_cfg.learning_rate = 0.001f;
train_cfg.visualize = true;        // 启用训练可视化（cv::imshow「训练样本」窗口，原图+GT 框）
train_cfg.visualize_every = 1;     // 可视化开关：1=每个传入网络的 batch 都可视化，0=关闭

// 6. 训练
auto result = trainer.run(ds.value(), train_cfg).value();
// result.val_losses  → 每个验证间隔的 val 平均损失
// result.val_epochs  → 对应的 epoch 编号（1-based）
// result.test_loss   → 训练结束后 test 集平均损失（未评估为 0）
```

### 验证与测试评估

`DAGTrainer` 支持训练中验证和训练后测试，通过 `Dataset` 基类的 `indices_by_split` 统一接口获取划分索引：

- **验证（val）**：`val_interval > 0` 时，每 N epoch 从 val split 抽样，计算 `val_loss`（纯推理 no_grad，不更新参数）；val 为空时自动回退到 train split。检测数据集额外生成推理可视化图（GT 框绿 + 预测框红）。
- **测试（test）**：`test_on_finish = true` 时，训练结束后从 test split 全量/抽样评估 `test_loss`；test 为空时回退到 train split。检测数据集额外生成推理可视化图。

```cpp
training::TrainConfig cfg;
cfg.val_interval = 5;       // 每 5 epoch 验证
cfg.val_samples = 4;         // 随机抽 4 张
cfg.test_on_finish = true;   // 训练后评估 test
cfg.vis_dir = "output/vis";  // 可视化保存目录

auto result = trainer.run(dataset, cfg);
for (size_t i = 0; i < result.val_losses.size(); ++i) {
    std::cout << "Epoch " << result.val_epochs[i]
              << " val_loss=" << result.val_losses[i] << std::endl;
}
std::cout << "test_loss=" << result.test_loss << std::endl;
```

**通用评估路径**：`evaluate_loss()` 走 `Dataset` 基类统一接口（`get(index)` + `loss_fn_->compute()`），不特化具体数据集类型，适用于任何可计算损失的数据集。

**可视化路径**：仅 `DetectDataset` 支持（`dynamic_cast` 安全跳过），通过 `PostProcessorRegistry` 解码 + `draw_inference_preview` 拼图保存。

## YOLOv8 损失函数

### Yolov8Loss（`loss/yolov8_loss.h`）

YOLOv8 联合损失函数，组合 CIoU + BCE + DFL 三个子损失，通过权重系数加权求和：

```
Loss = box_weight × CIoU/Σw + cls_weight × BCE/na + dfl_weight × DFL/Σw
```

> `Σw = Σ target_weights`（正样本权重之和）：`w` 由分配器经 `AssignerResult.target_weights` 给出——`task_aligned` 恒不填（⇒ 全 1.0、`Σw == num_pos`），`cqglw_taa` 填 `w_geo`（中心距门控，见下）；`cls` 分母由 `pos_cls_denom`/`neg_cls_denom` 两键独立控制（见下）。

| 子损失 | 默认权重 | 说明 |
|--------|----------|------|
| CIoU | 7.5 | 仅正样本，÷ `Σw`（`task_aligned` 时即 `num_pos`）（**不乘 soft**） |
| BCE | 0.5 | 全量 anchor 负样本 target=0；正类目标 `t = soft×w`——`soft` 由分配器按阶段给出（`task_aligned` 官方归一；`cqglw_taa` 阶段A 质量分层 / 阶段B q_ema 顶升），`w` = 分配器 `target_weights`（`task_aligned` 恒 1.0）；**正/负锚分母见下方双键三态**（2026-10-05 起缺省均 `÷max(num_pos,1)`） |
| DFL | 1.5 | 仅正样本，÷ `Σw`；目标越界 clamp 后 **照算 CE**（官方 clamp-then-CE，2026-10-05 起；历史「跳过 + 线性旁路」已删，见下） |

> **回归记录（2026-09-22）**：曾按官方 `v8DetectionLoss` 改为 soft-as-target、box/DFL×soft÷tss、cls÷tss，并改 TAA soft 归一/CIoU align。单图训练 **loss 从 ~3 降到 ~1，但验证框从「有 100% 框」变为全无**。已 **整文件回退到 `1fa16935` 基线**（能出完美框的公式），其后分步小改（soft 正类目标、TAA soft 官方归一、中心门控等）。`val_conf` 默认 0.7→0.25 保留。

**分类损失归一化（双键三态，2026-10-05 现行口径）**：

- 分类 BCE 在**全部 anchor** 上计算（负样本 target=0 参与）；box/DFL 才限定在正样本。
- **正锚分母 `pos_cls_denom`**：缺省(0) → 动态 `÷max(num_pos,1)`（91a1dcb7 决策，不再跟随 neg 开关）；`>0` → 固定分母；`<0` 拒收保缺省。
- **负锚分母 `neg_cls_denom`（loss 侧白名单键，`954c691f` 修 negMax 卡门）**：缺省(-1) → 动态 `÷max(num_pos,1)`（与 pos 对称）；`0` → 回退旧行为 `÷cls_denom`（neg 开时 =na，逐位复现修复前）；`>0` → 固定；显式负值拒收保 -1。`compute_loss_impl` 报告与 `with_grad` 梯度两路逐位同口径（R6 约定）。
- 历史语义（`cls_loss_on_negatives` 单开关携带「负项开关 + 正锚分母」双变量）已被两键拆分取代；开关本身只控制负锚项参与，`false` 时分母为预统计 `num_pos`。
- **关掉负样本的后果（已实测）**：冗余 anchor 分类分永不被压低 → 「雷霆大框」。台账见 `docs/compose/plans/2026-09-21-yolov8-cls-loss-bias-init-fix.md`。

**DFL clamp 现行语义（2026-10-05，`170c1e4d` 定稿）**：DFL 目标越出 `[0, reg_max-1]` 时 clamp 到边界后**照算 CE**（`dfl_true_grad` 对边界目标退化为 CE(边界 bin)）——对齐官方 ultralytics `DFLoss`（`target.clamp_(0, reg_max-1-0.01)` 后 CE 照算，已在线核实源码）。前向「跳过 clamped DFL」与反向「`dfl_weight·d_dec` 每 bin 线性常数追加」两处自定义偏离均已删除（前后向绑定修改，E5 恒等指纹 + ΣCE 手算 10.4935 金标验收）。

> **历史注记**：2026-09-22 冻结清单曾把「去 DFL 线性旁路」列为禁令（当年回退系前后向未绑定/缺配套，导致零框）；2026-10-05 经官方取证后**定稿执行删除**（Adam `m/√v` 会把反向常数项放缩成 O(lr) 每步位移且前向 loss 不反映——结构性偏置）。探针 `test_yolov8_ciou_probe` clamped 金标钉住此语义。

**分类头 bias 初始化**：`bias_init ≈ -4.595`（prior=0.01）。

**分配器**：**2026-09-26 起默认 `cqglw_taa`**（`TaskAlignedAssigner` 仍可经 `assigner` 显式指定）。`task_aligned`：类默认 topk=13, α=0.5, β=6；align = `sigmoid(score)^α × IoU^β`；**soft = `align × max_iou / max_align`**（最佳 anchor 的 soft ≈ 该 GT 最大 IoU，而非恒 1.0）——纯官方 TAA（anchor 中心∈GT ∧ IoU>0 → align 选择 → soft 归一化；预测框中心门控 / `min_iou` / `center_weight` 已于 2026-09-26 还原移除）。

**CQGLW_TAA 两阶段分配器（`cqglw_taa`，2026-09-26 新默认）**（`training/cqglw_taa_assigner.{h,cpp}`，注册于 builtin_registry）：

- **阶段A（negMax EMA ≥ 阈值时）**：按 GT 类置信度选 Top-K（废框进得来，防「选不出来」）+ CIoU 中心距几何门控权重 `w_geo = clamp(1 − ρ²/gt_diag², 0, 1)`——分母为 **GT 自身对角线**、**stop-gradient**；ρ² 走 `core::ciou_center_dist2`（`include/AI/neural_network/core/ciou_geometry.h`），与 `ciou_forward`/`ciou_grad` 单一事实源。阶段A 正类 soft 为**质量分层 + 线性下限（R5 方案甲，2026-09-28 已实施）**：`soft = max(pow(iou/iou_best, soft_gamma) × iou_best, soft_floor × iou)`——`soft_gamma` 默认 6.0 压低 conf 最佳但 IoU 次优锚的 t、加速 negMax 塌陷；`soft_floor` 默认 0.5 抬住「conf 最佳锚」（val 可见框来源）的 t 下限防 100 轮破检测线，废锚仍被幂律压住（`soft_floor`=0 关闭逐位退化 R4；两支主导权交叉点 `r = floor^(1/(γ-1)) ≈ 0.8706`）。
- **阶段切换**：negMax 的 EMA（一步滞后、初值 1.0 = 门关、`top_boost_ema` 惯性系数）低于 `top_boost_negmax`（默认 0.5）后进入阶段B。
- **阶段B**：选样键为 align 的 **EMA 滑窗 `q_align`（R6，`align_ema` λ 默认 0.9）**——align 算完后/选样前更新：候选 `q_align = λ·old + (1−λ)·本轮 align`、非候选按 λ 衰减，两阶段都积累、空 GT 路径同款；选样用 `align = score^α × IoU^β` 的滑窗值 + 对齐度损失加权（w/soft 仍用本轮 align 不变）+ per-anchor **q_ema 持续质量记忆**顶升 `soft_B = min(1, q_ema/gtmin)`——**先算 soft 后更新记忆**、非正样本按 β 衰减（`boost_ema`，防顶废框/顶框飘逸）。
- **贪心兜底**：`num_pos==0` 时 soft=w=1（`greedy_fallback`）。
- **选样键尺寸因子 `size_select_gamma`（R1，2026-10-11 `43237790`，默认 0=关闭位级保旧）**：两阶段 Top-K 选样键乘 `f = min(1, (gt_area/pred_area)^γ)`——阶段A `score_ema×f`、阶段B `q_align×f`，order/iou 两 conflict 分支全覆盖；**只改 S4 排序键、不改候选池成员资格**（center-in-GT ∧ IoU>0 ∧ min_pos_iou 不看尺寸），`w_geo`/soft/兜底/记忆/负样本零接触；γ=0 调用点早退零运算；γ<0/NaN 拒收保 0；实验臂 0/0.5/1.0（R0 探针 `test_cqglw_taa_cand_pool_probe` VERDICT=partial：4/5 小 GT 池有合理锚可被顶出、γ=1.0 对 ratio≈4 池全灭；键乘子 topk 恒取满不产生兜底饥饿链）。**注意区分**：loss 侧 `size_weighted_loss` 是分子梯度乘子（改梯度大小不改分配），本键是选样排序因子（改谁被选中）——两键正交。
- **w 消费**：阶段A `w = w_geo`、阶段B `w = w_geo × min(1, align_i/best_align_gt)`，经 `AssignerResult.target_weights` 传递，loss 侧 `t=soft×w`、box/DFL×w、分母 `num_pos→Σw` 钩子通用复用（`task_aligned` 恒不填 ⇒ w≡1 逐位官方）。
- **负样本 q_ema 加权（R6 · C-soft，`falloff_boost` k 默认 5.0）**：非正样本 `target_weights = 1 + (k−1) × q_ema`（q_ema **更新前**取值、空 GT 不填；k=1 关闭 w 恒 1）；loss 两路径（`compute_loss_impl`/`with_grad`）负样本值 ×w 且 **with_grad 梯度 ×w**；**负锚分母由 `neg_cls_denom` 独立控制（2026-10-05 起缺省÷max(num_pos,1)，0 态回退÷na）**——这是**局部**负样本权重，区别于历史「全局改 na 灭框」实验（那条已回退）。
- **观测日志**（全 `_log` 落盘）：首次切换、顶升（含 `cx/cy/iou` 位置与当前 IoU）、阶段A 废框普查整百心跳（含 `ema/neg/thr` 诊断字段）、阶段B 心跳。

> **历史注记（top_boost，2026-09-24 → 2026-09-26）**：旧 `bool top_boost`「最佳锚点开顶」状态机（negMax EMA 门开后把每 GT 最佳 anchor 正类 target 提为 1.0）**已并入 cqglw_taa**——门 = EMA 降阈（`top_boost_negmax`/`top_boost_ema`）、顶升 = `q_ema ≥ gtmin`（`top_boost_gtmin`），键名沿用为白名单键；loss 侧状态机与 `TrainConfig` 的 `bool top_boost` 字段已删。

**`format_loss` 诊断字段（只读，不参与反传）**：

| 字段 | 含义 |
|------|------|
| `pos` | 本轮分配到的正样本数 |
| `negHi` | 负样本中 `sigmoid(p)≥0.5` 的个数 |
| `negMax` | 负样本最高 `sigmoid(p)` |

**单图 87% 废框结论（2026-09-22）（历史记录，2026-09-26 还原后中心门控/min_iou 已移除）**：中心在 GT 外 + `min_iou` 无效 + 日志 `negMax≈0.87` ⇒ 废框是 **高置信负样本**（曾为正、中心漂出后历史 soft 分残留），**不是 TAA 正样本**。640 方图下 train/infer decode 等价。**长跑**：500 epoch、ep300 已 `negHi=0`、`negMax=0.255637`。**冻结清单（⚠ 2026-10-05 勘误）**：cls `÷tss`、关负样本 BCE、box/DFL×soft 三条仍有效；「不改 ÷na」由 `neg_cls_denom` 三态键取代（0 态逐位复现旧行为）；「去 DFL 线性旁路」经官方取证后已定稿执行（见上 DF clamp 现行语义）。

**`serialize_config` 配置回环语义（2026-10-05，`1c707f7a` 定稿；计数 2026-10-11 随 `43237790` 同步）**：定位 = **checkpoint 恢复完整状态**——原六键（type/三权重/num_classes/reg_max）之外补齐白名单 **24 键**（19 分配器键 + 5 loss 侧键；`43237790` 增 `size_select_gamma` 属 map-only「有才写」段，与 `min_pos_iou` 同段；成员键恒输出含缺省值）+ `cls_loss_on_negatives`/`block_order`/`assigner_type` 三个运行键；回环 serialize → setup → 二次 serialize 逐字节一致（`test_yolov8_loss_targeted` B4 钉住）。`read_float` 支持 double/float/**int** 三类型（修 int 字面量被静默吞，与 pos/monitor 读回口径对齐）。

**reg 梯度链（2026-10-05，`488b745b` 四处系统性错误已修）**：①`bbox_ltrb_to_cxcywh_backward` 绝对像素约定 `d_l=+0.5·d_cx−d_w`（旧 d_cx 反号）②`d_dec=−stride·d_abs`（旧 ÷stride 差 256×）③`ciou_grad` IoU 项活跃条件 + `(union+inter)` 因子 + `∂p_area` 三重补全 ④shape 项 8/π² 系数 + alpha−iou 耦合项。**验收规则（ADR）**：金标只能是官方源码或手算——「移植自旧分支生产验证」不作金标；梯度对拍容差紧容差逐超限归因标定（FD 噪声底 = 总 loss float32 ulp/2h，隔离臂全闭合是解析链无 bug 的直接证据）。回归基线：`test_yolov8_ciou_probe` 分项 ≤1e-4、box-only e2e ≤1.5e-4；A 组正锚 task_aligned 容差收紧至 7.5e-3。

**关键接口**：

```cpp
class Yolov8Loss : public LossBase {
public:
    mylib::result<void> setup(const std::map<std::string, std::any>& params);
    mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;
    mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;
    std::string format_loss() const override;
};
```

### 归一化口径与 `denom_scope`（2026-10-06，`f578f8bd`）

**问题（「多图不学」根因候选 P1）**：原实现为**每样本私有分母**——box/DFL ÷ 该样本 `wsum`、cls_pos 缺省 ÷ 该样本 `max(num_pos,1)`、cls_neg 缺省（动态）÷ 该样本 `max(num_pos,1)`。Trainer detect 分支整批前向后**逐样本 compute+gradient**（dag_trainer.cpp:1507-1555），损失求和、梯度 ×1/nb——后果：同一 batch 内 nGT=5 的图每锚 box/cls 梯度只有 nGT=1 图的 **1/5**（批内相对剥夺），且该图负样本 cls 压制力 ∝1/nGT。apple 实测剂量曲线（nGT=1→IoU 0.764 / 2-4→0.222 / ≥5→0.048 全灭）与此吻合（`test_yolov8_loss_multigt_dose`，金标①~⑰ 手算）。

**官方对照（GitHub ultralytics@main `utils/loss.py`，jsDelivr 镜像取源）**：`v8DetectionLoss` 用**批级共享分母** `target_scores_sum = target_scores.sum()`（全 batch 正样本软目标和）——cls（全锚 BCE 含负锚）/box/DFL 共用一个分母，批内图与图每锚梯度强度相同。附官方 TAL 实况（`utils/tal.py`）：class 默认 topk=13 但 loss 构造传 `tal_topk=10`；soft=per-GT 归一 align×max_overlap 一次成型；冲突锚归最高 IoU 的 GT；align 用 CIoU clamp≥0；候选池有小框边长下限 `stride_val`。

**开关**：loss 侧白名单键 `denom_scope`，值 `sample`（**缺省，位级=旧行为**——FNV/hex 基线铁证）| `batch`（同一分母量跨批求和：box/DFL ÷ Σwsum、动态 cls ÷ Σmax(num_pos,1)；`neg_cls_denom=0`（÷na）/`>0` 固定值、`pos_cls_denom>0` 等**非动态键语义不变**）。官方质量口径 Σ(soft×w) 已由阶段③ D_t 臂验证同样平坦，留作后续校准选项。

**batch 口径的两遍协议（硬约束红线，违者破坏魔改分配器语义）**：

> **任何「只读预跑收集 Σ」方案都是错的**——CQGLW 状态（ema/last_neg_max_/q_ema）随 assign 顺序推进，浅拷贝预跑（assign_readonly / set_eval_mode 预演）会让全批样本面对批前状态。**唯一合法 = 两遍真实 assign**：pass1 逐样本 `compute`（训练态真实 assign，结果写**多槽缓存**并自动累加 Σ）→ `set_batch_denom_ready()` → pass2 逐样本 `gradient`（按键匹配消费槽、消费批分母，槽命中**不再 assign**）。

- API：`Yolov8Loss` 非虚方法 `begin_batch_denoms()` / `set_batch_denom_ready()`（先例 `set_eval_mode`）；Trainer 在 detect 分支按 `denom_scope()=="batch"` 分岔，pass1/pass2 样本序严格一致，loss 标量取 pass1 返回值、×1/nb 批均值语义不动。
- 不变式：**每样本每步恰好 1 次 assign**（`assign_invoke_count` pass1/pass2 差分断言钉死，`test_assigner_multigt_dose` / R2a 探针在盯）；多槽缓存生命周期 = 一批。
- eval 恒 `sample` 口径（evaluate_loss 逐样本无批上下文；探针 val_loss 窗口基线不断）——train/val 分母口径差异为已知注记录案。
- 已知遗留：空 target 样本 compute 早退（不入 Σ、assign 落 pass2）中风险待补测；batch 口径下显示 loss 用样本分母/梯度用批分母为有意分叉。
- 验收：`test_yolov8_loss_multigt_dose` 批臂 flat=1.00000000 对拍阶段③分析金标；`test_batch_grad_scale` FNV + `test_yolov8_loss` hex 基线证明 sample 路径零变化。

## 目标分配器

### AssignerBase（`training/assigner.h`）

检测训练中 GT→预测框 的正负样本分配抽象接口。`AssignerResult` 含分配索引与 soft 标签，另有 `target_weights`（样本权重 `w`；空向量 = 未启用，消费端按全 1.0；`task_aligned` 恒空、`cqglw_taa` 填 `w_geo`）。

### TaskAlignedAssigner（`training/task_aligned_assigner.h`）

**分配策略（纯官方 TAA，2026-09-26 还原后）**：
1. `align = sigmoid(score)^α × IoU^β`（plain IoU，非 CIoU）
2. **center-in-GT**：anchor 网格中心 ∈ GT ∧ IoU>0（预测框中心门控、`min_iou`、中心距离权重均已于 2026-09-26 还原移除，现行见上文「CQGLW_TAA 两阶段分配器」小节）
3. 每 GT 按 align 降序 topk；先到先得
4. soft = `align × max_iou / max_align`（最佳 ≈ 该 GT 最大 IoU）
5. 不填 `target_weights`（⇒ 消费端 w≡1）；loss 侧 w 消费钩子（`t=soft×w`、box/DFL×w、分母 `num_pos→Σw`）通用保留

**参数**：

| 参数 | 类默认 | 说明 |
|------|--------|------|
| `topk` | 13 | 每 GT top-k |
| `alpha` | 0.5 | 分类分数指数 |
| `beta` | 6.0 | IoU 指数 |

> `min_iou` / `center_weight` / `center_sigma` / `center_weight_min` 四键已随 2026-09-26 还原移除；分配器白名单现为 **19 分配器键**（loss 白名单合计 **24 键**，2026-10-11 `43237790` 口径：原 13 键 + `falloff_skip_starved_gt` + `monitor_interval` + `stage_a_score_ema` + `conflict_rule` + `min_pos_iou` + `size_select_gamma` 分配器侧，`cls_monitor_interval`/`pos_cls_denom`/`neg_cls_denom`/`denom_scope`/`size_weighted_loss` loss 侧），详见上文 TrainConfig 表与「CQGLW_TAA 两阶段分配器」小节。




```cpp
class TaskAlignedAssigner : public AssignerBase {
public:
    TaskAlignedAssigner(int topk = 13, float alpha = 0.5f, float beta = 6.0f);

    mylib::result<AssignerResult> assign(
        const std::vector<std::pair<float, float>>& anchor_centers,
        const std::vector<std::array<float, 4>>& pred_boxes,
        const std::vector<std::vector<float>>& pred_scores,
        const std::vector<Target>& gt_targets) const override;

    void configure(const std::map<std::string, std::any>& params) override;

    // 从 [N, 5] Tensor 解析 Target 列表
    static std::vector<Target> parse_tensor_targets(const Tensor& target_tensor);
};
```

## 扩展的注册表

### AssignerRegistry（`registry/assigner_registry.h`）

目标分配器注册表，基于 `TypeRegistry` 实现插件化注册和创建：

```cpp
// 注册分配器
registry::AssignerRegistry::register_assigner("task_aligned",
    []() { return std::make_unique<training::TaskAlignedAssigner>(); });

// 创建分配器
auto assigner = registry::AssignerRegistry::create("task_aligned").value();
```

### OptimizerRegistry（`registry/optimizer_registry.h`）

优化器注册表，支持按类型名创建优化器实例（接收 `OptimizerConfig` 参数）：

```cpp
// 注册优化器
registry::OptimizerRegistry::register_optimizer("adamw", [](const training::OptimizerConfig& cfg) {
    return std::make_unique<training::Optimizer>(training::OptimizerKind::AdamW, cfg);
});

// 创建优化器
auto opt = registry::OptimizerRegistry::create("adamw", config).value();
```

## 扩展的数据加载

### DetectDataset（`data/detect_dataset.h`）

检测图像数据集，读取 COCO 格式 instances.json（元数据）构建检测数据集。

- **懒加载**：构造时只解析标注元数据，`get(index)` 时才解码对应 jpg
- **图像解码**：使用 stb_image / OpenCV，缩放到目标尺寸后归一化，输出 `[C,H,W]` Tensor
- **target 格式**：`[N, 5]`（每行 `[class_id, l, t, r, b]`，画布系归一化 0~1，相对 letterbox 后输入画布；宽 = r-l，高 = b-t，中心 = ((l+r)/2, (t+b)/2)）
- **便捷工厂**：`DetectDataset::create(ndjson_path)` 经 `ndjson_converter` 自动准备数据
- **按 split 加载**：`DetectDataset::load_coco(coco_path, images_dir, split_filter)` 按 split 过滤加载
- **split 统计**：`count_splits(coco_path)` 静态方法统计各 split 图像数；`split_counts()` 实例方法统计已加载数据
- **类别数推断**：`num_classes()` 返回 unique class_id 数量（用于 `num_classes: "auto"` 配置）
- **可视化支持**：`supports_visualization()` 返回 true（`Dataset` 基类默认 false）
- **图像路径自动推导**：`DatasetRegistry` 的 ndjson 工厂在 `images_dir` 为空时，从 COCO 路径自动推导 `images` 目录

### BatchVisualizer（`data/batch_visualizer.h`）

训练批可视化辅助，对齐旧分支 `image_save_router::draw_batch_preview` 接口。

- `to_batch_inputs(inputs)` / `to_batch_targets(targets)`：从 Tensor 转换为 CHW float 格式
- `draw_batch_preview(batch_inputs, batch_targets, img_size, canvas_size)`：GT 框（绿）动态网格拼图
- `draw_inference_preview(batch_inputs, batch_targets, batch_detections, img_size, canvas_size)`：GT 框（绿）+ 预测框（红）动态网格拼图
- 内部共享 `compose_grid` 动态拼图逻辑 + `chw_to_bgr` 格式转换
- 仅在 `USE_OPENCV` 宏定义时生效，否则返回空 Mat

### NdjsonConverter（`data/ndjson_converter.h`）

NDJSON 数据集到 COCO 格式的资源准备器。

- 解析 Ultralytics 风格的 NDJSON 数据集
- YOLO 归一化边界框 → COCO 像素坐标
- 下载图像到本地 + 生成标准 COCO 格式 instances.json
- 智能缓存：优先加载已转换数据集（缓存命中直接返回）

## InferenceEngine 扩展

`InferenceEngine` 已扩展支持 DAG 模式，可配合 `DAGTrainer` 使用：

```cpp
// 1. 训练
training::DAGTrainer trainer;
trainer.build(net_cfg).value();
auto result = trainer.run(dataset, train_cfg).value();

// 2. 推理（复用训练后的网络配置）
inference::InferenceEngine engine(net_cfg);
auto out = engine.forward(input).value();
auto post = engine.postprocess(out).value();  // softmax + top-k
```

## 检测解码器（PostProcessor）

### 接口

```cpp
class PostProcessor {
public:
    virtual mylib::result<InferenceResult> decode(
        const std::vector<Tensor>& raw,
        const PostProcessConfig& config) const = 0;
};
```

### InferenceResult（per-sample 分组）

```cpp
struct InferenceResult {
    std::vector<Tensor>                    outputs;     // 原始网络输出
    std::vector<std::vector<Detection>>    detections;  // 按样本分组：detections[i] = 第 i 张图的检测结果
    float  elapsed_ms = 0.0f;
    bool   ok = false;
    std::string error;
};
```

### 内建解码器

| 解码器类型 | 注册名 | 说明 |
|-----------|--------|------|
| NoneDecoder | `"none"` | 直接返回原始输出，不做解码 |
| ClassifySoftmaxTopkDecoder | `"classify_softmax_topk"` | softmax + top-k 分类 |
| DetectDflNmsDecoder | `"yolov8_decode"` / `"detect_dfl_nms"` | DFL decode + softmax 分类 + **逐样本 NMS** |

### fill_detect_config

从网络配置 + 运行时特征图自动填充检测解码器所需的元数据：

```cpp
inference::PostProcessConfig pcfg;
pcfg.decoder = "yolov8_decode";
pcfg.conf_threshold = 0.25f;
inference::fill_detect_config(pcfg, net_config, operators, names, get_tensor, inputs);
```

### DAGTrainer 推理可视化

DAGTrainer 内置 `inference_mode_` 开关，复用 `forward_once` 进行推理：

```cpp
training::TrainConfig cfg;
cfg.val_interval = 5;      // 每 5 epoch 验证一次
cfg.val_samples = 4;        // 随机抽 4 张 val 图
cfg.val_conf = 0.25f;
cfg.test_on_finish = true;  // 训练后跑 test
cfg.vis_dir = "";            // 默认 <dataset_root>/vis/

auto result = trainer.run(dataset, cfg);
// 自动在 val_interval 时生成 val_epoch_5_val.png
// 训练结束后生成 test_final_test.png
```

**val/test loss 评估（2026-08-31 去特化）**：val/test 段除了推理可视化外，还做 **no_grad 纯推理 loss 评估**：

- **统一划分接口**：`Dataset` 基类新增虚方法 `indices_by_split(split)`（默认返回空，无划分概念的数据集安全跳过），`DetectDataset` override 按 split 过滤返回图像索引；训练器只调用该基类接口取索引（空则回退 `"train"`），**不再 `dynamic_cast` 特化数据集类型**
- **纯推理评估**：私有 `forward_impl_`（no_grad 按 DAG 拓扑一次前向）+ `evaluate_loss`（no_grad 遍历索引逐样本前向 + `loss_fn_->compute` 累加平均，**不 backward、不更新参数**）
- **结果字段**：`TrainResult.val_losses`（每 val 间隔平均损失，与 `val_epochs` 对应，epoch 1-based）、`TrainResult.test_loss`（训练结束 test 集平均损失，未评估为 0）
- **可视化职责分离**：`run_inference_vis_` 保留在 `DetectDataset` 分支（绑死 image 数据集），与 loss 评估的去特化互不干扰

---

## 配置驱动的模块化保存系统（2026-09-13）

### 概述

新增配置驱动的模块化保存系统，支持多格式模型导出、增强可视化、训练指标收集。所有功能通过 `TrainConfig` 中的嵌套结构体配置，遵循"配置驱动"设计原则。

### 新增组件

| 组件 | 头文件 | 说明 |
|------|--------|------|
| `TrainingMetricsCollector` | `training/training_metrics_collector.h` | 训练指标收集器 |
| `TrainingVisualizer` | `training/training_visualizer.h` | 可视化生成器（YOLOv8 官方风格） |
| `ConfusionMatrixCalculator` | `training/confusion_matrix_calculator.h` | 混淆矩阵/PR/F1 曲线计算 |
| `ModelExporter` | `training/model_exporter.h` | 多格式模型导出器 |

### TrainConfig 扩展

```cpp
struct TrainConfig {
    // ... 现有字段 ...

    // 模型导出配置
    struct ExportConfig {
        bool enabled = false;                    // 是否启用多格式导出
        std::vector<std::string> formats;        // 导出格式列表，如 {"onnx", "json", "yaml"}
        bool export_best = true;                 // 是否导出 best 模型
        bool export_last = true;                 // 是否导出 last 检查点
        bool export_on_finish = true;            // 训练结束后是否导出
    } export_cfg;

    // 可视化增强配置
    struct VisualizationConfig {
        bool enabled = false;                    // 总开关
        std::string output_dir;                  // 输出目录

        // 曲线图
        struct CurveConfig {
            bool enabled = true;
            bool smooth = true;                  // 高斯平滑
            int smooth_window = 5;
            bool save_csv = true;                // 保存 CSV 数据
        } loss_curve;
        CurveConfig accuracy_curve;
        CurveConfig lr_curve;

        // 混淆矩阵
        struct ConfusionMatrixConfig {
            bool enabled = false;
            bool normalized = true;
            float iou_threshold = 0.5f;
        } confusion_matrix;

        // PR/F1 曲线
        struct PrCurveConfig { bool enabled = false; int num_thresholds = 101; } pr_curve;
        struct F1CurveConfig { bool enabled = false; int num_thresholds = 101; } f1_curve;

        // 批可视化
        struct BatchVisConfig {
            bool enabled = false;
            int every_n_epochs = 1;
            int max_samples = 4;
        } batch_vis;

        // 验证/测试可视化
        struct InferenceVisConfig {
            bool enabled = false;
            int interval = 0;
            int max_samples = 4;
            float conf_threshold = 0.25f;
            bool save_predictions = true;
            bool save_comparison = false;
        } val_vis;
        InferenceVisConfig test_vis;

        // 模型可解释性（预留）
        struct ExplainabilityConfig {
            bool enabled = false;
            bool grad_cam = false;
            bool attention_map = false;
            bool feature_map = false;
            std::vector<std::string> target_layers;
        } explainability;
    } vis_cfg;

    // 训练报告配置
    struct ReportConfig {
        bool enabled = false;
        bool save_json = true;
        bool save_markdown = false;
        bool include_config = true;
        bool include_metrics = true;
        bool include_timing = true;
    } report_cfg;
};
```

### 模型保存语义（两次保存，2026-10-07）

`DAGTrainer` 的模型导出固定为**两次保存**，命名与 `src/ai_network/api/full_trainer.cpp` 既有约定一致（训练循环内每 epoch 的无条件导出已删除，消除「保存次数随轮次重复」）：

| 导出点 | 文件名 | 说明 |
|--------|--------|------|
| 训练中（按 metric 创新低覆盖） | `{model_name}_best.{ext}` | 最优模型。基准 metric = 该轮 `val_loss`（有验证结果时），否则回退训练 `avg_loss`（`val_interval=0` 或 val 评估失败/集为空时）；metric 创新低即用当前权重覆盖导出（不持有权重副本） |
| 训练结束 | `{model_name}_final.{ext}` | 最后模型，训练结束时导出一次（原 `export_on_finish` 导出点） |

- **门控**：best 覆盖导出受 `cfg.export_cfg.enabled` 门控。
- **失败不中断**：best 导出失败仅 `print(MES::_err)` 告警，训练继续——中断会使已完成 epoch 作废，且后续更低 metric 轮次仍可覆盖出正确 best。

**与 demo 的模型名约定（`examples/yolov8_demo/train_yolov8.cpp`，2026-10-07 解耦）**：`model_name` 是独立的输出名称——决定 `res/models/<model_name>/` 目录与上表导出文件名；网络预设（`MODEL_PRESETS`）只决定网络结构，二者互不覆盖。demo 内预设解析优先级：显式选择（`TrainAppConfig::selected_preset_name`）> 按 model_name 匹配（旧行为兼容）> 默认预设回退，所有回退不改写 model_name。

### TrainResult 扩展

```cpp
struct TrainResult {
    // ... 现有字段 ...

    // 扩展指标
    std::vector<float> train_accuracies;
    std::vector<float> val_accuracies;
    std::vector<float> learning_rates;

    // 混淆矩阵数据
    struct ConfusionMatrix {
        std::vector<std::vector<int>> matrix;
        std::vector<std::string> class_names;
        int true_positives = 0;
        int false_positives = 0;
        int false_negatives = 0;
        int true_negatives = 0;
    } confusion_matrix;

    // PR 曲线数据
    struct PrCurveData {
        std::vector<float> precision;
        std::vector<float> recall;
        std::vector<float> thresholds;
        float average_precision = 0.0f;
    } pr_curve;

    // F1 曲线数据
    struct F1CurveData {
        std::vector<float> f1_scores;
        std::vector<float> thresholds;
        float best_f1 = 0.0f;
        float best_threshold = 0.0f;
    } f1_curve;

    // 耗时统计
    struct TimingStats {
        float total_seconds = 0.0f;
        float avg_epoch_seconds = 0.0f;
        float avg_batch_seconds = 0.0f;
        std::vector<float> epoch_times;
    } timing;

    std::vector<std::string> exported_files;    // 导出的文件路径列表
};
```

### 使用示例

```cpp
#include "AI/neural_network/training/dag_trainer.h"

// 配置导出和可视化
training::TrainConfig cfg;
cfg.epochs = 100;
cfg.batch_size = 16;

// 启用多格式导出
cfg.export_cfg.enabled = true;
cfg.export_cfg.formats = {"onnx", "json", "yaml"};

// 启用所有可视化
cfg.vis_cfg.enabled = true;
cfg.vis_cfg.loss_curve.enabled = true;
cfg.vis_cfg.confusion_matrix.enabled = true;
cfg.vis_cfg.pr_curve.enabled = true;
cfg.vis_cfg.f1_curve.enabled = true;

// 训练
training::DAGTrainer trainer;
trainer.build(net_config, dataset);
auto result = trainer.run(dataset, cfg);

// 访问结果
if (result.ok()) {
    const auto& tr = result.value();
    std::cout << "Final loss: " << tr.final_loss << std::endl;
    std::cout << "Total time: " << tr.timing.total_seconds << "s" << std::endl;
    std::cout << "AP: " << tr.pr_curve.average_precision << std::endl;
    std::cout << "Best F1: " << tr.f1_curve.best_f1 << std::endl;
    for (const auto& f : tr.exported_files) {
        std::cout << "Exported: " << f << std::endl;
    }
}
```

### 输出目录结构

```
res/models/{model_name}/
├── {model_name}_best.onnx           # 最优模型（val_loss/训练 avg_loss 创新低时覆盖导出）
├── {model_name}_final.onnx          # 最后模型（训练结束导出一次）
├── visualization/
│   ├── loss_curve.png/csv           # 损失曲线
│   ├── accuracy_curve.png/csv       # 准确率曲线
│   ├── lr_curve.png/csv             # 学习率曲线
│   ├── confusion_matrix.png         # 混淆矩阵热力图
│   ├── pr_curve.png/csv             # PR 曲线
│   ├── f1_curve.png/csv             # F1 曲线
│   └── batch_previews/              # 训练批预览
├── validation/
│   └── epoch_N/                     # 验证可视化
├── test/                            # 测试可视化
├── checkpoints/                     # 检查点（如果 save_every > 0）
└── training_report.json             # 训练报告
```

### 可视化风格

采用 YOLOv8 官方风格：
- 白色背景 + 网格线
- 高斯平滑曲线
- 抗锯齿渲染（LINE_AA）
- 图例标注
- 坐标轴标签
- 混淆矩阵热力图（白色→蓝色渐变）