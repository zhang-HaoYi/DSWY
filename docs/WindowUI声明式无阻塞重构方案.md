# WindowUI 声明式 + 无阻塞重构方案

**状态**: 已确认 · **日期**: 2026-09-03
**范围**: `include/UI/Window` + `src/ui_core` · 复用 `runtime/*` 与 `parser/html`
**原则**: 重构不重写 · 保留控件库 · SDL 与 RHI 双后端并行 · 弃用 webui（浏览器）

***

## 1. 目标

将现有命令式、硬编码坐标、主线程忙等渲染的 WindowUI，重构为：

- **声明式**：代码内联 DSL 与 HTML 语义声明两种入口，统一编译为声明式 UI 描述树（IR），驱动现有控件树。

- **无阻塞**：UI 响应不卡顿、IO/耗时操作不阻塞、消息循环不忙等三类阻塞一并解决。

- **不丢功能**：保留长时间迭代的 23 控件库、主题、JS 通道、多窗口/场景等既有能力。

- **双后端并行**：SDL2 与 RHI 后端能力同步保留并增强，抽象层不感知后端差异。

## 2. 现状诊断（代码依据）

- 控件体系命令式组装：`new` + `set_xxx()` + `add_child()`（`control/base.h`、`control/model.h`、`scene.h`）。

- HTML 仅是"坐标快照"而非声明式：`ui::html::load_scene` 产出硬编码 `x/y/width/height`（`html/ui_html_loader.h`、README v3.10）。

- 布局为一次性堆叠求解：`layout.h` 的 `horizontal/vertical/grid/border/anchor` 均一次性 `apply` 改 bounds，无约束/权重/测量，绝对坐标硬编码。

- 无异步调度：`window_manager::process_events()` 用 `SDL_PollEvent` 主线程忙轮询，`update()`/`render_all()` 同步遍历渲染。

- 事件队列已线程安全（`window_context` 内 deque+mutex），但缺消费通道。

- 工厂化已具备挂载点：`factory_registry` 可按 `control_type` 实例化任意控件。

- 主题：`theme_manager` 单例 + `theme_palette`（Fluent/Material × Dark/Light）+ `window_theme`（窗口壳）+ 运行时切换，颜色已开始 token 化。

- JS 通道为**内嵌脚本引擎**（非浏览器）：`js_context` + `js_animation_bridge` 暴露 `set_style/animate/on_click/update_animations`，按 `#selector` 操作控件。

## 3. 目标架构

```
[声明式层]  include/UI/declarative/
  ui_node(IR: type+属性+children+布局描述+token绑定+JS绑定)
  ui_view(声明式视图=根ui_node+状态环境) + data_binding
  DSL(builder, 不依赖 HTML)  ┐  统一编译 → ui_node
  HTML 语义声明(load_scene 升级) ┘
        ↓ 声明式编译器 declarative_compiler
[映射层]  ui_node → factory_registry 实例化 → control_base.set_xxx → 建树
        ↓
[布局引擎] 约束+测量求解器(flex/box) ⊃ 现有 anchor/h/v/grid/border 语义 → bounds
        ↓
[主题/JSW] theme_tokens/theme_resolver · js_binding
        ↓
[异步执行层]  thread_pool(解析/编译/布局/资源/JS求值) → window_context 队列回投主线程
        ↓
[保留资产]  control_base 控件库 / scene / ui_renderer / backend(sdl2 + rhi 双后端)
```

## 4. 关键技术设计

### 4.1 声明式 IR（ui\_node）

统一中间表示，DSL 与 HTML 都编译为它。支持：type、属性、子节点、布局节点（flex/容器语义）、主题令牌绑定（`${pal.primary}`）、JS/C++ 绑定声明。
两级入口：

- **代码内联 DSL**：C++ 嵌套/链式 builder（`view.column({ row, spacing(8) }, ...)`），不依赖 HTML。

- **HTML 语义声明**：现有 `load_scene` 由坐标快照升级为语义（`<column gap="8"><button text="${label}"/></column>`）。

### 4.2 声明式编译器

