# text_display 手册

> 模块文件：`include/UI/Window/control/model/text_display.h`（声明与实现同文件，全部内联）
> 职责：提供打字机效果的文本显示控件 text_display，支持逐字显示、暂停/跳过与自动换行
> 交叉链接：[base.md §4](../base.md)、[text_metrics.md §4](../../core/text_metrics.md)

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

text_display 把一段 UTF-8 文本按设定速度逐字显示出来，用在剧情对话、日志滚动这类场景。它提供 start、pause、resume、skip、reset 的播放控制，可选即时模式直接出全文，自动换行按控件宽度分行（默认开启）。控件类型为 `control_type::text_display`，实现全部在头文件内。控件本身不处理事件，时间推进依赖外部每帧调用 update。

## 2 引入方式与依赖

```cpp
#include <UI/Window/control/model/text_display.h>
```

依赖 `control/base.h`、`core/font_manager.h`、`core/text_metrics.h`。字体经 font_manager 取用，行宽分割用 `text_metrics::wrap_text`（像素级、UTF-8 安全）。经 `mylib_ui_core` 目标使用。

## 3 类型定义

`ui::control::text_style`，文本样式：

| 字段 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| font_family | std::string | 空 | set_font 注册字体时使用的键名 |
| font_size | int | 24 | 字号，同时是取字体的依据 |
| text_color | color | color::white() | 正文颜色 |
| outline_color | color | color::black() | 描边颜色，当前渲染未使用 |
| outline_width | int | 0 | 描边宽度，当前渲染未使用 |
| shadow_color | color | transparent | 阴影色，alpha 大于 0 时画阴影 |
| shadow_offset | point | {2, 2} | 阴影偏移 |
| bold | bool | false | 预留，渲染未使用 |
| italic | bool | false | 预留，渲染未使用 |
| line_spacing | int | 4 | 行间距（像素），换行模式使用 |

回调别名：complete_callback 为 `std::function<void()>`，char_callback 为 `std::function<void(char32_t)>`。

## 4 API 参考

### class ui::control::text_display

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 静态类型 | `static constexpr control_type get_static_type()` | 返回 control_type::text_display |
| 工厂 | `static control_base* create()` | 返回 new text_display |
| 设文本 | `void set_text(const std::string& text) override` | 重置播放进度 |
| 设字体 | `void set_font(ui_font* font)` | 以 (font_family, font_size) 注册 |
| 取字体 | `ui_font* get_font() const` | 取 default 字体（按字号） |
| 设样式 | `void set_style(const text_style& style)` | 换行模式下重算行 |
| 取样式 | `const text_style& get_style() const` |  |
| 设速度 | `void set_speed(float chars_per_second)` | 下限 1.0 |
| 取速度 | `float get_speed() const` | 默认 30 |
| 设换行 | `void set_word_wrap(bool wrap)` | **默认 true**；开启时按当前文本重算行 |
| 取换行 | `bool is_word_wrap() const` |  |
| 设内边距 | `void set_padding(int left, int right)` | 影响换行宽度 |
| 尺寸 | `void set_bounds(const rect&) override` / `void on_parent_resize(const rect&) override` | 宽度变化时按新宽度重算行布局（换行开启才重算） |
| 行数 | `int get_line_count() const` | 换行后的总行数 |
| 已显示行数 | `int get_displayed_line_count() const` | 非换行模式恒为 1 |
| 开始 | `void start()` | 重置进度并开始；即时模式直接出全文 |
| 跳过 | `void skip()` | 立即显示全文并触发完成回调 |
| 暂停/恢复 | `void pause()` / `void resume()` |  |
| 重置 | `void reset()` | 清空进度与状态，保留全文 |
| 更新 | `void update(float delta_time)` | 每帧推进打字进度 |
| 渲染 | `void render(ui_renderer* renderer) override` | 单行或多行绘制 |
| 状态 | `bool is_complete()` / `is_paused()` / `is_empty()` / `is_started() const` |  |
| 取显示文本 | `const std::string& get_displayed_text() const` | 已打出部分 |
| 取全文 | `const std::string& get_full_text() const` |  |
| 进度 | `float get_progress() const` | 空文本返回 1.0 |
| 回调 | `void set_on_complete(complete_callback)` / `void set_on_char(char_callback)` |  |
| 即时模式 | `void set_instant_mode(bool)` / `bool is_instant_mode() const` |  |

