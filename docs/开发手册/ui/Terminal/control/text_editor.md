# text_editor 开发手册

> 模块文件：`include/UI/Terminal/control/text_editor.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：多行文本编辑器 `terminal_text_editor`：行存储、光标编辑、行号与按字符的简易语法高亮。
> 交叉链接：[../README.md](../README.md)、[widget.md](./widget.md)、[text_input.md](./text_input.md)、[code_renderer.md](./code_renderer.md)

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
| [code_renderer.md](./code_renderer.md) | 只读代码展示 | 本控件可编辑 |
| [text_input.md](./text_input.md) | 单行输入 | 本控件多行 |

设计要点：

1. 文本按行存 `std::vector<std::string>`，光标是 `(cursor_y_, cursor_x_)` 的行列坐标。
2. 语法高亮按单字符判定：引号、`#`、数字、关键字起始段上色。
3. 内部持有一个 `terminal_scroll_view` 管滚动行号，但渲染路径实际不产生滚动（见 §5）。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/control/text_editor.h"
```

头文件内部相对引入：

```text
text_editor.h
├── widget.h        → control/widget.h（控件基类）
├── scroll_view.h   → control/scroll_view.h（内部滚动视图）
└── ../primitives.h → Terminal/primitives.h
```

标准库依赖：`<vector>`、`<string>`、`<sstream>`、`<cctype>`。链接目标：`mylib_ui_terminal`。

## 3. 类型定义

### 3.1 enum class highlight_language

| 枚举值 | 含义 | 高亮行为 |
|---|---|---|
| `none` | 不高亮（默认） | 全部 `pal.fg` |
| `cpp` | C++ | 同一套字符级规则 |
| `python` | Python | 同一套字符级规则 |
| `javascript` | JavaScript | 同一套字符级规则 |

三个非 none 取值走同一实现（与实现一致）。

### 3.2 class terminal_text_editor（私有成员）

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `lines_` | `std::vector<std::string>` | `{""}` | 行文本 |
| `cursor_x_` / `cursor_y_` | `int` | `0` / `0` | 光标列（字节）、行 |
| `scroll_` | `terminal_scroll_view` | 内部对象 | 提供 `scroll_y()` 与内容高度 |
| `highlight_lang_` | `highlight_language` | `none` | 高亮语言 |
| `show_line_numbers_` | `bool` | `true` | 显示行号 |
| `read_only_` | `bool` | `false` | 只读 |

## 4. API 参考

### 4.1 文本与选项

```cpp
void set_text(const std::string& text);        // 按 '\n' 切行，光标归零
std::string get_text_content() const;          // 用 '\n' 重新拼接
const std::vector<std::string>& lines() const;
void set_highlight_language(highlight_language lang);
highlight_language get_highlight_language() const;
void set_show_line_numbers(bool show);
void set_read_only(bool ro);
```

### 4.2 渲染与按键

```cpp
void update(int delta_ms) override;    // 内部 scroll_ 设内容高度并推进
void render(canvas& cvs) override;
bool handle_key(int key_code) override;
```

按键映射（与实现一致）：

| 键 | 行为 |
|---|---|
| `0x0100` / `0x0101` | 上下移动，列号钳到行尾 |
| `0x0102` / `0x0103` | 左右移动；行首再按左跳上一行行尾，行尾再按右跳下一行行首 |
| `0x0105` / `0x0106` | Home 到行首 / End 到行尾 |
| `'\r'` | 在光标处拆行 |
| `'\b'` / `0x0104` | 向前 / 向后删除，行首或行尾时合并上下行 |
| `'\t'` | 插入 4 个空格 |
| `32 ≤ key < 127` | 插入对应 ASCII 字符 |

只读或未启用时 `handle_key` 返回 `false`（与实现一致）。

处理流程（`render`，与实现一致）：

1. 铺 `pal.input_bg` 背景。
2. 行号占 4 列（3 位数字加 1 空位，仅 `show_line_numbers_` 时），正文宽 `b.width - 4`。
3. 从 `scroll_.scroll_y()` 起画 `b.height` 行；每字符按 `highlight_char` 取色写格。
4. 聚焦且非只读时画光标（字符反色：前景 `pal.bg`、背景 `pal.accent`）。
5. 调 `scroll_.render(cvs)`。

### 4.3 高亮规则（`highlight_char`，与实现一致）

| 条件 | 颜色 |
|---|---|
| `highlight_language::none` | `pal.fg` |
| 字符为 `"` 或 `'` | `pal.accent` |
| 字符为 `#` | `pal.success` |
| 数字字符 | `pal.warning` |
| 词首开始命中关键字表 | `pal.title` |
| 其他 | `pal.fg` |

关键字表（三种语言共用）：`int`、`float`、`double`、`char`、`void`、`bool`、`if`、`else`、`while`、`for`、`return`、`class`、`struct`。词首判定为 `pos == 0` 或前一字符非字母数字。

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| `get_text()` | 返回空串 | `set_text` 不写基类 `text_`，`get_text` 未覆写（与实现一致） |
| 滚动 | 实际不会发生 | `scroll_` 的 `bounds` 从未设置，`render` 立即返回；`handle_key` 也不改 `scroll_y`（与实现一致） |
| 光标移出可视区 | 光标不画，行也不显示 | 显示范围固定从第 0 行起 |
| 行内容含 UTF-8 中文 | 按字节逐格写，高位字节渲染为空 | `(char32_t)ch` 对负 `char` 生成超范围码点，`encode_utf8` 输出空 |
| 行长超过可视宽 | 截断显示，无水平滚动 | `max_chars = min(content_width, line.size())` |
| `set_text` 传 CRLF 文本 | 行尾残留 `'\r'` | `std::getline` 只按 `'\n'` 切 |
| Tab | 固定 4 空格 | 与实现一致 |

> ⚠️ 取编辑内容用 `get_text_content()` 或 `lines()`，`get_text()` 恒为空。上层绑定基类 `get_text` 语义时要覆写或适配。

> ⚠️ 本控件的编辑与渲染按字节处理，适合 ASCII 源码。中文等多字节文本会出现光标错位与字符丢失，需要中文编辑时换用按 UTF-8 解析的控件（如 [text_input.md](./text_input.md) 的独立输入控件）或自行扩展。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/control/text_editor.h"
#include <iostream>

using namespace ui::terminal;

int main() {
    terminal_text_editor editor(rect{0, 0, 30, 6});
    editor.set_text("int main() {\n    return 0;\n}");
    editor.set_highlight_language(highlight_language::cpp);

    std::cout << editor.lines().size() << "\n";        // 3
    editor.handle_key(0x0100);                          // Up（到第一行）
    editor.handle_key(0x0106);                          // End
    editor.handle_key('\r');                            // 拆行
    std::cout << editor.lines().size() << "\n";        // 4

    std::set_read_only(editor);   // 说明用：只读态按键无效
    return 0;
}
```

预期输出：

```text
3
4
```

（示例最后一行是占位说明，实际代码为 `editor.set_read_only(true);`。）

## 8. 常见问题

**`set_text` 是覆写基类方法吗？** 签名与 `property_mixin::set_text` 相同，构成虚函数覆写，但它只维护 `lines_`。基类的 `text_` 与 `get_text()` 不参与。

**高亮为什么这么粗？** 实现是逐字符判定，引号只染引号本身，字符串体、注释体没有状态机跟踪。`highlight_language` 的三个非 none 值共用同一套规则。需要完整高亮看 [code_renderer.md](./code_renderer.md)。
