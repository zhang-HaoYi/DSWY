# WindowUI 模块

WindowUI 是一个跨平台的窗口 UI 框架，提供抽象的 UI 渲染接口和控件系统，支持多种渲染后端。

## 模块概述

WindowUI 模块采用分层架构设计，核心层与具体后端实现解耦，通过工厂模式和注册机制实现后端的灵活切换。模块版本：`2.3.0`。

### 设计理念

- **后端无关**：核心接口完全抽象，不依赖任何特定渲染 API
- **工厂注册**：通过 `ui_backend_registry` 实现后端的动态注册与创建
- **事件驱动**：统一的 `ui_event` 事件系统，支持鼠标、键盘、窗口等事件
- **控件复用**：基于 `control_base` 的控件继承体系，易于扩展
- **样式系统**：CSS-like 样式系统，支持样式继承和组合
- **字体管理**：统一的字体管理器，支持多种字体格式

### 更新记录

- **v2.3.0 (2026-06-04)**：新增 `text_editor` 控件
  - VSCode Dark+ 主题配色方案
  - C++ 语法高亮（关键字、字符串、注释、数字、预处理器指令）
  - 行号显示与光标定位
  - 滚动支持与多行文本处理
- **v2.2.0 (2026-06-04)**：完成阶段二 控件重构
  - 引入 `button_style` / `label_style` 样式结构体，统一颜色/字体/边框属性
  - 移除 `control_base` 中类型不安全的 `set_data`/`get_data` 键值存储
  - 按钮内边距支持 `layout_margin` 类型，替代 4 参数 `set_padding`
  - 简化 `control::model` 为纯代理，移除冗余 `position_`/`dimensions_`/`state_` 字段
  - 完善控件工厂注册，新增 `popup_menu`/`toolbar`/`context_menu`/`split_panel`/`status_bar` 类型
- **v2.1.0 (2026-06-04)**：完成阶段一 API 简化
  - 移除冗余工厂 `ui_context_factory` / `ui_device_factory`，统一到 `ui_backend_registry`
  - 移除 `set_clip_rect` / `reset_clip_rect`，统一为 `push_scissor` / `pop_scissor`
  - 移除 `label::set_align(int)`，统一使用 `set_text_align(text_align_mode)`
  - 修正文件名 `scence.h` → `scene.h`
  - 合并 `draw_image` / `draw_image_rotated` 为带 `angle` 参数的统一接口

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
│       ├── text_editor.h       # VSCode风格文本编辑器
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
└── scene.h                     # 场景管理
```

## 核心组件

### ui_core.h - 核心入口

WindowUI 核心层统一入口，包含所有核心接口和类型定义。

```cpp
namespace ui {
    // 版本信息
    static constexpr int version_major = 2;
    static constexpr int version_minor = 3;
    static constexpr int version_patch = 0;
    
    // 版本字符串
    std::string get_version_string();  // "2.3.0"
}
```

### ui_types.h - 类型定义

定义 UI 系统的基础类型和枚举。

**枚举类型：**

| 枚举 | 说明 |
|------|------|
| `ui_backend_type` | 后端类型（sdl2, opengl, vulkan, webui） |
| `primitive_type` | 渲染原语类型（rect, text, texture, line, circle） |
| `blend_mode` | 混合模式（none, alpha, additive, multiply） |
| `text_align` | 文本对齐（left, center, right, justify） |
| `layout_direction` | 布局方向（horizontal, vertical, grid） |
| `texture_format` | 纹理格式（rgba8, rgb8, rgba16f, rgba32f, r8） |
| `ui_scale_mode` | 图片缩放模式（stretch, fit, fill, center） |
| `control_type` | 控件类型（button, label, text_input, panel 等） |
| `control_state` | 控件状态（normal, hovered, pressed, focused, disabled） |

**基础结构：**

```cpp
struct point { int x, y; };
struct size { int width, height; };
struct rect { int x, y, width, height; };
struct color { uint8_t r, g, b, a; };

