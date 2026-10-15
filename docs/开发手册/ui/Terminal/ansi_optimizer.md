# ansi_optimizer 开发手册

> 模块文件：声明 `include/UI/Terminal/ansi_optimizer.h` + 实现 `src/UI/Terminal/ansi_optimizer.cpp`
> 职责：ANSI 转义序列优化器，缓存光标位置、前景背景色与样式状态，只在状态变化时输出序列。
> 交叉链接：[README.md](README.md)、[canvas.md](./canvas.md)、[console_writer.md](./console_writer.md)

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
| [canvas.md](./canvas.md) | 组装帧 | 逐格状态经本类转换为压缩后的序列流 |
| [console_writer.md](./console_writer.md) | 写终端 | `finish()` 的结果交给 `write_frame` |

设计要点：

1. 状态缓存以"上一次发出的值"为准，重复的光标定位、颜色、样式直接跳过。
2. 原始序列（`append_raw`）内容未知，追加后一律作废全部缓存。
3. `make_style` 生成的序列以 SGR reset 开头，因此样式变化会连带作废颜色缓存。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/ansi_optimizer.h"
```

头文件内部无相对引入。标准库依赖：`<cstddef>`、`<cstdint>`、`<string>`；实现文件另用 `<cstdio>`（`snprintf`）、`<cstring>`、`<utility>`。链接目标：`mylib_ui_terminal`（与 [console_writer.md](./console_writer.md) 同一静态库目标）。

## 3. 类型定义

### 3.1 class ansi_optimizer（私有字段）

| 字段 | 类型 | 初始值 | 说明 |
|---|---|---|---|
| `buffer_` | `std::string` | 空，容量预留 16KB | 帧输出缓冲 |
| `last_row_` / `last_col_` | `int` | `-1` | 上次光标位置（1 基） |
| `last_fg_r_` / `last_fg_g_` / `last_fg_b_` | `int` | `-1` | 上次前景真彩 |
| `last_bg_r_` / `last_bg_g_` / `last_bg_b_` | `int` | `-1` | 上次背景真彩 |
| `last_style_` | `int` | `-1` | 上次样式位 |
| `cache_valid_` | `bool` | `false` | 缓存是否可信（`-1` 值配合该标志判"未知"） |

样式位定义（与实现一致）：

| 位 | 值 | 含义 | SGR 码 |
|---|---|---|---|
| `kStyleBold` | 1 | 粗体 | `1` |
| `kStyleDim` | 2 | 暗淡 | `2` |
| `kStyleItalic` | 4 | 斜体 | `3` |
| `kStyleUnderline` | 8 | 下划线 | `4` |

高 4 位（blink / reverse / hidden / strikethrough）本类不识别，需调用方走 `append_raw`（[canvas.md §5.5](./canvas.md) 就是这么做的）。

## 4. API 参考

### 4.1 构造与生命周期

```cpp
ansi_optimizer();
explicit ansi_optimizer(std::size_t capacity);
ansi_optimizer(const ansi_optimizer&) = delete;
ansi_optimizer& operator=(const ansi_optimizer&) = delete;
ansi_optimizer(ansi_optimizer&& other) noexcept;
ansi_optimizer& operator=(ansi_optimizer&& other) noexcept;
```

| 参数 | 说明 |
|---|---|
| `capacity` | 输出缓冲初始预留字节数；默认构造预留 16KB（与实现一致） |

移动后源对象缓存复位为未知、缓冲被移走，可安全重新 `begin_frame` 使用。

### 4.2 帧控制与状态追加

```cpp
void begin_frame();
void append_cursor_move(int row, int col);
void append_fg_color(uint8_t r, uint8_t g, uint8_t b);
void append_bg_color(uint8_t r, uint8_t g, uint8_t b);
void append_style(uint8_t flags);
void append_raw(const std::string& ansi_seq);
void append_raw(const char* ansi_seq);
void append_text(const char* text, std::size_t len);
const std::string& finish();
```

| 参数 | 说明 |
|---|---|
| `row` / `col` | 目标行列，1 基（与 ANSI 一致） |
| `r, g, b` | 真彩分量（0 至 255） |
| `flags` | 样式位（仅低 4 位有效） |
| `ansi_seq` | 原始 ANSI 序列 |
| `text` / `len` | 纯文本与其字节数 |

| 返回值 | 含义 |
|---|---|
| `finish()` | 帧缓冲常引用，不清空缓冲（与实现一致） |

处理流程（与实现一致）：

1. `begin_frame`：清空缓冲，全部缓存复位为 `-1` / `cache_valid_ = false`，因此每个 `append_*` 的首次调用必发序列。
2. `append_cursor_move` / `append_fg_color` / `append_bg_color` / `append_style`：与缓存相同且缓存有效时跳过，否则生成序列追加并更新缓存。
3. `append_style` 发出序列后把前景、背景缓存一并复位（样式序列以 reset 开头）。
4. `append_raw`：无条件追加（C 字符串版本传 `nullptr` 时什么都不做，也不动缓存），随后作废全部缓存。
5. `append_text`：追加文本字节，缓存保持不变。

### 4.3 查询与静态生成器

```cpp
const std::string& buffer() const noexcept;
std::size_t size() const noexcept;
bool empty() const noexcept;

