# gl_descriptor_set

> 模块文件：`include/rhi/opengl/gl_descriptor_set.h`（声明） / 无独立 `.cpp`
> 职责：定义 gl_descriptor_set_layout、gl_descriptor_set、binding_data、gl_descriptor_pool、gl_descriptor_manager 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/opengl/gl_descriptor_set.h` 的职责是：定义 gl_descriptor_set_layout、gl_descriptor_set、binding_data、gl_descriptor_pool、gl_descriptor_manager 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `gl_descriptor_set_layout` | 定义已移至 gl_bind_state.h，此处仅使用 | 具体后端或调用方按接口使用 |
| `gl_descriptor_set` | 定义已移至 gl_bind_state.h，此处仅使用 | 具体后端或调用方按接口使用 |
| `binding_data` | （由 gl_command_buffer::take_last_error 取走，随 dispatch 结果传播到上层） | 具体后端或调用方按接口使用 |
| `gl_descriptor_pool` | shared_ptr 写入时保活缓冲（batch 批尾重放仍需存活） | 具体后端或调用方按接口使用 |
| `gl_descriptor_manager` | shared_ptr 写入时保活缓冲（batch 批尾重放仍需存活） | 具体后端或调用方按接口使用 |

设计要点：

- `gl_descriptor_set_layout`：定义已移至 gl_bind_state.h，此处仅使用
- `gl_descriptor_set`：定义已移至 gl_bind_state.h，此处仅使用
- `binding_data`：（由 gl_command_buffer::take_last_error 取走，随 dispatch 结果传播到上层）
- `gl_descriptor_pool`：shared_ptr 写入时保活缓冲（batch 批尾重放仍需存活）

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/opengl/gl_descriptor_set.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../descriptor_set.h` | 由源码声明引入 |
| `#include` | `gl_resources.h` | 由源码声明引入 |
| `#include` | `gl_bind_state.h` | 由源码声明引入 |
| `#include` | `gl_shader.h` | 由源码声明引入 |
| `#include` | `gl_utils.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `glew_init.h` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `unordered_map` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class gl_descriptor_set_layout`

定义已移至 gl_bind_state.h，此处仅使用

无公开字段。

### `class gl_descriptor_set`

定义已移至 gl_bind_state.h，此处仅使用

无公开字段。

### `struct binding_data`

（由 gl_command_buffer::take_last_error 取走，随 dispatch 结果传播到上层）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `type` | `descriptor_type` | `见定义` | 未提供说明 |
| `binding` | `uint32_t` | `见定义` | 未提供说明 |
| `array_element` | `uint32_t` | `见定义` | 未提供说明 |
| `buffer` | `gl_buffer*` | `nullptr` | 指向 buffer 对应 gl_buffer（可能被转成 shared_data 捕获） |
| `captured_buffer` | `std::shared_ptr<rhi::buffer>` | `见定义` | shared_ptr 写入时保活缓冲（batch 批尾重放仍需存活） |
| `texture` | `gl_texture*` | `nullptr` | 未提供说明 |
| `sampler` | `gl_sampler*` | `nullptr` | 未提供说明 |

### `class gl_descriptor_pool`

shared_ptr 写入时保活缓冲（batch 批尾重放仍需存活）

无公开字段。

### `class gl_descriptor_manager`

shared_ptr 写入时保活缓冲（batch 批尾重放仍需存活）

无公开字段。

## 4. API 参考

### `gl_descriptor_set_layout`

继承关系：`public descriptor_set_layout`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~gl_descriptor_set_layout() override` | 无 | `析构` | 未提供说明 |
| `public: gl_descriptor_set_layout(const descriptor_set_layout_create_info& create_info) : m_create_info(create_info) { print(MES::_log, "<OpenGL_Descriptor_Set_Layout> 创建描述符集布局"); }` | _log: const descriptor_set_layout_create_info& create_info) : m_create_info(create_info) { print(MES::, "<OpenGL_Descriptor_Set_Layout> 创建描述符集布局": "<OpenGL_Descriptor_Set_Layout> 创建描述符集布局" | `public:` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Descriptor_Set_Layout> 创建描述符集布局")` | _log: MES::, "<OpenGL_Descriptor_Set_Layout> 创建描述符集布局": "<OpenGL_Descriptor_Set_Layout> 创建描述符集布局" | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Descriptor_Set_Layout> 销毁描述符集布局")` | _log: MES::, "<OpenGL_Descriptor_Set_Layout> 销毁描述符集布局": "<OpenGL_Descriptor_Set_Layout> 销毁描述符集布局" | `构造` | 未提供说明 |
| `const descriptor_set_layout_create_info& get_create_info() const override { return m_create_info; }` | 无 | `const descriptor_set_layout_create_info&` | 未提供说明 |