// 颜色工厂方法
color::from_hex(0xFF0000);      // 从十六进制创建
color::from_rgb(255, 0, 0);     // 从 RGB 创建
color::from_rgba(255, 0, 0, 128); // 从 RGBA 创建
color::from_float(1.0f, 0.0f, 0.0f); // 从浮点创建
color::white(), color::black(); // 预定义颜色
color.transparent();            // 透明色
color.lighter(0.3f);            // 变亮
color.darker(0.3f);             // 变暗
```

**UI 配置结构：**

```cpp
struct ui_config {
    std::string title = "WindowUI Application";
    int width = 800;
    int height = 600;
    bool resizable = true;
    bool vsync = true;
    bool high_dpi = true;
    int target_fps = 60;
    color clear_color = color::from_hex(0x1E1E1E);
};
```

### ui_context - UI 上下文

UI 上下文是 WindowUI 的核心管理类，负责窗口生命周期、帧控制和事件处理。

**核心方法：**

| 方法 | 说明 |
|------|------|
| `initialize(config)` | 初始化上下文（创建新窗口） |
| `initialize_from_native(window, context)` | 从原生窗口句柄初始化 |
| `shutdown()` | 关闭上下文 |
| `begin_frame()` | 开始新帧 |
| `end_frame()` | 结束当前帧 |
| `present()` | 呈现到屏幕 |
| `process_events()` | 处理事件 |
| `get_device()` | 获取设备 |
| `get_renderer()` | 获取渲染器 |
| `get_width()`, `get_height()` | 获取窗口尺寸 |
| `get_scale_factor()` | 获取缩放因子 |
| `should_close()` | 检查是否应该关闭 |
| `add_event_listener(type, handler)` | 添加事件监听器 |
| `get_frame_time()`, `get_fps()` | 获取帧时间和 FPS |

### ui_renderer - 渲染器接口

渲染器提供统一的绘制 API，支持矩形、文本、纹理、线条等基本图元。

**基础绘制：**

```cpp
// 绘制矩形
renderer->draw_rect(rect, fill_color, border_color, border_width);

// 绘制文本
renderer->draw_text(text, position, font, color);

// 绘制纹理（低层 API）
renderer->draw_texture(texture, dest_rect, src_rect, tint_color);

// 绘制图片（高层 API，支持缩放和旋转）
renderer->draw_image(texture, dest_rect, scale_mode, angle, tint_color);

// 绘制线条
renderer->draw_line(point1, point2, color, width);

// 绘制圆形
renderer->draw_circle(center, radius, fill_color, border_color);

// 绘制路径
renderer->draw_path(points, color, width);
```

**批处理优化：**

```cpp
renderer->begin_batch();  // 开始批处理
// ... 多次绘制调用 ...
renderer->end_batch();    // 结束批处理
renderer->flush();        // 刷新渲染命令
```

**裁剪区域：**

```cpp
renderer->push_scissor(rect);  // 推入裁剪区域
// ... 绘制（会被裁剪） ...
renderer->pop_scissor();       // 弹出裁剪区域
```

**性能统计：**

```cpp
size_t draw_calls = renderer->get_draw_call_count();
size_t vertices = renderer->get_vertex_count();
renderer->reset_stats();
```

### ui_event - 事件系统

统一的事件结构，支持鼠标、键盘、窗口等多种事件类型。

**事件类型：**

```cpp
enum class ui_event_type {
    mouse_button_down, mouse_button_up, mouse_motion, mouse_wheel,
    mouse_enter, mouse_leave,
    key_down, key_up, text_input,
    focus_gain, focus_loss,
    window_resize, window_close,
    custom
};
```

**事件工厂方法：**

```cpp
// 鼠标事件
ui_event::mouse_down(x, y, button);
ui_event::mouse_up(x, y, button);
ui_event::mouse_move(x, y);
ui_event::mouse_wheel(x, y, wheel_x, wheel_y);

// 键盘事件
ui_event::key_down(key_code, repeat);
ui_event::key_up(key_code);
ui_event::text_input(text);

// 窗口事件
ui_event::window_resize(width, height);
ui_event::window_close();
ui_event::focus_gain();
ui_event::focus_loss();
```

**事件数据访问（类型安全）：**

```cpp
// 使用 variant 存储事件数据
ui_event e = ui_event::mouse_down(100, 200, 1);

// 类型安全访问器
const ui_mouse_data* m = e.mouse();
if (m) {
    int x = m->x;
    int y = m->y;
    int button = m->button;
}

const ui_key_data* k = e.key();
if (k) {
    int key_code = k->key_code;
    bool repeat = k->repeat;
}
```

**事件处理器：**

```cpp
using ui_event_handler = std::function<bool(const ui_event&)>;

