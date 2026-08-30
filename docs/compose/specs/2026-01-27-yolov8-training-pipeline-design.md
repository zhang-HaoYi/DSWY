# YOLOv8 训练流水线设计

## [S1] 问题

算子层和 DAG 调度器已完备，但缺少将配置驱动网络接入训练/推理的胶水层。具体缺失：

1. **配置 connections 未被使用**：ConfigParser 解析了 `connections` 但 NetworkBuilder 未用它构建 DAG
2. **Trainer 是线性链**：不支持 skip connection 的 DAG 拓扑
3. **缺少联合损失函数**：YOLOv8 需要 CIoU+BCE+DFL 加权联合，当前只有单一损失
4. **缺少目标分配器**：训练时需要 TaskAlignedAssigner 将 GT 框分配到各尺度 anchor
5. **InferenceEngine 不支持 DAG**：线性链无法处理多输入算子
6. **缺少训练日志**：无法观测每轮损失、学习率等训练健康指标

## [S2] 设计目标

1. **配置驱动**：网络拓扑、损失、分配器、训练参数全部由 JSON 配置定义
2. **DAG 执行**：Trainer 和 InferenceEngine 复用 RuntimeScheduler，支持任意 DAG 拓扑
3. **通用性**：AssignerBase / LossBase 的扩展模式适用于任何检测/分割网络
4. **可观测性**：每轮输出格式化训练日志，损失函数返回可解析的子项字符串

## [S3] 配置格式扩展

### [S3.1] Connections 表达 DAG 拓扑

现有 `Connection { from, to }` 已定义，扩展为支持多输入标注：

```json
{
  "connections": [
    {"from": "stem_silu", "to": "stage2"},
    {"from": "stage2", "to": "stage3"},
    {"from": "stage3", "to": "stage4"},
    {"from": "stage4", "to": "stage5"},
    {"from": "stage5", "to": "sppf"},
    {"from": "sppf", "to": "upsample1"},
    {"from": "upsample1", "to": "neck_concat1"},
    {"from": "stage4", "to": "neck_concat1"},
    {"from": "neck_concat1", "to": "neck_c2f1"},
    {"from": "neck_c2f1", "to": "upsample2"},
    {"from": "upsample2", "to": "neck_concat2"},
    {"from": "stage3", "to": "neck_concat2"},
    {"from": "neck_concat2", "to": "neck_c2f2"},
    {"from": "neck_c2f2", "to": "detect"},
    {"from": "neck_c2f1", "to": "detect"},
    {"from": "stage5", "to": "detect"}
  ]
}
```

**路由规则**：当一个算子有多个 `from` 指向它时，DAG 构建器自动识别为多输入算子，按 `from` 出现顺序排列输入。

### [S3.2] 损失函数配置

```json
{
  "loss": {
    "type": "yolov8",
    "params": {
      "balance": [4.0, 1.0, 0.4],
      "box_weight": 7.5,
      "cls_weight": 0.5,
      "dfl_weight": 1.5
    }
  }
}
```

### [S3.3] 分配器配置

分配器类型在 TrainConfig 中配置，不在 JSON 里：

```cpp
TrainConfig cfg;
cfg.assigner = "task_aligned";
cfg.assigner_params["topk"] = 10;
cfg.assigner_params["alpha"] = 0.5;
cfg.assigner_params["beta"] = 6.0;
```

### [S3.4] 训练配置结构体（脱离 JSON，代码传入）

训练参数不放在 JSON 配置中，而是作为 C++ 结构体独立传入 Trainer/InferenceEngine。这样同一个网络配置可以搭配不同的训练策略，无需为每个网络重复定义训练字段。

```cpp
struct NMSConfig {
    float conf_threshold = 0.25f;
    float iou_threshold = 0.45f;
    int max_detections = 300;
};

struct TrainConfig {
    // 训练循环
    int epochs = 100;
    size_t batch_size = 16;
    int log_every = 10;           // 每 N batch 输出日志
    int save_every = 0;           // 每 N epoch 保存检查点（0 关闭）
    std::string checkpoint_dir;
    unsigned seed = 42;

    // 优化器
    std::string optimizer = "sgd";
    float learning_rate = 0.01f;
    float momentum = 0.937f;
    float weight_decay = 0.0005f;
    float max_grad_norm = 10.0f;

    // 学习率调度
    std::string lr_scheduler = "cosine";
    int warmup_epochs = 3;
    float warmup_lr = 0.001f;
    float final_lr = 0.0001f;

    // 目标分配
    std::string assigner = "task_aligned";
    std::map<std::string, std::any> assigner_params;

    // 推理/后处理
    NMSConfig nms;
};
```

