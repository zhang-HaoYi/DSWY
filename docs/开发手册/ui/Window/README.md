# Window UI 分支开发手册

> 适用范围：My_lib/include/UI/Window/ 与 My_lib/src/UI/core/、My_lib/src/UI/rhi/、My_lib/src/UI/sdl2/
> 模块总数：91 个头文件、91 本模块手册，覆盖窗口壳、控件体系、渲染后端与工具函数四层。
> 手册拆分方案：手册树与 include/UI/Window/ 目录同构，一个头文件对应一本同名 .md（实现 .cpp 并入同名手册并在头部注明路径），导航见 §2.3。

## 目录

- [1 这个分支是什么](#1-这个分支是什么)
- [2 文件清单与归属](#2-文件清单与归属)
- [3 文件引入方式](#3-文件引入方式)
- [4 公共约定](#4-公共约定)
- [5 最小开始](#5-最小开始)
- [6 模块分工速查](#6-模块分工速查)
- [7 依赖与平台](#7-依赖与平台)
- [8 手册使用建议](#8-手册使用建议)

## 1 这个分支是什么

Window UI 分支为 My_lib 提供一套跨后端的窗口界面层，职责分四块：

1. 窗口壳与多窗口管理：窗口创建、事件路由、标题栏、关闭与尺寸协商（window_manager、window_context、window_titlebar、window_id）。
2. 控件体系：控件基类、mixin 组合、26 个具体控件与布局系统（control/）。
3. 主题与样式：全局主题、窗口壳主题、样式解析与文本度量（theme、window_theme、core/style、core/text_metrics）。
4. 渲染后端与平台适配：RHI 与 SDL2 两套后端实现，OpenGL、SDL2、DX12 三类窗口适配器（backend/、adapter/）。

各模块共同遵守的硬约定：

| 约定 | 说明 |
|---|---|
| 目录同构 | 手册树镜像 include/UI/Window/，子目录手册进同名子目录 |
| 一头文件一手册 | 无配套 .cpp 的模块照常成册并在头部注明 header-only |
| 源码为唯一事实 | 描述优先级为实现 .cpp > 头文件声明 > 注释；源码内 README 仅作背景 |
| 路径自仓库根 | 手册内路径写作 `include/UI/Window/...` 形式 |
| 后端可插拔 | 后端经 backend_registry 注册，注册单元依赖链接期 WHOLE_ARCHIVE 保留 |
| 自动省略与气泡 | 与 Terminal 侧共用 [../Widget/text_policy.md](../Widget/text_policy.md)，默认 ASCII 三点 "..."，450ms 静止显示全文，移动即隐藏，窗口边界钳制 |
| 失败语义按后端区分 | SDL2 后端失败抛 ui_error，RHI 后端失败多返回 nullptr，跨后端代码两种都要处理 |

## 2 文件清单与归属

### 2.1 对外头文件

根层（include/UI/Window/）：

| 相对路径 | 归属模块 | 作用 |
|---|---|---|
| include/UI/Window/window_id.h | [window_id.md](window_id.md) | 窗口标识类型与分配 |
| include/UI/Window/window_context.h | [window_context.md](window_context.md) | 单窗口上下文，持有控件根与事件分发 |
| include/UI/Window/window_manager.h | [window_manager.md](window_manager.md) | 多窗口注册、事件路由与生命周期 |
| include/UI/Window/window_theme.h | [window_theme.md](window_theme.md) | 窗口壳主题（无边框、阴影、透明度、标题栏） |
| include/UI/Window/window_titlebar.h | [window_titlebar.md](window_titlebar.md) | 自绘标题栏、拖拽移动与边缘缩放 |
| include/UI/Window/theme.h | [theme.md](theme.md) | 全局主题系统（theme_manager 与调色板） |
| include/UI/Window/scene.h | [scene.md](scene.md) | 场景：控件树的布局、渲染与命中 |
| include/UI/Window/control.h | [control.md](control.md) | 控件层聚合入口 |

core/（include/UI/Window/core/）：

| 相对路径 | 归属模块 | 作用 |
|---|---|---|
| core/ui_core.h | [core/ui_core.md](core/ui_core.md) | 聚合头、版本宏、NOMINMAX 约定 |
| core/ui_types.h | [core/ui_types.md](core/ui_types.md) | color、point、size、rect 基础类型 |
| core/ui_event.h | [core/ui_event.md](core/ui_event.md) | ui_event 变体事件与工厂 |
| core/ui_renderer.h | [core/ui_renderer.md](core/ui_renderer.md) | 渲染器抽象接口 |
| core/ui_device.h | [core/ui_device.md](core/ui_device.md) | 设备抽象接口（纹理、字体创建） |
| core/ui_context.h | [core/ui_context.md](core/ui_context.md) | 上下文抽象接口（帧循环、事件、窗口属性） |
| core/font_manager.h | [core/font_manager.md](core/font_manager.md) | 字体管理、缓存与平台字体映射 |
| core/text_metrics.h | [core/text_metrics.md](core/text_metrics.md) | 文本度量、折行与对齐 |
| core/style.h | [core/style.md](core/style.md) | 样式结构与主题默认值 |
| core/animation.h | [core/animation.md](core/animation.md) | 补间、缓动与动画管理器 |
| core/mock_renderer.h | [core/mock_renderer.md](core/mock_renderer.md) | 测试用录制渲染器 |
| core/event_converter.h | [core/event_converter.md](core/event_converter.md) | 事件转换器抽象基类 |

control/（include/UI/Window/control/）：

| 相对路径 | 归属模块 | 作用 |
|---|---|---|
| control/base.h | [control/base.md](control/base.md) | 控件基类 control |
| control/model.h | [control/model.md](control/model.md) | 控件模型聚合头 |
| control/text_input.h | [control/text_input.md](control/text_input.md) | 单行文本输入 |
| control/canvas.h | [control/canvas.md](control/canvas.md) | 画布控件 |
| control/sw_framebuffer.h | [control/sw_framebuffer.md](control/sw_framebuffer.md) | 软件帧缓冲控件 |
| control/clipboard.h | [control/clipboard.md](control/clipboard.md) | 剪贴板 |
| control/file_dialog.h | [control/file_dialog.md](control/file_dialog.md) | 文件对话框 |

control/mixin/（include/UI/Window/control/mixin/）：

| 相对路径 | 归属模块 | 作用 |
|---|---|---|
| control/mixin/mixin_entry.h | [control/mixin/mixin_entry.md](control/mixin/mixin_entry.md) | mixin 组合入口 |
| control/mixin/property_mixin.h | [control/mixin/property_mixin.md](control/mixin/property_mixin.md) | 通用属性存储 |
| control/mixin/style_mixin.h | [control/mixin/style_mixin.md](control/mixin/style_mixin.md) | 样式混入 |
| control/mixin/layout_mixin.h | [control/mixin/layout_mixin.md](control/mixin/layout_mixin.md) | 布局混入 |
| control/mixin/event_handler.h | [control/mixin/event_handler.md](control/mixin/event_handler.md) | 事件处理混入 |
| control/mixin/hierarchy_mixin.h | [control/mixin/hierarchy_mixin.md](control/mixin/hierarchy_mixin.md) | 父子层级混入 |
| control/mixin/animation_mixin.h | [control/mixin/animation_mixin.md](control/mixin/animation_mixin.md) | 动画混入 |

control/model/（include/UI/Window/control/model/，28 个控件）：

| 相对路径 | 归属模块 | 作用 |
|---|---|---|
| control/model/button.h | [control/model/button.md](control/model/button.md) | 按钮 |
| control/model/label.h | [control/model/label.md](control/model/label.md) | 文本标签 |
| control/model/i18n_label.h | [control/model/i18n_label.md](control/model/i18n_label.md) | 国际化标签 |
| control/model/checkbox.h | [control/model/checkbox.md](control/model/checkbox.md) | 复选框 |
| control/model/progress_bar.h | [control/model/progress_bar.md](control/model/progress_bar.md) | 进度条 |
| control/model/slider.h | [control/model/slider.md](control/model/slider.md) | 滑块 |
| control/model/container.h | [control/model/container.md](control/model/container.md) | 容器 |
| control/model/layout.h | [control/model/layout.md](control/model/layout.md) | 布局器 |
| control/model/panel.h | [control/model/panel.md](control/model/panel.md) | 面板 |
| control/model/popup.h | [control/model/popup.md](control/model/popup.md) | 弹出层 |
| control/model/toolbar.h | [control/model/toolbar.md](control/model/toolbar.md) | 工具栏 |
| control/model/scroll_list.h | [control/model/scroll_list.md](control/model/scroll_list.md) | 滚动列表 |
| control/model/context_menu.h | [control/model/context_menu.md](control/model/context_menu.md) | 右键菜单 |
| control/model/image.h | [control/model/image.md](control/model/image.md) | 图片控件 |
| control/model/dropdown.h | [control/model/dropdown.md](control/model/dropdown.md) | 下拉选择 |
| control/model/text_display.h | [control/model/text_display.md](control/model/text_display.md) | 多行文本显示 |
| control/model/console_output.h | [control/model/console_output.md](control/model/console_output.md) | 控制台输出 |
| control/model/text_editor.h | [control/model/text_editor.md](control/model/text_editor.md) | 文本编辑器 |
| control/model/color_picker.h | [control/model/color_picker.md](control/model/color_picker.md) | 取色器 |
| control/model/image_popup.h | [control/model/image_popup.md](control/model/image_popup.md) | 图片弹窗 |
| control/model/dock_layout.h | [control/model/dock_layout.md](control/model/dock_layout.md) | 停靠布局 |
| control/model/dock_system.h | [control/model/dock_system.md](control/model/dock_system.md) | 停靠系统 |
| control/model/tree_view.h | [control/model/tree_view.md](control/model/tree_view.md) | 树视图 |
| control/model/markdown_renderer.h | [control/model/markdown_renderer.md](control/model/markdown_renderer.md) | Markdown 渲染 |
| control/model/code_renderer.h | [control/model/code_renderer.md](control/model/code_renderer.md) | 代码渲染 |
| control/model/sidebar.h | [control/model/sidebar.md](control/model/sidebar.md) | 侧边栏（Tab/分区/搜索/折叠） |
| control/model/property_grid.h | [control/model/property_grid.md](control/model/property_grid.md) | 属性表格（rviz 风格属性树） |
| control/model/tooltip.h | [control/model/tooltip.md](control/model/tooltip.md) | 独立悬浮气泡提示控件与调度器 |

adapter/（include/UI/Window/adapter/）：

| 相对路径 | 归属模块 | 作用 |
|---|---|---|
| adapter/ui_window_adapter.h | [adapter/ui_window_adapter.md](adapter/ui_window_adapter.md) | 窗口适配器基类 |
| adapter/opengl_window_adapter.h | [adapter/opengl_window_adapter.md](adapter/opengl_window_adapter.md) | OpenGL 窗口适配器 |
| adapter/sdl2_window_adapter.h | [adapter/sdl2_window_adapter.md](adapter/sdl2_window_adapter.md) | SDL2 窗口适配器 |
| adapter/dx12_window_adapter.h | [adapter/dx12_window_adapter.md](adapter/dx12_window_adapter.md) | DX12 窗口适配器 |

backend/（include/UI/Window/backend/）：

| 相对路径 | 归属模块 | 作用 |
|---|---|---|
| backend/backend_registry.h | [backend/backend_registry.md](backend/backend_registry.md) | 后端注册表与注册器约定 |
| backend/rhi/rhi_backend.h | [backend/rhi/rhi_backend.md](backend/rhi/rhi_backend.md) | RHI 后端入口（注册键 ui_backend_type::opengl） |
| backend/rhi/rhi_ui_context.h | [backend/rhi/rhi_ui_context.md](backend/rhi/rhi_ui_context.md) | RHI 上下文实现 |
| backend/rhi/rhi_ui_device.h | [backend/rhi/rhi_ui_device.md](backend/rhi/rhi_ui_device.md) | RHI 设备实现 |
| backend/rhi/rhi_ui_renderer.h | [backend/rhi/rhi_ui_renderer.md](backend/rhi/rhi_ui_renderer.md) | RHI 渲染器实现 |
| backend/rhi/rhi_ui_font_impl.h | [backend/rhi/rhi_ui_font_impl.md](backend/rhi/rhi_ui_font_impl.md) | stb_truetype 字体实现与系统字体扫描 |
| backend/rhi/rhi_ui_texture_impl.h | [backend/rhi/rhi_ui_texture_impl.md](backend/rhi/rhi_ui_texture_impl.md) | RHI 纹理实现 |
| backend/rhi/glyph_atlas.h | [backend/rhi/glyph_atlas.md](backend/rhi/glyph_atlas.md) | 字形图集与 GPU 上传 |
| backend/rhi/shaders/ui_main_shader.h | [backend/rhi/shaders/ui_main_shader.md](backend/rhi/shaders/ui_main_shader.md) | 主 UI 着色器源码 |
| backend/rhi/shaders/ui_sdf_shader.h | [backend/rhi/shaders/ui_sdf_shader.md](backend/rhi/shaders/ui_sdf_shader.md) | SDF 圆角着色器源码 |
| backend/rhi/shaders/ui_sdf_text_shader.h | [backend/rhi/shaders/ui_sdf_text_shader.md](backend/rhi/shaders/ui_sdf_text_shader.md) | SDF 文本着色器源码 |
| backend/sdl2/sdl2_backend.h | [backend/sdl2/sdl2_backend.md](backend/sdl2/sdl2_backend.md) | SDL2 后端入口 |
| backend/sdl2/sdl2_context.h | [backend/sdl2/sdl2_context.md](backend/sdl2/sdl2_context.md) | SDL2 上下文实现 |
| backend/sdl2/sdl2_device.h | [backend/sdl2/sdl2_device.md](backend/sdl2/sdl2_device.md) | SDL2 设备实现 |
| backend/sdl2/sdl2_renderer.h | [backend/sdl2/sdl2_renderer.md](backend/sdl2/sdl2_renderer.md) | SDL2 渲染器实现 |
| backend/sdl2/sdl2_texture.h | [backend/sdl2/sdl2_texture.md](backend/sdl2/sdl2_texture.md) | SDL2 纹理封装 |
| backend/sdl2/sdl2_font.h | [backend/sdl2/sdl2_font.md](backend/sdl2/sdl2_font.md) | SDL_ttf 字体封装与 LRU 缓存 |
| backend/sdl2/sdl2_event_converter.h | [backend/sdl2/sdl2_event_converter.md](backend/sdl2/sdl2_event_converter.md) | SDL_Event 到 ui_event 转换 |

utils/（include/UI/Window/utils/）：

| 相对路径 | 归属模块 | 作用 |
|---|---|---|
| utils/color.h | [utils/color.md](utils/color.md) | 颜色插值与 ABGR 打包（兼容层） |
| utils/geometry.h | [utils/geometry.md](utils/geometry.md) | 矩形求交、求并、点钳制（兼容层） |
| utils/event_converter.h | [utils/event_converter.md](utils/event_converter.md) | RHI win::event 到 ui_event 转换 |

源码树中的背景资料（不生成手册）：

| 文件 | 性质 | 说明 |
|---|---|---|
| include/UI/Window/README.md | 历史背景与演进记录 | 部分示例已过时，冲突点见下表，以源码与手册为准 |
| include/UI/Window/windowui开发方向.md | 历史规划文档 | 含未实施条目（如 style/theme_manager.h 计划项），不代表现状 |

背景资料与源码的已知冲突点：

| 背景资料写法 | 源码事实 |
|---|---|
| `btn.set_on_click([]() { ... });`（README.md 示例） | button 无 `set_on_click`，现行接口为 `void on_click(click_handler)`（include/UI/Window/control/model/button.h），另有 `do_click()` 触发回调 |
| `theme_manager::get().set_theme(theme_type::material_light);`（README.md 示例） | 过时写法，主题切换以 [theme.md](theme.md) 与 [window_theme.md](window_theme.md) 手册 §4 的现行接口为准 |

### 2.2 实现与构建

| 构建目标 | 源码目录 | 说明 |
|---|---|---|
| mylib_ui_core | src/UI/core/ | 控件、核心与窗口壳实现 |
| mylib_ui_rhi | src/UI/rhi/ | RHI 后端实现：rhi_backend_register.cpp、stb_impl.cpp、glyph_atlas.cpp、rhi_ui_font_impl.cpp、rhi_ui_context.cpp 等 |
| mylib_ui_sdl2 | src/UI/sdl2/ | SDL2 后端注册：sdl2_backend_register.cpp |

> ⚠️ 后端注册依赖静态注册单元（全局对象在翻译单元内自注册）。静态库链接会丢弃未被引用的目标文件，注册随之丢失，链接这些目标时需要 WHOLE_ARCHIVE（CMake 的 `$<LINK_LIBRARY:WHOLE_ARCHIVE,...>` 或平台等价写法）强制并入。

### 2.3 本手册文件

### 2.4 T4 反哺新增（3D 视图渲染件族 + 视图取点工具）

| 相对路径 | 归属模块 | 作用 | 手册 |
|---|---|---|---|
| render/layer_state.h | ui | **T4 反哺**：3D 视图图层枚举 `view_layer` 与开关状态 `layer_state`（纯 CPU，无 GL） | [render/layer_state.md](render/layer_state.md) |
| render/view_scene_data.h | ui | **T4 反哺**：图层数据容器（栅格/折线/点集/TF/网格）与 `pseudo_color` 伪彩口径（纯 CPU） | [render/view_scene_data.md](render/view_scene_data.md) |
| render/view_renderer.h | ui | **T4 反哺**：图层 GL 绘制 `view_renderer`（header-only，需 OpenGL 4.6 + GLEW；九类图层按 `layer_state` 开关绘制） | [render/view_renderer.md](render/view_renderer.md) |
| interaction/pick_tool.h | ui | **T4 反哺**：视图交互取点工具状态机 `pick_tool_state`（鼠标事件 → 视口内取点 → 回调，纯逻辑、不依赖 engine） | [interaction/pick_tool.md](interaction/pick_tool.md) |

族总览与依赖边界见 [render/README.md](render/README.md)。同轮对 [control/model/property_grid.md](control/model/property_grid.md) 增补：`set_button_visible` 逐按钮显隐（Q5 按目标图隐藏 Duplicate）、标签省略号截断、工具栏暗底浅字配色。

导航即 §2.1 各表的「归属模块」列，共 90 本，与 90 个头文件一一对应。阅读入口：

| 需求 | 入口手册 |
|---|---|
| 了解分支全貌 | 本文件 §6 模块分工速查 |
| 新手上手 | [window_manager.md §5](window_manager.md)、[scene.md §5](scene.md) |
| 查控件 API | [control/model.md](control/model.md) 及各控件手册 §4 |
| 查后端行为 | [backend/backend_registry.md](backend/backend_registry.md)、[backend/rhi/rhi_ui_context.md](backend/rhi/rhi_ui_context.md)、[backend/sdl2/sdl2_context.md](backend/sdl2/sdl2_context.md) |

## 3 文件引入方式

用户侧统一从聚合头或模块头引入：

```cpp
#include <UI/Window/core/ui_core.h>      // core 层聚合（7 个核心头）
#include <UI/Window/window_manager.h>    // 窗口管理
#include <UI/Window/scene.h>             // 场景与控件树
#include <UI/Window/render/view_renderer.h>      // T4 3D 视图渲染件族（需 GLEW）
#include <UI/Window/interaction/pick_tool.h>     // T4 视图取点工具状态机（纯逻辑）
#include <UI/Window/control/model/button.h>
```

源码内部按相对路径引入，典型链条（截取自三处已核验的头文件，其余见各模块手册 §2）：

```text
include/UI/Window/backend/rhi/rhi_ui_context.h
├── #include "../../core/ui_context.h"          → include/UI/Window/core/ui_context.h（上下文基类）
├── #include "rhi_ui_renderer.h"                → include/UI/Window/backend/rhi/rhi_ui_renderer.h
├── #include "rhi_ui_device.h"                  → include/UI/Window/backend/rhi/rhi_ui_device.h
├── #include "../../../../rhi/active_device.h"  → include/rhi/active_device.h（RHI 活跃设备）
└── 标准库：<memory> <functional> <chrono>

include/UI/Window/backend/sdl2/sdl2_device.h
├── #include "../../core/ui_device.h"           → include/UI/Window/core/ui_device.h
├── #include "sdl2_renderer.h" / "sdl2_texture.h" / "sdl2_font.h" → backend/sdl2/ 同层
└── <SDL2/SDL.h> <SDL2/SDL_image.h> <SDL2/SDL_ttf.h>

include/UI/Window/utils/color.h
└── #include "../core/ui_types.h"               → include/UI/Window/core/ui_types.h（color 类型）
```

## 4 公共约定

| 约定 | 内容 | 定义位置 |
|---|---|---|
| 错误类型 | `ui_error`（std::runtime_error 派生），SDL2 系接口失败抛出 | [core/ui_renderer.md §3](core/ui_renderer.md) |
| 失败语义 | SDL2 后端抛异常；RHI 后端多返回 `nullptr` 或 false；个别接口（如 RHI 上下文 `process_events`）为空实现 | 各后端手册 §5 |
| 坐标与区间 | `rect`/`point` 为整数像素；`contains`/`intersects` 用半开区间 | [core/ui_types.md §4](core/ui_types.md) |
| 颜色 | `color` 为 RGBA 各 8 位；`from_hex` 对 0xFFFFFF 有 6/8 位分支边界 | [core/ui_types.md §4](core/ui_types.md) |
| 文本编码 | 字符串一律 UTF-8，度量与渲染走 UTF-8 接口 | [core/text_metrics.md §5](core/text_metrics.md) |
| 事件模型 | `ui_event` 变体负载；上下文事件表一类型一 handler，同类型后注册覆盖 | [core/ui_event.md §3](core/ui_event.md) |
| 线程模型 | 界面接口默认单线程；`sdl2_font_cache` 有互斥锁、`sdl2_device` 统计为原子类型 | [backend/sdl2/sdl2_font.md §5](backend/sdl2/sdl2_font.md) |
| 所有权 | 适配器与上下文以 `m_owns_window`/`m_owns_renderer` 标记句柄归属，宿主共享句柄一律不销毁 | [backend/sdl2/sdl2_context.md §5](backend/sdl2/sdl2_context.md) |

## 5 最小开始

### 5.1 构建与链接

```cmake
# 三个目标分别对应 src/UI/core、src/UI/rhi、src/UI/sdl2
target_link_libraries(app PRIVATE mylib_ui_core)

# 静态注册单元需要整体并入，按生成器选择等价写法：
target_link_libraries(app PRIVATE "$<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_rhi,mylib_ui_sdl2>")

# 编译标准以仓库 CMake 为准（源码使用 C++17 特性：std::variant、if constexpr 等）
```

依赖库：SDL2、SDL2_image、SDL2_ttf（SDL2 后端与适配器）、OpenGL/GLEW（GL 路径）、stb_truetype（RHI 字体，随 src/UI/rhi/stb_impl.cpp 编译）。

### 5.2 最小示例

> 示例依据源码推导，示例未编译运行。

```cpp
#include <UI/Window/backend/sdl2/sdl2_context.h>
#include <UI/Window/control/model/button.h>
#include <cstdio>

int main() {
    ui::ui_config config;
    config.width = 800;
    config.height = 600;
    config.title = "window ui demo";

    ui::sdl2_context ctx;
    try {
        ctx.initialize(config);                       // ① 失败抛 ui_error
    } catch (const ui::ui_error& e) {
        std::printf("%s\n", e.what());
        return 1;
    }

    ui::button btn;
    btn.on_click([] { std::printf("clicked\n"); });   // ② 现行回调接口
    btn.do_click();                                   // ③ 手动触发等价于命中回调

    while (!ctx.should_close()) {
        ctx.process_events();
        ctx.begin_frame();
        ctx.end_frame();
        ctx.present();
    }
    ctx.shutdown();
    return 0;
}
```

### 5.3 易错点

| 易错点 | 正确做法 |
|---|---|
| 把所有失败当返回值处理 | SDL2 系接口失败抛 `ui_error`，必须 try/catch；RHI 系失败返 `nullptr`，必须查空 |
| 混用两条事件链 | `sdl2_context::handle_sdl_event` 与 `sdl2_event_converter` 规则不同（尺寸事件、KEYUP 修饰键、文本输入归属），只选一条 |
| 期待 RHI 上下文拉事件 | `rhi_ui_context::process_events()` 为空实现，事件要外部 `dispatch_event()` 推入 |
| 注册多个同类型 listener | 事件表一类型一 handler，后注册覆盖先注册 |
| 静态库链接后后端没注册 | 对 mylib_ui_rhi、mylib_ui_sdl2 使用 WHOLE_ARCHIVE |
| 忘记补真实窗口尺寸 | RHI 外部窗口模式按默认 800x600 初始化渲染器，随后 `set_size()` 校正 |

## 6 模块分工速查

| 能力 | 模块 | 入口 API | 详见 |
|---|---|---|---|
| 多窗口管理 | window_manager | 窗口注册与事件路由 | [window_manager.md §4](window_manager.md) |
| 单窗口上下文 | window_context | 控件根与命中分发 | [window_context.md §4](window_context.md) |
| 标题栏 | window_titlebar | 自绘标题栏与拖拽缩放 | [window_titlebar.md §4](window_titlebar.md) |
| 主题 | theme / window_theme | 主题切换与调色板 | [theme.md §4](theme.md)、[window_theme.md §4](window_theme.md) |
| 场景 | scene | 布局、渲染、命中 | [scene.md §4](scene.md) |
| 控件基类 | control/base | control 类 | [control/base.md §4](control/base.md) |
| 控件组合 | control/mixin/* | mixin_entry | [control/mixin/mixin_entry.md §4](control/mixin/mixin_entry.md) |
| 常用控件 | control/model/* | 各控件类 | [control/model.md](control/model.md) |
| 文本输入 | control/text_input | text_input | [control/text_input.md §4](control/text_input.md) |
| 字体 | core/font_manager | get_font / get_default_font | [core/font_manager.md §4](core/font_manager.md) |
| 文本度量 | core/text_metrics | measure_text / wrap_text | [core/text_metrics.md §4](core/text_metrics.md) |
| 动画 | core/animation | animate / add_tween | [core/animation.md §4](core/animation.md) |
| 样式 | core/style | style 与主题默认值 | [core/style.md §4](core/style.md) |
| 后端注册 | backend/backend_registry | register_backend | [backend/backend_registry.md §4](backend/backend_registry.md) |
| RHI 渲染 | backend/rhi/rhi_ui_renderer | draw_* 系列 | [backend/rhi/rhi_ui_renderer.md §4](backend/rhi/rhi_ui_renderer.md) |
| SDL2 渲染 | backend/sdl2/sdl2_renderer | draw_* 系列 | [backend/sdl2/sdl2_renderer.md §4](backend/sdl2/sdl2_renderer.md) |
| 纹理 | rhi_ui_texture_impl / sdl2_texture | update_data | [backend/rhi/rhi_ui_texture_impl.md §4](backend/rhi/rhi_ui_texture_impl.md)、[backend/sdl2/sdl2_texture.md §4](backend/sdl2/sdl2_texture.md) |
| 字形图集 | backend/rhi/glyph_atlas | flush_to_gpu | [backend/rhi/glyph_atlas.md §4](backend/rhi/glyph_atlas.md) |
| 平台窗口 | adapter/* | initialize / present | [adapter/ui_window_adapter.md §4](adapter/ui_window_adapter.md) |
| 事件转换 | sdl2_event_converter / utils/event_converter | convert | [backend/sdl2/sdl2_event_converter.md §4](backend/sdl2/sdl2_event_converter.md)、[utils/event_converter.md §4](utils/event_converter.md) |
| 几何与颜色工具 | utils/geometry、utils/color | intersect_rect / lerp | [utils/geometry.md §4](utils/geometry.md)、[utils/color.md §4](utils/color.md) |

## 7 依赖与平台

依赖树：

```text
window_manager / window_context / scene
├── control/（base + mixin 组合 + model 控件）
├── core/（ui_types、ui_event、ui_renderer、ui_device、ui_context、
│         font_manager、text_metrics、style、animation）
└── backend/
    ├── rhi/（rhi_ui_* + glyph_atlas + shaders，依赖 include/rhi/、stb_truetype）
    └── sdl2/（sdl2_*，依赖 SDL2、SDL2_image、SDL2_ttf）
adapter/（ui_window_adapter 基类 + opengl / sdl2 / dx12 三个实现）
utils/（color、geometry、event_converter，仅依赖 core 与 include/rhi/window/）
```

平台差异：

| 平台 | 窗口适配器 | 后端路径 | 限制 |
|---|---|---|---|
| Windows | opengl_window_adapter、dx12_window_adapter、sdl2_window_adapter | OpenGL 直渲 / DX12 RHI-only / SDL2 | DX12 走 RHI-only，禁止裸 GL 调用 |
| macOS | sdl2_window_adapter、opengl_window_adapter | GL3 头 `OpenGL/gl3.h` | 字体候选为 PingFang、STHeiti、Helvetica |
| Linux | sdl2_window_adapter、opengl_window_adapter | GL 头 `GL/gl.h` | 字体候选为 Noto、文泉驿、DejaVu 等 |

平台字体与目录映射见 [core/font_manager.md §5](core/font_manager.md) 与 [backend/rhi/rhi_ui_font_impl.md §5](backend/rhi/rhi_ui_font_impl.md)。

## 8 手册使用建议

1. 快速上手：先读本文件 §5 最小开始，再读 [window_manager.md §5](window_manager.md) 与 [scene.md §5](scene.md) 的完整示例。
2. 查 API：按 §2.1 定位模块手册，签名与参数在各手册 §4，边界行为在 §5。
3. 排错：先看对应手册 §5 的错误对照表与 §8 常见问题；后端行为差异集中在 [backend/sdl2/sdl2_context.md §5](backend/sdl2/sdl2_context.md) 与 [backend/rhi/rhi_ui_context.md §5](backend/rhi/rhi_ui_context.md)。
