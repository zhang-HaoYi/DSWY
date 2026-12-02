# ui_node 开发手册（declarative）

> 模块文件：`include/UI/declarative/ui_node.h`（声明 + 映射 inline 函数全部内联在头文件中，无对应 `.cpp`）
> 职责：声明式管线的中间表示（IR）——一棵可嵌套、可深拷贝的纯数据节点树，承载类型、id、text、属性表与布局声明，供 html_semantic（HTML 入口）、dsl（代码入口）产生、compiler（编译出口）消费。
> 交叉链接：[compiler.md](./compiler.md)、[html_semantic.md](./html_semantic.md)、[../control/model/button.md](../control/model/button.md)、[../scene.md](../scene.md)

目录

1. [模块定位](#1-模块定位)
2. [类型定义](#2-类型定义)
3. [node_type 覆盖范围（T1）](#3-node_type-覆盖范围t1)
4. [API 参考](#4-api-参考)
5. [行为约定](#5-行为约定)
6. [非目标与已知限制](#6-非目标与已知限制)

## 1. 模块定位

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [html_semantic.md](./html_semantic.md) | HTML → ui_node | 生产者之一（字符串入口） |
| [compiler.md](./compiler.md) | ui_node → 控件树 | 消费者（编译出口） |
| `layout.h` | layout_descriptor | ui_node::layout 槽承载布局声明 |

设计要点：

1. ui_node 为纯数据（可拷贝/深拷贝），无指针、无虚函数、无资源；
2. `type` 为规范化枚举，`type_name` 保留原始/规范名字符串（undefined 时保留原始 tag 供诊断）；
3. 节点构造时自动以 `node_type_name(t)` 回填 `type_name`。

## 2. 类型定义

### 2.1 enum class node_type

| 枚举值 | 规范名 | HTML 标签/别名 | 对应 control_type | 说明 |
|---|---|---|---|---|
| `undefined` | `"undefined"` | — | — | 未识别；编译返回 nullptr |
| `label` | `"label"` | `<label>` | label | |
| `button` | `"button"` | `<button>` | button | |
| `container` | `"container"` | `<container>`/`<column>`/`<row>` | container | column/row 归一为 container |
| `panel` | `"panel"` | `<panel>` | panel | |
| `text_input` | `"text_input"` | `<text_input>`/`<text-input>`/`<textbox>`/`<input>` | text_input | 既有别名沿用 |
| `checkbox` | `"checkbox"` | `<checkbox>`/`<check>` | checkbox | T1 新增 |
| `slider` | `"slider"` | `<slider>` | slider | T1 新增 |
| `progress_bar` | `"progress_bar"` | `<progress_bar>`/`<progress>` | progress_bar | T1 新增 |
| `scroll_list` | `"scroll_list"` | `<scroll_list>`/`<list>` | list_view | T1 新增（静态类型特例） |
| `popup` | `"popup"` | `<popup>` | popup_menu | T1 新增（静态类型特例） |
| `toolbar` | `"toolbar"` | `<toolbar>` | toolbar | T1 新增 |
| `status_bar` | `"status_bar"` | `<status_bar>`/`<statusbar>` | status_bar | T1 新增 |
| `context_menu` | `"context_menu"` | `<context_menu>`/`<menu>` | context_menu | T1 新增 |
| `split_panel` | `"split_panel"` | `<split_panel>` | split_panel | T1 新增 |
| `color_picker` | `"color_picker"` | `<color_picker>`/`<colorpicker>` | color_picker | T1 新增 |
| `image_popup` | `"image_popup"` | `<image_popup>` | image_popup | T1 新增 |
| `text_display` | `"text_display"` | `<text_display>` | text_display | T1 新增 |
| `text_editor` | `"text_editor"` | `<text_editor>`/`<editor>` | text_editor | T1 新增 |
| `i18n_label` | `"i18n_label"` | `<i18n_label>` | i18n_label | T1 新增 |
| `i18n_button` | `"i18n_button"` | `<i18n_button>` | i18n_button | T1 新增 |
| `sidebar` | `"sidebar"` | `<sidebar>` | sidebar | T1 新增（仅通用映射） |
| `markdown_renderer` | `"markdown_renderer"` | `<markdown_renderer>`/`<markdown>` | markdown_renderer | T1 新增 |
| `code_renderer` | `"code_renderer"` | `<code_renderer>`/`<code>` | code_renderer | T1 新增 |
| `console_output` | `"console_output"` | `<console_output>` | console_output | T1 新增（text 追加语义） |
| `tree_view` | `"tree_view"` | `<tree_view>` | tree_view | T1 新增（仅通用映射） |
| `property_grid` | `"property_grid"` | `<property_grid>` | property_grid | T1 新增（仅通用映射） |
| `canvas` | `"canvas"` | `<canvas>` | canvas | T1 新增（仅通用映射） |

### 2.2 struct ui_node

| 字段 | 类型 | 说明 |
|---|---|---|
| `type` | `node_type` | 规范化节点类型，默认 `undefined` |
| `type_name` | `std::string` | 原始类型字符串（undefined 时保留原始 tag，供诊断与兜底） |
| `id` | `std::string` | 控件标识（编译期 `set_name`） |
| `text` | `std::string` | 文本内容（编译期 `set_text`） |
| `attrs` | `std::map<std::string,std::string>` | 属性表；值支持字面量 / `${pal.xxx}` 主题令牌 / `@{state}` 数据绑定 |
| `layout` | `layout_slot` | 布局声明（desc 完整描述 + stretch/margin/flex 旧 sugar） |
| `children` | `std::vector<ui_node>` | 子节点（递归，深拷贝随默认拷贝构造） |

## 3. node_type 覆盖范围（T1）

扩展范围的权威依据是 `scene.h:62-91` 的 `register_builtin_controls`（工厂注册表）：

- **纳入（25 种常规控件）**：工厂已注册的全部常规控件，含两个静态类型映射特例——`scroll_list` 的 `control_type` 为 `list_view`、`popup` 的 `control_type` 为 `popup_menu`（均由控件类 `get_static_type()` 决定，编译路径正确）。
- **排除：image / dropdown**——工厂注册在 scene.h:76-77 被注释，若纳入会产生「可建类型但编译必返回 nullptr」的陷阱路径；决策为直接排除。
- **排除：dock_system / dock_layout / custom / scroll_view**——无工厂注册（dock_layout/custom 类型存在但未注册工厂；scroll_view 仅枚举占位）。

## 4. API 参考

```cpp
const char* node_type_name(node_type t);            // 枚举 → 规范名（undefined → "undefined"）
node_type node_type_from_name(const std::string&);  // 名字/别名 → 枚举（不识别 → undefined）
ui_node(node_type t, std::string tid = {});         // 构造：自动回填 type_name
```

`node_type_from_name` 的别名集合（与 §2.1 表一致）：`textbox`/`input`/`text-input`→text_input、`check`→checkbox、`progress`→progress_bar、`list`→scroll_list、`statusbar`→status_bar、`menu`→context_menu、`colorpicker`→color_picker、`editor`→text_editor、`markdown`→markdown_renderer、`code`→code_renderer。

## 5. 行为约定

1. 别名解析只在 `node_type_from_name` 一处完成；`html_semantic::apply_tag` 对未知标签统一走该函数，命中后 `type_name` 一律重置为规范名（如 `<check>` → `type_name=="checkbox"`）。
2. 未识别标签保持 `type==undefined`、`type_name==原 tag`；作为根时 `load` 报 error，作为子节点时保留原名不崩溃，编译时该子树返回 nullptr（其余兄弟子树不受影响）。
3. `node_type_name(undefined)` 返回 `"undefined"`，不返回 nullptr。

## 6. 非目标与已知限制

- image/dropdown/dock_system/dock_layout/custom/scroll_view 不提供 node_type（登记决策，见 §3）；
- 类型扩展不等于容器能力：可承载子级的容器判定仍仅 container/panel（见 compiler.md §4）；
- 复杂控件（sidebar/tree_view/property_grid/color_picker/split_panel/canvas）仅类型 + id/text 通用映射，未尽属性走通用 attr 兜底。
