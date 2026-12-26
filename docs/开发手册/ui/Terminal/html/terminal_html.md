# terminal_html 开发手册

> 模块文件：`include/UI/Terminal/html/terminal_html.h`（全部实现内联在头文件中，无对应 `.cpp`）
> 职责：HTML 控件文本到终端控件树的装配：`terminal_document`、标签映射、递归装配与焦点管理（另需 `mylib_parser`）。
> 交叉链接：[../README.md](../README.md)、[../control/widget.md](../control/widget.md)、[../control/widgets.md](../control/widgets.md)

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

`terminal_html.h` 把 `ui::widget` 统一控件树（通常由 HTML 控件文本经解析得到）翻译成终端控件树：根标签 `<window>` / `<terminal>` / `<panel>` / `<container>` 映射为 `terminal_panel`，叶子标签映射为对应终端控件（label、button、checkbox、progress-bar、slider、dropdown、text-input、list-view、tree-view、status-bar、text-display）。产出的 `terminal_document` 持有根控件，统一负责渲染、按键路由与焦点管理。

HTML 到 DOM 到统一控件树的解析不在本文件内，使用时需链接 `mylib_parser`。本模块只消费解析产物 `widget_tree` / `widget_node`。

全部实现内联在头文件中，无对应 `.cpp` 文件。命名空间为 `ui::terminal::html`，其中 `using namespace ui::widget;` 会把 Widget 模块的名称一并引入该命名空间。

## 2. 引入方式与依赖

```cpp
#include <UI/Terminal/html/terminal_html.h>
```

| 依赖 | 用途 |
|---|---|
| `<UI/Widget/widget_tree.h>` | `widget_tree`、`widget_node`、`parse_html` |
| `<UI/Widget/widget_factory.h>` | `widget_result`、`widget_error`、`ui_target` |
| `../control/widget.h` | `terminal_widget`、`terminal_widget_ptr`、`key` |
| `../control/widgets.h` | `terminal_label`、`terminal_button` 等具体控件 |
| `<string>` `<string_view>` `<vector>` `<memory>` `<functional>` `<filesystem>` `<fstream>` `<sstream>` | 标准库 |

构建归属：`mylib_UI`（INTERFACE 库），另需链接 `mylib_parser`（源码注释声明）。C++17（`std::filesystem`）。

> ⚠️ `widget_tree.h` / `widget_factory.h` 属 Widget 模块，不在本次手册范围内展开。`widget_result`、`widget_node::attr*`、`parse_html`、`ui_target` 的细节以 Widget 模块源码为准，列入待确认清单。

## 3. 类型定义

### 3.1 `terminal_document`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `root` | `terminal_widget_ptr` | 空 | 根控件，通常为 `terminal_panel` |
| `width` | `int` | `80` | 画布宽度（构建时会被实际值覆盖） |
| `height` | `int` | `24` | 画布高度（构建时会被实际值覆盖） |

### 3.2 错误与结果

构建函数统一返回 `widget_result<T>`，失败时携带 `widget_error`（已见用值：`parse_failed`、`invalid_hierarchy`）与消息文本。该模板来自 Widget 模块。

## 4. API 参考

### 4.1 `terminal_document`

| 签名 | 说明 |
|---|---|
| `void update(int delta_ms)` | 转发根控件 `update` |
| `void render(canvas& cvs)` | 根可见时转发根控件 `render`，最后叠加悬浮气泡 |
| `bool handle_key(int key_code)` | Tab 换焦点、Esc 清焦点（均返回 `true`），其余转给焦点控件 |
| `void handle_mouse(const terminal_mouse_event&)` | T6：驱动 tooltip_manager 悬浮目标查找与控件悬浮态 |
| `void set_window_bounds(int w, int h)` | T6：设置气泡避让的窗口边界 |
| `void next_focus(bool backward)` | 焦点移到下一个 / 上一个可聚焦控件，循环绕回 |
| `void focus_first()` | 聚焦第一个可聚焦控件 |
| `void clear_focus()` | 清除全部焦点 |
| `terminal_widget* focused_widget() const` | 当前焦点控件，无则 `nullptr` |
| `terminal_widget* find_by_name(const std::string&) const` | 按名称查找 |
| `template<typename T> T* find_as(const std::string&) const` | 按名称查找并 `dynamic_cast` 到 `T` |

### 4.2 构建入口

```cpp
inline widget_result<terminal_document> build_document(
    const widget_tree& tree, ui_target override_target = ui_target::auto_);

inline widget_result<terminal_document> load_terminal(
    std::string_view html_content, ui_target override_target = ui_target::auto_);

inline widget_result<terminal_document> load_terminal_file(
    const std::filesystem::path& path, ui_target override_target = ui_target::auto_);
```

