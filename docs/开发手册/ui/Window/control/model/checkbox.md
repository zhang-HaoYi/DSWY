# checkbox 开发手册

> 模块文件：`include/UI/Window/control/model/checkbox.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：三态复选框（unchecked / checked / partial），带勾号动画与 `on_change` 回调。
> 交叉链接：[README.md](../../README.md)、[../base.md](../base.md)、[button.md](./button.md)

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
| [button.md](./button.md) | 点击控件 | 同一套样式基类与主题回填约定 |

设计要点：选中与部分选中是两个独立标志（`is_checked_` / `is_partial_`）；勾号出现带进度与旋转动画。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control/model/checkbox.h"
```

内部引入：`../base.h`、`layout.h`、`utils/color.h`、`core/font_manager.h`、`core/style.h`、`message/print.hpp`、`<functional>`、`<string>`。链接目标：无独立编译单元。

## 3. 类型定义

### 3.1 struct checkbox_style : public style

| 字段 | 类型 | 默认值 | 主题回填（`apply_checkbox_theme`） |
|---|---|---|---|
| `unchecked_bg` | `color` | `transparent` | `surface` |
| `checked_bg` | `color` | `transparent` | `primary` |
| `partial_bg` | `color` | `transparent` | `primary_container` |
| `hover_bg` | `color` | `transparent` | `surface_variant` |
| `check_mark_color` | `color` | `transparent` | `on_primary` |
| `border_color_unchecked` | `color` | `transparent` | `outline` |
| `box_size` | `int` | `18` | 方框边长 |

### 3.2 回调

`change_handler = std::function<void(bool checked, bool partial)>`。

## 4. API 参考

```cpp
void set_checked(bool checked);   bool is_checked() const;
void set_partial(bool partial);   bool is_partial() const;
void toggle();
void on_change(change_handler handler);
void set_style(const checkbox_style&);  checkbox_style& get_style();
void set_font_size / set_font / get_font / set_font_family(...);
void render(ui_renderer*) override;
bool on_mouse_down / on_mouse_up / on_mouse_enter / on_mouse_leave(...) override;
static control_base* create();
```

## 5. 行为详解

- `set_checked` 只在值真正变化时触发 `on_change`，同时清掉 `partial` 标志并重置勾号动画；值未变则什么都不做。
- `toggle` 的语义：`partial` 为真时变为"选中"，否则翻转 `checked`，每次调用都触发 `on_change`。
- 鼠标交互与 [button.md](./button.md) 相同：按下记录，抬起点在控件内触发切换。
- 渲染含勾号动画（`check_progress_` 进度、`check_rotation_` 旋转），`animation_speed_` 默认 6.0。

> ⚠️ `set_checked` 不触发回调的情况是"值没变"。依赖回调初始化界面的代码不要假设 `set_checked` 总会通知。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/control/model/checkbox.h"
#include <iostream>

using namespace ui;
using namespace ui::control;

int main() {
    checkbox cb;
    cb.set_bounds(rect(10, 10, 160, 24));
    cb.set_text("Enable logging");
    cb.on_change([](bool checked, bool partial) {
        std::cout << checked << partial << "\n";
    });

    cb.set_checked(true);   // 输出 10
    cb.toggle();            // 输出 00
    cb.set_partial(true);
    cb.toggle();            // partial -> checked，输出 10
    return 0;
}
```

预期输出：

```text
10
00
10
```

> 示例未编译运行。`set_partial` 本身不触发 `on_change`（实现只置标志）。

## 8. 常见问题

**三态怎么表达"部分选中"？** `set_partial(true)` 置部分选中，`is_partial()` 查询。用户点击后 `toggle` 会把 partial 归位到 checked。
