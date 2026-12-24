# popup_menu 开发手册

> 模块文件：`include/UI/Terminal/control/popup_menu.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：弹出菜单 `terminal_popup_menu`：浮动菜单的构建、渲染、键盘导航与鼠标点选，支持分隔符与禁用项。
> 交叉链接：[../README.md](../README.md)、[widget.md](./widget.md)、[interactive_menu.md](./interactive_menu.md)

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
| [interactive_menu.md](./interactive_menu.md) | 常驻交互菜单 | 本控件是浮动弹出，位置由 `show(x, y)` 决定 |
| [widgets.md](./widgets.md) | 键码常量 `key::` | `handle_key` 使用同一批键码 |

设计要点：

1. 菜单尺寸按内容自适应：宽取文本加快捷键的最大值，高等于项数加边框。
2. 分隔符占用一行，导航时自动跳过。
3. 鼠标事件是自有非虚接口，由外部事件层转发。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/control/popup_menu.h"
```

头文件内部相对引入：

```text
popup_menu.h
└── widgets.h → control/widgets.h（键码常量 key::，见 widgets.md）
```

标准库依赖：`<vector>`、`<functional>`、`<string>`、`<algorithm>`。链接目标：`mylib_ui_terminal`。

## 3. 类型定义

### 3.1 struct popup_menu_item

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `text` | `std::string` | 空 | 显示文本 |
| `shortcut` | `std::string` | 空 | 快捷键提示，右对齐 |
| `callback` | `std::function<void()>` | 空 | 激活回调 |
| `enabled` | `bool` | `true` | 是否可激活 |
| `is_separator` | `bool` | `false` | 分隔行 |

### 3.2 class terminal_popup_menu（私有成员）

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `items_` | `std::vector<popup_menu_item>` | 空 | 菜单项 |
| `pos_x_` / `pos_y_` | `int` | `0` | 弹出位置 |
| `selected_` | `int` | `0` | 当前选中下标 |
| `visible_` | `bool` | `false` | 是否显示 |

## 4. API 参考

### 4.1 菜单构建与弹出

```cpp
void add_item(const std::string& text, std::function<void()> callback,
              const std::string& shortcut = "");
void add_separator();
void clear_items();
size_t item_count() const;

void show(int x, int y);       // 定位、选中复位到首个非分隔符项
void hide();
bool is_showing() const;
```

### 4.2 选中

```cpp
void set_selected_index(int idx);   // 仅接受 [0, item_count) 的下标
int selected_index() const;
```

### 4.3 渲染与事件

```cpp
void update(int delta_ms) override;
void render(canvas& cvs) override;
bool handle_key(int key_code) override;
bool handle_mouse(const terminal_mouse_event& m, const rect& bounds) override;  // 统一虚入口
bool handle_mouse(int x, int y, bool pressed);   // 旧三参数非虚接口，保留兼容
```

键盘（与实现一致）：

| 键 | 行为 |
|---|---|
| `key::up` / `key::down` | 上下选中，跳过分隔符 |
| `key::enter` / `key::space` | 激活当前项（回调后 `hide()`） |
| `key::esc` | 关闭 |

统一虚入口 `handle_mouse(m, bounds)` 以菜单自身矩形 `{pos_x_, pos_y_, calculate_width(), calculate_height()}` 判定命中（忽略形参 `bounds`）：wheel 与 move 均须 `x` 与 `y` 同时在菜单内才消费——菜单外滚轮不切选中、菜单外横移（同 y）不 hover 选中，返回 `false`；菜单内 wheel 按 `wheel_delta >= 0` 选上一项、否则下一项，move 命中可选项行才置悬浮并更新选中；press/double_click 交旧三参数接口。旧三参数 `handle_mouse(int, int, bool)` 非虚，保留兼容，返回值（与实现一致）：

| 点击位置 | 行为 | 返回 |
|---|---|---|
| 菜单外 | 按下时 `hide()` | `false` |
| 分隔行 | 只消费不激活 | `true` |
| 菜单项行 | 记录选中；按下时激活 | `true` |
| 边框行 | 不匹配任何项 | `true` |

渲染：单线边框（`pal.border` 前景、`pal.input_bg` 背景）；选中行 `pal.accent` 背景加 `pal.bg` 前景，禁用项 `pal.dim`；文本画在 `pos_x_ + 2`（宽限 `menu_w - 4`），快捷键按 `shortcut.size()` 字节右对齐。菜单宽 = 内容最大宽度 + 2（边框），下限 `10 + 2`；高 = 项数 + 2（与实现一致）。

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| 菜单只含分隔符时按 ↑ / ↓ | `select_next` / `select_prev` 的循环无法退出 | do-while 跳分隔符无空转保护（与实现一致） |
| 激活禁用项（Enter 或点击） | 回调不执行，但菜单照样关闭 | `activate_selected` 里 `hide()` 无条件 |
| `show` 时首项是分隔符 | 自动跳到下一个非分隔符项 | `ensure_valid_selection` |
| CJK 文本 | 菜单宽度按字节算，可能偏窄 | `calculate_width` 用 `size()` |
| 快捷键含 CJK | 右对齐位置偏左 | 同上 |
| 菜单超出画布 | 越界格被 `set_cell` 丢弃 | 画布边界裁剪 |

> ⚠️ 构建菜单时保证至少有一个非分隔符项，否则导航键会卡死循环。禁用项也要么别放，要么接受"选它就关闭菜单"的行为。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/control/popup_menu.h"
#include <iostream>

using namespace ui::terminal;

int main() {
    terminal_popup_menu menu;
    int fired = 0;
    menu.add_item("打开", [&] { ++fired; }, "Ctrl+O");
    menu.add_separator();
    menu.add_item("关闭", [&] { fired += 10; });

    menu.show(4, 2);
    std::cout << menu.is_showing() << menu.item_count() << "\n";  // 13

    menu.handle_key(key::down);      // 跳过分隔符到"关闭"
    std::cout << menu.selected_index() << "\n";                    // 2

    menu.handle_key(key::enter);     // 触发"关闭"并隐藏
    std::cout << fired << menu.is_showing() << "\n";               // 10 0
    return 0;
}
```

预期输出：

```text
13
2
100
```

## 8. 常见问题

**点击菜单外没反应？** 只有 `pressed == true` 的按下事件会关闭菜单。外部转发鼠标事件时要把按下 / 释放区分开，否则菜单关不掉。

**为什么选中项可以是分隔符？** 只有 `show` 时的初始选中和导航会跳过分隔符。`set_selected_index` 直接赋值，允许停在分隔符上，此时 Enter 不触发回调但会关闭菜单。
