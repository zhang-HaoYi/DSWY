# neural_network 训练/推理框架设计

**日期**: 2026-08-29
**状态**: 待评审
**作者**: MiMoCode Compose
**目标分支**: `include/AI/neural_network/`（新模块化分支）+ `src/AI/neural_network/`
**前置**: 已与用户敲定决策（见 §0）
**闭环目标**: **YOLOv8 兼容配置**（`new_test_yolov8.cpp` 中 conv2d+batch_norm+relu 的配置驱动网络）训练→推理→检查点全链路

---

## [S0] 已敲定的方向决策

| # | 决策点 | 结论 |
|---|--------|------|
| 1 | 算子参数模型 | **有状态可训练**：算子内建 weight/bias + 参数梯度，暴露 `parameters()/gradients()`；不再是无状态函数式 |
| 2 | 实施范围 | **搭框架 + 补齐核心链路**：Optimizer/DataLoader/Trainer/InferenceEngine 四框架落地 + conv2d/batch_norm/relu 等关键算子从桩实现为真实前反向 |
| 3 | 落点边界 | **纯 CPU YOLOv8 兼容配置闭环**：`new_test_yolov8.cpp` 的 conv2d+batch_norm+relu 配置驱动网络训→推→存→载端到端打通并测试；GPU/DAG 并发留待后续 |
| 4 | Optimizer 状态 | **优化器外部维护 state**：momentum / m / exp_avg / exp_avg_sq 按参数 ID 索引的 map，不污染 Parameter |
| 5 | 检查点格式 | **独立实现**：parser 下 ONNX 通用解析 + JSON 自实现 + YAML 自实现（不用旧 `ai_network` api 的 model_io） |
| 6 | Tensor | 补全：`grad` 字段 + 基础数学运算 + flatten/reshape |
| 7 | DataLoader | 通用样本接口 + NDJSON 内置实现；NDJSON/COCO 均未搬到新分支，需重做 |
| 8 | 代码风格 | 类名 camelCase，变量/函数 snake_case；全中文注释；全程 `mylib::result<T,E>` |

**[补充] 新分支现状盘点（影响范围）**：
- `conv2d_operator.cpp`：**im2col/col2im 已实现**，且已依赖 `core/gemm.h`、`core/cpu_dispatch.h`（`test_gemm` 已存在）；但 `forward/backward` 仍是桩（返回原输入），**权重未内建** → 需补真实前反向 + 内建参数。
- **缺失**：`batch_norm` 算子未实现/未注册（YOLOv8 兼容配置引用 `batch_norm`）；`ciou` 等检测损失未注册。
- `new_test_yolov8` 的 YOLOv8 兼容配置当前仅可"构建/序列化"，**不可训练/推理**。

**与现有代码的关系**：
- 复用：`runtime::registry::TypeRegistry`（注册表地基）、`versioning::ModelHandler`（检查点统一接口）、`parser/json`、`parser/yaml`、`parser/onnx`、`debug/test.hpp`、`core/gemm`、`core/cpu_dispatch`、已有的 `conv2d im2col/col2im`。
- **不修改**：除算子签约迁移外，现有实现不做破坏性改动；新能力以新增目录为主。
- 旧 `AI/network/api/data_loader.h、yolo_dataset.h、dataset_paths.h、ndjson_converter.h` **不复用、不迁移**（新分支独立重做）；COCO 数据集、C2f/SPPF/Detect 等复杂算子、DAG 分支留待后续任务。

---

## [S1] 问题

当前 `AI/neural_network` 分支只具备配置化"建网"能力（Builder/Network/Registry），**无法训练也无法推理**：

1. 算子无状态函数式，权重不内建，无梯度，`param_count()==0` → 无法优化。
2. dense/conv2d/activation 均为桩实现（`forward` 原样返回），无真实计算。
3. `Tensor` 仅存储维度与数据，无数学运算、无 `grad` 字段。
4. 不存在 Optimizer / Train / InferenceEngine / DataLoader 任何代码。
5. 无检查点保存/加载，无 LR 调度、梯度积累、数据增强。

用户需要一个**模型无关、配置驱动、可扩展**的训练/推理全链路。

---

## [S2] 目标

