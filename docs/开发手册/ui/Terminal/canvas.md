# canvas 开发手册

> 模块文件：`include/UI/Terminal/canvas.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`；依赖的 `console_writer` / `ansi_optimizer` 各有实现文件）
> 职责：终端画布核心，逐格存储字符 / 颜色 / 样式，双缓冲差异渲染输出到终端。
> 交叉链接：[README.md](README.md)、[types.md](./types.md)、[color.md](./color.md)、[console_writer.md](./console_writer.md)、[ansi_optimizer.md](./ansi_optimizer.md)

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
| [primitives.md](./primitives.md) | 高级绘制（进度条、表格、按钮等） | 全部以 `canvas&` 为绘制目标 |
| [console_writer.md](./console_writer.md) | 帧原子写入 | `render` 经它输出整帧 |
| [ansi_optimizer.md](./ansi_optimizer.md) | 转义序列去重 | 渲染时消除冗余 ANSI 序列 |
| [Terminal/control/widget.h](./control/widget.md) | 控件基类 | 控件在 `canvas` 上绘制 |

设计要点：

1. 画布持有两个缓冲：当前帧 `buffer_` 与上一帧已渲染 `prev_buffer_`，行脏标记决定参与比对的行。
2. 输出走 `console_writer` 一次写入整帧，减少终端 I/O 与撕裂。
3. 多画布叠加用 `screen_state` 的屏幕归属判断，归属变化时强制全量重绘一次。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/canvas.h"
```

头文件内部相对引入：

```text
canvas.h
├── types.h              → include/UI/Terminal/types.h（几何类型、cell_flags）
├── color.h              → include/UI/Terminal/color.h（terminal_color、style_escape）
├── text_utils.h         → include/UI/Terminal/text_utils.h（UTF-8 解码、宽度）
├── console_writer.h     → include/UI/Terminal/console_writer.h（帧写入器，见 console_writer.md）
└── ansi_optimizer.h     → include/UI/Terminal/ansi_optimizer.h（ANSI 状态缓存，见 ansi_optimizer.md）
```

标准库依赖：`<iostream>`、`<vector>`、`<string>`、`<string_view>`、`<optional>`、`<algorithm>`、`<functional>`。链接目标：`mylib_ui_terminal`（`console_writer.cpp` 与 `ansi_optimizer.cpp` 编译出的静态库）。

可覆盖宏：

| 宏 | 默认行为 |
|---|---|
| `TERMINAL_LOG` | 未定义时本头文件补成空操作 `((void)0)`；可在包含前定义为自己的日志函数 |

## 3. 类型定义

### 3.1 struct cell

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `character` | `char32_t` | `U' '` | 字符；宽字符占位列存 `U'\0'` |
| `foreground` | `terminal_color` | `default_color()` | 前景色 |
| `background` | `terminal_color` | `default_color()` | 背景色 |
| `flags` | `cell_flags` | `none` | 样式标志 |

构造：`constexpr cell()`、`constexpr cell(char32_t ch, const terminal_color& fg = ..., const terminal_color& bg = ..., cell_flags f = cell_flags::none)`。方法：`is_default()`（字符为空格且双色为 `default_mode` 且无标志）、`operator==` / `operator!=`（四项全等，与实现一致）。

### 3.2 namespace screen_state

| 成员 | 签名 | 说明 |
|---|---|---|
| `owner` | `inline const void* owner = nullptr` | 当前屏幕内容所有者的画布地址 |
| `claim` | `inline void claim(const void* c)` | 声明 `c` 为屏幕所有者 |
| `owned_by` | `inline bool owned_by(const void* c)` | `owner == c` |

### 3.3 自由函数

```cpp
[[nodiscard]] inline bool same_style(const cell& a, const cell& b);
```

两单元格前景、背景、样式全同（不比字符）返回 `true`。

## 4. API 参考

### 4.1 构造与生命周期

```cpp
canvas() = default;
explicit canvas(int width, int height,
                const terminal_color& bg = terminal_color::default_color());
explicit canvas(const size& sz,
                const terminal_color& bg = terminal_color::default_color());
