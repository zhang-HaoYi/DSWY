# WindowUI 模块

WindowUI 是一个跨平台的窗口 UI 框架，提供抽象的 UI 渲染接口和控件系统，支持多种渲染后端。

## 模块概述

WindowUI 模块采用分层架构设计，核心层与具体后端实现解耦，通过工厂模式和注册机制实现后端的灵活切换。模块版本：`2.0.0`。

### 设计理念

- **后端无关**：核心接口完全抽象，不依赖任何特定渲染 API
- **工厂注册**：通过 `ui_backend_registry` 实现后端的动态注册与创建
- **事件驱动**：统一的 `ui_event` 事件系统，支持鼠标、键盘、窗口等事件
- **控件复用**：基于 `control_base` 的控件继承体系，易于扩展

## 目录结构

```
Window/
├── adapter/                    # 窗口适配器
│   ├── ui_window_adapter.h     # 适配器基类
│   ├── dx12_window_adapter.h   # DX12 适配器
│   ├── opengl_window_adapter.h # OpenGL 适配器
│   └── sdl2_window_adapter.h   # SDL2 适配器
├── backend/                    # 后端实现
│   ├── backend_registry.h      # 后端注册中心
│   ├── rhi/                    # RHI 后端（基于渲染硬件接口）
│   │   ├── rhi_backend.h
│   │   ├── rhi_ui_context.h
│   │   ├── rhi_ui_device.h
│   │   ├── rhi_ui_renderer.h
│   │   ├── rhi_ui_font_impl.h
│   │   └── rhi_ui_texture_impl.h
│   └── sdl2/                   # SDL2 后端
│       ├── sdl2_backend.h
│       ├── sdl2_context.h
│       ├── sdl2_device.h
│       ├── sdl2_renderer.h
│       ├── sdl2_font.h
│       └── sdl2_texture.h
├── control/                    # 控件系统
│   ├── base.h                  # 控件基类
│   ├── model.h                 # 控件模型入口
│   └── model/                  # 控件实现
│       ├── button.h            # 按钮
│       ├── label.h             # 标签
│       ├── panel.h             # 面板/分割面板
│       ├── popup.h             # 弹出窗口
│       ├── toolbar.h           # 工具栏
│       ├── scroll_list.h       # 滚动列表
│       ├── context_menu.h      # 右键菜单
│       ├── i18n_label.h        # 国际化标签
│       └── layout.h            # 布局管理
├── core/                       # 核心组件
│   ├── ui_core.h               # 核心入口
│   ├── ui_types.h              # 类型定义
│   ├── ui_context.h            # 上下文接口
│   ├── ui_device.h             # 设备接口
│   ├── ui_renderer.h           # 渲染器接口
│   └── ui_event.h              # 事件系统
├── utils/                      # 工具类
│   ├── color.h                 # 颜色工具
│   ├── geometry.h              # 几何计算
│   └── event_converter.h       # 事件转换器
├── control.h                   # 控件入口
└── scence.h                    # 场景管理
```

## 核心组件

### ui_context - UI 上下文

UI 上下文是 WindowUI 的核心管理类，负责窗口生命周期、帧控制和事件处理。

```cpp
namespace ui {
    class ui_context {
        // 初始化与关闭
        virtual bool initialize(const ui_config& config) = 0;
        virtual bool initialize_from_native(void* window_handle, void* context_handle = nullptr) = 0;
        virtual void shutdown() = 0;

        // 帧控制
        virtual void begin_frame() = 0;
        virtual void end_frame() = 0;
        virtual void present() = 0;

        // 窗口信息
        virtual int get_width() const = 0;
        virtual int get_height() const = 0;
        virtual float get_scale_factor() const = 0;

        // 事件处理
        virtual void process_events() = 0;
        virtual void add_event_listener(ui_event_type type, ui_event_handler handler) = 0;
    };
}
```

### ui_renderer - 渲染器接口

渲染器提供统一的绘制 API，支持矩形、文本、纹理、线条等基本图元。

```cpp
namespace ui {
    class ui_renderer {
        // 基础绘制
        virtual void draw_rect(const rect& r, const color& fill, const color& border, int border_width) = 0;
        virtual void draw_text(const std::string& text, const point& p, ui_font* font, const color& c) = 0;
        virtual void draw_texture(ui_texture* tex, const rect& dest, const rect* src, const color& tint) = 0;
        virtual void draw_image(ui_texture* tex, const rect& dest, ui_scale_mode mode, const color& tint) = 0;
        virtual void draw_line(const point& p1, const point& p2, const color& c, int width) = 0;
        virtual void draw_circle(const point& center, int radius, const color& fill, const color& border) = 0;

        // 批处理优化
        virtual void begin_batch() = 0;
        virtual void end_batch() = 0;
        virtual void flush() = 0;
    };
}
```

