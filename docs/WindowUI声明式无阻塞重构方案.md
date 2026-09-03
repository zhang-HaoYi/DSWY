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

- HTML 仅是"坐标快照"而非声明式：`ui::html::load_scene` 产出硬编码 `x/y/width/height`（旧 `html/ui_html_loader.h`，README v3.10；**该机制已删除**，迁移至语义声明）。

- 布局为一次性堆叠求解：`layout.h` 的 `horizontal/vertical/grid/border/anchor` 均一次性 `apply` 改 bounds，无约束/权重/测量，绝对坐标硬编码。

- 无异步调度：`window_manager::process_events()` 用 `SDL_PollEvent` 主线程忙轮询，`update()`/`render_all()` 同步遍历渲染。

- 事件队列已线程安全（`window_context` 内 deque+mutex），但缺消费通道。

- 工厂化已具备挂载点：`factory_registry` 可按 `control_type` 实例化任意控件。

- 主题：`theme_manager` 单例 + `theme_palette`（Fluent/Material × Dark/Light）+ `window_theme`（窗口壳）+ 运行时切换，颜色已开始 token 化。

- JS 通道为**内嵌脚本引擎**（非浏览器）：`js_context` + 旧 `js_animation_bridge` 暴露 `set_style/animate/on_click/update_animations`，按 `#selector` 操作控件（旧桥已移除，改由 `js_binding` 声明式绑定）。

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

- 旧 `js_animation_bridge` 的动画/点击/style 能力已移除，改以声明式绑定（`js_binding`）呈现。

- 边界：弃用浏览器 webui，**保留**内嵌 `js_context`。

### 4.7 无阻塞执行

- 主循环去忙等：`SDL_PollEvent` 忙轮询 → `SDL_WaitEventTimeout` + 信号驱动，空闲让出 CPU。

- HTML 解析 / ui\_node 编译 / 布局求解 / 资源加载 / JS 求值 → `thread_pool::submit()` / `submit_lightweight()`。

- 结果经 `window_context` 线程安全队列回投 `drain_events()` 统一消费。

### 4.8 双后端并行

`ui_renderer/ui_context/ui_device` 抽象与 backend(sdl2/rhi) 保持不变，声明式层不感知后端差异，同步支持并验证。

### 4.9 无边框窗口（核心组件）

无标题栏（自绘无边框）窗口是库的核心能力——在无边框窗口上绘制 UI。现状痛点（勘察结论）：

- **调用分散**：需手动在 `ui_config` 拼齐 `borderless/custom_titlebar/opacity/fullscreen/resizable`，无强约束联动（`window_manager::create_window`）。

- **外壳交互自拼**：拖拽、双击最大化、边缘缩放、最小/最大/关闭全埋在 `scene::init_titlebar` + `window_titlebar::handle_event`，API 零散。

- **双后端不对等**：SDL 完整实现窗口属性，`rhi_ui_context` 为占位实现，无边框能力缺失。

- **壳与内容割裂**：窗口壳主题（`window_theme`）与控件栈分离，无声明式表达，缺统一入口。

重构方向：

- 收敛为**声明式、开箱即用的窗口壳声明**：`ui_view` 外壳声明（`frameless_window { titlebar, shadow, opacity, is_main }`），一次声明自动设 SDL 无边框、建自绘标题栏、接通拖拽/双击最大化/边缘缩放/最小最大关闭、双后端一致实现。

- 提供高内聚 `frameless_window` 工厂，缺省合理（默认 32px 标题栏、阴影、双击最大化），可覆盖。

- 壳与内容统一到同一棵声明式树（窗口壳 + 标题栏 + 内容控件），与主题令牌、无阻塞动画（壳淡入淡出）自然整合。

- 双后端按 RHI "就繁原则"逐后端实现无边框交互（DX 直接实现，GL soft/no-op 兜底），能力对齐。

> 落地：S4.5 交付 `declarative/frameless_window`（`frame_spec` 声明式工厂 + `rhi_ui_context` 窗口属性补齐），验收见 §9 T3。

### 4.10 RHI 着色器命名规范

着色器按后端拆分放置，名称规范化，便于 RHI 按后端选用：

- **位置**：具体后端渲染器目录下的 `shader/` 子目录（如 `backend/rhi/shader/`、`backend/sdl2/shader/`）。

- **命名**：`<着色器名称>_<着色器类型>_<具体后端>.hlsl`

  - 着色器名称：语义化命名，如 `SimpleVertexShader`。

  - 着色器类型：`VertexShader` / `FragmentShader`(像素) / `ComputeShader` / `GeometryShader` 等。

  - 具体后端：`dx12` / `opengl` / `sdl2` 等。