1. **Tensor 可作为优化/损失/推理共同地基**：补数学运算 + 梯度字段。
2. **算子可训练**：内建参数与梯度，暴露统一访问接口，真正前反向。
3. **Optimizer**：SGD / Adam / AdamW，权重衰减，梯度裁剪；state 外部维护；可插拔注册。
4. **Trainer**：训练循环、梯度积累、LR 调度、检查点保存；配置驱动。
5. **InferenceEngine**：前向传播、批处理推理、结果后处理。
6. **DataLoader**：数据集接口、批处理、数据增强（首建 NDJSON 实现）。
7. **纯 CPU YOLOv8 兼容配置闭环可测试**：conv2d+batch_norm+relu 的配置驱动网络训练到收敛 + 推理 + 保存/加载。

---

## [S3] 架构分层

```
┌───────────────────────────────────────────────────────────────┐
│                       应用/用户 API 层                          │
│  trainer          inference_engine      data_loader            │
│  (训练回路/调度/  (前向/批处理/后处理)  (数据集/批/增强)          │
│   检查点/累计)                                                  │
├───────────────────────────────────────────────────────────────┤
│                       训练基础层 (training/)                   │
│  optimizer.h (SGD/Adam/AdamW/裁剪/衰减, state外部)              │
│  lr_scheduler.h (step/cosine/等)                               │
├───────────────────────────────────────────────────────────────┤
│                       网络执行层 (core/)                       │
│  Network(算子链+DAG顺序)  OperatorBase(有状态, 前反向)          │
│  Tensor(数学运算+grad)  LossBase(前向+梯度)                    │
├───────────────────────────────────────────────────────────────┤
│                       注册表层 (registry/)                     │
│  OperatorRegistry / LossRegistry / (新增)OptimizerRegistry     │
├───────────────────────────────────────────────────────────────┤
│                       持久化层 (versioning/ + parser/)         │
│  ModelHandler(load/save) + parser/json|yaml|onnx 三种格式      │
└───────────────────────────────────────────────────────────────┘
```

文件组织结构（与现有目录平级）：
```
include/AI/neural_network/
├── core/
│   ├── tensor.h          # 补全：grad + 数学运算 + reshape/flatten
│   ├── operator.h        # 改为有状态：parameters()/gradients()/grad()
│   └── loss.h            # 保持 compute/gradient（已有）
├── training/
│   ├── optimizer.h       # Optimizer 抽象 + SGD/Adam/AdamW + 裁剪/衰减
│   ├── optimizer_registry.h  # Optimizer 注册表（新增）
│   ├── lr_scheduler.h    # LR 调度抽象 + 内置实现
│   └── trainer.h         # Trainer：训练循环/梯度积累/调度/检查点
├── inference/
│   └── inference_engine.h # InferenceEngine：前向/批处理/后处理
├── data/
│   ├── dataset.h         # Dataset 接口 + 批处理 + 增强
│   └── ndjson_dataset.h  # NDJSON 内置实现（首个）
└── basic/
    └── parameter.h       # (可选) 可训练参数容器，供算子与优化器共享
```

`src/AI/neural_network/` 同构目录放 *.cpp（按现有约定直接编入测试目标，`DEPENDS AI debug_test`）。

---

## [S4] Tensor 增强（core/tensor.h）

在现有 `Tensor` 上增量补全（保持 `shape_/data_` 与构造兼容）：

```cpp
class Tensor {
public:
    // ...现有构造/shape/size/data/values 保持兼容...

    // —— 新增：梯度字段 ——
    std::vector<float> grad_ = {};              // 梯度（与 data_ 同长）
    bool has_grad() const;                      // grad_ 非空
    void zero_grad();                           // 清空
    void set_grad(const Tensor& g);             // 参数梯度
    const std::vector<float>& grad() const;

    // —— 新增：形态操作 ——
    mylib::result<void> reshape(const std::vector<size_t>& shape);
    Tensor flatten() const;                     // 展开成一维

    // —— 新增：基础数学 ——
    Tensor add(const Tensor& rhs) const;
    Tensor mul(const Tensor& rhs) const;
    Tensor scale(float s) const;
    Tensor add_inplace(const Tensor& rhs);
    Tensor mul_inplace(const Tensor& rhs);
    float dot(const Tensor& rhs) const;         // 一维点积
    float sum() const;
    Tensor abs() const;
    // clamp / reciprocal / sqrt / clip 用于裁剪与归一化
    Tensor clip(float lo, float hi) const;
    Tensor reciprocal_safe(float eps = 1e-8f) const;
    Tensor sqrt_add_eps(float eps = 1e-8f) const;
};
```