使用方式：

```cpp
// 网络配置从 JSON 加载（定义网络结构 + 损失）
auto net_config = ConfigParser::parse_network("yolov8n.json");

// 训练配置由代码构造（定义训练策略）
TrainConfig train_cfg;
train_cfg.epochs = 100;
train_cfg.batch_size = 16;
train_cfg.optimizer = "sgd";
train_cfg.learning_rate = 0.01f;
train_cfg.log_every = 10;
train_cfg.nms.conf_threshold = 0.25f;

// 传入 DAGTrainer
DAGTrainer trainer;
trainer.build(net_config.value());
auto result = trainer.run(dataset, train_cfg);
```

### [S3.5] JSON 配置精简（仅网络 + 损失）

JSON 中不再包含 `training` 字段：

```json
{
  "name": "yolov8n",
  "version": "1.0",
  "operators": [...],
  "connections": [...],
  "loss": {
    "type": "yolov8",
    "params": {"balance": [4.0, 1.0, 0.4], "box_weight": 7.5, "cls_weight": 0.5, "dfl_weight": 1.5}
  }
}
```

### [S3.6] 完整 YOLOv8n 配置示例

```json
{
  "name": "yolov8n",
  "version": "1.0",
  "operators": [
    {"type": "conv2d", "name": "stem_conv", "params": {"in_channels": 3, "out_channels": 16, "kernel_size": 3, "stride": 2, "padding": 1}},
    {"type": "batch_norm", "name": "stem_bn", "params": {"num_features": 16}},
    {"type": "silu", "name": "stem_silu"},

    {"type": "c2f", "name": "stage2", "params": {"in_channels": 16, "out_channels": 16, "n": 1, "shortcut": true}},
    {"type": "c2f", "name": "stage3", "params": {"in_channels": 16, "out_channels": 32, "n": 1, "shortcut": true}},
    {"type": "c2f", "name": "stage4", "params": {"in_channels": 32, "out_channels": 64, "n": 1, "shortcut": true}},
    {"type": "c2f", "name": "stage5", "params": {"in_channels": 64, "out_channels": 128, "n": 1, "shortcut": true}},

    {"type": "sppf", "name": "sppf", "params": {"in_channels": 128, "out_channels": 64, "kernel_size": 5}},

    {"type": "upsample", "name": "upsample1", "params": {"scale_factor": 2, "mode": "nearest"}},
    {"type": "concat", "name": "neck_concat1", "params": {"dim": 1}},
    {"type": "c2f", "name": "neck_c2f1", "params": {"in_channels": 128, "out_channels": 64, "n": 1, "shortcut": false}},

    {"type": "upsample", "name": "upsample2", "params": {"scale_factor": 2, "mode": "nearest"}},
    {"type": "concat", "name": "neck_concat2", "params": {"dim": 1}},
    {"type": "c2f", "name": "neck_c2f2", "params": {"in_channels": 96, "out_channels": 32, "n": 1, "shortcut": false}},

    {"type": "detect_head", "name": "detect", "params": {"in_channels_list": [32, 64, 128], "num_classes": 80, "reg_max": 16}}
  ],
  "connections": [
    {"from": "stem_silu", "to": "stage2"},
    {"from": "stage2", "to": "stage3"},
    {"from": "stage3", "to": "stage4"},
    {"from": "stage4", "to": "stage5"},
    {"from": "stage5", "to": "sppf"},
    {"from": "sppf", "to": "upsample1"},
    {"from": "upsample1", "to": "neck_concat1"},
    {"from": "stage4", "to": "neck_concat1"},
    {"from": "neck_concat1", "to": "neck_c2f1"},
    {"from": "neck_c2f1", "to": "upsample2"},
    {"from": "upsample2", "to": "neck_concat2"},
    {"from": "stage3", "to": "neck_concat2"},
    {"from": "neck_concat2", "to": "neck_c2f2"},
    {"from": "neck_c2f2", "to": "detect"},
    {"from": "neck_c2f1", "to": "detect"},
    {"from": "stage5", "to": "detect"}
  ],
  "loss": {
    "type": "yolov8",
    "params": {"balance": [4.0, 1.0, 0.4], "box_weight": 7.5, "cls_weight": 0.5, "dfl_weight": 1.5}
  }
}
```

