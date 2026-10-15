# event_handler 开发手册

> 模块文件：`include/UI/Window/control/mixin/event_handler.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：控件事件处理接口，提供鼠标、键盘、文本输入回调与命中检测。
> 交叉链接：[README.md](../../README.md)、[../base.md](../base.md)、[../../core/ui_event.md](../../core/ui_event.md)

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

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [../base.md](../base.md) | 事件入口 | `control_base::handle_event` 按事件类型分发到本模块的回调 |
| [../model.md](../model.md) | 事件包装 | hover/pressed 状态机在 model 层，回调最终落到本模块 |

设计要点：默认实现全部不消费事件，只有 `on_mouse_down` 在命中 bounds 时返回 `true`；派生类按需重写。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control/mixin/event_handler.h"
```

内部引入 `core/ui_event.h`、`utils/geometry.h`。链接目标：无独立编译单元。

## 3. 类型定义

template<typename Derived> class event_handler，无数据成员，只有 CRTP 辅助 `derived()`。

## 4. API 参考

```cpp
virtual bool on_mouse_down(ui_event& e);
virtual bool on_mouse_up(ui_event& e);
virtual bool on_mouse_move(ui_event& e);
virtual bool on_mouse_enter();
virtual bool on_mouse_leave();
virtual bool on_key_down(ui_event& e);
virtual bool on_key_up(ui_event& e);
virtual bool on_text_input(ui_event& e);
virtual bool hit_test(int px, int py) const;
```

| 方法 | 默认行为 |
|---|---|
| `on_mouse_down` | `e.mouse()` 存在且 `hit_test(m->x, m->y)` 命中时返回 `true`，否则 `false` |
| 其余事件回调 | 直接返回 `false` |
| `hit_test` | `derived()->get_bounds().contains(px, py)` |

## 5. 行为详解

- 回调返回 `true` 即消费事件，上层（model、scene）不再传递给后续控件。
- `hit_test` 依赖派生类的 `get_bounds()`，CRTP 约束：Derived 必须提供该方法（`property_mixin` 已提供）。

> ⚠️ `on_mouse_enter` / `on_mouse_leave` 由 [../model.md](../model.md) 的 hover 检测触发，直接调 `control_base::handle_event` 不会触发它们。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/control/mixin/event_handler.h"
#include "UI/Window/control/mixin/property_mixin.h"

using namespace ui;
using namespace ui::control::mixin;

struct clickable : property_mixin<clickable>, event_handler<clickable> {
    bool on_mouse_up(ui_event&) override { return true; }
};

int main() {
    clickable c;
    c.set_bounds(rect(0, 0, 50, 50));
    return c.hit_test(10, 10) ? 0 : 1;
}
```

预期输出：程序返回 0。

> 示例未编译运行。

## 8. 常见问题

**鼠标移入移出怎么实现？** 重写 `on_mouse_enter` / `on_mouse_leave`，并把事件经 [../model.md](../model.md) 的 `handle_event` 分发（场景分发已满足）。
