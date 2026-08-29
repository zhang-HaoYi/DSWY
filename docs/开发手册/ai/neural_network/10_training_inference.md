# 训练与推理框架

## 概述

在核心接口（算子 / 张量 / 注册表 / 运行时）之上，`neural_network` 补齐了从数据到训练到部署的完整闭环，包括：`Optimizer`（优化器）、`LRScheduler`（学习率调度）、`Trainer`（训练器）、`DataLoader`（数据加载）、`NdjsonDataset`（数据集合集）、`InferenceEngine`（推理引擎）、`CheckpointIO`（检查点导入导出）。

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
- 关键接口：`add_parameters(params)`（注册训练参数）、`step()`（裁剪 → 衰减 → 更新，**不清零梯度**）、`zero_grad()`、`set_learning_rate()`。

### LRScheduler（`training/lr_scheduler.h`）

`LRSchedulerKind{ None, Step, Cosine, Exponential }`：`step(opt, epoch)` 依当前 epoch 计算学习率并写入 Optimizer，`current_lr()` 返回最近值。

### DataLoader / Dataset（`data/dataset.h`）

- `Sample{ input, target }`、`Batch{ inputs, targets }` 基础数据结构。
- `Dataset`（`size()` / `get(index)`）抽象 + `Augmentor`（可选增强接口）。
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