- `build_document`：从统一控件树构建文档。
- `load_terminal`：HTML 文本经 `parse_html` 后构建。
- `load_terminal_file`：读文件（二进制方式，整文件读入）后走 `load_terminal`，文件打不开返回 `parse_failed`。

> ⚠️ `override_target` 参数在当前实现中被显式丢弃（`(void)override_target`），注释声称的“显式指定终端目标”没有实际效果。无论传什么，构建的都是终端 UI。

### 4.3 低层接口

```cpp
inline widget_result<terminal_widget_ptr> build_widget(const widget_node& node);
inline widget_result<void> attach_children(terminal_widget* parent, const widget_node& node);
inline terminal_color detail::color_from_rgba(uint32_t rgba);
inline void detail::apply_common(terminal_widget* w, const widget_node& node);
inline std::vector<std::string> detail::parse_items(const widget_node& node);
```

- `build_widget`：单个节点转控件（不含子装配）。
- `attach_children`：递归把子节点装配进容器。
- `detail` 辅助为实现细节，公开可见但不保证稳定。

## 5. 行为详解

### 5.1 标签到控件的映射

| 标签 | 控件 | 专属属性 |
|---|---|---|
| `label` | `terminal_label` | `text`、`text-color`、`bg-color`；节点内联文本作兜底 |
| `text-display` | `terminal_label`（`set_multiline(true)`） | 同上 |
| `button` | `terminal_button` | `text`、`text-color`、`bg-color`；内联文本兜底 |
| `checkbox` | `terminal_checkbox` | `text`、`checked` |
| `progress-bar` | `terminal_progress_bar` | `value`（百分数，内部除以 100）或 `progress`（0～1） |
| `slider` | `terminal_slider` | `min`（默认 0）、`max`（默认 100）、`step`（默认 1）、`value` |
| `dropdown` | `terminal_dropdown` | `items` 或 `<item>`/`<option>` 子元素、`selected`（下标）、`text`（无选中时的兜底显示） |
| `text-input` | `terminal_text_input` | `value`、`placeholder`、`password`、`text`（`value` 为空时兜底） |
| `list-view` | `terminal_list_view` | `items` 或 `<item>` 子元素，id 自动编为 1、2、3… |
| `tree-view` | `terminal_tree_view` | 嵌套 `<item>` / `<node>` 子元素展平为节点表，id 自动编号 |
| `tooltip` | `terminal::Tooltip` | `text`、`tooltip-delay`、`window-width`、`window-height`；通用省略号与气泡属性由 apply_common 统一应用 |
| `status-bar` | `terminal_status_bar` | `text`、内联文本兜底 |
| `panel` / `container` / `window` / `terminal` / `split-panel` | `terminal_panel` | `title` 或 `text`、`layout`（`vertical` / `horizontal`）、`border`、`border-style`（`single` / `double` / `rounded` / `thick` / `ascii`，`double` 映射 `border_style::double_line`） |

通用属性（`detail::apply_common`）：`id` 映射为控件名，`x` / `y` / `width` / `height` 映射 bounds，`visible` / `enabled` 映射开关。

> ⚠️ `progress-bar` 的 `value` 与 `progress` 单位不同：`value="50"` 是 50%（内部除以 100），`progress="0.5"` 是 0～1。写错单位会得到离谱的进度。

> ⚠️ `split-panel` 标签映射的是 `terminal_panel`，不是 `control/split_panel.h` 里的分割条控件。要真正的分割面板需手动组装。

> ⚠️ `list-view` / `tree-view` 的节点 id 是构建时自动编号，HTML 里无法指定业务 id。`tree-view` 的 `expanded`、`icon`、`enabled`、`sort_order` 属性没有映射路径，节点取默认值（折叠、无图标、可用、排序键 0）。

### 5.2 通用属性细节

- `id` 只写入控件名（`set_name`），不参与查找索引，`find_by_name` 是线性查找。
- bounds 只在 `x`、`y`、`width`、`height` 至少一个非零时调用 `set_bounds`。四个属性全缺省（或为 0）时控件保持空 bounds，渲染会跳过。
- 颜色属性解析为 `0xRRGGBBAA`，`detail::color_from_rgba` 右移 8 位丢掉 alpha 字节后按 `0xRRGGBB` 使用。透明度无效。

> ⚠️ `set_bounds(x, y, 0, 0)` 这类“定位但不定尺寸”的写法在 x、y 非零时会真实生效，得到零尺寸区域，渲染为空。尺寸要么都给，要么都缺。

### 5.3 列表项解析

`detail::parse_items` 先取 `items="a,b,c"` 按逗号切分（空段丢弃，不裁剪空格），再追加 `<item>` / `<option>` 子元素：取 `text` 属性，缺省用元素内联文本，再缺省用 `value` 属性。