- **示例**：`SimpleVertexShader_VertexShader_dx12.hlsl`。

- 各后端持有各自实现（延续 RHI "就繁原则"），RHI 按当前后端选择对应着色器文件。

## 5. 改动范围

- **新增**：

  - `include/UI/declarative/`: ui\_node.h、ui\_view\.h、dsl.h、html\_semantic.h、data\_binding.h、compiler.h、theme\_tokens.h、js\_binding.h

  - `src/ui_core/declarative/`: 对应 .cpp

  - 布局：`include/UI/Window/layout/` 或重构 `layout.h`（box/constraint/flex）

- **修改**：

  - `window_manager.cpp`（主循环去忙等）

  - `window_context`（回投事件扩展）

  - `scene.h`（`add_view` 声明式挂载 + 主题失效广播）

  - `html_semantic`（语义解析）

  - `js_binding`（声明式绑定）

  - `theme_manager`（token 解析 + 广播）

- **不动**：backend(sdl2/rhi)、控件库、`ui_renderer` 抽象。

- **归档/移除**：废弃命令式/旧 HTML 快照接口与遗留测试 → 已删除（迁移至语义声明），命令式控件库保留。

## 6. 实施步骤

- **S0 主题令牌**：IR 支持 token，后台 token 解析 + 主题切换失效广播。

- **S1 声明式地基**：`ui_node` + DSL builder + 数据绑定骨架 + 声明式编译器（生成现有控件树），出基础单测。

- **S2 布局重构**：box/constraint 求解器全量重构，接入 IR 布局节点，替换硬编码布局，出布局单测。

- **S3 无阻塞**：主循环去忙等 + thread\_pool 异步链路（解析/编译/布局/资源/JS 求值）+ 事件回投，出异步单测。

- **S4 HTML+JS**：`load_scene` 升级语义解析，接 DSL/HTML 同一 IR；JS 声明式绑定。

- **S5 收尾**：双后端各跑验证、遗留代码归档、更新文档（README/CONTEXT/CHANGELOG/开发手册 window\_ui）。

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

## 9. 验收修补 T1–T3 状态（2026-09-03）

S0–S4.5 交付后，补齐「声明式 UI 真正上屏」「双后端资源析构安全」并落地交互式验收程序：

- **T1 声明式 view 视图**：新增 `declarative/view`（`ui::declarative::view`）——编译完成的 `ui_node` 挂载到 scene 可视、`relayout(viewport)` 复用 box\_solver 重算回填 bounds、窗口 resize 自动重排、`content_viewport` 扣除自绘标题栏高（代码层抹除占画布）、scene 钩子 + `lifetime_token` 防悬垂、`unmount()`；compiler `compile` 增可选 `node_control_list` 快照出口、`window_titlebar::height()`。==交付==（`test_window_ui_declarative` 17 用）。

- **T2 sdl2 资源析构安全**：`sdl2_context` `m_owns_renderer` 消 renderer 二次释放、`sdl2_device` 捕获共享 stats 消 device 悬垂、`window_context` 先 reset scene 再 shutdown、`set_borderless` owns 守卫 + re-init 不泄漏。==交付==（`test_sdl2_destructor_safety`，未注册 CTest）。

- **T3 window\_ui\_demo 验收程序**：`tests/ui/window_ui_demo.cpp` + CMake 目标，终端选后端（SDL2/OpenGL/DX12），端到端体现 view+布局+resize 重排+标题栏抹除+frameless+控件+主题令牌+T 键切换+async 回投+数据绑定+干净退出。==交付==（SDL2 进主循环、OpenGL 干净退出(0)、DX12 见遗留优雅退出）。

- **遗留（重要）**：① **DX12 后端 UI 覆盖层仍为 OpenGL 实现**——`rhi_ui_context`/`rhi_ui_renderer` 依赖 OpenGL 上下文、DX12 窗口无 GL 上下文 → 无法真正渲染 UI；demo 的 DX12 分支用 SEH 检测到该限制后**优雅提示并干净退出（不崩溃）**，**不作为 DX12 UI 渲染验收**，真正的 DX12 UI 渲染器/覆盖层改造留待后续，避免误判 DX12 已支持 UI 渲染；② 无害尾端崩溃：进程收尾时线程池访问早析构日志管理所致（最末端静态析构），已明确不改。

