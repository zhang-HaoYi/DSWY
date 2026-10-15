# terminal_ui 开发手册

> 模块文件：`include/UI/Terminal/terminal_ui.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：终端 UI 标准入口：初始化与终端尺寸、原始模式与按键 / 鼠标输入、画布工厂，以及 `utils` 下的简易绘制（消息框、菜单、状态栏、标题）。
> 交叉链接：[README.md](README.md)、[canvas.md](./canvas.md)、[theme.md](./theme.md)、[primitives.md](./primitives.md)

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
| [canvas.md](./canvas.md) | 逐格绘制与差异渲染 | `create_canvas` 返回 `canvas`，绘制仍走画布 API |
| [theme.md](./theme.md) | 主题 | 画布工厂取 `terminal_theme_manager::palette().bg` 作背景 |
| [primitives.md](./primitives.md) | 高级绘制原语 | `utils::` 函数基于它实现 |

设计要点：

1. 单例 `terminal_ui_manager` 管理终端状态，构造 / 析构私有，进程退出时自动 `shutdown()`。
2. 输入统一走 `input_event`（按键或鼠标），交互控件优先用 `poll_event_nowait()`。
3. 原始模式支持嵌套计数（`raw_depth_`），内层 `disable_raw_mode` 不会破坏外层的输入状态。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/terminal_ui.h"
```

头文件内部相对引入：

```text
terminal_ui.h
├── types.h / color.h / canvas.h / theme.h / primitives.h / i18n.h / text_utils.h
│       → include/UI/Terminal/ 下同名头文件
├── ../../message/ansi.hpp    → include/message/ansi.hpp（转义常量）
└── ../../message/console.hpp → include/message/console.hpp（MES::get_console()，UTF-8 控制台设置）
```

标准库：`<iostream>`、`<string>`、`<string_view>`、`<vector>`、`<functional>`、`<optional>`。平台头：Windows 用 `<windows.h>` 与 `<conio.h>`，POSIX 用 `<sys/ioctl.h>` 与 `<unistd.h>`。链接目标：`mylib_ui_terminal` 加 message 模块（`mylib_message`）。

## 3. 类型定义

### 3.1 struct terminal_config

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `enable_utf8` | `bool` | `true` | 初始化时设置控制台 UTF-8 |
| `enable_ansi_colors` | `bool` | `true` | 当前实现未消费（与实现一致） |
| `hide_cursor_during_render` | `bool` | `true` | 当前实现未消费（与实现一致） |
| `clear_screen_on_init` | `bool` | `false` | 初始化时清屏 |
| `default_background` | `terminal_color` | `default_color()` | `terminal_ui.h` 自身不消费，由 [control/spinner.md](./control/spinner.md) 的 `animate()` 建内部画布时使用 |
| `default_foreground` | `terminal_color` | `default_color()` | 当前实现未消费（与实现一致） |

### 3.2 struct terminal_mouse_event

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `type` | `kind` | `none` | 事件类型 |
| `button` | `uint8_t` | `0` | 1=左键、2=右键、3=左右同按 |
| `x` / `y` | `int` | `0` | 字符格坐标（屏幕坐标，0 起） |
| `wheel_delta` | `int` | `0` | 滚轮量，正数向上 |

`kind` 取值：`none` / `press` / `double_click` / `wheel` / `move`。

### 3.3 struct input_event

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `type` | `kind` | `none` | `none` / `key` / `mouse` |
| `key` | `int` | `-1` | 键码，`type == key` 时有效 |
| `mouse` | `terminal_mouse_event` | 默认 | 鼠标事件，`type == mouse` 时有效 |

### 3.4 按键码

`translate_key` 的映射（与实现一致）：

| 键 | 码 | 键 | 码 |
|---|---|---|---|
| ↑ | `0x0100` | ↓ | `0x0101` |
| ← | `0x0102` | → | `0x0103` |
| Delete | `0x0104` | Home | `0x0105` |
| End | `0x0106` | Page Up | `0x0107` |
| Page Down | `0x0108` | 无按键 | `KEY_NONE = -1` |

`\r`、`\b`、`\t`、`\n`、`\x1b` 按 ASCII 返回；`ascii >= 32` 的可打印字符按 ASCII 返回；其余控制字符返回 `0`。特殊键依赖 `ascii == 0 || ascii == 0xE0` 时的扫描码，只有上表 9 个扫描码有映射，其余返回 `0`。

## 4. API 参考

### 4.1 初始化与终端控制

```cpp
static terminal_ui_manager& instance();
void initialize(const terminal_config& config = terminal_config{});
void shutdown();
[[nodiscard]] bool is_initialized() const;
[[nodiscard]] const terminal_config& config() const;

void clear_screen();
void hide_cursor();
void show_cursor();
void set_cursor_position(int x, int y);
void set_cursor_position(const point& pos);
void save_cursor();
void restore_cursor();
void set_color(const terminal_color& fg,
               const terminal_color& bg = terminal_color::default_color());
void reset_color();
void print_at(int x, int y, std::string_view text,
              const terminal_color& fg = terminal_color::default_color(),
              const terminal_color& bg = terminal_color::default_color());
```

