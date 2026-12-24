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
| `button` | `uint8_t` | `0` | 1=左键、2=右键、3=左右同按、4=中键（VT 鼠标报文通路） |
| `x` / `y` | `int` | `0` | 字符格坐标（屏幕坐标，0 起） |
| `wheel_delta` | `int` | `0` | 滚轮量，正数向上（VT 通路给 ±120，与 Windows 通路同量纲） |

`kind` 取值：`none` / `press` / `double_click` / `wheel` / `move`。
两条通路的来源：Windows 控制台 `MOUSE_EVENT` 记录（`translate_record` 翻译，
双击由控制台直接给 `double_click`）与 VT 鼠标报文（`decode_vt_event` 解码，
双击由调用方按时间与位置判定）。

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

#### 3.4.1 Ctrl 组合键码

编码规则：`Ctrl+字母 = kCtrlKeyBase | 控制字节`，其中 `kCtrlKeyBase = 0x0200`，控制字节按 `A=0x01 … Z=0x1A`，故 `Ctrl+A … Ctrl+Z` 为 `0x0201 … 0x021A`。常量与辅助函数均在 `terminal_ui_manager`：

| 名称 | 签名 / 值 | 说明 |
|---|---|---|
| `kCtrlKeyBase` | `0x0200` | Ctrl 键码页基址 |
| `kPasteKey` | `kCtrlKeyBase | 0x16`（`0x0216`） | Ctrl+V，文本输入框消费为粘贴 |
| `ctrl_key(char letter)` | 返回 `int` | 大小写字母等价，非字母返回 `0`，例：`ctrl_key('s') == 0x0213` |

选址理由（避开既有键码域）：ASCII 键码占 `0-127`（退格 8、Tab 9、换行 10、回车 13、ESC 27、可打印 32-126），特殊键页占 `0x0100-0x0108`，POSIX 侧 UTF-8 原始字节占 `0x80-0xBF`，而 `0x100` 起是控件的字符插入窗口（见 [text_input.md](./control/text_input.md)、[widgets.md](./control/widgets.md)），因此另起 `0x0200` 页。

Windows 通路（`translate_key`，`dwControlKeyState` 带 `LEFT_CTRL_PRESSED` 或 `RIGHT_CTRL_PRESSED`）：

| 输入形态 | 结果 |
|---|---|
| `UnicodeChar` 为 `0x01-0x1A`（控制台常规形态） | `kCtrlKeyBase | UnicodeChar` |
| `UnicodeChar` 为字母 `a-z` / `A-Z`（Ctrl+Shift 等形态） | `kCtrlKeyBase | (UnicodeChar & 0x1F)`，大小写与 Shift 不区分 |
| 无 Ctrl 状态的控制字符 | 维持既有语义：`\r` `\b` `\t` `\n` `\x1b` 按 ASCII，其余返回 `0` |

Ctrl 判断先于回车 / 退格 / Tab 分支执行，因此 `Ctrl+M`（13）、`Ctrl+H`（8）在 Windows 上不会被回车 / 退格语义吞掉；`Ctrl+V` 落在通用规则上即 `kPasteKey`，不再单独特判。Ctrl 判断只认控制字节与字母，`Ctrl+1` 等形态不产出 Ctrl 键码。

POSIX 通路（`translate_posix_byte(int raw_byte)`，平台无关纯函数，`read_key()` 的 POSIX 分支调用它）：

| 输入字节 | 结果 |
|---|---|
| `0x01-0x1A` 中的 `0x08` `0x09` `0x0A` `0x0D` | 原样返回 `8` `9` `10` `13`（退格 / Tab / 换行 / 回车已占用，单字节无法与 Ctrl+H/I/J/M 区分） |
| `0x01-0x1A` 其余字节 | `kCtrlKeyBase | 字节`（`Ctrl+V` 即 `kPasteKey`） |
| 负值（EOF / 无输入） | `KEY_NONE`（-1） |
| `0`、`0x1C-0x1F` | `0` |
| `27`、`>= 32` | 原样返回（含 UTF-8 原始字节 `0x80-0xBF`，不会被误判为 Ctrl 键码） |

