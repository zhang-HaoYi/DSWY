# Window UI 模块开发手册

> **版本**: v4.11.3 | **最后更新**: 2026-09-12 | **状态**: 生产就绪

## 概述

Window UI 是一个**无外部GUI框架依赖**的纯C++窗口化UI系统，支持多窗口、多主题、多后端。通过RHI抽象层同时支持SDL2和DirectX 12渲染后端。完全由自定义控件体系和事件驱动架构构成。

**核心特性**:
- 多窗口支持，每个窗口独立Scene
- 自定义控件体系，23个内置控件类（含Sidebar侧边栏、Dock停靠系统）
- **窗口自适应拉伸布局引擎**：5种 stretch_mode（manual/fill/fill_h/fill_v/anchor），resize时自动重排控件
- 可插拔后端（SDL2 / DX12）
- 内置Fluent主题 + Material主题 + Catppuccin主题 + Solarized主题
- variant-based事件系统（type-safe，零union）
- 字符度量抽象层（`text_metrics`），消除硬编码字符宽度
- 事件转换器抽象（`event_converter`），解耦平台事件
- Mock渲染器（`mock_renderer`），支持无窗口控件单元测试
- P3-4 TAB焦点导航 + P3-5 子控件遍历接口
- **动画引擎**：easing缓动函数、tween补间对象、animation_manager，按需创建零开销
- **Dock停靠系统**：可拖拽停靠面板、4方向停靠区域、浮动窗口、JSON布局持久化
- **HTML文本化布局保存/加载器**：控件树 ↔ HTML 双向转换，支持容器子控件嵌套序列化
- **声明式地基（S1）**：声明式节点 IR `ui_node` + 代码内联 DSL（`dsl::node()` 链式/嵌套）+ 数据绑定骨架 + 声明式编译器（`compile`/`materialize`），将声明树编译为现有控件树，支持主题令牌 `${pal.primary}` 与数据绑定 `@{state}`
- **声明式布局引擎（S2）**：约束驱动 + 两趟（measure + layout）求解的 flex 布局——`layout_descriptor`（row/column、主/次轴对齐、gap/padding、flex 权重、min/max、百分比）+ `box_solver` 纯函数求解「节点→bounds」映射，编译器 `set_bounds` 写回控件，替代绝对坐标硬编码；未声明布局节点保留绝对坐标
- **无阻塞异步（S3）**：`declarative/async`——后台线程池调度（解析/编译/布局，复用 `box_solver` 纯函数）+ `post_to_ui` 线程安全回投 + `drain_ui_tasks` UI 线程统一消费 + `mount_view`/`mount_async`；`window_manager`/`window_context` 主循环去忙等（事件驱动，非忙轮询）
- **HTML 语义声明 + JS 声明式绑定（S4）**：`declarative/html_semantic` 把语义 HTML（`<column>/<row>/<button>/<label>/...`）解析为 `ui_node` 声明树，与代码内联 DSL 走同一 IR/同一编译器+`box_solver`（殊途同归）；`declarative/js_binding` 提供 `js:expr` 声明式 JS 绑定（`bind`/`bind_shared`）
- **无边框外壳（S4.5）**：`declarative/frameless_window`——`frame_spec`（无边框/自绘标题栏/最小最大化/透明度/尺寸约束）声明式工厂 `compile_frame`/`materialize_frame` 直接生成窗口壳，RHI 窗口属性补齐
- **声明式 view 视图 + 验收修补（T1–T3）**：`declarative/view`（`ui::declarative::view`）把编译完成的声明式 `ui_node` 挂载到 scene 可视、`relayout(viewport)` 复用 box_solver 重算回填 bounds、窗口 resize 自动重排、`content_viewport` 扣除自绘标题栏高（代码层抹除占画布）、`lifetime_token` 防 scene 先析构悬垂；sdl2 资源析构安全（`m_owns_renderer` 消二次释放、device 悬垂消除）；`window_ui_demo` 交互式验收程序（命令行参数/非阻塞菜单选后端；SDL2/OpenGL/DX12 三后端均可出图，DX12 走 RHI-only 原生 HLSL——里程碑A）

