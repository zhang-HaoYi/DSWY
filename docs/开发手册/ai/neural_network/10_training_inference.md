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
| ONNX | `save_onnx`，轻量自包含协议（`MYONNX` 魔数 + 版本 + json 结构 + 扁平权重），本轮未经完整标准 ONNX 图结构 |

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
| `assigner` | string | "task_aligned" | 目标分配器类型 |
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

YOLOv8 联合损失函数，组合 CIoU + BCE + DFL 三个子损失，通过权重系数加权求和（对齐 ultralytics v8.3.0 `v8DetectionLoss`）：

```
Loss = box_weight × (soft·CIoU)/tss + cls_weight × BCE(正类 t=1×soft)/tss + dfl_weight × (soft·DFL)/tss
tss  = max(Σ target_scores, 1)   // 官方 target_scores_sum
```

| 子损失 | 默认权重 | 说明 |
|--------|----------|------|
| CIoU | 7.5 | 仅正样本，乘 TAA soft；÷ tss |
| BCE | 0.5 | 正样本**正类目标=1.0**（TAA soft 作权重）；其余类与负样本 target=0；÷ tss |
| DFL | 1.5 | 仅正样本，乘 soft；**4 边 CE 先 mean 再计入**（对齐官方 `DFLoss.mean(-1)`）；目标 clamp 到 `[0, reg_max-1-0.01]` **仍参与 CE**；÷ tss |

**与官方对齐要点**：

- **cls 标签**：正类目标 **1.0**（硬标签），TAA soft **仅乘在正类 BCE 上**；其余类与负样本为 0。  
  （曾用官方 soft 作目标：conf 被钉在 soft≈CIoU，短训难超过 `val_conf` → 验证无框；现改回硬标签。box/DFL 仍 ×soft÷tss。）
- **分母**：`target_scores_sum = max(Σ soft, 1)`，不再除全 anchor 数 `na`。
- **box/DFL 权重**：乘 soft，分母同 tss（非 `÷ num_pos`）。
- **DFL 越界**：官方 `clamp` 后仍算 CE；**已取消**「clamp 跳过 DFL + CIoU 线性旁路」的本地旁路（与官方 autograd 一致经 `dfl_backward`）。
- **CIoU 反向**：`α` 对应官方 `no_grad`——梯度只有 `α·dv`，无 `v·dα`。

**分类损失与负样本（`cls_loss_on_negatives`，默认 `true`）**：

- **对齐官方**：分类 BCE 在**全部 anchor** 上计算（负样本 target=0 参与）；box/DFL 才限定在正样本。
- **归一化**：`true` 时分母 tss；`false`（非官方模式）时分母为循环前预统计的 `num_pos`。
- **关掉负样本的后果（已实测）**：冗余 anchor 分类分永不被压低 → 推理「雷霆大框」。计划台账见 `docs/compose/plans/2026-09-21-yolov8-cls-loss-bias-init-fix.md`。
- **配置读取**：`setup()` 经 `params["cls_loss_on_negatives"]`（bool 或 int）覆盖默认。

**分类头 bias 初始化（plan1 P2，保留）**：DetectHead 创建 cls_head 时注入 `bias_init_value = -log((1-0.01)/0.01) ≈ -4.595`（prior_prob=0.01）。

**分配器配置（配置驱动）**：`setup()` 默认 `TaskAlignedAssigner(topk=10, alpha=0.5, beta=6)`（`v8DetectionLoss` 检测默认）；`params` 可覆盖 `assigner_type` / `topk` / `alpha` / `beta` / `eps`。不改通用 `DAGTrainer`，仅经 loss 参数注入。

**关键接口**：

```cpp
class Yolov8Loss : public LossBase {
public:
    // 从参数 map 读取 box_weight, cls_weight, dfl_weight, cls_loss_on_negatives,
    // num_classes, reg_max, scale_sizes, block_order, assigner_type, topk, alpha, beta, eps
    mylib::result<void> setup(const std::map<std::string, std::any>& params);

    // 计算联合损失
    mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;

    // 计算梯度（tss 预统计，与前向/显示同源）
    mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;

    // 格式化损失详情（含子损失信息）
    std::string format_loss() const override;
};
```

## 目标分配器

### AssignerBase（`training/assigner.h`）

检测训练中 GT→预测框 的正负样本分配抽象接口。为每个预测锚点分配目标类别、GT 框和分数。

**核心数据结构**：

```cpp
// GT 目标框（ltrb，画布系归一化 0~1，相对 letterbox 后输入画布）
// 宽 = r-l，高 = b-t，中心 = ((l+r)/2, (t+b)/2)
struct Target {
    int class_id = -1;
    float l = 0, t = 0, r = 0, b = 0;   // 左/上/右/下
};

// 分配结果
struct AssignerResult {
    std::vector<int> target_classes;   // 每个锚点分配到的类别（-1 = 负样本）
    std::vector<Target> target_boxes;  // 每个锚点分配到的 GT 框
    std::vector<float> target_scores;  // soft 标签 [0,1]（0.0f = 负样本）
};
```

### TaskAlignedAssigner（`training/task_aligned_assigner.h`）

对齐 ultralytics `utils/tal.py` 的 Task-Aligned Assigner。

**分配策略**：
1. 对齐度 `align = sigmoid(score)^α × CIoU^β`（官方 `iou_calculation` 用 CIoU 并 clamp≥0）
2. 每 GT 独立 topk；多 GT 争用同一 anchor 时按**最高 overlap**保留（`select_highest_overlaps`）
3. soft = `align × pos_overlaps / (pos_align_metrics + eps)`（官方归一化，非 `/max_align`）

**参数**：

| 参数 | 类默认 | Yolov8Loss 注入 | 说明 |
|------|--------|-----------------|------|
| `topk` | 13（官方类默认） | **10**（v8 检测） | 每 GT top-k |
| `alpha` | 0.5 | 0.5 | 分类分数指数 |
| `beta` | 6.0 | 6.0 | CIoU 指数 |

```cpp
class TaskAlignedAssigner : public AssignerBase {
public:
    TaskAlignedAssigner(int topk = 13, float alpha = 0.5f, float beta = 6.0f);

    AssignerResult assign(
        const std::vector<Tensor>& pred_boxes,
        const std::vector<Tensor>& pred_scores,
        const std::vector<Target>& gt_targets) const override;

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
├── yolov8n.onnx                     # 导出的模型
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