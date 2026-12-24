# console_output 开发手册

> 模块文件：`include/UI/Terminal/control/console_output.h`（全部实现内联在头文件中，无对应 `.cpp`）
> 职责：日志输出控件 `terminal_console_output`：五级日志、环形缓冲、ANSI 分段着色、滚动条；另有 `ansi_parse_to_runs` 等自由函数。
> 交叉链接：[../README.md](../README.md)、[widget.md](./widget.md)、[scroll_view.md](./scroll_view.md)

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

`console_output.h` 提供日志输出控件 `ui::terminal::terminal_console_output`，面向控制台式滚动日志场景。能力包括：五级日志着色、环形缓冲（可配置最大行数）、自动滚动到底部、行号、级别过滤、右缘滚动条。日志文本里内嵌的 ANSI SGR 颜色码会在 `append()` 时解析成分段着色，转义序列不会以字面量残留在显示文本中。

同文件还提供两个可独立使用的自由函数：`ansi_sgr_to_fg()`（SGR 参数转前景色）与 `ansi_parse_to_runs()`（文本分段解析）。

全部实现内联在头文件中，无对应 `.cpp` 文件。内部滚动复用 `terminal_scroll_view`，但渲染端自行绘制滚动条，不调用其渲染。

## 2. 引入方式与依赖

```cpp
#include <UI/Terminal/control/console_output.h>
```

命名空间：`ui::terminal`。

| 依赖 | 用途 |
|---|---|
| `widget.h` | 基类 `terminal_widget` |
| `scroll_view.h` | 内部滚动状态 `terminal_scroll_view` |
| `../primitives.h` | 绘制辅助 |
| `../color.h` | `terminal_color`（`from_256`、`from_hex`） |
| `../text_utils.h` | `truncate_utf8`、`string_width` |
| `<optional>` `<cstdint>` `<vector>` `<string>` `<deque>` `<algorithm>` | 标准库 |

构建归属：`mylib_UI`（INTERFACE 库）。基类与滚动视图的行为分别见 `widget.md`、`scroll_view.md`。

## 3. 类型定义

### 3.1 `log_level`

```cpp
enum class log_level { debug, info, warning, error, fatal };
```

枚举声明顺序即严重度顺序，级别过滤用 `>=` 比较。渲染色：`debug` 用 `pal.dim`，`info` 用 `pal.fg`，`warning` 用 `pal.warning`，`error` 与 `fatal` 都用 `pal.error`。

### 3.2 `ansi_run`

| 字段 | 类型 | 说明 |
|---|---|---|
| `text` | `std::string` | 该段可见文本，不含转义 |
| `fg` | `std::optional<terminal_color>` | 前景色。空表示用行级别默认色 |

### 3.3 `log_line`

| 字段 | 类型 | 说明 |
|---|---|---|
| `text` | `std::string` | 纯文本（已剥离颜色码） |
| `level` | `log_level` | 默认 `info` |
| `runs` | `std::vector<ansi_run>` | `append()` 解析填充；空表示按单色 `text` 绘制 |

## 4. API 参考

### 4.1 自由函数

```cpp
inline std::optional<terminal_color> ansi_sgr_to_fg(const std::vector<int>& p);
inline void ansi_parse_to_runs(const std::string& in,
                               std::vector<ansi_run>& runs,
                               std::string& plain);
```

`ansi_sgr_to_fg` 识别的参数（按顺序取第一个命中项立即返回）：

| 参数 | 结果 |
|---|---|
| `0` | `std::nullopt`（复位） |
| `30`～`37` | `terminal_color::from_256(v - 30)` |
| `90`～`97` | `terminal_color::from_256(v - 90 + 8)` |
| `38;2;r;g;b` | `terminal_color::from_hex(0xRRGGBB)` 真彩前景 |
| 其他 | 忽略，继续看下一个参数 |

`ansi_parse_to_runs` 把 `in` 解析为若干 `ansi_run` 追加到 `runs`（不清空既有内容），并把各段可见文本拼接写入 `plain`。支持标准 `ESC [ ... m` 与裸 `[ ... m`（ESC 被传输层剥掉的兼容格式）两种 SGR 写法。

### 4.2 构造与边界

```cpp
terminal_console_output();
explicit terminal_console_output(const rect& r);   // set_bounds(r)
void set_bounds(const rect& r) override;           // 同步内部滚动视图的 bounds
```

> ⚠️ `set_bounds()` 必须经由本类版本调用（虚函数，正常经基类接口调用即可）。它把 bounds 同步给内部 `scroll_`，否则滚动视图视口高度为 0，`scroll_to_bottom()` 会把滚动量钳到全文高度导致整页空白。这是源码注释记录的修复点。

### 4.3 滚动

| 签名 | 说明 |
|---|---|
| `void scroll_up(int n = 3)` | 向上翻 `n` 行 |
| `void scroll_down(int n = 3)` | 向下翻 `n` 行 |

