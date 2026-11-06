# glfw_context_manager

> 模块文件：`include/rhi/glfw/glfw_context_manager.h`（声明） / 无独立 `.cpp`
> 职责：定义 rhi_internal_event、glfw_context_manager 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/glfw/glfw_context_manager.h` 的职责是：定义 rhi_internal_event、glfw_context_manager 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `rhi_internal_event` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `glfw_context_manager` | GLFW 上下文管理器实现 | 具体后端或调用方按接口使用 |

设计要点：

- `glfw_context_manager`：GLFW 上下文管理器实现

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/glfw/glfw_context_manager.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../window/context_manager.h` | 由源码声明引入 |
| `#include` | `../window/event.h` | 由源码声明引入 |
| `#include` | `../window/event_manager.h` | 由源码声明引入 |
| `#include` | `../types.h` | 由源码声明引入 |
| `#include` | `../context.h` | 由源码声明引入 |
| `#include` | `../backend_registry.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `GLFW/glfw3.h` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `functional` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `atomic` | 由源码声明引入 |
| `#include` | `mutex` | 由源码声明引入 |
| `#include` | `queue` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `rhi_internal_event_type`

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `none` | `0` | 未提供说明 |
| `window_close` | `1` | 未提供说明 |
| `window_resize` | `2` | 未提供说明 |
| `key_down` | `3` | 未提供说明 |
| `key_up` | `4` | 未提供说明 |
| `mouse_move` | `5` | 未提供说明 |
| `mouse_button_down` | `6` | 未提供说明 |
| `mouse_button_up` | `7` | 未提供说明 |
| `mouse_wheel` | `8` | 未提供说明 |
| `framebuffer_resize` | `9` | 未提供说明 |

### `struct rhi_internal_event`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `type` | `rhi_internal_event_type` | `rhi_internal_event_type::none` | 未提供说明 |
| `width` | `int` | `0` | 未提供说明 |
| `height` | `int` | `0` | 未提供说明 |
| `key_code` | `int` | `0` | 未提供说明 |
| `scancode` | `int` | `0` | 未提供说明 |
| `mods` | `int` | `0` | 未提供说明 |
| `mouse_x` | `double` | `0.0` | 未提供说明 |
| `mouse_y` | `double` | `0.0` | 未提供说明 |
| `mouse_button` | `int` | `0` | 未提供说明 |
| `action` | `int` | `0` | 未提供说明 |
| `wheel_x` | `double` | `0.0` | 未提供说明 |
| `wheel_y` | `double` | `0.0` | 未提供说明 |

### `class glfw_context_manager`

GLFW 上下文管理器实现

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `window_` | `GLFWwindow*` | `nullptr; context_create_desc desc_; std::atomic<bool> initialized_` | 未提供说明 |

## 4. API 参考

### `glfw_context_manager`

