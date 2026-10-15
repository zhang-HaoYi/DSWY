# toolbar 手册

> 模块文件：`include/UI/Window/control/model/toolbar.h`（声明与实现同文件，全部内联）
> 职责：提供横向工具栏 toolbar 与底部状态栏 status_bar 两类控件
> 交叉链接：[base.md §4](../base.md)、[theme.md §4](../../theme.md)

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

toolbar 在一行内排列可点击的工具按钮与竖直分隔条，status_bar 在底栏排列只展示的状态段。两者都由本头文件定义，控件类型分别是 `control_type::toolbar` 与 `control_type::status_bar`。toolbar 默认尺寸 800x40，status_bar 默认尺寸 800x28。控件不管理子控件，内部项目以结构体数组保存。

## 2 引入方式与依赖

```cpp
#include <UI/Window/control/model/toolbar.h>
```

依赖 `control/base.h`（基类 control_base）、`core/ui_renderer.h`、`core/ui_event.h`、`core/font_manager.h`、`theme.h`（theme_manager 配色）。库内无对应 .cpp，链接不需要额外编译单元。控件经 `mylib_ui_core` 目标使用。

## 3 类型定义

`ui::control::toolbar_item`，工具栏单项：

| 字段 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| text | std::string | 空 | 按钮文字，空串表示分隔条 |
| callback | std::function<void()> | 空 | 点击回调 |
| width | int | 0 | 项宽，0 表示按文字估算 |
| is_active | bool | false | 激活态，用 primary 色绘制 |
| enabled | bool | true | false 时不响应点击 |
| bg_color | color | transparent | 背景色，透明时取主题 surface_variant |
| active_color | color | transparent | 激活色，透明时取主题 primary |
| text_color | color | transparent | 文字色，透明时取主题 on_surface |
| disabled_color | color | transparent | 禁用文字色，透明时取主题 on_surface_variant |
| tooltip | std::string | 空 | 预留字段，当前渲染与事件均未使用 |

`ui::control::status_section`，状态栏分段：

| 字段 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| text | std::string | 空 | 段文字 |
| width | int | 0 | 段宽，0 或 auto_size 时按文字估算 |
| text_color | color | transparent | 文字色，透明时取主题 on_surface_variant |
| bg_color | color | transparent | 段背景，透明时不画 |
| auto_size | bool | true | true 时 set_section_text 会重估宽度 |

## 4 API 参考

### 4.1 class ui::control::toolbar

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 静态类型 | `static constexpr control_type get_static_type()` | 返回 control_type::toolbar |
| 工厂 | `static control_base* create()` | 返回 new toolbar |
| 构造 | `toolbar()` | bounds_ 置为 rect(0, 0, 800, 40) |
| 类型 | `control_type get_type() const override` | 返回 control_type::toolbar |
| 添加项 | `void add_item(const toolbar_item& item)` | width 小于等于 0 时按 text.size()*10+20 估宽，随后重排 |
| 添加分隔条 | `void add_separator(int width = 8)` | 空文本、enabled=false 的项 |
| 清空 | `void clear_items()` | 清空项与布局缓存 |
| 设激活 | `void set_item_active(size_t index, bool active)` | 越界忽略 |
| 设启用 | `void set_item_enabled(size_t index, bool enabled)` | 越界忽略 |
| 设文字 | `void set_item_text(size_t index, const std::string& text)` | 同时按 text.size()*10+20 重估宽度并重排 |
| 项数 | `size_t get_item_count() const` | 返回 items_.size() |
| 渲染 | `void render(ui_renderer* renderer) override` | 绘制工具栏与各项 |
| 事件 | `bool handle_event(ui_event& e) override` | 鼠标事件 |
| 设字体 | `void set_font(ui_font* font)` | 注册为全局 default 字体 |
| 取字体 | `ui_font* get_font() const` | 取全局 default 字体 |

