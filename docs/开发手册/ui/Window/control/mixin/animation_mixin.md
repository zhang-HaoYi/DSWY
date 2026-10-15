# animation_mixin 模块手册

> 模块文件：`include/UI/Window/control/mixin/animation_mixin.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：控件动画系统，按需创建动画管理器并驱动其更新。
> 交叉链接：[README.md](../../README.md)、[../../core/animation.md](../../core/animation.md)、[../base.md](../base.md)

> ⚠️ 使用前须知（以下均经源码逐条核验）
> 1. `animations()` 首次调用才创建 `animation_manager`，没调用过它时 `update_animation()` 直接空转，无动画的控件不占内存。
> 2. `has_animations()` 的语义是「存在活动补间」（管理器存在且 `has_active_tweens()` 为 true），返回 false 不代表没创建过管理器。
> 3. `get_animations()` 只查询不创建，管理器不存在时返回 `nullptr`；`animations()` 非 const，const 控件只能走 `get_animations()`。
> 4. `update_animation(float delta_time)` 是虚函数，派生类可覆盖；时间单位以 [core/animation.md](../../core/animation.md) 的 `update` 约定为准。

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [../../core/animation.md](../../core/animation.md) | 动画与补间 | 本模块持有 `animation::animation_manager` |
| [../base.md](../base.md) | 帧更新 | `control_base::update` 转发 `update_animation` |

设计要点：无动画的控件不分配管理器内存，首次调用 `animations()` 才创建。

## 2 引入方式与依赖

```cpp
#include "UI/Window/control/mixin/animation_mixin.h"
```

内部引入 `core/animation.h`、`<memory>`。链接目标：无独立编译单元。

## 3 类型定义

### 3.1 template<typename Derived> class animation_mixin

| 成员 | 类型 | 说明 |
|---|---|---|
| `anim_manager_` | `std::unique_ptr<animation::animation_manager>` | 动画管理器，按需创建 |

## 4 API 参考

```cpp
virtual void update_animation(float delta_time);
animation::animation_manager& animations();
bool has_animations() const;
const animation::animation_manager* get_animations() const;
```

| 方法 | 行为 |
|---|---|
| `update_animation` | 管理器存在时推进其更新；未创建时无操作 |
| `animations()` | 首次调用创建管理器并返回引用 |
| `has_animations()` | 只查询，不创建 |
| `get_animations()` | 只查询，未创建时返回 `nullptr` |

## 5 行为详解

- `control_base::update` 默认只调 `update_animation`。控件需要额外逐帧逻辑时重写 `update` 并调用基类实现。
- 动画本身（补间、缓动）的 API 见 [../../core/animation.md](../../core/animation.md)。

## 6 旧版兼容接口

无。

## 7 完整示例

```cpp
#include "UI/Window/control/mixin/animation_mixin.h"

using namespace ui::control::mixin;

struct anim : animation_mixin<anim> {};

int main() {
    anim a;
    bool before = a.has_animations();     // false，未分配
    auto& mgr = a.animations();           // 首次创建
    a.update_animation(16.0f);
    return (before == false && a.has_animations() == true) ? 0 : 1;
}
```

预期输出：程序返回 0。

> 示例未编译运行。

## 8 常见问题

**`animations()` 有性能开销吗？** 首次调用有一次 `unique_ptr` 分配，之后是直接引用。只读判断用 `has_animations()` 避免意外创建。
