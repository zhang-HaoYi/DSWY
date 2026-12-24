# container 开发手册

> 模块文件：`include/UI/Terminal/control/container.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：通用容器 `terminal_container`：无边框无标题，带滚动偏移、子控件裁剪渲染与滚动条。
> 交叉链接：[../README.md](../README.md)、[widget.md](./widget.md)、[scroll_view.md](./scroll_view.md)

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
| [widget.md](./widget.md) | `terminal_panel`（边框 + 标题 + 线性布局） | 本容器专注滚动与裁剪 |
| [scroll_view.md](./scroll_view.md) | 滚动视图 | 同类场景的另一种实现 |

设计要点：

1. 子控件按"容器顶 + 累计高度 + 子控件自身 y"摆放，渲染时裁剪进可视区。
2. 渲染子控件前临时改写其 `bounds` 为裁剪矩形，渲染后恢复，不污染外部状态。
3. 内容高度由渲染时累计的子控件高度得出，滚动条按内容高度与可视高度比例绘制。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/control/container.h"
```

头文件内部相对引入：

```text
container.h
├── widget.h       → control/widget.h（控件基类）
└── ../primitives.h → Terminal/primitives.h
```

标准库依赖：`<algorithm>`。链接目标：`mylib_ui_terminal`。

## 3. 类型定义

### 3.1 class terminal_container（私有成员）

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `scroll_y_` | `int` | `0` | 垂直滚动偏移 |
| `content_height_` | `int` | `0` | 内容高度（渲染时累计） |
| `has_custom_bg_` | `bool` | `false` | 是否自定义背景 |
| `bg_color_` | `terminal_color` | `default_color()` | 自定义背景色 |

## 4. API 参考

### 4.1 滚动

```cpp
void set_scroll_offset(int y);      // 负值取 0，并 clamp 到最大滚动
int scroll_offset() const;
void scroll_up(int delta = 1);
void scroll_down(int delta = 1);    // clamp 到最大滚动
void scroll_to_top();
void scroll_to_bottom();            // content_height_ - 可视高度，下限 0
void set_content_height(int h);     // 手动设置内容高度并 clamp
int content_height() const;
bool needs_scrollbar() const;       // content_height_ > 可视高度
```

最大滚动量为 `max(0, content_height_ - get_bounds().height)`（`clamp_scroll`，与实现一致）。

### 4.2 背景

```cpp
void set_bg_color(terminal_color c);   // 同时置 has_custom_bg_
void reset_bg_color();                 // 回退主题 pal.bg
```

### 4.3 更新、渲染与事件

```cpp
void update(int delta_ms) override;    // 基类动画 + 逐个子控件 update
void render(canvas& cvs) override;
bool handle_mouse(const terminal_mouse_event& m, const rect& bounds) override;  // 统一虚入口
bool handle_mouse(int x, int y, bool pressed);   // 旧三参数非虚接口，保留兼容
bool handle_key(int key) override;
```

| 返回值 | 含义 |
|---|---|
| 统一 `handle_mouse(m, bounds)` | 命中绝对 `bounds` 后 move 置悬浮态并返回 `true`；wheel 按 `wheel_delta >= 0` 上滚 3 行、否则下滚 3 行并返回 `true`；press/double_click 交旧三参数接口；未启用/不可见/越界清悬浮态并返回 `false` |
| 旧 `handle_mouse(int, int, bool)` | 坐标在 `bounds` 内且 `pressed` 时 `scroll_down(3)` 并返回 `true`；其余 `false` |
| `handle_key` | `0x0107` PageUp 上翻一页、`0x0108` PageDown 下翻一页、`0x0105` Home 到顶、`0x0106` End 到底，命中返回 `true`；未启用或未命中 `false` |

一页 = `max(1, bounds.height - 1)`。

处理流程（`render`，与实现一致）：

1. 不可见或 `bounds` 为空直接返回；铺背景（自定义或 `pal.bg`，字符前景 `pal.fg`）。
2. 重置 `content_height_ = 0`，`child_y = b.y - scroll_y_`，逐个可见且非空子控件：
   - 渲染位置 `render_x = b.x + cb.x`、`render_y = child_y + cb.y`；
   - 纵向裁剪进 `[b.y, b.y + b.height)`；横向裁剪进 `[b.x, max_x)`，其中需要滚动条时 `max_x = b.x + b.width - 1`；
   - 裁剪后仍可见则临时 `set_bounds(渲染矩形)` → `render` → 恢复原 `bounds`；
   - `child_y += cb.height`，`content_height_ += cb.height`。
3. `needs_scrollbar()` 时在最右列画滚动条：轨道 `│`（`pal.dim`），滑块 `█`（`pal.accent`），滑块高度 `max(1, 可视高 * 可视高 / 内容高)`，位置按滚动比例。

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| 子控件 `cb.y` 非 0 | 叠加在累计高度上 | `render_y = child_y + cb.y`（与实现一致） |
| 隐藏的子控件 | 不渲染也不计入内容高度 | 循环内 `is_visible` 判断 |
| `content_height_` 的来源 | 每次渲染重算累计，`set_content_height` 的手动值被覆盖 | `render` 开头置 0 |
| 滚动条滑块高度 | `scrollbar_h * b.height / content_height_`，下限 1 | `render_scrollbar` |
| 点击容器任意位置 | 下滚 3 行 | `handle_mouse` 简单实现 |
| Tab 导航 | 不会聚焦到本控件 | 未覆写 `is_focusable`，默认 `false`（与实现一致） |

> ⚠️ 本容器不参与 Tab 焦点导航，`handle_key` 需要由外部直接调用（比如焦点管理器把它当辅助目标）。想让滚动区可聚焦，继承并覆写 `is_focusable()` 返回 `true`。

> ⚠️ `set_content_height` 只是给外部一个预设入口，一旦发生渲染，内容高度按子控件累计值重算。没有子控件却要显示滚动量时，别依赖手动值。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/control/container.h"
#include <iostream>

using namespace ui::terminal;

int main() {
    auto box = std::make_shared<terminal_container>(rect{0, 0, 20, 5});
    for (int i = 0; i < 8; ++i) {
        auto row = std::make_shared<terminal_panel>(rect{0, i * 2, 10, 2});
        row->set_show_border(false);
        box->add_child(row);
    }

    canvas cvs(20, 5);
    cvs.clear();
    box->render(cvs);
    std::cout << box->content_height() << "\n";   // 8 行 * 2 = 16
    std::cout << box->needs_scrollbar() << "\n";  // 1

    box->scroll_to_bottom();
    std::cout << box->scroll_offset() << "\n";    // 16 - 5 = 11
    std::cout << (box->handle_key(0x0105) && box->scroll_offset() == 0) << "\n";
    return 0;
}
```

预期输出：

```text
16
1
11
1
```

## 8. 常见问题

**子控件的坐标是相对的吗？** 是。`cb.x` / `cb.y` 会叠加容器原点与滚动偏移。想让某个子控件固定在内容顶部，把它的 `y` 设 0。

**为什么渲染后子控件的 bounds 没变？** 容器在渲染时临时改写、渲染后恢复原值。需要知道实际绘制位置，自己按滚动偏移计算。
