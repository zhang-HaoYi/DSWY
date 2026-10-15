# tree_view_terminal 开发手册

> 模块文件：`include/UI/Terminal/control/tree_view_terminal.h`（全部实现内联在头文件中，无对应 `.cpp`）
> 职责：树形视图 `tree_view_terminal`：层级导航、展开折叠、单选与多选、缩进连接线。
> 交叉链接：[../README.md](../README.md)、[list_view.md](./list_view.md)、[widget.md](./widget.md)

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

`tree_view_terminal.h` 提供终端树形视图 `ui::terminal::tree_view_terminal`，支持多级节点、展开与折叠、单选 / 多选、键盘层级导航（左收右展、上下穿行）、缩进与连接线绘制。注释说明其设计与 Window UI 的 TreeView 保持一致（该对照未在本手册范围内核对）。

`tree_view_terminal` 是独立类，不继承 `terminal_widget`，不参与控件树。渲染通过 `render(canvas&, const rect&)` 显式指定区域，键盘通过 `handle_key()` 接入调用方事件循环，另有 `navigate_*` 系列可直接调用。

全部实现内联在头文件中，无对应 `.cpp` 文件。

## 2. 引入方式与依赖

```cpp
#include <UI/Terminal/control/tree_view_terminal.h>
```

命名空间：`ui::terminal`。

| 依赖 | 用途 |
|---|---|
| `../terminal_ui.h` | `canvas`、`rect`、`terminal_color`、`colors` |
| `../text_utils.h` | `truncate_utf8`、`string_width` |
| `<vector>` `<string>` `<functional>` `<set>` `<algorithm>` `<stack>` | 标准库 |

构建归属：`mylib_UI`（INTERFACE 库），C++17（`std::clamp`）。源码使用 `INT_MAX`，依赖传递包含提供的宏定义。

## 3. 类型定义

### 3.1 `tree_view_node`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `id` | `int` | `-1` | 节点 id，查找与父子引用的键 |
| `parent_id` | `int` | `-1` | 父节点 id，`-1` 为根 |
| `text` | `std::string` | 空 | 显示文本 |
| `icon` | `std::string` | 空 | 图标文本 |
| `enabled` | `bool` | `true` | 是否可选中 |
| `expanded` | `bool` | `false` | 展开状态 |
| `selected` | `bool` | `false` | 选中标志 |
| `user_data` | `void*` | `nullptr` | 用户数据透传 |
| `depth` | `int` | `0` | 运行时深度，`rebuild_hierarchy()` 维护 |
| `sort_order` | `int` | `0` | 同级排序键，升序 |

### 3.2 `tree_view_config`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `multi_select` | `bool` | `false` | 多选开关 |
| `show_icons` | `bool` | `true` | 图标开关 |
| `show_lines` | `bool` | `true` | 连接线开关 |
| `indent_size` | `int` | `2` | 每级缩进字符数 |
| `fg` / `bg` | `terminal_color` | `opencode::fg` / `opencode::bg` | 普通行颜色 |
| `selected_fg` / `selected_bg` | `terminal_color` | `opencode::bg` / `opencode::accent` | 高亮行颜色 |
| `line_color` | `terminal_color` | `opencode::dim` | 连接线颜色 |
| `arrow_color` | `terminal_color` | `opencode::dim` | 箭头颜色 |
| `icon_color` | `terminal_color` | `opencode::dim` | 图标颜色 |

### 3.3 `tree_view_terminal::visible_item`（公开）

渲染用的扁平行信息：`node_id`、`depth`、`has_children`、`expanded`、`selected`、`is_last_child`、`text`、`icon`。由内部可见列表重建生成。

## 4. API 参考

### 4.1 构造与配置

```cpp
tree_view_terminal();
explicit tree_view_terminal(const tree_view_config& config);
// 不可拷贝，可移动（= default）
```

| 签名 | 说明 |
|---|---|
| `void set_config(const tree_view_config&)` / `tree_view_config& get_config()` | 整体配置读写（含 const 版本） |
| `void set_multi_select(bool)` / `bool is_multi_select() const` | 多选开关 |
| `void set_on_select(std::function<void(int)>)` | 选中回调，参数为节点 id |
| `void set_on_toggle(std::function<void(int, bool)>)` | 展开状态回调，参数为节点 id 与展开与否 |

### 4.2 节点管理

| 签名 | 说明 |
|---|---|
| `void add_node(const tree_view_node&)` | 追加并重建层级 |
| `void add_nodes(const std::vector<tree_view_node>&)` | 批量追加，末尾一次重建 |
| `void remove_node(int node_id)` | 递归删除该节点及其整棵子树 |
| `void clear_nodes()` | 清空全部状态 |
| `size_t node_count() const` | 节点总数 |
| `tree_view_node* find_node(int node_id)`（含 const 版本） | 按 id 查找，找不到返回 `nullptr` |

### 4.3 展开与折叠