**典型用途**: IDE、游戏编辑器、数据可视化面板、工具应用等。

## 目录结构

```
include/UI/Window/
├── core/                        # 核心抽象层 (11个头文件)
│   ├── ui_types.h               # 类型定义: color, rect, ui_config, 27 control_types
│   ├── ui_event.h               # variant-based事件系统: ui_event_data, ui_event
│   ├── ui_renderer.h            # 渲染器抽象: ui_renderer
│   ├── ui_context.h             # 上下文抽象: ui_context
│   ├── ui_device.h              # 设备抽象: ui_device
│   ├── ui_core.h                # 核心初始化
│   ├── style.h                  # 样式定义: control_style
│   ├── font_manager.h           # 字体管理器: 单例
│   ├── text_metrics.h           # 字符度量抽象层: 消除硬编码宽度
│   ├── event_converter.h        # 事件转换器接口: 解耦平台事件
│   ├── animation.h              # 动画引擎: easing + tween + animation_manager
│   └── mock_renderer.h          # Mock渲染器: 无窗口单元测试
│
├── control/                     # 控件层 (核心重构 v3.0)
│   ├── base.h                   # 控件基类: control_base (Mixin 组合模式)
│   ├── mixin/                   # 职责拆分 Mixin (6个独立模块)
│   │   ├── property_mixin.h     # 基础属性: text/name/bounds/visible/enabled/state
│   │   ├── style_mixin.h        # 样式管理: color/border
│   │   ├── layout_mixin.h       # 布局响应: stretch_mode/anchor/on_parent_resize
│   │   ├── event_handler.h      # 事件处理: mouse/key/hit_test
│   │   ├── hierarchy_mixin.h    # 层级结构: children
│   │   ├── animation_mixin.h    # 动画系统: animation_manager (按需创建)
│   │   └── mixin_entry.h        # Mixin 统一入口
│   ├── model.h                  # 控件模型: factory_registry, model代理
│   ├── text_input.h             # 文本输入控件
│   ├── clipboard.h              # 剪贴板操作
│   └── file_dialog.h            # 文件对话框
│
├── control/model/               # 内置控件 (20个头文件，23个控件类)
│   ├── button.h                 # 按钮
│   ├── label.h                  # 标签
│   ├── text_display.h           # 文本展示（支持自动换行）
│   ├── text_editor.h            # 文本编辑器（查找替换/自动缩进/括号匹配/多光标/代码片段/小地图）
│   ├── panel.h                  # 面板（支持折叠 + 子控件管理）+ split_panel 分隔面板
│   ├── sidebar.h                # 现代侧边栏（多级嵌套导航/搜索/拖拽/折叠为图标）
│   ├── context_menu.h           # 上下文菜单
│   ├── popup.h                  # 弹出窗口
│   ├── toolbar.h                # 工具栏 + status_bar 状态栏
│   ├── checkbox.h               # 复选框
│   ├── slider.h                 # 滑动条
│   ├── progress_bar.h           # 进度条
│   ├── dropdown.h               # 下拉菜单
│   ├── image.h                  # 图片
│   ├── scroll_list.h            # 滚动列表
│   ├── container.h              # 容器
│   ├── layout.h                 # 布局管理器
│   ├── i18n_label.h             # 国际化标签 + i18n_button 国际化按钮
│   ├── dock_system.h            # Dock停靠系统（可拖拽面板/4方向停靠/浮动窗口）
│   └── dock_layout.h            # 布局持久化（JSON格式存储/恢复/自动保存）
│
├── adapter/                     # 窗口适配器层 (3个头文件)
│   ├── ui_window_adapter.h      # 适配器接口
│   ├── sdl2_window_adapter.h    # SDL2适配器
│   └── dx12_window_adapter.h    # DX12适配器
│
├── backend/                     # 后端层
│   ├── backend_registry.h       # 后端注册中心
│   ├── sdl2/                    # SDL2后端 (8个头文件)
│   └── rhi/                     # RHI后端 (5个头文件)
│
├── utils/                       # 工具类 (3个头文件)
│   ├── color.h                  # 颜色工具
│   ├── geometry.h               # 几何工具
│   └── event_converter.h        # 工具级事件转换器
│
├── theme.h                      # 主题系统
├── scene.h                      # 场景管理
├── window_manager.h             # 窗口管理器
├── window_context.h             # 窗口上下文
├── window_titlebar.h            # 自定义标题栏
└── window_id.h                  # 窗口ID定义
```

