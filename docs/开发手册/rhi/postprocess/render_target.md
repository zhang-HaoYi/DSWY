# render_target

> 模块文件：`include/rhi/postprocess/render_target.h`（声明） / 无独立 `.cpp`
> 职责：定义 render_target、render_target_pool 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/postprocess/render_target.h` 的职责是：定义 render_target、render_target_pool 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `render_target` | 每个渲染目标包含一个颜色纹理和一个对应的FBO | 具体后端或调用方按接口使用 |
| `render_target_pool` | 渲染目标池 - 管理多个离屏渲染目标，支持双缓冲ping-pong | 具体后端或调用方按接口使用 |

设计要点：

- `render_target`：每个渲染目标包含一个颜色纹理和一个对应的FBO
- `render_target_pool`：渲染目标池 - 管理多个离屏渲染目标，支持双缓冲ping-pong

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/postprocess/render_target.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../types.h` | 由源码声明引入 |
| `#include` | `../opengl/gl_resources.h` | 由源码声明引入 |
| `#include` | `../opengl/gl_device.h` | 由源码声明引入 |
| `#include` | `../opengl/gl_utils.h` | 由源码声明引入 |
| `#include` | `../opengl/glew_init.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class render_target`

每个渲染目标包含一个颜色纹理和一个对应的FBO

无公开字段。

### `class render_target_pool`

渲染目标池 - 管理多个离屏渲染目标，支持双缓冲ping-pong

无公开字段。

## 4. API 参考

