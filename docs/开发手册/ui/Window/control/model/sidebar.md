# sidebar 模块手册

> 模块文件：include/UI/Window/control/model/sidebar.h
> 职责：提供带 Tab 栏、搜索过滤、多级分区导航、双边缘拖拽和折叠图标模式的侧边栏控件
> 交叉链接：[base.md §3](../base.md)、[dock_system.md §4](dock_system.md)、[theme.md §4](../../theme.md)

sidebar.h 为纯头文件，声明与实现同文件，没有对应的 .cpp 编译单元。

> ⚠️ 使用前须知：点击搜索栏不会获得焦点，文本输入在外部未调用 set_focused(true) 时永远无效；hovered_item_id_ 等悬停字段从不被赋值，悬停高亮不会出现；滚动条拖拽缺少开始逻辑，滑块只能看不能拖；搜索过滤后渲染布局与点击命中布局不一致，点中的行可能不是看到的行；禁用项仍可点击并触发回调；渲染与命中只递归两层分区，更深的 children 被忽略。

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

sidebar 面向 IDE 风格的导航面板，头注释明确以 VS Code、JetBrains 的侧边栏为参照。它把四类结构组织在一个控件里：多级分区导航（sidebar_section 支持递归 children）、顶部 Tab 栏（sidebar_tab）、即时搜索过滤（子串匹配、不区分大小写）、以及面板边缘的宽度拖拽和折叠为图标条模式。控件还附带 dock_config 与 make_dock_panel_info，用于把自身注册进 dock_system 的面板工厂。

控件默认构造矩形为 rect(0, 0, 260, 600)，可聚焦（is_focusable 返回 true），键盘导航与搜索输入都要求 has_focus_ 为 true。

## 2 引入方式与依赖

```cpp
#include "UI/Window/control/model/sidebar.h"
```

头文件包含列表：../base.h、../../core/ui_renderer.h、../../core/ui_event.h、../../core/font_manager.h、../../core/text_metrics.h、../../theme.h、dock_system.h，以及标准库 string、vector、functional、algorithm、cmath。

实现全部内联在类定义内，不产生独立目标文件。使用方只需保证上述头文件可见，并链接 font_manager 与 theme_manager 所在的构建单元（构建划分见 [base.md §2](../base.md)）。dock_system.h 的引入是为了 make_dock_panel_info 与 dock_config 的类型定义，不使用 Dock 集成时也随本头文件一并编译。

## 3 类型定义

| 类型 | 说明 |
|------|------|
| `sidebar_item` | 导航项。字段 text（显示文本）、tooltip（工具提示，当前无任何读取方）、id（默认 -1）、enabled（默认 true）、selected（选中标志，由 select_item 维护）、on_click（点击回调，参数为 item id）。 |
| `sidebar_section` | 分区。字段 title、expanded（默认 true）、id（默认 -1）、items（直接子项）、children（子分区，类型递归）。 |
| `sidebar_tab` | Tab 项。字段 title、id（默认 -1）、enabled（默认 true，当前渲染与点击均不检查该字段）。 |
| `sidebar::dock_config` | Dock 注册信息。字段 id（"sidebar"）、title（"侧边栏"）、closable（true）、floatable（true）、default_width（260）、default_height（400）、default_region（"left"）。 |
| `sidebar::sidebar_style` | 私有样式聚合，19 个 color 字段加 apply_theme()，外部无 setter，见 5.7。 |

sidebar_section 提供三个成员函数：

| 函数 | 行为 |
|------|------|
| `sidebar_item* find_item(int item_id)` | 先在 items 中找 id，找不到再递归 children，返回首个命中指针。 |
| `sidebar_section* find_section(int section_id)` | 自身 id 命中返回 this，否则递归 children。 |
| `int total_visible_count() const` | 统计 items.size()；expanded 时对每个子分区累加 1 加子分区自身统计值（1 表示子分区头占一行）。 |

## 4 API 参考

### 4.1 工厂与类型

| 函数 | 说明 |
|------|------|
| `static constexpr control_type get_static_type()` | 返回 control_type::sidebar。 |
| `static control_base* create()` | 返回 new sidebar()。 |
| `control_type get_type() const override` | 返回 control_type::sidebar。 |
| `sidebar()` | 构造，bounds_ 置为 rect(0, 0, 260, 600)。 |

### 4.2 分区管理

| 函数 | 说明 |
|------|------|
| `void add_section(const sidebar_section&)` | 追加顶层分区。 |
| `void remove_section(int section_id)` | 按 id 删除顶层分区，子分区不单独参与顶层删除匹配。 |
| `void clear_sections()` | 清空全部分区。 |
| `sidebar_section* find_section(int section_id)` | 递归查找分区（含子分区）。 |
| `const std::vector<sidebar_section>& get_sections() const` | 只读引用返回分区列表。 |

