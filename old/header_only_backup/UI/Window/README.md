# WindowUI 窗口界面系统

**版本：** 3.2  
**架构风格：** 抽象层 + 后端注册 + 场景管理  
**依赖：** RHI（SDL2/OpenGL 后端）、抽象 UI 核心层、stb_image/stb_truetype  
**最后更新：** 2026-05-04

---

## 简介

WindowUI 是一个基于 **抽象层架构** 的窗口 UI 系统，通过核心层抽象接口与具体后端解耦。它提供了一套完整的场景管理和控件系统，可用于构建交互式图形界面应用，支持 SDL2 和 RHI 后端。

### 设计哲学

```
核心抽象层 (ui_context, ui_device, ui_renderer)
    ↓ 通过后端注册器
具体后端 (SDL2, RHI, OpenGL)
    ↓ 通过窗口适配器
窗口系统 (RHI 窗口, SDL2 窗口)
    ↓ 场景管理
场景管理器 (单例, 状态机)
    ↓ 控件系统
控件模型 (状态机, 工厂模式)
```

核心思想：
1. **依赖倒置**：核心层不依赖具体后端，通过抽象接口解耦
2. **后端注册**：通过 `ui_backend_registry` 动态注册后端实现
3. **窗口适配**：通过 `ui_window_adapter` 支持外部窗口接管
4. **场景管理**：每个场景是一个独立的 UI 画布，代表一个界面
5. **控件模型化**：控件由模型管理类型，通过工厂模式加载

---

## 快速开始

### 最小示例

```cpp
#include "ui/window/scence.h"
#include "ui/window/control.h"
#include "ui/window/core/ui_core.h"

// 自定义场景
class my_scene : public ui::scene {
public:
    void on_enter() override {
        ui::scene::on_enter();

        // 创建按钮
        auto* btn = add_control<ui::control::button>("点击我");
        btn->set_position(200, 200);
        btn->set_size(200, 50);
        btn->on_click([]() {
            print(MES::_inf, "按钮被点击了！");
        });

        // 创建标签
        auto* label = add_control<ui::control::label>("欢迎使用 WindowUI");
        label->set_position(200, 100);
        label->set_size(300, 40);
    }
};

int main() {
    // 创建 SDL2 上下文
    auto context = ui::create_ui_context(ui::ui_backend_type::sdl2);
    
    // 初始化窗口
    ui::ui_config config;
    config.title = "WindowUI 示例";
    config.width = 800;
    config.height = 600;
    
    if (!context->initialize(config)) {
        return -1;
    }

    // 创建场景管理器
    ui::scene_manager manager(context.get());
    
    // 注册并切换场景
    manager.register_scene("main", new my_scene());
    manager.change_scene("main");

    // 启动主循环
    manager.run();
    
    // 清理
    context->shutdown();

    return 0;
}
```

---

## 核心组件

### 核心抽象层

#### UI 上下文 (ui_context)

抽象接口，负责窗口创建、事件处理和帧控制。

```cpp
// 创建上下文
auto context = ui::create_ui_context(ui::ui_backend_type::sdl2);

// 初始化窗口
ui::ui_config config;
config.title = "窗口标题";
config.width = 800;
config.height = 600;
context->initialize(config);

// 帧控制
context->begin_frame();
// ... 渲染 ...
context->end_frame();
context->present();

// 事件处理
context->process_events();

// 窗口控制
context->set_title("新标题");
context->set_size(1024, 768);
```

#### UI 设备 (ui_device)

抽象接口，负责资源创建和管理。

```cpp
auto* device = context->get_device();

// 创建纹理
auto texture = device->create_texture(100, 100, ui::texture_format::rgba8);

// 加载纹理
auto texture = device->load_texture("res/image.png");

// 创建字体
auto font = device->create_font("res/font.ttf", 16);

// 获取默认字体
auto default_font = device->get_default_font();

// 资源统计
size_t texture_count = device->get_texture_count();
size_t memory_usage = device->get_memory_usage();
```

