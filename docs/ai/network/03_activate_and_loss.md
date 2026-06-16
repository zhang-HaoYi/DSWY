# 03 — 激活函数与损失函数

> `activate_type`、激活函数、MSE/CrossEntropy/MAE/Huber 及其梯度

## 激活函数

**头文件**: `core/activate.h`
**命名空间**: `AI::network::core`

### `activate_type` — 激活函数类型枚举

```cpp
enum activate_type {
    _RELU,        // ReLU: max(0, x)
    _SIGMOID,     // Sigmoid: 1/(1+e^(-x))
    _TANH,        // Tanh: tanh(x)
    _LEAKY_RELU,  // Leaky ReLU: x>0 ? x : 0.01*x
    _LINEAR,      // 线性（无激活）
};
```

| 类型 | 公式 | 输出范围 | 适用场景 |
|------|------|----------|----------|
| ReLU | max(0, x) | [0, +∞) | 卷积神经网络、隐藏层 |
| Sigmoid | 1/(1+e^(-x)) | (0, 1) | 二分类输出层 |
| Tanh | tanh(x) | (-1, 1) | RNN、隐藏层 |
| LeakyReLU | x>0 ? x : αx | (-∞, +∞) | 避免神经元死亡 |
| Linear | x | (-∞, +∞) | 无激活（恒等映射） |

### 激活函数接口

```cpp
// 计算激活值
float activate(float x, activate_type& act_type);

// 计算导数（y 为激活后的值）
float activate_der(float y, activate_type& act_type);
```

**使用示例**:

```cpp
core::activate_type act = core::_RELU;

float val = core::activate(-2.0f, act);   // 0.0 (ReLU)
float val2 = core::activate(3.0f, act);   // 3.0 (ReLU)

float grad = core::activate_der(3.0f, act);   // 1.0 (ReLU 导数)
float grad2 = core::activate_der(0.0f, act);  // 0.0 (ReLU 导数)
```

---

## 损失函数

**头文件**: `core/loss.h`
**命名空间**: `AI::network::core::loss`

### MSE — 均方误差

```cpp
float mse(const std::vector<float>& pred, const std::vector<float>& target);
std::vector<float> mse_grad(const std::vector<float>& pred, const std::vector<float>& target);
```

| 特性 | 说明 |
|------|------|
| 公式 | (1/n) Σ (pred - target)² |
| 梯度 | 2/n * (pred - target) |
| 适用 | 回归任务 |
| 优缺点 | 对异常值敏感，梯度随误差增大 |

### Cross Entropy — 交叉熵

```cpp
float cross_entropy(const std::vector<float>& pred, const std::vector<float>& target);
std::vector<float> cross_entropy_grad(const std::vector<float>& pred, const std::vector<float>& target);
```

| 特性 | 说明 |
|------|------|
| 公式 | -Σ target * log(pred) |
| 适用 | 多分类任务（配合 Softmax 输出） |
| 优缺点 | 梯度不会饱和，训练更快 |

### Cross Entropy + Softmax — 组合

```cpp
float cross_entropy_softmax(const std::vector<float>& logits, int target_class);
std::vector<float> cross_entropy_softmax_grad(const std::vector<float>& logits, int target_class);
```

| 特性 | 说明 |
|------|------|
| 输入 | 原始 logits（未 Softmax） |
| 优化 | 合并 Softmax + CE，数值更稳定 |
| 适用 | 多分类输出层 |

### Binary Cross Entropy — 二元交叉熵

```cpp
float binary_cross_entropy(const std::vector<float>& pred, const std::vector<float>& target);
std::vector<float> binary_cross_entropy_grad(const std::vector<float>& pred, const std::vector<float>& target);
```

| 特性 | 说明 |
|------|------|
| 公式 | -Σ [target*log(pred) + (1-target)*log(1-pred)] |
| 适用 | 二分类任务 |
| 要求 | pred 范围 (0, 1)，通常用 Sigmoid 输出 |

### MAE — 平均绝对误差

```cpp
float mae(const std::vector<float>& pred, const std::vector<float>& target);
std::vector<float> mae_grad(const std::vector<float>& pred, const std::vector<float>& target);
```

| 特性 | 说明 |
|------|------|
| 公式 | (1/n) Σ \|pred - target\| |
| 梯度 | sign(pred - target) / n |
| 适用 | 回归任务（对异常值鲁棒） |
| 优缺点 | 梯度恒定，不会因大误差爆炸 |

### Huber Loss — 平滑 L1

```cpp
float huber_loss(const std::vector<float>& pred, const std::vector<float>& target,
                 float delta = 1.0f);
std::vector<float> huber_loss_grad(const std::vector<float>& pred,
                                   const std::vector<float>& target,
                                   float delta = 1.0f);
```

| 特性 | 说明 |
|------|------|
| 公式 | \|d\| ≤ δ → 0.5*d²，\|d\| > δ → δ*(\|d\| - 0.5*δ) |
| 参数 | `delta`：切换阈值，默认 1.0 |
| 适用 | 回归任务（对异常值鲁棒，梯度平滑） |
| 优缺点 | 小误差时像 MSE（收敛快），大误差时像 MAE（鲁棒） |

### 损失函数选择指南

| 任务类型 | 推荐损失函数 | 输出层激活 |
|----------|-------------|-----------|
| 二分类 | `binary_cross_entropy` | Sigmoid |
| 多分类 | `cross_entropy_softmax` | Softmax（logits 直接输入） |
| 回归（数据干净） | `mse` | Linear |
| 回归（有异常值） | `huber_loss` 或 `mae` | Linear |

**使用示例**:

```cpp
// 多分类训练
std::vector<float> logits = {2.0f, 1.0f, 0.1f};  // 3 类
int target_class = 0;  // 真实类别

float loss = core::loss::cross_entropy_softmax(logits, target_class);
auto grad = core::loss::cross_entropy_softmax_grad(logits, target_class);
// grad = [0.659, 0.242, 0.099]  — 指向正确类别的梯度

// 回归训练
std::vector<float> pred = {1.5f, 2.0f, 3.5f};
std::vector<float> target = {1.0f, 2.5f, 3.0f};

float loss_mse = core::loss::mse(pred, target);           // 0.1667
float loss_huber = core::loss::huber_loss(pred, target);  // 0.0833
auto grad_huber = core::loss::huber_loss_grad(pred, target);
```
