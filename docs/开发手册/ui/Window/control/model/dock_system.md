# dock_system 手册

> 模块文件：`include/UI/Window/control/model/dock_system.h`（声明与实现同文件，全部内联）
> 职责：提供可拖拽停靠面板系统 dock_system 与面板容器 dock_panel，支持左/右/上/下/中心五区域、浮动窗口、标题栏按钮、分隔条调宽与拖拽预览
> 交叉链接：[panel.md §4](./panel.md)、[dock_layout.md §4](./dock_layout.md)、[theme.md §4](../../theme.md)

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

dock_system 是 IDE 风格的面板宿主。面板先注册 dock_panel_info（含内容工厂），show_panel 时实例化 dock_panel 并放进左、右、上、下四个停靠区域之一，或 float_panel 变成浮动窗口。区域内面板并排等分，区域之间用分隔条调整宽度高度。dock_panel 自带标题栏、关闭按钮、浮动切换按钮与内容容器。控件类型：dock_panel 返回 control_type::panel，dock_system 返回 control_type::dock_system。实现全部在头文件内。

## 2 引入方式与依赖

```cpp
#include <UI/Window/control/model/dock_system.h>
```

依赖 `control/base.h`、`core/ui_renderer.h`、`core/ui_event.h`、`core/font_manager.h`、`theme.h`、`control/model/panel.h`（split_panel 用于中心区域）以及标准库 memory、unordered_map。经 `mylib_ui_core` 目标使用。

## 3 类型定义

`ui::control::dock_region`：left、right、top、bottom、center、floating。附带 `inline std::ostream& operator<<` 输出枚举名，供测试框架使用。

`ui::control::dock_panel_info`，面板注册信息：

| 字段 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| id | std::string | 空 | 唯一标识 |
| title | std::string | 空 | 标题栏文字 |
| tooltip | std::string | 空 | 预留，未使用 |
| closable | bool | true | 显示关闭按钮 |
| floatable | bool | true | 显示浮动切换按钮 |
| min_width | int | 100 | 预留，布局未使用 |
| min_height | int | 60 | 预留，布局未使用 |
| default_width | int | 260 | 预留，布局未使用 |
| default_height | int | 200 | 预留，布局未使用 |
| default_region | dock_region | left | show_panel 新建时进入的区域 |
| factory | std::function<control_base*()> | 空 | 内容控件工厂 |

`ui::control::floating_window`：panel_id、window_rect、is_active。`ui::control::drag_preview_state`：active、target_region、preview_rect、source_panel_id、show_indicator。

## 4 API 参考

### 4.1 class ui::control::dock_panel

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 静态类型 | `static constexpr control_type get_static_type()` | 返回 control_type::panel |
| 工厂 | `static control_base* create()` | 返回 new dock_panel |
| 面板信息 | `void set_panel_info(const dock_panel_info&)` / `const dock_panel_info& get_panel_info() const` | 同步标题到 set_text |
| 面板 ID | `const std::string& get_panel_id() const` |  |
| 内容 | `void set_content(control_base* content)` / `control_base* get_content() const` | 裸指针，见 ⚠️ |
| 按钮悬停 | `is_close_button_hovered()` / `is_float_button_hovered()` / `is_title_bar_hovered() const` |  |
| 回调 | `set_on_close` / `set_on_toggle_float` / `set_on_drag_start(std::function<void()>)` |  |
| 状态 | `set_active` / `is_active` / `set_floating` / `is_floating` / `set_collapsed` / `is_collapsed` |  |
| 内容矩形 | `rect get_content_rect() const` | 标题栏以下区域 |
| 标题栏高 | `void set_title_bar_height(int h)` / `int get_title_bar_height() const` |  |
| 渲染 | `void render(ui_renderer* renderer) override` |  |
| 事件 | `bool handle_event(ui_event& e) override` | 标题栏与内容转发 |

### 4.2 class ui::control::dock_system

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 注册 | `void register_panel(const dock_panel_info& info)` / `void unregister_panel(const std::string& id)` |  |
| 查询注册 | `const dock_panel_info* find_registered_panel(const std::string&) const` / `get_registered_panels() const` |  |
| 显示 | `void show_panel(const std::string& id)` | 已有则显示并激活，否则按注册信息新建 |
| 隐藏 | `void hide_panel(const std::string& id)` | 只 set_visible(false) |
| 关闭 | `void close_panel(const std::string& id)` | 从区域、浮动表、实例表移除 |
| 查实例 | `dock_panel* find_panel(const std::string&)` 及 const 版本 |  |
| 激活 | `void activate_panel(const std::string& id)` / `const std::string& get_active_panel_id() const` |  |
| 区域尺寸 | `void set_region_size(dock_region, int)` / `int get_region_size(dock_region) const` | 下限 50，默认 260 |
| 浮动 | `void float_panel(const std::string& id)` | 脱离区域，固定初始矩形 |
| 停靠 | `void dock_panel_to_region(const std::string& id, dock_region region)` |  |
| 拖拽预览 | `set_drag_preview` / `get_drag_preview` / `clear_drag_preview` |  |
| 区域可见 | `set_region_visible(dock_region, bool)` / `is_region_visible(dock_region) const` |  |
| 分隔条宽 | `set_splitter_width(int)` / `get_splitter_width() const` | 默认 4 |
| 渲染/事件 | `render` / `handle_event` override |  |
| 布局 | `void on_parent_resize(const rect& available) override` / `void recalc_layout()` |  |
| 区域矩形 | `rect get_region_rect(dock_region) const` / `rect get_center_rect() const` |  |
| 面板表 | `const std::vector<dock_panel*>& get_region_panels(dock_region) const` / `get_floating_windows() const` |  |
| 回调 | `set_on_panel_closed` / `set_on_panel_floated` / `set_on_panel_docked` / `set_on_panel_activated` / `set_on_layout_changed` |  |