### 4.4 日志操作

| 签名 | 说明 |
|---|---|
| `void append(const std::string& text, log_level level = log_level::info)` | 解析 ANSI 后追加一行，超容量时从头部丢弃，按需贴底 |
| `void append_line(const std::string& text, log_level level = log_level::info)` | 与 `append()` 完全等价 |
| `void clear()` | 清空行并把滚动量归零 |

> ⚠️ `append_line()` 不追加换行符，也不做任何格式处理，就是 `append()` 的别名。

### 4.5 配置

| 签名 | 说明 |
|---|---|
| `void set_max_lines(int n)` / `int get_max_lines() const` | 环形容量，`n` 钳到下限 1，默认 10000 |
| `void set_auto_scroll(bool v)` / `bool is_auto_scroll() const` | 自动贴底开关，默认开 |
| `void set_show_line_numbers(bool v)` / `bool is_show_line_numbers() const` | 行号开关，默认开 |
| `void set_log_level_filter(log_level level)` / `log_level get_log_level_filter() const` | 显示级别下限，默认 `debug`（全显示） |

### 4.6 搜索与内容访问

| 签名 | 说明 |
|---|---|
| `void search(const std::string& query)` | 保存搜索词 |
| `void set_search_query(const std::string& query)` | 同 `search()` |
| `size_t get_line_count() const` | 当前行数 |
| `const std::deque<log_line>& get_lines() const` | 行数据只读访问 |

> ⚠️ 搜索词只存不消费，渲染端没有任何搜索高亮逻辑。头文件注释宣称的“搜索高亮”在当前实现中不存在。

### 4.7 覆写与事件

| 签名 | 说明 |
|---|---|
| `void update(int delta_ms) override` | 基类更新 + 同步内容高度 + 滚动视图更新 |
| `void render(canvas& cvs) override` | 绘制背景、过滤后的行、右缘滚动条 |
| `bool handle_key(int key_code) override` | 委托内部滚动视图处理按键 |
| `bool handle_mouse(const terminal_mouse_event& m, const rect& bounds) override` | 统一虚入口：命中 bounds 后 move 置悬浮态、wheel 上下滚 3 行、press/double_click 转旧三参数接口 |
| `bool handle_mouse(int x, int y, bool pressed)` | 旧三参数非虚接口，命中 bounds 内才委托滚动视图处理鼠标 |

统一虚入口先判启用/可见与 `bounds.contains(m.x, m.y)`（`rect::contains` 半开区间，bounds 为绝对字符格矩形），未命中时清悬浮态并返回 `false`；move 命中置 `set_hovered(true)` 并返回 `true`，wheel 命中按 `wheel_delta >= 0` 上滚 3 行、否则下滚 3 行并返回 `true`，press/double_click 委托旧三参数接口。旧三参数 `handle_mouse` 为非虚兼容接口，控件禁用、不可见或坐标越界时返回 `false`。

## 5. 行为详解

### 5.1 ANSI 解析

`append()` 对每条消息调用 `ansi_parse_to_runs()`，得到分段着色与纯文本。解析规则：

- 标准形式 `ESC [ 参数;参数 m` 与裸形式 `[ 参数 m` 都识别；裸形式要求至少一个数字参数（`[m` 不算）。
- SGR 边界处冲刷当前段，`cur` 替换为该序列映射出的前景色（`nullopt` 表示回到行级别默认色）。
- 只取前景色。背景色、粗体、下划线等参数被忽略。
- 非 SGR 的控制序列（终结符不是 `m`）不按转义处理，其内容会以字面量进入可见文本（含 ESC 字符本身）。源码注释写“整体跳过该转义”，与实际行为不符。

> ⚠️ 参数序列只认第一个命中项并立即返回。`\x1b[0;31m` 的第一个参数是 0，整体复位，后面的红色被丢弃；`\x1b[31;0m` 的第一个命中是 31，红色生效，后面的 0 不复位。需要“复位后再上色”时拆成两个独立序列写。

> ⚠️ 未识别 256 色前景（`38;5;N`）与 4 位标准色（`30`～`37` 之外的变体）。`38;5;N` 会被当作无色处理。

> ⚠️ 裸 `[33m` 识别是为兼容 ESC 被剥掉的传输层。普通文本里恰好含有 `[33m` 这类片段（例如打印源码或日志模板）也会被解析成颜色，原文不再逐字保留。

### 5.2 行缓冲与贴底

行存于 `std::deque<log_line>`。`append()` 追加后当行数超过 `max_lines_` 时从头部丢弃（旧日志先出）。随后立即 `scroll_.set_content_height(行数)`，`auto_scroll_` 为真时 `scroll_to_bottom()`。源码注释强调必须先同步内容高度再贴底，否则滚动量基于旧高度计算会偏离最新行。

`clear()` 清空行并归零滚动量，但不主动同步内容高度，高度在下一次 `update()` 或 `append()` 时刷新。