**文件总计**: 70个头文件 (+7 mixin) | **控件类数**: 21个 | **control_type枚举**: 26个

## 手册目录

| 章节 | 文件 | 内容 |
|------|------|------|
| 01 | [architecture_and_design.md](01_architecture_and_design.md) | 架构与设计原则 |
| 02 | [lifecycle_and_state.md](02_lifecycle_and_state.md) | 生命周期与状态管理 |
| 03 | [api_core_abstractions.md](03_api_core_abstractions.md) | 核心抽象 API |
| 04 | [api_multi_window_scene_controls.md](04_api_multi_window_scene_controls.md) | 多窗口、Scene 与控件 API |
| 05 | [api_builtin_controls.md](05_api_builtin_controls.md) | 内置控件 API |
| 06 | [animation_engine.md](06_animation_engine.md) | 动画引擎 |
| 06 | [api_theme_adapter_backend.md](06_api_theme_adapter_backend.md) | 主题、适配器与后端 |
| 07 | [advanced_guides.md](07_advanced_guides.md) | 高级使用指南 |
| 08 | [anti_patterns.md](08_anti_patterns.md) | 反模式与最佳实践 |
| 09 | [html_layout.md](09_html_layout.md) | 旧坐标快照 HTML 机制（已移除，改用语义声明 `html_semantic`，详见 10 declarative） |
| 10 | [declarative.md](10_declarative.md) | 声明式重构：ui_node IR / DSL / 数据绑定 / 编译器 / 布局引擎 + 无阻塞异步 + HTML 语义 + JS 绑定 + 无边框外壳（S0+S1+S2+S3+S4+S4.5） |

## 构建配置

```cmake
# 主库（不含渲染后端）
add_library(mylib_ui STATIC)
target_link_libraries(mylib_ui PUBLIC mylib_thread nlohmann_json SDL2)

# RHI渲染后端（可选）
option(MYLIB_ENABLE_RHI "Enable RHI rendering backend" OFF)
if(MYLIB_ENABLE_RHI)
    add_library(mylib_ui_rhi STATIC)
    target_link_libraries(mylib_ui_rhi PUBLIC mylib_rhi mylib_ui)
endif()
```

## 内置主题

| 主题 | 配色风格 | 适用场景 |
|------|----------|----------|
| **Fluent** | Windows 11 Fluent Design | 桌面应用 |
| **Material** | Google Material Design | 跨平台应用 |
| **Catppuccin** | Catppuccin Mocha | 开发工具 |
| **Solarized** | Solarized Dark/Light | 终端工具 |

```cpp
theme_manager::get().toggle_light_dark();   // 切换明暗主题
theme_manager::get().set_active("Fluent");  // 切换到指定主题
```

## 快速开始

```cpp
#include <UI/Window/scene.h>
#include <UI/Window/window_manager.h>
#include <UI/Window/control/base.h>
#include <UI/Window/control/model/button.h>
#include <UI/Window/control/model/panel.h>

// 创建窗口
auto* wm = window_manager::instance();
auto ctx = wm->create_window("My App", 1280, 720);

// 获取scene并添加控件
auto& scene = ctx->scene();
auto btn = model::create<button>();
btn->set_text("Click Me");
btn->on_click([](){ /* ... */ });
scene.add_control_model(btn);

auto pnl = model::create<panel>();
pnl->set_text("Settings");
pnl->set_collapsible(true);
pnl->add_child(model::create<label>());
scene.add_control_model(pnl);

// 主循环
while (running) {
    wm->process_events();
    wm->update(dt);
    wm->render_all();
}
```

## 测试

```bash
# 运行Window UI单元测试（含Mock渲染器测试，无需窗口）
./test_window_ui

# 运行主题一致性测试
./test_theme

# 运行控件可视化测试（需要窗口）
./test_theme_window
```
> 注：旧坐标快照 HTML 测试（`test_ui_html_layout` / `test_ui_html_visual` / `test_ui_html_js_animation`）已随旧机制移除，由 `test_html_semantic` 取代。