#### UI 渲染器 (ui_renderer)

抽象接口，负责绘制命令。

```cpp
auto* renderer = context->get_renderer();

// 绘制矩形
renderer->draw_rect({100, 100, 200, 50}, ui::color::blue());

// 绘制文本
renderer->draw_text("Hello World", {100, 100}, font, ui::color::white());

// 绘制纹理
renderer->draw_texture(texture.get(), {100, 100, 200, 150});

// 绘制图片（支持多种缩放模式）
renderer->draw_image(texture.get(), {100, 100, 200, 150}, ui::ui_scale_mode::fit);

// 旋转绘制图片
renderer->draw_image_rotated(texture.get(), {100, 100, 200, 150}, 45.0f, ui::color::white());

// 裁剪区域
renderer->set_clip_rect(&rect);
renderer->reset_clip_rect();
```

### 后端注册器 (ui_backend_registry)

管理后端实现的注册和创建。

```cpp
// 检查后端是否已注册
bool registered = ui::ui_backend_registry::instance().is_backend_registered(
    ui::ui_backend_type::sdl2);

// 创建后端上下文
auto context = ui::ui_backend_registry::instance().create_context(
    ui::ui_backend_type::sdl2);

// 获取已注册的后端类型
auto types = ui::ui_backend_registry::instance().get_registered_types();
```

### 窗口适配器 (ui_window_adapter)

支持从外部窗口创建 UI 上下文。

```cpp
// 创建 SDL2 窗口适配器
auto adapter = ui::create_sdl2_adapter(rhi_window);

// 初始化适配器
ui::ui_window_adapter_config config;
adapter->initialize(config);

// 获取 UI 上下文
auto* context = adapter->get_ui_context();

// 事件转发
adapter->set_event_callback([](const ui::ui_event& event) {
    // 处理 UI 事件
});
```

### 场景管理器 (scene_manager)

单例模式，负责场景生命周期管理和主事件循环。

```cpp
// 创建场景管理器
ui::scene_manager manager(context.get());

// 注册场景
manager.register_scene("menu", new menu_scene());
manager.register_scene("game", new game_scene());

// 切换场景
manager.change_scene("menu");

// 场景栈操作
manager.push_scene("settings");  // 压入（暂停当前）
manager.pop_scene();             // 弹出（恢复上一个）

// 运行主循环
manager.run();
```

### 场景 (scene)

每个场景是一个独立的 UI 画布，管理控件的生命周期和事件分发。

```cpp
class my_scene : public ui::scene {
    // 生命周期
    void on_enter() override { /* 进入场景时调用 */ }
    void on_exit() override  { /* 退出场景时调用 */ }
    void update(float dt) override { /* 每帧更新 */ }
    void render(ui_renderer* renderer) override { /* 自定义渲染 */ }

    // 事件处理
    bool handle_event(ui_event& e) override { /* 自定义事件 */ }
};
```

### 控件系统 (control)

控件采用 **模型-视图** 分离的设计：

#### 控件模型 (control::model)

```cpp
// 创建控件模型
auto model = std::make_unique<ui::control::model>();
model->load(ui::control_type::button);  // 加载按钮

// 设置位置和尺寸
model->set_position(100, 100);
model->set_size(200, 50);

// 设置状态
model->set_state(ui::control_state::disabled);

// 获取具体控件
auto* btn = model->get<ui::control::button>();
btn->set_text("确定");
btn->on_click([]() { /* 点击回调 */ });
```

#### 内置控件类型

