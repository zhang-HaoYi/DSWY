# text_input 开发手册

> 模块文件：`include/UI/Terminal/control/text_input.h`（全部实现内联在头文件中，无对应 `.cpp`）
> 职责：单行文本输入控件 `text_input`：光标编辑、密码模式、占位符、校验器、剪贴板粘贴与独立输入循环 `run()`。
> 交叉链接：[../README.md](../README.md)、[widget.md](./widget.md)、[widgets.md](./widgets.md)、[text_editor.md](./text_editor.md)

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

`text_input.h` 提供单行文本输入控件 `ui::terminal::text_input`，支持光标移动、插入与删除、密码显示、占位符、字符校验器、光标闪烁、鼠标点击定位，以及 Windows 下的剪贴板右键粘贴。终端原始模式与按键读取委托给 `terminal_ui_manager` 统一管理。

本模块为独立类，不继承 `terminal_widget`，也不参与控件树。它与 `widgets.h` 中的 `terminal_text_input` 是两个不同实现：前者自带输入循环 `run()`，可独立使用；后者是 `terminal_widget` 子类，嵌入控件树使用。两者不共享代码。

全部实现内联在头文件中，无对应 `.cpp` 文件。

## 2. 引入方式与依赖

```cpp
#include <UI/Terminal/control/text_input.h>
```

命名空间：`ui::terminal`。

头文件包含：

| 依赖 | 用途 |
|---|---|
| `../types.h` | `rect`、`border_style`、`cell_flags` |
| `../color.h` | `terminal_color`、`colors::opencode` |
| `../canvas.h` | `canvas`、`cell` |
| `../primitives.h` | `primitives::draw_aligned_text` |
| `../terminal_ui.h` | `terminal_ui_manager`、`input_event`、`terminal_mouse_event` |
| `../text_utils.h` | `to_utf32`、`to_utf8`、`char_width` |
| `<string>` `<functional>` `<cstdint>` `<vector>` `<chrono>` `<thread>` | 标准库 |
| `<windows.h>`（仅 `_WIN32`） | 剪贴板 API：`OpenClipboard`、`GetClipboardData`、`GlobalLock` |

构建归属：本头文件属于 `mylib_UI`（INTERFACE 库）。Windows 下 `src/UI/CMakeLists.txt` 为该库定义 `NOMINMAX`。

> ⚠️ `text_input.h` 在 `_WIN32` 下包含 `<windows.h>`。若使用方未定义 `NOMINMAX` 且未自行规避，`min`/`max` 宏会与 `std::min`、`std::max` 调用冲突。`run()` 中已用 `(std::min)` 括号形式规避一处，其余调用（如 `input_text` 里的 `std::min(60, tw - 4)`）依赖 `NOMINMAX` 生效。链接 Windows 剪贴板 API 所需的系统库配置未在授权范围内逐项核对，列入待确认清单。

## 3. 类型定义

### 3.1 `text_input_config`

输入框配置结构体。

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `initial_value` | `std::string` | 空 | 初始文本，构造时经 `set_text()` 装入 |
| `max_length` | `size_t` | `256` | 文本长度上限，按码点计（`std::u32string::size()`） |
| `password_mode` | `bool` | `false` | 密码模式，显示为 `password_char` |
| `password_char` | `char32_t` | `U'*'` | 密码模式的掩码字符 |
| `placeholder` | `std::string` | 空 | 文本为空时显示的占位符 |
| `validator` | `std::function<bool(char32_t)>` | 空 | 字符校验器，返回 `false` 拒绝该字符 |
| `on_complete` | `std::function<void(const std::string&)>` | 空 | 确认（回车）回调，参数为 UTF-8 文本 |
| `on_change` | `std::function<void(const std::string&)>` | 空 | 文本变更回调，参数为 UTF-8 文本 |
| `foreground` | `terminal_color` | `default_color()` | 文本色 |
| `background` | `terminal_color` | `default_color()` | 背景色 |
| `cursor_fg` | `terminal_color` | `colors::opencode::bg` | 光标格前景色 |
| `cursor_bg` | `terminal_color` | `colors::opencode::accent` | 光标格背景色 |
| `placeholder_fg` | `terminal_color` | `colors::opencode::dim` | 占位符颜色 |
| `border_fg` | `terminal_color` | `colors::opencode::border` | 边框颜色 |
| `border` | `border_style` | `border_style::single` | 边框线型 |
| `show_border` | `bool` | `true` | 是否绘制边框 |
| `cursor_blink_interval_ms` | `int` | `500` | 光标闪烁间隔毫秒 |

