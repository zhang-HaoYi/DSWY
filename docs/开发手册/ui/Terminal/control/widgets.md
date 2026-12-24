# widgets 开发手册

> 模块文件：`include/UI/Terminal/control/widgets.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：10 个常用终端控件（label / button / checkbox / progress_bar / slider / dropdown / status_bar / text_input / list_view / tree_view）与统一键码命名空间 `key`。
> 交叉链接：[../README.md](../README.md)、[widget.md](./widget.md)、[control.md](./control.md)、[../../terminal_ui.md](../../terminal_ui.md)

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

全部控件继承 [widget.md](./widget.md) 的 `terminal_widget`，属性命名与 Window 对齐，颜色统一从主题解析，动画用 [../../animation.md](../../animation.md) 的 `tween`。

| 控件 | 交互键 | 动画 |
|---|---|---|
| `terminal_label` | 无（不可聚焦） | 无 |
| `terminal_button` | Enter / Space | 按下 90ms |
| `terminal_checkbox` | Enter / Space | 勾选 150ms |
| `terminal_progress_bar` | 无（不可聚焦） | 数值 200ms |
| `terminal_slider` | ←/→/Home/End | 数值 150ms |
| `terminal_dropdown` | ↑/↓/Enter/Space/Esc | 展开 120ms |
| `terminal_status_bar` | 无（不可聚焦） | 无 |
| `terminal_text_input` | 方向键 / 编辑键 / 可打印字符 | 光标闪烁 500ms |
| `terminal_list_view` | 转发 `list_view` | 无 |
| `terminal_tree_view` | 转发 `tree_view_terminal` | 无 |

T10A 起 `terminal_button` / `terminal_checkbox` / `terminal_slider` / `terminal_dropdown` / `terminal_text_input` / `terminal_list_view` 均覆写统一 `handle_mouse(const terminal_mouse_event&, const rect&)`：点击触发对应动作、move 驱动悬浮高亮、`slider` 额外消费滚轮。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/control/widgets.h"
```

头文件内部相对引入：

```text
widgets.h
├── widget.h              → control/widget.h（控件基类）
├── list_view.h           → control/list_view.h（列表内核，见 list_view.md）
├── tree_view_terminal.h  → control/tree_view_terminal.h（树内核，见 tree_view_terminal.md）
└── ../terminal_ui.h      → Terminal/terminal_ui.h（键码来源）
```

标准库依赖：`<string>`、`<vector>`、`<functional>`、`<algorithm>`。链接目标：`mylib_ui_terminal`。

## 3. 类型定义

### 3.1 namespace key（键码常量）

| 常量 | 值 | 常量 | 值 |
|---|---|---|---|
| `key::up` | `0x0100` | `key::down` | `0x0101` |
| `key::left` | `0x0102` | `key::right` | `0x0103` |
| `key::delete_` | `0x0104` | `key::home` | `0x0105` |
| `key::end_` | `0x0106` | `key::page_up` | `0x0107` |
| `key::page_down` | `0x0108` | `key::enter` | `'\r'` |
| `key::esc` | `'\x1b'` | `key::backspace` | `'\b'` |
| `key::tab` | `'\t'` | `key::space` | `' '` |

数值与 [../../terminal_ui.md §3.4](../../terminal_ui.md) 的 `translate_key` 输出一致。

### 3.2 控件私有字段

| 控件 | 字段（类型 / 默认值） |
|---|---|
| `terminal_label` | `h_align_`（`left`）、`multiline_`（`false`）、`flags_`（`none`） |
| `terminal_button` | `on_click_`、`pressed_`（`false`）、`press_tween_` |
| `terminal_checkbox` | `checked_`（`false`）、`on_change_`、`check_tween_` |
| `terminal_progress_bar` | `target_progress_`（`0`）、`display_progress_`（`0`）、`show_percent_`（`true`）、`value_tween_` |
| `terminal_slider` | `min_`（`0`）、`max_`（`100`）、`step_`（`1`）、`value_` / `display_value_`（`0`）、`on_change_`、`value_tween_` |
| `terminal_dropdown` | `options_`、`selected_`（`0`）、`highlight_`（`0`）、`open_`（`false`）、`on_change_`、`open_tween_` |
| `terminal_status_bar` | 无自有状态 |
| `terminal_text_input` | `value_`、`placeholder_`、`cursor_`（`0`）、`scroll_`（`0`）、`password_`（`false`）、`blink_on_`（`true`）、`blink_ms_`（`0`）、`on_change_`、`on_submit_` |
| `terminal_list_view` | `inner_`（`list_view`） |
| `terminal_tree_view` | `inner_`（`tree_view_terminal`） |

## 4. API 参考

### 4.1 terminal_label

```cpp
void set_h_align(horizontal_align a);   // 默认 left
void set_multiline(bool m);              // 默认 false
void set_flags(cell_flags f);            // 默认 none
void render(canvas& cvs) override;
```

单行模式用 `draw_aligned_text`（垂直居中），多行模式用 `draw_multiline_text`。自定义文本色 / 背景色未设置时回退主题 `pal.fg` / `pal.bg`；背景非透明时先铺满区域。