平台差异（两平台共同口径与分歧点）：

| 键 | Windows | POSIX |
|---|---|---|
| `Ctrl+A-G`、`Ctrl+K`、`Ctrl+L`、`Ctrl+N-Z` | `0x0201-0x0207`、`0x020B`、`0x020C`、`0x020E-0x021A` | 与 Windows 相同 |
| `Ctrl+H` / `Ctrl+I` / `Ctrl+J` / `Ctrl+M` | `0x0208` / `0x0209` / `0x020A` / `0x020D` | 与退格 / Tab / 换行 / 回车同字节，保留 `8` / `9` / `10` / `13`，不产出 Ctrl 键码 |
| `Ctrl+方向 / 功能键` | 不单独编码：沿用方向键键码 `0x0100-0x0103` | 转义序列，未解析 |
| 输入读取入口 | `poll_event_nowait()` / `read_key()` 经 `translate_record` | `read_key()` 经 `translate_posix_byte`；POSIX 的 `enable_raw_mode` 仍为既有桩（返回 `false`），raw 模式补全不在本模块范围 |

验收测试：[tests/ui/test_terminal_ctrl_keys.cpp](../../../../tests/ui/test_terminal_ctrl_keys.cpp)（Windows 路径、键码不冲突、既有键码回归、POSIX 字节路径、两平台一致性、翻译链端到端、文本输入不误插），经 `mylib_add_simple_test` 注册 CTest。

#### 3.4.2 鼠标语义码页

鼠标事件默认走 `input_event` 的 mouse 分支；需要把滚轮折进键码通道时（例如只收键码的路由面），用下表的独立码页：

| 名称 | 签名 / 值 | 说明 |
|---|---|---|
| `kMouseKeyBase` | `0x0300` | 鼠标语义码页基址，整页 `0x0300-0x03FF` |
| `kMouseWheelUpKey` | `0x0301`（`kMouseKeyBase` 按位或 `0x01`） | 滚轮上滚折键 |
| `kMouseWheelDownKey` | `0x0302`（`kMouseKeyBase` 按位或 `0x02`） | 滚轮下滚折键，`0x0303-0x03FF` 保留 |
| `is_ctrl_key(int)` | 返回 `bool` | Ctrl 键码页判定（`0x0200-0x021F`，含 `kPasteKey`） |
| `is_mouse_key(int)` | 返回 `bool` | 鼠标语义码页判定（`0x0300-0x03FF`） |
| `is_non_text_key(int)` | 返回 `bool` | 非文本键码 = Ctrl 页或鼠标页，文本输入插入字符前先排除 |
| `mouse_key(const terminal_mouse_event&)` | 返回 `int` | 滚轮折键（`wheel_delta >= 0` 给上滚、负数给下滚），点击与移动返回 `0` |

选址理由：Ctrl 键码页占 `0x0200-0x021F`（`kPasteKey = 0x0216` 已占位），特殊键页占 `0x0100-0x0108`，`0x0300` 起与两者及 ASCII、UTF-8 字节域全部错开。注意该区间落在控件的字符插入窗口（`0x100` 起）之内，所以鼠标码必须参与非文本键判定，否则会被 [text_input.md](./control/text_input.md)、[widgets.md](./control/widgets.md) 当字符插进文本；两处的排除条件已统一改为 `is_non_text_key`，`kPasteKey` 的粘贴分支仍在其之前，粘贴语义不受影响。