## [S4] 损失函数日志接口

### [S4.1] LossBase 新增方法

```cpp
class LossBase {
public:
    // ... 现有方法 ...

    // 获取本轮损失值的格式化字符串
    // 联合损失: "loss 0.000 (box= 0.000  cls= 0.000  dfl= 0.000)"
    // 单一损失: "loss 0.000 (mse)"
    virtual std::string format_loss() const = 0;
};
```

### [S4.2] 单一损失实现

MSE / CrossEntropy / BinaryCrossEntropy / Focal / Huber 等单一损失：

```cpp
std::string MseLoss::format_loss() const {
    return "loss " + std::to_string(last_value_) + " (mse)";
}
```

需要 LossBase 新增 `last_value_` 成员，`compute()` 时自动记录。

### [S4.3] Yolov8Loss 实现

```cpp
std::string Yolov8Loss::format_loss() const {
    return "loss " + std::to_string(total_) +
           " (box= " + std::to_string(box_loss_) +
           "  cls= " + std::to_string(cls_loss_) +
           "  dfl= " + std::to_string(dfl_loss_) + ")";
}
```

### [S4.4] 训练日志格式

每 N batch 输出（由 `training.log_every` 控制）：

```
Epoch 0/100 | batch 10/100 | loss 12.345 (box= 8.200  cls= 3.100  dfl= 1.045) | lr= 0.010000 | 2.3s
Epoch 0/100 | batch 20/100 | loss 10.234 (box= 6.500  cls= 2.800  dfl= 0.934) | lr= 0.009980 | 4.5s
```

每 epoch 结束输出汇总：

```
Epoch 0/100 avg_loss= 11.234 (box= 7.200  cls= 2.900  dfl= 1.134) | lr= 0.010000 | 23.1s
```

由 DAGTrainer 在训练循环中调用 `loss_fn->format_loss()` 并拼接输出。

## [S5] DAG 构建器

### [S5.1] 核心思路

从 `NetworkConfig` 的 `operators` + `connections` 构建 DAG 图：

1. 为每个算子创建一个 DAGNode
2. 解析 connections，建立节点间的依赖关系
3. 多输入算子（如 Concat、DetectHead）的 DAGNode 接收多个上游输出作为输入
4. 张量路由表：`map<string, Tensor>` 缓存各算子的输出，供下游读取

### [S5.2] 张量路由表

```cpp
class TensorRouter {
    std::map<std::string, Tensor> tensors_;  // 算子名 → 输出张量

    void store(const std::string& name, const Tensor& t);
    const Tensor& get(const std::string& name) const;
    std::vector<Tensor> get_multi(const std::vector<std::string>& names) const;
    void clear();  // 每轮前向清空
};
```

### [S5.3] DAG 构建流程

```
ConfigParser → NetworkConfig
    ↓
DAGBuilder::build(config)
    ↓
1. 创建 TensorRouter
2. 为每个算子创建 DAGNode:
   - prepare_fn: 从 router 获取输入 → op->forward() → 存入 router
   - subtask_fn: batch 切片并行（旧框架模式）
3. 根据 connections 设置 DAGNode 的 dependencies
4. 返回构建好的 RuntimeScheduler
```

### [S5.4] 节点回调示例（C2f）

```cpp
// stage2 的 DAGNode 回调
prepare_fn = [&](int node_idx) {
    const Tensor& input = router.get("stem_silu");  // 从路由表取输入
    auto result = c2f_op->forward(input);             // 执行算子
    router.store("stage2", result.value());           // 存入路由表
};
```

### [S5.5] 多输入节点回调（Concat）

```cpp
// neck_concat1 的 DAGNode 回调
prepare_fn = [&](int node_idx) {
    std::vector<Tensor> inputs;
    inputs.push_back(router.get("upsample1"));   // 来自 upsample
    inputs.push_back/router.get("stage4"));      // skip connection
    auto result = concat_op->forward_multi(inputs);
    router.store("neck_concat1", result.value());
};
```