> 设计要点：极简、覆盖优化器（clip/sqrt/reciprocal）与损失（sum/dot/逐元素）所需即可，不引入惰性求值/自动微分；梯度由 Trainer/算子显式写入 `grad_`。C++ 无运算符重载需求，保守用命名方法（避免隐式转型歧义）。

---

## [S5] 有状态算子（core/operator.h）

将算子改为持有可训练参数：

```cpp
// 可训练参数容器（新，basic/parameter.h 或并入 tensor）
class Parameter {
public:
    Tensor value;      // 权重/偏置数据
    std::vector<float> grad;  // 累计梯度
    // 提供 add_grad_inplace(dw) 供反向累积
};

class OperatorBase {
public:
    virtual ~OperatorBase() = default;

    // —— 有状态前反向：参数在算子内部 ——
    virtual mylib::result<Tensor> forward(const Tensor& input) = 0;               // 用内部参数
    virtual mylib::result<Tensor> backward(const Tensor& grad_output) = 0;        // 回填参数梯度

    // —— 参数统一访问：优化器/检查点依赖 ——
    virtual size_t param_count() const = 0;
    virtual const std::vector<Parameter*>& parameters() = 0;     // 可训练参数列表（含权重+偏置）
    virtual const std::vector<Parameter*>& param_grads() = 0;    // 与 parameters() 对齐的梯度

    // —— 参数初始化 / 序列化 ——
    virtual mylib::result<void> init_params(std::mt19937& rng) = 0;   // 某分布初始化
    virtual mylib::result<void> set_params(const std::vector<std::vector<float>>& vals) = 0;
    virtual mylib::result<std::vector<std::vector<float>>> get_params() const = 0;

    // —— 原有 keep ——
    virtual std::string type() const = 0;
    virtual mylib::result<std::string> serialize() const = 0;
    virtual mylib::result<void> deserialize(const std::string& data) = 0;
};
```

**关键转换**：旧的 `forward(input, config)` / `backward(grad, config)` 签名废弃。参数既不再由 `OperatorConfig.params` 承载权重（配置里仍可带 in/out、kernel_size、stride 等**结构**参数），权重全部内建为 `Parameter`。

**Config vs 内建参数约定**：`OperatorConfig` 保留结构/超参（如 in/out、kernel_size、stride）；`Parameter` 保存**学习权重**。两者分离，便于检查点只存权重。

**本期需落地的算子（对齐 YOLOv8 兼容配置）**：
- `Conv2dOperator`：复用已有 `im2col/col2im` + `core::gemm`，补真实前反向；内建 `weight[Cout][Cin*k*k] + bias[Cout]` 两个 `Parameter`；`forward` 执行 im2col→gemm→+bias，`backward` 计算 dw/db 并 col2im 回传 dx。
- **新增 `BatchNormOperator`**：注册 `batch_norm`；内建 `gamma/beta`（+ 如需要 running_mean/var）`Parameter`；训练模式下用 batch 统计归一化（不除以 batch 的梯度纪律对齐 GPU 经验）；推理模式用历史统计。
- `ActivationOperator`（relu/sigmoid）：真实前反向（ReLU 用官方普通 ReLU 无上界，三端导数一致纪律）；无参数。
- 说明：`ciou` 检测损失、C2f/SPPF/Concat/Upsample/Detect 等复合算子不在本期闭环范围，留待后续任务。

---

## [S6] Optimizer（training/optimizer.h）