### 4.2 terminal_button

```cpp
void set_on_click(std::function<void()> cb);
void set_pressed(bool p);
bool is_pressed() const;
void update(int delta_ms) override;
void render(canvas& cvs) override;
bool is_focusable() const override;      // true
bool handle_key(int key_code) override;
void trigger();
```

| 返回值 | 含义 |
|---|---|
| `handle_key` | Enter / Space 触发 `trigger()` 返回 `true`；未启用返回 `false` |
| `trigger` | 无返回值；未启用直接返回 |

`render` 默认背景 `pal.accent`，禁用时前景 `pal.dim`、背景 `pal.input_bg`；按下（`pressed_` 或补间值 `> 0.5`）时绘制区整体下移一行，并以按下态调 `primitives::draw_button`（与实现一致）。`trigger()` 启动 90ms `ease_in_out` 补间后调 `on_click_`。

### 4.3 terminal_checkbox

```cpp
void set_checked(bool c);                 // 启动 150ms 勾选动画
bool is_checked() const;
void toggle();                            // 翻转并回调 on_change
void set_on_change(std::function<void(bool)> cb);
bool is_focusable() const override;       // true
bool handle_key(int key_code) override;   // Enter / Space → toggle
```

勾选框画在 `(b.x, b.y + b.height / 2)`，字符 `☑` / `☐`；标签为 `" " + get_text()` 画在 `x + 2`，宽度限 `b.width - 2`。焦点态用 `pal.accent` 上色。勾选完成判定 `checked_ || check_tween_.value() > 0.5`（与实现一致）。

### 4.4 terminal_progress_bar

```cpp
void set_progress(float p);        // clamp 到 [0,1]
float progress() const;            // 返回目标值 target_progress_
void set_show_percent(bool s);     // 默认 true
void update(int delta_ms) override;
void render(canvas& cvs) override;
```

`set_progress` 在动画空闲时以当前显示值为起点启动 200ms `ease_out` 补间；动画进行中则改写 `to` 并把 `elapsed_ms` 归零重新追赶（与实现一致）。绘制调用 `primitives::draw_progress_bar`（`pal.accent` / `pal.dim` / `pal.fg`）。

### 4.5 terminal_slider

```cpp
void set_range(float min, float max, float step = 1.0f);  // step 下限 0.001
void set_value(float v);          // clamp 到 [min,max]，回调 on_change
float value() const;
void set_on_change(std::function<void(float)> cb);
bool is_focusable() const override;      // true
bool handle_key(int key_code) override;
```

按键：`left` / `right` 按 `step_` 增减，`home` 到 `min_`，`end_` 到 `max_`，其余返回 `false`。渲染：轨道 `─`（`pal.dim`）、已填充 `━`（`pal.accent`）、滑块 `█`（聚焦）或 `●`，数值文本（整数化）画在轨道上一行。

### 4.6 terminal_dropdown

```cpp
void set_options(const std::vector<std::string>& opts);
const std::vector<std::string>& options() const;
void set_selected_index(int idx);          // 选项非空时 clamp，回调 on_change
int selected_index() const;
std::string selected_text() const;         // 越界返回 ""
void set_open(bool o);                     // 启动 120ms 展开动画
bool is_open() const;
void set_on_change(std::function<void(int)> cb);
bool is_focusable() const override;        // true
bool handle_key(int key_code) override;
```

按键（与实现一致）：

| 状态 | 键 | 行为 |
|---|---|---|
| 收起 | Enter / Space | `highlight_ = max(0, selected_)` 后展开 |
| 收起 | ↑ / ↓ | `set_selected_index(selected_ ∓ 1)` |
| 展开 | ↑ / ↓ | 移动 `highlight_`（下限 0，上限 `size()-1`） |
| 展开 | Enter / Space | `set_selected_index(highlight_)` 并收起 |
| 展开 | Esc | 收起 |

展开列表从 `b.y + b.height` 起向下画，行数 `int(open_tween_.value() * list_h) + 1`（钳到 `[1, list_h]`），行数上限受 `start_y + i < 120` 约束（与实现一致）。选中行用 `pal.accent` 背景加 `pal.bg` 前景。

### 4.7 terminal_status_bar

```cpp
void render(canvas& cvs) override;
```

只渲染：整行铺背景（默认 `pal.dim`），文本画在 `(b.x + 1, b.y)`，宽度限 `b.width - 2`。不可聚焦，无按键处理。

### 4.8 terminal_text_input

```cpp
void set_placeholder(const std::string& p);
const std::string& placeholder() const;
void set_value(const std::string& v);      // 光标移到末尾，回调 on_change
const std::string& value() const;
const std::string& get_text() const override;
void set_text(const std::string& v) override;   // 等价 set_value
void set_password_mode(bool p);
void set_on_change(std::function<void(const std::string&)> cb);
void set_on_submit(std::function<void(const std::string&)> cb);
bool is_focusable() const override;        // true
bool handle_key(int key_code) override;
```