canvas(const canvas&) = delete;
canvas& operator=(const canvas&) = delete;
canvas(canvas&& other) noexcept;
canvas& operator=(canvas&& other) noexcept;
~canvas();
```

| 参数 | 说明 |
|---|---|
| `width` / `height` / `sz` | 画布尺寸（单元格数），非正尺寸得到空缓冲 |
| `bg` | 全局背景色，影响 `clear` 与渲染时的底色 |

构造即分配 `width*height` 的 `cell` 缓冲并同步全局 `ansi::reset`（见 §5.3）。移动构造/赋值转移 `reset_owned_`，拷贝被禁用（与实现一致）。析构时若拥有 `ansi::reset` 修改权则还原为 `"\033[0m"`。

### 4.2 尺寸与原点

```cpp
void resize(int width, int height);
void resize(const size& sz);
[[nodiscard]] constexpr int width() const;
[[nodiscard]] constexpr int height() const;
[[nodiscard]] constexpr size dimensions() const;
[[nodiscard]] constexpr rect bounds() const;
[[nodiscard]] constexpr point origin() const;
void set_origin(const point& pos);
```

| 返回值 | 含义 |
|---|---|
| `dimensions()` | `size{width_, height_}` |
| `bounds()` | `rect{0, 0, width_, height_}` |
| `origin()` | 渲染到屏幕时的偏移（默认 `{0,0}`） |

`resize` 重建缓冲并置 `first_render_ = true`（内容清空）；`set_origin` 置 `first_render_` 并 `mark_all_dirty()`。

### 4.3 背景与清空

```cpp
[[nodiscard]] terminal_color default_background() const;
void set_default_background(const terminal_color& bg);
void clear();
void clear(const terminal_color& bg);
void fill(const cell& c);
```

`clear()` 用 `{U' ', default_color(), default_bg_}` 填满；`clear(bg)` 先改默认背景再填充并同步 `ansi::reset`；`fill` 用给定单元格铺满。三者都 `mark_all_dirty()`。

### 4.4 单元格读写

```cpp
[[nodiscard]] bool is_valid(int x, int y) const;
[[nodiscard]] bool is_valid(const point& p) const;
void set_cell(int x, int y, const cell& c);
void set_cell(const point& p, const cell& c);
void set_char(int x, int y, char32_t ch);
void set_char(const point& p, char32_t ch);
void set_foreground(int x, int y, const terminal_color& color);
void set_background(int x, int y, const terminal_color& color);
void set_flags(int x, int y, cell_flags flags);
void add_flags(int x, int y, cell_flags flags);
[[nodiscard]] cell get_cell(int x, int y) const;
[[nodiscard]] cell get_cell(const point& p) const;
```

| 参数 | 说明 |
|---|---|
| `x, y` / `p` | 画布内坐标（0 起） |
| `c` | 整格内容 |
| `flags` | `set_flags` 整体替换，`add_flags` 按位或追加 |

写操作遇到越界坐标直接忽略；`get_cell` 越界返回默认 `cell{}`（与实现一致）。

### 4.5 文本绘制

```cpp
void draw_text(int x, int y, std::string_view text,
               const terminal_color& fg = terminal_color::default_color(),
               const terminal_color& bg = terminal_color::default_color(),
               cell_flags flags = cell_flags::none);
void draw_text(const point& p, std::string_view text, ...);          // 同上
void draw_text(int x, int y, std::u32string_view text, ...);         // 同上
void draw_text_bounded(int x, int y, int max_width, std::string_view text, ...);
void draw_text_bounded(int x, int y, int max_width, std::u32string_view text, ...);
void draw_text_in_rect(const rect& area, std::string_view text, ...);
void draw_text_in_rect(const rect& area, std::u32string_view text, ...);
```

| 参数 | 说明 |
|---|---|
| `x, y` | 起始单元格（左上） |
| `text` | UTF-8 或 UTF-32 文本 |
| `fg` / `bg` / `flags` | 整段文本的前景、背景、样式 |
| `max_width` | 最大显示列数，内部先 `truncate_utf8` / `truncate_utf32` |
| `area` | 绘制区域，`is_empty()` 直接返回；实际只用 `area.x`、`area.y`、`area.width`（与实现一致） |

处理流程（`draw_text(string_view)`，与实现一致）：

1. 逐字符 `decode_utf8`，取 `char_width` 作为该字符占用列数 `cw`。
2. 当前列合法时写入 `cell{codepoint, fg, bg, flags}`；`cw == 2` 时下一列写入占位 `cell{U'\0', fg, bg, flags}`。
3. 光标列 `cur_x += cw`（合法列之外继续推进，越界部分自然丢弃）。

### 4.6 图形绘制

```cpp
void draw_point(int x, int y, char32_t ch = U'\u2588', ...);
void draw_line(int x1, int y1, int x2, int y2, char32_t ch = U'\u2500', ...);
void draw_line_bounded(const rect& bounds, int x1, int y1, int x2, int y2,
                       char32_t ch = U'\u2500', ...);
