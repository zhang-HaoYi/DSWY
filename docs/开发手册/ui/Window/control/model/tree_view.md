# tree_view 手册

> 模块文件：`include/UI/Window/control/model/tree_view.h`（声明与实现同文件，全部内联）
> 职责：提供通用树形控件 tree_view，支持多级节点、展开折叠、单选多选、键盘导航、搜索过滤与滚动
> 交叉链接：[base.md §4](../base.md)、[theme.md §4](../../theme.md)、[text_metrics.md §4](../../core/text_metrics.md)

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

tree_view 渲染一棵扁平化的节点树，外观接近 VS Code 的文件资源管理器：缩进、展开箭头、可选图标文本、可选树形连接线、选中高亮与左侧指示条。数据模型是 tree_node 数组加 parent_id 父子关系，控件负责维护深度、可见列表与滚动。支持点击选中、点击箭头展开折叠、滚轮滚动、方向键导航与内置搜索栏。控件类型为 `control_type::tree_view`，默认尺寸 240x400，可获得焦点。实现全部在头文件内。

## 2 引入方式与依赖

```cpp
#include <UI/Window/control/model/tree_view.h>
```

依赖 `control/base.h`、`core/ui_renderer.h`、`core/ui_event.h`、`core/font_manager.h`、`core/text_metrics.h`、`theme.h`。文字宽度用 text_metrics 估算，配色经 theme_manager。经 `mylib_ui_core` 目标使用。

## 3 类型定义

`ui::control::tree_node`，树节点：

| 字段 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| text | std::string | 空 | 显示文本 |
| icon | std::string | 空 | 图标文本（如 "[F]"），show_icons 为 true 时绘制 |
| id | int | -1 | 唯一标识 |
| parent_id | int | -1 | 父节点 ID，-1 表示根 |
| enabled | bool | true | 预留，交互未检查 |
| expanded | bool | false | 展开状态 |
| selected | bool | false | 选中状态 |
| user_data | void* | nullptr | 用户数据 |
| depth | int | 0 | 运行时维护的层级深度 |
| sort_order | int | 0 | 同级排序序号 |

控件内部的 visible_item（私有）是渲染用的可见行快照：node_id、depth、has_children、expanded、selected、hovered、text、icon。私有结构 tree_style 保存 14 种配色，apply_theme 从 theme_manager 填透明字段。

## 4 API 参考

### class ui::control::tree_view

节点管理：

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 添加节点 | `void add_node(const tree_node& node)` | 追加并重建层级 |
| 批量添加 | `void add_nodes(const std::vector<tree_node>& nodes)` | 一次性追加后重建 |
| 移除节点 | `void remove_node(int node_id)` | 递归移除子节点 |
| 清空 | `void clear_nodes()` | 见 ⚠️ |
| 查找 | `tree_node* find_node(int node_id)` 及 const 版本 | 线性查找 |
| 节点数 | `size_t node_count() const` |  |
| 全部节点 | `const std::vector<tree_node>& get_nodes() const` | 可直接改字段 |

展开折叠：

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 展开 | `void expand_node(int node_id)` | 仅对有子节点的生效 |
| 折叠 | `void collapse_node(int node_id)` |  |
| 切换 | `void toggle_node(int node_id)` |  |
| 全部展开/折叠 | `void expand_all()` / `void collapse_all()` |  |

选择与回调：

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 选中 | `void select_node(int node_id)` | 单选语义，清掉其他选中 |
| 切换选中 | `void toggle_select(int node_id)` | 多选模式下切换该节点 |
| 选中查询 | `int get_selected_id() const` / `const std::set<int>& get_selected_ids() const` |  |
| 多选开关 | `void set_multi_select(bool)` / `bool is_multi_select() const` | 默认 false |
| 节点回调 | `set_on_node_select(std::function<void(int)>)` / `set_on_node_toggle(std::function<void(int, bool)>)` / `set_on_node_dblclick(std::function<void(int)>)` | 见 ⚠️ |

搜索与外观：

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 搜索栏开关 | `void set_show_search(bool)` / `bool get_show_search() const` | 默认关闭 |
| 占位文本 | `void set_search_placeholder(const std::string&)` | 默认"搜索..." |
| 搜索回调 | `void set_on_search_changed(std::function<void(const std::string&)>)` |  |
| 行高 | `set_item_height(int)` / `get_item_height() const` | 默认 26 |
| 缩进 | `set_indent_size(int)` / `get_indent_size() const` | 默认 20 |
| 图标 | `set_show_icons(bool)` / `get_show_icons() const` | 默认开启 |
| 连接线 | `set_show_lines(bool)` / `get_show_lines() const` | 默认关闭 |
| 焦点 | `is_focusable()` / `set_focused(bool)` / `is_focused()` override |  |