### `render_target`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `render_target() = default` | 无 | `构造` | 未提供说明 |
| `bool create(uint32_t width, uint32_t height, texture_format format = texture_format::r8g8b8a8_unorm, bool create_depth = false)` | width: uint32_t, height: uint32_t, format: texture_format = texture_format::r8g8b8a8_unorm, create_depth: bool = false | `bool` | 创建指定尺寸的渲染目标 |
| `void destroy()` | 无 | `void` | 销毁资源 |
| `GLuint get_fbo_id() const` | 无 | `GLuint` | 获取帧缓冲区ID |
| `bool create(uint32_t width, uint32_t height, texture_format format = texture_format::r8g8b8a8_unorm, bool create_depth = false) { width_ = width; height_ = height; format_ = format; extents3d extents{width, height, 1}; color_texture_ = std::make_unique<opengl::gl_texture>( texture_type::texture_2d, format, extents, 1, 1, texture_usage::color_attachment \| texture_usage::sampled ); glBindTexture(GL_TEXTURE_2D, color_texture_->get_gl_texture()); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE); glBindTexture(GL_TEXTURE_2D, 0); glGenFramebuffers(1, &fbo_id_); glBindFramebuffer(GL_FRAMEBUFFER, fbo_id_); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color_texture_->get_gl_texture(), 0); if (create_depth) { create_depth_attachment(); } GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER); glBindFramebuffer(GL_FRAMEBUFFER, 0); if (status != GL_FRAMEBUFFER_COMPLETE) { print(MES::_err, "<PostProcess::RenderTarget> 帧缓冲区不完整: 0x" + std::to_string(status)); return false; } print(MES::_inf, "<PostProcess::RenderTarget> 创建渲染目标: " + std::to_string(width) + "x" + std::to_string(height)); return true; }` | width: uint32_t, height: uint32_t, format: texture_format = texture_format::r8g8b8a8_unorm, color_texture_: bool create_depth = false) { width_ = width; height_ = height; format_ = format; extents3d extents{width, height, 1}; = std::make_unique<opengl::gl_texture>( texture_type::texture_2d, format: format, extents: extents, 1: 1, 1: 1, GL_TEXTURE_2D: texture_usage::color_attachment \| texture_usage::sampled ); glBindTexture(, color_texture_->get_gl_texture()); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE); glBindTexture(GL_TEXTURE_2D, 0); glGenFramebuffers(1, &fbo_id_); glBindFramebuffer(GL_FRAMEBUFFER, fbo_id_); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color_texture_->get_gl_texture(), 0); if (create_depth) { create_depth_attachment(); } GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER); glBindFramebuffer(GL_FRAMEBUFFER, 0); if (status !: color_texture_->get_gl_texture()); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE); glBindTexture(GL_TEXTURE_2D, 0); glGenFramebuffers(1, &fbo_id_); glBindFramebuffer(GL_FRAMEBUFFER, fbo_id_); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color_texture_->get_gl_texture(), 0); if (create_depth) { create_depth_attachment(); } GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER); glBindFramebuffer(GL_FRAMEBUFFER, 0); if (status ! = GL_FRAMEBUFFER_COMPLETE) { print(MES::_err, "<PostProcess::RenderTarget> 帧缓冲区不完整: 0x" + std::to_string(status)); return false; } print(MES::_inf, "<PostProcess::RenderTarget> 创建渲染目标: " + std::to_string(width) + "x" + std::to_string(height) | `bool` | 创建指定尺寸的渲染目标 |
| `glBindTexture(GL_TEXTURE_2D, color_texture_->get_gl_texture())` | GL_TEXTURE_2D: GL_TEXTURE_2D, color_texture_->get_gl_texture(): color_texture_->get_gl_texture() | `构造` | 设置纹理过滤参数 |
| `glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR)` | GL_TEXTURE_2D: GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER: GL_TEXTURE_MIN_FILTER, GL_LINEAR: GL_LINEAR | `构造` | 未提供说明 |
| `glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR)` | GL_TEXTURE_2D: GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER: GL_TEXTURE_MAG_FILTER, GL_LINEAR: GL_LINEAR | `构造` | 未提供说明 |
| `glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE)` | GL_TEXTURE_2D: GL_TEXTURE_2D, GL_TEXTURE_WRAP_S: GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE: GL_CLAMP_TO_EDGE | `构造` | 未提供说明 |
| `glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE)` | GL_TEXTURE_2D: GL_TEXTURE_2D, GL_TEXTURE_WRAP_T: GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE: GL_CLAMP_TO_EDGE | `构造` | 未提供说明 |
| `glBindTexture(GL_TEXTURE_2D, 0)` | GL_TEXTURE_2D: GL_TEXTURE_2D, 0: 0 | `构造` | 未提供说明 |
| `glGenFramebuffers(1, &fbo_id_)` | 1: 1, fbo_id_: & | `构造` | 创建帧缓冲区 |
| `glBindFramebuffer(GL_FRAMEBUFFER, fbo_id_)` | GL_FRAMEBUFFER: GL_FRAMEBUFFER, fbo_id_: fbo_id_ | `构造` | 未提供说明 |
| `glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color_texture_->get_gl_texture(), 0)` | GL_FRAMEBUFFER: GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0: GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D: GL_TEXTURE_2D, color_texture_->get_gl_texture(), 0: color_texture_->get_gl_texture(), 0 | `构造` | 未提供说明 |
| `create_depth_attachment()` | 无 | `构造` | 未提供说明 |
| `GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER)` | GL_FRAMEBUFFER: GL_FRAMEBUFFER | `GLenum status =` | 检查帧缓冲区完整性 |
| `glBindFramebuffer(GL_FRAMEBUFFER, 0)` | GL_FRAMEBUFFER: GL_FRAMEBUFFER, 0: 0 | `构造` | 未提供说明 |
| `print(MES::_err, "<PostProcess::RenderTarget> 帧缓冲区不完整: 0x" + std::to_string(status))` | _err: MES::, "<PostProcess::RenderTarget> 帧缓冲区不完整: 0x" + std::to_string(status): "<PostProcess::RenderTarget> 帧缓冲区不完整: 0x" + std::to_string(status) | `构造` | 未提供说明 |
| `print(MES::_inf, "<PostProcess::RenderTarget> 创建渲染目标: " + std::to_string(width) + "x" + std::to_string(height))` | _inf: MES::, "<PostProcess::RenderTarget> 创建渲染目标: " + std::to_string(width) + "x" + std::to_string(height): "<PostProcess::RenderTarget> 创建渲染目标: " + std::to_string(width) + "x" + std::to_string(height) | `构造` | 未提供说明 |
| `void destroy() { if (depth_rbo_id_ != 0) { glDeleteRenderbuffers(1, &depth_rbo_id_); depth_rbo_id_ = 0; } if (fbo_id_ != 0) { glDeleteFramebuffers(1, &fbo_id_); fbo_id_ = 0; } color_texture_.reset(); }` | ) { if (depth_rbo_id_ !: ) { if (depth_rbo_id_ ! = 0) { glDeleteRenderbuffers(1, &depth_rbo_id_); depth_rbo_id_ = 0; } if (fbo_id_ !: &depth_rbo_id_); depth_rbo_id_ = 0; } if (fbo_id_ ! = 0) { glDeleteFramebuffers(1, fbo_id_: &fbo_id_); = 0; } color_texture_.reset( | `void` | 销毁资源 |
| `glDeleteRenderbuffers(1, &depth_rbo_id_)` | 1: 1, depth_rbo_id_: & | `构造` | 未提供说明 |
| `glDeleteFramebuffers(1, &fbo_id_)` | 1: 1, fbo_id_: & | `构造` | 未提供说明 |
| `color_texture_.reset()` | 无 | `color_texture_.` | 未提供说明 |
| `~render_target() { destroy(); }` | 无 | `析构` | 未提供说明 |
| `void bind() const { glBindFramebuffer(GL_FRAMEBUFFER, fbo_id_); glViewport(0, 0, width_, height_); }` | GL_FRAMEBUFFER: ) const { glBindFramebuffer(, fbo_id_); glViewport(0: fbo_id_); glViewport(0, 0: 0, width_: width_, height_: height_ | `void` | 绑定为渲染目标 |
| `glViewport(0, 0, width_, height_)` | 0: 0, 0: 0, width_: width_, height_: height_ | `构造` | 未提供说明 |
| `static void unbind() { glBindFramebuffer(GL_FRAMEBUFFER, 0); }` | GL_FRAMEBUFFER: ) { glBindFramebuffer(, 0: 0 | `void` | 解绑（恢复默认帧缓冲区） |
| `void bind_texture(uint32_t unit = 0) const { color_texture_->bind(unit); }` | unit: uint32_t = 0) const { color_texture_->bind(unit | `void` | 绑定颜色纹理到指定纹理单元 |
| `color_texture_->bind(unit)` | unit: unit | `color_texture_->` | 未提供说明 |
| `GLuint get_color_texture_id() const { return color_texture_ ? color_texture_->get_gl_texture() : 0; }` | ) const { return color_texture_ ? color_texture_->get_gl_texture(: ) const { return color_texture_ ? color_texture_->get_gl_texture( | `GLuint` | 获取颜色纹理的OpenGL ID |
| `uint32_t get_width() const { return width_; }` | 无 | `uint32_t` | 获取尺寸 |
| `uint32_t get_height() const { return height_; }` | 无 | `uint32_t` | 未提供说明 |
| `bool resize(uint32_t width, uint32_t height) { destroy(); return create(width, height, format_, depth_rbo_id_ != 0); }` | width: uint32_t, width: uint32_t height) { destroy(); return create(, height: height, format_: format_, depth_rbo_id_ !: depth_rbo_id_ ! = 0 | `bool` | 调整大小（重新创建） |
| `return create(width, height, format_, depth_rbo_id_ != 0)` | width: width, height: height, format_: format_, depth_rbo_id_ !: depth_rbo_id_ ! = 0 | `return` | 未提供说明 |
| `private: void create_depth_attachment() { glGenRenderbuffers(1, &depth_rbo_id_); glBindRenderbuffer(GL_RENDERBUFFER, depth_rbo_id_); glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, width_, height_); glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth_rbo_id_); glBindRenderbuffer(GL_RENDERBUFFER, 0); }` | ) { glGenRenderbuffers(1: ) { glGenRenderbuffers(1, GL_RENDERBUFFER: &depth_rbo_id_); glBindRenderbuffer(, GL_RENDERBUFFER: depth_rbo_id_); glRenderbufferStorage(, GL_DEPTH24_STENCIL8: GL_DEPTH24_STENCIL8, width_: width_, GL_FRAMEBUFFER: height_); glFramebufferRenderbuffer(, GL_DEPTH_STENCIL_ATTACHMENT: GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER: GL_RENDERBUFFER, GL_RENDERBUFFER: depth_rbo_id_); glBindRenderbuffer(, 0: 0 | `private: void` | 未提供说明 |
| `glGenRenderbuffers(1, &depth_rbo_id_)` | 1: 1, depth_rbo_id_: & | `构造` | 未提供说明 |
| `glBindRenderbuffer(GL_RENDERBUFFER, depth_rbo_id_)` | GL_RENDERBUFFER: GL_RENDERBUFFER, depth_rbo_id_: depth_rbo_id_ | `构造` | 未提供说明 |
| `glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, width_, height_)` | GL_RENDERBUFFER: GL_RENDERBUFFER, GL_DEPTH24_STENCIL8: GL_DEPTH24_STENCIL8, width_: width_, height_: height_ | `构造` | 未提供说明 |
| `glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth_rbo_id_)` | GL_FRAMEBUFFER: GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT: GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER: GL_RENDERBUFFER, depth_rbo_id_: depth_rbo_id_ | `构造` | 未提供说明 |
| `glBindRenderbuffer(GL_RENDERBUFFER, 0)` | GL_RENDERBUFFER: GL_RENDERBUFFER, 0: 0 | `构造` | 未提供说明 |

### `render_target_pool`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void resize_all(uint32_t width, uint32_t height)` | width: uint32_t, height: uint32_t | `void` | 调整所有目标大小 |
| `public: render_target::ptr acquire(uint32_t width, uint32_t height) { for (auto& target : pool_) { if (target->get_width() == width && target->get_height() == height) { return target; } } auto target = std::make_shared<render_target>(); if (target->create(width, height)) { pool_.push_back(target); return target; } return nullptr; }` | width: uint32_t, target: uint32_t height) { for (auto& target : pool_) { if (target->get_width() == width && target->get_height() == height) { return target; } } auto = std::make_shared<render_target>(); if (target->create(width, height)) { pool_.push_back(target | `public: render_target::ptr` | 获取或创建渲染目标 |
| `pool_.push_back(target)` | target: target | `pool_.` | 未提供说明 |
| `void resize_all(uint32_t width, uint32_t height) { for (auto& target : pool_) { target->resize(width, height); } }` | width: uint32_t, height: uint32_t height) { for (auto& target : pool_) { target->resize(width, | `void` | 调整所有目标大小 |
| `target->resize(width, height)` | width: width, height: height | `target->` | 未提供说明 |
| `void release_all() { pool_.clear(); }` | ) { pool_.clear(: ) { pool_.clear( | `void` | 释放所有目标 |
| `pool_.clear()` | 无 | `pool_.` | 未提供说明 |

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