| 参数 | 说明 |
|---|---|
| `config` | 启动配置，见 §3.1 |
| `x, y` | 0 起的列、行；`set_cursor_position` 内部转成 ANSI 1 基的 `(row=y+1, col=x+1)` |
| `fg` / `bg` | 颜色；`set_color` 只在 `bg.mode() != default_mode` 时输出背景（与实现一致） |

处理流程（`initialize`，与实现一致）：保存配置 → `enable_utf8` 时 `MES::get_console().set_console_utf8()` → `query_terminal_size()` → `clear_screen_on_init` 时清屏 → `initialized_ = true`。`shutdown` 仅在已初始化时执行 `disable_raw_mode()`、输出 `ansi::reset` 与 `ansi::cursor_show`。

### 4.2 画布工厂

```cpp
canvas create_canvas(int width, int height);
canvas create_canvas(const size& sz);
canvas create_full_screen_canvas();
```

全部以 `terminal_theme_manager::instance().palette().bg` 为画布背景；`create_full_screen_canvas` 用 `get_terminal_size()` 的当前尺寸。返回值是移动友好的 `canvas`（[canvas.md §4.1](./canvas.md)）。

### 4.3 终端尺寸

```cpp
[[nodiscard]] int get_terminal_width() const;    // 默认 80
[[nodiscard]] int get_terminal_height() const;   // 默认 24
[[nodiscard]] size get_terminal_size() const;
void update_terminal_size(int width, int height);
void query_terminal_size();
bool check_terminal_resize();
```

`query_terminal_size`：Windows 读控制台窗口矩形，POSIX 用 `ioctl(TIOCGWINSZ)`；失败时保持旧值（与实现一致）。`check_terminal_resize` 重新查询后返回尺寸是否变化。

### 4.4 原始模式

```cpp
bool enable_raw_mode();
void disable_raw_mode();
```

| 返回值 | 含义 |
|---|---|
| `enable_raw_mode` | Windows：成功置 `raw_depth_ = 1` 并返回 `true`；句柄 / 模式获取失败返回 `false`；已处于 raw 时只递增深度返回 `true`。POSIX：恒返回 `false`（与实现一致） |
| `disable_raw_mode` | 无返回值；`raw_depth_` 减到 0 才真正恢复原控制台模式 |

Windows 下的模式调整（与实现一致）：关 `ENABLE_ECHO_INPUT` / `ENABLE_LINE_INPUT` / `ENABLE_PROCESSED_INPUT` / `ENABLE_WINDOW_INPUT`，开 `ENABLE_MOUSE_INPUT`、`ENABLE_EXTENDED_FLAGS`，关 `ENABLE_QUICK_EDIT_MODE`；不开 `ENABLE_VIRTUAL_TERMINAL_INPUT`，以免方向键变成 `ESC [` 序列与 `_getch` 前缀冲突。

### 4.5 输入

```cpp
static constexpr int KEY_NONE = -1;
bool kbhit() const;
input_event poll_event_nowait();
int read_key_nowait();
std::optional<terminal_mouse_event> read_mouse_nowait();
int read_key();
```

| 返回值 | 含义 |
|---|---|
| `kbhit` | 输入队列是否有记录（含鼠标事件）；POSIX 恒 `false` |
| `poll_event_nowait` | 下一条有效事件；队列空或全部被忽略时 `type == none` |
| `read_key_nowait` | 下一个按键码；鼠标事件被暂存后跳过，无事件返回 `KEY_NONE` |
| `read_mouse_nowait` | 最近暂存的鼠标事件，取走即清空；无则 `std::nullopt` |
| `read_key` | 阻塞读一个按键；句柄异常时返回 `0` 兜底；POSIX 用 `std::cin.get()` |

事件翻译规则（`translate_record`，与实现一致）：

| 输入记录 | 结果 |
|---|---|
| `KEY_EVENT` 且 `bKeyDown == false` | 忽略（返回 `type == none`） |
| `KEY_EVENT` 按下 | `type == key`，键码按 §3.4 |
| 鼠标双击 | `type == double_click`，按钮取当前按键状态 |
| 鼠标滚轮 | `type == wheel`，`wheel_delta` 取 `HIWORD(dwButtonState)` 转 `short` |
| 鼠标按下（`dwEventFlags == 0` 且有按钮） | `type == press` |
| 鼠标移动 | `type == move` |
| 按钮释放等其余鼠标事件 | 忽略 |
| 窗口尺寸、菜单等其他事件 | 忽略 |

### 4.6 namespace utils

