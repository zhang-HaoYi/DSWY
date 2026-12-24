# list_view 开发手册

> 模块文件：`include/UI/Terminal/control/list_view.h`（全部实现内联在头文件中，无对应 `.cpp`）
> 职责：列表视图 `list_view`：单选与多选、高亮滚动、滚动条、自定义项渲染。
> 交叉链接：[../README.md](../README.md)、[tree_view_terminal.md](./tree_view_terminal.md)、[widget.md](./widget.md)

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

`list_view.h` 提供终端列表视图 `ui::terminal::list_view`，支持单选 / 多选、键盘高亮移动、滚动、滚动条与自定义项渲染。注释说明其视觉与交互同 Window UI 的 TreeView 保持一致（该对照未在本手册范围内核对）。

`list_view` 是独立类，不继承 `terminal_widget`，不参与控件树。渲染通过 `render(canvas&, const rect&)` 显式指定区域，事件通过 `handle_key()` 自行接入调用方的事件循环。

全部实现内联在头文件中，无对应 `.cpp` 文件。

## 2. 引入方式与依赖

```cpp
#include <UI/Terminal/control/list_view.h>
```

命名空间：`ui::terminal`。

| 依赖 | 用途 |
|---|---|
| `../terminal_ui.h` | `canvas`、`rect`、`terminal_color`、`colors` |
| `../text_utils.h` | `truncate_utf8` |
| `<vector>` `<string>` `<functional>` `<set>` `<algorithm>` | 标准库（`std::clamp`、`std::set`） |

构建归属：`mylib_UI`（INTERFACE 库），C++17。

## 3. 类型定义

### 3.1 `list_view_item`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `id` | `int` | `-1` | 业务编号，选择状态以它为键 |
| `text` | `std::string` | 空 | 显示文本 |
| `icon` | `std::string` | 空 | 可选图标文本，`show_icons` 开启时显示 |
| `enabled` | `bool` | `true` | 是否可选 |
| `selected` | `bool` | `false` | 选中标志 |

构造：`list_view_item()`；`list_view_item(id, text, icon = "")`（`enabled` 恒 true）；`list_view_item(id, text, enabled_val)`（不设 icon）。

### 3.2 `list_view_config`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `multi_select` | `bool` | `false` | 多选开关 |
| `show_icons` | `bool` | `false` | 图标显示开关 |
| `show_scrollbar` | `bool` | `true` | 滚动条开关 |
| `item_height` | `int` | `1` | 每项行高 |
| `fg` / `bg` | `terminal_color` | `opencode::fg` / `opencode::bg` | 普通项颜色 |
| `selected_fg` / `selected_bg` | `terminal_color` | `opencode::bg` / `opencode::accent` | 高亮（聚焦）项颜色 |
| `disabled_fg` | `terminal_color` | `opencode::dim` | 禁用项前景色 |
| `highlight_fg` | `terminal_color` | `opencode::accent` | 已选中（非聚焦）项前景色 |
| `hover_fg` / `hover_bg` | `terminal_color` | `opencode::bg` / `opencode::input_bg` | 悬浮项颜色（T10A） |
| `scrollbar_fg` | `terminal_color` | `opencode::dim` | 滚动条颜色 |

### 3.3 自定义渲染回调

```cpp
using item_renderer = std::function<void(canvas&, const rect&,
                                         const list_view_item&, bool)>;
```

参数依次为画布、项区域、项数据、是否高亮（聚焦）。设置后替代默认项渲染。

## 4. API 参考

### 4.1 构造与配置

```cpp
list_view();
explicit list_view(const list_view_config& config);
list_view(const list_view&) = delete;
list_view& operator=(const list_view&) = delete;
list_view(list_view&&) = default;
list_view& operator=(list_view&&) = default;
```

| 签名 | 说明 |
|---|---|
| `void set_config(const list_view_config&)` / `list_view_config& get_config()` | 整体配置读写（含 const 版本） |
| `void set_multi_select(bool)` / `bool is_multi_select() const` | 多选开关 |
| `void set_item_renderer(item_renderer)` | 自定义项渲染器 |

### 4.2 项管理

| 签名 | 说明 |
|---|---|
| `void add_item(const list_view_item&)` | 追加 |
| `void add_items(const std::vector<list_view_item>&)` | 批量追加 |
| `void insert_item(int index, const list_view_item&)` | 插入到 `[0, size]`，越界忽略 |
| `void remove_item(int index)` | 删除并回收选中状态、校正高亮 |
| `void clear_items()` | 清空，选中、高亮、滚动全部归零 |
| `size_t item_count() const` / `bool is_empty() const` | 计数 |
| `list_view_item* get_item(int index)`（含 const 版本） | 越界返回 `nullptr` |

### 4.3 选择

