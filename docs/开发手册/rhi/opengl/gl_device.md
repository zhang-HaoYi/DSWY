# gl_device

> 模块文件：`include/rhi/opengl/gl_device.h`（声明） / 无独立 `.cpp`
> 职责：定义 gl_fence、gl_semaphore、gl_render_pass、gl_framebuffer、gl_swapchain 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/opengl/gl_device.h` 的职责是：定义 gl_fence、gl_semaphore、gl_render_pass、gl_framebuffer、gl_swapchain 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `gl_fence` | OpenGL同步对象实现 | 具体后端或调用方按接口使用 |
| `gl_semaphore` | 等待1秒 | 具体后端或调用方按接口使用 |
| `gl_render_pass` | OpenGL渲染通道实现 | 具体后端或调用方按接口使用 |
| `gl_framebuffer` | OpenGL帧缓冲区实现 | 具体后端或调用方按接口使用 |
| `gl_swapchain` | OpenGL交换链实现 | 具体后端或调用方按接口使用 |
| `gl_swapchain_texture` | OpenGL默认双缓冲 | 具体后端或调用方按接口使用 |

设计要点：

- `gl_fence`：OpenGL同步对象实现
- `gl_semaphore`：等待1秒
- `gl_render_pass`：OpenGL渲染通道实现
- `gl_framebuffer`：OpenGL帧缓冲区实现

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/opengl/gl_device.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../device.h` | 由源码声明引入 |
| `#include` | `../descriptor_set.h` | 由源码声明引入 |
| `#include` | `../types.h` | 由源码声明引入 |
| `#include` | `gl_context.h` | 由源码声明引入 |
| `#include` | `gl_resources.h` | 由源码声明引入 |
| `#include` | `gl_shader.h` | 由源码声明引入 |
| `#include` | `gl_pipeline.h` | 由源码声明引入 |
| `#include` | `gl_command.h` | 由源码声明引入 |
| `#include` | `gl_descriptor_set.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class gl_fence`

OpenGL同步对象实现

无公开字段。

### `class gl_semaphore`

等待1秒

无公开字段。

### `class gl_render_pass`

OpenGL渲染通道实现

无公开字段。

### `class gl_framebuffer`

OpenGL帧缓冲区实现

无公开字段。

### `class gl_swapchain`

OpenGL交换链实现

无公开字段。

### `class gl_swapchain_texture`

OpenGL默认双缓冲

无公开字段。

### `class gl_device`

OpenGL设备实现

无公开字段。

## 4. API 参考

### `gl_fence`