static std::string make_cursor_move(int row, int col);      // "\033[row;colH"
static std::string make_fg_color(uint8_t r, uint8_t g, uint8_t b);  // "\033[38;2;r;g;bm"
static std::string make_bg_color(uint8_t r, uint8_t g, uint8_t b);  // "\033[48;2;r;g;bm"
static std::string make_style(uint8_t flags);               // "\033[0[;1][;2][;3][;4]m"
```

静态生成器公开供测试使用，不做状态缓存。`make_style(flags)` 以 `0`（SGR reset）开头，按位追加 `;1` / `;2` / `;3` / `;4`，`flags` 为 0 时输出 `"\033[0m"`（与实现一致）。

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| `begin_frame` 后第一次 `append_fg_color` | 必发序列 | `cache_valid_` 为假 |
| `append_raw("\033[0m")` 后再发相同颜色 | 重新发颜色序列 | raw 作废缓存 |
| `append_text` 之后 | 光标缓存仍是旧位置 | 文本不推进光标缓存（与实现一致） |
| `append_raw(nullptr)` | 无追加、缓存不变 | C 字符串分支判空 |
| 样式位含 blink（16）及以上 | 该位被忽略，序列不含对应码 | 只识别低 4 位 |
| 移动后继续使用源对象 | 需先 `begin_frame`，否则缓冲为空 | 移动带走缓冲并复位缓存 |

> ⚠️ `append_text` 不更新光标缓存。长文本之后想回到原坐标补写内容，缓存会认为光标还在原位而跳过定位序列。正确写法是文本之间需要绝对定位时显式调用 `append_raw(make_cursor_move(row, col))`，或先 `append_raw` 任意序列作废缓存。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/ansi_optimizer.h"
#include <iostream>

using namespace ui::terminal;

int main() {
    std::cout << (ansi_optimizer::make_cursor_move(5, 10) == "\033[5;10H") << "\n";
    std::cout << (ansi_optimizer::make_fg_color(255, 100, 50) ==
                  "\033[38;2;255;100;50m") << "\n";
    std::cout << (ansi_optimizer::make_style(3) == "\033[0;1;2m") << "\n";

    ansi_optimizer opt;
    opt.begin_frame();
    opt.append_fg_color(1, 2, 3);
    std::string first = opt.buffer();

    opt.append_fg_color(1, 2, 3);        // 相同颜色，跳过
    std::cout << (opt.buffer() == first) << "\n";

    opt.append_raw("\033[0m");           // 作废缓存
    opt.append_fg_color(1, 2, 3);        // 重新发出
    std::cout << (opt.size() > first.size()) << "\n";
    return 0;
}
```

预期输出：

```text
1
1
1
1
1
```

## 8. 常见问题

**`finish()` 之后缓冲还在吗？** 在。`finish` 只返回引用，下一帧必须 `begin_frame()` 清空，否则新内容会接在旧帧后面。

**为什么样式变化要重设颜色？** `make_style` 生成的序列以 `\033[0` 开头，终端会把前景背景一起复位。实现因此在 `append_style` 后作废颜色缓存，紧随其后的颜色追加会重新发出。调用方也要保证样式之后紧跟颜色设置（[canvas.md §5.5](./canvas.md) 的做法）。
