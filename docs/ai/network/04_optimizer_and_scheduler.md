# 04 — 优化器与学习率调度

> SGD/Adam/AdamW 优化器、5 种 LR Scheduler、梯度裁剪

## 学习率调度器

**头文件**: `core/optimizer.h`
**命名空间**: `AI::network::core`

### `lr_scheduler` — 调度器基类

```cpp
class lr_scheduler {
public:
    virtual ~lr_scheduler() = default;
    virtual float get_lr(int epoch, int step) = 0;
    virtual std::string name() const = 0;
};
```

### 内置调度器

| 调度器 | 构造函数 | 公式 | 适用场景 |
|--------|----------|------|----------|
| `constant_lr` | `constant_lr(base_lr)` | lr = base_lr | 基准测试、微调 |
| `step_lr` | `step_lr(base_lr, step_size, gamma=0.1f)` | lr = base_lr * γ^(epoch/step_size) | 阶段性衰减 |
| `exponential_lr` | `exponential_lr(base_lr, gamma)` | lr = base_lr * γ^epoch | 平滑衰减 |
| `cosine_annealing_lr` | `cosine_annealing_lr(base_lr, max_epochs, min_lr=0)` | lr = min_lr + 0.5*(base_lr-min_lr)*(1+cos(π*epoch/max_epochs)) | 竞赛训练 |
| `warmup_cosine_lr` | `warmup_cosine_lr(base_lr, warmup_steps, total_steps, min_lr=0)` | 预热线性 → 余弦衰减 | 大模型训练 |

### 调度器使用示例

```cpp
// 创建调度器
auto scheduler = std::make_shared<core::warmup_cosine_lr>(
    0.001f,   // base_lr
    100,      // warmup_steps
    10000,    // total_steps
    1e-6f     // min_lr
);

// 在优化器中使用
auto optim = core::create_optimizer(core::optimizer_type::_ADAM, 0.001f);
optim->set_scheduler(scheduler);

for (int step = 0; step < 10000; step++) {
    float current_lr = optim->get_lr();  // 调度器自动更新
    // ... 训练步骤 ...
    optim->step();
}
```

---

## 优化器

### `param_group` — 参数组

```cpp
struct param_group {
    std::vector<float>* params = nullptr;    // 参数指针
    std::vector<float>* grads = nullptr;     // 梯度指针
    float lr = 0.001f;                       // 学习率
    float weight_decay = 0.0f;               // L2 权重衰减
};
```

### `optimizer_base` — 优化器基类

```cpp
class optimizer_base {
public:
    optimizer_base(float lr, float weight_decay = 0.0f);

    virtual void update(param_group& group) = 0;   // 更新参数
    virtual std::string name() const = 0;

    void set_scheduler(std::shared_ptr<lr_scheduler> scheduler);
    void step();              // 步进（调用调度器更新 lr）
    void new_epoch();         // 新 epoch
    float get_lr() const;
    void set_lr(float lr);
    int get_step() const;
    int get_epoch() const;
    virtual void reset();
};
```

### 内置优化器

| 优化器 | 构造函数 | 特点 |
|--------|----------|------|
| `sgd_optimizer` | `sgd_optimizer(lr=0.01f, momentum=0.9f, wd=0.0f)` | 带动量 + L2 权重衰减 |
| `adam_optimizer` | `adam_optimizer(lr=0.001f, β1=0.9f, β2=0.999f, ε=1e-8f, wd=0.0f)` | 自适应矩估计，收敛快 |
| `adamw_optimizer` | `adamw_optimizer(lr=0.001f, β1=0.9f, β2=0.999f, ε=1e-8f, wd=0.01f)` | 解耦权重衰减，泛化好 |

### 优化器对比

| 优化器 | 学习率敏感度 | 收敛速度 | 内存开销 | 适用场景 |
|--------|------------|---------|---------|----------|
| SGD+Momentum | 高 | 慢 | 低 | CV 模型微调 |
| Adam | 低 | 快 | 中 | NLP、GAN、RL |
| AdamW | 低 | 快 | 中 | Transformer、大模型 |

### 工厂函数

```cpp
std::unique_ptr<optimizer_base> create_optimizer(
    optimizer_type type, float lr = 0.001f,
    float momentum = 0.9f, float weight_decay = 0.0f);
```

### 使用示例

```cpp
// 方式一：工厂函数
auto optim = core::create_optimizer(core::optimizer_type::_ADAM, 0.001f);

// 方式二：直接构造
core::adam_optimizer optim(0.001f, 0.9f, 0.999f, 1e-8f, 0.01f);

// 设置调度器
auto scheduler = std::make_shared<core::step_lr>(0.001f, 10, 0.5f);
optim.set_scheduler(scheduler);

// 训练循环
std::vector<core::param_group> groups = {
    {&layer1.weights, &layer1.dw, 0.001f, 0.0001f},
    {&layer2.weights, &layer2.dw, 0.001f, 0.0001f},
};

for (int epoch = 0; epoch < 100; epoch++) {
    for (auto& batch : dataloader) {
        // 前向 + 反向传播...
        for (auto& group : groups) {
            optim.update(group);
        }
    }
    optim.step();       // 调度器更新 lr
    optim.new_epoch();
}
```

---

## 梯度裁剪

**命名空间**: `AI::network::core`

```cpp
// 按范数裁剪（全局梯度 L2 范数不超过 max_norm）
void clip_grad_norm(std::vector<float>& grads, float max_norm);

// 按值裁剪（每个梯度元素在 [-clip_value, clip_value]）
void clip_grad_value(std::vector<float>& grads, float clip_value);
```

| 方法 | 说明 | 适用场景 |
|------|------|----------|
| `clip_grad_norm` | 按全局 L2 范数等比缩放 | RNN/Transformer 训练 |
| `clip_grad_value` | 按绝对值截断 | 简单截断，防止梯度爆炸 |

**使用示例**:

```cpp
// 在反向传播后、权重更新前
for (auto& layer : layers) {
    layer.backward(dout, &din, batch_size);
}

// 收集所有梯度
std::vector<float> all_grads;
for (auto& layer : layers) {
    all_grads.insert(all_grads.end(), layer.dw.begin(), layer.dw.end());
}

// 裁剪
core::clip_grad_norm(all_grads, 1.0f);  // 全局范数不超过 1.0

// 更新权重
size_t offset = 0;
for (auto& layer : layers) {
    std::copy(all_grads.begin() + offset,
              all_grads.begin() + offset + layer.dw.size(),
              layer.dw.begin());
    offset += layer.dw.size();
    layer.update_weights(lr);
}
```

---

## 优化器选择指南

| 场景 | 推荐优化器 | 推荐 LR 调度器 | 推荐梯度裁剪 |
|------|-----------|---------------|-------------|
| 图像分类（ResNet） | SGD+Momentum | CosineAnnealing | 无 |
| 目标检测（YOLOv8） | AdamW | WarmupCosine | clip_grad_norm(10.0) |
| 文本生成（Transformer） | AdamW | WarmupCosine | clip_grad_norm(1.0) |
| 强化学习 | Adam | Constant | clip_grad_value(0.5) |
| GAN 训练 | Adam(β1=0.5) | Constant | clip_grad_value(1.0) |
| 微调预训练模型 | AdamW(lr=1e-5) | Constant | 无 |
