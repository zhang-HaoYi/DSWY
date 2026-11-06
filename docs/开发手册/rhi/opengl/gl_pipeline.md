# gl_pipeline

> 模块文件：`include/rhi/opengl/gl_pipeline.h`（声明） / 无独立 `.cpp`
> 职责：定义 gl_pipeline_layout、gl_graphics_pipeline、gl_compute_pipeline 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/opengl/gl_pipeline.h` 的职责是：定义 gl_pipeline_layout、gl_graphics_pipeline、gl_compute_pipeline 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `gl_pipeline_layout` | OpenGL管线布局实现 | 具体后端或调用方按接口使用 |
| `gl_graphics_pipeline` | OpenGL图形管线实现 | 具体后端或调用方按接口使用 |
| `gl_compute_pipeline` | OpenGL计算管线实现 | 具体后端或调用方按接口使用 |

设计要点：

- `gl_pipeline_layout`：OpenGL管线布局实现
- `gl_graphics_pipeline`：OpenGL图形管线实现
- `gl_compute_pipeline`：OpenGL计算管线实现

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/opengl/gl_pipeline.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../resources.h` | 由源码声明引入 |
| `#include` | `../descriptor_set.h` | 由源码声明引入 |
| `#include` | `../types.h` | 由源码声明引入 |
| `#include` | `gl_shader.h` | 由源码声明引入 |
| `#include` | `gl_resources.h` | 由源码声明引入 |
| `#include` | `gl_descriptor_set.h` | 由源码声明引入 |
| `#include` | `gl_utils.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `glew_init.h` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class gl_pipeline_layout`

OpenGL管线布局实现

无公开字段。

### `class gl_graphics_pipeline`

OpenGL图形管线实现

无公开字段。

### `class gl_compute_pipeline`

OpenGL计算管线实现

无公开字段。

## 4. API 参考

### `gl_pipeline_layout`

