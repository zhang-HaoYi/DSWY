# dropdown 手册

> 模块文件：`include/UI/Window/control/model/dropdown.h`（声明与实现同文件，全部内联）
> 职责：提供下拉选择控件 dropdown（ComboBox 风格），含弹出列表、键盘导航与下拉方向适配
> 交叉链接：[base.md §4](../base.md)、[style.md §3](../../core/style.md)、[ui_types.md §4](../../core/ui_types.md)

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

dropdown 是单选下拉控件。主区域显示当前选中文本与三角箭头，点击或按 Enter、Space 展开列表，选中后收起并触发回调。支持上下键、Home、End、Enter、Escape 导航，列表空间不足时向上展开。控件类型为 `control_type::dropdown`，实现全部在头文件内。

头文件顶部注释写"依赖 popup.h 实现下拉面板"，源码实际不使用 popup.h。列表由自身的 render_popup_list 绘制，弹层矩形经 on_open 回调通知外部场景。

## 2 引入方式与依赖

```cpp
#include <UI/Window/control/model/dropdown.h>
```

依赖 `control/base.h`、`core/ui_types.h`、`core/ui_renderer.h`、`core/ui_event.h`、`core/style.h`、`theme.h`。经 `mylib_ui_core` 目标使用。

## 3 类型定义

`ui::control::dropdown_style`，继承 ui::style：

| 字段 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| arrow_color | color | transparent | 箭头色，取 on_surface |
| hover_item_bg | color | transparent | hover 与键盘焦点行背景，取 surface_variant |
| selected_item_bg | color | transparent | 选中行背景，取 primary_container |
| selected_text_color | color | transparent | 选中行文字，取 on_primary_container |
| popup_bg | color | transparent | 弹层背景，取 surface |
| popup_border | color | transparent | 弹层描边，取 outline |
| item_height | int | 28 | 列表行高 |
| popup_max_height | int | 200 | 弹层最大高度 |
| arrow_size | int | 12 | 箭头边长 |
| padding_left | int | 8 | 文字左内边距 |

apply_dropdown_theme 在各色 alpha 为 0 时从 theme_manager 的 palette 填默认值，border_radius 取 metrics().border_radius_sm。继承的 text_color、bg_color、border_color 也按同规则补全。

`ui::control::dropdown_item`（protected）：text 与 is_separator 两个字段，对外只能通过 add_item、add_separator 间接构造。

回调类型：select_handler 为 `std::function<void(int)>`，popup_handler 为 `std::function<void(const rect*, void*)>`，关闭回调为 `std::function<void(void*)>`。

## 4 API 参考

### class ui::control::dropdown

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 静态类型 | `static constexpr control_type get_static_type()` | 返回 control_type::dropdown |
| 工厂 | `static control_base* create()` | 返回 new dropdown |
| 类型 | `control_type get_type() const override` | 返回 control_type::dropdown |
| 设文字 | `void set_text(const std::string& text) override` | 只改显示文本，不动 items_ |
| 取文字 | `const std::string& get_text() const override` | 返回 display_text_ |
| 加项 | `void add_item(const std::string& text)` | 普通项 |
| 加分隔 | `void add_separator()` | is_separator 为 true |
| 清空 | `void clear_items()` | 同时复位选中与显示文本 |
| 项数 | `size_t item_count() const` |  |
| 取项文本 | `const std::string& item_at(size_t idx) const` | 越界返回空串 |
| 设选中 | `void set_selected_index(int idx)` | 更新显示文本并触发 on_select |
| 选中索引 | `int selected_index() const` | 无选中返回 -1 |
| 选中文本 | `const std::string& selected_text() const` | 无选中返回空串 |
| 按文本选中 | `void set_selected_text(const std::string& text)` | 跳过分隔符逐项匹配 |
| 是否展开 | `bool is_open() const` |  |
| 是否上弹 | `bool is_dropup() const` | true 表示向上展开 |
| 设容器边界 | `void set_container_bounds(const rect& bounds)` | 用于方向适配 |
| 展开 | `void open_popup()` | 计算弹层矩形并触发 on_open |
| 收起 | `void close_popup()` | 复位 hover 与键盘索引，触发 on_close |
| 切换 | `void toggle_popup()` |  |
| 键盘 | `bool on_key_down(ui_event& e) override` | Enter/Space 展开，其余见行为详解 |
| 导航 | `void navigate_up()` / `navigate_down()` / `navigate_first()` / `navigate_last()` | 跳过分隔符 |
| 确认 | `void confirm_selection()` | 选中键盘索引并收起 |
| 选中回调 | `void on_select(select_handler handler)` |  |
| 打开回调 | `void on_open(popup_handler handler)` | 参数为弹层矩形与 this |
| 关闭回调 | `void on_close(std::function<void(void*)> handler)` | 参数为 this |
| 弹层点击 | `bool handle_popup_click(int mx, int my)` | 供外部场景调用 |
| 弹层悬停 | `void handle_popup_hover(int mx, int my)` | 同步键盘索引 |
| 设样式 | `void set_style(const dropdown_style& s)` |  |
| 取样式 | `dropdown_style& get_style()` / `const dropdown_style& get_style() const` |  |
| 字号 | `void set_font_size(int size)` / `int get_font_size() const` | 写 style_.font_size |
| 鼠标按下 | `bool on_mouse_down(ui_event& e) override` | 点主区切换展开，点弹层选中 |
| 鼠标移动 | `bool on_mouse_move(ui_event& e) override` | 展开时同步 hover |
| 进入/离开 | `bool on_mouse_enter()` / `bool on_mouse_leave()` override | 维护 state_ |
| 渲染 | `void render(ui_renderer* renderer) override` | 主区 + 弹层 |
| 画弹层 | `void render_popup_list(ui_renderer* renderer)`（protected） | 列表面板与逐项高亮 |