### 4.2 class ui::control::status_bar

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 静态类型 | `static constexpr control_type get_static_type()` | 返回 control_type::status_bar |
| 工厂 | `static control_base* create()` | 返回 new status_bar |
| 构造 | `status_bar()` | bounds_ 置为 rect(0, 0, 800, 28) |
| 添加段 | `void add_section(const status_section& section)` | 追加并重排 |
| 设段文字 | `void set_section_text(size_t index, const std::string& text)` | auto_size 为 true 时宽度按 text.size()*9+16 重估 |
| 清空 | `void clear_sections()` | 清空段与布局缓存 |
| 段数 | `size_t get_section_count() const` | 返回 sections_.size() |
| 渲染 | `void render(ui_renderer* renderer) override` | 绘制状态栏与各段 |
| 事件 | `bool handle_event(ui_event& e) override` | 鼠标在 bounds 内返回 true |
| 设字体 | `void set_font(ui_font* font)` | 注册为全局 default 字体 |
| 取字体 | `ui_font* get_font() const` | 取全局 default 字体 |

## 5 行为详解

toolbar 布局在 update_layout 中计算：起点为 bounds_ 的 (x+8, y+5)，项高等于 bounds_.height-10，相邻项间距 4 像素，各项宽度取 toolbar_item::width。渲染顺序为整条背景（surface_variant 填充、outline_variant 1 像素描边）后逐项绘制。空文本项按分隔条处理，在项中心画一条上下各留 6 像素的竖线。非分隔条先画项背景与边框，再把文字水平居中画出（居中估算按 text.size()*9）。

颜色解析按优先级进行。激活项背景取 active_color，该色 alpha 为 0 时取 primary；禁用项背景取 surface；普通项背景取 bg_color，alpha 为 0 时取 surface_variant。激活项边框取 primary.lighter(0.3f)，其余取 outline。文字色在启用时取 text_color 或 on_surface，禁用时取 disabled_color 或 on_surface_variant。

toolbar 事件只处理鼠标。mouse_button_down 且坐标在 bounds 内时遍历项，命中某项矩形、该项 enabled 且 callback 非空时立即执行回调并返回 true。mouse_motion 仅更新 hovered_index_，不影响渲染。其余情况返回 false。

status_bar 布局起点为 (x+10, y+2)，段高等于 bounds_.height-4，段间距 8 像素。auto_size 或 width 小于等于 0 的段按 text.size()*9+16 估宽。渲染时先画整条背景，再逐段绘制；段背景仅在 bg_color alpha 大于 0 时画。事件处理中鼠标在 bounds 内返回 true，用于拦截穿透。

> ⚠️ item_rects_ 只在 add_item、add_separator、set_item_text 时重算。调用 set_size 或 set_position 改变 bounds_ 后布局缓存不会自动刷新，需要再次触发上述接口。

> ⚠️ hovered_index_ 会随鼠标移动更新，但 render 不读取它，工具栏没有 hover 视觉反馈。tooltip 字段同样没有生效路径。

## 6 旧版兼容接口

set_font 与 get_font 是历史兼容入口。set_font 把传入字体注册为 font_manager 的 "default" 键（16 号），影响范围是全局，所有走 get_default_font 的控件都会换字体。新代码建议直接管理 font_manager 的默认字体，不经过单个控件设置。

## 7 完整示例

```cpp
#include <UI/Window/control/model/toolbar.h>

ui::control::toolbar tb;
ui::control::toolbar_item open_item;
open_item.text = "Open";
open_item.callback = [] { /* 打开文件 */ };
tb.add_item(open_item);

ui::control::toolbar_item run_item;
run_item.text = "Run";
run_item.callback = [] { /* 运行 */ };
run_item.is_active = true;
tb.add_item(run_item);

tb.add_separator();
tb.set_item_enabled(1, false);
tb.render(renderer);   // 画出 Open、Run（激活色）与竖直分隔条

ui::control::status_bar sb;
ui::control::status_section sec;
sec.text = "Ready";
sb.add_section(sec);
sb.set_section_text(0, "Ln 12, Col 4");
sb.render(renderer);
```

示例未编译运行。

## 8 常见问题

**为什么修改控件尺寸后按钮位置不对？**
布局矩形在添加或修改项时才重算。改变 bounds_ 后调用一次 set_item_text 或重新 add_item 触发 update_layout。

**为什么中英文混排的按钮宽窄不一？**
估宽与文字居中都按固定字符宽（估宽 10 像素、居中 9 像素）乘字符数计算，不走 text_metrics。中文等宽字符会估得偏窄。

**分隔条会响应点击吗？**
不会。add_separator 生成的项 text 为空且 enabled 为 false，handle_event 的命中条件要求 enabled。
