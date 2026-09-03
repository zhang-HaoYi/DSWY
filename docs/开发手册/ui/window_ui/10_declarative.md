# 声明式重构：ui_node IR / DSL / 数据绑定 / 编译器（S0 + S1）

> **模块**: Window UI | **范围**: `include/UI/declarative/` + `src/ui_core/declarative/`
> **状态**: S0（主题令牌）与 S1（声明式地基）已交付 · 设计文档见 [docs/WindowUI声明式无阻塞重构方案.md](../../WindowUI声明式无阻塞重构方案.md)

## 目标

将命令式控件组装（`new` + `set_xxx` + `add_child`）升级为**声明式描述 → 编译为现有控件树**的最小可行闭环，为后续 S2（布局）/ S3（无阻塞异步）/ S4（HTML 语义）预埋接口。**不修改控件库对外接口**。

## 架构

```
代码内联 DSL (dsl.h)             ┐
         │ 统一编译                 │ 声明式 IR (ui_node.h)
数据绑定环境 (data_binding.h)      │
         │                         ▼
         │  声明式编译器 (compiler.h/.cpp)
         │         │ factory_registry 实例化 → control_base.set_xxx
         │         ▼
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

## 构建与测试

新增文件已登记：
- `src/ui_core/CMakeLists.txt`：`declarative/compiler.cpp`
- `tests/ui/CMakeLists.txt`：`mylib_add_simple_test(test_declarative_basic ui_core debug_test message)`

```bash
cmake --build build --target test_declarative_basic --config Debug
build/tests/Debug/ui/test_declarative_basic.exe   # 5/5 通过
```

测试覆盖：① DSL 建树断言；② 编译字段映射（text/position/size/name）；③ `${pal.primary}` → 背景色等于当前 palette.primary；④ `@{state}` 绑定求值回填；⑤ 编译后挂到 scene 可查询。

## 后续阶段（预埋）

- **S2 布局**：`ui_node::layout` 预留字段（stretch/margin/flex）供求解器使用；
- **S3 无阻塞**：`bound` 标记 + 数据绑定求值接口扩展为响应式异步链路；
- **S4 HTML+JS**：`type_name` 保留原始类型字符串，作为 HTML 语义解析回退兜底。