| 签名 | 说明 |
|---|---|
| `void select_item(int id)` | 按 id 选中（须 `enabled`）。单选模式先清空全部选中 |
| `void deselect_item(int id)` | 按 id 取消选中 |
| `void toggle_select(int id)` | 多选模式下翻转；单选模式等价 `select_item` |
| `void select_all()` | 选中全部可用项，仅多选模式生效 |
| `void deselect_all()` | 全部取消 |
| `int get_selected_id() const` | 返回 id 最小的选中项 id，无选中返回 `-1` |
| `std::vector<int> get_selected_ids() const` | 全部选中 id，按 id 升序 |
| `size_t selected_count() const` | 选中数量 |

### 4.4 高亮与滚动

| 签名 | 说明 |
|---|---|
| `void set_highlight(int index)` / `int get_highlight() const` | 聚焦项下标，越界忽略 |
| `void set_hovered(bool)` / `bool is_hovered() const` / `int hovered_index() const` | 悬浮态与当前悬浮行下标（T10A） |
| `int item_index_at(int mx, int my, const rect& area) const` | 屏幕字符格坐标转项下标（含滚动偏移与滚动条列），未命中返回 -1 |
| `void scroll_to(int offset)` | 钳到 `[0, max_scroll]` |
| `void scroll_up(int lines = 1)` / `void scroll_down(int lines = 1)` | 按行滚动 |
| `void scroll_page_up()` / `void scroll_page_down()` | 按可见行数翻页 |
| `int get_scroll_offset() const` | 当前滚动量 |

### 4.5 渲染与键盘

```cpp
void render(canvas& cvs, const rect& area);
bool handle_key(int key);   // 返回是否发生选中操作（Enter / 空格）或消费滚轮折键
bool handle_mouse(const terminal_mouse_event& mouse, const rect& area);
```

T10A 起 `handle_mouse` 统一处理：move 更新悬浮行、wheel 上下滚 3 行、左键按行选中并高亮（禁用项消费但不改选中）；`handle_key` 同时识别 `kMouseWheelUpKey` / `kMouseWheelDownKey` 并滚动 3 行。

键码常量（类内静态）：

| 常量 | 值 | 行为 |
|---|---|---|
| `KEY_UP` / `KEY_DOWN` | `0x0100` / `0x0101` | 高亮上下移 1 |
| `KEY_PAGE_UP` / `KEY_PAGE_DOWN` | `0x0107` / `0x0108` | 上下移一个视口 |
| `KEY_HOME` / `KEY_END` | `0x0105` / `0x0106` | 首项 / 末项 |
| `KEY_ENTER` / `' '` | `13` / 空格 | 翻转选中高亮项，返回 `true` |
| `KEY_LEFT` / `KEY_RIGHT` / `KEY_ESC` | `0x0102` 等 | 常量存在，`handle_key` 不处理 |

## 5. 行为详解

### 5.1 渲染

`render()` 先算 `visible_lines_ = area.height / item_height`（下限 1），把高亮项滚入可见窗口，然后从 `scroll_offset_` 起画 `min(visible_lines_, 剩余项数)` 个项。项区域高度为 `item_height`，宽度为 `area.width - 滚动条列数`。自定义渲染器存在时逐项调用，否则走默认渲染。内容项数超过可见行数且开启滚动条时，在 `area` 最右列画滚动条（滑块 `█`、轨道 `░`）。

> ⚠️ `items_` 为空时 `render()` 直接返回，不清除目标区域。区域内残留的旧内容不会被擦掉。空列表场景需要调用方自行清背景。

> ⚠️ `render()` 不做画布越界裁剪，目标区域超出画布时行为由 `canvas` 决定。

### 5.2 默认项渲染

每项先用 `config_.fg` / `config_.bg` 的空格填背景。颜色优先级：

1. 高亮且可用：`selected_fg` / `selected_bg`（反色整行填充）；
2. 禁用：`disabled_fg` / `bg`（禁用优先于高亮）；
3. 已选中（非高亮）：`highlight_fg` / `bg`；
4. 普通：`fg` / `bg`。

文本构成：高亮项前缀 `"▸ "`，其余 `"  "`；`show_icons` 且图标非空时前置 `icon + " "`；接 `item.text`。整体 `truncate_utf8` 截到 `项宽 - 2`，画在 `item_area.x + 1`（首行）。

> ⚠️ 高亮前缀 `"▸ "` 不看 `enabled`，禁用且高亮的项也带箭头，只是颜色走禁用色。

> ⚠️ 渲染区宽度小于 2 时截断宽度为负值，`truncate_utf8` 的实际表现取决于其参数类型，可能不截断并画出区域外。使用时保证渲染宽度大于 2。

> ⚠️ `item_height > 1` 时文本只画在项区域首行，其余行是背景色填充。默认渲染器没有多行排版。

### 5.3 选择语义

