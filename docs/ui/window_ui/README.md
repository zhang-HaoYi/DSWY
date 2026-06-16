# Window UI 模块 — 旗舰级开发者手册

> 版本：v3.4.0 | 最后更新：2026-06-16

## 📖 文档导航

| # | 文档 | 内容概要 | 适用读者 |
|---|---|---|---|
| 1 | [架构与设计哲学](./01_architecture_and_design.md) | 四层架构、核心设计模式、数据流向图、构建系统 | 架构师、核心开发者 |
| 2 | [生命周期与状态机](./02_lifecycle_and_state.md) | 窗口/控件/场景/主题/后端的完整生命周期与状态流转 | 所有开发者 |
| 3 | [API 核心字典 — 核心抽象](./03_api_core_abstractions.md) | `ui_renderer`、`ui_context`、`ui_device`、`ui_event`、`ui_backend_registry` | 所有开发者 |
| 4 | [API 核心字典 — 多窗口/场景/控件基础](./04_api_multi_window_scene_controls.md) | `window_manager`、`window_context`、`window_id`、`scene`、`control_base`、`control::model` | 所有开发者 |
| 5 | [API 核心字典 — 内置控件](./05_api_builtin_controls.md) | 20+ 内置控件完整 API：button、label、text_input、text_display、text_editor、panel、checkbox、slider、progress_bar、dropdown、context_menu、scroll_list、image、toolbar、status_bar、container、popup、i18n、layout | 所有开发者 |
| 6 | [API 核心字典 — 主题/适配器/工具](./06_api_theme_adapter_backend.md) | `theme_manager`、`theme_palette`、`window_theme`、`stylesheet`、适配器、clipboard、file_dialog、font_manager | 所有开发者 |
| 7 | [高级指南](./07_advanced_guides.md) | 性能优化、跨窗口通信、自定义后端/主题、i18n、测试、自定义控件开发 | 高级开发者 |
| 8 | [反模式与避坑指南](./08_anti_patterns.md) | 5 大常见严重反模式：悬空指针、主题竞态、事件阻塞、渲染污染、焦点混乱 | 所有开发者 |

## 🏗️ 快速开始

```cpp
#include <UI/Window/control.h>
#include <UI/Window/scene.h>
#include <UI/Window/window_manager.h>
#include <UI/Window/theme.h>

int main() {
    // 1. 获取窗口管理器
    auto& wm = ui::window_manager::get();

    // 2. 创建窗口
    ui::ui_config cfg;
    cfg.title = "Hello Window UI";
    cfg.width = 800;
    cfg.height = 600;
    cfg.vsync = true;
    auto win_id = wm.create_window(cfg);

    // 3. 配置场景
    auto& ctx = wm.get_window(win_id);
    auto& scene = ctx.get_scene();
    auto& tm = ui::theme_manager::get();
    scene.init_titlebar(tm.active_window_theme(), "Hello Window UI");

    // 4. 添加控件
    auto* label = scene.add_control<ui::label>(
        ui::rect{20, 60, 200, 30}, "Welcome to Window UI!");
    auto* btn = scene.add_control<ui::button>(
        ui::rect{20, 100, 120, 40}, "Click Me");
    btn->on_click = [&]() {
        label->set_text("Button clicked!");
    };

    // 5. 主循环
    while (wm.window_count() > 0) {
        wm.process_events();
        wm.update(1.0f / 60.0f);
        wm.render_all();
    }

    wm.shutdown_all();
    return 0;
}
```

## 📁 模块目录结构