## [S6] 目标分配器

### [S6.1] 基类

```cpp
namespace AI::neural_network::training {

struct Target {
    int class_id;
    float xc, yc, w, h;  // 归一化中心 xywh
};

struct AssignerResult {
    std::vector<int> target_classes;       // 每个 anchor 的目标类别（-1 = 负样本）
    std::vector<Target> target_boxes;      // 每个 anchor 的目标框
    std::vector<float> target_scores;      // 每个 anchor 的目标分数
};

class AssignerBase {
public:
    virtual ~AssignerBase() = default;
    virtual AssignerResult assign(
        const std::vector<Tensor>& pred_boxes,    // 各尺度预测框
        const std::vector<Tensor>& pred_scores,   // 各尺度预测分数
        const std::vector<Target>& gt_targets      // GT 标注
    ) const = 0;
    virtual std::string type() const = 0;
};

using AssignerFactory = std::function<std::unique_ptr<AssignerBase>()>;

}
```

### [S6.2] TaskAlignedAssigner

- 类型字符串：`"task_aligned"`
- 参数：`topk`(int, 默认10), `alpha`(float, 默认0.5), `beta`(float, 默认6.0)
- 分配策略：按 `score^alpha * IoU^beta` 的排序选取 topk 个正样本

### [S6.3] 注册表

```cpp
class AssignerRegistry {
public:
    static mylib::result<void> register_assigner(const std::string& type, AssignerFactory factory);
    static mylib::result<std::shared_ptr<AssignerBase>> create(const std::string& type);
};
```

配置驱动：`training.assigner` 字段经 AssignerRegistry 创建。

## [S7] 训练流水线重构

### [S7.1] DAG Trainer

替代现有线性链 Trainer，复用 RuntimeScheduler：

```cpp
class DAGTrainer {
public:
    // 从网络配置构建 DAG（不含训练参数）
    mylib::result<void> build(const NetworkConfig& config);

    // 训练（训练参数由 TrainConfig 传入）
    mylib::result<TrainResult> run(const data::Dataset& dataset, const TrainConfig& cfg);

private:
    RuntimeScheduler scheduler_;
    TensorRouter router_;
    std::vector<std::shared_ptr<OperatorBase>> operators_;
    std::shared_ptr<LossBase> loss_fn_;
    // optimizer / assigner / lr_scheduler 在 run() 时按 TrainConfig 创建
};
```

### [S7.2] 前向传播（DAG 模式）

```
router_.clear()
for each operator in topological_order:
    input = router_.get_multi(operator的输入依赖)
    output = operator->forward(input)
    router_.store(operator.name, output)
```

### [S7.3] 反向传播（DAG 模式）

```
loss_grad = loss_fn->gradient(predictions, targets)
for each operator in reverse_topological_order:
    grad = router_.get_grad(operator.name)
    input_grad = operator->backward(grad)
    router_.store_grad(operator的输入依赖, input_grad)
```

### [S7.4] Batch 处理（借鉴旧框架）

DAG 节点的 `subtask_fn(subtask_id, total_subtasks)` 做 batch 切片：

```cpp
// 每个算子的 DAG 节点
prepare_fn = [&](int node_idx) {
    // inter-op: 准备输入（从 router 取）
    cached_input = router.get_multi(deps);
};

subtask_fn = [&](int subtask_id, int total) {
    // intra-op: 处理 batch 的一个切片
    int batch_per_slice = (batch_size + total - 1) / total;
    int start = subtask_id * batch_per_slice;
    int end = min(start + batch_per_slice, batch_size);
    for (int i = start; i < end; ++i) {
        output_slice = op->forward(input[i]);  // 逐样本
    }
};
```

### [S7.5] 训练日志输出

每 epoch 结束：

```
Epoch 0/100 | batch 10/10 | loss 12.345 (box= 8.200  cls= 3.100  dfl= 1.045) | lr= 0.010000
```

每 N epoch 保存检查点（配置 `save_every`）。

## [S8] InferenceEngine DAG 模式

### [S8.1] 扩展现有 InferenceEngine