### 4.3 Tab 管理

| 函数 | 说明 |
|------|------|
| `void add_tab(const sidebar_tab&)` / `void remove_tab(int)` | 追加、按 id 删除 Tab。 |
| `void select_tab(int tab_id)` | 直接设置 selected_tab_id_，不校验 id 存在性，不触发回调。 |
| `int get_selected_tab() const` | 返回 selected_tab_id_，未选择时为 -1。 |
| `void set_show_tabs(bool)` / `bool get_show_tabs() const` | Tab 栏显隐，默认 true。 |
| `void set_tab_bar_height(int)` | Tab 栏高度，默认 36。 |
| `void set_on_tab_switch(std::function<void(int)>)` | 点击 Tab 时以 Tab id 回调。 |

### 4.4 选择管理

| 函数 | 说明 |
|------|------|
| `void select_item(int item_id)` | 先递归清空所有 item.selected，再把命中项置 true，并记录 selected_item_id_；id 不存在时仅记录 id。 |
| `int get_selected_item() const` | 返回 selected_item_id_。 |
| `void set_on_item_select(std::function<void(int)>)` | 选择变化回调（点击与键盘导航均触发）。 |

### 4.5 搜索过滤

| 函数 | 说明 |
|------|------|
| `void set_show_search(bool)` / `bool get_show_search() const` | 搜索栏显隐，默认 true。 |
| `void set_search_placeholder(const std::string&)` | 占位文本，默认 "搜索..."。 |
| `void set_on_search_changed(std::function<void(const std::string&)>)` | 搜索文本变化回调，参数为当前 search_text_。 |

### 4.6 尺寸与布局参数

| 函数 | 说明 |
|------|------|
| `void set_width(int w)` | 钳制到 [min_width_, max_width_] 后写入 width_。 |
| `int get_width() const` | 返回 current_width()，折叠时为 collapsed_icon_width_。 |
| `void set_min_width(int)` / `void set_max_width(int)` | 拖拽钳制范围，默认 120 与 500。 |
| `void set_item_height(int)` | 行高，默认 26。 |
| `void set_section_header_height(int)` | 分区头高度，默认 28。 |
| `void set_indent_size(int)` | 每层缩进像素，默认 16。 |

### 4.7 边缘拖拽

| 函数 | 说明 |
|------|------|
| `void set_resizable_left(bool)` / `void set_resizable_right(bool)` | 左右边缘拖拽开关，默认左关右开。 |
| `bool is_resizing() const` | 左或右拖拽进行中返回 true（不含滚动条拖拽状态）。 |

### 4.8 折叠为图标模式

| 函数 | 说明 |
|------|------|
| `void set_collapsible(bool)` | 允许折叠，默认 false。 |
| `void collapse_to_icons(bool collapse)` | 仅当 collapsible_ 为 true 时切换 collapsed_to_icons_。 |
| `bool is_collapsed_to_icons() const` | 查询折叠状态。 |
| `void set_collapsed_icon_width(int)` | 图标条宽度，默认 48。 |

### 4.9 焦点

`is_focusable()` 返回 true；`set_focused(bool)` 与 `is_focused()` 操作 has_focus_。

### 4.10 Dock 集成

| 函数 | 说明 |
|------|------|
| `void set_dock_config(const dock_config&)` / `const dock_config& get_dock_config() const` | 读写 dock_config_ 成员。 |
| `template<typename DockPanelInfo> static DockPanelInfo make_dock_panel_info(const std::string& id, const std::string& title)` | 填充 id、title、closable=true、floatable=true、default_width=260、default_height=400、default_region=dock_region::left，factory 返回 new sidebar()。 |

## 5 行为详解

### 5.1 渲染顺序

render 每帧先调用 style_.apply_theme()。折叠态只画图标条并返回。展开态在 current_width() 宽度内依次绘制背景、右边框线、Tab 栏（show_tabs_ 且 tabs_ 非空时）、搜索栏（show_search_ 时）、内容区、滚动条、拖拽手柄。内容区外推 push_scissor 裁剪，画完 pop_scissor。

### 5.2 内容区布局与过滤

内容 y 从 content_area.y 减 scroll_offset_ 起算。顶层分区的过滤规则是：标题通过 matches_filter 则整区参与；标题不通过时再查直接 items，任一匹配则该区仍参与。单个 item 是否绘制再各自过 matches_filter，被过滤的 item 不占行高。child 分区头无条件占行，child.items 同样逐项过滤。