// 添加事件监听器
context->add_event_listener(ui_event_type::mouse_button_down,
    [](const ui_event& e) {
        auto* m = e.mouse();
        printf("鼠标点击: (%d, %d)\n", m->x, m->y);
        return true;  // 事件已消费
    });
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
        // 类型信息
        virtual control_type get_type() const = 0;
        
        // 文本属性
        virtual void set_text(const std::string& text);
        virtual const std::string& get_text() const;
        
        // 位置和尺寸
        virtual void set_position(int x, int y);
        virtual void set_size(int w, int h);
        virtual void set_bounds(const rect& r);
        virtual rect get_bounds() const;
        
        // 渲染（核心方法）
        virtual void render(ui_renderer* renderer) = 0;
        
        // 事件处理
        virtual bool handle_event(ui_event& e);
        virtual bool on_mouse_down(ui_event& e);
        virtual bool on_mouse_up(ui_event& e);
        virtual bool on_mouse_move(ui_event& e);
        virtual bool on_key_down(ui_event& e);
        
        // 碰撞检测
        virtual bool hit_test(int x, int y) const;
        
        // 可见性和启用状态
        virtual void set_visible(bool visible);
        virtual void set_enabled(bool enabled);
        virtual control_state get_state() const;
        
        // 样式应用
        virtual void apply_style(const color& bg, const color& text, const color& border);
    };
}
```

### 内置控件

| 控件 | 文件 | 说明 |
|------|------|------|
| `button` | button.h | 按钮控件，支持点击回调、状态样式、内边距 |
| `label` | label.h | 文本标签，支持对齐、阴影、换行 |
| `text_editor` | text_editor.h | VSCode 风格文本编辑器，Dark+ 主题，C++ 语法高亮 |
| `panel` | panel.h | 面板容器，支持标题栏 |
| `split_panel` | panel.h | 分割面板，支持拖拽调整 |
| `scroll_list` | scroll_list.h | 滚动列表 |
| `toolbar` | toolbar.h | 工具栏 |
| `popup` | popup.h | 弹出窗口 |
| `context_menu` | context_menu.h | 右键菜单 |
| `i18n_label` | i18n_label.h | 国际化标签 |
| `text_display` | text_display.h | 文本显示控件（打字机效果） |
| `layout` | layout.h | 布局管理 |

### 样式系统

WindowUI 使用 CSS-like 样式系统，支持样式继承和组合。

**基础样式结构：**

```cpp
struct style {
    // 颜色
    color bg_color = color::transparent();
    color text_color = color::white();
    color border_color = color::transparent();
    
    // 边框
    int border_width = 0;
    int border_radius = 0;
    
    // 字体
    std::string font_family = "default";
    int font_size = 16;
    
    // 内边距
    layout_margin padding;
    
    // 获取有效字体（从 font_manager 查询）
    ui_font* get_effective_font() const;
};
```

**按钮样式：**

```cpp
struct button_style : public style {
    color normal_bg = color::from_hex(0x404040);
    color hover_bg = color::from_hex(0x606060);
    color press_bg = color::from_hex(0x303030);
};

// 使用示例
button btn;
button_style style;
style.normal_bg = color::from_hex(0x2196F3);
style.hover_bg = color::from_hex(0x1976D2);
style.press_bg = color::from_hex(0x0D47A1);
style.text_color = color::white();
style.border_radius = 4;
btn.set_style(style);
```

**标签样式：**

```cpp
struct label_style : public style {
    color shadow_color = color::transparent();
    bool font_bold = false;
    bool font_italic = false;
    bool font_underline = false;
    text_align_mode text_align = text_align_mode::left;
    bool word_wrap = false;
    bool text_ellipsis = false;
    int shadow_offset_x = 0;
    int shadow_offset_y = 0;
};

// 使用示例
label lbl;
label_style style;
style.text_color = color::from_hex(0xFF5722);
style.font_size = 24;
style.font_bold = true;
style.text_align = text_align_mode::center;
lbl.set_style(style);
```

### 字体管理器

统一的字体管理器，支持多种字体格式。

```cpp
namespace ui {
    class font_manager {
    public:
        static font_manager& instance();
        
        // 注册字体
        void register_font(const std::string& family, int size, ui_font* font);
        
        // 查询字体
        ui_font* get_font(const std::string& family, int size);
        
        // 加载字体文件
        ui_font* load_font(const std::string& path, int size);
        
        // 设置默认字体
        void set_default_font(const std::string& family);
    };
}
```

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

- **版本**: 2.3.0
- **更新日期**: 2026-06

## 注意事项

1. 使用前需确保对应后端已正确初始化
2. 控件渲染需在 `begin_frame()` 和 `end_frame()` 之间调用
3. 事件处理返回 `true` 表示事件已消费，阻止继续传播
4. 后端选择应在编译时通过宏定义控制（如 `UI_BACKEND_SDL2`）
5. 样式系统支持继承，子样式会继承父样式的所有属性
6. 字体管理器是单例，建议在应用启动时初始化