```cpp
enum class OptimizerKind { SGD, Adam, AdamW };

struct OptimizerConfig {
    OptimizerKind kind = OptimizerKind::Adam;
    float learning_rate = 1e-3f;
    float momentum = 0.9f;        // SGD momentum
    float beta1 = 0.9f;           // Adam
    float beta2 = 0.999f;
    float eps = 1e-8f;
    float weight_decay = 0.0f;    // 权重衰减（L2，AdamW 用解耦衰减）
    float max_grad_norm = 0.0f;   // 梯度裁剪阈值（0=不裁剪）
    bool decoupled_weight_decay = true; // true→AdamW, false→L2
};

class Optimizer {
public:
    explicit Optimizer(OptimizerConfig cfg);

    // 注册要优化的参数集（训练前，来自各算子的 parameters()）
    void add_parameters(const std::vector<Parameter*>& params);

    // 所有权重更新入口；调用前应已完成一排样梯度累计
    mylib::result<void> step();     // 应用一次更新（含梯度裁剪 + 权重衰减）
    void zero_grad();               // 清空所有参数梯度

    // 学习率
    float learning_rate() const; float set_learning_rate(float);
    // 供 Trainer/LR 调度器在 step 时调用
    void set_learning_rate(float lr);

private:
    OptimizerConfig cfg_;
    std::vector<Parameter*> params_;
    // —— 外部维护的 state ——
    struct SGDState { std::vector<float> velocity; };
    struct AdamState { std::vector<float> m, v; size_t step=0; };
    std::unordered_map<const Parameter*, ...> states_;  // 按参数指针索引
    // 梯度裁剪（clip_grad_norm_）
    mylib::result<void> clip_grad_norm_();
    mylib::result<void> apply_weight_decay_();
};
```

- **强化语义**：SGD 用 `velocity = momentum*velocity + grad`，`param -= lr*velocity`（带 momentu 时）；Adam 用指数平均 m/v 与偏差校正；AdamW 权重衰减解耦（`param -= lr*wd*param` 与梯度更新分离）。
- **梯度裁剪**：`clip_grad_norm_(max_grad_norm, global_norm)`，NaN/inf 防御置 0（对齐项目 GPU 梯度纪律 conventions）。
- **state 外部维护**：`std::unordered_map<const Parameter*, ...>`，与 `Parameter` 解耦，符合决策 4。
- **可插拔**（可选后续）：新增 `registry/OptimizerRegistry`，注册表 `create(kind, cfg)`；本轮可先不做注册表，直接枚举。

---

## [S7] LR 调度器（training/lr_scheduler.h）

```cpp
enum class LRSchedulerKind { None, Step, Cosine, Exponential };

class LRScheduler {
public:
    explicit LRScheduler(LRSchedulerConfig cfg);

    // 步进：iteration/epoch 推进，计算当前 lr 并写回 Optimizer
    void step(Optimizer& opt, int epoch);
    float current_lr() const;
};
```

实现 `StepLR`（等间隔衰减）、`CosineAnnealingLR`（余弦退火）、`ExponentialLR`。初始化信息（如 `total_epochs`）在配置中给出。

---

## [S8] Trainer（training/trainer.h）

```cpp
struct TrainConfig {
    // 数据
    std::string dataset_path;       // NDJSON 数据集
    // 训练
    int epochs = 10;
    int batch_size = 32;
    int gradient_accumulation = 1;  // 梯度积累步数
    OptimizerConfig optimizer_cfg;
    LRSchedulerConfig lr_cfg;
    bool shuffle = true;
    // 输出
    int save_every = 5;             // 每 N 轮存一次
    std::string checkpoint_dir;     // 保存目录（默认 exe_dir/res/models/<name>）
    std::string checkpoint_format = "json"; // json|yaml|onnx
    // 设备（本轮固定 CPU）
    bool verbose = true;
};

class Trainer {
public:
    explicit Trainer(TrainConfig cfg);

    // 绑定额外（可选）：训练回调/日志
    void set_logger(std::function<void(const std::string&)> log);

    // 主入口：构建/加载网络 + 数据 + 优化器，跑完整循环
    mylib::result<TrainResult> run(Network& net, Dataset& data);
    // 或 run 内部经 builder 建网（择一，见 §E）

private:
    // 单 batch 前向→损失→反向→(可选)梯度积累→optimizer.step
    mylib::result<float> train_step_(Network& net, Optimizer& opt,
                                     const std::vector<Tensor>& inputs,
                                     const std::vector<Tensor>& targets);
    // 模型保存/加载（委托 versioning::ModelHandler + parser 三格式）
    mylib::result<void> save_checkpoint_(const Network& net, int epoch);
};
```