### ui_event - 事件系统

统一的事件结构，支持鼠标、键盘、窗口等多种事件类型。

```cpp
namespace ui {
    enum class ui_event_type {
        mouse_button_down, mouse_button_up, mouse_motion, mouse_wheel,
        key_down, key_up, text_input,
        window_resize, window_close,
        focus_gain, focus_loss
    };

    struct ui_event {
        ui_event_type type;
        ui_mouse_data mouse;
        ui_key_data key;
        ui_text_input_data text_input;
        ui_window_data window;

        // 工厂方法
        static ui_event create_mouse_down(int x, int y, int button);
        static ui_event create_key_down(ui_key_code key, bool repeat = false);
        static ui_event create_window_resize(int width, int height);
    };
}
```

## 支持的后端

| 后端 | 类型枚举 | 说明 |
|------|----------|------|
| SDL2 | `ui_backend_type::sdl2` | 基于 SDL2_Renderer 的纯软件/硬件加速后端 |
| OpenGL | `ui_backend_type::opengl` | 基于 RHI 的 OpenGL 渲染后端 |
| Vulkan | `ui_backend_type::vulkan` | 预留，基于 RHI 的 Vulkan 后端 |
| WebUI | `ui_backend_type::webui` | 预留，Web 渲染后端 |

### 后端注册机制

后端通过 `ui_backend_registry` 单例进行注册，支持静态自动注册：

```cpp
// 静态自动注册（推荐）
namespace ui {
    namespace detail {
        static ui_backend_auto_register sdl2_reg(
            ui_backend_type::sdl2,
            []() { return std::make_unique<sdl2_context>(); },
            []() { return std::make_unique<sdl2_device>(); }
        );
    }
}

// 手动注册
ui_backend_registry::instance().register_backend(
    ui_backend_type::sdl2,
    []() { return std::make_unique<sdl2_context>(); },
    []() { return std::make_unique<sdl2_device>(); }
);
```

## 控件系统

### 控件基类

所有控件继承自 `control_base`，实现统一的渲染和事件处理接口：

```cpp
namespace ui::control {
    class control_base {
    public:
        virtual control_type get_type() const = 0;
        virtual void render(ui_renderer* renderer) = 0;
        virtual bool handle_event(ui_event& e);

        // 位置与尺寸
        virtual void set_bounds(const rect& r);
        virtual rect get_bounds() const;

        // 状态管理
        virtual void set_visible(bool visible);
        virtual void set_enabled(bool enabled);
        virtual control_state get_state() const;

        // 样式
        virtual void apply_style(const color& bg, const color& text, const color& border);
    };
}
```

### 内置控件

| 控件 | 文件 | 说明 |
|------|------|------|
| `button` | button.h | 按钮控件，支持点击回调、状态样式 |
| `label` | label.h | 文本标签 |
| `panel` | panel.h | 面板容器，支持标题栏 |
| `split_panel` | panel.h | 分割面板，支持拖拽调整 |
| `scroll_list` | scroll_list.h | 滚动列表 |
| `toolbar` | toolbar.h | 工具栏 |
| `popup` | popup.h | 弹出窗口 |
| `context_menu` | context_menu.h | 右键菜单 |
| `i18n_label` | i18n_label.h | 国际化标签 |

## 使用示例

### 创建 SDL2 后端窗口

```cpp
#include "UI/Window/core/ui_core.h"
#include "UI/Window/backend/sdl2/sdl2_backend.h"

int main() {
    // 配置窗口
    ui::ui_config config;
    config.title = "WindowUI 示例";
    config.width = 1024;
    config.height = 768;
    config.vsync = true;

    // 创建 SDL2 上下文
    auto context = ui::create_sdl2_context();
    if (!context->initialize(config)) {
        return -1;
    }

    // 主循环
    while (!context->should_close()) {
        context->process_events();
        context->begin_frame();

        // 渲染 UI...

        context->end_frame();
        context->present();
    }

    context->shutdown();
    return 0;
}
```

### 使用后端注册器创建

```cpp
#include "UI/Window/core/ui_core.h"
#include "UI/Window/backend/backend_registry.h"

int main() {
    // 通过注册器创建（后端已自动注册）
    auto context = ui::create_context(ui::ui_backend_type::sdl2);

    ui::ui_config config;
    config.title = "动态后端选择";
    config.width = 800;
    config.height = 600;

    if (context->initialize(config)) {
        // 主循环...
    }
}
```