| 控件类型 | 枚举值 | 类名 | 说明 |
|---------|--------|------|------|
| 按钮 | `button` | `ui::control::button` | 三态渲染、点击回调 |
| 标签 | `label` | `ui::control::label` | 文本显示、颜色设置 |
| 国际化标签 | `label` | `ui::control::i18n_label` | 自动翻译 |
| 国际化按钮 | `button` | `ui::control::i18n_button` | 自动翻译 |
| 弹窗 | `custom` | `ui::control::popup` | 模态弹窗、输入弹窗、确认弹窗、选择弹窗 |
| 弹窗管理器 | - | `ui::control::popup_manager` | 弹窗单例管理器 |
| 工具栏 | `custom` | `ui::control::toolbar` | 按钮容器、分隔符、活动状态 |
| 状态栏 | `custom` | `ui::control::status_bar` | 多区域文本显示 |
| 可滚动列表 | `list_view` | `ui::control::scroll_list` | 滚动支持、选择回调、图标显示 |
| 上下文菜单 | `custom` | `ui::control::context_menu` | 右键菜单、快捷键、分隔符 |
| 面板 | `panel` | `ui::control::panel` | 标题栏、内容区域 |
| 分割面板 | `panel` | `ui::control::split_panel` | 水平/垂直分割、可拖拽分隔条 |

#### 布局管理器

| 布局类型 | 类名 | 说明 |
|---------|------|------|
| 水平布局 | `ui::layout::horizontal_layout` | 水平排列控件 |
| 垂直布局 | `ui::layout::vertical_layout` | 垂直排列控件、支持拉伸 |
| 网格布局 | `ui::layout::grid_layout` | 网格排列控件 |
| 边框布局 | `ui::layout::border_layout` | 五区域布局（上、下、左、右、中） |
| 锚点布局 | `ui::layout::anchor_layout` | 锚点定位、自动填充 |

#### 控件状态

```
normal → hovered → pressed → focused
                      ↓
                  disabled / hidden
```

#### 控件工厂

```cpp
// 注册自定义控件
factory_registry::instance().register_factory(
    control_type::custom,
    new factory_impl<my_custom_control>()
);
```

---

## 后端实现

### SDL2 后端

完整的 SDL2 渲染后端实现。

```cpp
// 创建 SDL2 上下文
auto context = ui::create_ui_context(ui::ui_backend_type::sdl2);

// 初始化
ui::ui_config config;
context->initialize(config);

// 获取 SDL2 特定功能
auto* sdl2_context = dynamic_cast<ui::sdl2_context*>(context.get());
SDL_Renderer* renderer = sdl2_context->get_sdl_renderer();
```

### RHI 后端

基于 RHI 模块的渲染后端，支持 OpenGL 窗口。

```cpp
// 创建 RHI 上下文
auto context = ui::create_ui_context(ui::ui_backend_type::opengl);

// 从 RHI 窗口初始化
context->initialize_from_native(window_handle, context_handle);

// UI 叠加渲染
context->begin_frame();
// ... 渲染 3D 场景 ...
// ... 渲染 UI ...
context->end_frame();
```

---

## 事件系统

### 事件类型

```cpp
// 鼠标事件
ui_event::create_mouse_down(x, y, button);
ui_event::create_mouse_up(x, y, button);
ui_event::create_mouse_move(x, y);
ui_event::create_mouse_wheel(x, y, wheel_x, wheel_y);

// 键盘事件
ui_event::create_key_down(key_code, scan_code, modifiers, repeat);
ui_event::create_key_up(key_code, scan_code, modifiers);
ui_event::create_text_input(text);

// 窗口事件
ui_event::create_window_resize(width, height);
ui_event::create_window_close();
```

### 事件处理

```cpp
// 在场景中处理事件
bool handle_event(ui_event& e) override {
    switch (e.type) {
        case ui_event_type::mouse_button_down:
            // 处理鼠标按下
            break;
        case ui_event_type::key_down:
            // 处理键盘按下
            break;
        default:
            return false;
    }
    return true;
}
```

---

## 国际化 (i18n)

复用 config 模块的语言通配功能：

```cpp
// 创建国际化标签
auto* label = add_control<ui::control::i18n_label>();
label->set_source_text("开始游戏");  // 自动翻译

// 切换语言
config::set_language("en_US");

// 更新所有控件的翻译
for (auto& ctrl : scene->get_controls()) {
    if (auto* i18n = dynamic_cast<ui::control::i18n_label*>(
            ctrl->get<ui::control::control_base>())) {
        i18n->update_translation();
    }
}
```

