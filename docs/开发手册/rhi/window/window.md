# window

> 模块文件：`include/rhi/window/window.h`（声明） / 无独立 `.cpp`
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

`include/rhi/window/window.h` 的职责是：定义 window 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `window` | WebUI 渲染接口 | 具体后端或调用方按接口使用 |

设计要点：

- `window`：WebUI 渲染接口

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/window/window.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | 无 | 本文件未直接引入其他项目头文件 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `window_framework_type`

窗口框架类型枚举

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `none` | `0` | 未知 |
| `glfw` | `1` | GLFW 窗口框架 |
| `sdl2` | `2` | SDL2 窗口框架 |
| `win32` | `3` | Win32 原生窗口（预留） |
| `cocoa` | `4` | macOS Cocoa 窗口（预留） |
| `webui` | `5` | WebUI 窗口框架 |

### `backend_rendering`

后端渲染

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `none` | `0` | 未知 |
| `sdl2` | `1` | sdl2渲染接口 |
| `opengl` | `2` | opengl渲染接口 |
| `vulkan` | `3` | vulkan渲染接口(预留) |
| `directx12` | `4` | directx12渲染接口 |
| `webui` | `5` | WebUI 渲染接口 |

### `class window`

WebUI 渲染接口

无公开字段。

## 4. API 参考

### `window`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~window() = default; virtual bool make_context_current() = 0; virtual bool release_context() = 0; virtual void swap_buffers() = 0; virtual void* get_native_window_handle() = 0; virtual void* get_native_context_handle() = 0; virtual void set_vsync(bool enabled) = 0; window_framework_type get_framework_type() const` | 无 | `析构` | 未提供说明 |
| `public: window() {}` | 无 | `public:` | 未提供说明 |
| `virtual bool make_context_current() = 0` | 无 | `bool` | ===== RHI上下文管理接口 ===== 使OpenGL/渲染上下文成为当前上下文 |
| `virtual bool release_context() = 0` | 无 | `bool` | 解除当前上下文绑定 |
| `virtual void swap_buffers() = 0` | 无 | `void` | 交换前后缓冲区（双缓冲） |
| `virtual void* get_native_window_handle() = 0` | 无 | `void*` | 获取原生窗口平台句柄（如 HWND, GLFWwindow*, SDL_Window*） |
| `virtual void* get_native_context_handle() = 0` | 无 | `void*` | 获取原生渲染上下文句柄（如 HGLRC, SDL_GLContext） |
| `virtual void set_vsync(bool enabled) = 0` | enabled: bool | `void` | 设置垂直同步 |
| `window_framework_type get_framework_type() const { return framework_type_; }` | 无 | `window_framework_type` | ===== 窗口属性访问器 ===== |
| `int get_x() const { return x; }` | 无 | `int` | 未提供说明 |
| `int get_y() const { return y; }` | 无 | `int` | 未提供说明 |
| `int get_width() const { return w; }` | 无 | `int` | 未提供说明 |
| `int get_height() const { return h; }` | 无 | `int` | 未提供说明 |
| `float get_scale_x() const { return m_scale_factor_x; }` | 无 | `float` | 未提供说明 |
| `float get_scale_y() const { return m_scale_factor_y; }` | 无 | `float` | 未提供说明 |
| `const std::string& get_title() const { return title; }` | 无 | `const std::string&` | 未提供说明 |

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

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。