继承关系：`public pipeline_layout`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~gl_pipeline_layout() override` | 无 | `析构` | 未提供说明 |
| `gl_descriptor_set* get_gl_descriptor_set(uint32_t set_index = 0) const` | set_index: uint32_t = 0 | `gl_descriptor_set*` | 未提供说明 |
| `public: gl_pipeline_layout() { print(MES::_log, "<OpenGL_Pipeline_Layout> 创建管线布局"); }` | _log: ) { print(MES::, "<OpenGL_Pipeline_Layout> 创建管线布局": "<OpenGL_Pipeline_Layout> 创建管线布局" | `public:` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Pipeline_Layout> 创建管线布局")` | _log: MES::, "<OpenGL_Pipeline_Layout> 创建管线布局": "<OpenGL_Pipeline_Layout> 创建管线布局" | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Pipeline_Layout> 销毁管线布局")` | _log: MES::, "<OpenGL_Pipeline_Layout> 销毁管线布局": "<OpenGL_Pipeline_Layout> 销毁管线布局" | `构造` | 未提供说明 |
| `void bind_descriptor_set(descriptor_set* set, uint32_t set_index = 0) override { if (set_index >= m_descriptor_sets.size()) { m_descriptor_sets.resize(set_index + 1, nullptr); } m_descriptor_sets[set_index] = set; print(MES::_log, "<OpenGL_Pipeline_Layout> 绑定描述符集: index=" + std::to_string(set_index)); }` | set: descriptor_set*, index: uint32_t set_index = 0) override { if (set_index >= m_descriptor_sets.size()) { m_descriptor_sets.resize(set_index + 1, nullptr); } m_descriptor_sets[set_index] = set; print(MES::_log, "<OpenGL_Pipeline_Layout> 绑定描述符集: = " + std::to_string(set_index) | `void` | 未提供说明 |
| `m_descriptor_sets.resize(set_index + 1, nullptr)` | set_index + 1: set_index + 1, nullptr: nullptr | `m_descriptor_sets.` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Pipeline_Layout> 绑定描述符集: index=" + std::to_string(set_index))` | _log: MES::, index: "<OpenGL_Pipeline_Layout> 绑定描述符集: = " + std::to_string(set_index) | `构造` | 未提供说明 |
| `descriptor_set* get_descriptor_set(uint32_t set_index = 0) const override { if (set_index < m_descriptor_sets.size()) { return m_descriptor_sets[set_index]; } return nullptr; }` | set_index: uint32_t = 0) const override { if (set_index < m_descriptor_sets.size() | `descriptor_set*` | 未提供说明 |

### `gl_graphics_pipeline`

继承关系：`public graphics_pipeline`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~gl_graphics_pipeline() override` | 无 | `析构` | 未提供说明 |
| `public: gl_graphics_pipeline([[maybe_unused]] pipeline_layout* layout, [[maybe_unused]] render_pass* render_pass, const graphics_pipeline_create_info& create_info, gl_shader* vertex_shader = nullptr, gl_shader* fragment_shader = nullptr) : m_create_info(create_info), m_vao_id(0), m_use_internal_vao(false), m_vertex_shader(vertex_shader), m_fragment_shader(fragment_shader) { print(MES::_inf, "<OpenGL_Graphics_Pipeline> 创建图形管线: " + create_info.name); if (m_vertex_shader) { print(MES::_log, "<OpenGL_Graphics_Pipeline> 关联顶点着色器"); } if (m_fragment_shader) { print(MES::_log, "<OpenGL_Graphics_Pipeline> 关联片段着色器"); } print(MES::_log, "<OpenGL_Graphics_Pipeline> 图形管线创建成功（不创建内部VAO）"); }` | layout: [[maybe_unused]] pipeline_layout*, render_pass: [[maybe_unused]] render_pass*, create_info: const graphics_pipeline_create_info&, vertex_shader: gl_shader* = nullptr, fragment_shader: gl_shader* = nullptr) : m_create_info(create_info), m_vao_id(0), m_use_internal_vao(false), m_vertex_shader(vertex_shader), m_fragment_shader(fragment_shader) { print(MES::_inf, _log: "<OpenGL_Graphics_Pipeline> 创建图形管线: " + create_info.name); if (m_vertex_shader) { print(MES::, _log: "<OpenGL_Graphics_Pipeline> 关联顶点着色器"); } if (m_fragment_shader) { print(MES::, _log: "<OpenGL_Graphics_Pipeline> 关联片段着色器"); } print(MES::, "<OpenGL_Graphics_Pipeline> 图形管线创建成功（不创建内部VAO）": "<OpenGL_Graphics_Pipeline> 图形管线创建成功（不创建内部VAO）" | `public:` | 未提供说明 |
| `print(MES::_inf, "<OpenGL_Graphics_Pipeline> 创建图形管线: " + create_info.name)` | _inf: MES::, name: "<OpenGL_Graphics_Pipeline> 创建图形管线: " + create_info. | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Graphics_Pipeline> 关联顶点着色器")` | _log: MES::, "<OpenGL_Graphics_Pipeline> 关联顶点着色器": "<OpenGL_Graphics_Pipeline> 关联顶点着色器" | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Graphics_Pipeline> 关联片段着色器")` | _log: MES::, "<OpenGL_Graphics_Pipeline> 关联片段着色器": "<OpenGL_Graphics_Pipeline> 关联片段着色器" | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Graphics_Pipeline> 图形管线创建成功（不创建内部VAO）")` | _log: MES::, "<OpenGL_Graphics_Pipeline> 图形管线创建成功（不创建内部VAO）": "<OpenGL_Graphics_Pipeline> 图形管线创建成功（不创建内部VAO）" | `构造` | 未提供说明 |
| `glDeleteVertexArrays(1, &m_vao_id)` | 1: 1, m_vao_id: & | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Graphics_Pipeline> 销毁图形管线: VAO ID=" + std::to_string(m_vao_id))` | _log: MES::, ID: "<OpenGL_Graphics_Pipeline> 销毁图形管线: VAO = " + std::to_string(m_vao_id) | `构造` | 未提供说明 |
| `void create_internal_vao() { if (m_vao_id == 0) { glGenVertexArrays(1, &m_vao_id); if (m_vao_id == 0) { throw rhi_error("创建OpenGL VAO失败"); } m_use_internal_vao = true; print(MES::_log, "<OpenGL_Graphics_Pipeline> 创建内部VAO: ID=" + std::to_string(m_vao_id)); } }` | ) { if (m_vao_id =: ) { if (m_vao_id = = 0) { glGenVertexArrays(1, m_use_internal_vao: &m_vao_id); if (m_vao_id == 0) { throw rhi_error("创建OpenGL VAO失败"); } = true; print(MES::_log, ID: "<OpenGL_Graphics_Pipeline> 创建内部VAO: = " + std::to_string(m_vao_id) | `void` | 创建内部VAO（可选） |
| `glGenVertexArrays(1, &m_vao_id)` | 1: 1, m_vao_id: & | `构造` | 未提供说明 |
| `throw rhi_error("创建OpenGL VAO失败")` | "创建OpenGL VAO失败": "创建OpenGL VAO失败" | `throw` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Graphics_Pipeline> 创建内部VAO: ID=" + std::to_string(m_vao_id))` | _log: MES::, ID: "<OpenGL_Graphics_Pipeline> 创建内部VAO: = " + std::to_string(m_vao_id) | `构造` | 未提供说明 |
| `void bind_state() const { apply_pipeline_state(); }` | ) const { apply_pipeline_state(: ) const { apply_pipeline_state( | `void` | 绑定管线状态（不绑定VAO） |
| `apply_pipeline_state()` | 无 | `构造` | 未提供说明 |
| `void bind() const { if (m_vao_id != 0 && m_use_internal_vao) { glBindVertexArray(m_vao_id); } apply_pipeline_state(); }` | ) const { if (m_vao_id !: ) const { if (m_vao_id ! = 0 && m_use_internal_vao) { glBindVertexArray(m_vao_id); } apply_pipeline_state( | `void` | 绑定管线（包含VAO，如果存在） |
| `glBindVertexArray(m_vao_id)` | m_vao_id: m_vao_id | `构造` | 未提供说明 |
| `static void unbind() { glBindVertexArray(0); }` | ) { glBindVertexArray(0: ) { glBindVertexArray(0 | `void` | 解绑管线 |
| `glBindVertexArray(0)` | 0: 0 | `构造` | 未提供说明 |
| `const graphics_pipeline_create_info& get_create_info() const { return m_create_info; }` | 无 | `const graphics_pipeline_create_info&` | 获取创建信息 |
| `GLuint get_vao() const { return m_vao_id; }` | 无 | `GLuint` | 获取VAO ID |
| `gl_shader* get_vertex_shader() const { return m_vertex_shader; }` | 无 | `gl_shader*` | 获取着色器 |
| `gl_shader* get_fragment_shader() const { return m_fragment_shader; }` | 无 | `gl_shader*` | 未提供说明 |
| `void add_vertex_attribute(uint32_t location, int size, size_t stride, size_t offset, GLenum type = GL_FLOAT) { if (m_vao_id == 0) { create_internal_vao(); } glBindVertexArray(m_vao_id); glEnableVertexAttribArray(location); if (type == GL_FLOAT) { glVertexAttribPointer(location, size, type, GL_FALSE, static_cast<GLsizei>(stride), reinterpret_cast<void*>(offset)); } else { glVertexAttribIPointer(location, size, type, static_cast<GLsizei>(stride), reinterpret_cast<void*>(offset)); } glBindVertexArray(0); print(MES::_log, "<OpenGL_Graphics_Pipeline> 添加顶点属性: location=" + std::to_string(location) + ", size=" + std::to_string(size)); }` | location: uint32_t, size: int, stride: size_t, offset: size_t, GLenum type = GL_FLOAT) { if (m_vao_id == 0) { create_internal_vao(); } glBindVertexArray(m_vao_id); glEnableVertexAttribArray(location); if (type =: GLenum type = GL_FLOAT) { if (m_vao_id == 0) { create_internal_vao(); } glBindVertexArray(m_vao_id); glEnableVertexAttribArray(location); if (type = = GL_FLOAT) { glVertexAttribPointer(location, size: size, type: type, GL_FALSE: GL_FALSE, static_cast<GLsizei>(stride): static_cast<GLsizei>(stride), location: reinterpret_cast<void*>(offset)); } else { glVertexAttribIPointer(, size: size, type: type, static_cast<GLsizei>(stride): static_cast<GLsizei>(stride), _log: reinterpret_cast<void*>(offset)); } glBindVertexArray(0); print(MES::, location: "<OpenGL_Graphics_Pipeline> 添加顶点属性: = " + std::to_string(location) + ", size: size = " + std::to_string(size) | `void` | 手动添加顶点属性（需要先创建内部VAO） |
| `create_internal_vao()` | 无 | `构造` | 未提供说明 |
| `glEnableVertexAttribArray(location)` | location: location | `构造` | 未提供说明 |
| `glVertexAttribPointer(location, size, type, GL_FALSE, static_cast<GLsizei>(stride), reinterpret_cast<void*>(offset))` | location: location, size: size, type: type, GL_FALSE: GL_FALSE, static_cast<GLsizei>(stride): static_cast<GLsizei>(stride), reinterpret_cast<void*>(offset): reinterpret_cast<void*>(offset) | `构造` | 未提供说明 |
| `glVertexAttribIPointer(location, size, type, static_cast<GLsizei>(stride), reinterpret_cast<void*>(offset))` | location: location, size: size, type: type, static_cast<GLsizei>(stride): static_cast<GLsizei>(stride), reinterpret_cast<void*>(offset): reinterpret_cast<void*>(offset) | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Graphics_Pipeline> 添加顶点属性: location=" + std::to_string(location) + ", size=" + std::to_string(size))` | _log: MES::, location: "<OpenGL_Graphics_Pipeline> 添加顶点属性: = " + std::to_string(location) + ", size: size = " + std::to_string(size) | `构造` | 未提供说明 |
| `private: void configure_vertex_attributes() { const auto& vertex_input = m_create_info.vertex_input; for ([[maybe_unused]] const auto& binding : vertex_input.bindings) { } for (const auto& attr : vertex_input.attributes) { glEnableVertexAttribArray(attr.location); GLenum type = gl_utils::to_gl_vertex_type(attr.format); GLint size = gl_utils::get_vertex_component_count(attr.format); uint32_t stride = 0; for (const auto& binding : vertex_input.bindings) { if (binding.binding == attr.binding) { stride = binding.stride; break; } } if (attr.format == vertex_format::unorm8x4) { glVertexAttribPointer(attr.location, size, type, GL_TRUE, stride, reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset))); } else if (type == GL_FLOAT) { glVertexAttribPointer(attr.location, size, type, GL_FALSE, stride, reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset))); } else { glVertexAttribIPointer(attr.location, size, type, stride, reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset))); } } }` | ) { const auto& vertex_input = m_create_info.vertex_input; for ([[maybe_unused]] const auto& binding : vertex_input.bindings) { } for (const auto& attr : vertex_input.attributes) { glEnableVertexAttribArray(attr.location); GLenum type = gl_utils::to_gl_vertex_type(attr.format); GLint size = gl_utils::get_vertex_component_count(attr.format); uint32_t stride = 0; for (const auto& binding : vertex_input.bindings) { if (binding.binding == attr.binding) { stride = binding.stride; break; } } if (attr.format =: ) { const auto& vertex_input = m_create_info.vertex_input; for ([[maybe_unused]] const auto& binding : vertex_input.bindings) { } for (const auto& attr : vertex_input.attributes) { glEnableVertexAttribArray(attr.location); GLenum type = gl_utils::to_gl_vertex_type(attr.format); GLint size = gl_utils::get_vertex_component_count(attr.format); uint32_t stride = 0; for (const auto& binding : vertex_input.bindings) { if (binding.binding == attr.binding) { stride = binding.stride; break; } } if (attr.format = = vertex_format::unorm8x4) { glVertexAttribPointer(attr.location, size: size, type: type, GL_TRUE: GL_TRUE, stride: stride, reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset))); } else if (type =: reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset))); } else if (type = = GL_FLOAT) { glVertexAttribPointer(attr.location, size: size, type: type, GL_FALSE: GL_FALSE, stride: stride, location: reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset))); } else { glVertexAttribIPointer(attr., size: size, type: type, stride: stride, reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset)): reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset)) | `private: void` | 配置顶点属性 |
| `glEnableVertexAttribArray(attr.location)` | location: attr. | `构造` | 未提供说明 |
| `GLenum type = gl_utils::to_gl_vertex_type(attr.format)` | format: attr. | `GLenum type =` | 未提供说明 |
| `GLint size = gl_utils::get_vertex_component_count(attr.format)` | format: attr. | `GLint size =` | 未提供说明 |
| `glVertexAttribPointer(attr.location, size, type, GL_TRUE, stride, reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset)))` | location: attr., size: size, type: type, GL_TRUE: GL_TRUE, stride: stride, reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset)): reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset)) | `构造` | 未提供说明 |
| `glVertexAttribPointer(attr.location, size, type, GL_FALSE, stride, reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset)))` | location: attr., size: size, type: type, GL_FALSE: GL_FALSE, stride: stride, reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset)): reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset)) | `构造` | 未提供说明 |
| `glVertexAttribIPointer(attr.location, size, type, stride, reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset)))` | location: attr., size: size, type: type, stride: stride, reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset)): reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset)) | `构造` | 未提供说明 |
| `void apply_pipeline_state() const { apply_rasterization_state(); apply_depth_stencil_state(); apply_color_blend_state(); }` | ) const { apply_rasterization_state(); apply_depth_stencil_state(); apply_color_blend_state(: ) const { apply_rasterization_state(); apply_depth_stencil_state(); apply_color_blend_state( | `void` | 应用管线状态 |
| `apply_rasterization_state()` | 无 | `构造` | 应用光栅化状态 |
| `apply_depth_stencil_state()` | 无 | `构造` | 应用深度模板状态 |
| `apply_color_blend_state()` | 无 | `构造` | 应用混合状态 |
| `void apply_rasterization_state() const { const auto& raster = m_create_info.rasterization; if (raster.depth_clamp_enable) { glEnable(GL_DEPTH_CLAMP); } else { glDisable(GL_DEPTH_CLAMP); } if (raster.rasterizer_discard_enable) { glEnable(GL_RASTERIZER_DISCARD); } else { glDisable(GL_RASTERIZER_DISCARD); } glPolygonMode(GL_FRONT_AND_BACK, gl_utils::to_gl_polygon_mode(raster.polygon_mode_)); if (raster.cull_mode_ == cull_mode::none) { glDisable(GL_CULL_FACE); } else { glEnable(GL_CULL_FACE); glCullFace(gl_utils::to_gl_cull_mode(raster.cull_mode_)); } glFrontFace(raster.front_face_ == front_face::clockwise ? GL_CW : GL_CCW); if (raster.depth_bias_enable) { glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(raster.depth_bias_slope_factor, raster.depth_bias_constant_factor); } else { glDisable(GL_POLYGON_OFFSET_FILL); } glLineWidth(raster.line_width); }` | raster: ) const { const auto& = m_create_info.rasterization; if (raster.depth_clamp_enable) { glEnable(GL_DEPTH_CLAMP); } else { glDisable(GL_DEPTH_CLAMP); } if (raster.rasterizer_discard_enable) { glEnable(GL_RASTERIZER_DISCARD); } else { glDisable(GL_RASTERIZER_DISCARD); } glPolygonMode(GL_FRONT_AND_BACK, gl_utils::to_gl_polygon_mode(raster.polygon_mode_)); if (raster.cull_mode_ == cull_mode::none) { glDisable(GL_CULL_FACE); } else { glEnable(GL_CULL_FACE); glCullFace(gl_utils::to_gl_cull_mode(raster.cull_mode_)); } glFrontFace(raster.front_face_ =: gl_utils::to_gl_polygon_mode(raster.polygon_mode_)); if (raster.cull_mode_ == cull_mode::none) { glDisable(GL_CULL_FACE); } else { glEnable(GL_CULL_FACE); glCullFace(gl_utils::to_gl_cull_mode(raster.cull_mode_)); } glFrontFace(raster.front_face_ = = front_face::clockwise ? GL_CW : GL_CCW); if (raster.depth_bias_enable) { glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(raster.depth_bias_slope_factor, line_width: raster.depth_bias_constant_factor); } else { glDisable(GL_POLYGON_OFFSET_FILL); } glLineWidth(raster. | `void` | 应用光栅化状态 |
| `glEnable(GL_DEPTH_CLAMP)` | GL_DEPTH_CLAMP: GL_DEPTH_CLAMP | `构造` | 未提供说明 |
| `glDisable(GL_DEPTH_CLAMP)` | GL_DEPTH_CLAMP: GL_DEPTH_CLAMP | `构造` | 未提供说明 |
| `glEnable(GL_RASTERIZER_DISCARD)` | GL_RASTERIZER_DISCARD: GL_RASTERIZER_DISCARD | `构造` | 未提供说明 |
| `glDisable(GL_RASTERIZER_DISCARD)` | GL_RASTERIZER_DISCARD: GL_RASTERIZER_DISCARD | `构造` | 未提供说明 |
| `glPolygonMode(GL_FRONT_AND_BACK, gl_utils::to_gl_polygon_mode(raster.polygon_mode_))` | GL_FRONT_AND_BACK: GL_FRONT_AND_BACK, gl_utils::to_gl_polygon_mode(raster.polygon_mode_): gl_utils::to_gl_polygon_mode(raster.polygon_mode_) | `构造` | 多边形模式 |
| `glDisable(GL_CULL_FACE)` | GL_CULL_FACE: GL_CULL_FACE | `构造` | 未提供说明 |
| `glEnable(GL_CULL_FACE)` | GL_CULL_FACE: GL_CULL_FACE | `构造` | 未提供说明 |
| `glCullFace(gl_utils::to_gl_cull_mode(raster.cull_mode_))` | gl_utils::to_gl_cull_mode(raster.cull_mode_): gl_utils::to_gl_cull_mode(raster.cull_mode_) | `构造` | 未提供说明 |
| `glFrontFace(raster.front_face_ == front_face::clockwise ? GL_CW : GL_CCW)` | raster.front_face_ =: raster.front_face_ = = front_face::clockwise ? GL_CW : GL_CCW | `构造` | 未提供说明 |
| `glEnable(GL_POLYGON_OFFSET_FILL)` | GL_POLYGON_OFFSET_FILL: GL_POLYGON_OFFSET_FILL | `构造` | 未提供说明 |
| `glPolygonOffset(raster.depth_bias_slope_factor, raster.depth_bias_constant_factor)` | depth_bias_slope_factor: raster., depth_bias_constant_factor: raster. | `构造` | 未提供说明 |
| `glDisable(GL_POLYGON_OFFSET_FILL)` | GL_POLYGON_OFFSET_FILL: GL_POLYGON_OFFSET_FILL | `构造` | 未提供说明 |
| `glLineWidth(raster.line_width)` | line_width: raster. | `构造` | 线宽 |
| `void apply_depth_stencil_state() const { const auto& depth_stencil = m_create_info.depth_stencil; if (depth_stencil.depth_test_enable) { glEnable(GL_DEPTH_TEST); glDepthFunc(gl_utils::to_gl_compare_op(depth_stencil.depth_compare_op)); } else { glDisable(GL_DEPTH_TEST); } glDepthMask(depth_stencil.depth_write_enable ? GL_TRUE : GL_FALSE); if (depth_stencil.depth_bounds_test_enable) { glEnable(GL_DEPTH_BOUNDS_TEST_EXT); glDepthBoundsEXT(depth_stencil.min_depth_bounds, depth_stencil.max_depth_bounds); } else { glDisable(GL_DEPTH_BOUNDS_TEST_EXT); } if (depth_stencil.stencil_test_enable) { glEnable(GL_STENCIL_TEST); glStencilFuncSeparate(GL_FRONT, gl_utils::to_gl_compare_op(depth_stencil.front.compare_op_), depth_stencil.front.reference, depth_stencil.front.compare_mask); } if (depth_stencil.stencil_test_enable) { glStencilOpSeparate(GL_BACK, gl_utils::to_gl_stencil_op(depth_stencil.back.fail_op), gl_utils::to_gl_stencil_op(depth_stencil.back.pass_op), gl_utils::to_gl_stencil_op(depth_stencil.back.depth_fail_op)); glStencilFuncSeparate(GL_BACK, gl_utils::to_gl_compare_op(depth_stencil.back.compare_op_), depth_stencil.back.reference, depth_stencil.back.compare_mask); glStencilOpSeparate(GL_BACK, gl_utils::to_gl_stencil_op(depth_stencil.back.fail_op), gl_utils::to_gl_stencil_op(depth_stencil.back.depth_fail_op), gl_utils::to_gl_stencil_op(depth_stencil.back.pass_op)); glStencilMaskSeparate(GL_BACK, depth_stencil.back.write_mask); } else { glDisable(GL_STENCIL_TEST); } }` | depth_stencil: ) const { const auto& = m_create_info.depth_stencil; if (depth_stencil.depth_test_enable) { glEnable(GL_DEPTH_TEST); glDepthFunc(gl_utils::to_gl_compare_op(depth_stencil.depth_compare_op)); } else { glDisable(GL_DEPTH_TEST); } glDepthMask(depth_stencil.depth_write_enable ? GL_TRUE : GL_FALSE); if (depth_stencil.depth_bounds_test_enable) { glEnable(GL_DEPTH_BOUNDS_TEST_EXT); glDepthBoundsEXT(depth_stencil.min_depth_bounds, GL_FRONT: depth_stencil.max_depth_bounds); } else { glDisable(GL_DEPTH_BOUNDS_TEST_EXT); } if (depth_stencil.stencil_test_enable) { glEnable(GL_STENCIL_TEST); glStencilFuncSeparate(, gl_utils::to_gl_compare_op(depth_stencil.front.compare_op_): gl_utils::to_gl_compare_op(depth_stencil.front.compare_op_), reference: depth_stencil.front., GL_BACK: depth_stencil.front.compare_mask); } if (depth_stencil.stencil_test_enable) { glStencilOpSeparate(, gl_utils::to_gl_stencil_op(depth_stencil.back.fail_op): gl_utils::to_gl_stencil_op(depth_stencil.back.fail_op), gl_utils::to_gl_stencil_op(depth_stencil.back.pass_op): gl_utils::to_gl_stencil_op(depth_stencil.back.pass_op), GL_BACK: gl_utils::to_gl_stencil_op(depth_stencil.back.depth_fail_op)); glStencilFuncSeparate(, gl_utils::to_gl_compare_op(depth_stencil.back.compare_op_): gl_utils::to_gl_compare_op(depth_stencil.back.compare_op_), reference: depth_stencil.back., GL_BACK: depth_stencil.back.compare_mask); glStencilOpSeparate(, gl_utils::to_gl_stencil_op(depth_stencil.back.fail_op): gl_utils::to_gl_stencil_op(depth_stencil.back.fail_op), gl_utils::to_gl_stencil_op(depth_stencil.back.depth_fail_op): gl_utils::to_gl_stencil_op(depth_stencil.back.depth_fail_op), GL_BACK: gl_utils::to_gl_stencil_op(depth_stencil.back.pass_op)); glStencilMaskSeparate(, GL_STENCIL_TEST: depth_stencil.back.write_mask); } else { glDisable( | `void` | 应用深度模板状态 |
| `glEnable(GL_DEPTH_TEST)` | GL_DEPTH_TEST: GL_DEPTH_TEST | `构造` | 未提供说明 |
| `glDepthFunc(gl_utils::to_gl_compare_op(depth_stencil.depth_compare_op))` | gl_utils::to_gl_compare_op(depth_stencil.depth_compare_op): gl_utils::to_gl_compare_op(depth_stencil.depth_compare_op) | `构造` | 未提供说明 |
| `glDisable(GL_DEPTH_TEST)` | GL_DEPTH_TEST: GL_DEPTH_TEST | `构造` | 未提供说明 |
| `glDepthMask(depth_stencil.depth_write_enable ? GL_TRUE : GL_FALSE)` | GL_FALSE: depth_stencil.depth_write_enable ? GL_TRUE : | `构造` | 深度写入 |
| `glEnable(GL_DEPTH_BOUNDS_TEST_EXT)` | GL_DEPTH_BOUNDS_TEST_EXT: GL_DEPTH_BOUNDS_TEST_EXT | `构造` | 未提供说明 |
| `glDepthBoundsEXT(depth_stencil.min_depth_bounds, depth_stencil.max_depth_bounds)` | min_depth_bounds: depth_stencil., max_depth_bounds: depth_stencil. | `构造` | 未提供说明 |
| `glDisable(GL_DEPTH_BOUNDS_TEST_EXT)` | GL_DEPTH_BOUNDS_TEST_EXT: GL_DEPTH_BOUNDS_TEST_EXT | `构造` | 未提供说明 |
| `glEnable(GL_STENCIL_TEST)` | GL_STENCIL_TEST: GL_STENCIL_TEST | `构造` | 未提供说明 |
| `glStencilFuncSeparate(GL_FRONT, gl_utils::to_gl_compare_op(depth_stencil.front.compare_op_), depth_stencil.front.reference, depth_stencil.front.compare_mask)` | GL_FRONT: GL_FRONT, gl_utils::to_gl_compare_op(depth_stencil.front.compare_op_): gl_utils::to_gl_compare_op(depth_stencil.front.compare_op_), reference: depth_stencil.front., compare_mask: depth_stencil.front. | `构造` | 前面模板状态 |
| `glStencilOpSeparate(GL_BACK, gl_utils::to_gl_stencil_op(depth_stencil.back.fail_op), gl_utils::to_gl_stencil_op(depth_stencil.back.pass_op), gl_utils::to_gl_stencil_op(depth_stencil.back.depth_fail_op))` | GL_BACK: GL_BACK, gl_utils::to_gl_stencil_op(depth_stencil.back.fail_op): gl_utils::to_gl_stencil_op(depth_stencil.back.fail_op), gl_utils::to_gl_stencil_op(depth_stencil.back.pass_op): gl_utils::to_gl_stencil_op(depth_stencil.back.pass_op), gl_utils::to_gl_stencil_op(depth_stencil.back.depth_fail_op): gl_utils::to_gl_stencil_op(depth_stencil.back.depth_fail_op) | `构造` | 未提供说明 |
| `glStencilFuncSeparate(GL_BACK, gl_utils::to_gl_compare_op(depth_stencil.back.compare_op_), depth_stencil.back.reference, depth_stencil.back.compare_mask)` | GL_BACK: GL_BACK, gl_utils::to_gl_compare_op(depth_stencil.back.compare_op_): gl_utils::to_gl_compare_op(depth_stencil.back.compare_op_), reference: depth_stencil.back., compare_mask: depth_stencil.back. | `构造` | 未提供说明 |
| `glStencilOpSeparate(GL_BACK, gl_utils::to_gl_stencil_op(depth_stencil.back.fail_op), gl_utils::to_gl_stencil_op(depth_stencil.back.depth_fail_op), gl_utils::to_gl_stencil_op(depth_stencil.back.pass_op))` | GL_BACK: GL_BACK, gl_utils::to_gl_stencil_op(depth_stencil.back.fail_op): gl_utils::to_gl_stencil_op(depth_stencil.back.fail_op), gl_utils::to_gl_stencil_op(depth_stencil.back.depth_fail_op): gl_utils::to_gl_stencil_op(depth_stencil.back.depth_fail_op), gl_utils::to_gl_stencil_op(depth_stencil.back.pass_op): gl_utils::to_gl_stencil_op(depth_stencil.back.pass_op) | `构造` | 未提供说明 |
| `glStencilMaskSeparate(GL_BACK, depth_stencil.back.write_mask)` | GL_BACK: GL_BACK, write_mask: depth_stencil.back. | `构造` | 未提供说明 |
| `glDisable(GL_STENCIL_TEST)` | GL_STENCIL_TEST: GL_STENCIL_TEST | `构造` | 未提供说明 |
| `void apply_color_blend_state() const { const auto& color_blend = m_create_info.color_blend; glBlendColor(color_blend.blend_constants[0], color_blend.blend_constants[1], color_blend.blend_constants[2], color_blend.blend_constants[3]); if (color_blend.logic_op_enable) { glEnable(GL_COLOR_LOGIC_OP); } else { glDisable(GL_COLOR_LOGIC_OP); } for (size_t i = 0; i < color_blend.attachments.size(); ++i) { const auto& attachment = color_blend.attachments[i]; if (attachment.blend_enable) { glEnablei(GL_BLEND, static_cast<GLuint>(i)); glBlendFuncSeparatei(static_cast<GLuint>(i), gl_utils::to_gl_blend_factor(attachment.src_color_blend_factor), gl_utils::to_gl_blend_factor(attachment.dst_color_blend_factor), gl_utils::to_gl_blend_factor(attachment.src_alpha_blend_factor), gl_utils::to_gl_blend_factor(attachment.dst_alpha_blend_factor)); glBlendEquationSeparatei(static_cast<GLuint>(i), gl_utils::to_gl_blend_op(attachment.color_blend_op), gl_utils::to_gl_blend_op(attachment.alpha_blend_op)); } else { glDisablei(GL_BLEND, static_cast<GLuint>(i)); } glColorMaski(static_cast<GLuint>(i), (attachment.color_write_mask & static_cast<uint8_t>(color_component_flag::r)) ? GL_TRUE : GL_FALSE, (attachment.color_write_mask & static_cast<uint8_t>(color_component_flag::g)) ? GL_TRUE : GL_FALSE, (attachment.color_write_mask & static_cast<uint8_t>(color_component_flag::b)) ? GL_TRUE : GL_FALSE, (attachment.color_write_mask & static_cast<uint8_t>(color_component_flag::a)) ? GL_TRUE : GL_FALSE); } }` | color_blend: ) const { const auto& = m_create_info.color_blend; glBlendColor(color_blend.blend_constants[0], blend_constants: color_blend.blend_constants[1], blend_constants: color_blend.blend_constants[2], attachment: color_blend.blend_constants[3]); if (color_blend.logic_op_enable) { glEnable(GL_COLOR_LOGIC_OP); } else { glDisable(GL_COLOR_LOGIC_OP); } for (size_t i = 0; i < color_blend.attachments.size(); ++i) { const auto& = color_blend.attachments[i]; if (attachment.blend_enable) { glEnablei(GL_BLEND, static_cast<GLuint>(i)); glBlendFuncSeparatei(static_cast<GLuint>(i), gl_utils::to_gl_blend_factor(attachment.src_color_blend_factor), gl_utils::to_gl_blend_factor(attachment.dst_color_blend_factor), gl_utils::to_gl_blend_factor(attachment.src_alpha_blend_factor), gl_utils::to_gl_blend_factor(attachment.dst_alpha_blend_factor)); glBlendEquationSeparatei(static_cast<GLuint>(i), gl_utils::to_gl_blend_op(attachment.color_blend_op), gl_utils::to_gl_blend_op(attachment.alpha_blend_op)); } else { glDisablei(GL_BLEND, static_cast<GLuint>(i)); } glColorMaski(static_cast<GLuint>(i), (attachment.color_write_mask & static_cast<uint8_t>(color_component_flag::r)) ? GL_TRUE : GL_FALSE, (attachment.color_write_mask & static_cast<uint8_t>(color_component_flag::g)) ? GL_TRUE : GL_FALSE, (attachment.color_write_mask & static_cast<uint8_t>(color_component_flag::b)) ? GL_TRUE : GL_FALSE, (attachment.color_write_mask & static_cast<uint8_t>(color_component_flag::a)) ? GL_TRUE : GL_FALSE | `void` | 应用颜色混合状态 |
| `glBlendColor(color_blend.blend_constants[0], color_blend.blend_constants[1], color_blend.blend_constants[2], color_blend.blend_constants[3])` | blend_constants: color_blend.blend_constants[0], blend_constants: color_blend.blend_constants[1], blend_constants: color_blend.blend_constants[2], blend_constants: color_blend.blend_constants[3] | `构造` | 混合常量 |
| `glEnable(GL_COLOR_LOGIC_OP)` | GL_COLOR_LOGIC_OP: GL_COLOR_LOGIC_OP | `构造` | 未提供说明 |
| `glDisable(GL_COLOR_LOGIC_OP)` | GL_COLOR_LOGIC_OP: GL_COLOR_LOGIC_OP | `构造` | 未提供说明 |
| `i < color_blend.attachments.size()` | 无 | `i < color_blend.attachments.` | 配置每个附件的混合状态 |
| `glEnablei(GL_BLEND, static_cast<GLuint>(i))` | GL_BLEND: GL_BLEND, static_cast<GLuint>(i): static_cast<GLuint>(i) | `构造` | 未提供说明 |
| `glBlendFuncSeparatei(static_cast<GLuint>(i), gl_utils::to_gl_blend_factor(attachment.src_color_blend_factor), gl_utils::to_gl_blend_factor(attachment.dst_color_blend_factor), gl_utils::to_gl_blend_factor(attachment.src_alpha_blend_factor), gl_utils::to_gl_blend_factor(attachment.dst_alpha_blend_factor))` | static_cast<GLuint>(i): static_cast<GLuint>(i), gl_utils::to_gl_blend_factor(attachment.src_color_blend_factor): gl_utils::to_gl_blend_factor(attachment.src_color_blend_factor), gl_utils::to_gl_blend_factor(attachment.dst_color_blend_factor): gl_utils::to_gl_blend_factor(attachment.dst_color_blend_factor), gl_utils::to_gl_blend_factor(attachment.src_alpha_blend_factor): gl_utils::to_gl_blend_factor(attachment.src_alpha_blend_factor), gl_utils::to_gl_blend_factor(attachment.dst_alpha_blend_factor): gl_utils::to_gl_blend_factor(attachment.dst_alpha_blend_factor) | `构造` | 未提供说明 |
| `glBlendEquationSeparatei(static_cast<GLuint>(i), gl_utils::to_gl_blend_op(attachment.color_blend_op), gl_utils::to_gl_blend_op(attachment.alpha_blend_op))` | static_cast<GLuint>(i): static_cast<GLuint>(i), gl_utils::to_gl_blend_op(attachment.color_blend_op): gl_utils::to_gl_blend_op(attachment.color_blend_op), gl_utils::to_gl_blend_op(attachment.alpha_blend_op): gl_utils::to_gl_blend_op(attachment.alpha_blend_op) | `构造` | 未提供说明 |
| `glDisablei(GL_BLEND, static_cast<GLuint>(i))` | GL_BLEND: GL_BLEND, static_cast<GLuint>(i): static_cast<GLuint>(i) | `构造` | 未提供说明 |
| `glColorMaski(static_cast<GLuint>(i), (attachment.color_write_mask & static_cast<uint8_t>(color_component_flag::r)) ? GL_TRUE : GL_FALSE, (attachment.color_write_mask & static_cast<uint8_t>(color_component_flag::g)) ? GL_TRUE : GL_FALSE, (attachment.color_write_mask & static_cast<uint8_t>(color_component_flag::b)) ? GL_TRUE : GL_FALSE, (attachment.color_write_mask & static_cast<uint8_t>(color_component_flag::a)) ? GL_TRUE : GL_FALSE)` | static_cast<GLuint>(i): static_cast<GLuint>(i), GL_FALSE: (attachment.color_write_mask & static_cast<uint8_t>(color_component_flag::r)) ? GL_TRUE :, GL_FALSE: (attachment.color_write_mask & static_cast<uint8_t>(color_component_flag::g)) ? GL_TRUE :, GL_FALSE: (attachment.color_write_mask & static_cast<uint8_t>(color_component_flag::b)) ? GL_TRUE :, GL_FALSE: (attachment.color_write_mask & static_cast<uint8_t>(color_component_flag::a)) ? GL_TRUE : | `构造` | 颜色写入掩码 |

### `gl_compute_pipeline`

继承关系：`public compute_pipeline`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~gl_compute_pipeline() override` | 无 | `析构` | 未提供说明 |
| `public: gl_compute_pipeline([[maybe_unused]] pipeline_layout* layout, gl_shader* compute_shader = nullptr) : m_pipeline_layout(layout), m_compute_shader(compute_shader) { print(MES::_log, "<OpenGL_Compute_Pipeline> 创建计算管线"); if (m_compute_shader) { print(MES::_log, "<OpenGL_Compute_Pipeline> 关联计算着色器"); } }` | layout: [[maybe_unused]] pipeline_layout*, compute_shader: gl_shader* = nullptr) : m_pipeline_layout(layout), m_compute_shader(compute_shader) { print(MES::_log, _log: "<OpenGL_Compute_Pipeline> 创建计算管线"); if (m_compute_shader) { print(MES::, "<OpenGL_Compute_Pipeline> 关联计算着色器": "<OpenGL_Compute_Pipeline> 关联计算着色器" | `public:` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Compute_Pipeline> 创建计算管线")` | _log: MES::, "<OpenGL_Compute_Pipeline> 创建计算管线": "<OpenGL_Compute_Pipeline> 创建计算管线" | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Compute_Pipeline> 关联计算着色器")` | _log: MES::, "<OpenGL_Compute_Pipeline> 关联计算着色器": "<OpenGL_Compute_Pipeline> 关联计算着色器" | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Compute_Pipeline> 销毁计算管线")` | _log: MES::, "<OpenGL_Compute_Pipeline> 销毁计算管线": "<OpenGL_Compute_Pipeline> 销毁计算管线" | `构造` | 未提供说明 |
| `gl_shader* get_compute_shader() const { return m_compute_shader; }` | 无 | `gl_shader*` | 未提供说明 |

## 5. 行为详解

该模块没有独立实现文件。内联方法的行为以头文件定义为准，后端行为由各后端实现决定。

边界与并发约定：

| 项目 | 约定 |
|---|---|
| 线程 | 源码未声明跨线程安全；调用方按模块自己的生命周期使用 |
| 资源 | 指针或句柄的生命周期由创建方管理 |

## 6. 常见问题

**头文件中的默认参数是否可以省略？**  
签名中带有默认值的参数可以省略，省略后的行为等同于在调用处显式传入该默认值。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。

