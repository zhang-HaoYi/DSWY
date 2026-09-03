# 声明式重构：ui_node IR / DSL / 数据绑定 / 编译器 / 布局引擎 / 无阻塞异步 / HTML 语义 / JS 绑定 / 无边框外壳（S0–S4.5）

> **模块**: Window UI | **范围**: `include/UI/declarative/` + `src/ui_core/declarative/`
> **状态**: S0（主题令牌）、S1（声明式地基）、S2（布局引擎）、S3（无阻塞异步）、S4（HTML 语义+JS 绑定）、S4.5（无边框外壳）已交付 · S5 收尾 · 设计文档见 [docs/WindowUI声明式无阻塞重构方案.md](../../WindowUI声明式无阻塞重构方案.md)

## 目标

将命令式控件组装（`new` + `set_xxx` + `add_child`）升级为**声明式描述 → 编译为现有控件树**的最小可行闭环，并将布局与执行链路队阻塞化。S1 落地声明式地基（IR/DSL/编译器），S2 以「约束 + 两趟求解」的声明式布局引擎替代旧 `layout.h` 绝对坐标硬编码，S3 无阻塞异步（后台调度+回投+主循环去忙等），S4 语义 HTML 与代码内联 DSL 走同一 IR 并含 JS 声明式绑定，S4.5 无边框外壳声明式工厂。**不修改控件库对外接口**。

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

### 6. 无阻塞异步执行（S3，`async.h` + `src/ui_core/declarative/async.cpp`）

命名空间 `ui::declarative::async`。把「解析/编译/布局求解/资源/JS 求值」下沉后台线程池，结果经线程安全队列回投 UI 线程，消除主线程忙等。

- `post_async`：后台任务提交；`post_to_ui(wid, fn)`：向指定 `window_id`（或全局）定向回投任务，UI 线程 `drain_ui_tasks()` 统一消费（同一回调只跑一次，杜绝重复执行）。
- `mount_view(scene, ui_node, env)`：独立声明树同步编译 + 挂载；`mount_async(wid, html/ui_node, on_mounted)`：后台「HTML→IR→编译→`box_solver` 求解」冒烟装配，完成后回投 `on_mounted`。
- 主循环去忙等：`window_manager`/`window_context` 由 `SDL_PollEvent` 忙轮询改为 `SDL_WaitEventTimeout`（事件驱动，空转让出 CPU）。
- **异步契约**：异步路径不做数据（`@{...}` 空环境求值）/ JS（`js:...`）绑定，`on_mounted` 之后按需调用 `js_binding::bind`/`bind_shared` 接线；回调捕获的外部对象须在窗口存活期内有效。
- `register_ui_core_job`/`call_once` 硬化注册与一次性初始化。
- 测试 `tests/ui/test_declarative_async.cpp`（post / post_to_ui / drain / mount_view / 主循环去忙等）通过。

### 7. HTML 语义声明 + JS 声明式绑定（S4，`html_semantic.h/.cpp` + `js_binding.h/.cpp`）

命名空间 `ui::declarative::semantic`。把「语义声明式 HTML」解析为 S1 `ui_node` 声明树，与代码内联 DSL 走**同一棵 IR / 同一 `compiler` + `box_solver`**（HTML 与代码内联殊途同归），替代旧「坐标快照」loader 的硬编码坐标。

- 语义标签：`<column>/<row>` → container 并映射 flex 方向/间隙/内边距/对齐；`<button>/<label>/<container>/<panel>/<text-input>`（别名 textbox/input）→ 对应 S1 factory 类型。
- 属性：`id`/`text`（含内联文本）、主题令牌 `${pal.xxx}` 与绑定标记 `@{state}` 原样保留在 attrs/text，由 compiler 求值；布局属性（gap/padding/flex/align/margin/minmax/百分比/像素尺寸）解析进 `layout.layout_descriptor` 交 `box_solver`。
- 入口：`load`（HTML→IR）/`build`（HTML→控件树）/`mount`（编译并挂 scene）/`mount_async`（走 S3 异步通道，回投 on_mounted）。
- **JS 声明式绑定（`js_binding.h`)**：`js:expr` 表达式经 `js_binding::bind`/`bind_shared` 接线，DOM 引用默认 root；事件 / 样式 / 数据绑定既可用 C++ lambda 也可用 JS 表达式，统一进 IR 绑定声明。
- 旧 loader `ui_html_loader`/`ui_html_serializer`/`js_animation_bridge`（旧坐标快照 HTML）**已移除**（迁移至声明式，S5 归档完成）。
- 测试 `tests/ui/test_html_semantic.cpp` 通过。

### 8. 无边框外壳（S4.5，`frameless_window.h` + `src/ui_core/declarative/frameless_window.cpp`）

命名空间 `ui::declarative::frame`。把窗口壳（无边框 / 自绘标题栏 / 最小最大化 / 透明度 / 尺寸约束）声明化表达，编译期直接生成闭环窗口壳。