验收测试：[tests/ui/test_terminal_mouse.cpp](../../../../tests/ui/test_terminal_mouse.cpp)（码页不重叠、折键、模式开关与恢复、报文解码、文本输入不误插），经 `mylib_add_simple_test` 注册 CTest。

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
static constexpr int kCtrlKeyBase = 0x0200;
static constexpr int kPasteKey = kCtrlKeyBase | 0x16;
static constexpr int ctrl_key(char letter);
bool kbhit() const;
input_event poll_event_nowait();
int read_key_nowait();
std::optional<terminal_mouse_event> read_mouse_nowait();
int read_key();
static int translate_key(WCHAR unicode_char, WORD scan_code, DWORD control_state);
static int translate_posix_byte(int raw_byte);
static input_event translate_record(const INPUT_RECORD& rec);
```

| 返回值 | 含义 |
|---|---|
| `kbhit` | 输入队列是否有记录（含鼠标事件）；POSIX 恒 `false` |
| `poll_event_nowait` | 下一条有效事件；队列空或全部被忽略时 `type == none` |
| `read_key_nowait` | 下一个按键码；鼠标事件被暂存后跳过，无事件返回 `KEY_NONE` |
| `read_mouse_nowait` | 最近暂存的鼠标事件，取走即清空；无则 `std::nullopt` |
| `read_key` | 阻塞读一个按键；句柄异常时返回 `0` 兜底；POSIX 读 `std::cin.get()` 后经 `translate_posix_byte` 翻译，EOF 返回 `KEY_NONE` |
| `translate_key` | Windows 键码翻译入口，规则见 [§3.4](#34-按键码) 与 §3.4.1 |
| `translate_posix_byte` | POSIX 控制字节翻译入口，平台无关纯函数，规则见 §3.4.1 |
| `translate_record` | 输入记录到 `input_event` 的翻译链，按键码按 §3.4 |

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

### 4.6 VT 鼠标跟踪与鼠标报文解码

```cpp
static constexpr const char* kVtMouseEnableSeq;    // 开启序列
static constexpr const char* kVtMouseDisableSeq;   // 恢复序列
bool enable_mouse_tracking();                      // 开启（幂等），返回是否真正开启
bool disable_mouse_tracking();                     // 关闭并恢复（幂等），返回是否真正关闭
[[nodiscard]] bool is_mouse_tracking_enabled() const;
static int decode_vt_event(std::string_view bytes, input_event& out);
static int decode_vt_key_codes(const std::vector<int>& codes, input_event& out);
```

模式开关（与实现一致）：

| 项 | 口径 |
|---|---|
| 开启序列 | `ESC[?1000h` + `ESC[?1002h` + `ESC[?1006h`（基础点击 + 按钮事件跟踪 + SGR 扩展报文，即 1000/1002/1006 组合，优先 1006） |
| 恢复序列 | `ESC[?1006l` + `ESC[?1002l` + `ESC[?1000l`（按开启的逆序关闭） |
| 开启 / 恢复时机 | 进入原始模式或进入 TUI 时开启，退出时恢复；examples/灵枢 的 `TuiSessionGuard` 在 `enable_raw_mode` 成功后开启、析构时关闭，`shutdown()` 在已初始化分支里兜底关闭 |
| 幂等 | 已开启再调 `enable_mouse_tracking` 不输出并返回 `false`；已关闭再调 `disable_mouse_tracking` 同理 |
| 输出 | 两条序列都写 `std::cout` 并 `std::flush`，与本模块其余终端控制一致 |
| 平台 | 序列本身平台无关；Windows 控制台另有原生 `MOUSE_EVENT` 通路（`enable_raw_mode` 已开 `ENABLE_MOUSE_INPUT`），本序列让 ConPTY 与 VT 终端这类宿主也产生鼠标报文 |

报文解码（`decode_vt_event`，纯函数）：

| 返回值 | 含义 |
|---|---|
| 大于 0 | 本次消费的字节数，事件写入 `out` |
| 0 | 报文不完整（只有 `ESC[` 前缀、字段未结束、基础报文缺字节），需更多字节 |
| -1 | 前缀不是鼠标报文（裸 ESC、普通可打印字节、方向键等其他 CSI），调用方按普通按键处理 |

| 报文 | 形态 | 产出 |
|---|---|---|
| SGR 按下 | `ESC[<b;x;yM` | `press`；按钮码 0/1/2（左/中/右）映射为 button 1/4/2；坐标 1 基转 0 基 |
| SGR 释放 | `ESC[<b;x;ym` | 消费字节但 `type` 保持 `none`（释放对 UI 无意义） |
| SGR 滚轮 | `b` 带位 64：64 上滚、65 下滚 | `wheel`，`wheel_delta` = +120 / -120 |
| SGR 移动 | `b` 带位 32 | `move`；1002 只在按住按钮时上报，按钮码 0 解释为左键拖动（button = 1） |
| 基础报文 | `ESC[M Cb Cx Cy`，各字节 = 码值 + 32，坐标 1 基 | 与 SGR 同口径；不完整返回 0 |

按键组装路径（`decode_vt_key_codes`）：VT 输入已启用的宿主把报文按按键送达，`poll_event_nowait()` / `read_key()` 读到 ESC 键时向前窥看至多 `kVtMousePeekLimit`（16）条记录，能组装成鼠标报文就消费掉 ESC 之后的相应记录并返回 `type == mouse` 的事件；组装失败则原样返回 ESC 键，队列保持不动。非鼠标 CSI（如方向键 `ESC[A`）返回 -1，不会被吞掉。键码必须落在 0-255，超出单字节的键码（如方向键键码）直接判非鼠标报文。

验收测试：[tests/ui/test_terminal_mouse.cpp](../../../../tests/ui/test_terminal_mouse.cpp)。

### 4.7 namespace utils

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
| 未开鼠标跟踪就调 `disable_mouse_tracking` | 不输出也不改状态（幂等），终端不会收到多余序列 | 幂等分支 |
| 已初始化调用 `shutdown` | 除恢复 raw 模式外还兜底关闭鼠标跟踪 | `shutdown` 分支 |
| 报文只到一半 | `decode_vt_event` 返回 0，调用方继续攒字节；按键组装路径此时返回 ESC 键 | 解码分支 |
| ESC 后面跟方向键 | `decode_vt_event` 返回 -1，组装失败，ESC 与方向键序列按既有键码语义处理 | 前缀判定 |
| `read_key_nowait` 连续收到多个鼠标事件 | 只保留最后一个（`pending_mouse_` 覆盖） | 与实现一致 |
| `read_key` 阻塞回退遇到鼠标 | 暂存后继续等按键 | 与实现一致 |
| POSIX 平台 `enable_raw_mode` | 返回 `false`（既有桩），输入经 `std::cin.get()` 读字节后由 `translate_posix_byte` 翻译为键码 | 非 Windows 分支 |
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

**怎么在 TUI 里绑定 Ctrl 快捷键？** 用 `terminal_ui_manager::ctrl_key('s')` 拿 Ctrl+S 的键码（`0x0213`），与 `translate_key` / `translate_posix_byte` 的产出同口径；`Ctrl+H` `Ctrl+I` `Ctrl+J` `Ctrl+M` 在 POSIX 上不可与退格 / Tab / 换行 / 回车区分，绑定快捷键时避开这四个字母。

**TUI 里鼠标点了没反应？** 先确认已开鼠标跟踪：进入原始模式后调用 `enable_mouse_tracking()`（examples/灵枢 的 `TuiSessionGuard` 已配对），退出时 `disable_mouse_tracking()` 恢复。Windows 控制台走原生 `MOUSE_EVENT` 通路，ConPTY 与 VT 终端还要靠这条序列才会送鼠标报文；事件到手后由应用侧做命中测试分派到自己的控件区（灵枢的自写命中测试见 [tui.md](../../examples/灵枢/tui.md) 第 6 章）。

**鼠标折键会污染文本输入吗？** 不会。鼠标码固定在 `0x0300-0x03FF`，与 `kPasteKey`（`0x0216`）等 Ctrl 码页不重叠，且 `text_input` / `widgets` 的插入条件统一走 `is_non_text_key`，两页键码都在插入前被排除。

**`terminal_config` 里 `enable_ansi_colors` 等字段设置了没反应？** `enable_ansi_colors`、`hide_cursor_during_render`、`default_foreground` 只存不消费，行为由渲染路径的 ANSI 输出决定（与实现一致）。`default_background` 只被 [control/spinner.md](./control/spinner.md) 的 `animate()` 使用。要控颜色，直接改传给绘制函数的 `terminal_color` 或主题。