按键（与实现一致）：`left` / `right` 移动光标，`home` / `end_` 到两端，`backspace` 删前一字符，`delete_` 删后一字符，`enter` 调 `on_submit_(value_)`，`32 ≤ key < 127` 或 `0x100 ≤ key < 0x110000` 插入字符并调 `on_change_`；非文本键码先被排除，不是字符，按未知键返回 `false`——排除条件为 `terminal_ui_manager::is_non_text_key`，覆盖 Ctrl 组合键码页（`kCtrlKeyBase` 起的 `0x20` 区间，即 `0x0200`-`0x021F`）与鼠标语义码页（`0x0300`-`0x03FF`）（规则见 [terminal_ui.md §3.4.1](../terminal_ui.md)、[§3.4.2](../terminal_ui.md)）。

渲染：整块铺 `pal.input_bg`；密码模式把显示文本替换为等长 `*`；值为空且有占位符时显示占位符；按光标位置维护 `scroll_` 实现水平滚动；聚焦且闪烁点亮起时在光标列画 `_`（光标在字符间）或 `▏`（末尾）。

### 4.9 terminal_list_view / terminal_tree_view

```cpp
list_view& inner();                        // 及 const 重载
void add_item(const list_view_item& item);
void add_items(const std::vector<list_view_item>& items);
void clear_items();
int selected_id() const;

tree_view_terminal& inner();               // 及 const 重载
void add_node(const tree_view_node& node);
void add_nodes(const std::vector<tree_view_node>& nodes);
void clear_nodes();
```

两者均为包装类：`render` 调 `inner_.render(cvs, get_bounds())`，`handle_key` 原样转发（未启用时返回 `false`），可聚焦。内核行为见 [list_view.md](./list_view.md) 与 [tree_view_terminal.md](./tree_view_terminal.md)。

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| `terminal_text_input` 插入 `key >= 0x100` | 经 `insert(pos, 1, (char)key)` 截断为单字节写入；Ctrl 键码页 `0x0200`-`0x021F` 与鼠标语义码页 `0x0300`-`0x03FF` 已在插入前排除，不写入 | `std::string::insert` 重载，`char32_t` 隐转 `char`（与实现一致） |
| `terminal_text_input` 含中文 | 光标 / 滚动按字节计，显示列按字符宽，二者不对齐 | `cursor_` 是字节下标 |
| `terminal_dropdown` 空选项时按 ↓ | `highlight_` 被置为 `-1` | `min(size()-1, ...)` 中 `size()` 为 0 |
| `terminal_slider` 宽度 `< 2` | 不渲染 | `track_w < 2` 直接返回 |
| `terminal_slider` 数值文本 | 画在轨道上一行，不保证落在 `bounds` 内 | `track_y - 1` 无边界判断 |
| `terminal_progress_bar` 连续 `set_progress` | 动画进行中改目标并重置计时 | 与实现一致 |
| `terminal_button` 禁用时按键 | 返回 `false`，`trigger()` 也是空操作 | 入口判 `is_enabled()` |

> ⚠️ `terminal_text_input::handle_key` 的插入路径按字节写 `std::string`。ASCII 输入没问题；中文、emoji 需要走 `set_value` 由外部提供 UTF-8 串，或换用 [text_input.md](./text_input.md) 的独立文本输入控件（它按 UTF-8 解析）。

> ⚠️ 展开中的 `terminal_dropdown` 会直接向下方画出选项，没有遮罩也没有裁剪。确认下方区域留给它，或收起后再渲染其他控件。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/control/widgets.h"
#include <iostream>

using namespace ui::terminal;

int main() {
    terminal_button btn(rect{0, 0, 10, 1});
    int clicks = 0;
    btn.set_on_click([&] { ++clicks; });
    btn.handle_key(key::enter);
    std::cout << clicks << "\n";

    terminal_progress_bar bar(rect{0, 2, 10, 1});
    bar.set_progress(0.25f);
    std::cout << bar.progress() << "\n";

    terminal_slider slider(rect{0, 4, 10, 1});
    slider.set_range(0, 10, 2);
    slider.set_value(5);
    slider.handle_key(key::right);
    std::cout << slider.value() << "\n";

    terminal_text_input input(rect{0, 6, 10, 1});
    input.handle_key('A');
    std::cout << input.value() << "\n";
    return 0;
}
```

预期输出：

```text
1
0.25
7
A
```

## 8. 常见问题

**`key::` 常量和 `terminal_ui_manager` 的键码是什么关系？** 同一套数值。`translate_key` 产生的是裸 `int`，`key::` 只是给它们起了名字，直接比较即可。

**`terminal_text_input` 的 `get_text` 与 `value` 一样吗？** 一样，都返回 `value_`。`set_text` 等价 `set_value`，会把光标移到末尾并触发 `on_change`。

**包装类为什么要暴露 `inner()`？** `list_view` / `tree_view_terminal` 的内核配置（列宽、节点样式等）不在包装类的对齐 API 里，经 `inner()` 直接访问。