渲染与事件：`void render(ui_renderer*) override`、`bool handle_event(ui_event&) override`。

## 5 行为详解

数据到画面有两级重建。rebuild_hierarchy 遍历节点沿 parent_id 链算 depth。rebuild_visible_list 从 parent_id 为 -1 的根开始，按 sort_order 排序，递归展开：节点展开时把子节点按 sort_order 加入。搜索过滤开启时，节点自身不匹配但有直接子节点匹配也会保留。

render 先画背景与边框，搜索栏开关打开时画搜索框（"[S]" 图标加输入文本或占位符），内容区 push_scissor 后按 visible_list_ 逐行绘制，滚动出界的行跳过。行内从左到右是缩进、展开箭头（▼/▸，仅在有子节点时）、图标文本、树形连接线（show_lines 且深度大于 0 时画竖线加横线）、节点文本。选中行画 item_active_bg 与 3 像素宽的左侧指示条，hover 行画 item_hover_bg。内容高于可视区时在右缘画 4 像素滚动条。

点击处理：内容区命中某行时，如果点在展开箭头热区（缩进处 16 像素宽）就 toggle_node 并触发 on_node_toggle，否则 toggle_select 并触发 on_node_select。点在控件内时自动取得焦点，且当前无选中会先选中第一个可见节点。滚轮每次滚动 3 行。

键盘导航在有焦点时生效：上下键在可见列表中移动选中（无选中时上键选最后一个、下键选第一个），左键折叠或跳到父节点，右键展开或跳到第一个子节点，Home/End 到首尾，Enter 重发选中回调，Space 切换展开，Escape 放弃焦点。

搜索过滤通过 text_input 事件累积 search_text_ 并重建可见列表，匹配是大小写不敏感的子串匹配，每次输入触发 on_search_changed。

> ⚠️ set_on_node_dblclick 注册的回调没有任何调用点，handle_event 不做双击检测。双击能力是预留位。

> ⚠️ clear_nodes 只清节点、选中集合、hover 与滚动偏移，不清 visible_list_ 与 selected_id_。清空后画面可能残留旧行，要再触发一次 rebuild（例如 add_nodes({}) 之外的重建路径：调用 collapse_all 或 expand_all）。

> ⚠️ 滚动条拖拽缺开始逻辑。handle_event 只在抬起时复位 is_dragging_scrollbar_，没有任何路径把它置 true，拖动滚动条不生效，只能用滚轮或键盘。

> ⚠️ 搜索文本只能追加。text_input 往 search_text_ 后接字符，键盘事件被导航逻辑接管，没有退格删除或清空搜索的接口。

> ⚠️ 搜索过滤只检查直接子节点是否匹配。孙辈节点匹配而子辈不匹配时，祖先链会被过滤掉，匹配的深层节点不会显示。

> ⚠️ select_node 是单选语义，即使 multi_select_ 为 true 也会清空 selected_ids_。多选要走 toggle_select。

> ⚠️ tree_style 是私有嵌套结构，没有公开的样式接口。换配色只能改源码或依赖 apply_theme 的主题默认值。

## 6 旧版兼容接口

set_on_node_dblclick 是预留的兼容入口，见上文 ⚠️。tree_node::enabled 与 user_data 是给旧调用方保留的数据位，控件逻辑不读取。

## 7 完整示例

```cpp
#include <UI/Window/control/model/tree_view.h>

ui::control::tree_view tree;
tree.set_position(0, 0);
tree.set_size(280, 480);
tree.set_show_search(true);
tree.set_show_lines(true);

ui::control::tree_node root;
root.id = 1; root.parent_id = -1; root.text = "src"; root.icon = "[F]";
tree.add_node(root);

ui::control::tree_node child;
child.id = 2; child.parent_id = 1; child.text = "main.cpp"; child.icon = "[f]";
tree.add_node(child);

tree.expand_all();
tree.set_on_node_select([](int id) { /* 选中 id */ });
tree.set_on_node_toggle([](int id, bool open) { /* 展开或折叠 */ });

tree.render(renderer);
tree.handle_event(e);   // 点击、滚轮、键盘导航
```

示例未编译运行。

## 8 常见问题

**节点顺序怎么控制？**
同级按 sort_order 从小到大排列，根与子节点分别排序。id 不参与排序。

**多选怎么用？**
set_multi_select(true) 后用 toggle_select 或点击节点累积选中，get_selected_ids 返回集合。

**搜索框里怎么删字符？**
当前做不到，见 ⚠️。实际使用建议外部自绘搜索框，用 rebuild 路径或 set_show_search(false) 规避。

**enabled 为 false 的节点还能点吗？**
能。handle_item_click 不检查 enabled，该字段只是数据位。