### `gl_descriptor_set`

继承关系：`public descriptor_set`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~gl_descriptor_set() override` | 无 | `析构` | 未提供说明 |
| `} } void copy_from([[maybe_unused]] const descriptor_set& src, [[maybe_unused]] const std::vector<descriptor_copy>& copies) override` | src: [[maybe_unused]] const descriptor_set&, copies: [[maybe_unused]] const std::vector<descriptor_copy>& | `} } void` | 未提供说明 |
| `} } void bind_uniform_buffer(const std::string& name, gl_buffer* buffer, GLuint program) { GLint location = glGetUniformLocation(program, name.c_str())` | name: const std::string&, buffer: gl_buffer*, location: GLuint program) { GLint = glGetUniformLocation(program, name.c_str(): name.c_str() | `} } void` | 未提供说明 |
| `if (location >= 0) { GLuint block_index = glGetUniformBlockIndex(program, name.c_str())` | block_index: location >= 0) { GLuint = glGetUniformBlockIndex(program, name.c_str() | `构造` | 未提供说明 |
| `if (block_index != GL_INVALID_INDEX)` | block_index !: block_index ! = GL_INVALID_INDEX | `构造` | 未提供说明 |
| `} } void bind_texture(const std::string& name, gl_texture* texture, gl_sampler* sampler, GLuint program) { GLint location = glGetUniformLocation(program, name.c_str())` | name: const std::string&, texture: gl_texture*, sampler: gl_sampler*, location: GLuint program) { GLint = glGetUniformLocation(program, name.c_str(): name.c_str() | `} } void` | 未提供说明 |
| `if (location >= 0) { glProgramUniform1i(program, location, m_next_texture_unit)` | location >: location > = 0) { glProgramUniform1i(program, location, m_next_texture_unit | `构造` | 未提供说明 |
| `const uint64_t tex_index = (uint64_t(texture->get_gl_target()) << 32) \| m_next_texture_unit; if (!gl_bind_cached(gl_bind_kind_texture, tex_index, texture->get_gl_texture()))` | texture->get_gl_target()) << 32) \| m_next_texture_unit; if (!gl_bind_cached(gl_bind_kind_texture, tex_index, texture->get_gl_texture()): texture->get_gl_target()) << 32) \| m_next_texture_unit; if (!gl_bind_cached(gl_bind_kind_texture, tex_index, texture->get_gl_texture()) | `const uint64_t tex_index = (` | key 编码纹理目标：不同目标（2D/3D）同单元可并存，需分别记录 |
| `if (sampler)` | sampler: sampler | `构造` | 未提供说明 |
| `if (!gl_bind_cached(gl_bind_kind_storage_buffer, m_next_ssbo_binding, buffer->get_gl_buffer()))` | !gl_bind_cached(gl_bind_kind_storage_buffer, m_next_ssbo_binding, buffer->get_gl_buffer()): !gl_bind_cached(gl_bind_kind_storage_buffer, m_next_ssbo_binding, buffer->get_gl_buffer()) | `构造` | 未提供说明 |
| `public: gl_descriptor_set(descriptor_set_layout* layout) : m_layout(layout) { print(MES::_log, "<OpenGL_Descriptor_Set> 创建描述符集"); }` | _log: descriptor_set_layout* layout) : m_layout(layout) { print(MES::, "<OpenGL_Descriptor_Set> 创建描述符集": "<OpenGL_Descriptor_Set> 创建描述符集" | `public:` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Descriptor_Set> 创建描述符集")` | _log: MES::, "<OpenGL_Descriptor_Set> 创建描述符集": "<OpenGL_Descriptor_Set> 创建描述符集" | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Descriptor_Set> 销毁描述符集")` | _log: MES::, "<OpenGL_Descriptor_Set> 销毁描述符集": "<OpenGL_Descriptor_Set> 销毁描述符集" | `构造` | 未提供说明 |
| `void write(const std::vector<descriptor_write>& writes) override { for (const auto& write : writes) { binding_data data; data.type = write.type; data.binding = write.binding; data.array_element = write.array_element; if (std::holds_alternative<std::unique_ptr<buffer>*>(write.resource)) { auto* buf_ptr = std::get<std::unique_ptr<buffer>*>(write.resource); if (buf_ptr && *buf_ptr) { data.buffer = dynamic_cast<gl_buffer*>(buf_ptr->get()); } } else if (std::holds_alternative<std::shared_ptr<buffer>*>(write.resource)) { auto* buf_ptr = std::get<std::shared_ptr<buffer>*>(write.resource); if (buf_ptr && *buf_ptr) { data.captured_buffer = *buf_ptr; data.buffer = dynamic_cast<gl_buffer*>(data.captured_buffer.get()); } } else if (std::holds_alternative<std::unique_ptr<texture>*>(write.resource)) { auto* tex_ptr = std::get<std::unique_ptr<texture>*>(write.resource); if (tex_ptr && *tex_ptr) { data.texture = dynamic_cast<gl_texture*>(tex_ptr->get()); } } else if (std::holds_alternative<std::unique_ptr<sampler>*>(write.resource)) { auto* samp_ptr = std::get<std::unique_ptr<sampler>*>(write.resource); if (samp_ptr && *samp_ptr) { data.sampler = dynamic_cast<gl_sampler*>(samp_ptr->get()); } } m_bindings[write.binding] = std::move(data); } }` | m_bindings: const std::vector<descriptor_write>& writes) override { for (const auto& write : writes) { binding_data data; data.type = write.type; data.binding = write.binding; data.array_element = write.array_element; if (std::holds_alternative<std::unique_ptr<buffer>*>(write.resource)) { auto* buf_ptr = std::get<std::unique_ptr<buffer>*>(write.resource); if (buf_ptr && *buf_ptr) { data.buffer = dynamic_cast<gl_buffer*>(buf_ptr->get()); } } else if (std::holds_alternative<std::shared_ptr<buffer>*>(write.resource)) { auto* buf_ptr = std::get<std::shared_ptr<buffer>*>(write.resource); if (buf_ptr && *buf_ptr) { data.captured_buffer = *buf_ptr; data.buffer = dynamic_cast<gl_buffer*>(data.captured_buffer.get()); } } else if (std::holds_alternative<std::unique_ptr<texture>*>(write.resource)) { auto* tex_ptr = std::get<std::unique_ptr<texture>*>(write.resource); if (tex_ptr && *tex_ptr) { data.texture = dynamic_cast<gl_texture*>(tex_ptr->get()); } } else if (std::holds_alternative<std::unique_ptr<sampler>*>(write.resource)) { auto* samp_ptr = std::get<std::unique_ptr<sampler>*>(write.resource); if (samp_ptr && *samp_ptr) { data.sampler = dynamic_cast<gl_sampler*>(samp_ptr->get()); } } m_bindings[write.binding] = std::move(data | `void` | 未提供说明 |
| `m_bindings[write.binding] = std::move(data)` | data: data | `m_bindings[write.binding] =` | 未提供说明 |
| `void copy_from([[maybe_unused]] const descriptor_set& src, [[maybe_unused]] const std::vector<descriptor_copy>& copies) override { print(MES::_war, "<OpenGL_Descriptor_Set> copy_from 在 OpenGL 中不支持"); }` | src: [[maybe_unused]] const descriptor_set&, _war: [[maybe_unused]] const std::vector<descriptor_copy>& copies) override { print(MES::, "<OpenGL_Descriptor_Set> copy_from 在 OpenGL 中不支持": "<OpenGL_Descriptor_Set> copy_from 在 OpenGL 中不支持" | `void` | 未提供说明 |
| `print(MES::_war, "<OpenGL_Descriptor_Set> copy_from 在 OpenGL 中不支持")` | _war: MES::, "<OpenGL_Descriptor_Set> copy_from 在 OpenGL 中不支持": "<OpenGL_Descriptor_Set> copy_from 在 OpenGL 中不支持" | `构造` | 未提供说明 |
| `descriptor_set_layout* get_layout() const override { return m_layout; }` | 无 | `descriptor_set_layout*` | 未提供说明 |
| `void bind(GLuint program, const std::unordered_map<std::string, GLint>& uniform_locations) { for (const auto& [binding, data] : m_bindings) { switch (data.type) { case descriptor_type::uniform_buffer: if (data.buffer) { if (validate_buffer_binding("UBO", binding, data.buffer, GL_MAX_UNIFORM_BUFFER_BINDINGS)) { if (!gl_bind_cached(gl_bind_kind_uniform_buffer, binding, data.buffer->get_gl_buffer())) { glBindBufferBase(GL_UNIFORM_BUFFER, binding, data.buffer->get_gl_buffer()); } } } else { gl_record_error_text("bind UBO binding=" + std::to_string(binding) + " 失败: buffer=NULL"); print(MES::_war, "<GL_DescSet> bind UBO binding={} buffer=NULL!", binding); } break; case descriptor_type::storage_buffer: if (data.buffer) { if (validate_buffer_binding("SSBO", binding, data.buffer, GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS)) { if (!gl_bind_cached(gl_bind_kind_storage_buffer, binding, data.buffer->get_gl_buffer())) { glBindBufferBase(GL_SHADER_STORAGE_BUFFER, binding, data.buffer->get_gl_buffer()); } } } else { gl_record_error_text("bind SSBO binding=" + std::to_string(binding) + " 失败: buffer=NULL"); print(MES::_war, "<GL_DescSet> bind SSBO binding={} buffer=NULL!", binding); } break; case descriptor_type::combined_image_sampler: if (data.texture) { const uint64_t tex_index = (uint64_t(data.texture->get_gl_target()) << 32) \| binding; if (!gl_bind_cached(gl_bind_kind_texture, tex_index, data.texture->get_gl_texture())) { glActiveTexture(GL_TEXTURE0 + binding); glBindTexture(data.texture->get_gl_target(), data.texture->get_gl_texture()); } if (data.sampler) { if (!gl_bind_cached(gl_bind_kind_sampler, binding, data.sampler->get_gl_sampler())) { glBindSampler(binding, data.sampler->get_gl_sampler()); } } } break; case descriptor_type::storage_image: if (data.texture) { if (!gl_bind_cached(gl_bind_kind_image, binding, data.texture->get_gl_texture())) { glBindImageTexture(binding, data.texture->get_gl_texture(), 0, GL_FALSE, 0, GL_READ_WRITE, gl_utils::to_gl_internal_format(data.texture->get_format())); } } break; default: break; } } }` | program: GLuint, tex_index: const std::unordered_map<std::string, GLint>& uniform_locations) { for (const auto& [binding, data] : m_bindings) { switch (data.type) { case descriptor_type::uniform_buffer: if (data.buffer) { if (validate_buffer_binding("UBO", binding, data.buffer, GL_MAX_UNIFORM_BUFFER_BINDINGS)) { if (!gl_bind_cached(gl_bind_kind_uniform_buffer, binding, data.buffer->get_gl_buffer())) { glBindBufferBase(GL_UNIFORM_BUFFER, binding, data.buffer->get_gl_buffer()); } } } else { gl_record_error_text("bind UBO binding=" + std::to_string(binding) + " 失败: buffer=NULL"); print(MES::_war, "<GL_DescSet> bind UBO binding={} buffer=NULL!", binding); } break; case descriptor_type::storage_buffer: if (data.buffer) { if (validate_buffer_binding("SSBO", binding, data.buffer, GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS)) { if (!gl_bind_cached(gl_bind_kind_storage_buffer, binding, data.buffer->get_gl_buffer())) { glBindBufferBase(GL_SHADER_STORAGE_BUFFER, binding, data.buffer->get_gl_buffer()); } } } else { gl_record_error_text("bind SSBO binding=" + std::to_string(binding) + " 失败: buffer=NULL"); print(MES::_war, "<GL_DescSet> bind SSBO binding={} buffer=NULL!", binding); } break; case descriptor_type::combined_image_sampler: if (data.texture) { const uint64_t = (uint64_t(data.texture->get_gl_target()) << 32) \| binding; if (!gl_bind_cached(gl_bind_kind_texture, tex_index, data.texture->get_gl_texture())) { glActiveTexture(GL_TEXTURE0 + binding); glBindTexture(data.texture->get_gl_target(), data.texture->get_gl_texture()); } if (data.sampler) { if (!gl_bind_cached(gl_bind_kind_sampler, binding, data.sampler->get_gl_sampler())) { glBindSampler(binding, data.sampler->get_gl_sampler()); } } } break; case descriptor_type::storage_image: if (data.texture) { if (!gl_bind_cached(gl_bind_kind_image, binding, data.texture->get_gl_texture())) { glBindImageTexture(binding, data.texture->get_gl_texture(), 0, GL_FALSE, 0, GL_READ_WRITE, gl_utils::to_gl_internal_format(data.texture->get_format()) | `void` | 未提供说明 |
| `glBindBufferBase(GL_UNIFORM_BUFFER, binding, data.buffer->get_gl_buffer())` | GL_UNIFORM_BUFFER: GL_UNIFORM_BUFFER, binding: binding, data.buffer->get_gl_buffer(): data.buffer->get_gl_buffer() | `构造` | 未提供说明 |
| `gl_record_error_text("bind UBO binding=" + std::to_string(binding) + " 失败: buffer=NULL")` | buffer: "bind UBO binding=" + std::to_string(binding) + " 失败: = NULL" | `构造` | 未提供说明 |
| `print(MES::_war, "<GL_DescSet> bind UBO binding={} buffer=NULL!", binding)` | _war: MES::, buffer: "<GL_DescSet> bind UBO binding={} = NULL!", binding: binding | `构造` | 未提供说明 |
| `glBindBufferBase(GL_SHADER_STORAGE_BUFFER, binding, data.buffer->get_gl_buffer())` | GL_SHADER_STORAGE_BUFFER: GL_SHADER_STORAGE_BUFFER, binding: binding, data.buffer->get_gl_buffer(): data.buffer->get_gl_buffer() | `构造` | 未提供说明 |
| `gl_record_error_text("bind SSBO binding=" + std::to_string(binding) + " 失败: buffer=NULL")` | buffer: "bind SSBO binding=" + std::to_string(binding) + " 失败: = NULL" | `构造` | 未提供说明 |
| `print(MES::_war, "<GL_DescSet> bind SSBO binding={} buffer=NULL!", binding)` | _war: MES::, buffer: "<GL_DescSet> bind SSBO binding={} = NULL!", binding: binding | `构造` | 未提供说明 |
| `glActiveTexture(GL_TEXTURE0 + binding)` | binding: GL_TEXTURE0 + | `构造` | 未提供说明 |
| `glBindTexture(data.texture->get_gl_target(), data.texture->get_gl_texture())` | data.texture->get_gl_target(), data.texture->get_gl_texture(): data.texture->get_gl_target(), data.texture->get_gl_texture() | `构造` | 未提供说明 |
| `glBindSampler(binding, data.sampler->get_gl_sampler())` | binding: binding, data.sampler->get_gl_sampler(): data.sampler->get_gl_sampler() | `构造` | 未提供说明 |
| `glBindImageTexture(binding, data.texture->get_gl_texture(), 0, GL_FALSE, 0, GL_READ_WRITE, gl_utils::to_gl_internal_format(data.texture->get_format()))` | binding: binding, data.texture->get_gl_texture(), 0, GL_FALSE, 0, GL_READ_WRITE, gl_utils::to_gl_internal_format(data.texture->get_format()): data.texture->get_gl_texture(), 0, GL_FALSE, 0, GL_READ_WRITE, gl_utils::to_gl_internal_format(data.texture->get_format()) | `构造` | 未提供说明 |
| `void bind_uniform_buffer(const std::string& name, gl_buffer* buffer, GLuint program) { GLint location = glGetUniformLocation(program, name.c_str()); if (location >= 0) { GLuint block_index = glGetUniformBlockIndex(program, name.c_str()); if (block_index != GL_INVALID_INDEX) { if (validate_buffer_binding("UBO", m_next_binding, buffer, GL_MAX_UNIFORM_BUFFER_BINDINGS)) { glUniformBlockBinding(program, block_index, m_next_binding); if (!gl_bind_cached(gl_bind_kind_uniform_buffer, m_next_binding, buffer->get_gl_buffer())) { glBindBufferBase(GL_UNIFORM_BUFFER, m_next_binding, buffer->get_gl_buffer()); } m_next_binding++; } } } }` | name: const std::string&, buffer: gl_buffer*, location: GLuint program) { GLint = glGetUniformLocation(program, name.c_str()); if (location >= 0) { GLuint block_index = glGetUniformBlockIndex(program, name.c_str()); if (block_index !: name.c_str()); if (location >= 0) { GLuint block_index = glGetUniformBlockIndex(program, name.c_str()); if (block_index ! = GL_INVALID_INDEX) { if (validate_buffer_binding("UBO", m_next_binding: m_next_binding, buffer: buffer, gl_bind_kind_uniform_buffer: GL_MAX_UNIFORM_BUFFER_BINDINGS)) { glUniformBlockBinding(program, block_index, m_next_binding); if (!gl_bind_cached(, m_next_binding: m_next_binding, buffer->get_gl_buffer())) { glBindBufferBase(GL_UNIFORM_BUFFER, m_next_binding, buffer->get_gl_buffer(): buffer->get_gl_buffer())) { glBindBufferBase(GL_UNIFORM_BUFFER, m_next_binding, buffer->get_gl_buffer() | `void` | 未提供说明 |
| `GLint location = glGetUniformLocation(program, name.c_str())` | program: program, name.c_str(): name.c_str() | `GLint location =` | 未提供说明 |
| `GLuint block_index = glGetUniformBlockIndex(program, name.c_str())` | program: program, name.c_str(): name.c_str() | `GLuint block_index =` | 未提供说明 |
| `glUniformBlockBinding(program, block_index, m_next_binding)` | program: program, block_index: block_index, m_next_binding: m_next_binding | `构造` | 未提供说明 |
| `glBindBufferBase(GL_UNIFORM_BUFFER, m_next_binding, buffer->get_gl_buffer())` | GL_UNIFORM_BUFFER: GL_UNIFORM_BUFFER, m_next_binding: m_next_binding, buffer->get_gl_buffer(): buffer->get_gl_buffer() | `构造` | 未提供说明 |
| `void bind_texture(const std::string& name, gl_texture* texture, gl_sampler* sampler, GLuint program) { GLint location = glGetUniformLocation(program, name.c_str()); if (location >= 0) { glProgramUniform1i(program, location, m_next_texture_unit); const uint64_t tex_index = (uint64_t(texture->get_gl_target()) << 32) \| m_next_texture_unit; if (!gl_bind_cached(gl_bind_kind_texture, tex_index, texture->get_gl_texture())) { glActiveTexture(GL_TEXTURE0 + m_next_texture_unit); texture->bind(m_next_texture_unit); } if (sampler) { if (!gl_bind_cached(gl_bind_kind_sampler, m_next_texture_unit, sampler->get_gl_sampler())) { sampler->bind(m_next_texture_unit); } } m_next_texture_unit++; } }` | name: const std::string&, texture: gl_texture*, sampler: gl_sampler*, location: GLuint program) { GLint = glGetUniformLocation(program, tex_index: name.c_str()); if (location >= 0) { glProgramUniform1i(program, location, m_next_texture_unit); const uint64_t = (uint64_t(texture->get_gl_target()) << 32) \| m_next_texture_unit; if (!gl_bind_cached(gl_bind_kind_texture, tex_index, texture->get_gl_texture())) { glActiveTexture(GL_TEXTURE0 + m_next_texture_unit); texture->bind(m_next_texture_unit); } if (sampler) { if (!gl_bind_cached(gl_bind_kind_sampler, m_next_texture_unit, sampler->get_gl_sampler())) { sampler->bind(m_next_texture_unit | `void` | 未提供说明 |
| `glProgramUniform1i(program, location, m_next_texture_unit)` | program: program, location: location, m_next_texture_unit: m_next_texture_unit | `构造` | 未提供说明 |
| `texture->bind(m_next_texture_unit)` | m_next_texture_unit: m_next_texture_unit | `texture->` | 未提供说明 |
| `void bind_storage_buffer(const std::string& name, gl_buffer* buffer, GLuint program) { GLuint block_index = glGetProgramResourceIndex(program, GL_SHADER_STORAGE_BLOCK, name.c_str()); if (block_index != GL_INVALID_INDEX) { if (validate_buffer_binding("SSBO", m_next_ssbo_binding, buffer, GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS)) { glShaderStorageBlockBinding(program, block_index, m_next_ssbo_binding); if (!gl_bind_cached(gl_bind_kind_storage_buffer, m_next_ssbo_binding, buffer->get_gl_buffer())) { glBindBufferBase(GL_SHADER_STORAGE_BUFFER, m_next_ssbo_binding, buffer->get_gl_buffer()); } m_next_ssbo_binding++; } } }` | name: const std::string&, buffer: gl_buffer*, block_index: GLuint program) { GLuint = glGetProgramResourceIndex(program, GL_SHADER_STORAGE_BLOCK: GL_SHADER_STORAGE_BLOCK, name.c_str()); if (block_index !: name.c_str()); if (block_index ! = GL_INVALID_INDEX) { if (validate_buffer_binding("SSBO", m_next_ssbo_binding, buffer, GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS)) { glShaderStorageBlockBinding(program, block_index: block_index, m_next_ssbo_binding); if (!gl_bind_cached(gl_bind_kind_storage_buffer, m_next_ssbo_binding, buffer->get_gl_buffer())) { glBindBufferBase(GL_SHADER_STORAGE_BUFFER, m_next_ssbo_binding, buffer->get_gl_buffer(): m_next_ssbo_binding); if (!gl_bind_cached(gl_bind_kind_storage_buffer, m_next_ssbo_binding, buffer->get_gl_buffer())) { glBindBufferBase(GL_SHADER_STORAGE_BUFFER, m_next_ssbo_binding, buffer->get_gl_buffer() | `void` | 未提供说明 |
| `GLuint block_index = glGetProgramResourceIndex(program, GL_SHADER_STORAGE_BLOCK, name.c_str())` | program: program, GL_SHADER_STORAGE_BLOCK: GL_SHADER_STORAGE_BLOCK, name.c_str(): name.c_str() | `GLuint block_index =` | 未提供说明 |
| `glShaderStorageBlockBinding(program, block_index, m_next_ssbo_binding)` | program: program, block_index: block_index, m_next_ssbo_binding: m_next_ssbo_binding | `构造` | 未提供说明 |
| `glBindBufferBase(GL_SHADER_STORAGE_BUFFER, m_next_ssbo_binding, buffer->get_gl_buffer())` | GL_SHADER_STORAGE_BUFFER: GL_SHADER_STORAGE_BUFFER, m_next_ssbo_binding: m_next_ssbo_binding, buffer->get_gl_buffer(): buffer->get_gl_buffer() | `构造` | 未提供说明 |
| `private: static uint32_t query_max_buffer_bindings(GLenum pname) { static std::unordered_map<GLenum, uint32_t> cache; auto it = cache.find(pname); if (it == cache.end()) { GLint value = 0; glGetIntegerv(pname, &value); it = cache.emplace(pname, value > 0 ? static_cast<uint32_t>(value) : 0).first; } return it->second; }` | GLenum: GLenum pname) { static std::unordered_map<, value: uint32_t> cache; auto it = cache.find(pname); if (it == cache.end()) { GLint = 0; glGetIntegerv(pname, it: &value); = cache.emplace(pname, value > 0 ? static_cast<uint32_t>(value) : 0: value > 0 ? static_cast<uint32_t>(value) : 0 | `private: static uint32_t` | 查询 GL 缓冲绑定点上限（进程内缓存一次，避免热路径反复 glGetIntegerv） |
| `auto it = cache.find(pname)` | pname: pname | `auto it = cache.` | 未提供说明 |
| `glGetIntegerv(pname, &value)` | pname: pname, value: & | `构造` | 未提供说明 |
| `static bool validate_buffer_binding(const char* kind, uint32_t binding, const gl_buffer* buffer, GLenum max_binding_pname) { std::string problem; if (buffer->get_gl_buffer() == 0) { problem = "GL缓冲区ID=0"; } else if (buffer->get_size() == 0) { problem = "缓冲区大小=0字节"; } else if (binding >= query_max_buffer_bindings(max_binding_pname)) { problem = "绑定点超过 GL 上限=" + std::to_string(query_max_buffer_bindings(max_binding_pname)); } if (problem.empty()) { return true; } gl_record_error_text(std::string("bind ") + kind + " binding=" + std::to_string(binding) + " 失败: " + problem + "；缓冲区大小=" + std::to_string(buffer->get_size()) + "字节"); return false; }` | kind: const char*, binding: uint32_t, buffer: const gl_buffer*, GLenum max_binding_pname) { std::string problem; if (buffer->get_gl_buffer() == 0) { problem = "GL缓冲区ID=0"; } else if (buffer->get_size() == 0) { problem = "缓冲区大小=0字节"; } else if (binding >= query_max_buffer_bindings(max_binding_pname)) { problem = "绑定点超过 GL 上限=" + std::to_string(query_max_buffer_bindings(max_binding_pname)); } if (problem.empty()) { return true; } gl_record_error_text(std::string("bind ") + kind + " binding=" + std::to_string(binding) + " 失败: " + problem + "；缓冲区大小: GLenum max_binding_pname) { std::string problem; if (buffer->get_gl_buffer() == 0) { problem = "GL缓冲区ID=0"; } else if (buffer->get_size() == 0) { problem = "缓冲区大小=0字节"; } else if (binding >= query_max_buffer_bindings(max_binding_pname)) { problem = "绑定点超过 GL 上限=" + std::to_string(query_max_buffer_bindings(max_binding_pname)); } if (problem.empty()) { return true; } gl_record_error_text(std::string("bind ") + kind + " binding=" + std::to_string(binding) + " 失败: " + problem + "；缓冲区大小 = " + std::to_string(buffer->get_size()) + "字节" | `bool` | 缓冲绑定前置校验：GL缓冲ID=0 / 缓冲大小=0 / 绑定点超上限均视为失败， 返回 false 并把「绑定点 + 缓冲字节数 + 原因」写入线程局部错误状态 （由 gl_command_buffer::take_last_error 取走，随 dispatch 结果传播到上层） |
| `problem = "绑定点超过 GL 上限=" + std::to_string(query_max_buffer_bindings(max_binding_pname))` | query_max_buffer_bindings(max_binding_pname): query_max_buffer_bindings(max_binding_pname) | `problem = "绑定点超过 GL 上限=" +` | 未提供说明 |
| `gl_record_error_text(std::string("bind ") + kind + " binding=" + std::to_string(binding) + " 失败: " + problem + "；缓冲区大小=" + std::to_string(buffer->get_size()) + "字节")` | std::string("bind ") + kind + " binding=" + std::to_string(binding) + " 失败: " + problem + "；缓冲区大小: std::string("bind ") + kind + " binding=" + std::to_string(binding) + " 失败: " + problem + "；缓冲区大小 = " + std::to_string(buffer->get_size()) + "字节" | `构造` | 未提供说明 |

### `gl_descriptor_pool`

继承关系：`public descriptor_pool`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~gl_descriptor_pool() override` | 无 | `析构` | 未提供说明 |
| `public: gl_descriptor_pool([[maybe_unused]] const descriptor_pool_create_info& create_info) { print(MES::_log, "<OpenGL_Descriptor_Pool> 创建描述符池"); }` | _log: [[maybe_unused]] const descriptor_pool_create_info& create_info) { print(MES::, "<OpenGL_Descriptor_Pool> 创建描述符池": "<OpenGL_Descriptor_Pool> 创建描述符池" | `public:` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Descriptor_Pool> 创建描述符池")` | _log: MES::, "<OpenGL_Descriptor_Pool> 创建描述符池": "<OpenGL_Descriptor_Pool> 创建描述符池" | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Descriptor_Pool> 销毁描述符池")` | _log: MES::, "<OpenGL_Descriptor_Pool> 销毁描述符池": "<OpenGL_Descriptor_Pool> 销毁描述符池" | `构造` | 未提供说明 |
| `std::unique_ptr<descriptor_set> allocate(descriptor_set_layout* layout) override { return std::make_unique<gl_descriptor_set>(layout); }` | layout: descriptor_set_layout* layout) override { return std::make_unique<gl_descriptor_set>( | `std::unique_ptr<descriptor_set>` | 未提供说明 |
| `void reset() override { print(MES::_log, "<OpenGL_Descriptor_Pool> 重置描述符池"); }` | _log: ) override { print(MES::, "<OpenGL_Descriptor_Pool> 重置描述符池": "<OpenGL_Descriptor_Pool> 重置描述符池" | `void` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Descriptor_Pool> 重置描述符池")` | _log: MES::, "<OpenGL_Descriptor_Pool> 重置描述符池": "<OpenGL_Descriptor_Pool> 重置描述符池" | `构造` | 未提供说明 |

### `gl_descriptor_manager`

继承关系：`public descriptor_manager`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void bind_resources(GLuint program)` | program: GLuint | `void` | 未提供说明 |
| `public: gl_descriptor_manager() = default` | 无 | `public:` | 未提供说明 |
| `void bind_resources(GLuint program) { for (const auto& [name, info] : m_bindings) { switch (info.type) { case descriptor_type::uniform_buffer: case descriptor_type::storage_buffer: { GLuint block_index; if (info.type == descriptor_type::uniform_buffer) { block_index = glGetUniformBlockIndex(program, name.c_str()); if (block_index != GL_INVALID_INDEX) { glUniformBlockBinding(program, block_index, info.binding); } } else { block_index = glGetProgramResourceIndex(program, GL_SHADER_STORAGE_BLOCK, name.c_str()); if (block_index != GL_INVALID_INDEX) { glShaderStorageBlockBinding(program, block_index, info.binding); } } } break; case descriptor_type::combined_image_sampler: case descriptor_type::sampled_image: case descriptor_type::storage_image: { GLint location = glGetUniformLocation(program, name.c_str()); if (location >= 0) { glProgramUniform1i(program, location, info.binding); } } break; default: break; } } }` | block_index: GLuint program) { for (const auto& [name, info] : m_bindings) { switch (info.type) { case descriptor_type::uniform_buffer: case descriptor_type::storage_buffer: { GLuint block_index; if (info.type == descriptor_type::uniform_buffer) { = glGetUniformBlockIndex(program, name.c_str()); if (block_index !: name.c_str()); if (block_index ! = GL_INVALID_INDEX) { glUniformBlockBinding(program, block_index: block_index, block_index: info.binding); } } else { = glGetProgramResourceIndex(program, GL_SHADER_STORAGE_BLOCK: GL_SHADER_STORAGE_BLOCK, name.c_str()); if (block_index !: name.c_str()); if (block_index ! = GL_INVALID_INDEX) { glShaderStorageBlockBinding(program, block_index: block_index, location: info.binding); } } } break; case descriptor_type::combined_image_sampler: case descriptor_type::sampled_image: case descriptor_type::storage_image: { GLint = glGetUniformLocation(program, name.c_str()); if (location >: name.c_str()); if (location > = 0) { glProgramUniform1i(program, location, info.binding | `void` | 未提供说明 |
| `block_index = glGetUniformBlockIndex(program, name.c_str())` | program: program, name.c_str(): name.c_str() | `block_index =` | 未提供说明 |
| `glUniformBlockBinding(program, block_index, info.binding)` | program: program, block_index: block_index, binding: info. | `构造` | 未提供说明 |
| `block_index = glGetProgramResourceIndex(program, GL_SHADER_STORAGE_BLOCK, name.c_str())` | program: program, GL_SHADER_STORAGE_BLOCK: GL_SHADER_STORAGE_BLOCK, name.c_str(): name.c_str() | `block_index =` | 未提供说明 |
| `glShaderStorageBlockBinding(program, block_index, info.binding)` | program: program, block_index: block_index, binding: info. | `构造` | 未提供说明 |
| `GLint location = glGetUniformLocation(program, name.c_str())` | program: program, name.c_str(): name.c_str() | `GLint location =` | 未提供说明 |
| `glProgramUniform1i(program, location, info.binding)` | program: program, location: location, binding: info. | `构造` | 未提供说明 |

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

