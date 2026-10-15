# animation 开发手册

> 模块文件：`include/UI/Terminal/animation.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：帧驱动动画工具，提供缓动曲线 `apply_easing`、数值补间 `tween`、线性插值 `lerp` 与往返值 `ping_pong`。
> 交叉链接：[README.md](README.md)、[control/spinner.md](./control/spinner.md)、[control/mixin/animation_mixin.md](./control/mixin/animation_mixin.md)

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [旧版兼容接口](#6-旧版兼容接口)
7. [完整示例](#7-完整示例)
8. [常见问题](#8-常见问题)

## 1. 模块定位

动画推进由调用方（控件的 `update(delta_ms)`）驱动，本模块只做时间到数值的映射。分工：

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [control/mixin/animation_mixin.md](./control/mixin/animation_mixin.md) | 控件内 tween 容器 | 统一推进若干 `tween` |
| [control/spinner.md](./control/spinner.md) | 加载指示器 | 用 `ping_pong` / `tween` 做帧动画 |

设计要点：

1. 无定时器、无线程，`update` 只累加调用方传入的毫秒数。
2. 缓动函数输入输出都在 `[0,1]`，入参先 `std::clamp`。
3. `tween` 是普通结构体，字段可直接读写，状态由 `running` 与 `elapsed_ms` 表达。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/animation.h"
```

头文件内部无相对引入，依赖 `<algorithm>`（`std::clamp` / `std::max`）与 `<cmath>`（`std::pow` / `std::fmod` / `std::abs`）。链接目标：无独立编译单元，但用到 `<cmath>` 的编译单元需链接系统数学库（MSVC 无需额外设置）。

## 3. 类型定义

### 3.1 enum class easing

| 枚举值 | 含义 | 典型触发场景 |
|---|---|---|
| `linear` | 匀速 | 进度条匀速增长 |
| `ease_in` | 加速（`t²`） | 入场动画 |
| `ease_out` | 减速（`1-(1-t)²`） | 按下回弹、默认补间 |
| `ease_in_out` | 先加速后减速 | 面板滑入滑出 |
| `ease_out_back` | 减速并过冲回弹 | 弹出菜单 |
| `bounce` | 弹跳 | 提示、强调 |

### 3.2 struct tween

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `from` | `float` | `0.0f` | 起始值 |
| `to` | `float` | `0.0f` | 目标值 |
| `duration_ms` | `float` | `200.0f` | 时长（毫秒） |
| `elapsed_ms` | `float` | `0.0f` | 已耗时（毫秒） |
| `ease` | `easing` | `ease_out` | 缓动类型 |
| `running` | `bool` | `false` | 是否在运行 |

## 4. API 参考

### 4.1 缓动与插值自由函数

```cpp
inline float apply_easing(easing e, float t);
inline float lerp(float a, float b, float t);
inline float ping_pong(int elapsed_ms, float period_ms);
```

| 参数 | 说明 |
|---|---|
| `e` | 缓动类型 |
| `t` | 归一化进度，先被 `std::clamp` 到 `[0,1]` |
| `a` / `b` | 插值端点 |
| `elapsed_ms` | 已耗时（毫秒） |
| `period_ms` | 往返周期（毫秒） |

| 返回值 | 含义 |
|---|---|
| `apply_easing` | 缓动后的归一化进度 |
| `lerp` | `a + (b-a) * clamp(t,0,1)`（与实现一致） |
| `ping_pong` | `[0,1]` 区间的 0 → 1 → 0 往返值；`period_ms <= 0` 返回 `0` |

### 4.2 tween 方法

```cpp
void start(float from_value, float to_value, float duration, easing e = easing::ease_out);
void stop();
bool update(int delta_ms);
[[nodiscard]] float progress() const;
[[nodiscard]] float eased() const;
[[nodiscard]] float value() const;
```

| 参数 | 说明 |
|---|---|
| `from_value` / `to_value` | 插值端点 |
| `duration` | 时长毫秒，内部用 `std::max(1.0f, duration)` 保底 1 毫秒 |
| `e` | 缓动类型，默认 `ease_out` |
| `delta_ms` | 本帧时长毫秒 |

| 返回值 | 含义 |
|---|---|
| `update` | `true` 表示推进后仍在运行；本帧刚好结束（或本就未运行）返回 `false` |
| `progress` | 未缓动进度 `[0,1]`；`duration_ms <= 0` 时返回 `1` |
| `eased` | `apply_easing(ease, progress())` |
| `value` | `from + (to - from) * eased()` |

处理流程（`update`，与实现一致）：

1. `running == false` 直接返回 `false`，不推进时间。
2. `elapsed_ms += delta_ms`。
3. `elapsed_ms >= duration_ms` 时钳到 `duration_ms`、置 `running = false`。
4. 返回 `running`。

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| `start` 传 `duration = 0` 或负数 | 实际时长为 1 毫秒 | `std::max(1.0f, duration)` |
| `update` 结束的那一帧 | 返回 `false`（动画已结束） | 返回值取 `running` |
| `stop` 后 `value()` | 保持定格值 | 只改 `running`，不改 `elapsed_ms` |
| `update` 传负 `delta_ms` | `elapsed_ms` 回退，`progress` 被钳到 `[0,1]` | 无符号检查（与实现一致） |
| `ping_pong` 传 `period_ms = 0` | 返回 `0` | 显式判 `<= 0` |

> ⚠️ `update` 的返回值表示"调用后是否仍在运行"，不是"本帧是否有变化"。最后一帧返回 `false`，据此清理动画时不要漏掉这帧的渲染。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/animation.h"
#include <iostream>

using namespace ui::terminal;

int main() {
    tween tw;
    tw.start(0.0f, 10.0f, 100.0f, easing::linear);

    for (int i = 0; i < 3; ++i) {
        bool alive = tw.update(50);
        std::cout << alive << " " << tw.value() << "\n";
    }

    std::cout << ping_pong(250, 1000) << "\n";
    std::cout << lerp(0.0f, 8.0f, 0.5f) << "\n";
    return 0;
}
```

预期输出：

```text
1 5
0 10
0 10
0.5
4
```

## 8. 常见问题

**`tween` 结束后还能继续 `update` 吗？** 可以调用，但它返回 `false` 且不改变任何状态。要重播就再调 `start`，它会重置 `elapsed_ms` 并置 `running = true`。

**`ping_pong` 的周期该怎么取？** `period_ms` 是完整的 0 → 1 → 0 周期。呼吸灯常见的 1 秒周期传 `1000`，再按 `ping_pong(elapsed, 1000)` 的结果做颜色或亮度插值。
