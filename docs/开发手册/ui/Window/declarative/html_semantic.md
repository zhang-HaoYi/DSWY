# html_semantic 开发手册（declarative）

> 模块文件：`src/UI/core/declarative/html_semantic.cpp`（实现），接口见 `include/UI/declarative/html_semantic.h`
> 职责：HTML 语义声明 → ui_node 声明树。经 `ui::widget::parse_html`（parser::html 宽容解析器）得到 widget_node 树，再转换为声明式 IR；并提供 build/mount/mount_async 组合入口。
> 交叉链接：[ui_node.md](./ui_node.md)、[compiler.md](./compiler.md)、[../control/model/button.md](../control/model/button.md)

目录

1. [模块定位](#1-模块定位)
2. [转换规则](#2-转换规则)
3. [标签 → node_type 映射表（T1）](#3-标签--node_type-映射表t1)
4. [对外接口](#4-对外接口)
5. [行为约定](#5-行为约定)
6. [非目标与已知限制](#6-非目标与已知限制)

## 1. 模块定位

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| `parser::html` / widget_tree | 宽容 HTML 解析 | 上游（语法层） |
| [ui_node.md](./ui_node.md) | IR 定义 | 转换输出 |
| [compiler.md](./compiler.md) | IR → 控件树 | 下游（build/mount 组合） |

## 2. 转换规则

- **标签 → 类型**：`apply_tag` 写入 type/type_name。column/row 归一为 container（方向由 layout.desc.direction 承载）；`text-input` 连字符形式归一为 text_input；其余标签统一交 `node_type_from_name` 解析（命中后 type_name 重置为规范名）。
- **属性分类**：
  - `id` → 结构化 id（`name` 等价 id，保留在 attrs 供 compiler set_name）；
  - `text` → 结构化 text（`js:` 前缀的绑定值除外，保留 attrs 交 js_binding）；
  - 布局属性（gap/padding/margin/flex/justify/align/align-self/stretch/尺寸/min-max）→ layout.desc 或便捷槽；非法值 LOG_WARN 并忽略该值；
  - 其余（x/y/bg/color/onclick/checked/value/items…）→ attrs 原样保留，`${pal.xxx}`/`@{state}` 由 compiler 求值。
- **内联文本**与 `text` 属性合并：无 text 属性时取内联文本。

## 3. 标签 → node_type 映射表（T1）

完整映射表（含别名与对应 control_type）见 [ui_node.md §2.1](./ui_node.md)。要点：

1. 新增可解析标签：checkbox(check)/slider/progress_bar(progress)/scroll_list(list)/popup/toolbar/status_bar(statusbar)/context_menu(menu)/split_panel/color_picker(colorpicker)/image_popup/text_display/text_editor(editor)/i18n_label/i18n_button/sidebar/markdown_renderer(markdown)/code_renderer(code)/console_output/tree_view/property_grid/tooltip/canvas；T6 的 tooltip 与 Terminal 侧同名同义，双侧共用 ellipsis / ellipsis-text / tooltip / tooltip-enabled / tooltip-delay 属性（见 [../../Widget/text_policy.md](../../Widget/text_policy.md)）；
2. **排除标签**：`<image>`/`<dropdown>`（工厂注册被注释，scene.h:76-77）解析为 undefined——不提供「可解析但编译必失败」的路径；`<dock_system>`/`<dock_layout>`/`<custom>`/`<scroll_view>` 同样无工厂注册，保持 undefined；
3. 未识别标签行为不变：根 → load 报 error + undefined 空节点；子级 → 保留原名不崩溃。

## 4. 对外接口

```cpp
ui_node load(std::string_view html, std::string* error = nullptr);       // HTML → IR
std::unique_ptr<control::model> build(std::string_view, const state_env& = {});   // load+compile
control::model* mount(scene&, std::string_view, const state_env& = {});  // load+compile+materialize
bool mount_async(const ui::window_id&, std::string_view,
                 std::function<void(control::model*)>, const ui::rect* viewport = nullptr);
```

签名与 T1 前完全一致；`undefined` 根节点 → build 返回 nullptr / mount 返回 nullptr / mount_async 返回 false（兜底行为不变）。

## 5. 行为约定

1. `load` 解析失败（畸形 HTML/无根元素）返回 undefined 空节点并写 error，不抛异常不崩溃；
2. `<window>` 包装被剥离：语义根是其首个子元素；
3. 每个属性解析失败（非法布局值/负尺寸）记 LOG_WARN，不中断整树转换；
4. 类型解析命中别名时 type_name 一律规范化（如 `<check>` → `type_name=="checkbox"`），保证 IR 消费侧（compiler/js_binding）只见规范名。

## 6. 非目标与已知限制

- image/dropdown/dock_system/dock_layout/custom/scroll_view 标签不解析（登记决策与原因，见 §3.2）；
- CSS 选择器/样式表、事件委托等 Web 语义不在本期范围；
- 属性名不做 HTML 全集兼容（如 class/id 之外的标准属性），以声明式管线实际消费的子集为准。
