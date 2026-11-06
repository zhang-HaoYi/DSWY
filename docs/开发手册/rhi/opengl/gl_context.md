# gl_context

> 模块文件：`include/rhi/opengl/gl_context.h`（声明） / 无独立 `.cpp`
> 职责：定义 gl_context 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/opengl/gl_context.h` 的职责是：定义 gl_context 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `gl_context` | OpenGL上下文实现 | 具体后端或调用方按接口使用 |

设计要点：

- `gl_context`：OpenGL上下文实现

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/opengl/gl_context.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../context.h` | 由源码声明引入 |
| `#include` | `../types.h` | 由源码声明引入 |
| `#include` | `../window/rhi_utils.h` | 由源码声明引入 |
| `#include` | `glew_init.h` | 由源码声明引入 |
| `#include` | `gl_utils.h` | 由源码声明引入 |
| `#include` | `gl_descriptor_set.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `GLFW/glfw3.h` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class gl_context`

OpenGL上下文实现

无公开字段。

## 4. API 参考

### `gl_context`

继承关系：`public context`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~gl_context() override` | 无 | `析构` | 未提供说明 |
| `void shutdown() override` | 无 | `void` | 未提供说明 |
| `bool is_extension_supported(const std::string& extension) const` | extension: const std::string& | `bool` | 检查扩展支持 |
| `public: gl_context() : m_initialized(false), m_window(nullptr), m_owns_window(true) {}` | true: ) : m_initialized(false), m_window(nullptr), m_owns_window( | `public:` | 未提供说明 |
| `bool initialize() override { if (m_initialized) { print(MES::_war, "<OpenGL_Context> 上下文已经初始化"); return true; } #ifdef USE_GLFW print(MES::_inf, "<OpenGL_Context> 开始初始化OpenGL上下文（无窗口模式）..."); glfwSetErrorCallback(glfw_error_callback); if (!glfwInit()) { print(MES::_err, "<OpenGL_Context> GLFW初始化失败"); return false; } glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4); glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6); glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE); glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE); glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE); glfw_last_error_code() = 0; glfw_last_error_desc().clear(); m_window = glfwCreateWindow(1, 1, "OpenGL Context", nullptr, nullptr); if (!m_window) { print(MES::_err, "<OpenGL_Context> 创建GLFW窗口失败"); print(MES::_err, "<OpenGL_Context> GLFW错误: code=" + std::to_string(glfw_last_error_code()) + " desc=" + (glfw_last_error_desc().empty() ? "<无>" : glfw_last_error_desc())); const int ec = glfw_last_error_code(); if (ec == GLFW_API_UNAVAILABLE \|\| ec == GLFW_PLATFORM_UNAVAILABLE) { print(MES::_err, "<OpenGL_Context> 如为虚拟屏，请切换至物理显示器使用"); } glfwTerminate(); return false; } glfwMakeContextCurrent(m_window); m_owns_window = true; return finish_initialization(); #else print(MES::_err, "<OpenGL_Context> GLFW未启用，无法初始化无窗口模式"); return false; #endif }` | _war: ) override { if (m_initialized) { print(MES::, _inf: "<OpenGL_Context> 上下文已经初始化"); return true; } #ifdef USE_GLFW print(MES::, _err: "<OpenGL_Context> 开始初始化OpenGL上下文（无窗口模式）..."); glfwSetErrorCallback(glfw_error_callback); if (!glfwInit()) { print(MES::, GLFW_CONTEXT_VERSION_MAJOR: "<OpenGL_Context> GLFW初始化失败"); return false; } glfwWindowHint(, GLFW_CONTEXT_VERSION_MINOR: 4); glfwWindowHint(, GLFW_OPENGL_PROFILE: 6); glfwWindowHint(, GLFW_OPENGL_FORWARD_COMPAT: GLFW_OPENGL_CORE_PROFILE); glfwWindowHint(, GLFW_VISIBLE: GL_TRUE); glfwWindowHint(, m_window: GLFW_FALSE); glfw_last_error_code() = 0; glfw_last_error_desc().clear(); = glfwCreateWindow(1, 1: 1, "OpenGL Context": "OpenGL Context", nullptr: nullptr, _err: nullptr); if (!m_window) { print(MES::, _err: "<OpenGL_Context> 创建GLFW窗口失败"); print(MES::, "<OpenGL_Context> GLFW错误: code=" + std::to_string(glfw_last_error_code()) + " desc=" + (glfw_last_error_desc().empty() ? "<无>" : glfw_last_error_desc())); const int ec = glfw_last_error_code(); if (ec == GLFW_API_UNAVAILABLE \|\| ec =: "<OpenGL_Context> GLFW错误: code=" + std::to_string(glfw_last_error_code()) + " desc=" + (glfw_last_error_desc().empty() ? "<无>" : glfw_last_error_desc())); const int ec = glfw_last_error_code(); if (ec == GLFW_API_UNAVAILABLE \|\| ec = = GLFW_PLATFORM_UNAVAILABLE) { print(MES::_err, m_owns_window: "<OpenGL_Context> 如为虚拟屏，请切换至物理显示器使用"); } glfwTerminate(); return false; } glfwMakeContextCurrent(m_window); = true; return finish_initialization(); #else print(MES::_err, "<OpenGL_Context> GLFW未启用，无法初始化无窗口模式": "<OpenGL_Context> GLFW未启用，无法初始化无窗口模式" | `bool` | 未提供说明 |
| `print(MES::_war, "<OpenGL_Context> 上下文已经初始化")` | _war: MES::, "<OpenGL_Context> 上下文已经初始化": "<OpenGL_Context> 上下文已经初始化" | `构造` | 未提供说明 |
| `#ifdef USE_GLFW print(MES::_inf, "<OpenGL_Context> 开始初始化OpenGL上下文（无窗口模式）...")` | _inf: MES::, "<OpenGL_Context> 开始初始化OpenGL上下文（无窗口模式）...": "<OpenGL_Context> 开始初始化OpenGL上下文（无窗口模式）..." | `#ifdef USE_GLFW` | 未提供说明 |
| `glfwSetErrorCallback(glfw_error_callback)` | glfw_error_callback: glfw_error_callback | `构造` | 初始化GLFW（回调先注册，确保 init/create 阶段错误均被捕获） |
| `print(MES::_err, "<OpenGL_Context> GLFW初始化失败")` | _err: MES::, "<OpenGL_Context> GLFW初始化失败": "<OpenGL_Context> GLFW初始化失败" | `构造` | 未提供说明 |
| `glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4)` | GLFW_CONTEXT_VERSION_MAJOR: GLFW_CONTEXT_VERSION_MAJOR, 4: 4 | `构造` | 配置OpenGL版本 (4.6 Core Profile) |
| `glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6)` | GLFW_CONTEXT_VERSION_MINOR: GLFW_CONTEXT_VERSION_MINOR, 6: 6 | `构造` | 未提供说明 |
| `glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE)` | GLFW_OPENGL_PROFILE: GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE: GLFW_OPENGL_CORE_PROFILE | `构造` | 未提供说明 |
| `glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE)` | GLFW_OPENGL_FORWARD_COMPAT: GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE: GL_TRUE | `构造` | 未提供说明 |
| `glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE)` | GLFW_VISIBLE: GLFW_VISIBLE, GLFW_FALSE: GLFW_FALSE | `构造` | 未提供说明 |
| `glfw_last_error_code() = 0` | 无 | `构造` | 创建隐藏窗口用于OpenGL上下文 |
| `glfw_last_error_desc().clear()` | ).clear(: ).clear( | `构造` | 未提供说明 |
| `m_window = glfwCreateWindow(1, 1, "OpenGL Context", nullptr, nullptr)` | 1: 1, 1: 1, "OpenGL Context": "OpenGL Context", nullptr: nullptr, nullptr: nullptr | `m_window =` | 未提供说明 |
| `print(MES::_err, "<OpenGL_Context> 创建GLFW窗口失败")` | _err: MES::, "<OpenGL_Context> 创建GLFW窗口失败": "<OpenGL_Context> 创建GLFW窗口失败" | `构造` | 未提供说明 |
| `print(MES::_err, "<OpenGL_Context> GLFW错误: code=" + std::to_string(glfw_last_error_code()) + " desc=" + (glfw_last_error_desc().empty() ? "<无>" : glfw_last_error_desc()))` | _err: MES::, desc: "<OpenGL_Context> GLFW错误: code=" + std::to_string(glfw_last_error_code()) + " = " + (glfw_last_error_desc().empty() ? "<无>" : glfw_last_error_desc()) | `构造` | 未提供说明 |
| `print(MES::_err, "<OpenGL_Context> 如为虚拟屏，请切换至物理显示器使用")` | _err: MES::, "<OpenGL_Context> 如为虚拟屏，请切换至物理显示器使用": "<OpenGL_Context> 如为虚拟屏，请切换至物理显示器使用" | `构造` | 未提供说明 |
| `glfwTerminate()` | 无 | `构造` | 未提供说明 |
| `glfwMakeContextCurrent(m_window)` | m_window: m_window | `构造` | 设置当前上下文 |
| `return finish_initialization()` | 无 | `return` | 未提供说明 |
| `#else print(MES::_err, "<OpenGL_Context> GLFW未启用，无法初始化无窗口模式")` | _err: MES::, "<OpenGL_Context> GLFW未启用，无法初始化无窗口模式": "<OpenGL_Context> GLFW未启用，无法初始化无窗口模式" | `#else` | 未提供说明 |
| `bool initialize_with_attachment(const window_attachment& attachment) { if (m_initialized) { print(MES::_war, "<OpenGL_Context> 上下文已经初始化"); return true; } if (!attachment.is_valid()) { print(MES::_err, "<OpenGL_Context> 无效的窗口附件"); return false; } print(MES::_inf, "<OpenGL_Context> 开始初始化OpenGL上下文（绑定外部窗口）..."); #ifdef USE_GLFW if (!glfwInit()) { print(MES::_err, "<OpenGL_Context> GLFW初始化失败"); return false; } #endif m_attachment = attachment; m_window = static_cast<GLFWwindow*>(attachment.window->get_native_window_handle()); m_owns_window = false; if (!m_attachment.make_current()) { print(MES::_err, "<OpenGL_Context> 切换到外部窗口上下文失败"); return false; } return finish_initialization(); }` | _war: const window_attachment& attachment) { if (m_initialized) { print(MES::, _err: "<OpenGL_Context> 上下文已经初始化"); return true; } if (!attachment.is_valid()) { print(MES::, _inf: "<OpenGL_Context> 无效的窗口附件"); return false; } print(MES::, _err: "<OpenGL_Context> 开始初始化OpenGL上下文（绑定外部窗口）..."); #ifdef USE_GLFW if (!glfwInit()) { print(MES::, m_owns_window: "<OpenGL_Context> GLFW初始化失败"); return false; } #endif m_attachment = attachment; m_window = static_cast<GLFWwindow*>(attachment.window->get_native_window_handle()); = false; if (!m_attachment.make_current()) { print(MES::_err, "<OpenGL_Context> 切换到外部窗口上下文失败"); return false; } return finish_initialization( | `bool` | 使用已有窗口初始化上下文 |
| `print(MES::_err, "<OpenGL_Context> 无效的窗口附件")` | _err: MES::, "<OpenGL_Context> 无效的窗口附件": "<OpenGL_Context> 无效的窗口附件" | `构造` | 未提供说明 |
| `print(MES::_inf, "<OpenGL_Context> 开始初始化OpenGL上下文（绑定外部窗口）...")` | _inf: MES::, "<OpenGL_Context> 开始初始化OpenGL上下文（绑定外部窗口）...": "<OpenGL_Context> 开始初始化OpenGL上下文（绑定外部窗口）..." | `构造` | 未提供说明 |
| `print(MES::_err, "<OpenGL_Context> 切换到外部窗口上下文失败")` | _err: MES::, "<OpenGL_Context> 切换到外部窗口上下文失败": "<OpenGL_Context> 切换到外部窗口上下文失败" | `构造` | 未提供说明 |
| `bool make_current_on_thread() override { #ifdef USE_GLFW if (!m_initialized \|\| !m_window) { return false; } glfwMakeContextCurrent(m_window); return true; #else return false; #endif }` | m_window: ) override { #ifdef USE_GLFW if (!m_initialized \|\| !m_window) { return false; } glfwMakeContextCurrent( | `bool` | GL 上下文线程亲和：跨线程（如推理 worker）使用前调用，切绑到当前线程 |
| `void shutdown() override { if (!m_initialized) { return; } print(MES::_inf, "<OpenGL_Context> 关闭OpenGL上下文..."); #ifdef USE_GLFW if (m_owns_window && m_window) { glfwDestroyWindow(m_window); m_window = nullptr; glfwTerminate(); } #endif m_attachment = window_attachment(); m_initialized = false; print(MES::_inf, "<OpenGL_Context> OpenGL上下文已关闭"); }` | _inf: ) override { if (!m_initialized) { return; } print(MES::, m_initialized: "<OpenGL_Context> 关闭OpenGL上下文..."); #ifdef USE_GLFW if (m_owns_window && m_window) { glfwDestroyWindow(m_window); m_window = nullptr; glfwTerminate(); } #endif m_attachment = window_attachment(); = false; print(MES::_inf, "<OpenGL_Context> OpenGL上下文已关闭": "<OpenGL_Context> OpenGL上下文已关闭" | `void` | 未提供说明 |
| `print(MES::_inf, "<OpenGL_Context> 关闭OpenGL上下文...")` | _inf: MES::, "<OpenGL_Context> 关闭OpenGL上下文...": "<OpenGL_Context> 关闭OpenGL上下文..." | `构造` | 未提供说明 |
| `glfwDestroyWindow(m_window)` | m_window: m_window | `构造` | 未提供说明 |
| `#endif m_attachment = window_attachment()` | 无 | `#endif m_attachment =` | 未提供说明 |
| `print(MES::_inf, "<OpenGL_Context> OpenGL上下文已关闭")` | _inf: MES::, "<OpenGL_Context> OpenGL上下文已关闭": "<OpenGL_Context> OpenGL上下文已关闭" | `构造` | 未提供说明 |
| `bool make_current() { if (m_attachment.is_valid()) { return m_attachment.make_current(); } #ifdef USE_GLFW if (m_window) { glfwMakeContextCurrent(m_window); return true; } #endif return false; }` | m_window: ) { if (m_attachment.is_valid()) { return m_attachment.make_current(); } #ifdef USE_GLFW if (m_window) { glfwMakeContextCurrent( | `bool` | 使本上下文成为当前上下文 |
| `return m_attachment.make_current()` | 无 | `return m_attachment.` | 未提供说明 |
| `bool done_current() { if (m_attachment.is_valid()) { return m_attachment.done_current(); } #ifdef USE_GLFW glfwMakeContextCurrent(nullptr); #endif return true; }` | nullptr: ) { if (m_attachment.is_valid()) { return m_attachment.done_current(); } #ifdef USE_GLFW glfwMakeContextCurrent( | `bool` | 解除本上下文 |
| `return m_attachment.done_current()` | 无 | `return m_attachment.` | 未提供说明 |
| `#ifdef USE_GLFW glfwMakeContextCurrent(nullptr)` | nullptr: nullptr | `#ifdef USE_GLFW` | 未提供说明 |
| `const window_attachment& get_attachment() const { return m_attachment; }` | 无 | `const window_attachment&` | 获取窗口附件 |
| `std::unique_ptr<device> get_device() override` | 无 | `std::unique_ptr<device>` | 未提供说明 |
| `backend_type get_backend_type() const override { return backend_type::opengl; }` | 无 | `backend_type` | 未提供说明 |
| `bool is_valid() const override { return m_initialized && (m_window != nullptr \|\| m_attachment.is_valid()); }` | ) const override { return m_initialized && (m_window !: ) const override { return m_initialized && (m_window ! = nullptr \|\| m_attachment.is_valid() | `bool` | 未提供说明 |
| `GLFWwindow* get_glfw_window() const { return m_attachment.is_valid() ? static_cast<GLFWwindow*>(m_attachment.window->get_native_window_handle()) : m_window; }` | ) const { return m_attachment.is_valid() ? static_cast<GLFWwindow*>(m_attachment.window->get_native_window_handle(): ) const { return m_attachment.is_valid() ? static_cast<GLFWwindow*>(m_attachment.window->get_native_window_handle() | `GLFWwindow*` | 获取GLFW窗口句柄 |
| `void set_vsync(bool enabled) { if (m_attachment.is_valid()) { m_attachment.window->set_vsync(enabled); } #ifdef USE_GLFW else if (m_window) { glfwSwapInterval(enabled ? 1 : 0); } #endif }` | bool enabled) { if (m_attachment.is_valid()) { m_attachment.window->set_vsync(enabled); } #ifdef USE_GLFW else if (m_window) { glfwSwapInterval(enabled ? 1 : 0: bool enabled) { if (m_attachment.is_valid()) { m_attachment.window->set_vsync(enabled); } #ifdef USE_GLFW else if (m_window) { glfwSwapInterval(enabled ? 1 : 0 | `void` | 设置垂直同步 |
| `m_attachment.window->set_vsync(enabled)` | enabled: enabled | `m_attachment.window->` | 未提供说明 |
| `glfwSwapInterval(enabled ? 1 : 0)` | enabled ? 1 : 0: enabled ? 1 : 0 | `构造` | 未提供说明 |
| `bool is_extension_supported(const std::string& extension) const { if (!m_initialized) return false; return glew_manager::get_instance().is_extension_supported(extension.c_str()); }` | const std::string& extension) const { if (!m_initialized) return false; return glew_manager::get_instance().is_extension_supported(extension.c_str(): const std::string& extension) const { if (!m_initialized) return false; return glew_manager::get_instance().is_extension_supported(extension.c_str() | `bool` | 检查扩展支持 |
| `return glew_manager::get_instance().is_extension_supported(extension.c_str())` | ).is_extension_supported(extension.c_str(): ).is_extension_supported(extension.c_str() | `return` | 未提供说明 |
| `void get_opengl_version(int& major, int& minor) const { glGetIntegerv(GL_MAJOR_VERSION, &major); glGetIntegerv(GL_MINOR_VERSION, &minor); }` | major: int&, GL_MAJOR_VERSION: int& minor) const { glGetIntegerv(, GL_MINOR_VERSION: &major); glGetIntegerv(, minor: & | `void` | 获取OpenGL版本 |
| `glGetIntegerv(GL_MAJOR_VERSION, &major)` | GL_MAJOR_VERSION: GL_MAJOR_VERSION, major: & | `构造` | 未提供说明 |
| `glGetIntegerv(GL_MINOR_VERSION, &minor)` | GL_MINOR_VERSION: GL_MINOR_VERSION, minor: & | `构造` | 未提供说明 |
| `private: bool finish_initialization() { auto& glew_mgr = glew_manager::get_instance(); if (!glew_mgr.initialize()) { print(MES::_err, "<OpenGL_Context> GLEW初始化失败: " + glew_mgr.get_last_error()); #ifdef USE_GLFW if (m_owns_window && m_window) { glfwDestroyWindow(m_window); glfwTerminate(); } #endif m_window = nullptr; return false; } print(MES::_inf, "<OpenGL_Context> OpenGL信息:"); print(MES::_inf, " - 厂商: " + std::string(glew_manager::get_opengl_vendor() ? glew_manager::get_opengl_vendor() : "未知")); print(MES::_inf, " - 渲染器: " + std::string(glew_manager::get_opengl_renderer() ? glew_manager::get_opengl_renderer() : "未知")); print(MES::_inf, " - 版本: " + std::string(glew_manager::get_opengl_version() ? glew_manager::get_opengl_version() : "未知")); print(MES::_inf, " - GLSL版本: " + std::string(glew_manager::get_glsl_version() ? glew_manager::get_glsl_version() : "未知")); glEnable(GL_DEPTH_TEST); glEnable(GL_CULL_FACE); glCullFace(GL_BACK); glFrontFace(GL_CCW); reset_gl_bind_state(); m_initialized = true; print(MES::_inf, "<OpenGL_Context> OpenGL上下文初始化成功"); return true; }` | glew_mgr: ) { auto& = glew_manager::get_instance(); if (!glew_mgr.initialize()) { print(MES::_err, m_window: "<OpenGL_Context> GLEW初始化失败: " + glew_mgr.get_last_error()); #ifdef USE_GLFW if (m_owns_window && m_window) { glfwDestroyWindow(m_window); glfwTerminate(); } #endif = nullptr; return false; } print(MES::_inf, _inf: "<OpenGL_Context> OpenGL信息:"); print(MES::, _inf: " - 厂商: " + std::string(glew_manager::get_opengl_vendor() ? glew_manager::get_opengl_vendor() : "未知")); print(MES::, _inf: " - 渲染器: " + std::string(glew_manager::get_opengl_renderer() ? glew_manager::get_opengl_renderer() : "未知")); print(MES::, _inf: " - 版本: " + std::string(glew_manager::get_opengl_version() ? glew_manager::get_opengl_version() : "未知")); print(MES::, m_initialized: " - GLSL版本: " + std::string(glew_manager::get_glsl_version() ? glew_manager::get_glsl_version() : "未知")); glEnable(GL_DEPTH_TEST); glEnable(GL_CULL_FACE); glCullFace(GL_BACK); glFrontFace(GL_CCW); reset_gl_bind_state(); = true; print(MES::_inf, "<OpenGL_Context> OpenGL上下文初始化成功": "<OpenGL_Context> OpenGL上下文初始化成功" | `private: bool` | 初始化GLEW和默认状态的公共部分 |
| `auto& glew_mgr = glew_manager::get_instance()` | 无 | `auto& glew_mgr =` | 使用GLEW管理器初始化GLEW |
| `print(MES::_err, "<OpenGL_Context> GLEW初始化失败: " + glew_mgr.get_last_error())` | _err: MES::, "<OpenGL_Context> GLEW初始化失败: " + glew_mgr.get_last_error(): "<OpenGL_Context> GLEW初始化失败: " + glew_mgr.get_last_error() | `构造` | 未提供说明 |
| `print(MES::_inf, "<OpenGL_Context> OpenGL信息:")` | _inf: MES::, "<OpenGL_Context> OpenGL信息:": "<OpenGL_Context> OpenGL信息:" | `构造` | 输出OpenGL信息 |
| `print(MES::_inf, " - 厂商: " + std::string(glew_manager::get_opengl_vendor() ? glew_manager::get_opengl_vendor() : "未知"))` | _inf: MES::, " - 厂商: " + std::string(glew_manager::get_opengl_vendor() ? glew_manager::get_opengl_vendor() : "未知"): " - 厂商: " + std::string(glew_manager::get_opengl_vendor() ? glew_manager::get_opengl_vendor() : "未知") | `构造` | 未提供说明 |
| `print(MES::_inf, " - 渲染器: " + std::string(glew_manager::get_opengl_renderer() ? glew_manager::get_opengl_renderer() : "未知"))` | _inf: MES::, " - 渲染器: " + std::string(glew_manager::get_opengl_renderer() ? glew_manager::get_opengl_renderer() : "未知"): " - 渲染器: " + std::string(glew_manager::get_opengl_renderer() ? glew_manager::get_opengl_renderer() : "未知") | `构造` | 未提供说明 |
| `print(MES::_inf, " - 版本: " + std::string(glew_manager::get_opengl_version() ? glew_manager::get_opengl_version() : "未知"))` | _inf: MES::, " - 版本: " + std::string(glew_manager::get_opengl_version() ? glew_manager::get_opengl_version() : "未知"): " - 版本: " + std::string(glew_manager::get_opengl_version() ? glew_manager::get_opengl_version() : "未知") | `构造` | 未提供说明 |
| `print(MES::_inf, " - GLSL版本: " + std::string(glew_manager::get_glsl_version() ? glew_manager::get_glsl_version() : "未知"))` | _inf: MES::, " - GLSL版本: " + std::string(glew_manager::get_glsl_version() ? glew_manager::get_glsl_version() : "未知"): " - GLSL版本: " + std::string(glew_manager::get_glsl_version() ? glew_manager::get_glsl_version() : "未知") | `构造` | 未提供说明 |
| `glEnable(GL_DEPTH_TEST)` | GL_DEPTH_TEST: GL_DEPTH_TEST | `构造` | 启用一些默认状态 |
| `glEnable(GL_CULL_FACE)` | GL_CULL_FACE: GL_CULL_FACE | `构造` | 未提供说明 |
| `glCullFace(GL_BACK)` | GL_BACK: GL_BACK | `构造` | 未提供说明 |
| `glFrontFace(GL_CCW)` | GL_CCW: GL_CCW | `构造` | 未提供说明 |
| `reset_gl_bind_state()` | 无 | `构造` | 清空绑定状态镜像：新上下文的 GL 对象句柄可能与旧上下文复用， 残留镜像会导致"该绑而未绑"的误跳（测试隔离 / 设备重建场景） |
| `print(MES::_inf, "<OpenGL_Context> OpenGL上下文初始化成功")` | _inf: MES::, "<OpenGL_Context> OpenGL上下文初始化成功": "<OpenGL_Context> OpenGL上下文初始化成功" | `构造` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `int& glfw_last_error_code()` | 无 | `int&` | GLFW错误回调：记录最后一次错误码与描述，供窗口创建失败时给出可定位的诊断 （典型：65542 GLFW_API_UNAVAILABLE = "WGL: The driver does not appear to support OpenGL"， 常见于远程/虚拟屏会话——活动桌面落在虚拟显示适配器上，无 OpenGL ICD 可绑定） |
| `std::string& glfw_last_error_desc()` | 无 | `std::string&` | 未提供说明 |
| `void glfw_error_callback(int code, const char* desc)` | code: int, desc: const char* | `void` | 未提供说明 |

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