### 3.2 `text_input_result`

| 字段 | 类型 | 说明 |
|---|---|---|
| `confirmed` | `bool` | 回车确认时为 `true` |
| `cancelled` | `bool` | ESC 取消时为 `true` |
| `text` | `std::string` | 返回时的文本内容 |

### 3.3 键码常量

`text_input` 类内静态常量，注释声明与 `terminal_ui_manager` 保持一致。

| 常量 | 值 | 含义 |
|---|---|---|
| `KEY_ENTER` | `'\r'`（13） | 回车 |
| `KEY_ESC` | `'\x1b'`（27） | ESC |
| `KEY_BACKSPACE` | `'\b'`（8） | 退格 |
| `KEY_DELETE` | `0x0104` | Delete |
| `KEY_LEFT` | `0x0102` | 左移 |
| `KEY_RIGHT` | `0x0103` | 右移 |
| `KEY_HOME` | `0x0105` | 行首 |
| `KEY_END` | `0x0106` | 行尾 |

## 4. API 参考

### 4.1 构造与特殊成员

```cpp
text_input(const rect& area, const text_input_config& config = {});
text_input(const text_input&) = delete;
text_input& operator=(const text_input&) = delete;
text_input(text_input&&) = default;
text_input& operator=(text_input&&) = default;
```

- `area`：输入框在屏幕上的区域（绝对字符格坐标）。
- 构造时若 `config.initial_value` 非空则调用 `set_text()`，随后 `adjust_scroll()`。
- 可移动，不可拷贝。

### 4.2 文本与光标

| 签名 | 说明 |
|---|---|
| `void set_text(const std::string& text)` | 转 UTF-32 存入，光标移到末尾，触发 `on_change` |
| `std::string get_text() const` | 返回 UTF-8 文本 |
| `void clear()` | 清空文本，光标与滚动归零，触发 `on_change` |
| `void set_cursor_position(size_t pos)` | 设置光标（码点下标），越界钳到文本长度 |
| `size_t get_cursor_position() const` | 返回光标码点下标 |
| `void set_hovered(bool h)` / `bool is_hovered() const` | 悬浮态读写（T10A）；悬浮时边框改用 `cursor_bg` 高亮 |

### 4.3 渲染与输入

| 签名 | 说明 |
|---|---|
| `void render(canvas& cvs)` | 以绝对坐标绘制到全屏画布，供预览场景使用 |
| `bool handle_key(int key)` | 处理按键。回车触发 `on_complete` 并返回 `true`；ESC 返回 `true`；其余编辑类按键返回 `false` |
| `void handle_mouse(const terminal_mouse_event& m, int draw_x = 0, int draw_y = 0)` | 左键按下定位光标；右键按下粘贴剪贴板（仅 Win32） |
| `text_input_result run(int screen_x = 0, int screen_y = 0)` | 进入输入循环，直到回车或 ESC |

`handle_key` 的插入条件：`key` 在 `[32, 127)` 或 `[0x100, 0x110000)` 时按码点插入；非文本键码先被排除，不按字符插入——排除条件为 `terminal_ui_manager::is_non_text_key`，同时覆盖 Ctrl 组合键码页（`kCtrlKeyBase` 起的 `0x20` 区间，即 `0x0200`-`0x021F`，含 `kPasteKey`）与鼠标语义码页（`kMouseKeyBase` 起，即 `0x0300`-`0x03FF`）。`kPasteKey` 已在更早分支消费为粘贴，其余被排除的键码按未知键返回 `false`。删除与光标移动按键见 3.3 节，Ctrl 编码规则见 [terminal_ui.md §3.4.1](../terminal_ui.md)，鼠标码页见 [terminal_ui.md §3.4.2](../terminal_ui.md)。

`handle_mouse` 的 `draw_x`、`draw_y` 是局部画布在屏幕上的绘制原点，`run()` 内部调用时传入实际绘制位置。

### 4.4 光标显示控制

| 签名 | 说明 |
|---|---|
| `void set_cursor_visible(bool v)` | 显示或隐藏光标格 |
| `void toggle_cursor()` | 翻转光标可见性 |

### 4.5 便捷函数

```cpp
inline std::string input_text(const std::string& prompt,
                              const std::string& default_value = "",
                              size_t max_length = 256);
inline std::string input_password(const std::string& prompt);
```