```cpp
inline void draw_message_box(canvas& cvs, const rect& area, std::string_view title,
                             std::string_view message,
                             const terminal_color& title_fg = colors::opencode::title,
                             const terminal_color& title_bg = colors::opencode::bg,
                             const terminal_color& message_fg = colors::opencode::fg,
                             const terminal_color& border_fg = colors::opencode::border);

inline void draw_menu(canvas& cvs, const point& pos,
                      const std::vector<std::string>& items,
                      int selected_index = 0,
                      const terminal_color& selected_fg = colors::opencode::fg,
                      const terminal_color& selected_bg = colors::opencode::accent,
                      const terminal_color& normal_fg = colors::opencode::fg);

inline void draw_status_bar(canvas& cvs, int y, int width, std::string_view text,
                            const terminal_color& fg = colors::opencode::fg,
                            const terminal_color& bg = colors::opencode::dim);

inline void draw_title(canvas& cvs, int y, int width, std::string_view title,
                       const terminal_color& fg = colors::opencode::title,
                       const terminal_color& bg = terminal_color::transparent(),
                       horizontal_align align = horizontal_align::center);
```

| 函数 | 行为（与实现一致） |
|---|---|
| `draw_message_box` | `area` 为空直接返回；圆角标题边框（边框背景传 `default_color()`），内容区四边内缩 2 后画多行文本 |
| `draw_menu` | 从 `pos.y` 起逐行画菜单项，选中项前缀 `"▶ "` 其他 `"  "`，文本经 `tr()` 后截断到 `cvs.width() - pos.x`，超出画布底行的项不画 |
| `draw_status_bar` | `y` 越界直接返回；宽度截到画布宽，整行填充后文本截断到 `width - 2` 并画在 `(1, y)` |
| `draw_title` | `y` 越界直接返回；按 `align` 在 `{0, y, min(width, cvs.width()), 1}` 上画单行标题 |

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| 未调用 `initialize` 就用输入接口 | 读不到事件（`h_stdin_` 无效），不崩溃 | 各入口判句柄 |
| `read_key_nowait` 连续收到多个鼠标事件 | 只保留最后一个（`pending_mouse_` 覆盖） | 与实现一致 |
| `read_key` 阻塞回退遇到鼠标 | 暂存后继续等按键 | 与实现一致 |
| POSIX 平台 `enable_raw_mode` | 返回 `false`，输入退化为 `std::cin.get()` | 非 Windows 分支 |
| `query_terminal_size` 失败 | 维持上一次尺寸（初始 80×24） | 失败分支不写成员 |
| `set_color(fg, transparent())` | 只输出前景 | 背景为 `default_mode` 时跳过 |

> ⚠️ `read_mouse_nowait` 只有在 `read_key_nowait` / `read_key` 先行消费按键时才会顺带暂存鼠标事件。想拿鼠标事件，用 `poll_event_nowait()` 统一轮询，不要混用两条路径。

## 6. 旧版兼容接口

无。头文件注释明确不再提供免费函数包装器，全部操作经 `terminal_ui_manager`（与实现一致）。

## 7. 完整示例

```cpp
#include "UI/Terminal/terminal_ui.h"
#include <iostream>

using namespace ui::terminal;

int main() {
    auto& ui = terminal_ui_manager::instance();
    ui.initialize({.clear_screen_on_init = true});
    std::cout << ui.is_initialized() << "\n";
    std::cout << (ui.get_terminal_size().width > 0) << "\n";

    ui.set_cursor_position(2, 1);
    ui.print_at(2, 1, "Hello", colors::opencode::accent);

    canvas cvs = ui.create_canvas(20, 3);
    std::cout << (cvs.default_background() ==
                  terminal_theme_manager::instance().palette().bg) << "\n";

    std::cout << (terminal_ui_manager::KEY_NONE == -1) << "\n";
    ui.shutdown();
    std::cout << ui.is_initialized() << "\n";
    return 0;
}
```

预期输出：

```text
1
1
1
1
0
```

> 示例会真实操作终端（清屏、移动光标、打印文本）。本环境未编译运行，输出按源码分支推导。

## 8. 常见问题

**`read_key()` 和 `poll_event_nowait()` 该怎么选？** 事件循环（菜单、编辑器）用 `poll_event_nowait()` 拿按键加鼠标；一次性等待确认键用 `read_key()`。`read_key()` 会把鼠标事件暂存，鼠标要单独处理就配 `read_mouse_nowait()`。

**`enable_raw_mode` 为什么要配对调用？** 它用 `raw_depth_` 记嵌套深度，只有深度归零的 `disable_raw_mode` 才恢复控制台模式。忘记关闭会让终端退出后仍处于无回显状态，`shutdown()` 会兜底恢复。

**`terminal_config` 里 `enable_ansi_colors` 等字段设置了没反应？** `enable_ansi_colors`、`hide_cursor_during_render`、`default_foreground` 只存不消费，行为由渲染路径的 ANSI 输出决定（与实现一致）。`default_background` 只被 [control/spinner.md](./control/spinner.md) 的 `animate()` 使用。要控颜色，直接改传给绘制函数的 `terminal_color` 或主题。