> ⚠️ 逗号分隔不支持转义与引号，值内含逗号会被切断；`"a, b"` 会得到 `" b"`（前导空格保留）。

### 5.4 树形装配

`build_widget` 只处理单节点，`attach_children` 逐个构建子节点并 `add_child` 到父容器；子节点若是容器标签则递归装配其子树。

> ⚠️ 任何一个子节点标签未知时构建立即失败（`parse_failed`，消息 `终端 UI 未知标签: <tag>`），整个文档不会产出。混入未支持标签前先确认上表。

### 5.5 文档构建流程

`build_document` 的步骤：

1. 校验根节点存在，否则 `invalid_hierarchy`。
2. 复制根节点并删除 `target` 属性（路由属性不参与控件构建）。
3. 根节点带 `theme="xxx"` 时调用 `terminal_theme_manager::set_theme_by_name(*theme)`。
4. 构建根控件并递归装配子树。
5. 文档尺寸：根节点 `width` / `height` 属性优先，缺省取终端实际尺寸。
6. 根是 `terminal_panel` 且 bounds 为空时，铺满 `(0, 0, doc.width, doc.height)`。

> ⚠️ 第 3 步改的是全局单例主题，作用范围超出本文档。同进程其他终端控件的调色板会跟着变。

> ⚠️ 根 panel 只在自身 bounds 为空时铺满文档尺寸。子控件的位置尺寸完全由属性或 panel 布局决定；`terminal_panel` 的线性布局会覆盖子控件 bounds（见 `widget.md`）。

### 5.6 焦点管理

焦点表在每次 `next_focus` / `focus_first` 时重建（`collect_focusable` 前序收集），按指针身份追踪当前焦点，Tab 前后循环绕回，Esc 清空。`handle_key` 只把 Tab 与 Esc 之外的键转给焦点控件，无焦点时返回 `false`。

> ⚠️ 未聚焦任何控件时按一次 Tab，`current_focus_index()` 返回 0，前进后落在下标 1，即第二个可聚焦控件。想从头开始先调 `focus_first()`。

## 6. 旧版兼容接口

无。

## 7. 完整示例

演示 `terminal_document` 的空树行为与按键路由约定。未运行验证，预期输出按源码推导。HTML 装配需要 `mylib_parser` 与实际文档，见 5.1 节属性表编写标签即可。

```cpp
#include <UI/Terminal/html/terminal_html.h>
#include <iostream>

int main() {
    using namespace ui::terminal::html;

    terminal_document doc;               // root 为空
    std::cout << (doc.focused_widget() == nullptr) << "\n";   // 1
    std::cout << (doc.find_by_name("x") == nullptr) << "\n";  // 1

    std::cout << doc.handle_key('\t') << "\n";   // Tab 被消费，返回 1
    std::cout << doc.handle_key('a') << "\n";    // 无焦点控件，返回 0

    doc.focus_first();                            // 空树无操作
    doc.clear_focus();
    std::cout << (doc.focused_widget() == nullptr) << "\n";   // 1
    return 0;
}
```

预期输出（未运行验证）：

```
1
1
1
0
1
```

## 8. 常见问题

**Q：`load_terminal` 报“终端 UI 未知标签”？**

文档里出现了映射表（5.1 节）之外的标签，构建整体失败。把未知标签换成受支持标签或先在上游删掉。

**Q：`override_target` 传 `ui_target::terminal` 没反应？**

参数被丢弃，见 4.2 节。所有构建路径都产出终端控件树，行为与注释描述不一致。

**Q：进度条显示的值不对？**

检查 `value` 与 `progress` 的单位（5.1 节）。`value` 是百分数。

**Q：想给 tree-view 节点默认展开？**

HTML 属性没有映射。构建后 `find_as<terminal_tree_view>(name)` 拿到控件再调 `expand_node` / `expand_all`。

**Q：构建后整个文档没显示？**

先查根尺寸与子控件 bounds。四个几何属性全缺省的控件是空 bounds，渲染直接跳过（5.2 节）。

**Q：`theme` 属性影响哪里？**

改全局 `terminal_theme_manager` 单例主题，影响进程内所有终端控件，不只本文档。

---

> 待确认清单：
> 1. `UI/Widget/widget_tree.h`、`UI/Widget/widget_factory.h` 的 `widget_node`、`widget_result`、`parse_html`、`ui_target` 细节未核对（Widget 模块不在本次范围）。
> 2. `mylib_parser` 的 HTML 语法支持范围（标签闭合规则、内联文本合并规则）未核对。
> 3. `include/config/language.h`、`include/message/ansi.hpp` 不在授权读取范围。
> 4. 本手册示例未编译运行，输出按源码推导。