### 添加按钮控件

```cpp
#include "UI/Window/control/model/button.h"

void setup_ui(ui::ui_renderer* renderer) {
    // 创建按钮
    ui::control::button btn;
    btn.set_bounds(ui::rect(100, 100, 200, 40));
    btn.set_text("点击我");
    btn.set_colors(
        ui::color::from_hex(0x404040),  // 正常背景
        ui::color::from_hex(0x606060),  // 悬停背景
        ui::color::from_hex(0x303030)   // 按下背景
    );

    // 设置点击回调
    btn.on_click([]() {
        // 处理点击事件
    });

    // 渲染按钮
    btn.render(renderer);
}
```

### 事件监听

```cpp
// 添加事件监听器
context->add_event_listener(ui::ui_event_type::mouse_button_down,
    [](const ui::ui_event& e) {
        printf("鼠标点击: (%d, %d), 按钮: %d\n",
               e.mouse.x, e.mouse.y, e.mouse.button);
        return true;
    });

context->add_event_listener(ui::ui_event_type::key_down,
    [](const ui::ui_event& e) {
        printf("按键按下: %d\n", e.key.key_code);
        return true;
    });
```

### 接管外部窗口

```cpp
// 从原生窗口句柄初始化（适用于嵌入现有应用）
SDL_Window* sdl_window = SDL_CreateWindow(...);
void* gl_context = SDL_GL_CreateContext(sdl_window);

auto context = ui::create_rhi_context();
context->initialize_from_native(sdl_window, gl_context);
```

## 依赖关系

```
┌─────────────────────────────────────────────────────────────┐
│                      Application Layer                       │
├─────────────────────────────────────────────────────────────┤
│                      control / scence                        │
│    (button, label, panel, toolbar, scroll_list, ...)       │
├─────────────────────────────────────────────────────────────┤
│                          core                                │
│    (ui_context, ui_device, ui_renderer, ui_event)          │
├─────────────────────────────────────────────────────────────┤
│              adapter / backend / utils                       │
│    ┌─────────────┐  ┌─────────────┐  ┌─────────────┐       │
│    │   SDL2      │  │    RHI      │  │   (预留)    │       │
│    │  Backend    │  │   Backend   │  │  Vulkan/    │       │
│    │             │  │ (OpenGL)    │  │  WebUI      │       │
│    └─────────────┘  └─────────────┘  └─────────────┘       │
├─────────────────────────────────────────────────────────────┤
│                    External Libraries                        │
│         SDL2 / OpenGL / RHI / FreeType                       │
└─────────────────────────────────────────────────────────────┘
```

### 外部依赖

| 依赖 | 用途 | 必需 |
|------|------|------|
| SDL2 | SDL2 后端窗口与渲染 | SDL2 后端必需 |
| RHI | RHI 后端渲染抽象 | RHI 后端必需 |
| FreeType | 字体渲染 | 可选 |

## 扩展指南

### 添加新后端

1. 实现 `ui_context` 接口
2. 实现 `ui_device` 接口
3. 实现 `ui_renderer` 接口
4. 注册后端：

```cpp
// my_backend.h
namespace ui {
    namespace detail {
        static ui_backend_auto_register my_backend_reg(
            ui_backend_type::custom,
            []() { return std::make_unique<my_context>(); },
            []() { return std::make_unique<my_device>(); }
        );
    }
}
```

### 添加新控件

1. 继承 `control_base`
2. 实现 `get_type()` 和 `render()` 方法
3. 可选重写事件处理方法：

```cpp
class my_control : public ui::control::control_base {
public:
    ui::control_type get_type() const override {
        return ui::control_type::custom;
    }

    void render(ui::ui_renderer* renderer) override {
        // 自定义渲染逻辑
        renderer->draw_rect(bounds_, background_color_);
    }

    bool on_mouse_down(ui::ui_event& e) override {
        // 自定义事件处理
        return true;
    }
};
```

## 版本信息

- **版本**: 2.0.0
- **更新日期**: 2025-05

## 注意事项

1. 使用前需确保对应后端已正确初始化
2. 控件渲染需在 `begin_frame()` 和 `end_frame()` 之间调用
3. 事件处理返回 `true` 表示事件已消费，阻止继续传播
4. 后端选择应在编译时通过宏定义控制（如 `UI_BACKEND_SDL2`）