**训练循环**：
1. 逐 batch 前向 → loss(`LossBase::compute`) → 反向(`OperatorBase::backward` 沿链回填梯度)。
2. **梯度积累**：连续 `gradient_accumulation` 个 batch 只累计梯度不更新，最后一次批量 `optimizer.step()`。
3. **LR 调度**：每 epoch（或每 step，依 cfg）`lrscheduler.step(opt, epoch)`。
4. **检查点**：每 `save_every` 轮/达到最小时 `save_checkpoint_`。

> 反向传播的实现：依赖 `Network` 沿算子链从后往前调用各 `backward`，把梯度传给上一层 `grad` 并累计算子参数梯度。本轮支持顺序链（非 DAG 分支）。

---

## [S9] InferenceEngine（inference/inference_engine.h）

```cpp
struct InferenceConfig {
    int batch_size = 1;      // 批大小
    size_t max_detections = 0; // 后处理上限（如检测）
    float conf_threshold = 0.25f;
    float iou_threshold = 0.45f;
};

// 结果包装（类型安全 + 元信息）
struct InferenceResult {
    std::vector<Tensor> outputs;   // 前向输出（per-sample）
    float elapsed_ms = 0.0f;
    bool ok = false;
    std::string error;
};

class InferenceEngine {
public:
    explicit InferenceEngine(Network& net, InferenceConfig cfg = {});

    // 前向：单输入
    mylib::result<Tensor> forward(const Tensor& input);
    // 前向：批处理（内部逐样本或向量化）
    mylib::result<std::vector<Tensor>> forward_batch(const std::vector<Tensor>& inputs);

    // 后处理：对输出做模型无关的通用处理（分类 softmax / top-k / 检测 NMS 可插拔）
    // 本轮：与 YOLOv8 兼容配置（末层 1x1 输出 C 通道方网格）匹配的通用分类/特征后处理；
    // 检测专用 NMS/解码留待 C2f/Detect 接入后经 registry 扩展
    mylib::result<InferenceResult> postprocess(const std::vector<Tensor>& outputs,
                                               const PostProcessConfig& pp = {});

    // 便捷入口：forward + postprocess 一次完成
    mylib::result<InferenceResult> predict(const Tensor& input);
    mylib::result<InferenceResult> predict_batch(const std::vector<Tensor>& inputs);
};
```

- **前向**：沿算子链 `forward`。
- **批处理**：`forward_batch` 逐样本执行并汇总（纯 CPU 先逐样本；向量化留待 DAG/GPU）。
- **后处理**：抽象 `PostProcessor`（分类 softmax/top-k、检测 NMS），本轮内建分类实现，检测/专用经注册扩展（后续）。

---

## [S10] DataLoader（data/dataset.h + ndjson_dataset.h）

```cpp
// 单样本
struct Sample {
    Tensor input;      // 特征
    Tensor target;     // 标签（分类=标量；检测=boxes）
    std::string id;    // 可选样本 id
};

// 数据集接口
class Dataset {
public:
    virtual ~Dataset() = default;
    virtual size_t size() const = 0;
    virtual mylib::result<Sample> get(size_t index) const = 0;  // 单样本
    virtual std::vector<size_t> indices() const;                 // 遍历顺序（乱序支持）
};

// 批处理 + 数据增强
class DataLoader {
public:
    explicit DataLoader(Config cfg);

    // 迭代批次：对打乱的 indices 分批，每批打包 model input(target/output)
    mylib::result<std::vector<Batch>> load_batches(Dataset& ds);
    // 数据增强管线（本轮基础：归一化/翻转/裁剪可选）
    mylib::result<Sample> augment(Sample s);
};
struct Batch { std::vector<Tensor> inputs; std::vector<Tensor> targets; };
```