| 签名 | 说明 |
|---|---|
| `void expand_node(int node_id)` | 展开（须有子节点） |
| `void collapse_node(int node_id)` | 折叠 |
| `void toggle_node(int node_id)` | 翻转（须有子节点） |
| `void expand_all()` / `void collapse_all()` | 全部展开（仅有子节点者）/ 全部折叠 |
| `bool is_expanded(int node_id) const` | 展开状态，节点不存在返回 `false` |

### 4.4 选择与高亮

| 签名 | 说明 |
|---|---|
| `void select_node(int node_id)` | 按 id 选中（须存在且 `enabled`）；单选模式先清空。高亮始终移动到该 id |
| `void deselect_node(int node_id)` | 取消选中 |
| `void toggle_select(int node_id)` | 多选翻转；单选等价 `select_node` |
| `int get_selected_id() const` | 返回高亮节点 id（语义见 5.3） |
| `std::vector<int> get_selected_ids() const` | 全部选中 id，按 id 升序 |
| `void set_highlight(int node_id)` / `int get_highlight() const` | 高亮（焦点）节点，须存在 |

### 4.5 导航与键盘

| 签名 | 说明 |
|---|---|
| `void navigate_up()` / `void navigate_down()` | 在可见列表中上下移动高亮，到边即停 |
| `void navigate_left()` | 展开且有子节点则折叠（触发 `on_toggle_`）；否则跳到父节点 |
| `void navigate_right()` | 有子节点且未展开则展开（触发 `on_toggle_`）；已展开则跳到第一个子节点 |
| `void navigate_home()` / `void navigate_end()` | 可见列表首 / 末项 |
| `bool handle_key(int key)` | 返回是否发生选中操作 |

`handle_key` 键位：

| 键 | 行为 | 返回 |
|---|---|---|
| `KEY_UP` / `KEY_DOWN`（`0x0100` / `0x0101`） | 上下移动 | `false` |
| `KEY_LEFT` / `KEY_RIGHT`（`0x0102` / `0x0103`） | 折叠或跳父 / 展开或跳子 | `false` |
| `KEY_HOME` / `KEY_END`（`0x0105` / `0x0106`） | 首 / 末 | `false` |
| `KEY_ENTER`（`'\r'`） | 有子节点则翻转展开（触发 `on_toggle_`）；叶子则选中并触发 `on_select_` | 叶子时 `true` |
| `' '`（空格） | `toggle_select` 并触发 `on_select_` | `true` |
| `KEY_PAGE_UP` / `KEY_PAGE_DOWN`（`0x0107` / `0x0108`） | 常量存在，`handle_key` 无对应分支 | `false` |

### 4.6 渲染

```cpp
void render(canvas& cvs, const rect& area);
```

从 `scroll_offset_` 起逐行画 `min(area.height, 剩余可见项)` 个节点，每项一行。

## 5. 行为详解

### 5.1 层级与排序

`rebuild_hierarchy()` 沿 `parent_id` 链逐级上溯计算 `depth`，并尝试回填 `sort_order`。可见列表重建时按 `sort_order` 升序排列根节点与各组兄弟节点，展开的节点递归下探其子节点。

> ⚠️ 兄弟顺序完全由 `sort_order` 决定。默认值都是 0，此时 `std::sort` 的比较器对任意两项返回等价，而 `std::sort` 不是稳定排序，兄弟顺序不保证与添加顺序一致。需要确定顺序时请显式给 `sort_order` 赋值。

> ⚠️ 源码里“标记最后一个子节点”的回填逻辑要求 `sort_order == 0` 且兄弟最大 `sort_order < 0` 才把 `sort_order` 设为 `id`。节点自身参与最大值统计后该条件实际不会成立，这段回填是无效代码，`sort_order` 保持用户赋值。

> ⚠️ `parent_id` 链成环（例如 A 的父是 B、B 的父是 A）会让深度计算的上溯循环无法终止。构造数据时保证父子关系是树。

### 5.2 可见列表

内部维护 `visible_list_`（扁平化的可见行）。节点增删、展开状态变化会置脏，在导航、渲染、`ensure_visible_by_id()` 等入口惰性重建。折叠节点的后代不出现在可见列表里，但仍在 `nodes_` 中，`find_node()` 仍可查到。

### 5.3 选择与高亮语义

选中状态有两份：节点的 `selected` 标志与 `std::set<int> selected_ids_`，选择接口同时维护两者。高亮（`highlight_node_id_`）是独立的焦点概念。

> ⚠️ `get_selected_id()` 返回的是高亮节点 id，不是选中集合的查询结果。这与 `list_view` 的同名接口语义不同。拿“勾选集合”请用 `get_selected_ids()`。

> ⚠️ `select_node(id)` 单选模式先清空全部选中，之后只有“节点存在且 `enabled`”才真正选中。目标 id 不存在或禁用时，原选中仍被清空，且高亮会移动到该 id。`handle_key(' ')` 对禁用节点同样触发 `on_select_` 回调（此时节点并未被选中）。

`remove_node()` 递归删除子树，被删节点从选中集合移除；高亮若指向被删节点则重置为 `-1`。

### 5.4 渲染

每行的绘制顺序：高亮行先整行填充（高亮且节点启用时用 `selected_*` 配色），再画缩进、连接线、展开箭头、图标、文本。