## 5 行为详解

set_text 保存全文并把 m_displayed_text、m_current_char、m_elapsed、m_complete、m_started 全部复位。start 同样复位进度并置 m_started，若 m_instant_mode 为 true 则一次性写入全文、置完成并立刻触发 on_complete。skip 在未完成时把全文写入显示缓冲并触发 on_complete，已完成时直接返回，所以完成回调不会重复触发。reset 只清播放状态，不清全文，再次 start 从头播。

update 是唯一的时间推进入口。它按 m_elapsed 与 m_speed 推算应显示的字符数，每次取出一个 UTF-8 字符（get_char_length 计算字节长）追加到 m_displayed_text，并在每字符追加后触发 on_char。全部字符显示完时置 m_complete、补齐全文并触发 on_complete。

自动换行**默认开启**（②反哺：文本行宽超过容器宽度即折行，不截断、不溢出）：可用宽度 = `bounds.width − 左右内边距`；`wrap_lines()` 直接调用 `text_metrics::wrap_text`（先按 `'\n'` 切段，段内按像素宽度断行，断点在空格与 CJK 字符之后，无断点的长串强制断行），**渲染与行数统计共用这一条路径**，口径不会漂移。渲染时对当前已显示文本逐帧重新折行（打字机逐字追加也逐帧重排），全文行数 `get_line_count` 由 `recalculate_lines()` 对 m_full_text 折行得到。可用宽度 ≤ 0（尺寸未定）时退化为单行原样显示，不折行也不崩溃。

渲染分两条路径。非换行模式（`set_word_wrap(false)`）把文字垂直居中画在 bounds_ 内，左内边距 m_padding_left，超宽部分画出右沿。换行模式从 bounds_ 顶部起，每行高度 font_size + line_spacing。两种模式都先画阴影（shadow_color alpha 大于 0 时）再画正文。

> ⚠️ update 的推进量与帧率相关。代码把累计时间折算出的"应显示字符数"当作本帧增量消费，每帧都按累计值再追加一批字符，实际显示速度高于 set_speed 的设定且随帧数累积漂移。要精确控制速度需要外部节流或修正该函数。

> ⚠️ 行布局在 set_text、set_style、set_padding、set_word_wrap 时重算；改变 bounds_ 宽度由 `set_bounds` / `on_parent_resize` 覆盖自动触发重算，无需外部再调一次。

> ⚠️ `wrap_text` 的断行点只认空格与 CJK 字符：没有空格的超长 ASCII 串（URL、标识符）按强制断行处理，可能从单词中间折断。

> ⚠️ outline_color、outline_width、bold、italic 只是 text_style 的字段，render 不读取，描边与加粗斜体没有实现。

## 6 旧版兼容接口

set_font 用 (m_style.font_family, m_style.font_size) 注册字体，get_font 却走 font_manager::get_default_font(m_style.font_size)。两者不是同一个键，set_font 之后 get_font 未必拿到刚设置的字体，旧代码混用时要注意。

## 7 完整示例

```cpp
#include <UI/Window/control/model/text_display.h>

ui::control::text_display td;
td.set_position(40, 60);
td.set_size(480, 120);
td.set_word_wrap(true);   // 默认即为 true，这里显式声明
td.set_padding(8, 8);
td.set_speed(20.0f);
td.set_text("Hello, window UI.\n第二行文本。");

td.set_on_char([](char32_t ch) { /* 每个字符触发一次 */ });
td.set_on_complete([] { /* 播放完成 */ });
td.start();

// 主循环中
td.update(delta_time);
td.render(renderer);

td.skip();      // 立即出全文
td.reset();     // 归零，可重新 start
```

示例未编译运行。

## 8 常见问题

**为什么文本没有动？**
update 必须由外部每帧调用。只调用 start 不会推进，且未 start 时 update 直接返回。

**怎么一次性显示全文？**
set_instant_mode(true) 后 start，或直接调 skip。

**显示完成后还能重新播吗？**
可以。reset 后再 start，或重新 set_text 会自动复位进度。

**get_progress 为什么按字节算？**
m_current_char 是字节数，get_progress 用字节数比全文长度。UTF-8 多字节文本的进度刻度不均匀，但终值仍是 1.0。