`ui_node → model 树`：复用 `factory_registry` + `model`，按 type 实例化控件、映射属性到 `set_xxx`、递归建父子、注入布局与绑定。控件库零改动。

### 4.3 布局引擎全量重构（替代硬编码坐标）

- 新增 `box`/`constraint`，两趟求解（measure 测量自然尺寸 + layout 分配 bounds）。

- 支持方向、主轴弹性权重、对齐、gap、min/max、百分比。

- 现有 anchor/h/v/grid/border 收敛为约束求解的 sugar，内部统一实现，避免一次性断链。

- 声明式布局节点驱动求解，输出 bounds 写回 `set_bounds`。

### 4.4 数据绑定（响应式）

轻量 `data_binding`：声明式节点声明状态依赖（`text="${state}"`）。状态源任意线程修改 → 标记 dirty → 后台重算受影响属性 → 回投主线程更新（局部重绘）。

### 4.5 主题管理

- 声明式 IR 颜色/间距属性支持主题令牌引用，替代散落硬编码色值。

- 编译器后台预计算 token→色值查表；运行时切换主题 → 广播失效 → 后台重算 → 回投主线程局部刷新。

- `window_theme`（自绘标题栏/无边框等）纳入 `ui_view` 外壳声明，与控件主题同源。

- 新增 `declarative/theme_tokens.h`、`theme_resolver.cpp`；修改 `theme_manager`/`scene` 增失效广播。

### 4.6 JS 通道

- 作为声明式的脚本能力层：事件回调、动画（tween）、样式更新、数据绑定既可用 C++ lambda 也可用 JS 表达式，统一进 IR 绑定声明。

- JS 求值后台化到 `thread_pool`，结果回投刷新，不阻塞主线程。

- 保留 `js_animation_bridge` 的动画/点击/style 能力，改以声明式绑定呈现。

- 边界：弃用浏览器 webui，**保留**内嵌 `js_context`。

### 4.7 无阻塞执行

- 主循环去忙等：`SDL_PollEvent` 忙轮询 → `SDL_WaitEventTimeout` + 信号驱动，空闲让出 CPU。

- HTML 解析 / ui\_node 编译 / 布局求解 / 资源加载 / JS 求值 → `thread_pool::submit()` / `submit_lightweight()`。

- 结果经 `window_context` 线程安全队列回投 `drain_events()` 统一消费。

### 4.8 双后端并行

`ui_renderer/ui_context/ui_device` 抽象与 backend(sdl2/rhi) 保持不变，声明式层不感知后端差异，同步支持并验证。

## 5. 改动范围

- **新增**：

  - `include/UI/declarative/`: ui\_node.h、ui\_view\.h、dsl.h、html\_semantic.h、data\_binding.h、compiler.h、theme\_tokens.h、js\_binding.h

  - `src/ui_core/declarative/`: 对应 .cpp

  - 布局：`include/UI/Window/layout/` 或重构 `layout.h`（box/constraint/flex）

- **修改**：

  - `window_manager.cpp`（主循环去忙等）

  - `window_context`（回投事件扩展）

  - `scene.h`（`add_view` 声明式挂载 + 主题失效广播）

  - `ui_html_loader`（语义解析）

  - `js_animation_bridge`（声明式绑定）

  - `theme_manager`（token 解析 + 广播）

- **不动**：backend(sdl2/rhi)、控件库、`ui_renderer` 抽象。

- **归档**：废弃命令式/旧 HTML 快照接口与遗留测试 → `old/`（按版本归类）。

## 6. 实施步骤

- **~~S0 主题令牌~~**~~（✅ 已交付）~~：IR 支持 token，后台 token 解析 + 主题切换失效广播。交付：`theme_tokens.h` + `theme_resolver.cpp`（`ui::declarative`），`resolve(token)`→`token_resolve{color,hit}`、未知令牌透明回退、主题切换订阅 `add_theme_listener`；`test_theme_tokens` 通过。

