# color 开发手册

> 模块文件：`include/UI/Terminal/color.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：终端颜色模型（16 色 / 256 色 / RGB / Hex）、ANSI 前景背景转义生成、内置主题色常量与文本样式转义。
> 交叉链接：[README.md](README.md)、[types.md](./types.md)、[theme.md](./theme.md)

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
| [theme.md](./theme.md) | 调色板与主题切换 | 主题字段全部是本模块的 `terminal_color` |
| [types.md](./types.md) | 几何与 `cell_flags` | `style_escape::from_flags` 消费 `cell_flags` |
| [canvas.md](./canvas.md) | 逐格绘制 | 单元格的前景、背景存 `terminal_color` |

设计要点：

1. 颜色值编译期构造（`constexpr` 工厂函数），`colors::` 命名空间提供全局常量。
2. 一个 `terminal_color` 同时携带模式（16 色 / 256 色 / 真彩）与透明标志，ANSI 生成统一走 `to_foreground_ansi()` / `to_background_ansi()`。
3. 文本样式（粗体、斜体等）与颜色分离，由 `style_escape` 单独生成转义。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/color.h"
```

头文件内部相对引入：

```text
color.h
└── ../../message/ansi.hpp → include/message/ansi.hpp（ANSI 转义常量，message 模块提供）
```

标准库依赖：`<cstdint>`、`<string>`、`<string_view>`；另引入本目录 `types.h`（`cell_flags`）。链接目标：无独立编译单元，但 ANSI 常量来自 message 模块，示例工程需把 `include/` 整体加入包含路径。

## 3. 类型定义

### 3.1 enum class color : uint8_t（16 色标准色）

| 枚举值 | 序号 | 含义 | 典型触发场景 |
|---|---|---|---|
| `black` | 0 | 黑 | 深色前景 |
| `red` | 1 | 红 | 错误 |
| `green` | 2 | 绿 | 成功 |
| `yellow` | 3 | 黄 | 警告 |
| `blue` | 4 | 蓝 | 链接 |
| `magenta` | 5 | 品红 | 强调 |
| `cyan` | 6 | 青 | 信息 |
| `white` | 7 | 白 | 常规文本 |
| `bright_black` | 8 | 亮黑（灰） | 次要文本 |
| `bright_red` | 9 | 亮红 | 高优先级错误 |
| `bright_green` | 10 | 亮绿 | 高亮成功 |
| `bright_yellow` | 11 | 亮黄 | 高亮警告 |
| `bright_blue` | 12 | 亮蓝 | 高亮链接 |
| `bright_magenta` | 13 | 亮品红 | 高亮强调 |
| `bright_cyan` | 14 | 亮青 | 高亮信息 |
| `bright_white` | 15 | 亮白 | 标题 |
| `default_color` | 16 | 终端默认色 | 跟随终端配色 |
| `transparent` | 17 | 透明标记 | 覆盖绘制时不改底色 |

### 3.2 struct rgb_color

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `r` | `uint8_t` | `0` | 红 |
| `g` | `uint8_t` | `0` | 绿 |
| `b` | `uint8_t` | `0` | 蓝 |

方法：`constexpr rgb_color()`、`constexpr rgb_color(uint8_t r, uint8_t g, uint8_t b)`、`operator==` / `operator!=`、`static constexpr rgb_color from_hex(uint32_t hex)`（按 `0xRRGGBB` 取三个字节）。

### 3.3 enum class color_mode : uint8_t

| 枚举值 | 含义 | 生成的 ANSI |
|---|---|---|
| `default_mode` | 终端默认 / 透明 | `ansi::reset` |
| `standard_16` | 16 色 | `ansi::red` 一类常量 |
| `color_256` | 256 色索引 | `ansi::color_256(index)` / `ansi::bg_color_256(index)` |
| `true_color` | 24 位真彩 | `ansi::true_color(r,g,b)` / `ansi::bg_true_color(r,g,b)` |

### 3.4 class terminal_color（私有字段）

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `mode_` | `color_mode` | `default_mode` | 颜色模式 |
| `standard_color_` | `color` | `default_color` | 16 色取值 |
| `color_index_` | `uint8_t` | `0` | 256 色索引 |
| `rgb_` | `rgb_color` | `{0,0,0}` | 真彩取值 |
| `is_transparent_` | `bool` | `false` | 透明标志 |

### 3.5 namespace colors 预设常量

基础常量：`colors::black` … `colors::bright_white`（对应 `from_standard`）、`colors::default_color` 与别名 `colors::default_col`、`colors::transparent`。扩展常量（真彩）：

| 常量 | 色值 | 常量 | 色值 |
|---|---|---|---|
| `dark_gray` / `gray` | 等于 `bright_black` | `orange` | `#ffa500` |
| `light_gray` | 256 色索引 252 | `pink` | `#ffc0cb` |
| `purple` | `#800080` | `brown` | `#8b4513` |
| `lime` | `#00ff00` | `aqua` | `#00ffff` |
| `navy` | `#000080` | `teal` | `#008080` |
| `maroon` | `#800000` | `olive` | `#808000` |
| `silver` | `#c0c0c0` | `fuchsia` | `#ff00ff` |

主题命名空间 `colors::opencode`（13 个字段，色值见 [theme.md §3.2](./theme.md)）、`colors::minimal`（`bg=256(0)`、`fg=256(15)`、`accent=256(4)`、`success=256(2)`、`warning=256(3)`、`error=256(1)`、`dim=256(8)`）、`colors::light`（`bg=#ffffff`、`fg=#1e1e2e`、`accent=#1e66f5`、`success=#40a02b`、`warning=#df8e1d`、`error=#d20f39`、`dim=#9ca0b0`）。

