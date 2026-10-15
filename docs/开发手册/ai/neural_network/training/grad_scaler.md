# grad_scaler

> 模块文件：include/AI/neural_network/training/grad_scaler.h（全部方法 inline，无对应 .cpp）
> 职责：动态 loss scaler（GradScaler 式），在混合精度 P1 阶段负责梯度缩放、解除缩放与非有限值丢步降档。
> 交叉链接：[../README.md](../README.md)、[dag_trainer.md](./dag_trainer.md)、[optimizer.md](./optimizer.md)、[../basic/parameter.md](../basic/parameter.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

GradScaler 是 [dag_trainer.md](./dag_trainer.md) 训练循环的内部构件，命名空间带 internal。它只管三件事：store 前把梯度整块乘 S，backward 全部完成后除以 S 并扫非有限值，按扫描结果决定丢步或翻倍缩放系数。S 的机制与设备解耦，纯 CPU 可测。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 缩放、解除、丢步降档 | 本模块 | 状态即实例，无全局量 |
| 梯度容器 | [../basic/parameter.md](../basic/parameter.md) | core::aligned_vector<float> |
| 调用时机 | [dag_trainer.md](./dag_trainer.md) | 缩放点在 store 前，解除点在 optimizer.step 前 |
| 裁剪与 NaN 置零 | [optimizer.md](./optimizer.md) | 位于解除点之后，顺序不可换 |

两条硬约束（头文件设计注释）：

1. OFF 轨铁律：autocast=0（缺省）时 configure(enabled=false)，S≡1 恒等，缩放点与解除点全部短路，缺省路径的运算顺序与数值逐位不变。
2. 解除点必须先于 optimizer.step()：optimizer 的裁剪阈值按未缩放梯度定义，先裁剪会把 max_grad_norm 语义放大 S 倍；optimizer 内部的 NaN 置零还会毁掉非有限信号，丢步判定必须更早。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/training/grad_scaler.h"
```

头文件引入树：

```text
grad_scaler.h
├── #include "AI/neural_network/basic/parameter.h"   → Parameter / core::aligned_vector<float>
└── <cmath> <cstddef> <vector>
```

Header-only，无独立编译单元。链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

命名空间 `AI::neural_network::training::internal`。

| 类型 | 说明 |
|---|---|
| GradScaler | 动态 loss scaler，实例即状态 |

类常量：

| 常量 | 值 | 含义 |
|---|---|---|
| kDefaultInitScale | 65536.0f（2^16） | 初始 S，loss_scale_init=0 或非法时使用 |
| kDefaultGrowthInterval | 2000 | 连续健康多少步翻倍，growth_interval<=0 时使用 |
| kMaxScale | 16777216.0f（2^24） | S 增长上限 |

内部状态四元组：

| 成员 | 默认值 | 说明 |
|---|---|---|
| enabled_ | false | 总门，OFF 轨时一切短路 |
| scale_ | 1.0f | 缩放倍率 S，下限 1 |
| healthy_ | 0 | 连续健康步计数 |
| interval_ | kDefaultGrowthInterval | 增长门槛 |

## 4. API 参考

### 4.1 configure

```cpp
void configure(float loss_scale_init, int growth_interval, bool enabled) noexcept;
```

| 参数 | 说明 |
|---|---|
| loss_scale_init | 初始 S。<=0、<1 的非零值、非有限值、超过 kMaxScale 一律归一到 kDefaultInitScale |
| growth_interval | 健康步增长门槛，<=0 归一到 2000 |
| enabled | 总门。false 时 S 直接置 1.0f |

处理流程（与实现一致）：先写 enabled_ 并清零 healthy_，再按上面的规则定 scale_ 与 interval_。run 入口一次性调用，可重复调用以复位。无失败分支。

### 4.2 查询接口

```cpp
bool enabled() const noexcept;      // 总门
float scale() const noexcept;       // 当前 S，OFF 轨恒 1.0f
int healthy_steps() const noexcept; // 连续健康计数
int growth_interval() const noexcept;
```

诊断与单测观察用。无失败分支。

### 4.3 scale_buffer（缩放点，唯一）

```cpp
void scale_buffer(core::aligned_vector<float>& g) const noexcept;
void scale_buffer(float* g, std::size_t n) const noexcept;
```

| 参数 | 说明 |
|---|---|
| g | 待缩放缓冲（向量版或裸指针加长度） |
| n | 裸指针版的元素个数 |

S == 1.0f 时立即返回（OFF 轨零运算）；裸指针版对 nullptr 也直接返回。其余情况逐元素乘 S。无失败分支。

### 4.4 unscale_and_check（解除点，唯一）

```cpp
bool unscale_and_check(const std::vector<Parameter*>& params) noexcept;
```

| 参数 | 说明 |
|---|---|
| params | 全部参与训练的参数，逐个读它的 grad() |

返回值：

| 返回 | 含义 | 后续动作 |
|---|---|---|
| true | 梯度全部有限，本步健康 | 照常 optimizer.step() |
| false | 检出非有限值，本步已丢弃 | 跳过 optimizer.step()，直接 zero_grad |

enabled=false 时直接返回 true 且零触碰（调用方本就应短路）。nullptr 元素静默跳过。无失败分支。

## 5. 行为详解

### 5.1 错误码对照

| 接口 | 失败分支 |
|---|---|
| configure / 查询 / scale_buffer | 无 |
| unscale_and_check | 无错误码，用 bool 表达丢步 |

本模块不使用 mylib::result，全部接口 noexcept。

### 5.2 缩放动力学

| 事件 | S 变化 | 计数变化 |
|---|---|---|
| configure（enabled=true，初值合法） | S = loss_scale_init | healthy_ = 0 |
| configure（enabled=true，初值非法） | S = 65536.0f | healthy_ = 0 |
| configure（enabled=false） | S = 1.0f | healthy_ = 0 |
| 扫描发现非有限 | S = max(S/2, 1.0f) | healthy_ = 0，返回 false |
| 连续健康达 interval_ | S = min(S*2, kMaxScale) | healthy_ = 0，返回 true |
| 其余健康步 | 不变 | healthy_ += 1，返回 true |

ON 轨的 S 衰减到 1 后除法短路，但扫描、健康计数、翻倍保持运行，连续健康后可以从 1 重新长回 2。这个设计防止增长死锁：如果扫描也随 S==1 短路，fp16 下微梯度下溢后将永久失去缩放能力。OFF 轨不受影响，enabled=false 在调用方就整段短路。

### 5.3 调用时序

[dag_trainer.md](./dag_trainer.md) 的既定顺序：

1. 检测分支 grad_all 与非检测分支 grad_4d 在 isfinite 清洗和批均值化之后、store 之前调 scale_buffer（fp32 一遍扫）。
2. 全部 backward_once 结束后调 unscale_and_check。
3. 返回 true 才进 optimizer.step()，返回 false 直接 zero_grad。

调用方还会在两个缩放点外包 `grad_scaler.scale() != 1.0f` 的判断，在解除点外包 `grad_scaler.enabled()` 的判断，形成双层短路。

### 5.4 细节行为

| 情况 | 行为 |
|---|---|
| 除法精度 | 用 `v /= scale_` 直接除，不乘倒数，S 非 2 的幂时避免误差 |
| 两段扫描的差异 | do_divide 路径逐元素除完都检查，不提前退出；S==1 路径检出首个非有限即 break |
| 丢步时的梯度清零 | `g.assign(g.size(), 0.0f)` 保长度置零，与 Optimizer::zero_grad 同款 |
| params 里的 nullptr | 静默跳过，不置错 |
| S 下限 | 永不小于 1.0f，防止缩放语义倒挂 |
| 非有限初值 | inf 会在乘法里制造 NaN 且减半后仍是 inf，造成永久丢步死锁，configure 入口拦下归一到默认 |

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 单步训练的缩放流程

```cpp
#include "AI/neural_network/training/grad_scaler.h"

#include <vector>

using AI::neural_network::Parameter;
using AI::neural_network::core::aligned_vector;
using AI::neural_network::training::internal::GradScaler;

// 返回 false 表示本步被丢弃，调用方跳过 optimizer.step()
bool scaled_backward_step(std::vector<Parameter*>& params,
                          aligned_vector<float>& grad_all) {
    GradScaler scaler;
    scaler.configure(0.0f, 0, true);   // 0 → 默认 2^16，门槛 0 → 2000

    scaler.scale_buffer(grad_all);     // 缩放点：store 前 ×S
    // ... 其余 backward，把梯度写进各 Parameter::grad() ...

    if (!scaler.unscale_and_check(params)) {
        return false;                  // 丢本步：梯度已置零，S 已减半
    }
    return true;                       // 照常 optimizer.step()
}
```

### 6.2 OFF 轨与增长观察

```cpp
#include "AI/neural_network/training/grad_scaler.h"

using AI::neural_network::training::internal::GradScaler;

float off_track_scale() {
    GradScaler scaler;
    scaler.configure(65536.0f, 2000, false);
    return scaler.scale();             // 恒 1.0f，缩放点全部短路
}

bool watch_growth(GradScaler& scaler, int healthy_before) {
    // healthy_steps() 达 growth_interval() 的那一步会翻倍并清零
    return scaler.healthy_steps() == 0 && healthy_before >= scaler.growth_interval();
}
```

## 7. 常见问题

**Q：autocast 关闭时这套东西有开销吗？**

没有额外浮点运算。OFF 轨 S≡1，scale_buffer 的第一行就是短路返回，unscale_and_check 由调用方的 enabled() 判断整体跳过，step 路径与不接 scaler 时逐位一致。

**Q：unscale_and_check 返回 false 之后要做什么？**

跳过 optimizer.step()，调 zero_grad 进入下一轮。参数没有被更新，梯度已被置零，S 已减半（下限 1），连续健康计数清零。

**Q：S 会降到 0 或负数吗？**

不会。减半结果低于 1 就钳到 1，缩放语义保证 S >= 1。

**Q：为什么除以 S 不乘 1/S？**

S 不一定是 2 的幂，乘倒数会引入额外舍入误差，头文件明确要求直接除。

**Q：为什么必须在 optimizer.step() 之前解除缩放？**

两个原因。optimizer 的 max_grad_norm 按未缩放梯度定义，带 S 裁剪等于把阈值放大 S 倍；optimizer 开头的 NaN/inf 置零会把非有限信号抹掉，丢步和降档判定就失效了。

**Q：S 降到 1 之后还能涨回来吗？**

能。ON 轨在 S==1 时只短路除法，扫描和健康计数照常运行，连续健康满 2000 步（或配置值）后 S 从 1 翻到 2。