- `input_text`：居中弹出一个宽 `min(60, 终端宽-4)`、高 3 的圆角输入框，`prompt` 画在框上方居中。确认返回文本，取消返回空串。
- `input_password`：同布局的密码框，掩码字符固定 `U'*'`，长度上限用默认 256。
- 两者在输入框下方一行以红色（`0xff5555`、`dim`）绘制固定警示语：`⚠ 请勿开启中文输入法或粘贴含中文内容，会导致程序卡死`。该提示语与颜色为源码写死内容。

## 5. 行为详解

### 5.1 文本模型

内部文本为 `std::u32string text_`，UTF-8 与 UTF-32 的转换经 `text_utils::to_utf32` / `to_utf8` 完成。光标 `cursor_pos_` 是码点下标，删除与插入都按码点操作，不会截断多字节字符。`max_length` 按码点计数，不是字节数。

插入路径有三处，约束各不相同：

| 路径 | max_length 检查 | validator 检查 | 触发 on_change |
|---|---|---|---|
| `insert_char()`（键盘） | 有 | 有 | 有 |
| `paste_clipboard()`（右键粘贴） | 有（按剩余容量截断） | 有 | 有（插入数大于 0 时） |
| `set_text()` | 无 | 无 | 有 |

> ⚠️ `set_text()` 不检查 `max_length`，也不运行 `validator`，可装入任意长度、任意内容的文本。若业务依赖这两项约束，须在调用前自行校验。

### 5.2 滚动与可见窗口

单行显示。`scroll_offset_` 是以显示列为单位的横向滚动量。`adjust_scroll()` 计算光标前所有字符的显示宽度之和 `cx`：

- `cx < scroll_offset_` 时滚动量回退到 `cx`；
- `cx >= scroll_offset_ + 内容区宽` 时滚动量设为 `cx - 内容区宽 + 1`，保证光标落在可见区最右一列。

渲染时先按 `scroll_offset_` 跳过开头字符（逐字符累加宽度，超过滚动量即从该字符起显示），再从左往右填充字符，遇到放不下的字符（`已用宽 + 字符宽 > 内容区宽`）即停止。放不下的宽字符直接不显示，不留半格。

`Home` 把 `scroll_offset_` 直接清零，其余光标移动走 `adjust_scroll()`。

### 5.3 渲染流程

`render_impl(canvas&, bool local)` 有两套坐标：

- `local == true`：`run()` 的局部画布场景。画布原点即 `area_` 左上角，边框画在 `(0, 0, area_.width, area_.height)`。
- `local == false`：全屏画布场景。以绝对坐标绘制，边框画在 `area_` 本身。

绘制顺序：边框（`show_border` 时）、内容区背景填充（空格 cell）、文本或占位符、光标格。文本为空且配置了 `placeholder` 时显示占位符，否则按 5.2 节规则显示文本。密码模式下显示文本为等长的 `password_char` 序列。

光标画在 `content_y` 行（单行），横向位置为 `内容区x + get_cursor_screen_x()`。光标下有字符时用 `get_display_char()` 取显示字符（密码模式取掩码字符），否则画空格。光标列超出内容区右边界时不绘制。

### 5.4 `run()` 主循环

1. 请求 `terminal_ui_manager` 进入原始模式。失败则转入 `fallback_run()`。
2. 建局部画布（尺寸等于 `area_`），记录绘制原点 `(draw_x, draw_y)`。
3. 循环体：
   - 检测终端尺寸变化。变化时把 `area_.x` 归零、`area_.width` 设为终端宽、`area_.y` 钳制到不超出底部，重建画布并同步绘制原点。`area_.height` 不变。
   - 按 `cursor_blink_interval_ms` 翻转 `cursor_visible_`。
   - `render_impl(cvs, true)` 后 `cvs.render_at(draw_x, draw_y)` 差异刷新，光标闪烁只改动一个单元格。
   - 无阻塞读事件。鼠标按下转给 `handle_mouse`；按键回车则填 `text_input_result{confirmed=true}`、触发 `on_complete`、退出原始模式并恢复光标后返回；ESC 填 `cancelled=true` 并把当前文本放进 `result.text` 后返回；其余非负键值交 `handle_key`。
   - 任何按键或鼠标按下都会重置闪烁计时并把光标设为可见。
   - 每轮 `sleep_for(16ms)`。
4. 除回车与 ESC 外没有其他退出路径。

> ⚠️ ESC 取消时 `result.text` 携带的是当前已输入内容，不是空串。便捷函数 `input_text` / `input_password` 用 `confirmed` 判断，取消统一返回空串；直接使用 `run()` 时须自行区分 `cancelled` 与文本内容。

