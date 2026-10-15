# code_renderer 开发手册

> 模块文件：`include/UI/Terminal/control/code_renderer.h`（全部实现内联在头文件中，无对应 `.cpp`）
> 职责：只读代码展示控件 `terminal_code_renderer`：简易语法高亮、行号、键盘滚动。
> 交叉链接：[../README.md](../README.md)、[widget.md](./widget.md)、[markdown_renderer.md](./markdown_renderer.md)

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [旧版兼容接口](#6-旧版兼容接口)
7. [完整示例](#7-完整示例)
8. [常见问题](#8-常见问题)

---

## 1. 模块定位

`code_renderer.h` 提供只读代码展示控件 `ui::terminal::terminal_code_renderer`，带简易语法高亮、可选行号和键盘滚动。它继承 `terminal_widget`，可嵌入控件树。

高亮是字符级的简易规则（字符串、注释、数字、标识符），不是任何语言的完整词法分析。`code_language` 枚举里声明了 8 种语言，但当前实现的高亮规则与语言无关，语言字段只影响 `language()` 的返回值。

全部实现内联在头文件中，无对应 `.cpp` 文件。

## 2. 引入方式与依赖

```cpp
#include <UI/Terminal/control/code_renderer.h>
```

命名空间：`ui::terminal`。

| 依赖 | 用途 |
|---|---|
| `widget.h` | 基类 `terminal_widget`、`key` 命名空间键码 |
| `../primitives.h` | 绘制辅助（经 `canvas` 间接使用） |
| `<vector>` `<string>` `<sstream>` `<algorithm>` | 行存储、按行切分、`std::find` |

构建归属：`mylib_UI`（INTERFACE 库）。基类行为见 `widget.md`，键码表见 `widgets.md`。

## 3. 类型定义

### 3.1 `code_language`

```cpp
enum class code_language {
    none,
    auto_detect, cpp, python, javascript,
    json, yaml, markdown, shell
};
```

| 值 | 说明 |
|---|---|
| `none` | 不做高亮，整行单色 |
| `auto_detect` | `set_code()` 时调用 `detect_language()` 推断（只可能返回 cpp、python、javascript 三者之一） |
| `cpp` / `python` / `javascript` | 显式指定语言 |
| `json` / `yaml` / `markdown` / `shell` | 可显式指定，但当前实现无专属规则，与 cpp 共用同一套字符级高亮 |

### 3.2 内部结构（私有）

- `highlight_segment`：`text`（原文片段）与 `color`（解析时固化的颜色）。
- `highlighted_line`：一行的片段序列。

## 4. API 参考

### 4.1 构造

```cpp
terminal_code_renderer();
explicit terminal_code_renderer(const rect& r);  // set_bounds(r)
```

### 4.2 代码内容

| 签名 | 说明 |
|---|---|
| `void set_code(const std::string& code, code_language lang = code_language::auto_detect)` | 装入代码。`auto_detect` 时先推断语言，随后按行解析并固化高亮片段 |
| `const std::string& code() const` | 返回原文 |
| `code_language language() const` | 返回当前语言（可能是推断结果） |

### 4.3 显示选项

| 签名 | 说明 |
|---|---|
| `void set_show_line_numbers(bool show)` | 行号开关，默认开 |
| `void set_wrap_lines(bool wrap)` | 换行开关，默认关。当前实现不消费该开关 |
| `void set_highlight_enabled(bool enabled)` | 高亮开关，默认开 |

### 4.4 覆写的虚函数

| 签名 | 说明 |
|---|---|
| `void update(int delta_ms) override` | 仅转发基类，无自有逻辑 |
| `void render(canvas& cvs) override` | 绘制背景、行号、高亮文本 |
| `bool handle_key(int key_code) override` | 键盘滚动，见下表 |

`handle_key` 键位：

| 键 | 行为 | 返回 |
|---|---|---|
| `key::up` | `scroll_y_` 减 3，下限 0 | `true` |
| `key::down` | `scroll_y_` 加 3，上限 `max_scroll()` | `true` |
| `key::page_up` | 减 10 | `true` |
| `key::page_down` | 加 10 | `true` |
| `key::home` | 归零 | `true` |
| `key::end_` | 到 `max_scroll()` | `true` |
| 其他 | 无 | `false` |

控件禁用（`is_enabled()` 为 `false`）时一律返回 `false`。

## 5. 行为详解

### 5.1 行解析

`set_code()` 把原文用 `std::istringstream` 加 `std::getline` 按 `\n` 切行，逐行调用 `highlight_line()` 生成片段。解析时机固定在 `set_code()`，之后改任何显示开关都不会重新解析。

> ⚠️ 片段颜色在解析时取自当时的 `palette()` 并固化为值。换主题后若不重新调用 `set_code()`，高亮颜色仍是旧主题色。

> ⚠️ `set_highlight_enabled(false)` 之后再设回 `true`，若中间没有重新 `set_code()`，片段仍是单色的（关闭时解析直接整行单段），渲染端的开关救不回颜色。反过来，解析时开着、渲染时关掉，则渲染统一用 `pal.fg`，可正常恢复。

### 5.2 高亮规则

逐字符扫描，规则按顺序命中即跳过后续检查：

1. 字符串：`"` 或 `'` 开始，配对引号结束，反斜杠转义下一个字符，未闭合则吞到行尾。着 `pal.accent`。
2. 注释：`//` 起到行尾，或 `#` 起到行尾。着 `pal.dim`。
3. 数字：连续的 `isdigit` 与 `.` 组成一个片段（所以 `1.2.3` 是一个数字片段）。着 `pal.warning`。
4. 标识符：字母或 `_` 开头，续接字母、数字、 `_`。命中关键字表着 `pal.title`，否则命中类型表着 `pal.success`，否则 `pal.fg`。
5. 其余单字符：`pal.fg`。

两表有重叠词（`int` `float` `double` `char` `void` `bool`），关键字表先判断，这些词实际着 `pal.title`。

关键字表：`if else while for do switch case break continue return class struct enum union public private protected virtual override const static extern mutable volatile int float double char void bool long short unsigned signed auto nullptr true false`。

类型表：`string vector map set list array shared_ptr unique_ptr make_shared make_unique std cout cin endl printf scanf int float double char void bool`。

> ⚠️ 字符串规则先于注释规则。行内出现未配对的 `'`（如英文缩写 `don't`）会把其后的 `//` 注释吞进“字符串”片段，着色错位。同理，注释里的引号不影响（注释整体已着色），但字符串里的 `//`、`#` 保持字符串色。

### 5.3 渲染

`render()` 先填背景（`pal.fg` 前景色的空格、`pal.input_bg` 背景），再逐行绘制，最多画 `min(行数, bounds.height)` 行。行号为 `i+1` 左侧补空格到 3 字符宽，画在 `b.x`，颜色 `pal.dim`；行号列预留 4 列（3 字符数字加 1 列空隙）。

文本从 `b.x + 4`（无行号时 `b.x`）起逐片段绘制。片段绘制宽度上限为 `min(片段字节数, 剩余宽度)`，超出部分不画。

> ⚠️ 宽度计算按 `std::string::size()` 字节数进行，不是显示列数。UTF-8 多字节文本（如中文）会被按字节截断，可能切出半个字符，且后续片段的横向位置会与真实显示列错位。当前实现面向 ASCII 代码文本。

> ⚠️ `render()` 完全不使用 `scroll_y_`，始终从第 1 行画起。`handle_key()` 会更新 `scroll_y_`，但画面不随按键滚动。这是源码现状。

> ⚠️ 行号补位只补到 3 字符。行数超过 999 时行号变 4 字符，会侵占代码列（代码起点仍是固定的 `b.x + 4`）。

### 5.4 滚动量上限

`max_scroll()` 返回 `max(0, 行数 - 10)`，常数 10 与 `bounds.height` 无关。即使控件高度不是 10 行，上限也按 10 计算。

### 5.5 语言检测

`detect_language()` 按子串命中顺序返回：

| 命中子串 | 返回 |
|---|---|
| `#include` 或 `int main` | `cpp` |
| `def ` 或 `import ` | `python` |
| `function ` 或 `const ` | `javascript` |
| 其余 | `cpp` |

> ⚠️ 检测只看子串。一段不含 `#include`、`int main`、`def `、`import `、`function ` 但含 `const ` 的 C++ 片段会被判为 `javascript`。由于高亮规则与语言无关，误判只影响 `language()` 返回值，不影响着色。

## 6. 旧版兼容接口

无。

## 7. 完整示例

演示语言检测、内容装入与键盘滚动返回值。未运行验证，预期输出按源码推导。

```cpp
#include <UI/Terminal/control/code_renderer.h>
#include <iostream>

int main() {
    using namespace ui::terminal;

    terminal_code_renderer r(rect{0, 0, 40, 12});

    r.set_code("#include <iostream>\nint main() { return 0; }");
    std::cout << (r.language() == code_language::cpp) << "\n";  // 1

    r.set_code("const int x = 1;");  // 无 #include/int main，命中 "const "
    std::cout << (r.language() == code_language::javascript) << "\n"; // 1

    r.set_code("print(1)\nprint(2)", code_language::python);
    std::cout << (r.language() == code_language::python) << "\n"; // 1

    std::cout << r.handle_key(key::down) << "\n";   // 1
    std::cout << r.handle_key(key::up) << "\n";     // 1
    std::cout << r.handle_key('q') << "\n";         // 0
    return 0;
}
```

预期输出（未运行验证）：

```
1
1
1
1
1
0
```

## 8. 常见问题

**Q：设置了 `set_wrap_lines(true)` 为什么没换行？**

`wrap_lines_` 只有赋值语句，渲染端不读取。超宽行按字节截断，不换行。

**Q：按上/下键没反应，但 `handle_key` 返回了 `true`？**

滚动状态确实变了，但 `render()` 不消费 `scroll_y_`，画面恒定显示开头若干行。需要滚动显示时须自行按偏移取行，或等源码修复。

**Q：`language()` 显示的语言和预期不符？**

`auto_detect` 是子串启发式，见 5.5 节。显式传入目标语言可绕过检测。

**Q：换主题后高亮颜色没变？**

片段颜色在 `set_code()` 时固化。重新调用 `set_code(code(), language())` 即可按新主题重新着色。

**Q：`code_language::json` 有专属高亮吗？**

没有。`none` 之外的所有语言共用同一套字符级规则（字符串、`//` 与 `#` 注释、数字、标识符）。JSON 的键名会被当普通标识符，`true`/`false` 命中关键字表着 `pal.title`。

---

> 待确认清单：
> 1. `include/message/ansi.hpp`、`include/config/language.h` 不在授权读取范围，与本模块的交叉行为未核对。
> 2. 本手册示例未编译运行，输出按源码推导。