## 5 行为详解

open_popup 先算弹层高度 min(项数 * item_height, popup_max_height)，宽度取 bounds_.width。方向适配用 set_container_bounds 提供的边界：下方空间小于弹层高且上方空间更大时向上展开，弹层顶边贴 bounds_.y - popup_h，否则贴 bounds_.y + bounds_.height。未设置容器边界时上下空间都按 1000 像素算，等于总是向下。open_popup 把 keyboard_index_ 置为 selected_index_ 并触发 on_open 回调，弹层的实际显示由外部场景配合完成。

键盘导航在 is_open_ 为 false 时只有 Enter 或 Space 展开。展开后上下键循环移动并跳过分隔符，Home、End 跳到首尾可用项，Enter 调用 confirm_selection（把 keyboard_index_ 交给 set_selected_index 再 close_popup），Escape 收起。

鼠标处理上，on_mouse_down 先看坐标是否落在弹层矩形内，是则走 handle_popup_click，命中项调用 set_selected_index 并收起，点在弹层内空白处返回 false。坐标不在主区时收起弹层并返回 false。命中主区则把 state_ 置为 pressed 并 toggle_popup。on_mouse_move 在展开时把 hover 同步给键盘索引。

渲染分两层。主区画圆角矩形（展开时描边 2 像素），文字从 padding_left 开始按字体 ascent/descent 垂直居中，右侧画**实心三角箭头**：逐行 `draw_rect` 拼 `arrow_size` 行、每行宽度线性收窄的三角，尖端方向随 `is_dropup_` 翻转（向下展开尖端朝下、向上展开尖端朝上）。用 `draw_rect` 而非 `draw_line` —— `draw_line` 的 1px 线在本后端只有约 10% 覆盖率，深底上几乎看不见（人工验收 ⑥：下拉按钮任何状态都要清晰可见）。展开时 render_popup_list 画弹层：先 `draw_rounded_rect(popup_rect_, radius, popup_bg, popup_border, 1)` 与 `draw_shadow(rect, 4)` 阴影。**（2026-11-28 根因修复：此处原有的 `draw_rect(popup_rect_, popup_bg, popup_border, 1)` 底衬已移除）** 历史成因有两条，均已改在渲染器侧：①圆角填充的 SDF 片元覆盖率方向写反（填充区 alpha=0，`popup_bg` 根本没上屏，非悬浮项呈异色 #12124D）；②`draw_shadow` 的多层同尺寸矩形压在弹层内部遮住内容。分别见 [../backend/rhi/shaders/ui_sdf_shader.md §5.1](../../../backend/rhi/shaders/ui_sdf_shader.md) 与 [../backend/rhi/rhi_ui_renderer.md §5.3](../../../backend/rhi/rhi_ui_renderer.md)。弹层靠自身圆角填充即可正确显色，不需要底衬。之后按 items_ 顺序逐项绘制：分隔符画横线，键盘焦点或 hover 行用 hover_item_bg，选中行用 selected_item_bg，选中文字用 selected_text_color。

> ⚠️ 弹层没有滚动与裁剪。render_popup_list 把所有项按 item_height 依次画出，当项数 * item_height 超过 popup_max_height 时，多出的行画在弹层框之外。弹层高度只影响背景矩形。

> ⚠️ 箭头是实心三角（逐行 `draw_rect` 拼出），方向随 `is_dropup_` 翻转；若改回 `draw_line` 描边三角，深色底上会因为线覆盖率过低而看不见。

> ⚠️ navigate_up 与 navigate_down 的 do-while 在 items_ 全部为分隔符时不终止。构造数据时至少放一个普通项。

> ⚠️ 弹层矩形可以超出 bounds_。事件要能送达 dropdown 本体（on_mouse_down 已能处理弹层内点击），外部场景需按 popup_rect_ 而不是 bounds_ 路由，否则弹层点击收不到。

## 6 旧版兼容接口

set_text 与 get_text 覆盖基类的虚函数，语义是只改显示文本。旧代码若用它当值存储要注意：add_item、set_selected_index 不会读它，set_selected_index 会直接覆盖 display_text_。set_font_size 是 style_.font_size 的便捷入口。

## 7 完整示例

```cpp
#include <UI/Window/control/model/dropdown.h>

ui::control::dropdown dd;
dd.set_position(40, 40);
dd.set_size(180, 30);
dd.add_item("Classic");
dd.add_item("Dark");
dd.add_separator();
dd.add_item("High Contrast");

dd.on_select([](int idx) { /* 切主题 */ });
dd.set_container_bounds(rect(0, 0, 1280, 800));
dd.on_open([](const ui::rect* popup, void* owner) {
    // 把 popup 记入场景的浮层列表，渲染与事件按 popup 范围转发
});

dd.toggle_popup();          // 展开
dd.handle_popup_hover(mx, my);
dd.handle_popup_click(mx, my);   // 选中并收起
dd.render(renderer);
```

示例未编译运行。

## 8 常见问题

**选中时回调触发几次？**
set_selected_index 每次调用都触发 on_select，包括代码主动设置。程序化选中前先判断 selected_index() 是否已是目标值可以避免重复通知。

**下拉列表为什么被别的控件盖住？**
弹层由 dropdown 自己的 render 画出。它在场景中的渲染顺序决定 z 序，把 dropdown 放在较晚渲染的位置，或按 on_open 的矩形在外层画浮层。

**切主题后颜色不更新？**
apply_dropdown_theme 只在字段 alpha 为 0 时填色。第一次渲染后颜色已被写入 style_，后续主题切换不会覆盖，需要重新 set_style 或手工改字段。