### 5.3 渲染

1. 用 `pal.bg` 填满 bounds 背景。
2. 按 `级别 >= filter_level_` 过滤出行索引列表。
3. 从 `scroll_.scroll_y()` 起画 `min(bounds.height, 过滤行数 - 起点)` 行。
4. 行号为原始行号（过滤前的 `line_idx + 1`）补空格到 3 字符，画在 `b.x`，颜色 `pal.dim`。行数超过 999 时行号 4 字符，会侵占文本列。
5. 文本从 `b.x + 行号列宽` 起画。右侧预留 1 列给滚动条（内容高度超过视口时）。`runs` 为空时按行级别色画纯文本；否则逐段画，段色优先取 `run.fg`，空则用行级别色。段宽按 `text_utils::truncate_utf8` 截断、`string_width` 累计显示列，UTF-8 多字节安全。
6. 内容高度超过视口时在最右列画滚动条：滑块 `█`（`pal.accent`）加轨道 `│`（`pal.dim`），滑块高度与位置按比例计算。不调用 `scroll_.render()`，因为它会整区填充清屏抹掉日志文本（源码注释记录）。

> ⚠️ 滚动量范围按未过滤的 `lines_.size()` 设置（`append()` 与 `update()` 里 `set_content_height(行数)` 用的是全量行数），渲染却按过滤后列表取行。启用级别过滤后，滚动范围与可见内容不一致，可能出现提前到底或尾部空白。全量显示（默认 `debug` 过滤）时无此问题。

> ⚠️ 过滤后滚动起点大于过滤行数时 `visible_h` 为负，循环不执行，视口显示空白背景，不自动回弹。

### 5.4 键盘与鼠标

`handle_key()` 在控件启用时把按键交给 `terminal_scroll_view::handle_key()`，具体键位见 `scroll_view.md`。统一虚入口 `handle_mouse(mouse, bounds)` 命中后 move 驱动悬浮态、滚轮翻页默认步长 3 行（`wheel_delta >= 0` 上滚，否则下滚），press/double_click 交旧三参数 `handle_mouse(int, int, bool)` 再委托滚动视图。

## 6. 旧版兼容接口

无。`append_line()` 是现行接口中与 `append()` 重复的一项，保留作可读性别名。

## 7. 完整示例

演示 ANSI 分段解析、环形缓冲与级别过滤。未运行验证，预期输出按源码推导。

```cpp
#include <UI/Terminal/control/console_output.h>
#include <iostream>

int main() {
    using namespace ui::terminal;

    // ANSI 解析
    std::vector<ansi_run> runs;
    std::string plain;
    ansi_parse_to_runs("\x1b[33mhi\x1b[0m!", runs, plain);
    std::cout << (plain == "hi!") << "\n";   // 1
    std::cout << runs.size() << "\n";       // 2

    std::cout << ansi_sgr_to_fg({0}).has_value() << "\n";  // 0（复位为无色）

    // 环形缓冲
    terminal_console_output out(rect{0, 0, 40, 10});
    out.set_max_lines(3);
    out.append("a");
    out.append("b");
    out.append("c");
    out.append("d");                       // a 被挤出
    std::cout << out.get_line_count() << "\n";   // 3

    // 级别过滤配置
    out.set_log_level_filter(log_level::warning);
    std::cout << (out.get_log_level_filter() == log_level::warning) << "\n"; // 1
    return 0;
}
```

预期输出（未运行验证）：

```
1
2
0
3
1
```

## 8. 常见问题

**Q：日志里想带颜色怎么写？**

直接在消息文本里嵌 ANSI SGR，如 `"\x1b[31m错误\x1b[0m"`。`append()` 会解析成红字段，转义不出现在 `get_lines()` 的 `text` 纯文本里。

**Q：`append()` 的文本中出现 `[33m` 字样被吃掉了？**

裸 SGR 识别把 `[33m` 当颜色序列消费。打印含此类片段的原始文本时，先做转义替换或禁用该路径。

**Q：搜索为什么没高亮？**

`search_query_` 未被渲染消费，当前实现只有存储。需要搜索高亮须自行实现或改源码。

**Q：开级别过滤后滚动行为怪异？**

见 5.3 节。滚动量按全量行数计算，可见行按过滤结果取。把过滤设回 `log_level::debug` 或等待源码修复。

**Q：`clear()` 后立刻渲染，滚动条还在？**

`clear()` 不同步内容高度。调用一次 `update(0)` 或下一轮 `update()` 后恢复正常。

---

> 待确认清单：
> 1. `include/message/ansi.hpp`、`include/config/language.h` 不在授权读取范围，与本模块的交叉行为未核对。
> 2. `handle_mouse(int, int, bool)` 是否为基类虚函数的覆写，取决于 `widget.h` 的事件接口声明，本手册只按源码现状标注（无 `override` 关键字）。
> 3. 本手册示例未编译运行，输出按源码推导。