**测试覆盖**:
- `test_window_ui` (Mock渲染器无窗口测试): 91/91 通过（含11项布局拉伸引擎测试）
- `test_theme` (主题API一致性测试): 40/40 通过（含14项控件API一致性校验）
- `test_theme_window` (控件可视化渲染测试): 多场景
- `test_ui_widget_tree` (统一控件树解析/序列化/目标推断): 通过
- `test_declarative_basic` (声明式地基：DSL 建树 / 编译映射 / token 颜色 / 绑定 / scene 挂载): 9/9 通过
- `test_declarative_layout` (声明式布局引擎：flex 弹性 / gap/margin / 对齐 / 百分比与 min-max / 嵌套 / 编译器写回 bounds): 10/10 通过
- `test_theme_tokens` (主题令牌：`${pal.xxx}` 解析 / 未命中回退 / 切换监听刷新): 7/7 通过
- `test_declarative_async` (无阻塞异步：post / post_to_ui / drain / mount_view / 主循环去忙等): 通过
- `test_html_semantic` (HTML 语义声明 + JS 绑定，与 DSL 同 IR): 通过
- `test_frameless_window` (无边框外壳 frame_spec 声明式工厂 + RHI 窗口属性): 通过
- `test_window_ui_declarative` (声明式 view 视图：挂载 scene / relayout 重算回填 / resize 重排 / 标题栏抹除 / lifetime_token / unmount): 17/17 通过
- `test_sdl2_destructor_safety` (sdl2 资源析构安全：命令行真后端 init+shutdown 集成验证，未注册 CTest): 通过
- `window_ui_demo` (交互式验收程序：命令行参数优先选后端 SDL2/OpenGL/DX12（`1|2|3`、`--backend=N`、`--sdl2/--gl/--dx12`），无参数时弹非阻塞菜单（5 秒超时默认 SDL2，ESC 取消）；三后端均进入交互主循环、ESC/关闭窗口干净退出。DX12 已走 RHI-only 原生 HLSL 出图（里程碑A），不再需要 SEH 兜底): 手动验收

## 版本历史