继承关系：`public fence`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~gl_fence() override` | 无 | `析构` | 未提供说明 |
| `public: gl_fence([[maybe_unused]] bool signaled = false) : m_fence(glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0)) { print(MES::_log, "<OpenGL_Fence> 创建栅栏"); }` | signaled: [[maybe_unused]] bool = false) : m_fence(glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0)) { print(MES::_log, "<OpenGL_Fence> 创建栅栏": "<OpenGL_Fence> 创建栅栏" | `public:` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Fence> 创建栅栏")` | _log: MES::, "<OpenGL_Fence> 创建栅栏": "<OpenGL_Fence> 创建栅栏" | `构造` | 未提供说明 |
| `glDeleteSync(m_fence)` | m_fence: m_fence | `构造` | 未提供说明 |
| `void wait() override { if (m_fence) { glClientWaitSync(m_fence, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000); } }` | m_fence: ) override { if (m_fence) { glClientWaitSync(, GL_SYNC_FLUSH_COMMANDS_BIT: GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000: 1000000000 | `void` | 未提供说明 |
| `glClientWaitSync(m_fence, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000)` | m_fence: m_fence, GL_SYNC_FLUSH_COMMANDS_BIT: GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000: 1000000000 | `构造` | 未提供说明 |
| `void reset() override { if (m_fence) { glDeleteSync(m_fence); } m_fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0); }` | m_fence: ) override { if (m_fence) { glDeleteSync(m_fence); } = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0: 0 | `void` | 未提供说明 |
| `m_fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0)` | GL_SYNC_GPU_COMMANDS_COMPLETE: GL_SYNC_GPU_COMMANDS_COMPLETE, 0: 0 | `m_fence =` | 未提供说明 |
| `bool is_signaled() override { if (!m_fence) return false; GLint result; glGetSynciv(m_fence, GL_SYNC_STATUS, sizeof(GLint), nullptr, &result); return result == GL_SIGNALED; }` | m_fence: ) override { if (!m_fence) return false; GLint result; glGetSynciv(, GL_SYNC_STATUS: GL_SYNC_STATUS, sizeof(GLint): sizeof(GLint), nullptr: nullptr, result: & | `bool` | 未提供说明 |
| `glGetSynciv(m_fence, GL_SYNC_STATUS, sizeof(GLint), nullptr, &result)` | m_fence: m_fence, GL_SYNC_STATUS: GL_SYNC_STATUS, sizeof(GLint): sizeof(GLint), nullptr: nullptr, result: & | `构造` | 未提供说明 |

### `gl_semaphore`

继承关系：`public semaphore`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~gl_semaphore() override` | 无 | `析构` | 未提供说明 |
| `public: gl_semaphore() { print(MES::_log, "<OpenGL_Semaphore> 创建信号量"); }` | _log: ) { print(MES::, "<OpenGL_Semaphore> 创建信号量": "<OpenGL_Semaphore> 创建信号量" | `public:` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Semaphore> 创建信号量")` | _log: MES::, "<OpenGL_Semaphore> 创建信号量": "<OpenGL_Semaphore> 创建信号量" | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Semaphore> 销毁信号量")` | _log: MES::, "<OpenGL_Semaphore> 销毁信号量": "<OpenGL_Semaphore> 销毁信号量" | `构造` | 未提供说明 |

### `gl_render_pass`

继承关系：`public render_pass`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~gl_render_pass() override` | 无 | `析构` | 未提供说明 |
| `public: gl_render_pass(const render_pass_create_info& create_info = render_pass_create_info()) : m_create_info(create_info) { print(MES::_log, "<OpenGL_Render_Pass> 创建渲染通道"); }` | create_info: const render_pass_create_info& = render_pass_create_info()) : m_create_info(create_info) { print(MES::_log, "<OpenGL_Render_Pass> 创建渲染通道": "<OpenGL_Render_Pass> 创建渲染通道" | `public:` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Render_Pass> 创建渲染通道")` | _log: MES::, "<OpenGL_Render_Pass> 创建渲染通道": "<OpenGL_Render_Pass> 创建渲染通道" | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Render_Pass> 销毁渲染通道")` | _log: MES::, "<OpenGL_Render_Pass> 销毁渲染通道": "<OpenGL_Render_Pass> 销毁渲染通道" | `构造` | 未提供说明 |
| `const render_pass_create_info& get_create_info() const { return m_create_info; }` | 无 | `const render_pass_create_info&` | 未提供说明 |

### `gl_framebuffer`

继承关系：`public framebuffer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~gl_framebuffer() override` | 无 | `析构` | 未提供说明 |
| `unbind()` | 无 | `构造` | 未提供说明 |
| `} GLuint get_fbo() const { return m_fbo_id` | 无 | `} GLuint` | 未提供说明 |
| `public: gl_framebuffer([[maybe_unused]] render_pass* render_pass, extents2d extents) : m_extents(extents), m_fbo_id(0) { glGenFramebuffers(1, &m_fbo_id); if (m_fbo_id == 0) { throw rhi_error("创建OpenGL帧缓冲区失败"); } print(MES::_log, "<OpenGL_Framebuffer> 创建帧缓冲区: ID=" + std::to_string(m_fbo_id) + ", 大小=" + std::to_string(extents.width) + "x" + std::to_string(extents.height)); }` | render_pass: [[maybe_unused]] render_pass*, extents2d extents) : m_extents(extents), m_fbo_id(0) { glGenFramebuffers(1: extents2d extents) : m_extents(extents), m_fbo_id(0) { glGenFramebuffers(1, &m_fbo_id); if (m_fbo_id =: &m_fbo_id); if (m_fbo_id = = 0) { throw rhi_error("创建OpenGL帧缓冲区失败"); } print(MES::_log, ID: "<OpenGL_Framebuffer> 创建帧缓冲区: = " + std::to_string(m_fbo_id) + ", 大小: 大小 = " + std::to_string(extents.width) + "x" + std::to_string(extents.height) | `public:` | 未提供说明 |
| `glGenFramebuffers(1, &m_fbo_id)` | 1: 1, m_fbo_id: & | `构造` | 未提供说明 |
| `throw rhi_error("创建OpenGL帧缓冲区失败")` | "创建OpenGL帧缓冲区失败": "创建OpenGL帧缓冲区失败" | `throw` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Framebuffer> 创建帧缓冲区: ID=" + std::to_string(m_fbo_id) + ", 大小=" + std::to_string(extents.width) + "x" + std::to_string(extents.height))` | _log: MES::, ID: "<OpenGL_Framebuffer> 创建帧缓冲区: = " + std::to_string(m_fbo_id) + ", 大小: 大小 = " + std::to_string(extents.width) + "x" + std::to_string(extents.height) | `构造` | 未提供说明 |
| `glDeleteFramebuffers(1, &m_fbo_id)` | 1: 1, m_fbo_id: & | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Framebuffer> 销毁帧缓冲区: ID=" + std::to_string(m_fbo_id))` | _log: MES::, ID: "<OpenGL_Framebuffer> 销毁帧缓冲区: = " + std::to_string(m_fbo_id) | `构造` | 未提供说明 |
| `extents2d get_extents() const override { return m_extents; }` | 无 | `extents2d` | 未提供说明 |
| `void bind() const { glBindFramebuffer(GL_FRAMEBUFFER, m_fbo_id); }` | GL_FRAMEBUFFER: ) const { glBindFramebuffer(, m_fbo_id: m_fbo_id | `void` | 未提供说明 |
| `glBindFramebuffer(GL_FRAMEBUFFER, m_fbo_id)` | GL_FRAMEBUFFER: GL_FRAMEBUFFER, m_fbo_id: m_fbo_id | `构造` | 未提供说明 |
| `static void unbind() { glBindFramebuffer(GL_FRAMEBUFFER, 0); }` | GL_FRAMEBUFFER: ) { glBindFramebuffer(, 0: 0 | `void` | 未提供说明 |
| `glBindFramebuffer(GL_FRAMEBUFFER, 0)` | GL_FRAMEBUFFER: GL_FRAMEBUFFER, 0: 0 | `构造` | 未提供说明 |
| `void attach_texture(GLenum attachment, gl_texture* texture, uint32_t level = 0) { bind(); glFramebufferTexture2D(GL_FRAMEBUFFER, attachment, texture->get_gl_target(), texture->get_gl_texture(), level); unbind(); }` | attachment: GLenum, texture: gl_texture*, level: uint32_t = 0) { bind(); glFramebufferTexture2D(GL_FRAMEBUFFER, attachment: attachment, texture->get_gl_target(), texture->get_gl_texture(), level); unbind(: texture->get_gl_target(), texture->get_gl_texture(), level); unbind( | `void` | 未提供说明 |
| `bind()` | 无 | `构造` | 未提供说明 |
| `glFramebufferTexture2D(GL_FRAMEBUFFER, attachment, texture->get_gl_target(), texture->get_gl_texture(), level)` | GL_FRAMEBUFFER: GL_FRAMEBUFFER, attachment: attachment, level: texture->get_gl_target(), texture->get_gl_texture(), | `构造` | 未提供说明 |

### `gl_swapchain`

继承关系：`public swapchain`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~gl_swapchain() override` | 无 | `析构` | 未提供说明 |
| `public: gl_swapchain(void* window_handle, extents2d extents) : m_window_handle(window_handle), m_extents(extents), m_current_image(0) { print(MES::_log, "<OpenGL_Swapchain> 创建交换链: 大小=" + std::to_string(extents.width) + "x" + std::to_string(extents.height)); }` | window_handle: void*, _log: extents2d extents) : m_window_handle(window_handle), m_extents(extents), m_current_image(0) { print(MES::, "<OpenGL_Swapchain> 创建交换链: 大小: "<OpenGL_Swapchain> 创建交换链: 大小 = " + std::to_string(extents.width) + "x" + std::to_string(extents.height) | `public:` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Swapchain> 创建交换链: 大小=" + std::to_string(extents.width) + "x" + std::to_string(extents.height))` | _log: MES::, "<OpenGL_Swapchain> 创建交换链: 大小: "<OpenGL_Swapchain> 创建交换链: 大小 = " + std::to_string(extents.width) + "x" + std::to_string(extents.height) | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Swapchain> 销毁交换链")` | _log: MES::, "<OpenGL_Swapchain> 销毁交换链": "<OpenGL_Swapchain> 销毁交换链" | `构造` | 未提供说明 |
| `uint32_t acquire_next_image() override { return m_current_image; }` | 无 | `uint32_t` | 未提供说明 |
| `void present([[maybe_unused]] uint32_t image_index) override { #ifdef USE_GLFW GLFWwindow* window = static_cast<GLFWwindow*>(m_window_handle); glfwSwapBuffers(window); #endif }` | window: [[maybe_unused]] uint32_t image_index) override { #ifdef USE_GLFW GLFWwindow* = static_cast<GLFWwindow*>(m_window_handle); glfwSwapBuffers(window | `void` | 未提供说明 |
| `glfwSwapBuffers(window)` | window: window | `构造` | 未提供说明 |
| `extents2d get_extents() const override { return m_extents; }` | 无 | `extents2d` | 未提供说明 |
| `uint32_t get_image_count() const override { return 1; }` | 无 | `uint32_t` | 未提供说明 |
| `std::unique_ptr<texture> get_image([[maybe_unused]] uint32_t index) override { class gl_swapchain_texture : public texture { public: gl_swapchain_texture(extents3d extents) : m_extents(extents), m_format(texture_format::b8g8r8a8_unorm) { print(MES::_log, "<OpenGL_Swapchain_Texture> 创建交换链纹理代理"); } ~gl_swapchain_texture() override { print(MES::_log, "<OpenGL_Swapchain_Texture> 销毁交换链纹理代理"); } texture_type get_type() const override { return texture_type::texture_2d; } texture_format get_format() const override { return m_format; } extents3d get_extents() const override { return m_extents; } uint32_t get_mip_levels() const override { return 1; } uint32_t get_array_layers() const override { return 1; } void upload_data(const void* , uint32_t ) override {} void* get_native_handle() const override { return nullptr; } bool readback_pixels( void* dst, texture_format fmt, uint32_t x, uint32_t y, uint32_t w, uint32_t h, [[maybe_unused]] uint32_t mip_level = 0 ) override { if (!dst) return false; GLenum gl_fmt = (fmt == texture_format::r8g8b8a8_unorm \|\| fmt == texture_format::b8g8r8a8_unorm) ? GL_RGBA : GL_RGBA; GLenum gl_type = GL_UNSIGNED_BYTE; glReadPixels(x, y, w, h, gl_fmt, gl_type, dst); return true; } bool is_swapchain_texture() const { return true; } private: extents3d m_extents; texture_format m_format; }; return std::make_unique<gl_swapchain_texture>( extents3d{m_extents.width, m_extents.height, 1} ); }` | _log: [[maybe_unused]] uint32_t index) override { class gl_swapchain_texture : public texture { public: gl_swapchain_texture(extents3d extents) : m_extents(extents), m_format(texture_format::b8g8r8a8_unorm) { print(MES::, _log: "<OpenGL_Swapchain_Texture> 创建交换链纹理代理"); } ~gl_swapchain_texture() override { print(MES::, "<OpenGL_Swapchain_Texture> 销毁交换链纹理代理"); } texture_type get_type() const override { return texture_type::texture_2d; } texture_format get_format() const override { return m_format; } extents3d get_extents() const override { return m_extents; } uint32_t get_mip_levels() const override { return 1; } uint32_t get_array_layers() const override { return 1; } void upload_data(const void*: "<OpenGL_Swapchain_Texture> 销毁交换链纹理代理"); } texture_type get_type() const override { return texture_type::texture_2d; } texture_format get_format() const override { return m_format; } extents3d get_extents() const override { return m_extents; } uint32_t get_mip_levels() const override { return 1; } uint32_t get_array_layers() const override { return 1; } void upload_data(const void*, dst: uint32_t ) override {} void* get_native_handle() const override { return nullptr; } bool readback_pixels( void*, fmt: texture_format, x: uint32_t, y: uint32_t, w: uint32_t, h: uint32_t, gl_type: [[maybe_unused]] uint32_t mip_level = 0 ) override { if (!dst) return false; GLenum gl_fmt = (fmt == texture_format::r8g8b8a8_unorm \|\| fmt == texture_format::b8g8r8a8_unorm) ? GL_RGBA : GL_RGBA; GLenum = GL_UNSIGNED_BYTE; glReadPixels(x, y: y, w: w, h: h, gl_fmt: gl_fmt, gl_type: gl_type, width: dst); return true; } bool is_swapchain_texture() const { return true; } private: extents3d m_extents; texture_format m_format; }; return std::make_unique<gl_swapchain_texture>( extents3d{m_extents., height: m_extents., 1}: 1} | `std::unique_ptr<texture>` | 未提供说明 |
| `public: gl_swapchain_texture(extents3d extents) : m_extents(extents), m_format(texture_format::b8g8r8a8_unorm) { print(MES::_log, "<OpenGL_Swapchain_Texture> 创建交换链纹理代理"); }` | _log: extents3d extents) : m_extents(extents), m_format(texture_format::b8g8r8a8_unorm) { print(MES::, "<OpenGL_Swapchain_Texture> 创建交换链纹理代理": "<OpenGL_Swapchain_Texture> 创建交换链纹理代理" | `public:` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Swapchain_Texture> 创建交换链纹理代理")` | _log: MES::, "<OpenGL_Swapchain_Texture> 创建交换链纹理代理": "<OpenGL_Swapchain_Texture> 创建交换链纹理代理" | `构造` | 未提供说明 |
| `~gl_swapchain_texture() override { print(MES::_log, "<OpenGL_Swapchain_Texture> 销毁交换链纹理代理"); }` | 无 | `析构` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Swapchain_Texture> 销毁交换链纹理代理")` | _log: MES::, "<OpenGL_Swapchain_Texture> 销毁交换链纹理代理": "<OpenGL_Swapchain_Texture> 销毁交换链纹理代理" | `构造` | 未提供说明 |
| `texture_type get_type() const override { return texture_type::texture_2d; }` | 无 | `texture_type` | 未提供说明 |
| `texture_format get_format() const override { return m_format; }` | 无 | `texture_format` | 未提供说明 |
| `uint32_t get_mip_levels() const override { return 1; }` | 无 | `uint32_t` | 未提供说明 |
| `uint32_t get_array_layers() const override { return 1; }` | 无 | `uint32_t` | 未提供说明 |
| `void upload_data(const void* , uint32_t ) override {}` | const void*: const void*, uint32_t: uint32_t | `void` | 交换链纹理代理不支持数据上传和原生句柄获取 |
| `void* get_native_handle() const override { return nullptr; }` | 无 | `void*` | 未提供说明 |
| `bool readback_pixels( void* dst, texture_format fmt, uint32_t x, uint32_t y, uint32_t w, uint32_t h, [[maybe_unused]] uint32_t mip_level = 0 ) override { if (!dst) return false; GLenum gl_fmt = (fmt == texture_format::r8g8b8a8_unorm \|\| fmt == texture_format::b8g8r8a8_unorm) ? GL_RGBA : GL_RGBA; GLenum gl_type = GL_UNSIGNED_BYTE; glReadPixels(x, y, w, h, gl_fmt, gl_type, dst); return true; }` | dst: void*, fmt: texture_format, x: uint32_t, y: uint32_t, w: uint32_t, h: uint32_t, gl_type: [[maybe_unused]] uint32_t mip_level = 0 ) override { if (!dst) return false; GLenum gl_fmt = (fmt == texture_format::r8g8b8a8_unorm \|\| fmt == texture_format::b8g8r8a8_unorm) ? GL_RGBA : GL_RGBA; GLenum = GL_UNSIGNED_BYTE; glReadPixels(x, y: y, w: w, h: h, gl_fmt: gl_fmt, gl_type: gl_type, dst: dst | `bool` | 交换链纹理 readback：通过 glReadPixels 从当前帧缓冲读回 |
| `glReadPixels(x, y, w, h, gl_fmt, gl_type, dst)` | x: x, y: y, w: w, h: h, gl_fmt: gl_fmt, gl_type: gl_type, dst: dst | `构造` | 未提供说明 |
| `bool is_swapchain_texture() const { return true; }` | 无 | `bool` | 未提供说明 |

### `gl_swapchain_texture`

继承关系：`public texture`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~gl_swapchain_texture() override` | 无 | `析构` | 未提供说明 |
| `public: gl_swapchain_texture(extents3d extents) : m_extents(extents), m_format(texture_format::b8g8r8a8_unorm) { print(MES::_log, "<OpenGL_Swapchain_Texture> 创建交换链纹理代理"); }` | _log: extents3d extents) : m_extents(extents), m_format(texture_format::b8g8r8a8_unorm) { print(MES::, "<OpenGL_Swapchain_Texture> 创建交换链纹理代理": "<OpenGL_Swapchain_Texture> 创建交换链纹理代理" | `public:` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Swapchain_Texture> 创建交换链纹理代理")` | _log: MES::, "<OpenGL_Swapchain_Texture> 创建交换链纹理代理": "<OpenGL_Swapchain_Texture> 创建交换链纹理代理" | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Swapchain_Texture> 销毁交换链纹理代理")` | _log: MES::, "<OpenGL_Swapchain_Texture> 销毁交换链纹理代理": "<OpenGL_Swapchain_Texture> 销毁交换链纹理代理" | `构造` | 未提供说明 |
| `texture_type get_type() const override { return texture_type::texture_2d; }` | 无 | `texture_type` | 未提供说明 |
| `texture_format get_format() const override { return m_format; }` | 无 | `texture_format` | 未提供说明 |
| `extents3d get_extents() const override { return m_extents; }` | 无 | `extents3d` | 未提供说明 |
| `uint32_t get_mip_levels() const override { return 1; }` | 无 | `uint32_t` | 未提供说明 |
| `uint32_t get_array_layers() const override { return 1; }` | 无 | `uint32_t` | 未提供说明 |
| `void upload_data(const void* , uint32_t ) override {}` | const void*: const void*, uint32_t: uint32_t | `void` | 交换链纹理代理不支持数据上传和原生句柄获取 |
| `void* get_native_handle() const override { return nullptr; }` | 无 | `void*` | 未提供说明 |
| `bool readback_pixels( void* dst, texture_format fmt, uint32_t x, uint32_t y, uint32_t w, uint32_t h, [[maybe_unused]] uint32_t mip_level = 0 ) override { if (!dst) return false; GLenum gl_fmt = (fmt == texture_format::r8g8b8a8_unorm \|\| fmt == texture_format::b8g8r8a8_unorm) ? GL_RGBA : GL_RGBA; GLenum gl_type = GL_UNSIGNED_BYTE; glReadPixels(x, y, w, h, gl_fmt, gl_type, dst); return true; }` | dst: void*, fmt: texture_format, x: uint32_t, y: uint32_t, w: uint32_t, h: uint32_t, gl_type: [[maybe_unused]] uint32_t mip_level = 0 ) override { if (!dst) return false; GLenum gl_fmt = (fmt == texture_format::r8g8b8a8_unorm \|\| fmt == texture_format::b8g8r8a8_unorm) ? GL_RGBA : GL_RGBA; GLenum = GL_UNSIGNED_BYTE; glReadPixels(x, y: y, w: w, h: h, gl_fmt: gl_fmt, gl_type: gl_type, dst: dst | `bool` | 交换链纹理 readback：通过 glReadPixels 从当前帧缓冲读回 |
| `glReadPixels(x, y, w, h, gl_fmt, gl_type, dst)` | x: x, y: y, w: w, h: h, gl_fmt: gl_fmt, gl_type: gl_type, dst: dst | `构造` | 未提供说明 |
| `bool is_swapchain_texture() const { return true; }` | 无 | `bool` | 未提供说明 |

### `gl_device`

继承关系：`public device`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~gl_device() override` | 无 | `析构` | 未提供说明 |
| `std::unique_ptr<buffer> create_staging_buffer( size_t size, buffer_type type = buffer_type::storage, staging_direction direction = staging_direction::bidirectional ) override` | size: size_t, type: buffer_type = buffer_type::storage, direction: staging_direction = staging_direction::bidirectional | `std::unique_ptr<buffer>` | ===== 新增：暂存缓冲区创建 ===== |
| `if (!mapped) return false` | mapped: ! | `构造` | 未提供说明 |
| `std::memcpy(mapped, data, size)` | mapped: mapped, data: data, size: size | `构造` | 未提供说明 |
| `gl_buf->unmap(); return true; } bool download_buffer_from_gpu( buffer* staging, void* out_data, size_t size ) override` | staging: ); return true; } bool download_buffer_from_gpu( buffer*, out_data: void*, size: size_t | `gl_buf->` | 未提供说明 |
| `} for (const auto& r : reqs) { if (!r.staging \|\| !r.out_data) return false` | out_data: const auto& r : reqs) { if (!r.staging \|\| !r. | `}` | 计算调度组数上限（三维） |
| `} glMemoryBarrier(GL_ALL_BARRIER_BITS); glFinish(); for (const auto& r : reqs) { if (!download_one_mapped(r.staging, r.out_data, r.size)) return false` | GL_ALL_BARRIER_BITS); glFinish(); for (const auto& r : reqs) { if (!download_one_mapped(r.staging, r.out_data, r.size): GL_ALL_BARRIER_BITS); glFinish(); for (const auto& r : reqs) { if (!download_one_mapped(r.staging, r.out_data, r.size) | `}` | 确保 GPU 计算完成后再读取（旧序为 ensure_storage 在前 |
| `} return true; } void set_raytracing_state([[maybe_unused]] bool enable)` | enable: [[maybe_unused]] bool | `} return true; } void` | 未提供说明 |
| `public: gl_device(gl_context* context) : m_context(context) { print(MES::_log, "<OpenGL_Device> 创建设备"); }` | _log: gl_context* context) : m_context(context) { print(MES::, "<OpenGL_Device> 创建设备": "<OpenGL_Device> 创建设备" | `public:` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Device> 创建设备")` | _log: MES::, "<OpenGL_Device> 创建设备": "<OpenGL_Device> 创建设备" | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Device> 销毁设备")` | _log: MES::, "<OpenGL_Device> 销毁设备": "<OpenGL_Device> 销毁设备" | `构造` | 未提供说明 |
| `std::unique_ptr<buffer> create_buffer( size_t size, buffer_type type, buffer_usage usage, memory_property properties ) override { return std::make_unique<gl_buffer>(size, type, usage, properties); }` | size: size_t, type: buffer_type, usage: buffer_usage, size: memory_property properties ) override { return std::make_unique<gl_buffer>(, type: type, usage: usage, properties: properties | `std::unique_ptr<buffer>` | 未提供说明 |
| `std::unique_ptr<texture> create_texture( texture_type type, texture_format format, extents3d extents, uint32_t mip_levels, uint32_t array_layers, texture_usage usage ) override { return std::make_unique<gl_texture>(type, format, extents, mip_levels, array_layers, usage); }` | type: texture_type, format: texture_format, extents: extents3d, mip_levels: uint32_t, array_layers: uint32_t, type: texture_usage usage ) override { return std::make_unique<gl_texture>(, format: format, extents: extents, mip_levels: mip_levels, array_layers: array_layers, usage: usage | `std::unique_ptr<texture>` | 未提供说明 |
| `std::unique_ptr<sampler> create_sampler( filter_mode mag_filter, filter_mode min_filter, address_mode address_u, address_mode address_v, address_mode address_w, compare_op compare_op = compare_op::never ) override { return std::make_unique<gl_sampler>(mag_filter, min_filter, address_u, address_v, address_w, compare_op); }` | mag_filter: filter_mode, min_filter: filter_mode, address_u: address_mode, address_v: address_mode, address_w: address_mode, compare_op: compare_op = compare_op::never ) override { return std::make_unique<gl_sampler>(mag_filter, min_filter: min_filter, address_u: address_u, address_v: address_v, address_w: address_w, compare_op: compare_op | `std::unique_ptr<sampler>` | 未提供说明 |
| `std::unique_ptr<shader> create_shader( const std::string& shader_code, const std::string& entry_point ) override { return std::make_unique<gl_shader>(shader_code, entry_point); }` | shader_code: const std::string&, shader_code: const std::string& entry_point ) override { return std::make_unique<gl_shader>(, entry_point: entry_point | `std::unique_ptr<shader>` | 未提供说明 |
| `std::unique_ptr<pipeline_layout> create_pipeline_layout() override { return std::make_unique<gl_pipeline_layout>(); }` | ) override { return std::make_unique<gl_pipeline_layout>(: ) override { return std::make_unique<gl_pipeline_layout>( | `std::unique_ptr<pipeline_layout>` | 未提供说明 |
| `std::unique_ptr<graphics_pipeline> create_graphics_pipeline( const graphics_pipeline_create_info& create_info, shader* vertex_shader, shader* fragment_shader, pipeline_layout* layout, render_pass* render_pass ) override { auto* gl_vert = dynamic_cast<gl_shader*>(vertex_shader); auto* gl_frag = dynamic_cast<gl_shader*>(fragment_shader); return std::make_unique<gl_graphics_pipeline>(layout, render_pass, create_info, gl_vert, gl_frag); }` | create_info: const graphics_pipeline_create_info&, vertex_shader: shader*, fragment_shader: shader*, layout: pipeline_layout*, gl_frag: render_pass* render_pass ) override { auto* gl_vert = dynamic_cast<gl_shader*>(vertex_shader); auto* = dynamic_cast<gl_shader*>(fragment_shader); return std::make_unique<gl_graphics_pipeline>(layout, render_pass: render_pass, create_info: create_info, gl_vert: gl_vert, gl_frag: gl_frag | `std::unique_ptr<graphics_pipeline>` | 未提供说明 |
| `std::unique_ptr<compute_pipeline> create_compute_pipeline( shader* compute_shader, pipeline_layout* layout ) override { auto* gl_comp = dynamic_cast<gl_shader*>(compute_shader); return std::make_unique<gl_compute_pipeline>(layout, gl_comp); }` | compute_shader: shader*, gl_comp: pipeline_layout* layout ) override { auto* = dynamic_cast<gl_shader*>(compute_shader); return std::make_unique<gl_compute_pipeline>(layout, gl_comp: gl_comp | `std::unique_ptr<compute_pipeline>` | 未提供说明 |
| `std::unique_ptr<command_pool> create_command_pool() override { return std::make_unique<gl_command_pool>(); }` | ) override { return std::make_unique<gl_command_pool>(: ) override { return std::make_unique<gl_command_pool>( | `std::unique_ptr<command_pool>` | 未提供说明 |
| `std::unique_ptr<descriptor_pool> create_descriptor_pool( const descriptor_pool_create_info& create_info ) override { return std::make_unique<gl_descriptor_pool>(create_info); }` | create_info: const descriptor_pool_create_info& create_info ) override { return std::make_unique<gl_descriptor_pool>( | `std::unique_ptr<descriptor_pool>` | 未提供说明 |
| `std::unique_ptr<fence> create_fence(bool signaled = false) override { return std::make_unique<gl_fence>(signaled); }` | signaled: bool = false) override { return std::make_unique<gl_fence>(signaled | `std::unique_ptr<fence>` | 未提供说明 |
| `std::unique_ptr<semaphore> create_semaphore() override { return std::make_unique<gl_semaphore>(); }` | ) override { return std::make_unique<gl_semaphore>(: ) override { return std::make_unique<gl_semaphore>( | `std::unique_ptr<semaphore>` | 未提供说明 |
| `std::unique_ptr<swapchain> create_swapchain( void* window_handle, extents2d extents ) override { return std::make_unique<gl_swapchain>(window_handle, extents); }` | window_handle: void*, window_handle: extents2d extents ) override { return std::make_unique<gl_swapchain>(, extents: extents | `std::unique_ptr<swapchain>` | 未提供说明 |
| `std::unique_ptr<render_pass> create_render_pass( const render_pass_create_info& create_info ) override { return std::make_unique<gl_render_pass>(create_info); }` | create_info: const render_pass_create_info& create_info ) override { return std::make_unique<gl_render_pass>( | `std::unique_ptr<render_pass>` | 未提供说明 |
| `std::unique_ptr<framebuffer> create_framebuffer( render_pass* render_pass, extents2d extents ) override { return std::make_unique<gl_framebuffer>(render_pass, extents); }` | render_pass: render_pass*, render_pass: extents2d extents ) override { return std::make_unique<gl_framebuffer>(, extents: extents | `std::unique_ptr<framebuffer>` | 未提供说明 |
| `backend_type get_backend_type() const override { return backend_type::opengl; }` | 无 | `backend_type` | 未提供说明 |
| `bool supports_feature(const std::string& feature) const override { if (feature == "compute_shader") { return true; } if (feature == "tessellation") { return true; } if (feature == "geometry_shader") { return true; } if (feature == "raytracing") { return false; } if (feature == "mesh_shader") { return false; } if (feature == "variable_rate_shading") { return false; } if (feature == "sampler_feedback") { return false; } return false; }` | const std::string& feature) const override { if (feature == "compute_shader") { return true; } if (feature == "tessellation") { return true; } if (feature == "geometry_shader") { return true; } if (feature == "raytracing") { return false; } if (feature == "mesh_shader") { return false; } if (feature == "variable_rate_shading") { return false; } if (feature =: const std::string& feature) const override { if (feature == "compute_shader") { return true; } if (feature == "tessellation") { return true; } if (feature == "geometry_shader") { return true; } if (feature == "raytracing") { return false; } if (feature == "mesh_shader") { return false; } if (feature == "variable_rate_shading") { return false; } if (feature = = "sampler_feedback" | `bool` | 未提供说明 |
| `device_info get_device_info() const override { device_info info; const GLubyte* renderer = glGetString(GL_RENDERER); if (renderer) { info.device_name = reinterpret_cast<const char*>(renderer); } GLint max_work_group_size[3]; glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_SIZE, 0, &max_work_group_size[0]); info.max_compute_work_group_size = static_cast<uint32_t>(max_work_group_size[0]); for (int i = 0; i < 3; ++i) { GLint count = 0; glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, i, &count); info.max_compute_work_group_count[i] = static_cast<uint32_t>(count); } GLint max_ssbo = 0; glGetIntegerv(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &max_ssbo); if (max_ssbo > 0) { info.max_storage_buffer_size = static_cast<size_t>(max_ssbo); } GLint memory_info[4] = {0, 0, 0, 0}; glGetIntegerv(GL_GPU_MEMORY_INFO_TOTAL_AVAILABLE_MEMORY_NVX, memory_info); if (memory_info[0] > 0) { info.dedicated_video_memory = static_cast<size_t>(memory_info[0]) * 1024; } return info; }` | device_name: ) const override { device_info info; const GLubyte* renderer = glGetString(GL_RENDERER); if (renderer) { info. = reinterpret_cast<const char*>(renderer); } GLint max_work_group_size[3]; glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_SIZE, 0: 0, memory_info: &max_work_group_size[0]); info.max_compute_work_group_size = static_cast<uint32_t>(max_work_group_size[0]); for (int i = 0; i < 3; ++i) { GLint count = 0; glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, i, &count); info.max_compute_work_group_count[i] = static_cast<uint32_t>(count); } GLint max_ssbo = 0; glGetIntegerv(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &max_ssbo); if (max_ssbo > 0) { info.max_storage_buffer_size = static_cast<size_t>(max_ssbo); } GLint memory_info[4] = {0, 0, 0, 0}; glGetIntegerv(GL_GPU_MEMORY_INFO_TOTAL_AVAILABLE_MEMORY_NVX, dedicated_video_memory: memory_info); if (memory_info[0] > 0) { info. = static_cast<size_t>(memory_info[0] | `device_info` | ===== 新增：设备信息查询 ===== |
| `const GLubyte* renderer = glGetString(GL_RENDERER)` | GL_RENDERER: GL_RENDERER | `const GLubyte* renderer =` | 未提供说明 |
| `glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_SIZE, 0, &max_work_group_size[0])` | GL_MAX_COMPUTE_WORK_GROUP_SIZE: GL_MAX_COMPUTE_WORK_GROUP_SIZE, 0: 0, max_work_group_size: &max_work_group_size[0] | `构造` | 未提供说明 |
| `glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, i, &count)` | GL_MAX_COMPUTE_WORK_GROUP_COUNT: GL_MAX_COMPUTE_WORK_GROUP_COUNT, i: i, count: & | `构造` | 未提供说明 |
| `glGetIntegerv(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &max_ssbo)` | GL_MAX_SHADER_STORAGE_BLOCK_SIZE: GL_MAX_SHADER_STORAGE_BLOCK_SIZE, max_ssbo: & | `构造` | 未提供说明 |
| `glGetIntegerv(GL_GPU_MEMORY_INFO_TOTAL_AVAILABLE_MEMORY_NVX, memory_info)` | GL_GPU_MEMORY_INFO_TOTAL_AVAILABLE_MEMORY_NVX: GL_GPU_MEMORY_INFO_TOTAL_AVAILABLE_MEMORY_NVX, memory_info: memory_info | `构造` | 未提供说明 |
| `glGetIntegerv(GL_MAX_COMPUTE_SHARED_MEMORY_SIZE, &max_shared_mem)` | GL_MAX_COMPUTE_SHARED_MEMORY_SIZE: GL_MAX_COMPUTE_SHARED_MEMORY_SIZE, max_shared_mem: & | `构造` | T1 新增：单个 workgroup 的 LDS 上限（字节），仅当查询值大于 0 时写入 device_info::max_compute_shared_memory_size，否则保留 0 = 未知 |
| `bool supports_texture_format(texture_format format) const override { switch (format) { case texture_format::r8g8b8a8_unorm: case texture_format::r8g8b8a8_srgb: case texture_format::b8g8r8a8_unorm: case texture_format::b8g8r8a8_srgb: case texture_format::r8_unorm: case texture_format::r8g8_unorm: case texture_format::r16g16b16a16_float: case texture_format::r32g32b32a32_float: case texture_format::r32_float: case texture_format::d16_unorm: case texture_format::d24_unorm_s8_uint: case texture_format::d32_float: return true; default: return false; } }` | format: texture_format format) const override { switch ( | `bool` | ===== 新增：纹理格式支持查询 ===== |
| `std::unique_ptr<buffer> create_staging_buffer( size_t size, buffer_type type = buffer_type::storage, staging_direction direction = staging_direction::bidirectional ) override { return std::make_unique<gl_buffer>(size, type, buffer_usage::storage_buffer, memory_property::host_visible); }` | size: size_t, type: buffer_type = buffer_type::storage, direction: staging_direction = staging_direction::bidirectional ) override { return std::make_unique<gl_buffer>(size, type: type, storage_buffer: buffer_usage::, host_visible: memory_property:: | `std::unique_ptr<buffer>` | ===== 新增：暂存缓冲区创建 ===== |
| `bool upload_buffer_to_gpu( buffer* staging, const void* data, size_t size ) override { if (!staging \|\| !data) return false; auto* gl_buf = dynamic_cast<gl_buffer*>(staging); if (!gl_buf) return false; if (!gl_buf->ensure_storage()) return false; void* mapped = gl_buf->map(); if (!mapped) return false; std::memcpy(mapped, data, size); gl_buf->unmap(); return true; }` | staging: buffer*, data: const void*, mapped: size_t size ) override { if (!staging \|\| !data) return false; auto* gl_buf = dynamic_cast<gl_buffer*>(staging); if (!gl_buf) return false; if (!gl_buf->ensure_storage()) return false; void* = gl_buf->map(); if (!mapped) return false; std::memcpy(mapped, data, size); gl_buf->unmap( | `bool` | ===== 新增：上传数据到 GPU ===== |
| `void* mapped = gl_buf->map()` | 无 | `void* mapped = gl_buf->` | 未提供说明 |
| `gl_buf->unmap()` | 无 | `gl_buf->` | 未提供说明 |
| `bool download_buffer_from_gpu( buffer* staging, void* out_data, size_t size ) override { if (!staging \|\| !out_data) return false; glMemoryBarrier(GL_ALL_BARRIER_BITS); glFinish(); return download_one_mapped(staging, out_data, size); }` | staging: buffer*, out_data: void*, staging: size_t size ) override { if (!staging \|\| !out_data) return false; glMemoryBarrier(GL_ALL_BARRIER_BITS); glFinish(); return download_one_mapped(, out_data: out_data, size: size | `bool` | ===== 新增：从 GPU 读回数据 ===== |
| `glMemoryBarrier(GL_ALL_BARRIER_BITS)` | GL_ALL_BARRIER_BITS: GL_ALL_BARRIER_BITS | `构造` | 确保 GPU 计算完成后再读取（旧序为 ensure_storage 在前 |
| `glFinish()` | 无 | `构造` | 未提供说明 |
| `return download_one_mapped(staging, out_data, size)` | staging: staging, out_data: out_data, size: size | `return` | 未提供说明 |
| `bool download_buffers_from_gpu( const std::vector<download_request>& reqs ) override { if (reqs.empty()) return true; if (reqs.size() == 1) { return download_buffer_from_gpu(reqs[0].staging, reqs[0].out_data, reqs[0].size); } for (const auto& r : reqs) { if (!r.staging \|\| !r.out_data) return false; } glMemoryBarrier(GL_ALL_BARRIER_BITS); glFinish(); for (const auto& r : reqs) { if (!download_one_mapped(r.staging, r.out_data, r.size)) return false; } return true; }` | const std::vector<download_request>& reqs ) override { if (reqs.empty()) return true; if (reqs.size() =: const std::vector<download_request>& reqs ) override { if (reqs.empty()) return true; if (reqs.size() = = 1) { return download_buffer_from_gpu(reqs[0].staging, out_data: reqs[0]., reqs[0].size); } for (const auto& r : reqs) { if (!r.staging \|\| !r.out_data) return false; } glMemoryBarrier(GL_ALL_BARRIER_BITS); glFinish(); for (const auto& r : reqs) { if (!download_one_mapped(r.staging, r.out_data, r.size): reqs[0].size); } for (const auto& r : reqs) { if (!r.staging \|\| !r.out_data) return false; } glMemoryBarrier(GL_ALL_BARRIER_BITS); glFinish(); for (const auto& r : reqs) { if (!download_one_mapped(r.staging, r.out_data, r.size) | `bool` | 原先 GL 未覆写本接口 ⇒ 走 device 基类默认实现（逐条调 download_buffer_from_gpu），每条各一次 glMemoryBarrier+glFinish 全卡等待 |
| `return download_buffer_from_gpu(reqs[0].staging, reqs[0].out_data, reqs[0].size)` | staging: reqs[0]., out_data: reqs[0]., size: reqs[0]. | `return` | 未提供说明 |
| `void set_raytracing_state([[maybe_unused]] bool enable) { print(MES::_war, "<OpenGL_Device> 光线追踪不支持，忽略设置"); }` | _war: [[maybe_unused]] bool enable) { print(MES::, "<OpenGL_Device> 光线追踪不支持，忽略设置": "<OpenGL_Device> 光线追踪不支持，忽略设置" | `void` | 未提供说明 |
| `print(MES::_war, "<OpenGL_Device> 光线追踪不支持，忽略设置")` | _war: MES::, "<OpenGL_Device> 光线追踪不支持，忽略设置": "<OpenGL_Device> 光线追踪不支持，忽略设置" | `构造` | 未提供说明 |
| `void set_mesh_shader_state([[maybe_unused]] bool enable) { print(MES::_war, "<OpenGL_Device> 网格着色器不支持，忽略设置"); }` | _war: [[maybe_unused]] bool enable) { print(MES::, "<OpenGL_Device> 网格着色器不支持，忽略设置": "<OpenGL_Device> 网格着色器不支持，忽略设置" | `void` | 未提供说明 |
| `print(MES::_war, "<OpenGL_Device> 网格着色器不支持，忽略设置")` | _war: MES::, "<OpenGL_Device> 网格着色器不支持，忽略设置": "<OpenGL_Device> 网格着色器不支持，忽略设置" | `构造` | 未提供说明 |
| `void set_variable_rate_shading([[maybe_unused]] float rate) { print(MES::_war, "<OpenGL_Device> 可变速率着色不支持，忽略设置"); }` | _war: [[maybe_unused]] float rate) { print(MES::, "<OpenGL_Device> 可变速率着色不支持，忽略设置": "<OpenGL_Device> 可变速率着色不支持，忽略设置" | `void` | 未提供说明 |
| `print(MES::_war, "<OpenGL_Device> 可变速率着色不支持，忽略设置")` | _war: MES::, "<OpenGL_Device> 可变速率着色不支持，忽略设置": "<OpenGL_Device> 可变速率着色不支持，忽略设置" | `构造` | 未提供说明 |
| `void begin_render_pass_dx12_style([[maybe_unused]] const std::string& name) { }` | name: [[maybe_unused]] const std::string& | `void` | 未提供说明 |
| `void end_render_pass_dx12_style() { }` | 无 | `void` | 未提供说明 |
| `void set_resource_barrier_dx12_style([[maybe_unused]] const std::string& resource_name, [[maybe_unused]] resource_state from, [[maybe_unused]] resource_state to) { glMemoryBarrier(GL_ALL_BARRIER_BITS); }` | resource_name: [[maybe_unused]] const std::string&, from: [[maybe_unused]] resource_state, GL_ALL_BARRIER_BITS: [[maybe_unused]] resource_state to) { glMemoryBarrier( | `void` | 未提供说明 |
| `void execute_indirect_dx12_style([[maybe_unused]] uint32_t max_command_count, [[maybe_unused]] const std::unique_ptr<buffer>& command_buffer) { print(MES::_war, "<OpenGL_Device> 间接绘制不支持，忽略调用"); }` | max_command_count: [[maybe_unused]] uint32_t, _war: [[maybe_unused]] const std::unique_ptr<buffer>& command_buffer) { print(MES::, "<OpenGL_Device> 间接绘制不支持，忽略调用": "<OpenGL_Device> 间接绘制不支持，忽略调用" | `void` | 未提供说明 |
| `print(MES::_war, "<OpenGL_Device> 间接绘制不支持，忽略调用")` | _war: MES::, "<OpenGL_Device> 间接绘制不支持，忽略调用": "<OpenGL_Device> 间接绘制不支持，忽略调用" | `构造` | 未提供说明 |
| `void set_descriptor_heap_dx12_style([[maybe_unused]] const std::string& heap_name) { }` | heap_name: [[maybe_unused]] const std::string& | `void` | 未提供说明 |
| `private: bool download_one_mapped(buffer* staging, void* out_data, size_t size) { if (!staging \|\| !out_data) return false; auto* gl_buf = dynamic_cast<gl_buffer*>(staging); if (!gl_buf) return false; if (!gl_buf->ensure_storage()) return false; const void* mapped = gl_buf->map(); if (!mapped) return false; std::memcpy(out_data, mapped, size); gl_buf->unmap(); return true; }` | staging: buffer*, out_data: void*, mapped: size_t size) { if (!staging \|\| !out_data) return false; auto* gl_buf = dynamic_cast<gl_buffer*>(staging); if (!gl_buf) return false; if (!gl_buf->ensure_storage()) return false; const void* = gl_buf->map(); if (!mapped) return false; std::memcpy(out_data, mapped, size); gl_buf->unmap( | `private: bool` | 单缓冲 map→memcpy→unmap（不含就绪同步 |
| `std::memcpy(out_data, mapped, size)` | out_data: out_data, mapped: mapped, size: size | `构造` | 未提供说明 |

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