void draw_horizontal_line(int x, int y, int length, char32_t ch = U'\u2500', ...);
void draw_vertical_line(int x, int y, int length, char32_t ch = U'\u2502', ...);
void draw_rect(int x, int y, int w, int h, char32_t ch = U'\u2588', ...,
               fill_mode mode = fill_mode::outline);
void draw_rect_bounded(const rect& bounds, int x, int y, int w, int h,
                       char32_t ch = U'\u2588', ..., fill_mode mode = fill_mode::outline);
void draw_border(int x, int y, int w, int h, border_style style = border_style::single, ...);
```

每组另提供接受 `point` / `rect` 的重载，参数语义相同。省略的 `fg` / `bg` 参数默认均为 `terminal_color::default_color()`。

| 参数 | 说明 |
|---|---|
| `ch` | 填充字符，默认值按函数见签名（块 `U+2588`、横线 `U+2500`、竖线 `U+2502`） |
| `x1,y1,x2,y2` | 线段端点，含两端 |
| `length` | 线段长度（格数） |
| `w, h` | 矩形宽高，`<= 0` 时直接返回 |
| `mode` | `outline` 画轮廓（默认），`filled` 整块填充 |
| `bounds` | 裁剪矩形，只画落在其中的格（`is_empty()` 直接返回） |
| `style` | 边框风格 [types.md §3.5](./types.md)；`ascii` 与未匹配值用 `-` / `|` / `+` |

处理流程：

1. `draw_line` / `draw_line_bounded`：Bresenham 逐格推进，端点含在内；`_bounded` 版本先 `bounds.contains(x,y)` 再写。
2. `draw_rect` 轮廓模式画上下横线加左右竖线；填充模式逐格铺满。
3. `draw_rect_bounded` 先 `bounds.intersected(rect{x,y,w,h})` 得裁剪矩形，再对裁剪结果执行 `draw_rect`。
4. `draw_border` 依风格选 6 个边角字符，先画 4 角再补边线（与实现一致）。

### 4.7 渲染

```cpp
void render();
void render_at(int screen_x, int screen_y);
void render_at(const point& screen_pos);
void render_region(const rect& region);
```

| 返回值 / 失败点 | 行为 |
|---|---|
| `width_ <= 0 \|\| height_ <= 0` | `render` 直接返回，零输出 |
| 本帧无任何变化 | `render` 不写终端（与实现一致） |
| `render_region` 区域与画布无交集 | 直接返回，零输出 |

处理流程（`render`，与实现一致）：

1. 屏幕归属不是本画布时置 `first_render_ = true` 并 `mark_all_dirty()`。
2. `optimizer_` 开帧并隐藏光标。
3. 首次/整体重绘：所有脏行按整行 `render_segment_optimized` 输出；否则逐行 `render_line_diff_optimized` 只输出变化区段。
4. 有变化时 `prev_buffer_ = buffer_`，经 `get_writer().write_frame(...)` 一次写入，`screen_state::claim(this)`。
5. 清掉 `first_render_` 与全部行脏标记。

`render_at`：屏幕位置与 `origin_` 不同则更新原点、整体重绘，然后等价 `render()`。`render_region`：对区域内每一行整段输出（不走差异），写入后声明归属，但不更新 `prev_buffer_`（与实现一致）。

### 4.8 画布间拷贝

```cpp
void copy_from(const canvas& source, const point& dest_pos = point{0, 0});
void copy_region_from(const canvas& source, const rect& src_rect, const point& dest_pos);
```

| 参数 | 说明 |
|---|---|
| `source` | 源画布 |
| `dest_pos` | 目标画布中的左上角位置 |
| `src_rect` | 源画布中被复制的区域 |

`copy_from` 复制源画布全部单元格；`copy_region_from` 复制 `src_rect.width * src_rect.height` 个单元格。两者都经 `set_cell` 写入，目标越界部分丢弃；`src_rect` 超出源画布时越界格取默认 `cell{}`（与实现一致）。

## 5. 行为详解

### 5.1 差异渲染与区段合并

行内变化区段间隔不超过 `MERGE_GAP = 3` 列时合并为一段，减少光标定位次数（与实现一致）。宽字符占位列（`U'\0'`）始终与其主字符同段重绘：段起点落在占位列会前扩一格，段终点落在占位列会后扩一格。

### 5.2 屏幕归属

| 场景 | 行为 |
|---|---|
| 同一画布连续 `render` | 归属不变，走差异渲染 |
| A 画布渲染后 B 渲染再回到 A | A 发现归属被 B 改写，本次全量重绘重建画面 |
| `render_region` | 同样声明归属 |

多画布叠加（父菜单 → 子菜单 → 返回）时，返回的一方依赖该机制重建画面。手动重建可对画布 `mark_all_dirty()`。

### 5.3 全局背景色与 `ansi::reset`

`set_default_background` / `clear(bg)` / 构造传入非默认非透明背景时，全局 `ansi::reset` 被改为 `"\033[0m" + bg.to_background_ansi()`，使任何 reset 后立即恢复底色；析构时还原 `"\033[0m"`。

> ⚠️ `ansi::reset` 是进程级全局量，多个不同底色的 `canvas` 并存时以最后一次同步者为准，先析构的画布会把 `ansi::reset` 还原成无底色版本。多画布场景统一底色，或在切换画布时显式 `set_default_background`。

### 5.4 文本边界

| 场景 | 行为 | 依据 |
|---|---|---|
| 控制字符（宽度 0） | 写入当前列后列不前进，后随字符覆盖同列 | `char_width` 为 0 |
| 非法 UTF-8 字节 | 解码为 `U'\0'` 写入当前列，列不前进 | [text_utils.md §5.1](./text_utils.md) |
| 宽字符恰好在右边界 | 主字符写入，占位列越界被丢弃 | `is_valid` 逐格判断 |
| `draw_text_in_rect` 的多行文本 | 不换行，只画第一行 | 仅用 `area.width` 截断 |

### 5.5 渲染细节

`render_segment_optimized` 每段先 reset 属性再应用默认背景；前景、背景、样式只在变化时输出；样式序列发出后立即重设本格颜色，避免样式 reset 冲掉主题色（与实现一致）。含 `blink` / `reverse` / `hidden` / `strikethrough` 的标志走 `style_escape::from_flags` 全量输出，优化器只缓存低 4 位样式。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/canvas.h"
#include <iostream>

using namespace ui::terminal;

int main() {
    canvas cvs(20, 5, colors::opencode::bg);
    cvs.clear();
    cvs.draw_border({0, 0, 20, 5}, border_style::rounded, colors::opencode::border);
    cvs.draw_text(2, 1, "中文ABC", colors::opencode::accent);

    // 宽字符"中"占 2 列：字符格 + 占位格
    std::cout << (cvs.get_cell(2, 1).character == U'中') << "\n";
    std::cout << (cvs.get_cell(3, 1).character == U'\0') << "\n";

    // draw_text_in_rect 只用宽度截断
    cvs.draw_text_in_rect(rect{1, 3, 5, 1}, "123456789");
    std::cout << (cvs.get_cell(5, 3).character == U'5') << "\n";
    std::cout << (cvs.get_cell(6, 3).character == U' ') << "\n";
    return 0;
}
```

预期输出：

```text
1
1
1
1
```

## 8. 常见问题

**`render()` 没有任何输出是 bug 吗？** 不是。缓冲与上一帧完全一致时本帧零 I/O，这是差异渲染的预期行为。想强制刷屏就 `mark_all_dirty()` 或换用 `render_region`。

**为什么画完宽字符后半列是 `U'\0'` 而不是空格？** 占位列存 `U'\0'` 表示"被主字符占满"，渲染时只推进光标不输出字符。手工 `set_char` 覆盖占位列会把宽字符撕成两半，改字符时连同主字符格一起重写。

**`copy_region_from` 的 `src_rect` 超出源画布会怎样？** 越界格读到默认 `cell{}`（空格 + 默认色），照常写入目标，不会报错。
