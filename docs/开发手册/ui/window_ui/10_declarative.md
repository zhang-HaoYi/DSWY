# 声明式重构：ui_node IR / DSL / 数据绑定 / 编译器 / 布局引擎（S0 + S1 + S2）

> **模块**: Window UI | **范围**: `include/UI/declarative/` + `src/ui_core/declarative/`
> **状态**: S0（主题令牌）与 S1（声明式地基）、S2（布局引擎）已交付 · 设计文档见 [docs/WindowUI声明式无阻塞重构方案.md](../../WindowUI声明式无阻塞重构方案.md)

## 目标

将命令式控件组装（`new` + `set_xxx` + `add_child`）升级为**声明式描述 → 编译为现有控件树**的最小可行闭环。S2 进一步以 「约束 + 两趟求解」的声明式布局引擎替代旧 `layout.h` 的绝对坐标硬编码，为 S3（无阻塞异步）/ S4（HTML 语义）预埋接口。**不修改控件库对外接口**。

## 架构

```
代码内联 DSL (dsl.h)             ┐
         │ 统一编译                 │ 声明式 IR (ui_node.h)
数据绑定环境 (data_binding.h)      │
         │                         ▼
         │  声明式编译器 (compiler.h/.cpp)
         │         │ factory_registry 实例化 → control_base.set_xxx
         │         │ 布局引擎 (layout.h + layout_solver.h/.cpp)
         │         ▼            set_bounds 写回（S2）
    现有控件树 (scene + control::model)
```

## 组件

### 1. 节点 IR（`ui_node.h`）

纯数据、可深拷贝、无指针/虚函数。类型 `node_type` 覆盖 label/button/container/panel/text_input。字段：`type`、`type_name`、`id`、`text`、`attrs`（`map<string,string>`）、布局预留 `layout`、绑定标记 `bound`、`children`。

属性值支持三类：
- 普通字符串：如 `x`/`y`/`w`/`h`；
- 主题令牌 `${pal.primary}`（编译器经 S0 `theme_tokens::resolve` 解析为颜色）；
- 数据绑定标记 `@{state_name}`（编译器经 `evaluate_value` 从状态环境求值回填）。

### 2. 代码内联 DSL（`dsl.h`）

链式/嵌套构建器，无需 HTML：

```cpp
using namespace ui::declarative;
auto tree = dsl::node("container")
                .id("root").attr("w", "300").attr("h", "200")
                .child(dsl::node("label").id("title").text("Hello")).attr("x", "12"))
                .build();
```

### 3. 数据绑定骨架（`data_binding.h`）

- `binding { property; state_name; expression; }`：绑定声明（本阶段仅存储）；
- `state_env`：状态源键值环境（`map<string,string>`）；
- `evaluate_value(value, env)`：绑定标记 `@{name}` 命中则回填环境键值，否则保留原值（同步求值；响应式广播留 S3）。

### 4. 声明式编译器（`compiler.h/.cpp`）

| 接口 | 说明 |
|------|------|
| `compile(ui_node, [state_env]) -> unique_ptr<control::model>` | 编译单棵声明树（含递归子节点） |
| `materialize(scene&, ui_node, [state_env]) -> control::model*` | 编译并挂载根节点到 scene 顶层 |

属性映射：
- `id`/`text`（节点结构化字段）→ `set_name`/`set_text`；
- `x`/`y`/`w`/`h` → `set_position`/`set_size`；
- `bg`/`background`/`background_color` → 经 `resolve_property_color`（去 `${pal.}` 前缀）→ `set_background_color`；
- `color`/`text_color`/`fg` → `set_text_color`；
- 其余属性忽略（预留给 S2/S3/S4）。

父子挂载：经 `container`/`panel` 的 `add_child(control_base*)` 建立结构，并以 `adopt_child_model(unique_ptr<model>)` 托管子 model 所有权，保证整树生命周期与 scene 同步。无法挂载的容器类型子节点会安全释放（不悬空）。

### 5. 声明式布局引擎（S2，`layout.h` + `layout_solver.h/.cpp`）

约束驱动 + 两趟（measure 测量 + layout 布局）求解，替代旧 `layout.h` 的一次性 `apply` 改 bounds 与绝对坐标硬编码。

