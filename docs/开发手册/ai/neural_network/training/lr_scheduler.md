# lr_scheduler

> 模块文件：include/AI/neural_network/training/lr_scheduler.h（声明）+ src/AI/neural_network/training/lr_scheduler.cpp（实现）
> 职责：按 epoch 计算学习率并写入 Optimizer，支持固定、步进、余弦、指数四种衰减与可选线性热身。
> 交叉链接：[../README.md](../README.md)、[optimizer.md](./optimizer.md)、[trainer.md](./trainer.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

LRScheduler 在训练循环里按 epoch 算出目标学习率，调用 Optimizer 的写接口落到优化器上，同时把最近一次的值记在 `current_lr_` 里供查询。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 学习率曲线计算 | 本模块 | compute_lr_ 纯函数式计算 |
| 学习率写入优化器 | 本模块调用 [optimizer.md](./optimizer.md) 的 set_learning_rate | 本模块不改优化器其他状态 |
| 调度配置 | LRSchedulerConfig | 构造时拷贝进实例 |
| 训练循环驱动 | [trainer.md](./trainer.md)、[dag_trainer.md](./dag_trainer.md) | 每 epoch 调一次 step |

⚠️ 头文件注释写"全程 mylib::result，不抛异常"，实际接口没有失败分支，也没有使用 result 类型。以代码为准，该注释列入待确认清单。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/training/lr_scheduler.h"
```

头文件引入树：

```text
lr_scheduler.h
└── #include "AI/neural_network/training/optimizer.h"   → Optimizer
```

实现文件追加引入 `<cmath>`，并用匿名命名空间常量 kPi（3.14159265358979323846f）代替平台相关的 M_PI。链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

命名空间 `AI::neural_network::training`。

| 类型 | 定义位置 | 说明 |
|---|---|---|
| LRSchedulerKind | 本模块 | 枚举，四种调度算法 |
| LRSchedulerConfig | 本模块 | 调度配置结构 |
| LRScheduler | 本模块 | 调度器类 |

### 3.1 LRSchedulerKind

| 取值 | 算法 |
|---|---|
| None | 固定学习率，不调度 |
| Step | 步进衰减，每 step_size 个 epoch 乘一次 gamma |
| Cosine | 余弦退火，从 initial_lr 平滑降到 final_lr |
| Exponential | 指数衰减，每 epoch 乘一次 gamma |

### 3.2 LRSchedulerConfig

| 字段 | 默认值 | 说明 |
|---|---|---|
| kind | LRSchedulerKind::None | 调度算法 |
| initial_lr | 1e-3f | 初始学习率 |
| final_lr | 0.0f | 余弦退火终点学习率 |
| total_epochs | 100 | 余弦退火的总 epoch 数 |
| step_size | 10 | 步进衰减步长 |
| gamma | 0.1f | 衰减因子 |
| warmup_epochs | 0 | 线性热身 epoch 数，0 表示关闭（行为与旧版完全一致） |
| warmup_initial_lr | 0.0f | 热身起始学习率，仅 warmup_epochs>0 时生效 |

## 4. API 参考

### 4.1 构造函数

```cpp
explicit LRScheduler(LRSchedulerConfig cfg);
```

| 参数 | 说明 |
|---|---|
| cfg | 调度配置，按值拷贝进 config_ |

把 `current_lr_` 初始化为 cfg.initial_lr。无失败分支。

### 4.2 step

```cpp
void step(Optimizer& opt, int epoch);
```

| 参数 | 说明 |
|---|---|
| opt | 目标优化器，写入新学习率 |
| epoch | 当前 epoch，负值按 0 处理 |

处理流程（与实现一致）：`current_lr_ = compute_lr_(epoch)`，随后 `opt.set_learning_rate(current_lr_)`。无失败分支。

### 4.3 current_lr

```cpp
float current_lr() const;
```

返回最近一次 step 计算的学习率。未调用 step 前返回 initial_lr（构造时写入）。无失败分支。

### 4.4 compute_lr_（私有）

```cpp
float compute_lr_(int epoch) const;
```

按 §5.2 的公式计算学习率，不写任何状态。仅内部调用。

## 5. 行为详解

### 5.1 错误码对照

| 接口 | 失败分支 |
|---|---|
| 构造函数 | 无 |
| step | 无 |
| current_lr | 无 |
| compute_lr_ | 无 |

本模块不返回 mylib::result，也没有异常路径。配置取值非法时不报错，按 §5.3 的防御规则取值。

### 5.2 计算公式

先算 `e_raw = max(epoch, 0)`，`warm = max(warmup_epochs, 0)`。

热身阶段（warm > 0 且 e_raw < warm）：

```text
frac = e_raw / warm
lr   = warmup_initial_lr + (initial_lr - warmup_initial_lr) * frac
```

退火阶段（其余情况），先算偏移 `e = warm > 0 ? e_raw - warm : e_raw`：

| kind | 公式 |
|---|---|
| Step | `initial_lr * gamma^(floor(e / steps))`，steps = max(step_size, 1) |
| Cosine | `final_lr + 0.5 * (initial_lr - final_lr) * (1 + cos(pi * e / denom))`，denom = max(total_epochs, 1) |
| Exponential | `initial_lr * gamma^e` |
| None / default | `initial_lr` |

衔接行为：warmup 开启时 e_raw 到达 warm 的那一刻 e=0，余弦或步进从 initial_lr 起步，与热身末段的线性插值接上。

### 5.3 参数防御

| 情况 | 处理 |
|---|---|
| epoch < 0 | 按 0 计算 |
| warmup_epochs <= 0 | 热身关闭 |
| step_size <= 0 | 步长按 1 计算 |
| total_epochs <= 0 | 余弦分母按 1 计算 |
| gamma、initial_lr、final_lr 无校验 | 原样参与运算，取值范围由调用方负责 |
| kind 为未识别枚举值 | 落 default，返回 initial_lr |

⚠️ Cosine 的 progress 不做上限钳制。epoch 超过 total_epochs（含热身偏移前的口径）后余弦值回升，学习率会重新变大，长跑训练要自行控制 epoch 范围。

### 5.4 状态与线程

实例持有 config_ 和 current_lr_ 两份状态。step 写 current_lr_，const 查询不加锁，多线程共享同一实例需要调用方自行同步。compute_lr_ 是 const 纯计算，可并行调用。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 余弦退火加热身

```cpp
#include "AI/neural_network/training/lr_scheduler.h"
#include "AI/neural_network/training/optimizer.h"

#include <cstdio>

using AI::neural_network::training::LRScheduler;
using AI::neural_network::training::LRSchedulerConfig;
using AI::neural_network::training::LRSchedulerKind;
using AI::neural_network::training::Optimizer;

void run_schedule(Optimizer& opt) {
    LRSchedulerConfig cfg;
    cfg.kind = LRSchedulerKind::Cosine;
    cfg.initial_lr = 1e-2f;
    cfg.final_lr = 1e-5f;
    cfg.total_epochs = 50;
    cfg.warmup_epochs = 5;
    cfg.warmup_initial_lr = 1e-4f;

    LRScheduler sched(cfg);
    for (int epoch = 0; epoch < 60; ++epoch) {
        sched.step(opt, epoch);
        std::printf("epoch %d lr %g\n", epoch, sched.current_lr());
    }
}
```

### 6.2 步进衰减（无热身，与旧版行为一致）

```cpp
#include "AI/neural_network/training/lr_scheduler.h"

using AI::neural_network::training::LRScheduler;
using AI::neural_network::training::LRSchedulerConfig;
using AI::neural_network::training::LRSchedulerKind;
using AI::neural_network::training::Optimizer;

float step_lr_at(Optimizer& opt, int epoch) {
    LRSchedulerConfig cfg;
    cfg.kind = LRSchedulerKind::Step;
    cfg.initial_lr = 0.1f;
    cfg.step_size = 30;
    cfg.gamma = 0.1f;

    LRScheduler sched(cfg);
    sched.step(opt, epoch);
    return sched.current_lr();
}
```

## 7. 常见问题

**Q：step 之前的 current_lr() 返回什么？**

构造时 current_lr_ 就被写成 initial_lr，所以未调用 step 也返回 initial_lr，不是 0。

**Q：热身结束后学习率会掉一下吗？**

不会。热身最后一个点的插值接近 initial_lr，退火从 e=0 起步即 initial_lr，两段衔接。热身按 e_raw < warm 判定，epoch 等于 warm 时已进入退火。

**Q：为什么负 epoch 不报错？**

compute_lr_ 对负值做 0 值防御，直接按 epoch=0 计算。本模块没有错误通道，所有非法配置都走防御取值，见 §5.3。

**Q：配置填错了会怎样？**

kind 填未识别值返回 initial_lr；step_size、total_epochs 填 0 或负数按 1 处理；gamma 和学习率不校验，填负数或离谱值会原样进公式。构造后立即用 current_lr() 核对一次初始值是低成本的自检手段。

**Q：头文件注释说"全程 mylib::result"，接口里没有 result？**

注释与代码不符。本模块三个公开接口都是 void/float，没有任何失败分支。以代码为准，注释问题已列入待确认清单。