render_section 自身不推进 y，由调用方在调用后累加 section_header_height_。它的完全不可见判定是 `y + section_header_height_ <= content_area.y - section_header_height_`，相当于多算一个头高，滚出顶部不远的分区头仍会发出绘制调用，由 scissor 裁掉，仅影响效率。y 达到内容区底部时 render_section 直接返回。

递归只做两层：顶层 section 的 items 与 children，child 的 items 与 child 头都会渲染，child.children 及更深结构完全不出现。

### 5.3 点击命中

handle_item_click 从 y = content_area.y - scroll_offset_ 重新累计。点中分区头翻转 expanded；expanded 时逐项比较 item_rect，命中则 select_item(item.id)、调用 item.on_click(item.id)、再调用 on_item_select_(item.id)。child 头翻转 child.expanded，child.items 命中逻辑相同。

命中计算对 items 无条件累加 item_height_，不应用 matches_filter。搜索过滤生效时渲染布局与命中布局错位，视觉上点第一行可能命中被隐藏的那一项。

命中过程不检查 item.enabled，禁用项照常选中并触发两级回调。tooltip 字段在全文件中无任何读取，悬停不会显示提示。

### 5.4 事件优先级

handle_event 按以下顺序分派，命中即返回：

1. key_down 且 has_focus_：交给 handle_keyboard_nav，返回其结果。
2. text_input 且 has_focus_ 且 show_search_：search_text_ 追加本次文本并回调 on_search_changed_。追加是唯一操作，没有退格或清空逻辑，删除搜索字符需要外部代码重建 search_text_（当前无 setter）。
3. 非鼠标事件返回 false。
4. mouse_button_up：清掉三个拖拽标志；此前若在拖拽则吞掉本次事件。
5. mouse_motion：左拖 delta = drag_start_x_ 减 m->x，右拖 delta = m->x 减 drag_start_x_，宽度为 drag_start_width_ 加 delta 钳制到 [min_width_, max_width_]。滚动条拖拽分支读取 scrollbar_drag_start_y_ 与 scrollbar_drag_start_offset_，但全文件没有把 is_dragging_scrollbar_ 置 true 的代码，分支永远进不去。不在拖拽时 motion 返回 false，hovered_item_id_、hovered_tab_id_、hovered_section_id_ 没有任何赋值点，悬停高亮分支不会生效。
6. mouse_button_down：先测左热区（resizable_left_ 时 bounds_.x 减 2 起宽 6 像素）与右热区（resizable_right_ 时右边缘减 4 起宽 6 像素）；折叠态命中控件即返回 true 不再分派内部交互；然后依次测 Tab 栏、搜索栏、内容区。搜索栏命中返回 true 并注释为获得焦点，代码没有设置 has_focus_，点击搜索栏本身无法让文本输入生效。
7. mouse_wheel：指针在控件内时 scroll_offset_ 减 wheel_y 乘 item_height_，随后 clamp_scroll()。

### 5.5 键盘导航

handle_keyboard_nav 基于 get_visible_flat_items() 的扁平列表，键位如下：

| 键 | 行为 |
|----|------|
| up / down | 选中上一项或下一项，到边界仍返回 true 并触发 on_item_select_。 |
| home / end | 选中首项或末项。 |
| enter | 触发选中项的 on_click 与 on_item_select_，不检查 enabled。 |
| escape | has_focus_ 置 false。 |
| left / right | 折叠或展开选中项所在的分区。 |

get_visible_flat_items 的过滤口径与渲染不同：顶层标题不匹配时整区跳过，不再检查 items，因此渲染可见但标题不匹配的区不会进入键盘序列。它同样只递归两层。find_section_of_item 对子分区中的项返回的是顶层分区指针，left 与 right 实际折叠、展开顶层分区，不作用于选中项直接所属的子分区。

### 5.6 滚动

滚轮步进固定为 item_height_。clamp_scroll 估算 content_height_ 为各顶层分区头高度之和加 expanded 分区的 items 数乘 item_height_，不计子分区头与子项行；滚动上限用该估算值减 bounds_.height，未扣除 Tab 栏与搜索栏占用的高度。估算值与 render 实际走过的行数不一致，子分区较多时滚动范围偏小。滚动条仅在实际内容高度超过内容区时绘制，滑块高度为 max(20, 轨道高平方除内容高)，位置按 scroll_offset_ 比例映射，不绘制轨道。

### 5.7 折叠图标条与拖拽手柄绘制