语言文件示例：

```json
// res/language/en_US.json
{
    "开始游戏": "Start Game",
    "设置": "Settings",
    "退出": "Quit"
}
```

---

## 文件结构

```
UI/Window/
├── README.md                    # 本文件
├── windowui开发方向.md           # 开发方向规划
├── control.h                    # 控件系统统一入口（包含所有控件头文件）
├── scence.h                     # 场景管理器（单例、场景栈、事件分发）
├── core/                        # 核心抽象层（接口定义）
│   ├── ui_core.h                # 核心层统一入口（聚合所有核心头文件）
│   ├── ui_types.h               # 类型定义（枚举、颜色、几何体、配置、异常）
│   ├── ui_context.h             # 上下文抽象接口（生命周期、帧控制）
│   ├── ui_device.h              # 设备抽象接口（资源创建：纹理、字体）
│   ├── ui_renderer.h            # 渲染器抽象接口（绘制命令：矩形、文本、纹理、圆形）
│   └── ui_event.h               # 事件系统（鼠标、键盘、窗口事件、工厂方法）
├── backend/                     # 后端实现
│   ├── backend_registry.h       # 后端注册器（单例、工厂函数动态注册）
│   ├── sdl2/                    # SDL2 后端（6 个文件）
│   │   ├── sdl2_backend.h       # SDL2 后端自动注册
│   │   ├── sdl2_context.h       # SDL2 上下文实现（窗口/渲染器/设备管理）
│   │   ├── sdl2_device.h        # SDL2 设备实现（纹理、字体创建）
│   │   ├── sdl2_renderer.h      # SDL2 渲染器实现（裁剪栈、混合模式）
│   │   ├── sdl2_texture.h       # SDL2 纹理实现（SDL_Texture 封装）
│   │   └── sdl2_font.h          # SDL2 字体实现（TTF_Font、字形缓存）
│   └── rhi/                     # RHI/OpenGL 后端（6 个文件）
│       ├── rhi_backend.h        # RHI 后端自动注册
│       ├── rhi_ui_context.h     # RHI 上下文实现（OpenGL 上下文管理）
│       ├── rhi_ui_device.h      # RHI 设备实现（纹理、字体、默认字体）
│       ├── rhi_ui_renderer.h    # RHI 渲染器实现（OpenGL 管线、着色器、VBO/VAO）
│       ├── rhi_ui_texture_impl.h # RHI 纹理实现（stb_image、OpenGL 纹理管理）
│       └── rhi_ui_font_impl.h   # RHI 字体实现（stb_truetype、系统字体扫描器）
├── adapter/                     # 窗口适配器（桥接 RHI 窗口与 UI 层）
│   ├── ui_window_adapter.h      # 适配器抽象基类（模板基类、配置结构体）
│   ├── sdl2_window_adapter.h    # SDL2 窗口适配器（事件转发、图片绘制）
│   └── opengl_window_adapter.h  # OpenGL 窗口适配器（RHI 上下文集成）
├── control/                     # 控件系统（模型-视图分离）
│   ├── base.h                   # 控件基类（类型信息、事件处理、命中测试）
│   ├── model.h                  # 控件模型与工厂系统（工厂注册表、控件容器）
│   └── model/                   # 具体控件实现
│       ├── button.h             # 按钮控件（三态渲染、点击回调、圆角绘制）
│       ├── label.h              # 标签控件（文本对齐、颜色设置）
│       ├── i18n_label.h         # 国际化标签（自动翻译、语言切换）
│       ├── popup.h              # 弹窗控件（模态弹窗、输入弹窗、确认弹窗、选择弹窗、弹窗管理器）
│       ├── toolbar.h            # 工具栏和状态栏控件（按钮容器、分隔符、多区域文本）
│       ├── scroll_list.h        # 可滚动列表控件（滚动支持、选择回调、图标显示）
│       ├── context_menu.h       # 上下文菜单控件（右键菜单、快捷键、分隔符）
│       ├── panel.h              # 面板控件（标题栏、内容区域、分割面板）
│       └── layout.h             # 布局管理器（水平、垂直、网格、边框、锚点布局）
└── utils/                       # 工具函数
    ├── color.h                  # 颜色工具（线性插值、ABGR 格式转换）
    ├── geometry.h               # 几何工具（矩形求交、矩形合并）
    └── event_converter.h        # RHI→UI 事件转换器（鼠标、键盘、窗口事件）
```

