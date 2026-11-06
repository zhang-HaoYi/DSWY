# window

> 模块文件：`include/rhi/sdl2/window.h`（声明） / 无独立 `.cpp`
> 职责：定义 window 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/sdl2/window.h` 的职责是：定义 window 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `window` | sdl2 窗口派生类 | 具体后端或调用方按接口使用 |

设计要点：

- `window`：sdl2 窗口派生类

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/sdl2/window.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `SDL_syswm.h` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class window`

sdl2 窗口派生类

无公开字段。

## 4. API 参考

### `window`

继承关系：`public win::window`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~window()` | 无 | `析构` | 未提供说明 |
| `SDL_Window* get_window() const` | 无 | `SDL_Window*` | 获取SDL2窗口句柄 |
| `public: window(const std::string& title, int width, int height, int x = SDL_WINDOWPOS_UNDEFINED, int y = SDL_WINDOWPOS_UNDEFINED, Uint32 flags = SDL_WINDOW_SHOWN, win::backend_rendering backend= win::backend_rendering::none) { framework_type_ = win::window_framework_type::sdl2; this->w = width; this->h = height; this->x = x; this->y = y; if (init.is_initialized() == false) { print(MES::_err, "<SDL2_WINDOW> SDL2初始化失败"); return; } switch (backend) { case win::backend_rendering::none: print(MES::_err, "<SDL2_WINDOW> 未指定渲染后端"); return; case win::backend_rendering::sdl2: print(MES::_inf, "<SDL2_WINDOW> 选择sdl2渲染后端"); break; case win::backend_rendering::opengl: SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4); SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 6); SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE); SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1); flags \|= SDL_WINDOW_OPENGL; break; case win::backend_rendering::vulkan: print(MES::_err, "<SDL2_WINDOW> 未实现"); return; #ifdef _WIN32 case win::backend_rendering::directx12: print(MES::_inf, "<SDL2_WINDOW> 选择DirectX 12渲染后端"); flags \|= SDL_WINDOW_RESIZABLE; break; #endif default: print(MES::_err, "<SDL2_WINDOW> 未知渲染后端"); return; } m_window = SDL_CreateWindow(title.c_str(), x, y, width, height, flags); if (!m_window) { print(MES::_err, "<SDL2_Window> 创建窗口失败: " + std::string(SDL_GetError())); throw std::runtime_error("Failed to create SDL2 window: " + std::string(SDL_GetError())); } #ifdef _WIN32 SDL_SysWMinfo wmInfo; SDL_VERSION(&wmInfo.version); if (SDL_GetWindowWMInfo(m_window, &wmInfo)) { m_hwnd = wmInfo.info.win.window; print(MES::_inf, "<SDL2_Window> 获取Windows原生窗口句柄成功"); } else { print(MES::_war, "<SDL2_Window> 获取Windows原生窗口句柄失败: " + std::string(SDL_GetError())); } #endif switch (backend) { case win::backend_rendering::opengl: m_gl_context = SDL_GL_CreateContext(m_window); if (!m_gl_context) { print(MES::_err, "<SDL2_Window> 创建 OpenGL 上下文失败: " + std::string(SDL_GetError())); SDL_DestroyWindow(m_window); throw std::runtime_error("Failed to create OpenGL context: " + std::string(SDL_GetError())); } break; case win::backend_rendering::vulkan: break; case win::backend_rendering::sdl2: m_renderer = SDL_CreateRenderer(m_window, -1, SDL_RENDERER_ACCELERATED); if (!m_renderer) { print(MES::_war, "<SDL2_Window> 创建硬件加速渲染器失败，使用软件渲染"); m_renderer = SDL_CreateRenderer(m_window, -1, SDL_RENDERER_SOFTWARE); } if (!m_renderer) { print(MES::_err, "<SDL2_Window> 创建渲染器失败: " + std::string(SDL_GetError())); SDL_DestroyWindow(m_window); throw std::runtime_error("Failed to create SDL2 renderer: " + std::string(SDL_GetError())); } break; #ifdef _WIN32 case win::backend_rendering::directx12: print(MES::_inf, "<SDL2_Window> DirectX 12模式，跳过SDL渲染器创建"); break; #endif } print(MES::_inf, "<SDL2_Window> 创建窗口成功"); m_event_dispatcher = std::make_unique<event_dispatcher>(); m_event_dispatcher->on_window_resize([this](win::window_resize_event& event) { this->w = event.get_width(); this->h = event.get_height(); print(MES::_inf, "<SDL2_Window> 窗口大小变更: " + std::to_string(this->w) + "x" + std::to_string(this->h)); }); m_event_dispatcher->on_window_close([this]([[maybe_unused]] win::window_close_event& event) { print(MES::_inf, "<SDL2_Window> 窗口关闭事件"); }); m_event_dispatcher->on_quit([this]([[maybe_unused]] win::quit_event& event) { print(MES::_inf, "<SDL2_Window> 退出事件"); }); }` | title: const std::string&, width: int, height: int, x: int = SDL_WINDOWPOS_UNDEFINED, y: int = SDL_WINDOWPOS_UNDEFINED, flags: Uint32 = SDL_WINDOW_SHOWN, h: win::backend_rendering backend= win::backend_rendering::none) { framework_type_ = win::window_framework_type::sdl2; this->w = width; this->h = height; this->x = x; this->y = y; if (init.is_initialized() == false) { print(MES::_err, "<SDL2_WINDOW> SDL2初始化失败"); return; } switch (backend) { case win::backend_rendering::none: print(MES::_err, "<SDL2_WINDOW> 未指定渲染后端"); return; case win::backend_rendering::sdl2: print(MES::_inf, "<SDL2_WINDOW> 选择sdl2渲染后端"); break; case win::backend_rendering::opengl: SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4); SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 6); SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE); SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1); flags \|= SDL_WINDOW_OPENGL; break; case win::backend_rendering::vulkan: print(MES::_err, "<SDL2_WINDOW> 未实现"); return; #ifdef _WIN32 case win::backend_rendering::directx12: print(MES::_inf, "<SDL2_WINDOW> 选择DirectX 12渲染后端"); flags \|= SDL_WINDOW_RESIZABLE; break; #endif default: print(MES::_err, "<SDL2_WINDOW> 未知渲染后端"); return; } m_window = SDL_CreateWindow(title.c_str(), x, y, width, height, flags); if (!m_window) { print(MES::_err, "<SDL2_Window> 创建窗口失败: " + std::string(SDL_GetError())); throw std::runtime_error("Failed to create SDL2 window: " + std::string(SDL_GetError())); } #ifdef _WIN32 SDL_SysWMinfo wmInfo; SDL_VERSION(&wmInfo.version); if (SDL_GetWindowWMInfo(m_window, &wmInfo)) { m_hwnd = wmInfo.info.win.window; print(MES::_inf, "<SDL2_Window> 获取Windows原生窗口句柄成功"); } else { print(MES::_war, "<SDL2_Window> 获取Windows原生窗口句柄失败: " + std::string(SDL_GetError())); } #endif switch (backend) { case win::backend_rendering::opengl: m_gl_context = SDL_GL_CreateContext(m_window); if (!m_gl_context) { print(MES::_err, "<SDL2_Window> 创建 OpenGL 上下文失败: " + std::string(SDL_GetError())); SDL_DestroyWindow(m_window); throw std::runtime_error("Failed to create OpenGL context: " + std::string(SDL_GetError())); } break; case win::backend_rendering::vulkan: break; case win::backend_rendering::sdl2: m_renderer = SDL_CreateRenderer(m_window, -1, SDL_RENDERER_ACCELERATED); if (!m_renderer) { print(MES::_war, "<SDL2_Window> 创建硬件加速渲染器失败，使用软件渲染"); m_renderer = SDL_CreateRenderer(m_window, -1, SDL_RENDERER_SOFTWARE); } if (!m_renderer) { print(MES::_err, "<SDL2_Window> 创建渲染器失败: " + std::string(SDL_GetError())); SDL_DestroyWindow(m_window); throw std::runtime_error("Failed to create SDL2 renderer: " + std::string(SDL_GetError())); } break; #ifdef _WIN32 case win::backend_rendering::directx12: print(MES::_inf, "<SDL2_Window> DirectX 12模式，跳过SDL渲染器创建"); break; #endif } print(MES::_inf, "<SDL2_Window> 创建窗口成功"); m_event_dispatcher = std::make_unique<event_dispatcher>(); m_event_dispatcher->on_window_resize([this](win::window_resize_event& event) { this->w = event.get_width(); this-> = event.get_height(); print(MES::_inf, "<SDL2_Window> 窗口大小变更: " + std::to_string(this->w) + "x" + std::to_string(this->h)); }); m_event_dispatcher->on_window_close([this]([[maybe_unused]] win::window_close_event& event) { print(MES::_inf, "<SDL2_Window> 窗口关闭事件"); }); m_event_dispatcher->on_quit([this]([[maybe_unused]] win::quit_event& event) { print(MES::_inf, "<SDL2_Window> 退出事件"); } | `public:` | 未提供说明 |
| `print(MES::_err, "<SDL2_WINDOW> SDL2初始化失败")` | _err: MES::, "<SDL2_WINDOW> SDL2初始化失败": "<SDL2_WINDOW> SDL2初始化失败" | `构造` | 未提供说明 |
| `case win::backend_rendering::none: print(MES::_err, "<SDL2_WINDOW> 未指定渲染后端")` | _err: MES::, "<SDL2_WINDOW> 未指定渲染后端": "<SDL2_WINDOW> 未指定渲染后端" | `case win::backend_rendering::none:` | 未提供说明 |
| `case win::backend_rendering::sdl2: print(MES::_inf, "<SDL2_WINDOW> 选择sdl2渲染后端")` | _inf: MES::, "<SDL2_WINDOW> 选择sdl2渲染后端": "<SDL2_WINDOW> 选择sdl2渲染后端" | `case win::backend_rendering::sdl2:` | 未提供说明 |
| `case win::backend_rendering::opengl: SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4)` | SDL_GL_CONTEXT_MAJOR_VERSION: SDL_GL_CONTEXT_MAJOR_VERSION, 4: 4 | `case win::backend_rendering::opengl:` | 未提供说明 |
| `SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 6)` | SDL_GL_CONTEXT_MINOR_VERSION: SDL_GL_CONTEXT_MINOR_VERSION, 6: 6 | `构造` | 未提供说明 |
| `SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE)` | SDL_GL_CONTEXT_PROFILE_MASK: SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE: SDL_GL_CONTEXT_PROFILE_CORE | `构造` | 未提供说明 |
| `SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1)` | SDL_GL_DOUBLEBUFFER: SDL_GL_DOUBLEBUFFER, 1: 1 | `构造` | 未提供说明 |
| `case win::backend_rendering::vulkan: print(MES::_err, "<SDL2_WINDOW> 未实现")` | _err: MES::, "<SDL2_WINDOW> 未实现": "<SDL2_WINDOW> 未实现" | `case win::backend_rendering::vulkan:` | 未提供说明 |
| `#ifdef _WIN32 case win::backend_rendering::directx12: print(MES::_inf, "<SDL2_WINDOW> 选择DirectX 12渲染后端")` | _inf: MES::, "<SDL2_WINDOW> 选择DirectX 12渲染后端": "<SDL2_WINDOW> 选择DirectX 12渲染后端" | `#ifdef _WIN32 case win::backend_rendering::directx12:` | 未提供说明 |
| `#endif default: print(MES::_err, "<SDL2_WINDOW> 未知渲染后端")` | _err: MES::, "<SDL2_WINDOW> 未知渲染后端": "<SDL2_WINDOW> 未知渲染后端" | `#endif default:` | 未提供说明 |
| `m_window = SDL_CreateWindow(title.c_str(), x, y, width, height, flags)` | title.c_str(): title.c_str(), x: x, y: y, width: width, height: height, flags: flags | `m_window =` | 创建窗口 |
| `print(MES::_err, "<SDL2_Window> 创建窗口失败: " + std::string(SDL_GetError()))` | _err: MES::, "<SDL2_Window> 创建窗口失败: " + std::string(SDL_GetError()): "<SDL2_Window> 创建窗口失败: " + std::string(SDL_GetError()) | `构造` | 未提供说明 |
| `throw std::runtime_error("Failed to create SDL2 window: " + std::string(SDL_GetError()))` | "Failed to create SDL2 window: " + std::string(SDL_GetError()): "Failed to create SDL2 window: " + std::string(SDL_GetError()) | `throw` | 未提供说明 |
| `SDL_VERSION(&wmInfo.version)` | version: &wmInfo. | `构造` | 未提供说明 |
| `print(MES::_inf, "<SDL2_Window> 获取Windows原生窗口句柄成功")` | _inf: MES::, "<SDL2_Window> 获取Windows原生窗口句柄成功": "<SDL2_Window> 获取Windows原生窗口句柄成功" | `构造` | 未提供说明 |
| `print(MES::_war, "<SDL2_Window> 获取Windows原生窗口句柄失败: " + std::string(SDL_GetError()))` | _war: MES::, "<SDL2_Window> 获取Windows原生窗口句柄失败: " + std::string(SDL_GetError()): "<SDL2_Window> 获取Windows原生窗口句柄失败: " + std::string(SDL_GetError()) | `构造` | 未提供说明 |
| `case win::backend_rendering::opengl: m_gl_context = SDL_GL_CreateContext(m_window)` | m_window: m_window | `case win::backend_rendering::opengl: m_gl_context =` | 未提供说明 |
| `print(MES::_err, "<SDL2_Window> 创建 OpenGL 上下文失败: " + std::string(SDL_GetError()))` | _err: MES::, "<SDL2_Window> 创建 OpenGL 上下文失败: " + std::string(SDL_GetError()): "<SDL2_Window> 创建 OpenGL 上下文失败: " + std::string(SDL_GetError()) | `构造` | 未提供说明 |
| `SDL_DestroyWindow(m_window)` | m_window: m_window | `构造` | 未提供说明 |
| `throw std::runtime_error("Failed to create OpenGL context: " + std::string(SDL_GetError()))` | "Failed to create OpenGL context: " + std::string(SDL_GetError()): "Failed to create OpenGL context: " + std::string(SDL_GetError()) | `throw` | 未提供说明 |
| `case win::backend_rendering::sdl2: m_renderer = SDL_CreateRenderer(m_window, -1, SDL_RENDERER_ACCELERATED)` | m_window: m_window, -1: -1, SDL_RENDERER_ACCELERATED: SDL_RENDERER_ACCELERATED | `case win::backend_rendering::sdl2: m_renderer =` | sdl2 模式：创建渲染器 |
| `print(MES::_war, "<SDL2_Window> 创建硬件加速渲染器失败，使用软件渲染")` | _war: MES::, "<SDL2_Window> 创建硬件加速渲染器失败，使用软件渲染": "<SDL2_Window> 创建硬件加速渲染器失败，使用软件渲染" | `构造` | 未提供说明 |
| `m_renderer = SDL_CreateRenderer(m_window, -1, SDL_RENDERER_SOFTWARE)` | m_window: m_window, -1: -1, SDL_RENDERER_SOFTWARE: SDL_RENDERER_SOFTWARE | `m_renderer =` | 未提供说明 |
| `print(MES::_err, "<SDL2_Window> 创建渲染器失败: " + std::string(SDL_GetError()))` | _err: MES::, "<SDL2_Window> 创建渲染器失败: " + std::string(SDL_GetError()): "<SDL2_Window> 创建渲染器失败: " + std::string(SDL_GetError()) | `构造` | 未提供说明 |
| `throw std::runtime_error("Failed to create SDL2 renderer: " + std::string(SDL_GetError()))` | "Failed to create SDL2 renderer: " + std::string(SDL_GetError()): "Failed to create SDL2 renderer: " + std::string(SDL_GetError()) | `throw` | 未提供说明 |
| `#ifdef _WIN32 case win::backend_rendering::directx12: print(MES::_inf, "<SDL2_Window> DirectX 12模式，跳过SDL渲染器创建")` | _inf: MES::, "<SDL2_Window> DirectX 12模式，跳过SDL渲染器创建": "<SDL2_Window> DirectX 12模式，跳过SDL渲染器创建" | `#ifdef _WIN32 case win::backend_rendering::directx12:` | DirectX 12 不需要SDL渲染器，由DX12上下文处理 |
| `print(MES::_inf, "<SDL2_Window> 创建窗口成功")` | _inf: MES::, "<SDL2_Window> 创建窗口成功": "<SDL2_Window> 创建窗口成功" | `构造` | 未提供说明 |
| `m_event_dispatcher->on_window_resize([this](win::window_resize_event& event) { this->w = event.get_width(); this->h = event.get_height(); print(MES::_inf, "<SDL2_Window> 窗口大小变更: " + std::to_string(this->w) + "x" + std::to_string(this->h)); })` | h: [this](win::window_resize_event& event) { this->w = event.get_width(); this-> = event.get_height(); print(MES::_inf, "<SDL2_Window> 窗口大小变更: " + std::to_string(this->w) + "x" + std::to_string(this->h)); } | `m_event_dispatcher->` | 设置窗口大小变更回调 |
| `this->w = event.get_width()` | 无 | `this->w = event.` | 未提供说明 |
| `this->h = event.get_height()` | 无 | `this->h = event.` | 未提供说明 |
| `print(MES::_inf, "<SDL2_Window> 窗口大小变更: " + std::to_string(this->w) + "x" + std::to_string(this->h))` | _inf: MES::, "<SDL2_Window> 窗口大小变更: " + std::to_string(this->w) + "x" + std::to_string(this->h): "<SDL2_Window> 窗口大小变更: " + std::to_string(this->w) + "x" + std::to_string(this->h) | `构造` | 未提供说明 |
| `m_event_dispatcher->on_window_close([this]([[maybe_unused]] win::window_close_event& event) { print(MES::_inf, "<SDL2_Window> 窗口关闭事件"); })` | [this]([[maybe_unused]] win::window_close_event& event) { print(MES::_inf, "<SDL2_Window> 窗口关闭事件"); }: [this]([[maybe_unused]] win::window_close_event& event) { print(MES::_inf, "<SDL2_Window> 窗口关闭事件"); } | `m_event_dispatcher->` | 设置窗口关闭回调 |
| `print(MES::_inf, "<SDL2_Window> 窗口关闭事件")` | _inf: MES::, "<SDL2_Window> 窗口关闭事件": "<SDL2_Window> 窗口关闭事件" | `构造` | 未提供说明 |
| `m_event_dispatcher->on_quit([this]([[maybe_unused]] win::quit_event& event) { print(MES::_inf, "<SDL2_Window> 退出事件"); })` | [this]([[maybe_unused]] win::quit_event& event) { print(MES::_inf, "<SDL2_Window> 退出事件"); }: [this]([[maybe_unused]] win::quit_event& event) { print(MES::_inf, "<SDL2_Window> 退出事件"); } | `m_event_dispatcher->` | 设置退出回调 |
| `print(MES::_inf, "<SDL2_Window> 退出事件")` | _inf: MES::, "<SDL2_Window> 退出事件": "<SDL2_Window> 退出事件" | `构造` | 未提供说明 |
| `m_event_dispatcher.reset()` | 无 | `m_event_dispatcher.` | 1. 清理事件分发器 |
| `SDL_GL_DeleteContext(m_gl_context)` | m_gl_context: m_gl_context | `构造` | 未提供说明 |
| `SDL_DestroyRenderer(m_renderer)` | m_renderer: m_renderer | `构造` | 未提供说明 |
| `print(MES::_inf, "<SDL2_Window> 窗口资源已释放")` | _inf: MES::, "<SDL2_Window> 窗口资源已释放": "<SDL2_Window> 窗口资源已释放" | `构造` | 未提供说明 |
| `void process_events() { if (m_event_dispatcher) { m_event_dispatcher->process_sdl_events(); } }` | ) { if (m_event_dispatcher) { m_event_dispatcher->process_sdl_events(: ) { if (m_event_dispatcher) { m_event_dispatcher->process_sdl_events( | `void` | 处理事件 |
| `m_event_dispatcher->process_sdl_events()` | 无 | `m_event_dispatcher->` | 未提供说明 |
| `event_dispatcher* get_event_dispatcher() { return m_event_dispatcher.get(); }` | ) { return m_event_dispatcher.get(: ) { return m_event_dispatcher.get( | `event_dispatcher*` | 获取事件分发器 |
| `return m_event_dispatcher.get()` | 无 | `return m_event_dispatcher.` | 未提供说明 |
| `SDL_Renderer* get_renderer() const { return m_renderer; }` | 无 | `SDL_Renderer*` | 获取SDL2渲染器句柄 |
| `SDL_GLContext get_gl_context() const { return m_gl_context; }` | 无 | `SDL_GLContext` | 获取OpenGL上下文 |
| `bool make_context_current() override { if (m_window && m_gl_context) { return SDL_GL_MakeCurrent(m_window, m_gl_context) == 0; } return false; }` | m_window: ) override { if (m_window && m_gl_context) { return SDL_GL_MakeCurrent(, m_gl_context: m_gl_context | `bool` | 使OpenGL上下文成为当前上下文 |
| `bool release_context() override { return SDL_GL_MakeCurrent(nullptr, nullptr) == 0; }` | nullptr: ) override { return SDL_GL_MakeCurrent(, nullptr: nullptr | `bool` | 解除当前上下文绑定 |
| `void swap_buffers() override { if (m_window) { SDL_GL_SwapWindow(m_window); } }` | m_window: ) override { if (m_window) { SDL_GL_SwapWindow( | `void` | 交换前后缓冲区（双缓冲） |
| `SDL_GL_SwapWindow(m_window)` | m_window: m_window | `构造` | 未提供说明 |
| `void* get_native_window_handle() override { #ifdef _WIN32 return static_cast<void*>(m_hwnd); #else return static_cast<void*>(m_window); #endif }` | m_window: ) override { #ifdef _WIN32 return static_cast<void*>(m_hwnd); #else return static_cast<void*>( | `void*` | 获取原生窗口平台句柄 |
| `void* get_native_context_handle() override { return static_cast<void*>(m_gl_context); }` | m_gl_context: ) override { return static_cast<void*>( | `void*` | 获取原生渲染上下文句柄 |
| `void set_vsync(bool enabled) override { SDL_GL_SetSwapInterval(enabled ? 1 : 0); }` | bool enabled) override { SDL_GL_SetSwapInterval(enabled ? 1 : 0: bool enabled) override { SDL_GL_SetSwapInterval(enabled ? 1 : 0 | `void` | 设置垂直同步 |
| `SDL_GL_SetSwapInterval(enabled ? 1 : 0)` | enabled ? 1 : 0: enabled ? 1 : 0 | `构造` | 未提供说明 |

## 5. 行为详解

该模块没有独立实现文件。内联方法的行为以头文件定义为准，后端行为由各后端实现决定。

边界与并发约定：

| 项目 | 约定 |
|---|---|
| 线程 | 源码未声明跨线程安全；调用方按模块自己的生命周期使用 |
| 资源 | 指针或句柄的生命周期由创建方管理 |

## 6. 常见问题

**为什么返回值需要逐项检查？**  
源码没有统一异常通道，失败分支通过 `false`、`nullptr` 或空对象返回。

**头文件中的默认参数是否可以省略？**  
签名中带有默认值的参数可以省略，省略后的行为等同于在调用处显式传入该默认值。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。