选中状态有两份：`list_view_item::selected` 标志与 `std::set<int> selected_ids_`。`select_item` / `deselect_item` / `toggle_select` / `select_all` / `deselect_all` 会同时维护两者。

> ⚠️ `get_item()` 返回可变指针，直接改 `item.selected` 不会同步 `selected_ids_`。此后 `get_selected_id()`、`get_selected_ids()`、`selected_count()` 基于集合查询，会与标志不一致。改选中请走选择接口。

> ⚠️ `get_selected_id()` 返回集合里最小的 id，不是最后选中的项。`std::set<int>` 按 id 升序，`get_selected_ids()` 同样是升序，不是选择顺序。

> ⚠️ `select_item(id)` 在单选模式下先清空全部选中，再找第一个匹配且可用的项。id 不存在或对应项禁用时，清空动作已经发生，原选中丢失。id 重复时只影响第一个匹配项。

`remove_item()` 会把该项 id 从集合移除并校正高亮（越界钳到末项）。

### 5.4 高亮与滚动

高亮是“聚焦项”，与选中独立。`move_highlight` 不循环、不跳过禁用项，到边界即停。`KEY_HOME` / `KEY_END` 直接到首末项，也不跳过禁用项。`ensure_visible()` 按 `visible_lines_` 滚动窗口，并把滚动量钳到 `[0, total - visible_lines_]`。

> ⚠️ 翻页步长 `visible_lines_` 是上次 `render()` 计算出的值。首次渲染前默认 10，此时按 PAGE_UP / PAGE_DOWN 的步长可能是 10 而不是真实视口行数。先 `render()` 一次再接事件即可。

### 5.5 键盘

`handle_key()` 在列表为空时返回 `false`。方向与翻页键移动高亮并返回 `false`；回车或空格对高亮项（须可用）执行 `toggle_select` 并返回 `true`，其余情况返回 `false`。返回值只表示“发生了选中操作”，不含导航。

## 6. 旧版兼容接口

无。

## 7. 完整示例

演示项管理、高亮移动、单选与多选。未运行验证，预期输出按源码推导。

```cpp
#include <UI/Terminal/control/list_view.h>
#include <iostream>

int main() {
    using namespace ui::terminal;

    list_view lv;
    lv.add_item({1, "Alpha"});
    lv.add_item({2, "Beta", false});   // 禁用
    lv.add_item({3, "Gamma"});

    std::cout << (lv.item_count() == 3) << "\n";          // 1

    lv.handle_key(list_view::KEY_DOWN);                   // 高亮移到 1（不禁用跳过）
    std::cout << (lv.get_highlight() == 1) << "\n";       // 1

    lv.handle_key(list_view::KEY_DOWN);                   // 高亮到 2
    bool picked = lv.handle_key(' ');                     // 选中 Gamma
    std::cout << (picked && lv.get_selected_id() == 3) << "\n"; // 1

    lv.set_multi_select(true);
    lv.select_item(1);                                    // 多选追加 Alpha
    std::cout << (lv.selected_count() == 2) << "\n";      // 1

    auto ids = lv.get_selected_ids();                     // 升序
    std::cout << (ids.size() == 2 && ids[0] == 1 && ids[1] == 3) << "\n"; // 1

    lv.deselect_all();
    std::cout << (lv.get_selected_id() == -1) << "\n";    // 1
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

**Q：高亮和选中是什么关系？**

高亮是键盘焦点（一个），选中是业务勾选（单选一个或多个多个）。回车 / 空格把高亮项的选中状态翻转。视觉上高亮走 `selected_*` 反色，选中走 `highlight_fg`。

**Q：`get_selected_id()` 取到的不是我最后点的那项？**

集合按 id 升序，返回最小 id。要按选择顺序处理请自行维护列表。

**Q：空列表渲染后区域里还有旧画面？**

`render()` 对空列表直接返回，不擦背景。调用前自行填背景或保留上次内容。

**Q：`item_height` 设成 2 有什么效果？**

可见行数按 `area.height / 2` 计算，每项占两行，但文本只画在首行，第二行是纯背景。适合配合自定义渲染器。

**Q：能接到鼠标点击吗？**

源码没有鼠标接口。调用方按 `scroll_offset_` 与项高自行换算行号到项下标，再调 `set_highlight` / `toggle_select`。

---

> 待确认清单：
> 1. `include/message/ansi.hpp`、`include/config/language.h` 不在授权读取范围，与本模块的交叉行为未核对。
> 2. 注释提及的“与 Window UI 的 TreeView 一致”未核对（Window 分支不在本次范围）。
> 3. `truncate_utf8` 对负宽度参数的具体表现依赖 `text_utils.h` 实现细节，本手册按源码调用如实描述。
> 4. 本手册示例未编译运行，输出按源码推导。