---

## 依赖

### 核心依赖
- **RHI 模块**：窗口系统（sdl2::window、glfw::window）、事件系统（event_manager）、OpenGL 上下文管理
- **SDL2**：窗口创建、事件处理、渲染（SDL2 后端必需）
- **OpenGL**：图形渲染（RHI 后端必需）
- **GLEW**：OpenGL 扩展加载（RHI 后端必需）

### 第三方库
- **stb_image**：RHI 后端图片加载（PNG/JPG/BMP/TGA 格式支持）
- **stb_truetype**：RHI 后端 TrueType 字体渲染与字形光栅化

### 项目模块
- **message 模块**：日志输出（MES::_inf、MES::_wrn、MES::_err）
- **config 模块**：国际化语言支持（config::LanguageManager，可选）

### 编译要求
- **C++ 标准**：C++23
- **编译器**：MSVC 18+（Visual Studio 2026）、GCC 12+、Clang 15+
- **平台**：Windows（主要）、Linux（适配中）、macOS（预留）

---

## 开发状态

### 已完成

- ✅ 核心抽象层接口定义（ui_context、ui_device、ui_renderer、ui_event）
- ✅ SDL2 后端完整实现（sdl2_context、sdl2_device、sdl2_renderer、sdl2_texture、sdl2_font）
- ✅ RHI 后端完整实现（rhi_ui_context、rhi_ui_device、rhi_ui_renderer、rhi_ui_texture_impl、rhi_ui_font_impl）
- ✅ 窗口适配器系统（ui_window_adapter 抽象基类、sdl2_window_adapter、opengl_window_adapter）
- ✅ 控件系统重构（control_base、control_model、factory_registry、model-view 分离）
- ✅ 场景管理系统（scene_manager 单例、场景栈、生命周期管理）
- ✅ 事件系统（鼠标、键盘、窗口事件，支持 RHI 事件转换）
- ✅ 国际化支持（i18n_label、i18n_button，集成 config::LanguageManager）
- ✅ RHI 纹理实现（rhi_ui_texture_impl：stb_image 加载 PNG/JPG/BMP/TGA、从内存创建、空白纹理）
- ✅ RHI 设备实现（rhi_ui_device：纹理、字体、默认字体管理）
- ✅ 图片绘制与缩放模式（draw_image 支持 stretch/fit/fill/center）
- ✅ 旋转图片绘制（draw_image_rotated）
- ✅ 系统字体扫描器（system_font_scanner 跨平台目录扫描，支持 .ttf/.otf/.ttc/.woff/.woff2）
- ✅ 事件系统增强（ui_key_code 枚举、窗口关闭事件、简化版工厂方法）
- ✅ 适配器完善（shutdown 实现、事件参数类型修复、clear_color 初始化修复）
- ✅ 测试系统（RHI 集成测试、新功能测试、图片交互演示，共 7 个测试项）
- ✅ 弹窗系统（popup：模态弹窗、输入弹窗、确认弹窗、选择弹窗、popup_manager 单例）
- ✅ 工具栏控件（toolbar：按钮容器、分隔符、活动状态、回调支持）
- ✅ 状态栏控件（status_bar：多区域文本显示、自动布局）
- ✅ 可滚动列表控件（scroll_list：滚动支持、选择回调、图标显示、键盘导航）
- ✅ 上下文菜单控件（context_menu：右键菜单、快捷键显示、分隔符、键盘导航）
- ✅ 面板控件（panel：标题栏、内容区域、分割面板支持拖拽）
- ✅ 布局管理器（horizontal_layout、vertical_layout、grid_layout、border_layout、anchor_layout）

