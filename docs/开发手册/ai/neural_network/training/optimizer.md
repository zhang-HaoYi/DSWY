# optimizer

> 模块文件：include/AI/neural_network/training/optimizer.h（声明）+ src/AI/neural_network/training/optimizer.cpp（实现）
> 职责：对注册的 Parameter 执行单次优化更新，覆盖 SGD（可选动量）、Adam、AdamW，带全局梯度裁剪与 NaN/inf 防御。
> 交叉链接：[../README.md](../README.md)、[lr_scheduler.md](./lr_scheduler.md)、[../basic/parameter.md](../basic/parameter.md)、[../registry/optimizer_registry.md](../registry/optimizer_registry.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

Optimizer 管理一组 Parameter 裸指针和各自的优化状态。训练循环把算子的参数登记进来，每次迭代调一次 step 应用更新，梯度清零由调用方用 zero_grad 控制。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 参数登记、更新、梯度清零 | 本模块 | 状态表按 Parameter* 索引 |
| 参数存储与梯度容器 | [../basic/parameter.md](../basic/parameter.md) | 本模块只读写 value/grad |
| 学习率写入 | 本模块 set_learning_rate | 由 [lr_scheduler.md](./lr_scheduler.md) 调用 |
| 按名创建优化器 | [../registry/optimizer_registry.md](../registry/optimizer_registry.md) | 注册的是工厂，配置随工厂传入 |

使用约定（头文件注释）：

1. add_parameters 是累加注册，多次调用不清空既有登记。DAGTrainer/Trainer 按算子循环调用，清空会导致只有末位算子的参数被更新。
2. step 不清零梯度，梯度累积时多次 backward 后调一次 step。
3. 调用方负责参数去重，重复登记会重复更新。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/training/optimizer.h"
```

头文件引入树：

```text
optimizer.h
├── #include "AI/neural_network/basic/parameter.h"   → Parameter / core::aligned_vector<float>
└── <unordered_map> <vector>
```

实现文件追加引入 `<algorithm>`、`<cmath>`。链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

命名空间 `AI::neural_network::training`。

| 类型 | 定义位置 | 说明 |
|---|---|---|
| OptimizerKind | 本模块 | 枚举，SGD / Adam / AdamW |
| OptimizerConfig | 本模块 | 优化器配置 |
| Optimizer | 本模块 | 优化器类 |
| ParamState | Optimizer 私有 | 每参数的 m/v/t/velocity 缓冲 |

### 3.1 OptimizerConfig

| 字段 | 默认值 | 说明 |
|---|---|---|
| kind | OptimizerKind::Adam | 优化算法 |
| learning_rate | 1e-3f | 初始学习率，构造时拷贝进 learning_rate_ |
| momentum | 0.9f | SGD 动量系数 |
| beta1 | 0.9f | Adam 一阶矩指数衰减 |
| beta2 | 0.999f | Adam 二阶矩指数衰减 |
| eps | 1e-8f | Adam 数值稳定项 |
| weight_decay | 0.0f | 权重衰减系数，0 表示关闭 |
| max_grad_norm | 0.0f | 全局梯度裁剪阈值，0 表示关闭 |
| decoupled_weight_decay | true | true 走 AdamW 风格衰减，false 走 L2 风格 |

⚠️ kind 与权重衰减风格相互独立。代码只按 `kind == SGD` 分支，Adam 与 AdamW 走同一条更新公式，衰减风格完全由 decoupled_weight_decay 决定。kind 填 AdamW 但 decoupled_weight_decay=false，实际是 L2 风格的 Adam。

## 4. API 参考

### 4.1 构造函数

```cpp
explicit Optimizer(OptimizerConfig cfg);
```

| 参数 | 说明 |
|---|---|
| cfg | 配置，按值拷贝进 config_ |

learning_rate_ 初始化为 cfg.learning_rate，状态表空、惰性建。无失败分支。

### 4.2 add_parameters

```cpp
mylib::result<void> add_parameters(const std::vector<Parameter*>& params);
```

| 参数 | 说明 |
|---|---|
| params | 参与训练的参数指针列表，可多次调用追加 |

成功值：全部指针登记完成；空列表是 no-op 成功。失败值：

| 失败点 | 返回 |
|---|---|
| 列表中含 nullptr | `null_pointer`，消息 `Optimizer::add_parameters 收到空参数指针` |

处理流程（与实现一致）：逐个检查非空后 push_back 到 params_。

⚠️ 两处细节：其一，失败时不回滚，null 指针之前的参数已留在登记表里，修完配置重试会造成重复登记；其二，接口刻意不做去重，同一 `Parameter*` 登记两次，step 会对它更新两次，Adam 族的时间步 t 也多走一次。这是响亮行为，宁可暴露调用方错误也不静默吞掉。

### 4.3 step

```cpp
mylib::result<void> step();
```

对全部登记参数应用一次更新。恒返回 success；params_ 为空时直接返回，属 no-op 成功。处理顺序（与实现一致）：

1. compute_clip_scale_：非有限梯度置零，算全局裁剪系数。
2. 逐参数取梯度（长度不足按 0 补齐），按算法累加 delta。
3. 权重衰减按 decoupled_weight_decay 分流（见 §5.2）。
4. `p->dec_inplace(delta)` 统一执行 param -= delta。

### 4.4 zero_grad

```cpp
void zero_grad();
```

把每个参数的梯度缓冲置零，长度重设为参数元素个数（`grad().assign(value().values().size(), 0.0f)`）。无失败分支。

### 4.5 learning_rate / set_learning_rate

```cpp
float learning_rate() const;
void set_learning_rate(float lr);
```

读写当前学习率 learning_rate_。[lr_scheduler.md](./lr_scheduler.md) 的 step 通过 set_learning_rate 写入。无失败分支，不校验取值。

## 5. 行为详解

### 5.1 错误码对照

| 接口 | 失败分支 |
|---|---|
| add_parameters | `null_pointer`（列表含空指针） |
| step | 无（恒 success，含空登记表 no-op） |
| zero_grad / learning_rate / set_learning_rate / 构造 | 无 |

### 5.2 更新公式

scale 为全局裁剪系数（§5.3），ge 为参与更新的梯度项。

SGD（momentum 不在 (0,1) 区间时退化为朴素形式）：

| 模式 | 公式 |
|---|---|
| 动量 | `velocity = momentum * velocity + ge`，`delta = lr * velocity` |
| 朴素 | `delta = lr * ge` |

Adam / AdamW 族（每 step 每参数 t 先自增，做偏差校正）：

```text
m = beta1 * m + (1 - beta1) * ge
v = beta2 * v + (1 - beta2) * ge * ge
delta = lr * (m / (1 - beta1^t)) / (sqrt(v / (1 - beta2^t)) + eps)
```

权重衰减分流：

| decoupled_weight_decay | 行为 |
|---|---|
| false（L2 风格） | `ge += weight_decay * param`，进梯度项，受裁剪系数影响 |
| true（AdamW 风格） | `delta += lr * weight_decay * param`，不进梯度项，不受裁剪系数影响 |

两种风格都只在 weight_decay > 0 时生效。

### 5.3 梯度裁剪与 NaN 防御

compute_clip_scale_ 的顺序（与实现一致）：

1. 逐参数扫描梯度，任一元素非有限（NaN/inf）就把该参数的整个梯度缓冲置零。这一步无条件执行，与 max_grad_norm 是否开启无关。
2. 双精度累加全部梯度平方和，开方得全局 L2 范数。
3. max_grad_norm <= 0 返回 1.0；范数超阈值返回 `max_grad_norm / global_norm`，否则 1.0。

裁剪系数对所有参数统一应用。一个参数里只有个别元素 NaN 时，该参数的全部梯度一起被置零，不是只清坏元素。

### 5.4 参数状态与生命周期

| 行为 | 说明 |
|---|---|
| 状态惰性初始化 | ParamState 的 m/v/velocity 首次见到参数时按元素个数建零缓冲 |
| 参数尺寸变化 | ensure_state_ 发现长度不匹配就整段重建为零，动量历史丢失，t 不重置 |
| 梯度长度短于参数 | 缺失尾段按 0 处理 |
| 梯度长度长于参数 | 超出部分忽略 |
| 零梯度 step | Adam 族的 t 照常推进、m/v 衰减，decoupled 衰减照常作用于权重 |
| 参数指针 | 原始指针长期保存，参数对象必须比 Optimizer 活得久；析构不删除参数 |

### 5.5 并发行为

无锁。params_、state_、learning_rate_ 的读写都要求调用方串行化。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 AdamW 训练迭代范式

```cpp
#include "AI/neural_network/training/optimizer.h"
#include "mylib/result.hpp"

#include <vector>

using AI::neural_network::Parameter;
using AI::neural_network::training::Optimizer;
using AI::neural_network::training::OptimizerConfig;
using AI::neural_network::training::OptimizerKind;

int run_iterations(Optimizer& opt, const std::vector<Parameter*>& params) {
    auto reg = opt.add_parameters(params);
    if (!reg.ok()) return 1;  // null_pointer：列表里有空指针

    for (int it = 0; it < 10; ++it) {
        // 前向、反向在此填充 p->grad()，可多次 backward 做梯度累积
        auto r = opt.step();
        if (!r.ok()) return 2;
        opt.zero_grad();
    }
    return 0;
}
```

### 6.2 带动量的 SGD 与学习率调度

```cpp
#include "AI/neural_network/training/optimizer.h"
#include "AI/neural_network/training/lr_scheduler.h"

using AI::neural_network::training::LRScheduler;
using AI::neural_network::training::LRSchedulerConfig;
using AI::neural_network::training::Optimizer;
using AI::neural_network::training::OptimizerConfig;
using AI::neural_network::training::OptimizerKind;

Optimizer make_sgd() {
    OptimizerConfig cfg;
    cfg.kind = OptimizerKind::SGD;
    cfg.learning_rate = 0.1f;
    cfg.momentum = 0.9f;
    cfg.weight_decay = 5e-4f;
    cfg.decoupled_weight_decay = false;  // L2 风格
    cfg.max_grad_norm = 10.0f;           // 全局范数裁剪
    return Optimizer(cfg);
}

void apply_lr(Optimizer& opt, LRScheduler& sched, int epoch) {
    sched.step(opt, epoch);              // 内部调用 set_learning_rate
}
```

## 7. 常见问题

**Q：为什么某些层的权重一直没更新？**

先查 add_parameters 的登记范围。它是累加语义，按算子循环调用后应覆盖全部参数；漏掉某算子的 parameters() 该算子就不动。反过来，同一指针登记两次会让该参数每步更新两次。

**Q：step 之后梯度会自动清零吗？**

不会。step 只读梯度不清梯度，下一轮反向前要调 zero_grad。要梯度累积就故意不 zero_grad，累积够了再 step。

**Q：AdamW 和 Adam 在这里有什么差别？**

更新公式完全一样，差别只在权重衰减风格。decoupled_weight_decay=true 是 AdamW 的解耦衰减，false 是把 weight_decay 并进梯度的 L2 风格，与 kind 取值无关。

**Q：梯度里混了 NaN 会崩吗？**

不会。step 先把含非有限元素的参数梯度整体置零再更新。代价是该参数这一轮梯度全丢，NaN 根因还要在上游排查。

**Q：想换学习率怎么办？**

直接调 set_learning_rate，或让 [lr_scheduler.md](./lr_scheduler.md) 每 epoch 写入。learning_rate() 随时可查当前值。配置里的 learning_rate 只在构造时生效一次。
