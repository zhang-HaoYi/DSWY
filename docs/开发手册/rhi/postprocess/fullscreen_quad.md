# fullscreen_quad

> 模块文件：`include/rhi/postprocess/fullscreen_quad.h`（声明） / 无独立 `.cpp`
> 职责：定义 fullscreen_quad 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/postprocess/fullscreen_quad.h` 的职责是：定义 fullscreen_quad 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `fullscreen_quad` | 提供VAO/VBO设置以及各种默认着色器 | 具体后端或调用方按接口使用 |

设计要点：

- `fullscreen_quad`：提供VAO/VBO设置以及各种默认着色器

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/postprocess/fullscreen_quad.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../opengl/gl_shader.h` | 由源码声明引入 |
| `#include` | `../opengl/gl_utils.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `../opengl/glew_init.h` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `array` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class fullscreen_quad`

提供VAO/VBO设置以及各种默认着色器

无公开字段。

## 4. API 参考

### `fullscreen_quad`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bool initialize()` | 无 | `bool` | 初始化VAO和VBO |
| `void destroy()` | 无 | `void` | 销毁资源 |
| `opengl::gl_shader* get_shader() const` | 无 | `opengl::gl_shader*` | 获取缓存的着色器 |
| `bool is_initialized() const` | 无 | `bool` | 是否已初始化 |
| `public: fullscreen_quad() = default` | 无 | `public:` | 未提供说明 |
| `bool initialize() { if (initialized_) return true; float vertices[] = { -1.0f, -1.0f, 0.0f, 0.0f, 3.0f, -1.0f, 2.0f, 0.0f, -1.0f, 3.0f, 0.0f, 2.0f, }; glGenVertexArrays(1, &vao_id_); glGenBuffers(1, &vbo_id_); glBindVertexArray(vao_id_); glBindBuffer(GL_ARRAY_BUFFER, vbo_id_); glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW); glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), reinterpret_cast<void*>(0)); glEnableVertexAttribArray(1); glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), reinterpret_cast<void*>(2 * sizeof(float))); glBindVertexArray(0); glBindBuffer(GL_ARRAY_BUFFER, 0); initialized_ = true; print(MES::_inf, "<PostProcess::FullscreenQuad> 初始化完成"); return true; }` | vertices: ) { if (initialized_) return true; float vertices[] = { -1.0f, -1.0f, 0.0f, 0.0f, 3.0f, -1.0f, 2.0f, 0.0f, -1.0f, 3.0f, 0.0f, 2.0f, }; glGenVertexArrays(1, &vao_id_); glGenBuffers(1: &vao_id_); glGenBuffers(1, GL_ARRAY_BUFFER: &vbo_id_); glBindVertexArray(vao_id_); glBindBuffer(, GL_ARRAY_BUFFER: vbo_id_); glBufferData(, sizeof(vertices): sizeof(vertices), vertices: vertices, GL_STATIC_DRAW); glEnableVertexAttribArray(0); glVertexAttribPointer(0: GL_STATIC_DRAW); glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2: 2, GL_FLOAT: GL_FLOAT, GL_FALSE: GL_FALSE, 4 * sizeof(float): 4 * sizeof(float), reinterpret_cast<void*>(0)); glEnableVertexAttribArray(1); glVertexAttribPointer(1: reinterpret_cast<void*>(0)); glEnableVertexAttribArray(1); glVertexAttribPointer(1, 2: 2, GL_FLOAT: GL_FLOAT, GL_FALSE: GL_FALSE, 4 * sizeof(float): 4 * sizeof(float), GL_ARRAY_BUFFER: reinterpret_cast<void*>(2 * sizeof(float))); glBindVertexArray(0); glBindBuffer(, initialized_: 0); = true; print(MES::_inf, "<PostProcess::FullscreenQuad> 初始化完成": "<PostProcess::FullscreenQuad> 初始化完成" | `bool` | 初始化VAO和VBO |
| `glGenVertexArrays(1, &vao_id_)` | 1: 1, vao_id_: & | `构造` | 未提供说明 |
| `glGenBuffers(1, &vbo_id_)` | 1: 1, vbo_id_: & | `构造` | 未提供说明 |
| `glBindVertexArray(vao_id_)` | vao_id_: vao_id_ | `构造` | 未提供说明 |
| `glBindBuffer(GL_ARRAY_BUFFER, vbo_id_)` | GL_ARRAY_BUFFER: GL_ARRAY_BUFFER, vbo_id_: vbo_id_ | `构造` | 未提供说明 |
| `glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW)` | GL_ARRAY_BUFFER: GL_ARRAY_BUFFER, sizeof(vertices): sizeof(vertices), vertices: vertices, GL_STATIC_DRAW: GL_STATIC_DRAW | `构造` | 未提供说明 |
| `glEnableVertexAttribArray(0)` | 0: 0 | `构造` | 位置属性 (location = 0) |
| `glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), reinterpret_cast<void*>(0))` | 0: 0, 2: 2, GL_FLOAT: GL_FLOAT, GL_FALSE: GL_FALSE, 4 * sizeof(float): 4 * sizeof(float), reinterpret_cast<void*>(0): reinterpret_cast<void*>(0) | `构造` | 未提供说明 |
| `glEnableVertexAttribArray(1)` | 1: 1 | `构造` | 纹理坐标属性 (location = 1) |
| `glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), reinterpret_cast<void*>(2 * sizeof(float)))` | 1: 1, 2: 2, GL_FLOAT: GL_FLOAT, GL_FALSE: GL_FALSE, 4 * sizeof(float): 4 * sizeof(float), reinterpret_cast<void*>(2 * sizeof(float)): reinterpret_cast<void*>(2 * sizeof(float)) | `构造` | 未提供说明 |
| `glBindVertexArray(0)` | 0: 0 | `构造` | 未提供说明 |
| `glBindBuffer(GL_ARRAY_BUFFER, 0)` | GL_ARRAY_BUFFER: GL_ARRAY_BUFFER, 0: 0 | `构造` | 未提供说明 |
| `print(MES::_inf, "<PostProcess::FullscreenQuad> 初始化完成")` | _inf: MES::, "<PostProcess::FullscreenQuad> 初始化完成": "<PostProcess::FullscreenQuad> 初始化完成" | `构造` | 未提供说明 |
| `void destroy() { if (vbo_id_ != 0) { glDeleteBuffers(1, &vbo_id_); vbo_id_ = 0; } if (vao_id_ != 0) { glDeleteVertexArrays(1, &vao_id_); vao_id_ = 0; } shader_.reset(); initialized_ = false; }` | ) { if (vbo_id_ !: ) { if (vbo_id_ ! = 0) { glDeleteBuffers(1, &vbo_id_); vbo_id_ = 0; } if (vao_id_ !: &vbo_id_); vbo_id_ = 0; } if (vao_id_ ! = 0) { glDeleteVertexArrays(1, vao_id_: &vao_id_); = 0; } shader_.reset( | `void` | 销毁资源 |
| `glDeleteBuffers(1, &vbo_id_)` | 1: 1, vbo_id_: & | `构造` | 未提供说明 |
| `glDeleteVertexArrays(1, &vao_id_)` | 1: 1, vao_id_: & | `构造` | 未提供说明 |
| `shader_.reset()` | 无 | `shader_.` | 未提供说明 |
| `~fullscreen_quad() { destroy(); }` | 无 | `析构` | 未提供说明 |
| `void render() const { if (!initialized_) return; glBindVertexArray(vao_id_); glDrawArrays(GL_TRIANGLES, 0, 3); glBindVertexArray(0); }` | GL_TRIANGLES: ) const { if (!initialized_) return; glBindVertexArray(vao_id_); glDrawArrays(, 0: 0, 3); glBindVertexArray(0: 3); glBindVertexArray(0 | `void` | 直接渲染全屏四边形（使用当前绑定的着色器） |
| `glDrawArrays(GL_TRIANGLES, 0, 3)` | GL_TRIANGLES: GL_TRIANGLES, 0: 0, 3: 3 | `构造` | 未提供说明 |
| `void render_with_shader(GLuint program_id) const { if (!initialized_ \|\| program_id == 0) return; glUseProgram(program_id); render(); glUseProgram(0); }` | GLuint program_id) const { if (!initialized_ \|\| program_id =: GLuint program_id) const { if (!initialized_ \|\| program_id = = 0) return; glUseProgram(program_id); render(); glUseProgram(0 | `void` | 使用指定的着色器程序渲染 |
| `glUseProgram(program_id)` | program_id: program_id | `构造` | 未提供说明 |
| `render()` | 无 | `构造` | 未提供说明 |
| `glUseProgram(0)` | 0: 0 | `构造` | 未提供说明 |
| `void render_with_texture(GLuint program_id, GLuint texture_id, uint32_t texture_unit = 0, const std::string& uniform_name = "u_screen_texture") const { if (!initialized_ \|\| program_id == 0 \|\| texture_id == 0) return; glUseProgram(program_id); glActiveTexture(GL_TEXTURE0 + texture_unit); glBindTexture(GL_TEXTURE_2D, texture_id); GLint loc = glGetUniformLocation(program_id, uniform_name.c_str()); if (loc >= 0) { glUniform1i(loc, static_cast<GLint>(texture_unit)); } render(); glActiveTexture(GL_TEXTURE0 + texture_unit); glBindTexture(GL_TEXTURE_2D, 0); glUseProgram(0); }` | program_id: GLuint, texture_id: GLuint, texture_unit: uint32_t = 0, const std::string& uniform_name = "u_screen_texture") const { if (!initialized_ \|\| program_id == 0 \|\| texture_id =: const std::string& uniform_name = "u_screen_texture") const { if (!initialized_ \|\| program_id == 0 \|\| texture_id = = 0) return; glUseProgram(program_id); glActiveTexture(GL_TEXTURE0 + texture_unit); glBindTexture(GL_TEXTURE_2D, loc: texture_id); GLint = glGetUniformLocation(program_id, uniform_name.c_str()); if (loc >: uniform_name.c_str()); if (loc > = 0) { glUniform1i(loc, static_cast<GLint>(texture_unit)); } render(); glActiveTexture(GL_TEXTURE0 + texture_unit); glBindTexture(GL_TEXTURE_2D, 0); glUseProgram(0 | `void` | 渲染，并在渲染前绑定纹理 |
| `glActiveTexture(GL_TEXTURE0 + texture_unit)` | texture_unit: GL_TEXTURE0 + | `构造` | 绑定纹理 |
| `glBindTexture(GL_TEXTURE_2D, texture_id)` | GL_TEXTURE_2D: GL_TEXTURE_2D, texture_id: texture_id | `构造` | 未提供说明 |
| `GLint loc = glGetUniformLocation(program_id, uniform_name.c_str())` | program_id: program_id, uniform_name.c_str(): uniform_name.c_str() | `GLint loc =` | 未提供说明 |
| `glUniform1i(loc, static_cast<GLint>(texture_unit))` | loc: loc, static_cast<GLint>(texture_unit): static_cast<GLint>(texture_unit) | `构造` | 未提供说明 |
| `glBindTexture(GL_TEXTURE_2D, 0)` | GL_TEXTURE_2D: GL_TEXTURE_2D, 0: 0 | `构造` | 未提供说明 |
| `bool compile_shader(const std::string& vertex_src, const std::string& fragment_src) { try { std::string combined = vertex_src + "\n#pragma fragment\n" + fragment_src; shader_ = std::make_unique<opengl::gl_shader>(combined, "main"); return shader_->is_linked(); } catch (const std::exception& e) { print(MES::_err, "<PostProcess::FullscreenQuad> 着色器编译失败: " + std::string(e.what())); return false; } }` | vertex_src: const std::string&, shader_: const std::string& fragment_src) { try { std::string combined = vertex_src + "\n#pragma fragment\n" + fragment_src; = std::make_unique<opengl::gl_shader>(combined, "main"); return shader_->is_linked(); } catch (const std::exception& e) { print(MES::_err, "<PostProcess::FullscreenQuad> 着色器编译失败: " + std::string(e.what()): "main"); return shader_->is_linked(); } catch (const std::exception& e) { print(MES::_err, "<PostProcess::FullscreenQuad> 着色器编译失败: " + std::string(e.what()) | `bool` | 编译并缓存着色器 |
| `return shader_->is_linked()` | 无 | `return shader_->` | 未提供说明 |
| `print(MES::_err, "<PostProcess::FullscreenQuad> 着色器编译失败: " + std::string(e.what()))` | _err: MES::, "<PostProcess::FullscreenQuad> 着色器编译失败: " + std::string(e.what()): "<PostProcess::FullscreenQuad> 着色器编译失败: " + std::string(e.what()) | `构造` | 未提供说明 |
| `opengl::gl_shader* get_shader() const { return shader_.get(); }` | ) const { return shader_.get(: ) const { return shader_.get( | `opengl::gl_shader*` | 获取缓存的着色器 |
| `return shader_.get()` | 无 | `return shader_.` | 未提供说明 |
| `GLuint get_shader_program() const { return shader_ ? shader_->get_gl_program() : 0; }` | ) const { return shader_ ? shader_->get_gl_program(: ) const { return shader_ ? shader_->get_gl_program( | `GLuint` | 获取缓存的着色器程序ID |
| `GLuint get_vao() const { return vao_id_; }` | 无 | `GLuint` | 获取VAO |
| `static const char* default_vertex_shader() { return R"GLSL( #version 460 core layout(location = 0) in vec2 a_position; layout(location = 1) in vec2 a_tex_coord; out vec2 v_tex_coord; void main() { v_tex_coord = a_tex_coord; gl_Position = vec4(a_position, 0.0, 1.0); } )GLSL"; }` | gl_Position: ) { return R"GLSL( #version 460 core layout(location = 0) in vec2 a_position; layout(location = 1) in vec2 a_tex_coord; out vec2 v_tex_coord; void main() { v_tex_coord = a_tex_coord; = vec4(a_position, 0.0, 1.0); } | `const char*` | 获取默认顶点着色器源码 |
| `void main() { v_tex_coord = a_tex_coord; gl_Position = vec4(a_position, 0.0, 1.0); }` | gl_Position: ) { v_tex_coord = a_tex_coord; = vec4(a_position, 0.0: 0.0, 1.0: 1.0 | `void` | 未提供说明 |
| `gl_Position = vec4(a_position, 0.0, 1.0)` | a_position: a_position, 0.0: 0.0, 1.0: 1.0 | `gl_Position =` | 未提供说明 |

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

