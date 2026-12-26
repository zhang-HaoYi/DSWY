# compiler 开发手册（declarative）

> 模块文件：`src/UI/core/declarative/compiler.cpp`（实现），接口见 `include/UI/declarative/compiler.h`
> 职责：把 ui_node 声明树编译为现有控件树——类型映射经 factory_registry 创建控件、属性求值（`@{state}` 绑定 + `${pal.xxx}` 主题令牌）、几何/文本/名称与类型化属性映射、布局求解写回、递归挂载。
> 交叉链接：[ui_node.md](./ui_node.md)、[html_semantic.md](./html_semantic.md)、[../control/model/button.md](../control/model/button.md)、[../scene.md](../scene.md)

目录

1. [模块定位](#1-模块定位)
2. [编译流程](#2-编译流程)
3. [属性映射](#3-属性映射)
4. [行为约定](#4-行为约定)
5. [非目标与已知限制](#5-非目标与已知限制)

## 1. 模块定位

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [ui_node.md](./ui_node.md) | IR 定义 | 编译输入 |
| `layout_solver`（box_solver） | 布局求解 | 编译前求解，bounds 写回 |
| `data_binding` / `theme_tokens` | 绑定求值 / 令牌解析 | 属性求值被调方 |
| `control::model` + factory_registry | 控件创建 | 编译输出 |

## 2. 编译流程

对外接口（公开签名，T1 未改动）：

```cpp
std::unique_ptr<control::model> compile_node(const ui_node&, const state_env& = {});
std::unique_ptr<control::model> compile(const ui_node&, const state_env& = {},
                                        node_control_list* out_snapshot = nullptr);
control::model* materialize(scene&, const ui_node&, const state_env& = {});
```

流程（compile_impl 递归）：

1. `register_builtin_controls()` 保证工厂就绪；
2. `solve_declared`：有布局声明或存在子节点时经 box_solver 求解 → bounds_map；
3. `resolve_control_type(node_type)`：IR 枚举 → `control_type`（scroll_list→list_view、popup→popup_menu 特例由控件类静态类型承载）；`undefined` → `control_type::none` → **返回 nullptr（兜底行为不变）**；
4. `control::model::load(ctype)`：工厂创建失败同样返回 nullptr；
5. `apply_properties`（通用映射）→ `apply_typed_properties`（T1 类型化属性）→ 布局 bounds 写回；
6. 递归编译子节点并经 `attach_child` 挂载（container/panel 托管所有权；非容器父级的子树丢弃并 LOG_WARN）。

## 3. 属性映射

### 3.1 通用映射（所有类型，apply_properties）

| 属性 | 目标 | 说明 |
|---|---|---|
| `id`/节点.id | `model::set_name` | 同步 name_ 与 control_base |
| `text`/节点.text | `control_base::set_text` | 先经 `evaluate_value` 求 `@{state}` |
| `x`/`y`/`w`/`width`/`h`/`height` | position/size setter | int 解析失败保持现值 |
| `bg`/`background`/`background_color` | `set_background_color` | 令牌→palette；hex 兜底 |
| `color`/`text_color`/`fg` | `set_text_color` | 同上 |

### 3.2 类型化映射（T1，apply_typed_properties，常用子集）

| 类型 | 属性 | 控件 setter |
|---|---|---|
| checkbox | `checked`（true/1/yes） | `set_checked(bool)` |
| slider | `min`/`max`（任一存在即重建 range，缺省取现值）、`value` | `set_range`/`set_value` |
| progress_bar | 同 slider | 同 |
| scroll_list | `items`（逗号分隔） | `add_item(list_item{text})` |
| toolbar | `items`（逗号分隔） | `add_item(toolbar_item{text})` |
| status_bar | `sections`（逗号分隔） | `add_section(status_section{text})` |
| context_menu | `items`（逗号分隔） | `add_item(text, nullptr)` |
| popup | text（通用映射） | `set_text`→`set_title` |
| image_popup | text 或 `title` | `set_title` |
| text_display / text_editor | text（通用映射） | `set_text` |
| i18n_label / i18n_button | text → **source_text** | `set_source_text`（经 config::lang 翻译，不用基类 set_text 直写显示文本） |
| markdown_renderer | `markdown` 或 text 兜底 | `set_markdown` |
| code_renderer | `code`（或 text 兜底）+ `language` | `set_code(code, language)` |
| console_output | text 追加语义 | 由控件重写的 `set_text`（非空即 append）经通用路径达成，编译器**不重复 append** |
| split_panel / color_picker / sidebar / tree_view / property_grid / canvas | 仅通用映射 + id/text | 未尽属性走通用 attr 兜底 |

约定：

1. 类型化属性值同样先经 `evaluate_value`（支持 `@{state}`），颜色类经 `resolve_property_color`；
2. 数值解析失败沿用 `to_int` fallback（保持现值）；`min > max` 时拒绝 set_range；
3. 类型化映射的判断依据各控件 model 头文件的实际 setter（不臆造接口）。

## 4. 行为约定

1. **识别失败兜底不变**：未识别类型 → LOG_WARN + nullptr；工厂缺失 → LOG_WARN + nullptr。
2. 容器判定仍仅 container/panel（`dynamic_cast` + `adopt_child_model` + `add_child`）；split_panel/scroll_list/sidebar 等虽有工厂注册但无通用子级承载接口，其子级走非容器路径（丢弃 + 日志）。
3. 布局求解结果仅当节点声明了布局才覆盖硬编码坐标（apply_layout_to_control）。
4. T1 扩展类型与 `node_type` 枚举一一对应；枚举新增时须同步 `resolve_control_type` 与测试。

## 5. 非目标与已知限制

- image/dropdown 无工厂注册（scene.h:76-77 注释），编译该类型必然失败——故 IR 层即排除，不留编译期陷阱；
- 属性映射只覆盖常用子集；`checked`/`value`/`items` 等之外的属性静默保留在 attrs（不报错），行为由后续阶段决定；
- 复杂控件的完整属性面（如 tree_view 的节点构建、property_grid 的行定义）留待后续阶段；
- 响应式重算/主题刷新的回填通道为 T2/T3 任务，见 view 手册。