```
include/UI/Window/
├── README.md                           # 模块文档
├── control.h                           # 控件统一入口
├── scene.h                             # 场景容器
├── window_manager.h                    # 全局窗口管理器
├── window_context.h                    # 窗口上下文
├── window_id.h                         # 窗口标识
├── window_theme.h                      # 窗口主题
├── window_titlebar.h                   # 自定义标题栏
├── theme.h                             # 主题系统
│
├── core/                               # 核心抽象
│   ├── ui_core.h                       # 核心入口
│   ├── ui_types.h                      # 基础类型 (color, rect, point)
│   ├── ui_renderer.h                   # 渲染器接口
│   ├── ui_context.h                    # 上下文接口
│   ├── ui_device.h                     # 设备接口
│   ├── ui_event.h                      # 事件系统
│   ├── style.h                         # 样式系统
│   ├── font_manager.h                  # 字体管理
│   ├── text_metrics.h                  # P3-7: 字符度量抽象层
│   ├── event_converter.h               # P3-2: 事件转换器接口
│   └── mock_renderer.h                 # P3-3: Mock 渲染器
│
├── control/                            # 控件系统
│   ├── base.h                          # 控件基类
│   ├── model.h                         # 控件代理 + 工厂
│   ├── text_input.h                    # 文本输入
│   ├── clipboard.h                     # 剪贴板
│   ├── file_dialog.h                   # 文件对话框
│   └── model/                          # 内置控件
│       ├── button.h
│       ├── label.h
│       ├── text_display.h
│       ├── text_editor.h
│       ├── panel.h
│       ├── checkbox.h
│       ├── slider.h
│       ├── progress_bar.h
│       ├── dropdown.h
│       ├── context_menu.h
│       ├── scroll_list.h
│       ├── image.h
│       ├── toolbar.h
│       ├── container.h
│       ├── popup.h
│       ├── layout.h
│       ├── i18n_label.h
│       └── i18n_button.h
│
├── adapter/                            # 适配器层
│   ├── ui_window_adapter.h
│   ├── sdl2_window_adapter.h
│   ├── opengl_window_adapter.h
│   └── dx12_window_adapter.h
│
├── backend/                            # 后端实现
│   ├── backend_registry.h
│   ├── sdl2/                           # SDL2 后端
│   └── rhi/                            # RHI 后端
│
└── utils/                              # 工具类
    ├── color.h
    ├── geometry.h
    └── event_converter.h
```

## 🔧 构建配置

```cmake
# CMakeLists.txt
find_package(SDL2 REQUIRED)

# 启用 SDL2 后端
option(WINDOW_UI_USE_SDL2 "Enable SDL2 backend" ON)

# 启用 RHI 后端
option(WINDOW_UI_USE_RHI "Enable RHI backend" ON)

# 链接
target_link_libraries(your_target PRIVATE mylib_ui_core)
if(WINDOW_UI_USE_RHI)
    target_link_libraries(your_target PRIVATE mylib_ui_rhi)
endif()
```

## 🎨 内置主题

| 主题 | 类型 | 风格 | 调用方法 |
|---|---|---|---|
| Fluent Dark | 暗色 | Windows 风格 | `tm.set_fluent_dark()` |
| Fluent Light | 亮色 | Windows 风格 | `tm.set_fluent_light()` |
| Material Dark | 暗色 | Google 风格 | `tm.set_material_dark()` |
| Material Light | 亮色 | Google 风格 | `tm.set_material_light()` |

## 🧪 测试

```bash
# 运行全量测试（纯逻辑 + 可视化）
./test_window_ui

# 测试覆盖
# Phase A: 9 组纯逻辑测试（~50 断言）
# - 核心类型 / 主题 / 调色板 / 样式 / 控件 API
# - 布局 / 工厂注册 / 窗口 ID / API 一致性
# Phase B: 6 组 SDL2 可视化测试
# Phase C: RHI 可视化测试（stub）
```

## 📋 版本历史

| 版本 | 日期 | 主要变更 |
|---|---|---|
| v3.4.0 | 2026-06-16 | 审查报告 P3 长期优化（6/7 项完成）：text_metrics、event_converter、mock_renderer、焦点导航、子控件遍历、text_editor 6 功能 |
| v3.3.0 | 2026-06-16 | 审查修复 — P0+P1+P2 全部完成（clipboard、TEXTINPUT、borderless、Unicode、text_editor 渲染顺序、font_manager 析构） |
| v3.2.0 | 2026-06-15 | Window UI 控件 API 审查与重构完成 |
| v3.1.0 | 2026-06-14 | text_input 重写、control_base 新增 set_font/get_font |
| v3.0.0 | 2026-06-13 | 三阶段重构：架构统一 → API 对齐 → 透明度与样式统一 |
| v2.3.0 | 2026-06-12 | Core 模块版本号统一 |
| v2.0.0 | 2026-06-10 | RHI 后端集成、批处理渲染 |
| v1.0.0 | 2026-06-08 | 初始版本，SDL2 后端 |