在现有 `InferenceEngine` 中添加 DAG 模式：

```cpp
class InferenceEngine {
public:
    // 现有线性链构造（保持兼容）
    explicit InferenceEngine(const std::vector<OperatorConfig>& ops);

    // 新增：从完整配置构建 DAG 推理引擎
    mylib::result<void> build_dag(const NetworkConfig& config);

    // 新增：DAG 前向（支持多输入算子）
    mylib::result<std::vector<Tensor>> forward_dag(const std::vector<Tensor>& inputs);

    // 新增：检测后处理（DFL decode + NMS）
    struct Detection {
        float xc, yc, w, h;
        int class_id;
        float confidence;
    };
    mylib::result<std::vector<Detection>> detect(
        const std::vector<Tensor>& inputs,
        float conf_threshold = 0.25f,
        float iou_threshold = 0.45f);
};
```

### [S8.2] 检测后处理流水线

```
forward_dag(inputs) → 3 个尺度的 raw output
    ↓
DFL decode → bbox 坐标
    ↓
Score filtering (conf_threshold)
    ↓
NMS (iou_threshold)
    ↓
vector<Detection>
```

## [S9] 文件结构

```
include/AI/neural_network/
├── core/
│   ├── config.h              (修改: connections 解析扩展)
│   └── loss.h                (修改: 添加 format_loss(), last_value_)
├── training/
│   ├── dag_trainer.h         (新增: DAG 训练器)
│   ├── assigner.h            (新增: 分配器基类)
│   ├── task_aligned_assigner.h (新增: TAA 实现)
│   └── optimizer_registry.h  (已有)
├── registry/
│   └── assigner_registry.h   (新增: 分配器注册表)
├── runtime/
│   ├── runtime_scheduler.h   (已有)
│   └── tensor_router.h       (新增: 张量路由表)
├── loss/
│   └── yolov8_loss.h         (新增: 联合损失)
├── inference/
│   └── inference_engine.h    (修改: 添加 DAG 模式)
└── config/
    └── yolov8_presets.h      (已有)

src/AI/neural_network/
├── training/
│   ├── dag_trainer.cpp       (新增)
│   └── task_aligned_assigner.cpp (新增)
├── registry/
│   └── assigner_registry.cpp (新增)
├── runtime/
│   └── tensor_router.cpp     (新增)
├── loss/
│   └── yolov8_loss.cpp       (新增)
└── inference/
    └── inference_engine.cpp  (修改)

tests/ai/neural_network/
├── test_dag_trainer.cpp      (新增)
├── test_assigner.cpp         (新增)
├── test_yolov8_loss.cpp      (新增)
└── test_yolov8_e2e.cpp       (新增: 端到端配置驱动训练测试)
```

## [S10] 实现计划

### 阶段一：基础胶水（P0）
1. LossBase 添加 `format_loss()` + `last_value_`
2. 单一损失实现 `format_loss()`
3. TensorRouter 张量路由表
4. ConfigParser 扩展 connections 解析

### 阶段二：联合损失 + 分配器（P0）
5. Yolov8Loss 联合损失（CIoU+BCE+DFL + format_loss）
6. AssignerBase 基类 + AssignerRegistry
7. TaskAlignedAssigner 实现

### 阶段三：DAG Trainer（P1）
8. DAGBuilder（Config → RuntimeScheduler + TensorRouter）
9. DAGTrainer 训练循环
10. 训练日志输出

### 阶段四：推理 + 端到端（P2）
11. InferenceEngine DAG 模式
12. 检测后处理（DFL decode + NMS）
13. 端到端配置驱动 YOLOv8n 训练测试

## [S11] 验证标准

1. **配置驱动**：YOLOv8n 网络 + 损失 + 分配器 + 训练参数全部由 JSON 配置定义
2. **DAG 执行**：skip connection 正确路由，前向/反向传播数值正确
3. **联合损失**：`format_loss()` 输出 `"loss 12.345 (box= 8.200  cls= 3.100  dfl= 1.045)"`
4. **训练日志**：每 N batch 输出 `"Epoch 0/100 | batch 10/100 | loss ... | lr= 0.010000 | 2.3s"`
5. **端到端**：YOLOv8n 在小数据集上训练收敛，损失下降