### 进行中

- 🔄 样式系统设计（主题切换、样式继承）
- 🔄 调试工具集成（控件树查看、性能统计）
- 🔄 图片控件（image_control）实现

### 规划中

- 📋 网格布局（grid_layout）
- 📋 主题管理（theme_manager）
- 📋 可访问性支持（accessibility）
- 📋 性能优化（批处理绘制、纹理图集）
- 📋 输入框控件（text_input）
- 📋 滑块控件（slider）
- 📋 下拉菜单控件（dropdown）
- 📋 进度条控件（progress_bar）
- 📋 复选框控件（checkbox）
- 📋 选项卡控件（tab_control）

---

## 测试

测试入口位于 `mylib/tests/` 目录：

- **ui_tests.h** - SDL2 后端基础测试：验证 SDL2 上下文创建和渲染
- **rhi_ui_tests.h** - RHI 集成测试：验证 UI 叠加在 3D 场景上、控件交互、场景切换、事件处理
- **rhi_ui_features_tests.h** - RHI 新功能测试：纹理创建（从文件/内存/空白）、图片缩放模式（stretch/fit/fill/center）、系统字体扫描、RHI 设备功能、图片交互演示

### 测试项（共 15 个）

测试项已注册到导航系统 `ui.window` 子模块中：

**基础测试：**
1. **SDL2 上下文创建测试** - 验证 SDL2 上下文初始化
2. **SDL2 渲染器绘制测试** - 验证矩形、圆形、线条绘制
3. **SDL2 字体渲染测试** - 验证字体加载和文本渲染
4. **交互式演示（含图片）** - 交互式 UI 演示

**RHI 功能测试：**
5. **纹理创建测试** - 验证 RHI 纹理从文件和内存创建
6. **图片缩放模式测试** - 验证 stretch/fit/fill/center 四种缩放模式
7. **系统字体扫描测试** - 验证跨平台字体目录扫描和字体加载
8. **RHI 设备测试** - 验证 rhi_ui_device 的纹理、字体、默认字体管理
9. **图片交互演示** - 交互式图片缩放和旋转演示
10. **运行所有测试** - 运行所有 WindowUI 测试用例

**新控件测试：**
11. **弹窗系统测试** - 验证模态弹窗、输入弹窗、确认弹窗、选择弹窗
12. **工具栏控件测试** - 验证按钮容器、分隔符、活动状态
13. **状态栏控件测试** - 验证多区域文本显示
14. **可滚动列表测试** - 验证滚动支持、选择回调、图标显示
15. **上下文菜单测试** - 验证右键菜单、快捷键、分隔符
16. **面板控件测试** - 验证普通面板、分割面板
17. **布局管理器测试** - 验证水平、垂直、网格、边框布局
18. **弹窗管理器测试** - 验证弹窗单例管理器

### 运行测试

```bash
# 在导航系统中选择测试
mylib.exe
# → 选择 "ui.window" 子模块
# → 选择对应测试项

# 命令行模式
mylib.exe --list          # 列出所有测试
mylib.exe --test <ID>     # 运行指定测试
```

### stb 实现文件

**stb_impl.cpp** - 单独的 stb_image/stb_truetype 实现文件，避免多个头文件中的重复定义问题。

---

## 文档

- [WindowUI 开发方向规划](windowui开发方向.md)
- [RHI 开发方向规划](../../rhi/RHI%20开发方向.md)
- [UI 序列化设计](ui_serialization_design.md)
- [WindowUI 字体渲染问题报告](../../WindowUI字体渲染问题报告.md)
- [RHI 模块 README](../../rhi/readme.md)
- [Linux 跨平台适配报告](../../Linux跨平台适配报告.md)