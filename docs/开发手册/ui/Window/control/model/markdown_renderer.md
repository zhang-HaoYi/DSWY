# markdown_renderer 手册

> 模块文件：`include/UI/Window/control/model/markdown_renderer.h`（声明与实现同文件，全部内联）
> 职责：提供 Markdown 渲染控件 markdown_renderer，把 Markdown 字符串解析为块并排版绘制，支持打字机流式输出与块入场动画
> 交叉链接：[code_renderer.md §4](./code_renderer.md)、[base.md §4](../base.md)、[text_metrics.md §4](../../core/text_metrics.md)

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

markdown_renderer 是只读的排版控件，面向 AI 对话、文档预览这类场景。它把 Markdown 文本解析成块列表（标题、段落、代码块、列表、分隔线、引用、空行），按块排版绘制。打字机模式下按字符进度逐块显示，适合流式输出的观感。控件类型为 `control_type::markdown_renderer`，默认尺寸 600x400，不可获焦、不处理事件。实现全部在头文件内。

## 2 引入方式与依赖

```cpp
#include <UI/Window/control/model/markdown_renderer.h>
```

依赖 `control/base.h`、`core/ui_renderer.h`、`core/font_manager.h`、`core/text_metrics.h`、`theme.h` 以及同目录的 `code_renderer.h`（代码块绘制与 code_theme）。解析用标准库 <regex> 与字符串处理。经 `mylib_ui_core` 目标使用。

## 3 类型定义

`ui::control::md_block_type`：h1、h2、h3、paragraph、code_block、list_item、horizontal_rule、blank_line、blockquote。

`ui::control::md_block`，解析出的块：

| 字段 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| type | md_block_type | paragraph | 块类型 |
| content | std::string | 空 | 块内容（标记已剥离） |
| language | std::string | 空 | 代码块语言标识 |
| level | int | 0 | 标题级别 1-3 |
| ordered | bool | false | 有序列表 |
| list_index | int | 0 | 有序列表序号 |

私有的 inline_segment：text、is_bold、is_italic、is_code、is_link、link_url，用于段落内的行内格式。

## 4 API 参考

### class ui::control::markdown_renderer

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 静态类型 | `static constexpr control_type get_static_type()` | 返回 control_type::markdown_renderer |
| 工厂 | `static control_base* create()` | 返回 new markdown_renderer |
| 构造 | `markdown_renderer()` | bounds_ 为 600x400，默认主题 |
| 类型 | `control_type get_type() const override` | 返回 control_type::markdown_renderer |
| 设文本 | `void set_markdown(const std::string& md)` | 解析并重置打字进度 |
| 取文本 | `const std::string& get_markdown() const` | 原始 Markdown |
| 打字机开关 | `void set_typewriter_mode(bool enable)` | 关闭时立即全文可见 |
| 打字速度 | `void set_typewriter_speed(float chars_per_sec)` | 下限 1.0 |
| 更新 | `void update(float dt)` | 推进打字进度与块动画 |
| 完成状态 | `bool is_complete() const` | 打字是否结束 |
| 跳到结尾 | `void skip_to_end()` | 直接全文并触发 on_complete |
| 字号 | `void set_font_size(int)` / `void set_font_family(const std::string&)` |  |
| 标题字号 | `void set_headline_font_size(int h1, int h2, int h3)` |  |
| 正文色 | `void set_color(const color& text_color)` | 不影响标题色，见 ⚠️ |
| 代码主题 | `void set_code_theme(const code_theme& theme)` | 传给 code_renderer |
| 渲染 | `void render(ui_renderer* renderer) override` |  |
| 事件 | `bool handle_event(ui_event& e) override` | 恒返回 false |
| 焦点 | `bool is_focusable() const override` | 恒 false |
| 完成回调 | `void set_on_complete(std::function<void()> callback)` |  |

## 5 行为详解

解析在 set_markdown 时一次性完成，按行扫描：``` 围栏切换代码块状态（首行的标识去空格后存 language）；空行归 blank_line；--- 或 *** 一类归 horizontal_rule；> 前缀归 blockquote；# 到 ### 归 h1 到 h3（更多 # 不识别，按段落）；- 或 * 开头归无序 list_item；数字加点开头归有序 list_item 并记录 list_index；其余归 paragraph。代码块没闭合时剩余行整体作为一个 code_block。

渲染从 bounds_ 的 (x+8, y+8) 起，可用宽 bounds_.width-16，块间距 block_spacing_。每种块返回自己的高度供 y 累加：标题画文字加一条按文字宽度估算的装饰线（h1 蓝 0x1E88E5、h2 绿 0x43A047、h3 紫 0x8E24AA）；段落走行内解析，粗体、斜体、行内代码分段绘制，行内代码有背景色块与等宽字体；代码块计算高度后画阴影并转交 code_renderer 的静态方法；列表项画圆点或序号；分隔线画横线；引用块画左竖线加引用文字。

打字机模式下 current_display_length_ 从 0 增长。update 按 (累计时间 * 速度) 折算本帧应加的字符数并清零计时器，增长到全文长度时置完成并触发 on_complete。get_visible_blocks 把已显示长度按块的 content 长度分配，最后一个块按剩余长度截断；空行与分隔线不占进度。skip_to_end 直接补满并触发回调。

块动画（animation_enabled_）给每个可见块一个 alpha 与纵向滑入偏移，用 ease_out_cubic 缓动。动画计时器是全局共用的，所有块同相位。

> ⚠️ 没有滚动与裁剪。render 不 push_scissor 也不接收滚轮，块总高超过 bounds_.height 时会画出控件外。长文档需要外部包一层可滚动容器。

> ⚠️ 打字进度按原始 Markdown 的字符数计，可见块却按剥离标记后的 content 长度累计。标记多的文档（大量 **、#、`）会出现进度到 100% 前后块显示节奏不均匀。

> ⚠️ 标题颜色写死为蓝、绿、紫三种。set_color 只改正文色，要统一颜色需改源码或接受现状。

> ⚠️ inline_segment 带 is_link 与 link_url 字段，但 parse_inline_formatting 不识别 [text](url) 语法，链接按普通文本渲染。

> ⚠️ 标题只认 # 到 ###。#### 及更深的标题会落进 paragraph，按普通段落排版。

## 6 旧版兼容接口

set_color 是早期的单一文字色入口，保留给只关心正文颜色的调用方。is_link / link_url 是预留字段，等待链接解析实现。

## 7 完整示例

```cpp
#include <UI/Window/control/model/markdown_renderer.h>

ui::control::markdown_renderer md;
md.set_position(0, 0);
md.set_size(720, 480);
md.set_typewriter_mode(true);
md.set_typewriter_speed(40.0f);
md.set_on_complete([] { /* 输出结束 */ });

md.set_markdown(
    "# 标题\n"
    "段落 **粗体** 与 *斜体* 与 `code`。\n"
    "- 列表项一\n"
    "- 列表项二\n"
    "```cpp\nint x = 1;\n```\n");

// 主循环
md.update(delta_time);   // 推进打字与动画
md.render(renderer);

md.skip_to_end();        // 立即全文
```

示例未编译运行。

## 8 常见问题

**能滚动长文档吗？**
不能，控件本身无滚动。把 markdown_renderer 放进可滚动容器，或按块自行分页。

**代码块的语言高亮怎么配？**
set_code_theme 传入 code_theme，实际绘制由 code_renderer 完成。language 字段来自 ``` 围栏后的标识。

**打字机速度不准怎么办？**
速度按原始 Markdown 字符计（含标记）。想按可见文字计速，先剥离标记再 set_markdown。
