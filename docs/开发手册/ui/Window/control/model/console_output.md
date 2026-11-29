# console_output 手册

> 模块文件：`include/UI/Window/control/model/console_output.h`（声明与实现同文件，全部内联）
> 职责：提供控制台输出控件 console_output，含环形日志缓冲、ANSI 前景色、新行动画、搜索高亮与自适应滚动条
> 交叉链接：[base.md §4](../base.md)、[text_metrics.md §4](../../core/text_metrics.md)、[animation.md §4](../../core/animation.md)

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

console_output 是暗色终端风格的日志视图。它把日志行存在环形缓冲里，按级别着色，支持 ANSI SGR 前景色、行号栏、搜索高亮、滚轮滚动与自动滚到底部，新行带淡入下滑动画。控件类型为 `control_type::console_output`，默认尺寸 600x400，可获得焦点。实现全部在头文件内。

## 2 引入方式与依赖

```cpp
#include <UI/Window/control/model/console_output.h>
```

依赖 `control/base.h`、`core/ui_renderer.h`、`core/ui_event.h`、`core/font_manager.h`、`core/animation.h`、`utils/color.h`、`theme.h`、`core/text_metrics.h`。经 `mylib_ui_core` 目标使用。时间动画需要外部每帧调用 update。

## 3 类型定义

`ui::control::log_level`，日志级别枚举：debug、info、warning、error、fatal，按声明序递增。

`ui::control::log_line`，日志行：

| 字段 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| text | std::string | 空 | 行内容，可含 ANSI 转义 |
| level | log_level | info | 级别 |
| timestamp | float | 0.0 | 写入时的 total_time_ |
| alpha | float | 1.0 | 淡入动画进度，append 时置 0 |
| slide_offset | float | 0.0 | 下滑偏移，append 时置 line_height |

`ui::control::ansi_segment`：解析出的文本片段与前景色。

`ui::control::search_match`：line、start、length 三个 int，行内字节范围。

`ui::control::console_theme`：暗色配色（bg 0x1E1E1E、text 0xD4D4D4、error 0xF14C4C 等），行高 20、行号栏宽 50、滚动条宽 10。sync_from_theme 仅在 bg 透明时取主题 background。

自由函数：`inline color ansi_color(int index)` 把 0-15 映射为固定 16 色（越界 clamp）；`inline std::vector<ansi_segment> parse_ansi(const std::string& input)` 解析 SGR 序列。

## 4 API 参考

### class ui::control::console_output

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 静态类型 | `static constexpr control_type get_static_type()` | 返回 control_type::console_output |
| 工厂 | `static control_base* create()` | 返回 new console_output |
| 构造 | `console_output()` | bounds_ 为 600x400，主题同步一次 |
| 类型 | `control_type get_type() const override` | 返回 control_type::console_output |
| 设文本 | `void set_text(const std::string& text) override` | 非空时调用 append，见 ⚠️ |
| 焦点 | `bool is_focusable()` / `is_focused()` / `void set_focused(bool)` override |  |
| 追加 | `void append(const std::string& text, log_level level = log_level::info)` | 追加一行并触发动画 |
| 追加行 | `void append_line(const std::string& line, log_level level = log_level::info)` | append 的别名 |
| 清空 | `void clear()` | 清行与滚动 |
| 缓冲上限 | `void set_max_lines(int n)` / `int get_max_lines() const` | 默认 10000，下限 1 |
| 自动滚动 | `void set_auto_scroll(bool v)` / `bool is_auto_scroll() const` | 默认 true |
| 时间戳 | `void set_show_timestamp(bool v)` / `bool is_show_timestamp() const` | 见 ⚠️ |
| 行号 | `void set_show_line_numbers(bool v)` / `bool is_show_line_numbers() const` | 默认 true |
| 自动换行 | `void set_word_wrap(bool v)` / `bool is_word_wrap() const` | 默认 true：单行像素宽度超过可用文本宽度即折到下一行（不截断、不溢出） |
| 级别过滤 | `void set_log_level_filter(log_level level)` / `log_level get_log_level_filter() const` | 默认 debug（全显示） |
| 搜索 | `void search(const std::string& query)` / `void set_search_query(const std::string&)` | 大小写敏感，字面匹配 |
| 主题 | `void set_theme(const console_theme& theme)` / `const console_theme& get_theme() const` |  |
| 更新 | `void update(float delta_time) override` | 动画与滚动条淡出 |
| 渲染 | `void render(ui_renderer* renderer) override` |  |
| 事件 | `bool handle_event(ui_event& e) override` | 滚轮与按下 |
| 取内容 | `size_t get_line_count() const` / `const std::deque<log_line>& get_lines() const` |  |

## 5 行为详解

append 把一行压入 deque，写入时间取 total_time_，动画初值为 alpha 0、slide_offset 等于行高；超过 max_lines_ 时从头部丢弃。auto_scroll_ 为 true 时置 pending_scroll_，渲染时把 scroll_offset_ 推到过滤后行数的底部。clear 同时复位滚动。