## 5 行为详解

show_panel 三条路径：面板已在某区域时置可见并 activate_panel；在浮动表时只置可见；都没有时按注册信息调 create_panel（内部跑 info.factory 造内容控件、挂关闭/浮动/拖拽回调），放进 default_region 并 recalc_layout。close_panel 从区域向量、浮动表、active_panels_ 三处删除并 recalc_layout，本身不触发回调，回调由 dock_panel 的 on_close 包装层触发。

区域布局由 calc_region_rects 从 bounds_ 依次扣出左右上下（各自宽度高度取 region_sizes_，扣掉 splitter_width_），剩余是中心区域。layout_region_panels 把区域内的面板均分：上下区域横向切、左右区域纵向切。layout_center_region 建一个空的 split_panel 占据中心矩形。

渲染顺序：中心背景、四个区域（背景加面板）、中心 split_panel、分隔条、拖拽预览。dock_panel 渲染圆角底、标题栏（激活时 primary_container 底色）、标题文字、关闭 X、浮动图标，内容控件在 push_scissor 的内容矩形内渲染并同步 set_bounds。

事件分发顺序：分隔条拖拽优先，其次各区域面板、中心 split_panel、浮动面板，都没人处理时返回 bounds_.contains。分隔条按下记录区域与起点尺寸，移动时按 delta 更新区域尺寸（下限 50），抬起触发 on_layout_changed。

拖拽预览是半成品协作机制：dock_panel 的 on_drag_start 只把 drag_preview_ 置 active 并记 source_panel_id，target_region 与 preview_rect 需要外部通过 set_drag_preview 填充，render_drag_preview 负责画区域高亮与预览框。

> ⚠️ dock_system::render 不绘制浮动窗口。浮动面板只在 handle_event 里被分发事件，画面需要外部单独渲染或把它挂到场景层。把面板 float_panel 之后看不到内容，多半是这个原因。

> ⚠️ layout_floating_windows 用 floating_window::window_rect 回写面板 bounds。dock_panel 拖标题栏只改自身 bounds_，不更新 window_rect，任何 recalc_layout（改区域尺寸、开关区域）都会把浮动窗口弹回记录位置。

> ⚠️ factory 返回的内容控件是裸指针，dock_panel 与 dock_system 都不释放 content_。调用方要保证内容控件的生命周期，或自管内存。

> ⚠️ rebuild_region_splitter 名义上重建分割器，实际只把空指针与不可见面板从区域向量里清掉。hide_panel 隐藏的面板在下一次同区域 add_panel_to_region 或 close_panel 时会被移出区域表，之后 show_panel 会走新建路径再造一个同 ID 实例。

> ⚠️ 区域内面板永远等分，min_width、min_height、default_width、default_height 只是注册信息，布局不读取。多面板时想单独调宽只能改 dock_system 源码。

> ⚠️ 浮动切换按钮把面板 dock 回去时固定停靠到 left 区域；float_panel 的初始矩形固定为 (100, 100, 300, 200)。

## 6 旧版兼容接口

dock_panel 的 get_static_type 与 panel.h 中 ui::control::panel 共用 control_type::panel 枚举值。按类型分发事件的旧代码无法区分两者，需要靠 get_panel_id 之类的接口进一步判断。

## 7 完整示例

```cpp
#include <UI/Window/control/model/dock_system.h>
#include <UI/Window/control/model/dock_layout.h>

ui::control::dock_system dock;
dock.set_position(0, 0);
dock.set_size(1280, 800);

ui::control::dock_panel_info info;
info.id = "explorer";
info.title = "资源管理器";
info.default_region = ui::control::dock_region::left;
info.factory = []() -> ui::control_base* {
    return new ui::control::scroll_list();   // 所有权约定由调用方管理
};
dock.register_panel(info);

dock.show_panel("explorer");
dock.set_region_size(ui::control::dock_region::left, 300);
dock.recalc_layout();

dock.set_on_panel_closed([](const std::string& id) { /* 面板被关闭 */ });
dock.render(renderer);
dock.handle_event(e);
```

示例未编译运行。

## 8 常见问题

**为什么 float_panel 之后什么都不显示？**
dock_system 不渲染浮动窗口。需要外部按 get_floating_windows 的矩形单独渲染，或把浮动面板接进自己的场景层。

**怎么调整左右区域宽度？**
set_region_size 或拖分隔条。区域内多个面板是等分的，不能单独调每个面板。

**面板内容控件谁来释放？**
factory 返回的指针没人接管，调用方负责释放。不要把栈对象地址塞进 factory。

**拖拽面板到目标区域的落点逻辑在哪？**
不在本文件。dock_panel 拖拽只置 drag_preview 状态，落点判定与 set_drag_preview 填充由外部协作完成，本模块负责画预览。