- `frame_spec`：窗口壳声明结构（`borderless`、`title_bar`/自绘标题栏、`minimizable/maximizable`、`opacity`、尺寸约束等）。
- `compile_frame`/`materialize_frame`：把 `frame_spec` 编译为可运行的 Frame，复用 `rhi_ui_context` 的窗口属性并规避旧 `window_titlebar` 的强依赖。
- RHI 窗口属性补齐：`rhi_ui_context` 支持窗口状态查询 / set_position / set_size / 最大化 / 还原等。
- 测试 `tests/ui/test_frameless_window.cpp` 通过。

### 9. 声明式 view 视图（T1，`view.h` + `src/ui_core/declarative/view.cpp`）

上文 S0–S4.5 的编译产物只挂载到控件树，未与 scene 渲染/resize 生命周期打通。T1 补齐「声明式 UI 真正上屏」：

- `ui::declarative::view`：把编译完成的声明式 `ui_node` 挂载到 scene 上可视；`relayout(viewport)` 复用 S2 `box_solver` 重算并回填控件 bounds，窗口 resize 自动重排。
- `content_viewport`：扣除自绘标题栏高（代码层抹除占画布，避免声明内容被壳标题栏遮挡）。
- scene 新增 `add_declarative_relayout`/`remove` 钩子 + `lifetime_token`（防 scene 先于 view 析构导致悬垂）；`unmount()` 卸载。
- compiler 的 `compile` 增加可选 `node_control_list` 快照出口；`window_titlebar` 新增 `height()`。
- 测试 `tests/ui/test_window_ui_declarative.cpp`（17 用例）。

配套 T2（sdl2 析构安全）/ T3（`tests/ui/window_ui_demo` 交互式验收，终端选后端 SDL2/OpenGL/DX12）见手册主 README 版本历史 v4.10.0。

```bash
cmake --build build --target test_declarative_basic --config Debug
build/tests/Debug/ui/test_declarative_basic.exe   # 9/9 通过
cmake --build build --target test_declarative_layout --config Debug
build/tests/Debug/ui/test_declarative_layout.exe  # 10/10 通过
```

声明式地基测试覆盖：① DSL 建树断言；② 编译字段映射（text/position/size/name）；③ `${pal.primary}` → 背景色等于当前 palette.primary；④ `@{state}` 绑定求值回填；⑤ 编译后挂到 scene 可查询。

声明式布局测试（`test_declarative_layout`，10 用例）覆盖：① column/row 弹性分配（flex 权重不等）；② gap 与 margin 计算；③ 主/次轴对齐（start/center/end/stretch）；④ 百分比尺寸与 min/max 约束；⑤ 嵌套容器（outer column 内嵌 inner row）递推 bounds；⑥ 编译器把求解结果写回控件 bounds；⑦ 未声明布局节点保留绝对坐标。

## 阶段进度总览

- **S0 主题令牌**（已交付）：`theme_tokens.h` + `theme_resolver.cpp`，`${pal.xxx}` 解析 + 切换订阅；
- **S1 声明式地基**（已交付）：`ui_node` IR + `dsl.h` + `data_binding.h` + `compiler.{h,cpp}`；
- **S2 布局引擎**（已交付）：`ui_node::layout.desc`（`layout_descriptor`，见上文）由 `box_solver` 两趟求解并 `set_bounds` 写回；
- **S3 无阻塞异步**（已交付）：`async.h` + `async.cpp`——后台调度 + `post_to_ui` 回投 + `drain_ui_tasks` 消费 + 主循环去忙等（`bound` 标记 + 数据绑定响应式异步链路为后续增强项）；
- **S4 HTML 语义 + JS 绑定**（已交付）：`html_semantic.h`（语义 HTML→IR 与 DSL 同构，`type_name` 保留原始类型字符串作回退兜底）+ `js_binding.h`（`js:expr`）；
- **S4.5 无边框外壳**（已交付）：`frameless_window.h` + `frameless_window.cpp`（`frame_spec` 声明式工厂 + RHI 窗口属性补齐）；
- **T1 声明式 view**（已交付）：`view.h`（挂载 scene + `relayout(viewport)` 复用 `box_solver` 重算回填 + resize 自动重排 + `content_viewport` 标题栏抹除 + `lifetime_token` + `unmount()`），compiler 增 `node_control_list`、`window_titlebar::height()`；`test_window_ui_declarative` 17 用；
- **T2 sdl2 析构安全**（已交付）：`sdl2_context` `m_owns_renderer` + `sdl2_device` 共享 `sdl2_device_stats` + `window_context` 析构序 + `set_borderless` 守卫；`test_sdl2_destructor_safety`（未注册 CTest）；
- **T3 window_ui_demo 验收程序**（已交付）：`tests/ui/window_ui_demo.cpp`（终端选 SDL2/OpenGL/DX12，端到端体现 view+布局+frameless+主题令牌+async 回投+数据绑定+干净退出）；
- **S5 已移除**：旧坐标快照 HTML（`ui_html_loader/serializer`、`js_animation_bridge` 等）已删除（迁移至语义声明，S5 归档完成）。