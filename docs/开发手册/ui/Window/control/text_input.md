# text_input 开发手册

> 模块文件：`include/UI/Window/control/text_input.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：单行文本输入框，支持占位文本、密码模式、字符数上限、校验器、光标闪烁与 UTF-8 字符级编辑。
> 交叉链接：[README.md](../README.md)、[base.md](./base.md)、[clipboard.md](./clipboard.md)、[model/text_display.md](./model/text_display.md)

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
| [base.md](./base.md) | 控件基类 | 本类继承 `control_base`，重写焦点与事件 |
| [model/text_display.md](./model/text_display.md) | 多行只读展示 | 需要多行时用它 |
| [clipboard.md](./clipboard.md) | 系统剪贴板 | Ctrl+V 走 SDL 剪贴板 API |

设计要点：

1. 文本按 Unicode 字符计数与移动光标（UTF-8 字节索引由辅助函数换算），中文编辑不会切碎字符。
2. 可聚焦控件，鼠标按下获得焦点，Enter 触发提交回调。
3. 样式集中在 `text_input_style`，颜色、圆角、内边距、光标闪烁周期都可整体替换。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control/text_input.h"
```

头文件内部相对引入：

```text
text_input.h
├── ../core/ui_types.h、../core/font_manager.h、../core/ui_event.h
├── base.h
├── <SDL2/SDL.h>（Ctrl+V 取剪贴板文本）
└── <string>、<functional>、<algorithm>
```

链接目标：无独立编译单元；需要 SDL2 编译与链接环境。

## 3. 类型定义

### 3.1 UTF-8 辅助函数（文件内自由函数）

| 函数 | 签名 | 说明 |
|---|---|---|
| `utf8_char_count` | `size_t utf8_char_count(const std::string&)` | 统计 Unicode 字符数 |
| `utf8_char_to_byte_index` | `size_t utf8_char_to_byte_index(const std::string&, size_t)` | 字符索引转字节索引 |
| `utf8_char_byte_length_at` | `size_t utf8_char_byte_length_at(const std::string&, size_t)` | 指定字节处字符的字节长度 |

### 3.2 struct text_input_style

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `bg_color` | `color` | 白 | 背景 |
| `text_color` | `color` | `0x1F1F1F` | 文本 |
| `placeholder_color` | `color` | `0x9E9E9E` | 占位文本 |
| `selection_color` | `color` | `rgba(33,150,243,51)` | 选区高亮 |
| `cursor_color` | `color` | `0x2196F3` | 光标 |
| `border_color` | `color` | `0xBDBDBD` | 常态边框 |
| `focus_border_color` | `color` | `0x2196F3` | 聚焦边框 |
| `disabled_bg` / `disabled_text` | `color` | `0xF0F0F0` / `0x9E9E9E` | 禁用态 |
| `border_radius` | `int` | `4` | 圆角 |
| `padding_x` / `padding_y` | `int` | `8` / `4` | 内边距 |
| `font_size` | `int` | `16` | 字号 |
| `font_family` | `std::string` | `"default"` | 字体族名 |
| `cursor_blink_interval` | `float` | `0.5f` | 光标闪烁周期（秒） |
| `cursor_width` | `int` | `2` | 光标宽度 |

`get_effective_font()` 按 `font_family` + `font_size` 从 `font_manager` 解析字体。

### 3.3 回调类型

| 别名 | 签名 | 触发时机 |
|---|---|---|
| `change_callback` | `void(const std::string&)` | 文本变化（含 `set_text`、`clear`、编辑） |
| `submit_callback` | `void(const std::string&)` | Enter 键 |
| `validator` | `bool(const std::string&)` | `set_text` 与 `text_input` 事件时校验，返回 `false` 拒绝 |

## 4. API 参考

```cpp
text_input();
explicit text_input(const rect& bounds, const std::string& placeholder = "");
void set_text(const std::string& text);      const std::string& get_text() const;
void set_placeholder(const std::string&);    const std::string& get_placeholder() const;
void set_password_mode(bool);                bool is_password_mode() const;
void set_max_length(size_t);                 size_t get_max_length() const;
void set_read_only(bool);                    bool is_read_only() const;
void set_validator(validator);
void set_on_change(change_callback);         void set_on_submit(submit_callback);
bool is_focusable() const;                   void set_focused(bool);  bool is_focused() const;
void set_style(const text_input_style&);     const text_input_style& get_style() const;
void set_font_family(const std::string&);    void set_font_size(int);
void set_font(ui_font*);                     ui_font* get_font() const;
void clear();
void update(float delta_time);
void render(ui_renderer* renderer);
bool on_mouse_down(ui_event& e);
bool on_key_down(ui_event& e);
bool on_text_input(ui_event& e);
static control_base* create();
```

`set_text` 流程（与实现一致）：① `validator` 存在且对入参返回 `false` 时整体拒绝，文本不变；② `max_length > 0` 且字符数超限时按字符截断；③ 写入 `text_`，光标移到末尾，重置闪烁，触发 `on_change`。

## 5. 行为详解

### 5.1 键盘编辑

| 按键 | 行为 |
|---|---|
| Ctrl+V | 从 SDL 剪贴板取文本插到光标处，光标按字符数后移，触发 `on_change` |
| Backspace / Delete | 删除光标前/后一个字符，触发 `on_change` |
| Left / Right | 光标按字符移动 |
| Home / End | 光标移到开头/末尾 |
| Enter | 触发 `on_submit(text_)` |

### 5.2 渲染

- 背景与边框画圆角矩形，背景/边框 alpha 为 0 时跳过；聚焦时边框换成 `focus_border_color`。
- 文本为空且未聚焦时显示 `placeholder_`（占位色）；密码模式把每个字符替换成 `●`（U+25CF）。
- 光标只在聚焦、启用、非只读且 `cursor_visible_` 为真时绘制，位置按"光标前文本长度 × font_size × 0.6"估算。
- `update` 只在聚焦、启用、非只读时推进闪烁计时器，到 `cursor_blink_interval` 翻转可见性。

> ⚠️ Ctrl+V 粘贴不检查 `max_length`，也不过 `validator`，会直接插入整段文本。需要严格约束时在 `on_change` 里二次校验。

> ⚠️ `on_text_input` 里超过 `max_length` 的整段输入被拒绝（返回 `true` 但不插入），不是截断。拼接长文本用 `set_text`（截断路径）。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/control/text_input.h"
#include <iostream>

using namespace ui;
using namespace ui::control;

int main() {
    text_input input(rect(20, 20, 240, 32), "Enter name...");
    input.set_max_length(16);
    input.set_validator([](const std::string& s) { return s.find(' ') == std::string::npos; });
    input.set_on_submit([](const std::string& s) { /* 提交 */ });

    input.set_text("张三");
    std::cout << input.get_text() << "\n";   // 张三

    input.set_text("this text is far too long to accept");
    std::cout << input.get_text().size() << "\n";  // 截断到 16 个字符后的字节数

    input.clear();
    std::cout << input.get_text().empty() << "\n"; // 1
    return 0;
}
```

预期输出：第一行为 `张三`，第三行为 `1`（第二行是截断后 UTF-8 字节数，随内容变化）。

> 示例未编译运行。

## 8. 常见问题

**为什么输入中文会乱码？** 不会。光标与长度都按字符索引，插入点用 `utf8_char_to_byte_index` 换算成字节索引。乱码来自 `text` 字段本身不是合法 UTF-8。

**`set_font` 传的字体去哪了？** 它把 `font_family` + `font_size` + 字体注册进 `font_manager`，`get_font()` 按同样键取回（`get_effective_font`）。传 `nullptr` 无效果。
