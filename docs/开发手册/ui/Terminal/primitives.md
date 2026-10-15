# primitives 开发手册

> 模块文件：`include/UI/Terminal/primitives.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：在 `canvas` 之上的高级绘制原语：对齐 / 多行文本、圆形、进度条、表格、阴影、带标题边框、按钮、分隔线、复选框与单选框。
> 交叉链接：[README.md](README.md)、[canvas.md](./canvas.md)、[theme.md](./theme.md)、[i18n.md](./i18n.md)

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
| [canvas.md](./canvas.md) | 逐格绘制与渲染 | 所有函数的第一个参数都是 `canvas&` |
| [i18n.md](./i18n.md) | 文本翻译 | 文本类函数先过 `tr()` / `tr_format()` |
| [theme.md](./theme.md) | 主题配色 | 默认色参数取 `colors::opencode::*` 常量 |

设计要点：

1. 全部为 `inline` 自由函数，位于 `ui::terminal::primitives`，无状态。
2. 默认配色是 OpenCode 深色（`colors::opencode`），每个函数都可用参数覆盖。
3. 文本入口统一走 i18n：`draw_aligned_text` 与 `draw_titled_border` / `draw_button` 用 `tr()`，`draw_multiline_text` 用 `tr_format()`（与实现一致）。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/primitives.h"
```

头文件内部相对引入：

```text
primitives.h
├── canvas.h → include/UI/Terminal/canvas.h（画布）
└── i18n.h   → include/UI/Terminal/i18n.h（tr / tr_format）
```

标准库依赖：`<string>`、`<string_view>`、`<vector>`、`<algorithm>`、`<cmath>`。链接目标：`mylib_ui_terminal`（经 canvas 依赖）。

## 3. 类型定义

本模块不定义新类型。复用 [types.md](./types.md) 的 `rect` / `point` / `horizontal_align` / `vertical_align` / `border_style` / `fill_mode` / `direction` 与 [color.md](./color.md) 的 `terminal_color` / `cell_flags`。

## 4. API 参考

### 4.1 文本

```cpp
inline void draw_aligned_text(canvas& cvs, const rect& area, std::string_view text,
                              horizontal_align h_align = horizontal_align::left,
                              vertical_align v_align = vertical_align::top,
                              const terminal_color& fg = terminal_color::default_color(),
                              const terminal_color& bg = terminal_color::default_color(),
                              cell_flags flags = cell_flags::none);

inline void draw_multiline_text(canvas& cvs, const rect& area, std::string_view text,
                                const terminal_color& fg = terminal_color::default_color(),
                                const terminal_color& bg = terminal_color::default_color(),
                                cell_flags flags = cell_flags::none);
```

| 参数 | 说明 |
|---|---|
| `cvs` | 目标画布 |
| `area` | 文本区域，`is_empty()` 直接返回 |
| `text` | UTF-8 文本；`draw_aligned_text` 过 `tr()`，`draw_multiline_text` 过 `tr_format()` |
| `h_align` / `v_align` | 对齐方式，见 [types.md §3.5](./types.md) |
| `flags` | 文本样式 |

处理流程（`draw_aligned_text`，与实现一致）：

1. 翻译文本并按 `string_width` 得到完整文本宽度 `txt_w`。
2. 水平：`center` 取 `area.x + (area.width - txt_w) / 2`，`right` 取 `area.x + area.width - txt_w`，`left` 用 `area.x`；垂直：`center` 取 `area.y + area.height / 2`，`bottom` 取 `area.y + area.height - 1`，`top` 用 `area.y`。
3. 文本按 `area.width` 截断后画到 `(x, y)`。

处理流程（`draw_multiline_text`，与实现一致）：

1. 逐字符累加显示宽度；遇到 `\n` 画出当前行并换行。
2. 当前行再放不下时先画当前行、换行，再把该字符作为新行行首。
3. 超出 `area.height` 的行丢弃；末段剩余文本截断到 `area.width` 画出。

### 4.2 图形

```cpp
inline void draw_circle(canvas& cvs, int cx, int cy, int radius, char32_t ch = U'●',
                        const terminal_color& fg = terminal_color::default_color(),
                        const terminal_color& bg = terminal_color::default_color(),
                        fill_mode mode = fill_mode::outline);
```