### 5.5 鼠标定位

`handle_mouse` 先把屏幕坐标换算到局部画布坐标（减去 `draw_x` / `draw_y`），再换算到内容区相对坐标（含滚动量），随后逐字符累加显示宽度，落在哪个字符的宽度区间内光标就停在该字符前。点击位置超过文本末尾时光标停到末尾。仅左键（`button == 1`）按下定位，点击本身不改变文本，不触发 `on_change`。

### 5.6 剪贴板粘贴（仅 Win32）

右键（`button == 2`）按下时把 Windows 剪贴板的 `CF_UNICODETEXT` 文本流式解码为码点，按 `max_length` 剩余容量截断，逐码点过滤 `validator` 后插入光标处。UTF-16 代理对正确合并为增补平面码点，孤立低代理单元跳过。设计上避免整段转换导致超长剪贴板阻塞输入循环。

非 Windows 平台 `paste_clipboard()` 为空操作，右键无效果。

### 5.7 回退输入

`fallback_run()` 在原始模式不可用时触发：向 `std::cout` 打印 `placeholder`（若有），然后 `std::getline(std::cin, line)` 阻塞读一行。返回 `confirmed = true`，文本为原始输入行。该路径不检查 `max_length`、不运行 `validator`、不显示界面，`cancelled` 恒为 `false`。

## 6. 旧版兼容接口

无。

## 7. 完整示例

演示文本装入、光标钳制与按键插入。未运行验证，预期输出按源码推导。

```cpp
#include <UI/Terminal/control/text_input.h>
#include <iostream>

int main() {
    using namespace ui::terminal;

    text_input_config cfg;
    cfg.max_length = 8;
    cfg.validator = [](char32_t ch) { return ch != U'x'; };  // 拒绝 x

    text_input input(rect{0, 0, 20, 3}, cfg);

    input.set_text("你好");
    std::cout << input.get_cursor_position() << "\n";   // 2（光标在末尾）

    input.set_cursor_position(99);
    std::cout << input.get_cursor_position() << "\n";   // 2（越界钳制）

    input.handle_key('a');   // 插入 a
    input.handle_key('x');   // 被 validator 拒绝
    input.set_text("你好a");
    std::cout << (input.get_text() == "你好a") << "\n"; // 1

    text_input_result r;
    std::cout << (r.confirmed == false && r.cancelled == false) << "\n"; // 1
    return 0;
}
```

预期输出（未运行验证）：

```
2
2
1
1
```

## 8. 常见问题

**Q：为什么密码模式下光标位置和显示对不上？**

显示文本把每个码点替换为 `password_char`（宽度 1），而 `get_cursor_screen_x()`、`adjust_scroll()` 和鼠标定位都按原始字符的 `char_width` 累计。输入全角字符（宽度 2）时显示列与光标列会错位。这是源码现状，规避方式是密码场景限制 ASCII 输入。

**Q：`set_text()` 之后文本超过了 `max_length`，后续输入会怎样？**

`set_text()` 不做长度检查。超限后 `insert_char()` 因 `text_.size() >= max_length` 直接拒绝新字符，粘贴也因剩余容量为 0 而不插入，但已有超限文本不会被截断。

**Q：回车和 ESC 在 `handle_key()` 里返回 `true`，能靠它退出循环吗？**

`handle_key()` 的返回值只表示这两类按键，本身不带循环控制。`run()` 内部在调用 `handle_key()` 之前就拦截了回车与 ESC，返回 `text_input_result`。自行组织循环时可参考这一结构。

**Q：原始模式开启失败会怎样？**

`run()` 转入 `fallback_run()`，以标准输入读一行并直接返回 `confirmed = true`。界面、密码掩码、长度限制都不生效。

**Q：`input_text` 弹出的红色警示语是什么？**

源码在输入框下方固定绘制 `⚠ 请勿开启中文输入法或粘贴含中文内容，会导致程序卡死`。注释说明 raw 模式下中文输入法可能拦截标点键导致界面卡死。该风险描述来自源码注释，未在本次整理中复现验证。

---

> 待确认清单：
> 1. `include/message/ansi.hpp`、`include/config/language.h` 不在授权读取范围，与本模块的交叉行为未核对。
> 2. Windows 剪贴板 API 的链接库配置（user32 等）未在授权范围内核对 `src/UI/CMakeLists.txt` 之外的构建细节。
> 3. 本手册示例未编译运行，输出按源码推导。