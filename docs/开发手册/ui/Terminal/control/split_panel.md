# split_panel 开发手册

> 模块文件：`include/UI/Terminal/control/split_panel.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：分割面板 `terminal_split_panel`，把区域按比例分给两个子面板，中间画分割条，支持鼠标拖拽改比例。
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
| [widget.md](./widget.md) | 控件基类 | 子面板是任意 `terminal_widget*` |
| [container.md](./container.md) | 滚动容器 | 同为容器，本控件管分区不管滚动 |

设计要点：

1. 比例决定分界位置，钳在 `[0.1, 0.9]`。
2. 子面板用裸指针持有，不接管生命周期。
3. 渲染时把分区矩形写进子面板的 `bounds`，与 [container.md](./container.md) 的"渲染后恢复"策略不同。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/control/split_panel.h"
```

头文件内部相对引入：

```text
split_panel.h
├── widget.h        → control/widget.h（控件基类）
└── ../primitives.h → Terminal/primitives.h
```

链接目标：`mylib_ui_terminal`。

## 3. 类型定义

### 3.1 enum class split_direction

| 枚举值 | 分割条形状 | 分区结果 | 典型触发场景 |
|---|---|---|---|
| `vertical` | 竖线（默认） | 左右两栏 | 侧边栏 + 主区 |
| `horizontal` | 横线 | 上下两栏 | 编辑区 + 输出区 |

> ⚠️ 枚举名说的是分割条的形状，不是分栏方向。`vertical` 是一条竖线把区域分成左右两栏；`horizontal` 是一条横线分成上下两栏。别按"横纵布局"的直觉取值。

### 3.2 class terminal_split_panel（私有成员）

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `direction_` | `split_direction` | `vertical` | 分割条形状 |
| `split_ratio_` | `float` | `0.5` | 第一面板占比 |
| `first_` / `second_` | `terminal_widget*` | `nullptr` | 子面板裸指针 |
| `splitter_char_` | `char32_t` | `U'│'` | 竖直分割条字符 |
| `splitter_color_` | `terminal_color` | 默认色 | 自定义分割条颜色 |
| `has_custom_color_` | `bool` | `false` | 是否自定义颜色 |
| `dragging_` | `bool` | `false` | 拖拽中 |
| `drag_start_` | `int` | `0` | 拖拽起点 |
| `drag_ratio_start_` | `float` | `0.5` | 拖拽开始时的比例 |

## 4. API 参考

```cpp
void set_direction(split_direction d);
split_direction direction() const;
void set_split_ratio(float ratio);      // clamp 到 [0.1, 0.9]
float split_ratio() const;

void set_first_panel(terminal_widget* p);     // 裸指针，不接管所有权
void set_second_panel(terminal_widget* p);
terminal_widget* first_panel() const;
terminal_widget* second_panel() const;

void set_splitter_char(char32_t ch);
void set_splitter_color(terminal_color c);

void update(int delta_ms) override;     // 基类动画 + 两个子面板 update
void render(canvas& cvs) override;
bool handle_mouse(const terminal_mouse_event& m, const rect& bounds) override;  // 统一虚入口
bool handle_mouse(int x, int y, bool pressed);   // 旧三参数非虚接口，保留兼容
```

分区计算（`calculate_rects`，与实现一致）：

| 方向 | 第一面板 | 分割条 | 第二面板 |
|---|---|---|---|
| `vertical` | `{b.x, b.y, split_x - b.x, b.height}` | `{split_x, b.y, 1, b.height}` | `{split_x+1, b.y, b.x+b.width-split_x-1, b.height}` |
| `horizontal` | `{b.x, b.y, b.width, split_y - b.y}` | `{b.x, split_y, b.width, 1}` | `{b.x, split_y+1, b.width, b.y+b.height-split_y-1}` |

其中 `split_x = b.x + (int)(b.width * ratio)`，`split_y` 同理。

统一虚入口 `handle_mouse(m, bounds)` 先判启用/可见与绝对 `bounds.contains(m.x, m.y)`（`rect::contains` 半开区间）：未命中清悬浮态并返回 `false`；move 命中置 `set_hovered(true)`。随后按传入 `bounds` 二分：命中分割条或处于拖拽中 → 交旧三参数接口；否则按子面板矩形转发给 `first_->handle_mouse(m, first_rect)` 或 `second_->handle_mouse(m, second_rect)`（子面板收到的是自己的分区矩形，不是父矩形）。旧三参数 `handle_mouse(int, int, bool)` 非虚，保留兼容，返回值（与实现一致）：

| 输入 | 行为 | 返回 |
|---|---|---|
| 按下且点在分割条 | 记录起点与起始比例，进入拖拽 | `true` |
| 按下但不在分割条 | 无 | `false` |
| 拖拽中按住移动 | `ratio = clamp(起始比例 + 位移 / 总尺寸, 0.1, 0.9)` | `true` |
| 释放 | 结束拖拽 | `false` |
| 坐标不在 `bounds` 内或未启用可见 | 无 | `false` |

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| 渲染后 `first_panel()->get_bounds()` | 是分区矩形，原 bounds 被覆盖 | `render` 直接 `set_bounds` 不恢复 |
| 水平分割条的字符 | 固定 `U'─'`，`set_splitter_char` 无效 | `render_splitter` 水平分支写死字符（与实现一致） |
| 分割条颜色 | 自定义或 `pal.accent` | 与实现一致 |
| 子面板为空 | 只画分割条 | 判空跳过 |
| 拖拽时鼠标移出 `bounds` | `handle_mouse` 返回 `false`，比例停在上次值 | 入口判 `b.contains(x, y)` |

> ⚠️ `set_first_panel` / `set_second_panel` 存的是裸指针，调用方保证子面板活得比分割面板久。用 `shared_ptr` 管理时自己留一份引用。

> ⚠️ 需要保留子面板原 bounds 时，渲染前自己存一份，渲染后自行恢复。分割面板不负责还原。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/control/split_panel.h"
#include <iostream>

using namespace ui::terminal;

int main() {
    terminal_panel left, right;
    terminal_split_panel split(rect{0, 0, 20, 6});
    split.set_first_panel(&left);
    split.set_second_panel(&right);
    split.set_split_ratio(0.25f);

    canvas cvs(20, 6);
    cvs.clear();
    split.render(cvs);

    std::cout << left.get_width() << "\n";     // (int)(20*0.25)=5
    std::cout << right.get_x() << "\n";        // 5+1=6
    std::cout << right.get_width() << "\n";    // 20-5-1=14

    split.set_split_ratio(2.0f);
    std::cout << split.split_ratio() << "\n";  // 0.9
    return 0;
}
```

预期输出：

```text
5
6
14
0.9
```

## 8. 常见问题

**方向该选哪个？** 要左右分栏选 `vertical`（竖分割条），要上下分栏选 `horizontal`（横分割条）。名字指分割条形状。

**拖拽事件从哪来？** 本控件的 `handle_mouse` 不是虚函数，需要外部（事件分发层）显式调用，把鼠标按下、移动、释放三类事件都送进来。只送按下事件不会产生拖拽。