**布局描述符 `layout_descriptor`（`layout.h`）**：纯数据、无窗口依赖，同时承载容器级与叶子级布局意图：
- 容器级：`is_flex_container`、`direction`（`flex_direction::row/column`）、`gap`、`padding`、`align_items`（次轴对齐 `flex_align::start/center/end/stretch`）、`justify`（主轴对齐）；
- 叶子级：`flex`（主轴弹性权重）、`margin`、`align_self`（覆盖父 `align_items`）、`width/height`（固定 px / 百分比 / auto）、`min_w/min_h/max_w/max_h` 约束；
- 便捷工厂：`layout_descriptor::row()/column()`、链式 `size_px()/with_flex()/with_margin()/self_align()`。

**求解器 `box_solver`（`layout_solver.h/.cpp`）**：
- `solve(root, viewport, bounds_map&)`：`bounds_map` 为 `unordered_map<const ui_node*, rect>`，把整棵子树求解为绝对 bounds；
- `measure(n, avail, ...)`：基于声明尺寸（+min/max 约束 + 百分比）或子级内容包裹计算期望尺寸；
- `layout(n, bound, ...)`：按方向/权重/gap/对齐递归分配每个子节点 bounds，并填充 bounds_map。

关键语义：
- 主轴 flex 分配：`free = content_main − 固定子主轴 − margin − gap`，flex 子按权重 `flex_i/total` 共分剩余，对分配结果施加该子自身 min/max；
- 次轴 stretch 仅在子项**未显式声明次轴尺寸**时填满（符合 flex 语义）；显式声明则尊重声明尺寸并对齐定位；
- 主轴 justify（start/center/end）与次轴 align（start/center/end/stretch，含 `align_self` 覆盖）均支持。

**编译器接入**：编译入口（`compile`/`compile_node`）先 `box_solver::solve` 求整树 bounds，再在递归编译时对「声明了布局的节点」（`layout.has_declared()`）`set_bounds` 写回控件并递归子容器；未声明布局的节点继续走 S1 的绝对坐标（`set_position`/`set_size`）路径，向后兼容。

**兼容性**：`ui_node::layout_slot` 扩展进完整 `layout_descriptor desc`；旧便捷字段 `stretch/margin/flex` 保留，作为「旧 stretch_mode 语义在约束层的 sugar」（合并进求解）。控件库对外接口零改动。

## 构建与测试

新增/修改文件已登记：
- `src/ui_core/CMakeLists.txt`：`declarative/compiler.cpp`、`declarative/layout_solver.cpp`
- `tests/ui/CMakeLists.txt`：`mylib_add_simple_test(test_declarative_basic ...)`、`mylib_add_simple_test(test_declarative_layout ...)`

```bash
cmake --build build --target test_declarative_basic --config Debug
build/tests/Debug/ui/test_declarative_basic.exe   # 9/9 通过
cmake --build build --target test_declarative_layout --config Debug
build/tests/Debug/ui/test_declarative_layout.exe  # 10/10 通过
```

声明式地基测试覆盖：① DSL 建树断言；② 编译字段映射（text/position/size/name）；③ `${pal.primary}` → 背景色等于当前 palette.primary；④ `@{state}` 绑定求值回填；⑤ 编译后挂到 scene 可查询。

声明式布局测试（`test_declarative_layout`，10 用例）覆盖：① column/row 弹性分配（flex 权重不等）；② gap 与 margin 计算；③ 主/次轴对齐（start/center/end/stretch）；④ 百分比尺寸与 min/max 约束；⑤ 嵌套容器（outer column 内嵌 inner row）递推 bounds；⑥ 编译器把求解结果写回控件 bounds；⑦ 未声明布局节点保留绝对坐标。

## 后续阶段（预埋）

- **S2 布局**（已交付）：`ui_node::layout.desc`（`layout_descriptor`，见上文）由 `box_solver` 两趟求解并 `set_bounds` 写回；
- **S3 无阻塞**：`bound` 标记 + 数据绑定求值接口扩展为响应式异步链路（布局求解器已为纯函数、无窗口依赖，可直接后台线程复用）；
- **S4 HTML+JS**：`type_name` 保留原始类型字符串，作为 HTML 语义解析回退兜底。