继承关系：`public context_manager`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~glfw_context_manager() override` | 无 | `析构` | 未提供说明 |
| `glfw_context_manager(const glfw_context_manager&) = delete; glfw_context_manager& operator=(const glfw_context_manager&) = delete; glfw_context_manager(glfw_context_manager&&) = delete; glfw_context_manager& operator=(glfw_context_manager&&) = delete; bool initialize(const context_create_desc& desc) override` | const glfw_context_manager&) = delete; glfw_context_manager& operator=(const glfw_context_manager&) = delete; glfw_context_manager(glfw_context_manager&&) = delete; glfw_context_manager& operator=(glfw_context_manager&&): const glfw_context_manager&) = delete; glfw_context_manager& operator=(const glfw_context_manager&) = delete; glfw_context_manager(glfw_context_manager&&) = delete; glfw_context_manager& operator=(glfw_context_manager&&) = delete; bool initialize(const context_create_desc& desc | `构造` | 未提供说明 |
| `glfwSetWindowCloseCallback(window_, [](GLFWwindow* w)` | window_: window_, w: [](GLFWwindow* | `构造` | 未提供说明 |
| `if (self)` | self: self | `构造` | 未提供说明 |
| `}); glfwSetCursorPosCallback(window_, [](GLFWwindow* w, double x, double y)` | window_: window_, y: [](GLFWwindow* w, double x, double | `});` | 未提供说明 |
| `glfwSetMouseButtonCallback(window_, [](GLFWwindow* w, int button, int action, int mods)` | window_: window_, mods: [](GLFWwindow* w, int button, int action, int | `构造` | 未提供说明 |
| `} void dispatch_event(const rhi_internal_event& ev) { rhi_event_callback cb` | ev: const rhi_internal_event& | `} void` | 未提供说明 |
| `if (cb)` | cb: cb | `构造` | 未提供说明 |
| `public: glfw_context_manager() = default` | 无 | `public:` | 未提供说明 |
| `shutdown()` | 无 | `构造` | 未提供说明 |
| `bool initialize(const context_create_desc& desc) override { if (initialized_) { print(MES::_war, "<GLFW_ContextManager> 已经初始化"); return true; } desc_ = desc; print(MES::_inf, "<GLFW_ContextManager> 开始创建GLFW上下文..." + std::string(desc.mode == context_creation_mode::headless ? " (无窗口模式)" : " (可见窗口模式)")); if (!glfwInit()) { print(MES::_err, "<GLFW_ContextManager> GLFW初始化失败"); return false; } glfwSetErrorCallback(glfw_error_callback); glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, desc.opengl_major); glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, desc.opengl_minor); glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE); glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE); glfwWindowHint(GLFW_RESIZABLE, desc.resizable ? GLFW_TRUE : GLFW_FALSE); if (desc.mode == context_creation_mode::headless) { glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE); } window_ = glfwCreateWindow(desc.width, desc.height, desc.title.c_str(), nullptr, nullptr); if (!window_) { print(MES::_err, "<GLFW_ContextManager> GLFW窗口创建失败"); glfwTerminate(); return false; } glfwMakeContextCurrent(window_); glfwSwapInterval(desc.vsync ? 1 : 0); install_glfw_callbacks(); print(MES::_inf, "<GLFW_ContextManager> 上下文创建成功 (" + std::to_string(desc.width) + "x" + std::to_string(desc.height) + ")"); initialized_ = true; return true; }` | _war: const context_create_desc& desc) override { if (initialized_) { print(MES::, desc_: "<GLFW_ContextManager> 已经初始化"); return true; } = desc; print(MES::_inf, "<GLFW_ContextManager> 开始创建GLFW上下文..." + std::string(desc.mode =: "<GLFW_ContextManager> 开始创建GLFW上下文..." + std::string(desc.mode = = context_creation_mode::headless ? " (无窗口模式)" : " (可见窗口模式)")); if (!glfwInit()) { print(MES::_err, GLFW_CONTEXT_VERSION_MAJOR: "<GLFW_ContextManager> GLFW初始化失败"); return false; } glfwSetErrorCallback(glfw_error_callback); glfwWindowHint(, GLFW_CONTEXT_VERSION_MINOR: desc.opengl_major); glfwWindowHint(, GLFW_OPENGL_PROFILE: desc.opengl_minor); glfwWindowHint(, GLFW_OPENGL_FORWARD_COMPAT: GLFW_OPENGL_CORE_PROFILE); glfwWindowHint(, GLFW_RESIZABLE: GL_TRUE); glfwWindowHint(, desc.resizable ? GLFW_TRUE : GLFW_FALSE); if (desc.mode =: desc.resizable ? GLFW_TRUE : GLFW_FALSE); if (desc.mode = = context_creation_mode::headless) { glfwWindowHint(GLFW_VISIBLE, window_: GLFW_FALSE); } = glfwCreateWindow(desc.width, height: desc., desc.title.c_str(): desc.title.c_str(), nullptr: nullptr, _err: nullptr); if (!window_) { print(MES::, _inf: "<GLFW_ContextManager> GLFW窗口创建失败"); glfwTerminate(); return false; } glfwMakeContextCurrent(window_); glfwSwapInterval(desc.vsync ? 1 : 0); install_glfw_callbacks(); print(MES::, "<GLFW_ContextManager> 上下文创建成功 (" + std::to_string(desc.width) + "x" + std::to_string(desc.height) + ")": "<GLFW_ContextManager> 上下文创建成功 (" + std::to_string(desc.width) + "x" + std::to_string(desc.height) + ")" | `bool` | 未提供说明 |
| `print(MES::_war, "<GLFW_ContextManager> 已经初始化")` | _war: MES::, "<GLFW_ContextManager> 已经初始化": "<GLFW_ContextManager> 已经初始化" | `构造` | 未提供说明 |
| `print(MES::_inf, "<GLFW_ContextManager> 开始创建GLFW上下文..." + std::string(desc.mode == context_creation_mode::headless ? " (无窗口模式)" : " (可见窗口模式)"))` | _inf: MES::, "<GLFW_ContextManager> 开始创建GLFW上下文..." + std::string(desc.mode =: "<GLFW_ContextManager> 开始创建GLFW上下文..." + std::string(desc.mode = = context_creation_mode::headless ? " (无窗口模式)" : " (可见窗口模式)") | `构造` | 未提供说明 |
| `print(MES::_err, "<GLFW_ContextManager> GLFW初始化失败")` | _err: MES::, "<GLFW_ContextManager> GLFW初始化失败": "<GLFW_ContextManager> GLFW初始化失败" | `构造` | 未提供说明 |
| `glfwSetErrorCallback(glfw_error_callback)` | glfw_error_callback: glfw_error_callback | `构造` | 未提供说明 |
| `glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, desc.opengl_major)` | GLFW_CONTEXT_VERSION_MAJOR: GLFW_CONTEXT_VERSION_MAJOR, opengl_major: desc. | `构造` | 未提供说明 |
| `glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, desc.opengl_minor)` | GLFW_CONTEXT_VERSION_MINOR: GLFW_CONTEXT_VERSION_MINOR, opengl_minor: desc. | `构造` | 未提供说明 |
| `glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE)` | GLFW_OPENGL_PROFILE: GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE: GLFW_OPENGL_CORE_PROFILE | `构造` | 未提供说明 |
| `glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE)` | GLFW_OPENGL_FORWARD_COMPAT: GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE: GL_TRUE | `构造` | 未提供说明 |
| `glfwWindowHint(GLFW_RESIZABLE, desc.resizable ? GLFW_TRUE : GLFW_FALSE)` | GLFW_RESIZABLE: GLFW_RESIZABLE, GLFW_FALSE: desc.resizable ? GLFW_TRUE : | `构造` | 未提供说明 |
| `glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE)` | GLFW_VISIBLE: GLFW_VISIBLE, GLFW_FALSE: GLFW_FALSE | `构造` | 未提供说明 |
| `window_ = glfwCreateWindow(desc.width, desc.height, desc.title.c_str(), nullptr, nullptr)` | width: desc., height: desc., desc.title.c_str(): desc.title.c_str(), nullptr: nullptr, nullptr: nullptr | `window_ =` | 未提供说明 |
| `print(MES::_err, "<GLFW_ContextManager> GLFW窗口创建失败")` | _err: MES::, "<GLFW_ContextManager> GLFW窗口创建失败": "<GLFW_ContextManager> GLFW窗口创建失败" | `构造` | 未提供说明 |
| `glfwTerminate()` | 无 | `构造` | 未提供说明 |
| `glfwMakeContextCurrent(window_)` | window_: window_ | `构造` | 未提供说明 |
| `glfwSwapInterval(desc.vsync ? 1 : 0)` | desc.vsync ? 1 : 0: desc.vsync ? 1 : 0 | `构造` | 未提供说明 |
| `install_glfw_callbacks()` | 无 | `构造` | 未提供说明 |
| `print(MES::_inf, "<GLFW_ContextManager> 上下文创建成功 (" + std::to_string(desc.width) + "x" + std::to_string(desc.height) + ")")` | _inf: MES::, "<GLFW_ContextManager> 上下文创建成功 (" + std::to_string(desc.width) + "x" + std::to_string(desc.height) + ")": "<GLFW_ContextManager> 上下文创建成功 (" + std::to_string(desc.width) + "x" + std::to_string(desc.height) + ")" | `构造` | 未提供说明 |
| `void shutdown() override { if (!initialized_) { return; } print(MES::_inf, "<GLFW_ContextManager> 关闭GLFW上下文..."); event_callback_ = nullptr; if (window_) { glfwDestroyWindow(window_); window_ = nullptr; } glfwTerminate(); initialized_ = false; should_close_.store(false); print(MES::_inf, "<GLFW_ContextManager> GLFW上下文已关闭"); }` | _inf: ) override { if (!initialized_) { return; } print(MES::, initialized_: "<GLFW_ContextManager> 关闭GLFW上下文..."); event_callback_ = nullptr; if (window_) { glfwDestroyWindow(window_); window_ = nullptr; } glfwTerminate(); = false; should_close_.store(false); print(MES::_inf, "<GLFW_ContextManager> GLFW上下文已关闭": "<GLFW_ContextManager> GLFW上下文已关闭" | `void` | 未提供说明 |
| `print(MES::_inf, "<GLFW_ContextManager> 关闭GLFW上下文...")` | _inf: MES::, "<GLFW_ContextManager> 关闭GLFW上下文...": "<GLFW_ContextManager> 关闭GLFW上下文..." | `构造` | 未提供说明 |
| `glfwDestroyWindow(window_)` | window_: window_ | `构造` | 未提供说明 |
| `should_close_.store(false)` | false: false | `should_close_.` | 未提供说明 |
| `print(MES::_inf, "<GLFW_ContextManager> GLFW上下文已关闭")` | _inf: MES::, "<GLFW_ContextManager> GLFW上下文已关闭": "<GLFW_ContextManager> GLFW上下文已关闭" | `构造` | 未提供说明 |
| `void poll_events() override { if (!initialized_ \|\| !window_) { return; } glfwPollEvents(); if (glfwWindowShouldClose(window_)) { should_close_.store(true); rhi_internal_event ev; ev.type = rhi_internal_event_type::window_close; dispatch_event(ev); } }` | type: ) override { if (!initialized_ \|\| !window_) { return; } glfwPollEvents(); if (glfwWindowShouldClose(window_)) { should_close_.store(true); rhi_internal_event ev; ev. = rhi_internal_event_type::window_close; dispatch_event(ev | `void` | 未提供说明 |
| `glfwPollEvents()` | 无 | `构造` | 未提供说明 |
| `should_close_.store(true)` | true: true | `should_close_.` | 未提供说明 |
| `dispatch_event(ev)` | ev: ev | `构造` | 未提供说明 |
| `void wait_events() { if (!initialized_ \|\| !window_) { return; } glfwWaitEvents(); if (glfwWindowShouldClose(window_)) { should_close_.store(true); rhi_internal_event ev; ev.type = rhi_internal_event_type::window_close; dispatch_event(ev); } }` | type: ) { if (!initialized_ \|\| !window_) { return; } glfwWaitEvents(); if (glfwWindowShouldClose(window_)) { should_close_.store(true); rhi_internal_event ev; ev. = rhi_internal_event_type::window_close; dispatch_event(ev | `void` | 未提供说明 |
| `glfwWaitEvents()` | 无 | `构造` | 未提供说明 |
| `bool should_close() const override { return should_close_.load(); }` | ) const override { return should_close_.load(: ) const override { return should_close_.load( | `bool` | 未提供说明 |
| `return should_close_.load()` | 无 | `return should_close_.` | 未提供说明 |
| `void request_close() { should_close_.store(true); if (window_) { glfwSetWindowShouldClose(window_, GLFW_TRUE); } }` | window_: ) { should_close_.store(true); if (window_) { glfwSetWindowShouldClose(, GLFW_TRUE: GLFW_TRUE | `void` | 未提供说明 |
| `glfwSetWindowShouldClose(window_, GLFW_TRUE)` | window_: window_, GLFW_TRUE: GLFW_TRUE | `构造` | 未提供说明 |
| `void set_event_callback(rhi_event_callback callback) { std::lock_guard<std::mutex> lock(event_mutex_); event_callback_ = std::move(callback); }` | event_callback_: rhi_event_callback callback) { std::lock_guard<std::mutex> lock(event_mutex_); = std::move(callback | `void` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(event_mutex_)` | event_mutex_: event_mutex_ | `std::lock_guard<std::mutex>` | 未提供说明 |
| `event_callback_ = std::move(callback)` | callback: callback | `event_callback_ =` | 未提供说明 |
| `void set_vsync(bool enabled) { if (initialized_ && window_) { glfwSwapInterval(enabled ? 1 : 0); } }` | bool enabled) { if (initialized_ && window_) { glfwSwapInterval(enabled ? 1 : 0: bool enabled) { if (initialized_ && window_) { glfwSwapInterval(enabled ? 1 : 0 | `void` | 未提供说明 |
| `glfwSwapInterval(enabled ? 1 : 0)` | enabled ? 1 : 0: enabled ? 1 : 0 | `构造` | 未提供说明 |
| `void swap_buffers() override { if (initialized_ && window_) { glfwSwapBuffers(window_); } }` | window_: ) override { if (initialized_ && window_) { glfwSwapBuffers( | `void` | 未提供说明 |
| `glfwSwapBuffers(window_)` | window_: window_ | `构造` | 未提供说明 |
| `void make_current() { if (initialized_ && window_) { glfwMakeContextCurrent(window_); } }` | window_: ) { if (initialized_ && window_) { glfwMakeContextCurrent( | `void` | 未提供说明 |
| `void done_current() { glfwMakeContextCurrent(nullptr); }` | nullptr: ) { glfwMakeContextCurrent( | `void` | 未提供说明 |
| `glfwMakeContextCurrent(nullptr)` | nullptr: nullptr | `构造` | 未提供说明 |
| `GLFWwindow* get_native_window() const { return window_; }` | 无 | `GLFWwindow*` | 未提供说明 |
| `bool is_initialized() const { return initialized_; }` | 无 | `bool` | 未提供说明 |
| `bool is_headless() const { return desc_.mode == context_creation_mode::headless; }` | 无 | `bool` | 未提供说明 |
| `void get_framebuffer_size(int& width, int& height) const { if (window_) { glfwGetFramebufferSize(window_, &width, &height); } else { width = 0; height = 0; } }` | width: int&, window_: int& height) const { if (window_) { glfwGetFramebufferSize(, width: &, height: & | `void` | 未提供说明 |
| `glfwGetFramebufferSize(window_, &width, &height)` | window_: window_, width: &, height: & | `构造` | 未提供说明 |
| `void get_window_size(int& width, int& height) const { if (window_) { glfwGetWindowSize(window_, &width, &height); } else { width = 0; height = 0; } }` | width: int&, window_: int& height) const { if (window_) { glfwGetWindowSize(, width: &, height: & | `void` | 未提供说明 |
| `glfwGetWindowSize(window_, &width, &height)` | window_: window_, width: &, height: & | `构造` | 未提供说明 |
| `bool is_key_pressed(int key) const { return window_ ? glfwGetKey(window_, key) == GLFW_PRESS : false; }` | window_: int key) const { return window_ ? glfwGetKey(, key: key | `bool` | 未提供说明 |
| `void get_cursor_position(double& x, double& y) const { if (window_) { glfwGetCursorPos(window_, &x, &y); } else { x = 0.0; y = 0.0; } }` | x: double&, window_: double& y) const { if (window_) { glfwGetCursorPos(, x: &, y: & | `void` | 未提供说明 |
| `glfwGetCursorPos(window_, &x, &y)` | window_: window_, x: &, y: & | `构造` | 未提供说明 |
| `void set_window_title(const std::string& title) { if (window_) { glfwSetWindowTitle(window_, title.c_str()); desc_.title = title; } }` | window_: const std::string& title) { if (window_) { glfwSetWindowTitle(, title.c_str(): title.c_str() | `void` | 未提供说明 |
| `glfwSetWindowTitle(window_, title.c_str())` | window_: window_, title.c_str(): title.c_str() | `构造` | 未提供说明 |
| `void set_window_size(int width, int height) { if (window_) { glfwSetWindowSize(window_, width, height); } }` | width: int, window_: int height) { if (window_) { glfwSetWindowSize(, width: width, height: height | `void` | 未提供说明 |
| `glfwSetWindowSize(window_, width, height)` | window_: window_, width: width, height: height | `构造` | 未提供说明 |
| `private: void install_glfw_callbacks() { glfwSetWindowUserPointer(window_, this); glfwSetFramebufferSizeCallback(window_, [](GLFWwindow* w, int width, int height) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = rhi_internal_event_type::framebuffer_resize; ev.width = width; ev.height = height; self->dispatch_event(ev); } }); glfwSetWindowSizeCallback(window_, [](GLFWwindow* w, int width, int height) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = rhi_internal_event_type::window_resize; ev.width = width; ev.height = height; self->dispatch_event(ev); } }); glfwSetWindowCloseCallback(window_, [](GLFWwindow* w) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { self->should_close_.store(true); rhi_internal_event ev; ev.type = rhi_internal_event_type::window_close; self->dispatch_event(ev); } }); glfwSetKeyCallback(window_, [](GLFWwindow* w, int key, int scancode, int action, int mods) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = (action == GLFW_PRESS \|\| action == GLFW_REPEAT) ? rhi_internal_event_type::key_down : rhi_internal_event_type::key_up; ev.key_code = key; ev.scancode = scancode; ev.action = action; ev.mods = mods; self->dispatch_event(ev); } }); glfwSetCursorPosCallback(window_, [](GLFWwindow* w, double x, double y) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = rhi_internal_event_type::mouse_move; ev.mouse_x = x; ev.mouse_y = y; self->dispatch_event(ev); } }); glfwSetMouseButtonCallback(window_, [](GLFWwindow* w, int button, int action, int mods) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = (action == GLFW_PRESS) ? rhi_internal_event_type::mouse_button_down : rhi_internal_event_type::mouse_button_up; ev.mouse_button = button; ev.action = action; ev.mods = mods; self->dispatch_event(ev); } }); glfwSetScrollCallback(window_, [](GLFWwindow* w, double xoffset, double yoffset) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = rhi_internal_event_type::mouse_wheel; ev.wheel_x = xoffset; ev.wheel_y = yoffset; self->dispatch_event(ev); } }); }` | window_: ) { glfwSetWindowUserPointer(, window_: this); glfwSetFramebufferSizeCallback(, height: [](GLFWwindow* w, int width, int height) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = rhi_internal_event_type::framebuffer_resize; ev.width = width; ev. = height; self->dispatch_event(ev); } }); glfwSetWindowSizeCallback(window_, [](GLFWwindow* w, width: int, wheel_y: int height) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = rhi_internal_event_type::window_resize; ev.width = width; ev.height = height; self->dispatch_event(ev); } }); glfwSetWindowCloseCallback(window_, [](GLFWwindow* w) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { self->should_close_.store(true); rhi_internal_event ev; ev.type = rhi_internal_event_type::window_close; self->dispatch_event(ev); } }); glfwSetKeyCallback(window_, [](GLFWwindow* w, int key, int scancode, int action, int mods) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = (action == GLFW_PRESS \|\| action == GLFW_REPEAT) ? rhi_internal_event_type::key_down : rhi_internal_event_type::key_up; ev.key_code = key; ev.scancode = scancode; ev.action = action; ev.mods = mods; self->dispatch_event(ev); } }); glfwSetCursorPosCallback(window_, [](GLFWwindow* w, double x, double y) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = rhi_internal_event_type::mouse_move; ev.mouse_x = x; ev.mouse_y = y; self->dispatch_event(ev); } }); glfwSetMouseButtonCallback(window_, [](GLFWwindow* w, int button, int action, int mods) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = (action == GLFW_PRESS) ? rhi_internal_event_type::mouse_button_down : rhi_internal_event_type::mouse_button_up; ev.mouse_button = button; ev.action = action; ev.mods = mods; self->dispatch_event(ev); } }); glfwSetScrollCallback(window_, [](GLFWwindow* w, double xoffset, double yoffset) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = rhi_internal_event_type::mouse_wheel; ev.wheel_x = xoffset; ev. = yoffset; self->dispatch_event(ev); } } | `private: void` | 未提供说明 |
| `glfwSetWindowUserPointer(window_, this)` | window_: window_, this: this | `构造` | 未提供说明 |
| `glfwSetFramebufferSizeCallback(window_, [](GLFWwindow* w, int width, int height) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = rhi_internal_event_type::framebuffer_resize; ev.width = width; ev.height = height; self->dispatch_event(ev); } })` | window_: window_, height: [](GLFWwindow* w, int width, int height) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = rhi_internal_event_type::framebuffer_resize; ev.width = width; ev. = height; self->dispatch_event(ev); } } | `构造` | 未提供说明 |
| `glfwSetWindowSizeCallback(window_, [](GLFWwindow* w, int width, int height) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = rhi_internal_event_type::window_resize; ev.width = width; ev.height = height; self->dispatch_event(ev); } })` | window_: window_, height: [](GLFWwindow* w, int width, int height) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = rhi_internal_event_type::window_resize; ev.width = width; ev. = height; self->dispatch_event(ev); } } | `构造` | 未提供说明 |
| `glfwSetWindowCloseCallback(window_, [](GLFWwindow* w) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { self->should_close_.store(true); rhi_internal_event ev; ev.type = rhi_internal_event_type::window_close; self->dispatch_event(ev); } })` | window_: window_, type: [](GLFWwindow* w) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { self->should_close_.store(true); rhi_internal_event ev; ev. = rhi_internal_event_type::window_close; self->dispatch_event(ev); } } | `构造` | 未提供说明 |
| `glfwSetKeyCallback(window_, [](GLFWwindow* w, int key, int scancode, int action, int mods) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = (action == GLFW_PRESS \|\| action == GLFW_REPEAT) ? rhi_internal_event_type::key_down : rhi_internal_event_type::key_up; ev.key_code = key; ev.scancode = scancode; ev.action = action; ev.mods = mods; self->dispatch_event(ev); } })` | window_: window_, mods: [](GLFWwindow* w, int key, int scancode, int action, int mods) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = (action == GLFW_PRESS \|\| action == GLFW_REPEAT) ? rhi_internal_event_type::key_down : rhi_internal_event_type::key_up; ev.key_code = key; ev.scancode = scancode; ev.action = action; ev. = mods; self->dispatch_event(ev); } } | `构造` | 未提供说明 |
| `glfwSetCursorPosCallback(window_, [](GLFWwindow* w, double x, double y) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = rhi_internal_event_type::mouse_move; ev.mouse_x = x; ev.mouse_y = y; self->dispatch_event(ev); } })` | window_: window_, mouse_y: [](GLFWwindow* w, double x, double y) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = rhi_internal_event_type::mouse_move; ev.mouse_x = x; ev. = y; self->dispatch_event(ev); } } | `构造` | 未提供说明 |
| `glfwSetMouseButtonCallback(window_, [](GLFWwindow* w, int button, int action, int mods) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = (action == GLFW_PRESS) ? rhi_internal_event_type::mouse_button_down : rhi_internal_event_type::mouse_button_up; ev.mouse_button = button; ev.action = action; ev.mods = mods; self->dispatch_event(ev); } })` | window_: window_, mods: [](GLFWwindow* w, int button, int action, int mods) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = (action == GLFW_PRESS) ? rhi_internal_event_type::mouse_button_down : rhi_internal_event_type::mouse_button_up; ev.mouse_button = button; ev.action = action; ev. = mods; self->dispatch_event(ev); } } | `构造` | 未提供说明 |
| `glfwSetScrollCallback(window_, [](GLFWwindow* w, double xoffset, double yoffset) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = rhi_internal_event_type::mouse_wheel; ev.wheel_x = xoffset; ev.wheel_y = yoffset; self->dispatch_event(ev); } })` | window_: window_, wheel_y: [](GLFWwindow* w, double xoffset, double yoffset) { auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w)); if (self) { rhi_internal_event ev; ev.type = rhi_internal_event_type::mouse_wheel; ev.wheel_x = xoffset; ev. = yoffset; self->dispatch_event(ev); } } | `构造` | 未提供说明 |
| `void dispatch_event(const rhi_internal_event& ev) { rhi_event_callback cb; { std::lock_guard<std::mutex> lock(event_mutex_); cb = event_callback_; } if (cb) { cb(ev); } }` | cb: const rhi_internal_event& ev) { rhi_event_callback cb; { std::lock_guard<std::mutex> lock(event_mutex_); = event_callback_; } if (cb) { cb(ev | `void` | 未提供说明 |
| `cb(ev)` | ev: ev | `构造` | 未提供说明 |
| `static void glfw_error_callback(int error, const char* description) { print(MES::_err, "<GLFW_ContextManager> GLFW错误 [" + std::to_string(error) + "]: " + std::string(description)); }` | error: int, _err: const char* description) { print(MES::, "<GLFW_ContextManager> GLFW错误 [" + std::to_string(error) + "]: " + std::string(description): "<GLFW_ContextManager> GLFW错误 [" + std::to_string(error) + "]: " + std::string(description) | `void` | 未提供说明 |
| `print(MES::_err, "<GLFW_ContextManager> GLFW错误 [" + std::to_string(error) + "]: " + std::string(description))` | _err: MES::, "<GLFW_ContextManager> GLFW错误 [" + std::to_string(error) + "]: " + std::string(description): "<GLFW_ContextManager> GLFW错误 [" + std::to_string(error) + "]: " + std::string(description) | `构造` | 未提供说明 |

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