| 参数 | 说明 |
|---|---|
| `cx, cy` | 圆心单元格 |
| `radius` | 半径（格），`<= 0` 直接返回 |
| `mode` | `outline` 只画 `(radius-1)² < x²+y² <= radius²` 的环，`filled` 画 `x²+y² <= radius²` 的实心圆（与实现一致） |

### 4.3 进度条

```cpp
inline void draw_progress_bar(canvas& cvs, const rect& area, float progress,
                              const terminal_color& fill_color = colors::opencode::accent,
                              const terminal_color& empty_color = colors::opencode::dim,
                              const terminal_color& text_color = colors::opencode::fg,
                              bool show_text = true,
                              char32_t fill_char = U'█',
                              char32_t empty_char = U'░');

inline void draw_progress_bar_with_text(canvas& cvs, const rect& area, float progress,
                                        std::string_view text = "",
                                        const terminal_color& fill_color = colors::opencode::accent,
                                        const terminal_color& empty_color = colors::opencode::dim,
                                        const terminal_color& text_color = colors::opencode::fg);
```

| 参数 | 说明 |
|---|---|
| `progress` | 进度 0 到 1，越界先 `std::clamp` |
| `fill_char` / `empty_char` | 填充段 / 空白段字符，单元格前景与背景同色 |
| `show_text` | 是否叠加百分比文本（`draw_progress_bar` 专用） |
| `text` | 叠加的自定义文本（`draw_progress_bar_with_text`，空串则不叠文本） |

| 返回值 / 失败点 | 行为 |
|---|---|
| `area.is_empty()` | 直接返回 |
| `progress` 越界 | 钳到 `[0,1]` 后计算 `fill_width = int(progress * area.width)` |

两个版本的差别：`draw_progress_bar` 用块字符 `█` / `░` 并默认显示 `NN%`；`draw_progress_bar_with_text` 用空格（颜色走背景）且仅在 `text` 非空时叠加居中文本，文本背景为 `terminal_color::transparent()`（与实现一致）。

### 4.4 表格

```cpp
inline void draw_table(canvas& cvs, const point& pos,
                       const std::vector<int>& column_widths, int row_count,
                       const terminal_color& border_fg = terminal_color::default_color(),
                       const terminal_color& border_bg = terminal_color::default_color(),
                       border_style style = border_style::single);
```

| 参数 | 说明 |
|---|---|
| `pos` | 表格左上角 |
| `column_widths` | 各列宽度（格数），空表直接返回 |
| `row_count` | 行数（含表头行），`<= 0` 直接返回 |

外框尺寸：宽 `1 + Σ(w+1)`，高 `row_count + 1`。列分隔竖线画在各列右侧相邻格（最后一列右侧不画）；行分隔线从 `pos.y + 2` 起共 `row_count - 1` 条，逐行下移（与实现一致）。只画表格线，单元格内容由调用方填。

### 4.5 装饰

```cpp
inline void draw_shadow(canvas& cvs, const rect& area, int shadow_size = 1,
                        const terminal_color& shadow_color = terminal_color::from_standard(color::black));

inline void draw_titled_border(canvas& cvs, const rect& area, std::string_view title,
                               border_style style = border_style::single,
                               const terminal_color& border_fg = colors::opencode::border,
                               const terminal_color& border_bg = colors::opencode::bg,
                               const terminal_color& title_fg = colors::opencode::accent,
                               const terminal_color& title_bg = colors::opencode::bg);

inline void draw_button(canvas& cvs, const rect& area, std::string_view text,
                        const terminal_color& fg = colors::opencode::fg,
                        const terminal_color& bg = colors::opencode::accent,
                        bool pressed = false);
```

| 参数 | 说明 |
|---|---|
| `shadow_size` | 阴影厚度（格），`<= 0` 直接返回 |
| `shadow_color` | 阴影背景色，只改字符为空格的格子 |
| `title` | 边框标题，经 `tr()` 后截断到 `area.width - 4`，画在 `(area.x + 2, area.y)` |
| `pressed` | `false` 时在按钮上方一行与右侧一列画亮灰立体边（与实现一致） |

`draw_button` 先用 `fg` / `bg` 铺满区域，文本截断到 `area.width` 后居中。

### 4.6 小控件