render_collapsed_icons 画 collapsed_bg 背景加边框，对每个 items 非空的分区取标题首字符 substr(0, 1) 居中绘制，行距固定 24 像素，起点为 bounds_.y 加 8，无 scissor 也不裁剪。多字节 UTF-8 标题的首字节单独绘制会出现乱码。高亮判断用该分区首项 id 是否等于 selected_item_id_，与实际选中项无关。折叠态没有点击展开或弹出 tooltip 的交互。

render_resize_handles 只处理右侧：resizable_right_ 为 true 时始终在右边缘画一条 4 像素宽、alpha 80 的 resize_hover 色块，与是否悬停或拖拽无关。resizable_left_ 没有对应绘制。

### 5.8 样式

sidebar_style 的 19 个颜色字段默认全透明，apply_theme 只把 alpha 仍为 0 的字段从 theme_manager::get().palette() 补齐（surface、outline_variant、surface_variant、primary_container、on_surface、primary、on_surface_variant、outline）。字段一旦着色便不再随主题刷新，换主题后旧配色保留。该结构是私有成员且无公开 setter，外部无法定制配色。

## 6 旧版兼容接口

无。sidebar.h 不含旧版接口或废弃别名。

## 7 完整示例

以下示例使用真实 API 组装带 Tab、搜索和嵌套分区的侧边栏。示例未编译运行。

```cpp
#include "UI/Window/control/model/sidebar.h"

using namespace ui;
using namespace ui::control;

// 构建侧边栏
auto* bar = new sidebar();
bar->set_bounds(rect(0, 0, 260, 600));

// Tab 栏
bar->add_tab({ "资源", 1, true });
bar->add_tab({ "结构", 2, true });
bar->select_tab(1);
bar->set_on_tab_switch([](int id) {
    // 切换 Tab，id 为 1 或 2
});

// 分区与子分区
sidebar_section files;
files.title = "文件";
files.id = 10;
files.items.push_back({ "打开", "", 101, true, false,
    [](int id) { /* 打开文件 */ } });
files.items.push_back({ "保存", "", 102, true, false,
    [](int id) { /* 保存 */ } });

sidebar_section recent;
recent.title = "最近";
recent.id = 11;
recent.expanded = true;
recent.items.push_back({ "project_a", "", 111, true, false,
    [](int id) { /* 打开工程 */ } });
files.children.push_back(recent);

bar->add_section(files);
bar->select_item(101);

// 搜索与选择回调
bar->set_search_placeholder("过滤导航项");
bar->set_on_search_changed([](const std::string& text) {
    // 过滤条件变化
});
bar->set_on_item_select([](int id) {
    // 选中项变化
});

// 尺寸与拖拽
bar->set_min_width(180);
bar->set_max_width(420);
bar->set_resizable_left(false);
bar->set_resizable_right(true);

// 搜索输入需要焦点
bar->set_focused(true);

// 渲染与事件由上层容器驱动
// bar->render(renderer);
// bar->handle_event(ev);
```

## 8 常见问题

**点击搜索框后打字没有反应？** 代码没有设置 has_focus_，文本输入分支要求 has_focus_ 为 true。请在外部逻辑里对控件调用 set_focused(true)（如上例所示），输入才会追加进 search_text_。

**为什么鼠标移上去没有任何高亮？** hovered_item_id_、hovered_tab_id_、hovered_section_id_ 三个字段在全文件中没有赋值点，render_item 与 render_section 的悬停分支永远走不到。

**滚动条滑块拖不动？** is_dragging_scrollbar_ 只在 mouse_button_up 被清 false，没有置 true 的代码，拖拽分支是死代码。目前只能用滚轮滚动。

**搜索过滤后点击行，回调的 id 和看到的不一样？** 渲染时被过滤的 item 不占行高，handle_item_click 计算命中矩形时却对所有 item 无条件累加 item_height_，两种布局错位。建议在搜索生效期间以 on_search_changed 的结果重建分区，或在确认修掉该错位前避免依赖点击命中。

**子分区里的深层节点不显示？** 渲染、命中和键盘序列都只递归两层。child.children 里的内容不会被绘制，也不会被点击或键盘访问。

**禁用项为什么还能点？** handle_item_click 与 enter 键都不检查 item.enabled，禁用项照常选中并触发 on_click。需要禁用语义时请在回调内自行判断。

**tooltip 设置了为什么不显示？** sidebar_item::tooltip 在头文件中没有被读取的代码，当前是预留字段。

**Tab 栏的宽度在中文标题下对不齐？** Tab 宽度按 title.size() 乘 8 加 20 估算，size() 返回字节数，UTF-8 中文每个字 3 字节，估算值偏大。命中计算与绘制用同一公式，位置一致但视觉间距不均。