## 4. API 参考

### 4.1 terminal_color 工厂函数

```cpp
constexpr static terminal_color from_standard(color c);
constexpr static terminal_color from_256(uint8_t index);
constexpr static terminal_color from_rgb(uint8_t r, uint8_t g, uint8_t b);
constexpr static terminal_color from_rgb(const rgb_color& rgb);
constexpr static terminal_color from_hex(uint32_t hex);
constexpr static terminal_color default_color();
constexpr static terminal_color transparent();
```

| 参数 | 说明 |
|---|---|
| `c` | 16 色枚举值 |
| `index` | 256 色索引（0 至 255） |
| `r, g, b` / `rgb` | 真彩分量 |
| `hex` | `0xRRGGBB` 格式整数 |

全部返回新对象，不设失败分支（与实现一致）。

### 4.2 ANSI 生成与访问

```cpp
[[nodiscard]] std::string to_foreground_ansi() const;
[[nodiscard]] std::string to_background_ansi() const;
[[nodiscard]] constexpr color_mode mode() const;
[[nodiscard]] constexpr bool is_transparent() const;
[[nodiscard]] constexpr color standard_color() const;
[[nodiscard]] constexpr uint8_t color_index() const;
[[nodiscard]] constexpr rgb_color rgb() const;
constexpr bool operator==(const terminal_color& other) const;
```

| 返回值 | 含义 |
|---|---|
| `to_foreground_ansi` | 前景色转义序列；`default_mode` 返回 `ansi::reset` |
| `to_background_ansi` | 背景色转义序列；`default_mode` 返回 `ansi::reset` |
| `operator==` | 先比 `mode_`，再按模式比较对应字段（`default_mode` 恒相等） |

处理流程（`to_foreground_ansi`，与实现一致）：

1. `default_mode`：返回 `ansi::reset`。
2. `standard_16`：查 `standard_to_foreground_ansi()` 映射表；枚举值为 `default_color` / `transparent` 时走 `default` 分支返回 `ansi::reset`。
3. `color_256`：返回 `ansi::color_256(color_index_)`。
4. `true_color`：返回 `ansi::true_color(rgb_.r, rgb_.g, rgb_.b)`。

背景生成走同构流程，使用 `ansi::bg_*` 系列。

### 4.3 struct style_escape（文本样式转义）

```cpp
[[nodiscard]] static std::string bold();
[[nodiscard]] static std::string dim();
[[nodiscard]] static std::string italic();
[[nodiscard]] static std::string underline();
[[nodiscard]] static std::string blink();
[[nodiscard]] static std::string reverse();
[[nodiscard]] static std::string hidden();
[[nodiscard]] static std::string strikethrough();
[[nodiscard]] static std::string reset();
[[nodiscard]] static std::string from_flags(cell_flags flags);
```

| 参数 | 说明 |
|---|---|
| `flags` | [types.md §3.4](./types.md) 的 `cell_flags` 组合 |

`from_flags` 逐位检查 8 个标志，命中即追加对应 `ansi::` 常量，顺序为 bold、dim、italic、underline、blink、reverse、hidden、strikethrough（与实现一致）；`none` 不追加任何内容。

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| `transparent()` 生成 ANSI | 与 `default_color()` 相同，输出 `ansi::reset` | 透明只被 `is_transparent()` 暴露，生成分支未区分 |
| `transparent() == default_color()` | `true` | `operator==` 不比较 `is_transparent_`（与实现一致） |
| 16 色传入 `color::transparent` | 输出 `ansi::reset` | 映射表 `default` 分支 |
| `from_256(300)` | 按 `uint8_t` 截断后取索引 | 参数类型即截断边界 |
| `from_hex(0x123456)` | r=0x12、g=0x34、b=0x56 | 移位取字节顺序与实现一致 |

> ⚠️ 需要用透明语义做"覆盖绘制时保留底层背景"时，不要依赖 ANSI 输出，生成函数对透明与否一视同仁。正确写法是在调用侧判断 `is_transparent()` 并跳过背景写入。

```cpp
if (!bg.is_transparent())
    out += bg.to_background_ansi();
```

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/color.h"
#include <iostream>

using namespace ui::terminal;

int main() {
    auto c1 = terminal_color::from_standard(color::red);
    auto c2 = terminal_color::from_256(196);
    auto c3 = terminal_color::from_hex(0x1e1e2e);

    std::cout << c1.to_foreground_ansi().empty() << "\n";
    std::cout << (c2.mode() == color_mode::color_256) << "\n";
    std::cout << (c3.rgb() == rgb_color{0x1e, 0x1e, 0x2e}) << "\n";

    std::cout << style_escape::from_flags(cell_flags::none).empty() << "\n";
    std::cout << (terminal_color::transparent() == terminal_color::default_color()) << "\n";
    return 0;
}
```

预期输出：

```text
0
1
1
1
1
```

> 示例刻意不打印转义序列的内容与长度：`ansi::` 常量定义在 `include/message/ansi.hpp`，不在本次授权读取范围内，具体字节未核对，列入交付说明的待确认清单。

## 8. 常见问题

**`from_standard(color::transparent)` 和 `transparent()` 一样吗？** 工厂路径不同但输出一致：两者都落在 `default_mode` 且 ANSI 为 `ansi::reset`。差别在 `is_transparent()`：只有 `transparent()` 会置真。

**颜色和粗体怎么一起输出？** 先输出颜色转义再输出样式转义即可，两者互不覆盖，最后一次 `ansi::reset` / `style_escape::reset()` 统一还原。
