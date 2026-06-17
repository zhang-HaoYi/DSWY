# 现代化侧边栏与 Dock 停靠系统设计

> **状态**：设计阶段
> **创建日期**：2026-06-17
> **关联审查报告**：`docs/window_ui_code_review_2026-06-16.md`

---

## 目录

1. [概述](#1-概述)
2. [现状分析](#2-现状分析)
3. [设计目标](#3-设计目标)
4. [整体架构](#4-整体架构)
5. [阶段 1：Panel 基础能力完善](#5-阶段-1panel-基础能力完善)
6. [阶段 2：Sidebar 侧边栏控件](#6-阶段-2sidebar-侧边栏控件)
7. [阶段 3：TreeView 树形控件](#7-阶段-3treeview-树形控件)
8. [阶段 4：Dock 停靠系统](#8-阶段-4dock-停靠系统)
9. [样式系统设计](#9-样式系统设计)
10. [渲染流程设计](#10-渲染流程设计)
11. [事件处理设计](#11-事件处理设计)
12. [与审查报告的整合](#12-与审查报告的整合)
13. [文件变更清单](#13-文件变更清单)
14. [测试计划](#14-测试计划)
15. [实现步骤路线图](#15-实现步骤路线图)

---

## 1. 概述

本文档描述 Window UI 模块的**现代化侧边栏控件**及配套的 **Dock 停靠系统**设计方案。设计方向由用户确认：

- **扩展 `panel`**：实现文档承诺但代码未实现的功能（`set_collapsible()` / `add_child()`）
- **多级嵌套**：sidebar 支持多级分组，类似 VS Code 资源管理器的树形导航
- **Dock/停靠支持**：面板可停靠到窗口左侧/右侧/底部，支持拖拽脱离浮动
- **双边缘拖拽**：sidebar 左右两侧都可以拖拽调整宽度

---

## 2. 现状分析

### 2.1 现有能力

| 控件 | 文件 | 能力 | 与 Sidebar 的关系 |
|------|------|------|-------------------|
| `panel` | `control/model/panel.h` | 标题栏 + 背景 + 阴影 | **需扩展**：添加子控件管理 + 折叠 |
| `split_panel` | `control/model/panel.h` | 双面板分割器，可拖拽分割线 | 停靠布局的基础 |
| `container` | `control/model/container.h` | 子控件管理 + 滚动 + 裁剪 | sidebar 内容区的参考实现 |
| `scroll_list` | `control/model/scroll_list.h` | 平铺滚动列表 + 选中 + 滚动条 | sidebar 导航项的参考实现 |
| `toolbar` | `control/model/toolbar.h` | 水平按钮栏 + 激活态 | tab 栏的参考实现 |
| `context_menu` | `control/model/context_menu.h` | 弹出菜单 + 键盘导航 + 滚动 | 菜单交互的参考实现 |
| `border_layout` | `control/model/layout.h` | 五区域布局计算器（非控件） | 停靠布局的参考 |

### 2.2 关键差距

| 缺失能力 | 现状 | 优先级 |
|---------|------|--------|
| Panel 子控件管理 | 文档承诺 `add_child()` 但代码未实现 | **P0** |
| Panel 折叠功能 | 文档承诺 `set_collapsible()` 但代码未实现 | **P0** |
| 树形视图 | 不存在 | **P1** |
| 侧边栏控件 | 不存在 | **P1** |
| Tab 页控件 | 不存在 | **P1** |
| Dock 停靠系统 | 完全不存在 | **P2** |
| 面板浮动/脱离 | 不存在 | **P2** |
| 动画/过渡系统 | 不存在（仅 progress_bar 有本地动画时间） | **P3** |

### 2.3 已有模式可复用

1. **`container` 子控件模式**：`add_child()` / `remove_child()` / `children()` 重写 / 逆序事件分发 / 滚动裁剪
2. **`split_panel` 拖拽模式**：`is_dragging_` + `drag_start_pos_` + 鼠标偏移量计算 + `clamp`
3. **`scroll_list` 列表项模式**：固定行高 + 可见范围计算 + 滚动条渲染
4. **`toolbar` 激活态模式**：`active_index_` + 点击切换 + 颜色区分
5. **`context_menu` 键盘导航**：↑↓ 方向键 + Enter 确认 + Escape 关闭
6. **`style` 样式基类**：透明色默认 + `apply_*_theme()` 主题解析
7. **`control_base` 控件树**：`children()` / `for_each_child()` / `find_child()` / `is_focusable()`

---

## 3. 设计目标

### 3.1 功能目标

| 目标 | 描述 |
|------|------|
| **可折叠面板** | panel 支持折叠/展开，折叠时只显示标题栏 |
| **多级嵌套导航** | sidebar 的 section 支持无限层级嵌套（树形） |
| **Tab 页切换** | sidebar 顶部可选 Tab 栏，切换不同导航视图 |
| **单选激活** | 同一时间只有一个 item 被选中，支持回调通知 |
| **双边缘拖拽** | sidebar 左右两侧都可拖拽调整宽度 |
| **折叠为图标栏** | sidebar 可整体折叠为仅显示图标的窄条 |
| **Dock 停靠** | 面板可拖拽停靠到窗口四边，支持吸附/预览 |
| **浮动面板** | Dock 面板可脱离窗口成为独立浮动窗口 |
| **搜索过滤** | sidebar 顶部可选搜索栏，实时过滤导航项 |
| **键盘导航** | 完整的 ↑↓←→ / Enter / Escape / Tab 支持 |

### 3.2 设计约束

- 遵循现有 `control_base` → `model` → `scene` 架构
- 新控件必须注册到 `control_type` 枚举 + `factory_registry`
- 渲染通过 `ui_renderer*` 抽象接口，不直接访问 SDL/RHI
- 样式使用 `style` 基类 + `color::transparent()` 默认 + `apply_*_theme()` 主题解析
- 子控件由 `scene` 拥有（`unique_ptr<model>`），控件内用裸指针引用
- 文本度量使用 `text_metrics` 抽象层（P3-7），不硬编码字符宽度

---

## 4. 整体架构

### 4.1 系统层级

```
DockManager (停靠管理器，场景级)
    ├── DockZone[]            ← 四边停靠区域检测
    ├── FloatingPanel[]       ← 浮动面板列表
    └── DockPreview           ← 停靠预览高亮

sidebar (侧边栏控件，control_base 子类)
    ├── TabBar                ← 顶部 Tab 栏（可选）
    ├── SearchBar             ← 搜索过滤栏（可选）
    ├── SectionHeader[]       ← 分区标题（可折叠）
    │   └── SidebarItem[]     ← 导航项（支持递归嵌套）
    ├── ResizeHandle (L/R)    ← 双边缘拖拽手柄
    └── ScrollBar             ← 滚动条

panel (面板控件，扩展后)
    ├── TitleBar              ← 标题栏（含折叠指示器）
    ├── ContentArea           ← 内容区域
    │   └── children[]        ← 子控件列表（新增）
    └── CollapseButton        ← 折叠按钮（新增）
```

### 4.2 类层次

```
control_base (control/base.h)
  │
  ├── panel                    ← 修改：添加 add_child + collapsible
  │     children_: vector<control_base*>
  │     collapsible_: bool
  │     collapsed_: bool
  │
  ├── split_panel              ← 修改：添加 dock 拖拽感知
  │
  ├── sidebar                  ← 新增
  │     sections_: vector<sidebar_section>
  │     tabs_: vector<sidebar_tab>
  │     search_filter_: string
  │     resize_handles_: [left, right]
  │
  ├── tab_control              ← 新增（可选，独立 Tab 页控件）
  │     tabs_: vector<tab_page>
  │     active_tab_: int
  │
  └── tree_view                ← 新增（通用树形视图）
        root_nodes_: vector<tree_node>
        selected_node_: string

dock_manager                   ← 新增（非 control_base，场景级管理器）
    windows_: map<window_id, dock_context>
    drag_state_: dock_drag_state
    preview_rect_: rect
```

### 4.3 文件结构

```
include/UI/Window/
├── core/ui_types.h                     ← 修改：添加 control_type 枚举值
├── control/base.h                      ← 不修改
├── control/model.h                     ← 不修改
├── control/model/
│   ├── panel.h                         ← 修改：添加 add_child + collapsible
│   ├── sidebar.h                       ← 新增：侧边栏主控件
│   ├── tree_view.h                     ← 新增：树形视图
│   ├── tab_control.h                   ← 新增：Tab 页控件（可选）
│   └── dock_panel.h                    ← 新增：可停靠面板包装器
├── dock/
│   ├── dock_manager.h                  ← 新增：停靠管理器
│   ├── dock_manager.cpp                ← 新增
│   ├── dock_zone.h                     ← 新增：停靠区域检测
│   ├── dock_preview.h                  ← 新增：停靠预览渲染
│   └── floating_panel.h               ← 新增：浮动面板
└── scene.h                             ← 修改：集成 dock_manager + 注册新控件
```

---

## 5. 阶段 1：Panel 基础能力完善

### 5.1 目标

实现 `panel` 文档承诺但代码未实现的功能，为 sidebar 和 dock 提供基础。

### 5.2 变更文件

- `include/UI/Window/control/model/panel.h`（修改 `panel` 类）

### 5.3 新增 API

```cpp
class panel : public control_base {
public:
    // ===== 现有已有（保持不变） =====
    set_title() / get_title()
    set_show_header() / get_show_header()
    set_header_height() / get_header_height()
    set_bg_color() / set_border_color() / set_header_color()
    set_elevation() / set_border_radius()
    get_content_rect()

    // ===== 新增：子控件管理 =====
    void add_child(control_base* child);
    void remove_child(control_base* child);
    void clear_children();
    const std::vector<control_base*>& children() const override;
    size_t child_count() const;

    // ===== 新增：折叠功能 =====
    void set_collapsible(bool enabled);     // 是否允许折叠
    bool is_collapsible() const;
    void set_collapsed(bool collapsed);     // 折叠/展开
    bool is_collapsed() const;
    void toggle_collapsed();                // 切换折叠状态
    bool is_expanded() const;               // 便捷方法: !collapsed_

    // ===== 新增：回调 =====
    void set_on_collapse_changed(std::function<void(bool collapsed)> callback);
};
```

### 5.4 新增成员变量

```cpp
private:
    // === 新增 ===
    std::vector<control_base*> children_;      // 子控件列表（非拥有）
    bool collapsible_ = false;                 // 是否可折叠
    bool collapsed_ = false;                   // 当前折叠状态
    int collapse_button_size_ = 16;            // 折叠指示器大小
    std::function<void(bool)> on_collapse_changed_;
```

### 5.5 渲染变更

```
panel::render(renderer)
  1. if (collapsed_):
  │   Draw: 只渲染标题栏（高度 = header_height_）
  │   Draw: 折叠指示器 ▶ (collapsed) 或 ▼ (expanded)
  │   Draw: 标题文字
  │   return
  │
  2. // 正常渲染（同现有）
  3. Draw: 阴影（elevation > 0）
  4. Draw: 面板主体（圆角 + 背景 + 边框）
  5. Draw: 标题栏（含折叠指示器）
  6. Push scissor(content_rect)
  7. For each child in children_:
  │   child->render(renderer)
  8. Pop scissor
```

### 5.6 事件变更

```
panel::handle_event(e)
  1. 鼠标按下事件:
  │   ├── 检查标题栏区域（show_header && bounds 顶部 header_height_）
  │   │   └── 如果 collapsible_ && 点击在折叠指示器区域:
  │   │       toggle_collapsed()
  │   │       return true
  │   │
  │   └── 如果 !collapsed_:  // 展开时转发给子控件
  │       for each child in children_ (逆序):
  │           if child->hit_test(x, y):
  │               child->handle_event(e)
  │               return true
  │
  2. 鼠标移动事件:
  │   更新 hover 状态（折叠指示器 hover 高亮）
  │
  3. 其他事件:
      转发给子控件（如果展开状态）
```

### 5.7 使用示例

```cpp
// 创建可折叠面板
auto* p = scene.add_control<ui::panel>(ui::rect{10, 10, 300, 400});
p->set_title("属性面板");
p->set_collapsible(true);
p->set_collapsed(false);

// 添加子控件
auto* label = scene.add_control<ui::label>(ui::rect{0, 0, 200, 24});
label->set_text("名称:");
p->add_child(label);

auto* input = scene.add_control<ui::text_input>(ui::rect{0, 30, 200, 28});
p->add_child(input);
```

---

## 6. 阶段 2：Sidebar 侧边栏控件

### 6.1 目标

创建一个支持多级嵌套导航的现代化侧边栏控件，类似 VS Code / JetBrains 风格。

### 6.2 新增文件

- `include/UI/Window/control/model/sidebar.h`

### 6.3 数据结构

```cpp
namespace ui {
namespace control {

// ===== 侧边栏导航项 =====
struct sidebar_item {
    std::string text;                           // 显示文本
    std::string tooltip;                        // 工具提示（可选）
    std::string icon;                           // 图标字符/文本（如 "📁" 或 Unicode 字形）
    int id = -1;                                // 唯一标识
    bool enabled = true;
    bool selected = false;
    void* user_data = nullptr;
    std::function<void(int)> on_click;          // 点击回调（参数=item id）
};

// ===== 侧边栏分区（支持递归嵌套） =====
struct sidebar_section {
    std::string title;                          // 分区标题
    std::string icon;                           // 分区图标（可选）
    bool expanded = true;                       // 展开/折叠状态
    int id = -1;                                // 唯一标识

    std::vector<sidebar_item> items;            // 直接子项
    std::vector<sidebar_section> children;      // 子分区（递归嵌套）

    // 便捷查找方法
    sidebar_item* find_item(int item_id);
    sidebar_section* find_section(int section_id);
    int total_visible_count() const;            // 递归统计可见项数
};

// ===== 侧边栏 Tab 页 =====
struct sidebar_tab {
    std::string title;
    std::string icon;
    int id = -1;
    bool enabled = true;
};
```

### 6.4 Sidebar 类定义

```cpp
class sidebar : public control_base {
public:
    // ===== 工厂注册 =====
    static constexpr control_type get_static_type() {
        return control_type::sidebar;
    }
    static control_base* create() { return new sidebar(); }
    control_type get_type() const override {
        return control_type::sidebar;
    }

    sidebar();

    // ===== 分区管理 =====
    void add_section(const sidebar_section& section);
    void remove_section(int section_id);
    void clear_sections();
    sidebar_section* find_section(int section_id);
    const std::vector<sidebar_section>& get_sections() const;

    // ===== Tab 管理 =====
    void add_tab(const sidebar_tab& tab);
    void remove_tab(int tab_id);
    void select_tab(int tab_id);
    int get_selected_tab() const;
    void set_show_tabs(bool show);
    bool get_show_tabs() const;
    void set_tab_bar_height(int height);
    void set_on_tab_switch(std::function<void(int)> callback);

    // ===== 选择管理 =====
    void select_item(int item_id);
    int get_selected_item() const;
    void set_on_item_select(std::function<void(int)> callback);

    // ===== 搜索过滤 =====
    void set_show_search(bool show);
    bool get_show_search() const;
    void set_search_placeholder(const std::string& text);
    void set_on_search_changed(std::function<void(const std::string&)> callback);

    // ===== 尺寸配置 =====
    void set_width(int width);
    int get_width() const;
    void set_min_width(int w);
    void set_max_width(int w);
    void set_item_height(int h);
    void set_section_header_height(int h);
    void set_indent_size(int pixels_per_depth);
    void set_icon_size(int s);

    // ===== 双边缘拖拽 =====
    void set_resizable_left(bool resizable);
    void set_resizable_right(bool resizable);
    bool is_resizing() const;

    // ===== 折叠为图标模式 =====
    void set_collapsible(bool enabled);
    void collapse_to_icons(bool collapse);
    bool is_collapsed_to_icons() const;
    void set_collapsed_icon_width(int w);

    // ===== 渲染 =====
    void render(ui_renderer* renderer) override;

    // ===== 事件处理 =====
    bool handle_event(ui_event& e) override;

    // ===== 焦点 =====
    bool is_focusable() const override { return true; }
    void set_focused(bool focused) override;
    bool is_focused() const override;

    // ===== 子控件遍历（P3-5 兼容） =====
    const std::vector<control_base*>& children() const override;
    void for_each_child(
        std::function<void(control_base*, int depth)> callback,
        int depth = 0) override;

private:
    // ===== 内部渲染方法 =====
    void render_tab_bar(ui_renderer* renderer);
    void render_search_bar(ui_renderer* renderer);
    void render_sections(ui_renderer* renderer);
    void render_section_header(ui_renderer* renderer,
        const sidebar_section& section, rect header_rect, int depth);
    void render_item(ui_renderer* renderer,
        const sidebar_item& item, rect item_rect, int depth);
    void render_resize_handles(ui_renderer* renderer);
    void render_scrollbar(ui_renderer* renderer);
    void render_collapsed_icons(ui_renderer* renderer);

    // ===== 内部事件处理 =====
    bool handle_resize_left(ui_event& e);
    bool handle_resize_right(ui_event& e);
    bool handle_tab_click(ui_event& e);
    bool handle_search_input(ui_event& e);
    bool handle_item_click(ui_event& e);
    bool handle_section_toggle(ui_event& e);
    bool handle_scroll(ui_event& e);
    bool handle_keyboard_nav(ui_event& e);

    // ===== 内部布局计算 =====
    void layout_items();
    void clamp_scroll();
    void ensure_item_visible(int item_id);
    bool matches_filter(const std::string& text) const;
    rect get_content_rect() const;

    struct flat_item {
        int item_id;
        int section_id;
        int depth;
        rect bounds;
    };
    std::vector<flat_item> get_visible_items() const;

    // ===== 数据 =====
    std::vector<sidebar_section> sections_;
    std::vector<sidebar_tab> tabs_;
    std::string search_text_;
    std::string search_placeholder_ = "搜索...";

    // ===== 状态 =====
    int selected_item_id_ = -1;
    int selected_tab_id_ = -1;
    int hovered_item_id_ = -1;
    int hovered_tab_id_ = -1;
    int hovered_section_id_ = -1;
    bool has_focus_ = false;

    // ===== 布局参数 =====
    int width_ = 260;
    int min_width_ = 180;
    int max_width_ = 500;
    int tab_bar_height_ = 36;
    int search_bar_height_ = 32;
    int section_header_height_ = 28;
    int item_height_ = 26;
    int indent_size_ = 16;
    int icon_size_ = 16;
    int scroll_offset_ = 0;
    int content_height_ = 0;

    // ===== 拖拽状态 =====
    bool resizable_left_ = true;
    bool resizable_right_ = true;
    bool is_dragging_left_ = false;
    bool is_dragging_right_ = false;
    int drag_start_x_ = 0;
    int drag_start_width_ = 0;
    int resize_handle_width_ = 4;

    // ===== 折叠为图标模式 =====
    bool collapsible_ = false;
    bool collapsed_to_icons_ = false;
    int collapsed_icon_width_ = 48;

    // ===== 滚动条状态 =====
    bool is_dragging_scrollbar_ = false;
    int scrollbar_drag_start_y_ = 0;
    int scrollbar_drag_start_offset_ = 0;

    // ===== 回调 =====
    std::function<void(int)> on_item_select_;
    std::function<void(int)> on_tab_switch_;
    std::function<void(const std::string&)> on_search_changed_;

    // ===== 样式 =====
    struct sidebar_style {
        color bg             = color::transparent();
        color border         = color::transparent();
        color tab_bg         = color::transparent();
        color tab_active_bg  = color::transparent();
        color tab_text       = color::transparent();
        color tab_active_text= color::transparent();
        color section_header = color::transparent();
        color section_text   = color::transparent();
        color item_text      = color::transparent();
        color item_hover_bg  = color::transparent();
        color item_active_bg = color::transparent();
        color item_active_indicator = color::transparent();
        color item_active_text = color::transparent();
        color search_bg      = color::transparent();
        color search_border  = color::transparent();
        color search_text    = color::transparent();
        color scrollbar_track = color::transparent();
        color scrollbar_thumb = color::transparent();
        color collapsed_bg   = color::transparent();
        color resize_hover   = color::transparent();

        void apply_theme() {
            auto& pal = theme_manager::get().palette();
            if (bg.a == 0)              bg = pal.surface;
            if (border.a == 0)          border = pal.outline_variant;
            if (tab_bg.a == 0)          tab_bg = pal.surface_variant;
            if (tab_active_bg.a == 0)   tab_active_bg = pal.primary_container;
            if (tab_text.a == 0)        tab_text = pal.on_surface;
            if (tab_active_text.a == 0) tab_active_text = pal.primary;
            if (section_header.a == 0)  section_header = pal.surface_variant;
            if (section_text.a == 0)    section_text = pal.on_surface_variant;
            if (item_text.a == 0)       item_text = pal.on_surface;
            if (item_hover_bg.a == 0)   item_hover_bg = pal.primary_container;
            if (item_active_bg.a == 0)  item_active_bg = pal.primary_container;
            if (item_active_indicator.a == 0) item_active_indicator = pal.primary;
            if (item_active_text.a == 0) item_active_text = pal.primary;
            if (search_bg.a == 0)       search_bg = pal.surface_variant;
            if (search_border.a == 0)   search_border = pal.outline;
            if (search_text.a == 0)     search_text = pal.on_surface;
            if (scrollbar_thumb.a == 0) scrollbar_thumb = pal.outline_variant;
            if (collapsed_bg.a == 0)    collapsed_bg = pal.surface_variant;
            if (resize_hover.a == 0)    resize_hover = pal.primary;
        }
    } style_;
};
```

### 6.5 渲染流程

```
sidebar::render(renderer)
  1. style_.apply_theme()

  2. if (collapsed_to_icons_):
  │   render_collapsed_icons(renderer)
  │   return

  3. Draw: 背景 (style_.bg, 完整 bounds_)
  4. Draw: 右侧边框线 (style_.border)

  5. int content_y = bounds_.y

  6. if (show_tabs_):
  │   render_tab_bar(renderer)
  │   content_y += tab_bar_height_

  7. if (show_search_):
  │   render_search_bar(renderer, content_y)
  │   content_y += search_bar_height_

  8. rect content_area = {bounds_.x, content_y,
  │                       bounds_.width,
  │                       bounds_.get_bottom() - content_y}

  9. renderer->push_scissor(content_area)

  10. int y = content_area.y - scroll_offset_

  11. for each section in sections_:
      ├── if (search_text_ 非空 && 不匹配): skip
      ├── render_section_header(renderer, section, y, depth=0)
      ├── y += section_header_height_
      │
      └── if section.expanded:
          for each item in section.items:
              ├── if (search_text_ 非空 && 不匹配): skip
              ├── render_item(renderer, item, y, depth=0)
              └── y += item_height_

          for each child in section.children:
              render_section(renderer, child, y, depth=1)

  12. content_height_ = y + scroll_offset_ - content_area.y

  13. renderer->pop_scissor()

  14. if (content_height_ > content_area.height):
      render_scrollbar(renderer, content_area)

  15. render_resize_handles(renderer)
```

### 6.6 使用示例

```cpp
auto* sb = scene.add_control<ui::sidebar>(ui::rect{0, 0, 260, 600});
sb->set_resizable_right(true);
sb->set_resizable_left(true);
sb->set_show_search(true);
sb->set_show_tabs(true);

// 添加 Tab
sb->add_tab({"资源管理器", "📁", 0});
sb->add_tab({"搜索", "🔍", 1});
sb->select_tab(0);

// 添加分区（支持递归嵌套）
ui::sidebar_section project_section;
project_section.title = "项目文件";
project_section.icon = "📂";
project_section.expanded = true;
project_section.id = 100;

ui::sidebar_item item1;
item1.text = "main.cpp";
item1.icon = "📄";
item1.id = 1;
item1.on_click = [](int id) { /* 打开文件 */ };
project_section.items.push_back(item1);

// 子分区（多级嵌套）
ui::sidebar_section sub_section;
sub_section.title = "src";
sub_section.icon = "📂";
sub_section.expanded = true;
sub_section.id = 200;

ui::sidebar_item sub_item;
sub_item.text = "engine.cpp";
sub_item.icon = "📄";
sub_item.id = 2;
sub_section.items.push_back(sub_item);

project_section.children.push_back(sub_section);
sb->add_section(project_section);

// 监听选择
sb->set_on_item_select([](int id) {
    std::cout << "选中项目: " << id << std::endl;
});
```

---

## 7. 阶段 3：TreeView 树形控件

### 7.1 目标

创建一个通用的树形视图控件，适用于文件树、大纲视图、组织架构图等场景。

### 7.2 新增文件

- `include/UI/Window/control/model/tree_view.h`

### 7.3 数据结构

```cpp
struct tree_node {
    std::string text;
    std::string icon;
    std::string id;
    bool expanded = true;
    bool selected = false;
    bool enabled = true;
    void* user_data = nullptr;
    std::function<void(const std::string&)> on_click;
    std::vector<tree_node> children;
};

class tree_view : public control_base {
public:
    static constexpr control_type get_static_type() {
        return control_type::tree_view;
    }
    static control_base* create() { return new tree_view(); }

    // 节点管理
    void add_root_node(const tree_node& node);
    void remove_node(const std::string& node_id);
    void clear();
    tree_node* find_node(const std::string& node_id);
    tree_node* get_selected();
    void select_node(const std::string& node_id);

    // 配置
    void set_show_root(bool show);
    void set_indent_size(int px);
    void set_item_height(int h);
    void set_on_select(std::function<void(const std::string&)> callback);

    // 渲染/事件
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& e) override;
    bool is_focusable() const override { return true; }

private:
    std::vector<tree_node> root_nodes_;
    std::string selected_id_;
    int indent_size_ = 16;
    int item_height_ = 24;
    int scroll_offset_ = 0;
    bool show_root_ = true;
    bool has_focus_ = false;
    std::function<void(const std::string&)> on_select_;
};
```

### 7.4 与 Sidebar 的关系

`sidebar` 内部**不继承** `tree_view`，而是自行实现递归嵌套渲染。`tree_view` 作为**独立通用控件**存在。两者共享类似的设计模式但各自独立。

---

## 8. 阶段 4：Dock 停靠系统

### 8.1 目标

实现面板可拖拽停靠到窗口四边（左/右/上/下），支持吸附预览和浮动脱离。

### 8.2 新增文件

```
include/UI/Window/dock/
├── dock_manager.h        ← 核心管理器
├── dock_manager.cpp      ← 实现
├── dock_zone.h           ← 停靠区域检测
├── dock_preview.h        ← 停靠预览渲染
└── floating_panel.h      ← 浮动面板
```

### 8.3 DockZone 设计

```cpp
enum class dock_position { left, right, top, bottom, center, floating };
enum class dock_edge { none, left, right, top, bottom };

struct dock_zone {
    dock_edge edge;
    rect area;
    rect preview_rect;
};

class dock_zone_detector {
public:
    dock_edge detect_edge(int mouse_x, int mouse_y,
                          int window_w, int window_h,
                          int hot_zone_size = 20) const;
    rect calculate_preview(dock_edge edge,
                          int window_w, int window_h,
                          float split_ratio = 0.25f) const;
};
```

### 8.4 DockManager 设计

```cpp
class dock_manager {
public:
    dock_manager(scene* owner_scene);
    ~dock_manager();

    void register_dockable(control_base* panel,
                           const std::string& title,
                           dock_position initial = dock_position::floating);
    void unregister(control_base* panel);

    void dock(control_base* panel, dock_position pos,
              control_base* target = nullptr);
    void undock(control_base* panel);
    void float_panel(control_base* panel, rect window_rect);

    void begin_drag(control_base* panel, int start_x, int start_y);
    void update_drag(int mouse_x, int mouse_y);
    void end_drag(int mouse_x, int mouse_y);
    bool is_dragging() const;

    void layout(rect available_rect);
    void save_layout(const std::string& file);
    void load_layout(const std::string& file);

    void render_dock_preview(ui_renderer* renderer);
    void render_tab_bars(ui_renderer* renderer);

    dock_position get_position(control_base* panel) const;
    bool is_docked(control_base* panel) const;
    bool is_floating(control_base* panel) const;

private:
    struct dock_entry {
        control_base* panel;
        std::string title;
        dock_position position;
        float split_ratio = 0.25f;
        dock_entry* parent = nullptr;
        std::vector<dock_entry*> children;
    };

    scene* scene_;
    std::vector<dock_entry> entries_;
    dock_zone_detector zone_detector_;

    struct drag_state {
        bool active = false;
        control_base* panel = nullptr;
        int start_x = 0, start_y = 0;
        dock_edge target_edge = dock_edge::none;
        rect preview_rect;
    } drag_;

    struct floating_window {
        control_base* panel;
        rect bounds;
        bool is_moving = false;
    };
    std::vector<floating_window> floating_;
};
```

### 8.5 停靠交互流程

```
1. 用户按住面板标题栏拖拽
   └── begin_drag(panel, start_x, start_y)

2. 鼠标移动中
   └── update_drag(mouse_x, mouse_y)
       ├── 检测鼠标是否在窗口边缘 hot_zone
       ├── if 在 hot_zone → 计算 dock_edge + preview_rect
       └── if 超出窗口 → dock_edge = floating

3. 用户释放鼠标
   └── end_drag(mouse_x, mouse_y)
       ├── if floating → 创建独立 window_context
       ├── if docked → 调整相邻面板 split_ratio
       └── scene.layout() 重新布局
```

### 8.6 使用示例

```cpp
auto& dock = scene.get_dock_manager();

auto* sidebar = scene.add_control<ui::sidebar>(...);
dock.register_dockable(sidebar, "资源管理器", dock_position::left);

auto* terminal = scene.add_control<ui::text_display>(...);
dock.register_dockable(terminal, "终端", dock_position::bottom);

auto* editor = scene.add_control<ui::text_editor>(...);
dock.register_dockable(editor, "编辑器", dock_position::center);

dock.load_layout("layout.json");
```

---

## 9. 样式系统设计

### 9.1 主题色映射表

| 样式字段 | Fluent Light | Fluent Dark | 主题槽位 |
|---------|-------------|------------|---------|
| `bg` | `#FFFFFF` | `#2D2D2D` | `pal.surface` |
| `border` | `#E0E0E0` | `#3F3F3F` | `pal.outline_variant` |
| `tab_bg` | `#F5F5F5` | `#252525` | `pal.surface_variant` |
| `tab_active_bg` | `#DEECF9` | `#373737` | `pal.primary_container` |
| `tab_text` | `#1A1A1A` | `#CCCCCC` | `pal.on_surface` |
| `tab_active_text` | `#0078D4` | `#60CDFF` | `pal.primary` |
| `section_header` | `#F5F5F5` | `#252525` | `pal.surface_variant` |
| `section_text` | `#616161` | `#999999` | `pal.on_surface_variant` |
| `item_text` | `#1A1A1A` | `#CCCCCC` | `pal.on_surface` |
| `item_hover_bg` | `#F0F0F0` | `#333333` | `pal.primary_container` |
| `item_active_bg` | `#DEECF9` | `#373737` | `pal.primary_container` |
| `item_active_indicator` | `#0078D4` | `#60CDFF` | `pal.primary` |
| `search_bg` | `#F5F5F5` | `#252525` | `pal.surface_variant` |
| `scrollbar_thumb` | `#C0C0C0` | `#555555` | `pal.outline_variant` |
| `resize_hover` | `#0078D4` | `#60CDFF` | `pal.primary` |

### 9.2 字体使用

- Tab 栏文字：`font_manager::get_default_font(13)`，weight 500
- Section 标题：`font_manager::get_default_font(13)`，weight 600
- 导航项文字：`font_manager::get_default_font(13)`，weight 400
- 搜索栏文字：`font_manager::get_default_font(13)`，weight 400

---

## 10. 渲染流程设计

### 10.1 滚动条渲染

```
render_scrollbar(renderer, content_area):
  1. track_x = bounds_.get_right() - 4
  2. track_h = content_area.height
  3. thumb_h = max(20, track_h * content_area.height / content_height_)
  4. max_scroll = content_height_ - content_area.height
  5. thumb_y = content_area.y +
     (max_scroll > 0 ? (track_h - thumb_h) * scroll_offset_ / max_scroll : 0)

  6. Draw: track (4px wide, transparent bg)
  7. Draw: thumb (4px wide, scrollbar_thumb, rounded 2px)
```

---

## 11. 事件处理设计

### 11.1 sidebar 事件分发

```
sidebar::handle_event(e):
  ├── 拖拽状态检查（全局优先级最高）
  │   ├── is_dragging_left_ → handle_resize_left(e)
  │   ├── is_dragging_right_ → handle_resize_right(e)
  │   └── is_dragging_scrollbar_ → handle_scrollbar_drag(e)
  │
  ├── 鼠标按下
  │   ├── 左拖拽手柄区域 → 开始左拖拽
  │   ├── 右拖拽手柄区域 → 开始右拖拽
  │   ├── Tab 栏点击
  │   ├── Section header 点击 → toggle expanded
  │   ├── Item 点击 → select_item + callback
  │   └── 滚动条区域 → 开始滚动条拖拽
  │
  ├── 鼠标移动 → 更新 hover 状态 + 拖拽中更新宽度
  ├── 鼠标释放 → 结束所有拖拽状态
  ├── 鼠标滚轮 → 更新 scroll_offset_
  │
  ├── 键盘（has_focus_）
  │   ├── Up/Down → 在可见项间导航
  │   ├── Left → 折叠当前 section
  │   ├── Right → 展开当前 section
  │   ├── Enter → 确认选择
  │   ├── Escape → 取消焦点
  │   ├── Home → 跳到第一个
  │   └── End → 跳到最后一个
  │
  └── 文本输入（搜索栏聚焦） → 更新 search_text_
```

### 11.2 左边缘拖拽

```
handle_resize_left(e):
  mouse_button_down → is_dragging_left_ = true, 记录 start_x/width
  mouse_motion      → width_ = clamp(start_width + (start_x - mouse_x), min, max)
  mouse_button_up   → is_dragging_left_ = false
```

### 11.3 右边缘拖拽

```
handle_resize_right(e):
  mouse_button_down → is_dragging_right_ = true, 记录 start_x/width
  mouse_motion      → width_ = clamp(start_width + (mouse_x - start_x), min, max)
  mouse_button_up   → is_dragging_right_ = false
```

---

## 12. 与审查报告的整合

| 审查项 | 审查结论 | 与 sidebar/dock 的整合 |
|--------|---------|----------------------|
| **P3-7 字符度量抽象层** | 12 处硬编码字符宽度 | 全部使用 `text_metrics::text_width()` / `line_height()` |
| **P3-4 TAB 焦点导航** | 深度优先树遍历 | sidebar `is_focusable()=true`，scene 自动包含 |
| **P3-5 for_each_child** | 子控件遍历接口 | sidebar 重写 `children()` + `for_each_child()` |
| **P3-3 Mock 渲染器** | 无窗口单元测试 | sidebar 可用 mock_renderer 测试 |
| **P3-2 SDL 耦合解耦** | event_converter.h 接口 | event handler 遵循 event_converter 接口 |
| **P2-3 model/control_base 职责分裂** | 架构重构建议 | sidebar 状态完全放在 control_base 子类内 |
| **D1 事件分发顺序** | scene 正序遍历 | sidebar 内部正序遍历 items |
| **Panel 文档-代码不一致** | add_child/collapsible 未实现 | 阶段 1 专门解决 |
| **资源生命周期** | image 悬垂指针等 | dock 系统面板所有权明确：scene 拥有 model |

---

## 13. 文件变更清单

### 新增文件

| 文件路径 | 说明 | 阶段 |
|---------|------|------|
| `include/UI/Window/control/model/sidebar.h` | sidebar 侧边栏控件 | 阶段 2 |
| `include/UI/Window/control/model/tree_view.h` | tree_view 树形控件 | 阶段 3 |
| `include/UI/Window/dock/dock_manager.h` | dock 管理器头文件 | 阶段 4 |
| `include/UI/Window/dock/dock_manager.cpp` | dock 管理器实现 | 阶段 4 |
| `include/UI/Window/dock/dock_zone.h` | 停靠区域检测 | 阶段 4 |
| `include/UI/Window/dock/dock_preview.h` | 停靠预览渲染 | 阶段 4 |
| `include/UI/Window/dock/floating_panel.h` | 浮动面板 | 阶段 4 |

### 修改文件

| 文件路径 | 修改内容 | 阶段 |
|---------|---------|------|
| `include/UI/Window/core/ui_types.h` | 添加 `control_type::sidebar` 和 `control_type::tree_view` | 阶段 2, 3 |
| `include/UI/Window/scene.h` | 注册 sidebar + tree_view 到工厂，集成 dock_manager | 阶段 2, 3, 4 |
| `include/UI/Window/control/model/panel.h` | 添加 `add_child()` + `set_collapsible()` + `toggle_collapsed()` | 阶段 1 |
| `examples/test_window_ui.cpp` | 新增 sidebar + tree_view + dock 单元测试 | 全部 |
| `examples/test_theme_window.cpp` | 新增 sidebar + dock 可视化场景 | 全部 |
| `docs/ui/window_ui/05_api_builtin_controls.md` | 添加 sidebar + tree_view API 文档 | 阶段 2, 3 |
| `CONTEXT.md` | 记录 sidebar + dock 新增 | 全部 |

---

## 14. 测试计划

### 14.1 单元测试

**Panel 扩展**（8 项）：add_child / remove_child / clear / collapsible / collapsed render / header click toggle / event forwarding / collapsed no forward

**Sidebar 基础**（20 项）：create / add_section / add_item / select_item / single_select / callback / nested sections / section toggle / scroll / search filter / tab switch / resize left / resize right / width clamp / collapse icons / keyboard up/down/enter/escape / theme colors

**TreeView**（6 项）：create / add_root / add_child / select / expand_collapse / nested

### 14.2 可视化测试

场景 11-19：Sidebar 基础 / 多级嵌套 / Tab 切换 / 搜索 / 双边缘拖拽 / 折叠为图标 / Panel 折叠 / Dock 停靠 / Dock 浮动

---

## 15. 实现步骤路线图

### 阶段 1：Panel 基础能力（~2 天）

| 步骤 | 任务 | 复杂度 |
|------|------|--------|
| 1.1 | panel.h 添加 children_ + add_child() + remove_child() + clear_children() | 低 |
| 1.2 | panel.h 重写 children() 返回 children_ | 低 |
| 1.3 | panel.h 添加 collapsible_ + collapsed_ + set_collapsible() + toggle_collapsed() | 低 |
| 1.4 | 实现折叠渲染逻辑 | 中 |
| 1.5 | 实现子控件事件转发 | 中 |
| 1.6 | 编写 8 个单元测试 | 低 |
| 1.7 | 编译验证 | 低 |

### 阶段 2：Sidebar 控件（~4 天）

| 步骤 | 任务 | 复杂度 |
|------|------|--------|
| 2.1 | ui_types.h 添加 control_type::sidebar | 低 |
| 2.2 | sidebar.h 创建骨架（数据结构 + API 声明） | 中 |
| 2.3 | 实现 render_tab_bar() | 中 |
| 2.4 | 实现 render_search_bar() | 中 |
| 2.5 | 实现 render_section_header() + render_item() | 高 |
| 2.6 | 实现 render_sections()（含递归嵌套） | 高 |
| 2.7 | 实现 render_scrollbar() | 中 |
| 2.8 | 实现 render_resize_handles() + 双边缘拖拽 | 中 |
| 2.9 | 实现 render_collapsed_icons() | 中 |
| 2.10 | 实现鼠标交互（点击/悬停/拖拽） | 高 |
| 2.11 | 实现键盘导航 | 中 |
| 2.12 | 实现搜索过滤 | 中 |
| 2.13 | scene.h 注册 sidebar 到工厂 | 低 |
| 2.14 | 编写 20 个单元测试 | 中 |
| 2.15 | 编写可视化 demo 场景 | 中 |
| 2.16 | 编译验证 + 主题切换测试 | 低 |

### 阶段 3：TreeView 控件（~2 天）

| 步骤 | 任务 | 复杂度 |
|------|------|--------|
| 3.1 | ui_types.h 添加 control_type::tree_view | 低 |
| 3.2 | tree_view.h 创建完整实现 | 中 |
| 3.3 | 实现递归节点渲染 + 展开折叠 | 中 |
| 3.4 | 实现键盘导航 | 低 |
| 3.5 | scene.h 注册 tree_view | 低 |
| 3.6 | 编写 6 个单元测试 | 低 |
| 3.7 | 编译验证 | 低 |

### 阶段 4：Dock 停靠系统（~5 天）

| 步骤 | 任务 | 复杂度 |
|------|------|--------|
| 4.1 | dock_zone.h 实现停靠区域检测 | 中 |
| 4.2 | dock_preview.h 实现停靠预览渲染 | 中 |
| 4.3 | floating_panel.h 实现浮动面板 | 中 |
| 4.4 | dock_manager.h/cpp 实现面板注册/注销 | 中 |
| 4.5 | dock_manager.cpp 实现拖拽流程 | 高 |
| 4.6 | dock_manager.cpp 实现 dock/undock 操作 | 高 |
| 4.7 | dock_manager.cpp 实现布局计算（嵌套 split_panel） | 高 |
| 4.8 | dock_manager.cpp 实现 Tab 叠加 | 中 |
| 4.9 | dock_manager.cpp 实现布局保存/加载（JSON） | 中 |
| 4.10 | scene.h 集成 dock_manager | 中 |
| 4.11 | 编写 Dock 单元测试 | 中 |
| 4.12 | 编写 Dock 可视化 demo | 中 |
| 4.13 | 编译验证 + 端到端测试 | 低 |

---

## 附录 A：设计决策记录

### Q1: 为什么扩展 panel 而不是创建全新的 sidebar？

先扩展 panel 实现文档承诺功能，sidebar 基于扩展后的 panel 构建。panel 的文档已经承诺了 `add_child()` / `set_collapsible()` 等 API，其他文档引用和用户期望已经形成。panel 的子控件管理是通用能力，dock 停靠系统也需要。

### Q2: sidebar 内部为什么不直接使用 tree_view？

sidebar 自行实现递归嵌套渲染，tree_view 作为独立通用控件。sidebar 的 section/item 结构与 tree_view 的 node 结构语义不同，sidebar 有 tab 栏、搜索栏、双边缘拖拽等特殊需求。tree_view 应该保持通用性。

### Q3: Dock 系统是放在 scene 级还是控件级？

dock_manager 放在 scene 级。Dock 涉及多面板布局协调，属于场景级职责。scene 已经是控件的容器和事件分发器，dock_manager 是其自然扩展。

### Q4: 浮动面板如何实现？

浮动面板创建独立的 `window_context`。利用现有的多窗口基础设施（`window_manager` + `window_context`），浮动面板可以独立拖拽、调整大小。

### Q5: 为什么不引入动画系统？

阶段 4 不包含面板吸附/脱离动画。当前没有动画基础设施，动画系统是一个独立的基础设施 scope 较大。先实现功能正确性，再添加动画体验。