- 缩进：`深度 × indent_size` 列。
- 连接线：`show_lines` 且深度大于 0 时，对每个祖先层级在 `area.x + 层级×indent_size + indent_size/2` 列画竖线 `│`。
- 箭头：有子节点画 `▼`（展开）或 `▶`（折叠），随后光标列进 2；无子节点也跳 2 列留空。
- 图标：`show_icons` 且图标非空时画图标，随后按 `string_width(icon) + 1` 进列。
- 文本：右侧留 1 列余量，`truncate_utf8` 截断后绘制。

> ⚠️ `visible_item::is_last_child` 有维护但渲染不消费。连接线全部画成通长竖线，没有 `└` 转角，“最后一个子节点”的视觉区分不存在。

> ⚠️ 箭头字符显示宽度通常为 1 列，但代码固定进 2 列，箭头后会有 1 列空隙。图标宽度按 `string_width` 计算，多字节图标文本安全；文本截断同理。

> ⚠️ 渲染区宽度小于缩进加箭头宽度时，文本截断宽度可能为负值，`truncate_utf8` 的实际表现取决于其参数类型。给足区域宽度。

> ⚠️ 空区域或无可见项时 `render()` 直接返回，不清背景，也不画滚动条（本控件没有滚动条渲染）。

### 5.5 滚动

`ensure_visible()` 保证高亮行落在 `[scroll_offset_, scroll_offset_ + visible_lines_)` 内，`visible_lines_` 取 `area.height`。`get_max_scroll()` 为 `可见项数 - visible_lines_`（下限 0）。

> ⚠️ 翻页键无实现，`KEY_PAGE_UP` / `KEY_PAGE_DOWN` 在 `handle_key` 里落到默认分支返回 `false`。翻页需自行按 `navigate_up/down` 循环或调用滚动逻辑。

> ⚠️ `visible_lines_` 首次 `render()` 前默认 10，此时 `ensure_visible` 的窗口按 10 行算。

## 6. 旧版兼容接口

无。

## 7. 完整示例

演示树构建、展开、导航、选中与子树删除。未运行验证，预期输出按源码推导。

```cpp
#include <UI/Terminal/control/tree_view_terminal.h>
#include <iostream>

int main() {
    using namespace ui::terminal;

    tree_view_terminal tv;
    int sel_calls = 0;
    tv.set_on_select([&](int) { ++sel_calls; });

    tv.add_node({1, -1, "root"});
    tv.add_node({2, 1, "child"});      // parent_id = 1
    tv.expand_node(1);

    tv.navigate_home();
    std::cout << (tv.get_highlight() == 1) << "\n";   // 1

    tv.navigate_down();
    std::cout << (tv.get_highlight() == 2) << "\n";   // 1

    bool picked = tv.handle_key(' ');                 // 选中 child
    std::cout << (picked && tv.get_selected_id() == 2) << "\n"; // 1

    tv.handle_key(tree_view_terminal::KEY_ENTER);     // 叶子再选中一次
    std::cout << (sel_calls == 2) << "\n";            // 1

    tv.collapse_all();
    std::cout << (tv.is_expanded(1) == false) << "\n"; // 1

    tv.remove_node(1);                                // 连带删除子节点 2
    std::cout << (tv.node_count() == 0) << "\n";      // 1
    return 0;
}
```

预期输出（未运行验证）：

```
1
1
1
1
1
1
```

## 8. 常见问题

**Q：`get_selected_id()` 拿到的值不对？**

它返回高亮节点 id。勾选集合用 `get_selected_ids()`。两个接口语义不同，读 5.3 节。

**Q：连接线为什么全是竖线？**

`is_last_child` 未参与渲染。当前画法是每个祖先层级一根通长竖线，没有末子转角。

**Q：兄弟顺序不稳定？**

`sort_order` 默认全 0，排序等价且 `std::sort` 非稳定。显式设置 `sort_order` 保证确定顺序。

**Q：`on_toggle_` 有时不触发？**

展开 / 折叠回调只在键盘路径（左右键、回车）触发。直接调用 `expand_node`、`collapse_node`、`toggle_node`、`expand_all`、`collapse_all` 不触发回调。自行调用这些接口后如需通知，请手动调用回调。

**Q：删除节点会删掉什么？**

`remove_node(id)` 删除该节点及其所有后代（沿 `parent_id` 递归）。只想删一个节点时先把它子节点的 `parent_id` 改挂到别处。

**Q：能处理鼠标吗？**

源码没有鼠标接口。可见行号到节点 id 的换算可参考 `visible_list_` 的顺序（从 `scroll_offset_` 起每行一项），自行映射后调 `set_highlight` / `toggle_select`。

---

> 待确认清单：
> 1. `include/message/ansi.hpp`、`include/config/language.h` 不在授权读取范围，与本模块的交叉行为未核对。
> 2. 注释提及的“与 Window UI TreeView 一致”未核对（Window 分支不在本次范围）。
> 3. 本手册示例未编译运行，输出按源码推导。
