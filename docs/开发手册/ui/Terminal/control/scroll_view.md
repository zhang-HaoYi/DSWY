# scroll_view 开发手册

> 模块文件：`include/UI/Terminal/control/scroll_view.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：滚动视图 `terminal_scroll_view`：内容高度驱动的垂直滚动、视口背景清理、滚动条绘制与点击定位。
> 交叉链接：[../README.md](../README.md)、[widget.md](./widget.md)、[container.md](./container.md)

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
| [container.md](./container.md) | 滚动容器（内容高度自动累计、裁剪渲染） | 本控件手动设内容高度，越界策略更宽松 |
| [list_view.md](./list_view.md) | 列表滚动 | 自带选中与滚动，一般不需要本控件包 |

设计要点：

1. 视口清理靠整块填背景色，替代画布裁剪（canvas 无原生 clip）。
2. 子控件完全落在视口外才跳过，部分越界不裁剪。
3. 滚动条在内容高度大于控件高度时出现，支持点击定位。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/control/scroll_view.h"
```

头文件内部相对引入：

```text
scroll_view.h
├── widget.h        → control/widget.h（控件基类）
└── ../primitives.h → Terminal/primitives.h
```

标准库依赖：`<algorithm>`。链接目标：`mylib_ui_terminal`。

## 3. 类型定义

### 3.1 class terminal_scroll_view（私有成员与键码常量）

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `content_height_` | `int` | `0` | 内容总高度（手动设置） |
| `scroll_y_` | `int` | `0` | 当前滚动行 |
| `show_scrollbar_` | `bool` | `true` | 是否显示滚动条 |
| `scrollbar_width_` | `int` | `1` | 滚动条宽度（1 至 3 列） |

键码常量（与 [widgets.md §3.1](./widgets.md) 同值）：`KEY_UP = 0x0100`、`KEY_DOWN = 0x0101`、`KEY_PAGE_UP = 0x0107`、`KEY_PAGE_DOWN = 0x0108`、`KEY_HOME = 0x0105`、`KEY_END = 0x0106`。

## 4. API 参考

### 4.1 滚动控制

```cpp
void set_content_height(int h);
int content_height() const;
void set_scroll_y(int y);       // clamp 到 [0, max(0, 内容高 - 控件高)]
int scroll_y() const;
void scroll_to_top();
void scroll_to_bottom();
void scroll_up(int delta = 1);
void scroll_down(int delta = 1);
void scroll_page_up();          // 上翻 bounds.height 行
void scroll_page_down();
```

### 4.2 滚动条样式

```cpp
void set_show_scrollbar(bool show);
bool show_scrollbar() const;
void set_scrollbar_width(int w);   // clamp 到 [1, 3]
int scrollbar_width() const;
```

### 4.3 渲染与事件

```cpp
void update(int delta_ms) override;
void render(canvas& cvs) override;
bool handle_key(int key_code) override;
bool handle_mouse(const terminal_mouse_event& m, const rect& bounds) override;  // 统一虚入口
bool handle_mouse(int x, int y, bool pressed);   // 旧三参数非虚接口，保留兼容
```

| 键 | 行为 |
|---|---|
| `KEY_PAGE_UP` / `KEY_PAGE_DOWN` | 上下翻一页（`bounds.height` 行） |
| `KEY_HOME` / `KEY_END` | 到顶 / 到底 |
| `KEY_UP` / `KEY_DOWN` | 上下滚 3 行 |

统一虚入口 `handle_mouse(m, bounds)` 以绝对 `bounds` 命中（`rect::contains` 半开区间）：未启用/不可见/越界时清悬浮态并返回 `false`；move 命中置 `set_hovered(true)` 并返回 `true`；wheel 命中按 `wheel_delta >= 0` 上滚 3 行、否则下滚 3 行并返回 `true`；press/double_click 交旧三参数接口。旧三参数 `handle_mouse(int, int, bool)` 非虚，保留兼容。

| 鼠标（旧三参数接口） | 行为 | 返回 |
|---|---|---|
| 点击滚动条列（`x >= b.x + b.width - scrollbar_width_`） | 按 `y` 在控件内的比例定位到 `ratio * content_height_` | `true` |
| 点击内容区 | 不消费 | `false` |
| 未启用 / 不可见 / 越界 | 不消费 | `false` |

处理流程（`render`，与实现一致）：

1. 视口宽 `b.width - (show_scrollbar_ ? scrollbar_width_ : 0)`，`<= 0` 直接返回。
2. 视口整块填 `pal.bg`（前景 `pal.fg`），清掉上一帧残留。
3. 逐个可见子控件：`render_y = cb.y - scroll_y_`，完全在视口上方或下方的跳过；其余把 `bounds` 改成 `{viewport.x + cb.x, render_y, cb.width, cb.height}` 后渲染（不恢复原 bounds）。
4. `show_scrollbar_` 且 `content_height_ > b.height` 时画滚动条：轨道 `│`（`pal.dim`）、滑块 `█`（`pal.accent`），滑块高 `max(1, 控件高 * 控件高 / 内容高)`，位置按 `scroll_y_ / max(1, 内容高 - 控件高)` 比例。

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| 子控件 y 坐标语义 | 屏幕绝对行减滚动量，不加容器 `b.y` | `render_y = cb.y - scroll_y_`（与实现一致） |
| 子控件部分越界 | 不裁剪，整块照画 | 只跳过完全在视口外的控件 |
| 渲染后子控件 `bounds` | 是改写后的渲染矩形 | 不恢复 |
| `set_content_height` 小于控件高 | 不出滚动条，滚动量为 0 | 比例与 clamp 逻辑 |
| 点击滚动条顶端 | 跳到接近 0 的位置 | `ratio = (y - b.y) / b.height` |

> ⚠️ 与 [container.md](./container.md) 不同，本视图把子控件 `cb.y` 当屏幕绝对行（减滚动量后直接使用）。子控件的 y 想要相对容器摆放时，先自己加上容器 `bounds.y`。

> ⚠️ 部分越界的子控件不会被裁剪。子控件的 `render` 必须自行按 `bounds` 限制绘制范围，否则内容会画到视口外。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/control/scroll_view.h"
#include <iostream>

using namespace ui::terminal;

int main() {
    auto view = std::make_shared<terminal_scroll_view>(rect{0, 0, 20, 5});
    view->set_content_height(50);

    std::cout << view->scroll_y() << "\n";        // 0
    view->handle_key(0x0108);                     // Page Down
    std::cout << view->scroll_y() << "\n";        // 5

    view->handle_key(0x0106);                     // End
    std::cout << view->scroll_y() << "\n";        // 45

    view->set_scrollbar_width(9);
    std::cout << view->scrollbar_width() << "\n"; // 3
    return 0;
}
```

预期输出：

```text
0
5
45
3
```

## 8. 常见问题

**内容高度怎么算？** 本控件不自动累计，调用方自己算好行数 `set_content_height`。子控件布局总高度未知时用 [container.md](./container.md)，它在渲染时累计。

**点击滚动条为什么按比例跳而不是拖滑块？** 实现是单次点击定位，没有拖拽状态。要拖拽得自己在 `handle_mouse` 外层记录按下状态并连续调 `set_scroll_y`。