| 版本 | 日期 | 主要变更 |
|------|------|----------|
| **v4.11.3** | 2026-09-12 | **内置 `canvas` 控件 + `sw_framebuffer` 公共工具**：新增 `control/canvas.h`（`control_type::canvas` 位于 `custom` 前，scene 自动注册工厂；`custom` 标记为「实验槽位」）——纯回调无虚基类，两模式同实例互斥（software 优先 `_war` 告警）：模式 A `set_paint(ui_renderer*, rect, float)` 直通零开销、模式 B `enable_software_buffer()` + `set_software_paint(sw_framebuffer&, rect, float)` canvas 托管纹理生命周期（仅尺寸变化重建+脏标记上传）；钩子 set_on_event/set_on_attach/set_on_resize，set_device 缺省从 font_manager 取；语义约定四条（rect 逻辑像素 / framebuffer=content 1:1 / 标准 alpha 混合 / 显式 size 或 stretch + 回调悬垂由调用者负责）；新增 `control/sw_framebuffer.h`（纯 CPU RGBA + 绘图原语）；examples/大庚剑阵改用双内置 canvas（动画层 B + HUD 文字层 A），sword_canvas 改普通类 sword_painter；05 章手册新增 canvas 章节；SDL2 与 GL 冒烟通过 |
| **v4.11.2** | 2026-09-12 | **render_backend 分发 + 平台适配器工厂钩子**：`ui_config`（core/ui_types.h）/`frameless_spec`（declarative/frameless_window.h）新增 `render_backend`（`ui_backend_type`，缺省 sdl2），`make_ui_config` 直映；`window_manager` 新增 `set_platform_adapter_factory()/has_platform_adapter_factory()`——create_window 按 render_backend 分发，SDL2 为内置缺省路径，opengl/directx12 等由后端模块注册工厂后启用，未注册时告警回退 SDL2（解耦 ui_core 与 GLEW/HLSL 实现）；`ui_rhi` 静态注册器注册 opengl 适配器工厂，`opengl_window_adapter::shutdown` 补齐 owns_window=true 销毁原生窗口语义；examples/大庚剑阵 `--gl`/`--opengl` 切 GL 后端（WHOLE_ARCHIVE 链接 mylib_ui_rhi）；06 章手册补充 render_backend 分发机制、工厂钩子与 frameless_spec 用法 |
| **v4.11.1** | 2026-09-12 | **GL/RHI 窗口缩放响应 + 文本基线修复**：`rhi_ui_context::set_size` 由头文件内联改 cpp 实现——外部 SDL 窗口存在时同步 `SDL_SetWindowSize`，尺寸实际变化回投 `SDL_WINDOWEVENT_RESIZED` → window_manager 路由 → `window_context::on_resize` → 场景重排（对齐 SDL2 后端，修复自绘标题栏边缘拖拽缩放只改投影、OS 窗口不动）；`rhi_ui_renderer::draw_text` 标准/SDF 路径统一 `y = p.y + ascent`（p 为文本顶部）修复 GL 文本整体上飘；06 章手册补充 `set_size` SDL 同步语义与 `draw_text` 基线定位约定；根目录新增 `DX12_已知缺损问题.md` |
| **v4.11.0** | 2026-09-11 | **DX12 UI 出图链路接通（里程碑A）+ demo 重构**：DX12 从 RHI-only 不出图到真正渲染 UI——反射式图形根签名（VS+PS 合并反射→根常量 b0 + SRV 表 t0 + 静态采样器 s0）、输入布局按 VS 反射语义匹配、`dx12_texture` 懒建 SRV + 真实 `upload_data()`、回缓冲 COMMON→PRESENT 状态机、`begin/end_ui_render_pass`、`rhi_ui_renderer` 全面守卫裸 GL + DX 批次纹理去 GL 化 + `flush_batch_rhi` 接通 DX 录制、字体图集纹理路径仅 DX12 启用（GL 行为逐行等价不变）。`window_ui_demo`：命令行参数/非阻塞菜单选后端、删 SEH 兜底、交互主循环（ESC/关窗退出）。**遗留**：DX12 下 SDF 圆角矩形/SDF 文本降级几何三角化；scissor 仅维护栈未下发；每批次 submit_and_wait（正确性优先）；图集增长旧句柄可能悬空（回退白纹理不崩溃） |
| **v4.10.0** | 2026-09-03 | **声明式重构验收修补 T1–T3**：`declarative/view` 声明式 view 视图（挂载 scene + `relayout(viewport)` 复用 box_solver 重算回填 bounds + resize 自动重排 + `content_viewport` 扣除自绘标题栏高抹除占画布 + scene 钩子 + `lifetime_token` 防悬垂 + `unmount()`），compiler 增 `node_control_list` 快照出口、`window_titlebar::height()`；sdl2 资源析构安全（`sdl2_context` m_owns_renderer 消 renderer 二次释放、`sdl2_device` 捕获共享 stats 消 device 悬垂、window_context 先 reset scene 再 shutdown、set_borderless owns 守卫）；`window_ui_demo` 交互式验收程序（终端选后端 SDL2/OpenGL/DX12，体现 view+布局+resize+标题栏抹除+frameless+控件+主题令牌+T键+async 回投+数据绑定+干净退出）；新增 `test_window_ui_declarative` / `test_sdl2_destructor_safety` / `window_ui_demo`。**遗留**：DX12 后端 UI 覆盖层仍为 OpenGL 实现（不作为 DX12 UI 渲染验收，demo DX12 分支 SEH 优雅退出）；尾端线程池访问早析构日志的无害静态析构崩溃不改 |
| **v4.9.0** | 2026-09-03 | **声明式重构 S3+S4+S4.5+S5**：无阻塞异步（`declarative/async`——后台调度+`post_to_ui` 回投+`drain_ui_tasks` 消费+`mount_view`/`mount_async`，主循环去忙等）；HTML 语义声明（`declarative/html_semantic`，语义 HTML→`ui_node` 与代码 DSL 同 IR）+ JS 声明式绑定（`declarative/js_binding`，`js:expr`）；无边框外壳（`declarative/frameless_window`——`frame_spec` 声明式工厂 + RHI 窗口属性补齐）；S5 归档：**旧坐标快照 HTML 机制（`ui_html_loader/serializer`、`js_animation_bridge` 及 test_ui_html_*）已移除**（迁移至语义声明）；新增 `test_html_semantic`；控件库对外接口零改动 |
| **v4.8.0** | 2026-09-03 | **声明式重构 S2「布局引擎」**：新增 `include/UI/declarative/layout.h` + `layout_solver.{h,cpp}`——`layout_descriptor`（容器 flex 方向/主次轴对齐/gap/padding/flex 权重/min-max/百分比 + 叶子尺寸/弹性/margin/align_self）+ `box_solver` 两趟（measure + layout）纯函数求解「节点→bounds」映射；`ui_node.layout_slot` 扩展进 `desc`；编译器 `compile`/`compile_node` 先 `box_solver::solve` 再对声明布局节点 `set_bounds` 写回（未声明保留绝对坐标）；`test_declarative_layout` 10/10 通过；控件库对外接口零改动 |
| **v4.7.0** | 2026-09-03 | **声明式重构 S1「声明式地基」**：新增 `include/UI/declarative/`——`ui_node`(IR)、`dsl.h`(代码内联 builder)、`data_binding.h`(骨架)、`compiler.{h,cpp}`（`compile`/`materialize`），DSL 编译为现有控件树（label/button/container/panel/text_input），支持 `${pal.xxx}` 主题令牌与 `@{state}` 数据绑定求值、递归父子挂载；`test_declarative_basic` 5/5 通过；控件库对外接口零改动 |
| **v4.6.0** | 2026-07-13 | **HTML 文本化布局保存/加载器**: `ui::html` 桥接层, 控件树 ↔ HTML 双向转换, 容器子控件嵌套序列化, 样式同步机制, 自绘制标题栏可视化测试, 13/13 单元测试通过 |
| **v4.5.0** | 2026-07-09 | **Dock停靠系统**: dock_system可拖拽面板(4方向停靠+浮动窗口), dock_layout JSON布局持久化(自动保存/多方案); 23个内置控件类 |
| **v4.4.0** | 2026-07-02 | **control_base 职责拆分**: Mixin 组合模式重构, 6个独立职责模块(property/style/layout/event/hierarchy/animation), 单一职责原则, 向后兼容, 编译测试通过 |
| **v4.3.0** | 2026-06-27 | **动画引擎**: easing缓动函数(6种), tween补间(float/color/point/rect), animation_manager, control_base可选集成, 6项引导式测试 |
| **v4.2.0** | 2026-06-23 | **窗口自适应拉伸布局引擎**: stretch_mode枚举(maunual/fill/fill_h/fill_v/anchor), control_base::on_parent_resize虚方法, container::layout_children递归传播, scene::on_resize触发布局, window_context resize事件拦截, panel子控件布局通知, split_panel比例模式(比例保持+向后兼容), 11项A10测试 |
| **v4.1.0** | 2026-06-18 | **文档全量同步**: 控件API文档匹配实际代码, 主题调色板更新为MD3体系, 修正控件映射表(radio_button移除, status_bar/i18n_button合并说明), text_editor API全量重写, 全篇交叉引用一致性修复 |
| **v4.0** | 2026-06-17 | **架构升级**: text_metrics字符度量抽象层, event_converter事件转换器, mock_renderer无窗口测试, P3-4焦点导航, P3-5子控件遍历, P3-1 text_editor 6项功能, sidebar侧边栏控件, panel折叠+子控件管理 |
| **v3.4** | 2026-06-16 | P0-P3审查修复: Phase B崩溃/clipboard安全/SDL_TEXTINPUT路由/Unicode/渲染顺序/静态析构/边框重建 |
| **v3.0** | 2026-06-15 | 统一架构: ui_control→control_base, 主题系统, 后端注册, model/control_base重构 |
| **v2.0** | 2026-06-14 | 重写: 消除SDL耦合, 自定义控件体系, 事件驱动架构 |
| **v1.0** | 2026-06-13 | 初始版本: 基于SDL2_ttf的简单UI |