- **~~S1 声明式地基~~**~~（✅ 已交付，2026-09-03）~~：`ui_node`(IR) + `dsl.h`(builder) + `data_binding.h`(骨架) + `compiler.{h,cpp}`（`compile`/`materialize`），DSL 编译为现有控件树（label/button/container/panel/text\_input），支持 `${pal.xxx}` 颜色令牌与 `@{state}` 绑定求值、递归父子挂载并托管子 model 所有权；新增 `tests/ui/test_declarative_basic.cpp` 5 用例全过；控件库对外接口零改动。

- **~~S2 布局重构~~**~~（✅ 已交付，2026-09-03）~~：box/constraint 求解器全量重构，接入 IR 布局节点，替换硬编码布局，出布局单测（`layout.h` + `layout_solver.{h,cpp}`，`box_solver` 约束 + 两趟 measure/layout 求解，编译器 `set_bounds` 写回；`test_declarative_layout` 通过，并经历一轮审查修复 F1/W1-W4）。

- **实施状态（2026-09-03）**：本方案各阶段已全部落地交付 —— **S0 主题令牌** ✅、**S1 声明式地基** ✅、**S2 布局重构** ✅、**S3 无阻塞** ✅、**S4 HTML+JS** ✅、**S4.5 无边框外壳** ✅（在 S4 之外增设，`declarative/frameless_window`），**S5 收尾** ✅（本轮落实：文档同步 README/CONTEXT/CHANGELOG/开发手册 window\_ui/本方案；归档评估——旧坐标快照 HTML 机制经引用核查仍被 3 个遗留测试与 Widget 文档引用 → 保守保留记录「待迁移」，未归档以避免破坏构建；命令式控件库保留）。各阶段独立提交 S0→S1→S2→S3→S4→S4.5（分支 AI/neural\_network，含 S5 收尾到 ad8ee41），控件库对外接口零改动，双后端（SDL2/RHI）并行不变。

- **~~S3 无阻塞~~**~~（✅ 已交付，2026-09-03）~~：主循环去忙等（`SDL_WaitEventTimeout` 事件驱动）+ thread\_pool 异步链路（解析/编译/布局/资源/JS 求值）+ `post_to_ui` 事件回投 + `drain_ui_tasks` 统一消费，出异步单测（`declarative/async.{h,cpp}`；`test_declarative_async` 通过）。

- **~~S4 HTML+JS~~**~~（✅ 已交付，2026-09-03）~~：`load_scene` 由坐标快照升级为语义 HTML 解析，与 DSL/HTML 走同一 IR（`declarative/html_semantic.{h,cpp}`）；JS 声明式绑定（`declarative/js_binding.{h,cpp}`，`js:expr`）。

- **~~S4.5 无边框外壳~~**~~（✅ 新增阶段，2026-09-03）~~：窗口壳声明式工厂 `frame_spec`/`compile_frame`/`materialize_frame`（`declarative/frameless_window.{h,cpp}`）+ RHI 窗口属性补齐；`test_frameless_window` 通过。

- **~~S5 收尾~~**~~（✅ 已交付，2026-09-03）~~：双后端各跑验证、遗留代码归档评估、更新文档（README/CONTEXT/CHANGELOG/开发手册 window\_ui/本方案）。归档结论：旧坐标快照 HTML（`ui_html_loader/serializer` 等）仍被 3 个遗留测试与 Widget 文档引用，**保守保留记录「待迁移」**，未归档以避免破坏构建。

## 7. 测试计划

- 编译映射：DSL/HTML → IR → 控件树断言

- 布局：方向/权重/对齐/gap/约束/百分比单测（替代原 A10）

- 绑定：状态变更 → 属性更新断言

- 主题：token 解析 + 切换刷新断言

- 异步：耗时加载/JS 求值不阻塞主线程（mock）

- 双后端：sdl2 / rhi 各跑通过

- 回归：`test_window_ui` 中控件功能用例保留通过

## 8. 风险与回滚

- **风险**：布局重构影响面大（旧 layout 调用迁移）；异步引入线程安全与回投顺序问题；JS 求值后台化增加并发面。

- **缓解**：S2 布局引擎保留旧 anchor/h/v/grid 语义入口（内部改约束求解）；异步以 `window_context` 现成线程安全队列回投，避免自造并发；每阶段保编译+单测。

- **回滚**：每阶段独立提交，回归失败即回退该阶段。