- **NDJSON 数据集**（`ndjson_dataset`）：读 `parser::ndjson` 行，每行转 `Sample`（含特征/标签），复用 `parser/json` 解析逻辑。首个内置实现。
- **批处理**：`DataLoader::load_batches` 依据 `indices()`（可 shuffle）分批。
- **数据增强**：`augment()` 抽象；本轮内置轻量增强（归一化、翻转/裁剪），复杂图像增强待接 COCO/图像数据集时扩展。
- YOLOv8 兼容配置所需的 bbox 标签（如 NDJSON 检测）批量打包规则在 Trainer 端约定；本轮若训练目标为分类/特征，`target` 用类别。内部返回静态 `Batch` 数组，不依赖异步流。

---

## [S11] 检查点保存/加载（versioning + parser 三格式）

复用 `versioning::ModelHandler::save/load` 抽象，新增三个 handler（独立实现，不依赖旧 api）：

| 格式 | 实现 | 说明 |
|------|------|------|
| JSON | `JsonModelHandler`（新） | 结构配置 + 权重数组，`parser/json` 自实现 |
| YAML | `YamlModelHandler`（新） | 结构配置 + 权重，`parser/yaml` 自实现 |
| ONNX | `OnnxModelHandler`（新） | `parser/onnx` 通用导出/导入（复用资源解析/写出能力） |

统一由 `ModelHandler` 派发。`Trainer::save_checkpoint_` 根据 `checkpoint_format` 选择 handler 落盘；加载时按扩展名/魔数路由到对应 handler。

---

## [S12] 实施顺序（对应 plans 拆解）

1. **Tensor 增强**（core/tensor.h）：grad + 数学 + reshape/flatten。
2. **有状态算子改造**（core/operator.h + Parameter）：签约迁移 + relu/sigmoid 真实前反向。
3. **Conv2dOperator 真实前反向**：复用已有 `im2col/col2im` + `core::gemm`，内建 weight/bias，训练闭环的卷积核心。
4. **新增 BatchNormOperator 并注册**（对齐 YOLOv8 兼容配置引用）。
5. **Optimizer + LR 调度**（training/）：SGD/Adam/AdamW + 裁剪/衰减 + state 外置。
6. **Dataset/DataLoader**（data/ + NDJSON 实现）。
7. **Trainer**（training/）：训练循环 + 梯度积累 + 检查点。
8. **InferenceEngine**（inference/）：前向 + 批处理 + 后处理。
9. **检查点三格式**（versioning/ + parser）：JSON/YAML/ONNX。
10. **测试**（tests/ai/neural_network/）：各组件单测 + **YOLOv8 兼容配置（conv+bn+relu）端到端闭环**（训到收敛→推理→存→载）→ 回归 `new_test_yolov8`。
11. **文档**：README + CONTEXT/CHANGELOG（按项目 rule 4）。

> 每步遵循"编译通过 + 跑对应测试"（项目 rule 7），Git 分步提交。

---

## [S13] 测试策略

- 组件级：`test_tensor`（数学/grad/reshape）、`test_optimizer`（SGD/Adam/AdamW 收敛性 + 裁剪 + 衰减）、`test_lr_scheduler`、`test_dataset`、`test_trainer`、`test_conv2d_op`（数值正确性 vs 朴素卷积）、`test_bn_op`（训练/推理两态）。
- 集成级：`train_test`（**YOLOv8 兼容配置** on 合成/NDJSON 数据，loss 收敛断言）、`inference_test`（前向/批处理后处理）、`checkpoint_test`（三格式 save/load 回环一致）。
- 端到端：扩展/回归 `new_test_yolov8` —— 使其配置可真实训练到收敛并推理。
- 沿用 `debug::test` 框架（`DEBUG_TEST_F`），注册进 `tests/ai/neural_network/CMakeLists.txt`，`DEPENDS AI debug_test`。

---

## [S14] 风险与注意

- **有状态改造影响现有测试**：现有算子测试/集成用 Mock 实现，改造后签名变化需同步适配（Mock 已隐式支撑 `parameters()`）。
- **反向链依赖规范**：顺序链反向需严格反序；分支 DAG 反向本轮不支持，留待 scheduler 扩展。
- **权重初始化**：需定默认分布（如 He/Xavier for dense，对 relu）；写入 `init_params`。
- **梯度 NaN/inf 防御**：对齐项目纪律，裁剪前清洗置 0。
- 本轮为纯 CPU，`RuntimeScheduler::GPU_SERIAL` 与 DAG 并发不启用。