```cpp
inline void draw_separator(canvas& cvs, int x, int y, int length,
                           direction dir = direction::horizontal,
                           char32_t ch = U'─',
                           const terminal_color& fg = terminal_color::default_color(),
                           const terminal_color& bg = terminal_color::default_color());

inline void draw_checkbox(canvas& cvs, int x, int y, bool checked, bool focused = false,
                          const terminal_color& fg = terminal_color::default_color(),
                          const terminal_color& bg = terminal_color::default_color());

inline void draw_radio(canvas& cvs, int x, int y, bool selected, bool focused = false,
                       const terminal_color& fg = terminal_color::default_color(),
                       const terminal_color& bg = terminal_color::default_color());
```

| 参数 | 说明 |
|---|---|
| `length` | 分隔线长度，`<= 0` 直接返回 |
| `dir` | `horizontal` 横线 / `vertical` 竖线 |
| `checked` / `selected` | 勾选 / 选中状态，字符分别为 `☑`(U+2611) 与 `☐`(U+2610)、`◉`(U+25C9) 与 `○`(U+25CB) |
| `focused` | 加 `cell_flags::underline` |

## 5. 行为详解

### 5.1 对齐文本超宽

`draw_aligned_text` 的对齐坐标按翻译后的完整宽度计算，但画的是截断文本。文本宽于区域时 `center` / `right` 会得到小于 `area.x` 的起点，截断后的文本会越出区域左边界（与实现一致）。

> ⚠️ 给 `draw_aligned_text` 传可能超宽的文本时，先自行 `truncate_utf8(text, area.width)` 再调用，保证对齐坐标与绘制宽度一致。

```cpp
std::string t = text_utils::truncate_utf8(text, area.width);
primitives::draw_aligned_text(cvs, area, t, horizontal_align::center);
```

### 5.2 表格线的几何细节

`column_widths = {3}`、`row_count = 2` 时的行分隔线布局（`pos.x = 0`）：

```text
│    │      ← draw_border 画的右边界
├──┤│      ← 行分隔线：├ 起头，横线 3 格，┤ 落在最后一个数据列末格
```

`┤` 写在最后一列的末格而不是右边界格，右边界竖线不被行分隔线覆盖（与实现一致）。期望 `├───┤` 闭合到右边界时，调用方需自行补 `┤` 到 `pos.x + total_width - 1`。

### 5.3 进度条与阴影的细节

| 场景 | 行为 | 依据 |
|---|---|---|
| `progress = 0.5`、宽 3 | `fill_width = 1`（截断取整） | `static_cast<int>` |
| `draw_progress_bar` 的百分比 | `int(progress * 100)` 后拼 `"%"` | 与实现一致 |
| 阴影落在非空格单元格 | 保持原字符不变 | 只对 `character == U' '` 改背景 |
| 阴影的两段 | 下方横带与右侧竖带，右下角重叠 | 两段循环区域相交 |
| `draw_multiline_text` 的 `\r` | 普通宽度 0 字符，不换行 | 只识别 `\n` |

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/primitives.h"
#include <iostream>

using namespace ui::terminal;

int main() {
    canvas cvs(30, 8);
    cvs.clear();

    primitives::draw_titled_border(cvs, rect{0, 0, 30, 8}, "面板", border_style::rounded);
    primitives::draw_progress_bar(cvs, rect{2, 2, 20, 1}, 0.5f);
    primitives::draw_button(cvs, rect{2, 4, 10, 1}, "OK", 
                            colors::opencode::fg, colors::opencode::accent, true);
    primitives::draw_checkbox(cvs, 15, 4, true, false);

    std::cout << (cvs.get_cell(2, 2).character == U'█') << "\n";   // 0.5*20=10 格填充
    std::cout << (cvs.get_cell(11, 2).character == U'░') << "\n";
    std::cout << (cvs.get_cell(2, 2).background == colors::opencode::accent) << "\n";
    return 0;
}
```

预期输出：

```text
1
1
1
```

## 8. 常见问题

**进度条的文本为什么颜色透明？** 叠加文本用 `terminal_color::transparent()` 作背景，避免覆盖进度条自身的填充色。终端输出侧对透明背景不发背景转义（[canvas.md §5.5](./canvas.md)）。

**`draw_table` 画完为什么行内容盖住分隔线？** 表格线先画，后续 `set_char` / `draw_text` 写行内容会覆盖线。要么先画内容再画表，要么按 §5.2 的几何避开分隔行。

**按钮的立体边画在上方和右侧？** 是。`pressed == false` 时在 `area.y - 1` 一行画 `▀`、`area.x + area.width` 一列画 `█`，颜色为 `bright_black`。按钮贴着画布上边界时上方那行被 `is_valid` 判定丢弃。