update 推进三类动画：每行 alpha 以每秒 8 的速率升到 1，slide_offset 以每秒 200 像素降到 0，滚动条在 2 秒无操作后以每秒 2 的速率淡出。末尾若 anim_manager_ 非空则联动更新。

render 先画 bg 背景，按需计算搜索结果，然后按级别过滤出行索引（level 大于等于 filter_level_ 的行可见）。行号栏在 show_line_numbers_ 为 true 时画 gutter_bg 底与右侧分隔线，行号右对齐，**只画在该逻辑行的第一个可视行上**。每行文字从 gutter 右侧 8 像素开始：先按 log_level 选级别色，再 parse_ansi 得到片段；片段色为白色时替换为级别色（ANSI 白字取不到纯白）；逐片段逐字符绘制，命中 search_results_ 的字符先画 search_hl 底色块。内容高于可视区时画滚动条，滑块高度按可见行数比例，不小于 20 像素。

**两层行概念（自动换行，②反哺）**：`get_line_count()` 返回**逻辑行**（append 进来的条数，不受换行影响）；渲染、滚动与滚动条按折行后的**可视行**计。可用文本宽度 = `bounds.width − 行号栏 − 左右各 8 − 滚动条预留(10)`；绘制时逐字符累加像素宽度，`已用宽度 + 本字符宽 > 可用宽度` 即折到下一行（行首字符不折，避免超宽单字符死循环），因此长行不会被截断、也不会画出控件右沿。折行结果按宽度缓存（`wrap_rows_`，键控 `wrap_width_`）：append 只重算新增行，宽度变化（resize）整体重算，与绘制循环共用同一断行口径，避免两处漂移。滚轮滚动与自动滚到底部都按可视行计。

handle_event 只在鼠标落入 bounds_ 时处理：滚轮每次滚动 3 个可视行并把滚动条调亮，按下取得焦点并调亮滚动条，移动只更新滚动条 hover 状态并返回 false。

ANSI 解析支持 SGR 0（复位为白）、1（变亮）、22（保持）、30-37 与 90-97（前景 16 色），40-47 与 100-107 的背景色被忽略。

> ⚠️ render 按字节逐字符绘制（`seg.text[ci]` 每次取一个 char）。UTF-8 中文、emoji 会被拆成单独字节渲染，非 ASCII 文本显示会乱。搜索匹配的 start/length 也是字节位置，与逐字节绘制口径一致。

> ⚠️ set_show_timestamp 只写标志位，render 没有时间戳绘制路径，log_line::timestamp 只是记录。时间戳显示当前不生效。

> ⚠️ set_text 的语义是追加而不是替换，空串直接忽略。scene::add_control 之类的调用点传入的文本会进入日志缓冲。

> ⚠️ 裁剪是简化实现（源码注释写明用边框模拟）：**横向**不再溢出 —— 超宽部分由自动换行折到下一行（`set_word_wrap(false)` 可关闭，关闭后恢复单行绘制、超宽画出右沿的旧行为）；**纵向**多画的最后一行仍可能越过 bounds_ 下沿。

> ⚠️ ansi_color 的注释标签与实际色值存在错位（例如索引 3 注释为黄、实际取 0xC586C0）。需要标准 ANSI 色时以代码中的色值为准。

## 6 旧版兼容接口

set_text 与 append_line 是兼容入口：前者服务于 scene::add_control 的统一 set_text 约定，后者是 append 的同参别名。set_search_query 是 search 的别名。

## 7 完整示例

```cpp
#include <UI/Window/control/model/console_output.h>

ui::control::console_output con;
con.set_position(0, 0);
con.set_size(800, 400);
con.set_show_line_numbers(true);
con.set_auto_scroll(true);
con.set_log_level_filter(ui::control::log_level::info);

con.append_line("[info] build start", ui::control::log_level::info);
con.append_line("\x1b[32mOK\x1b[0m done", ui::control::log_level::info);
con.append_line("missing header", ui::control::log_level::error);

con.search("OK");        // 命中字符画橙色高亮
con.update(delta_time);  // 每帧推进淡入与滚动条动画
con.render(renderer);

con.clear();
```

示例未编译运行。

## 8 常见问题

**日志太多了会怎样？**
超过 max_lines_（默认 10000）后最旧的行被丢弃。这是环形缓冲，get_line_count 反映的是当前保留的行数。

**搜索支持正则或大小写不敏感吗？**
不支持。search 走 std::string::find 的字面匹配，大小写敏感。

**怎么只看错误？**
set_log_level_filter(log_level::error)。过滤条件是行级别大于等于过滤级别，所以 error 与 fatal 都会显示。

**新行动画需要我调 update 吗？**
需要。append 只写入动画初值，淡入与下滑都由 update 每帧推进，滚动条淡出也在那里。
