# gl_resources

> 模块文件：`include/rhi/opengl/gl_resources.h`（声明） / 无独立 `.cpp`
> 职责：定义 gl_buffer、gl_texture、gl_sampler 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/opengl/gl_resources.h` 的职责是：定义 gl_buffer、gl_texture、gl_sampler 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `gl_buffer` | OpenGL缓冲区实现 | 具体后端或调用方按接口使用 |
| `gl_texture` | OpenGL纹理实现 | 具体后端或调用方按接口使用 |
| `gl_sampler` | OpenGL采样器实现 | 具体后端或调用方按接口使用 |

设计要点：

- `gl_buffer`：OpenGL缓冲区实现
- `gl_texture`：OpenGL纹理实现
- `gl_sampler`：OpenGL采样器实现

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/opengl/gl_resources.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../resources.h` | 由源码声明引入 |
| `#include` | `../types.h` | 由源码声明引入 |
| `#include` | `gl_utils.h` | 由源码声明引入 |
| `#include` | `gl_bind_state.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `glew_init.h` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `cstring` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class gl_buffer`

OpenGL缓冲区实现

无公开字段。

### `class gl_texture`

OpenGL纹理实现

无公开字段。

### `class gl_sampler`

OpenGL采样器实现

无公开字段。

## 4. API 参考

### `gl_buffer`

继承关系：`public buffer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~gl_buffer() override` | 无 | `析构` | 未提供说明 |
| `GLuint get_gl_buffer() const` | 无 | `GLuint` | 获取OpenGL缓冲区ID |
| `public: gl_buffer(size_t size, buffer_type type, buffer_usage usage, memory_property properties) : m_size(size), m_type(type), m_usage(usage), m_properties(properties), m_buffer_id(0), m_gl_target(0), m_mapped_data(nullptr) { switch (m_type) { case buffer_type::vertex: m_gl_target = GL_ARRAY_BUFFER; break; case buffer_type::index: m_gl_target = GL_ELEMENT_ARRAY_BUFFER; break; case buffer_type::uniform: m_gl_target = GL_UNIFORM_BUFFER; break; case buffer_type::storage: m_gl_target = GL_SHADER_STORAGE_BUFFER; break; case buffer_type::staging: m_gl_target = GL_COPY_WRITE_BUFFER; break; default: throw rhi_error("未知的缓冲区类型"); } glGenBuffers(1, &m_buffer_id); if (m_buffer_id == 0) { throw rhi_error("创建OpenGL缓冲区失败"); } glBindBuffer(m_gl_target, m_buffer_id); glBufferData(m_gl_target, size, nullptr, get_gl_usage()); glBindBuffer(m_gl_target, 0); print(MES::_log, "<OpenGL_Buffer> 创建缓冲区: 大小=" + std::to_string(size) + ", ID=" + std::to_string(m_buffer_id)); }` | size: size_t, type: buffer_type, usage: buffer_usage, m_gl_target: memory_property properties) : m_size(size), m_type(type), m_usage(usage), m_properties(properties), m_buffer_id(0), m_gl_target(0), m_mapped_data(nullptr) { switch (m_type) { case buffer_type::vertex: m_gl_target = GL_ARRAY_BUFFER; break; case buffer_type::index: m_gl_target = GL_ELEMENT_ARRAY_BUFFER; break; case buffer_type::uniform: m_gl_target = GL_UNIFORM_BUFFER; break; case buffer_type::storage: m_gl_target = GL_SHADER_STORAGE_BUFFER; break; case buffer_type::staging: = GL_COPY_WRITE_BUFFER; break; default: throw rhi_error("未知的缓冲区类型"); } glGenBuffers(1, &m_buffer_id); if (m_buffer_id =: &m_buffer_id); if (m_buffer_id = = 0) { throw rhi_error("创建OpenGL缓冲区失败"); } glBindBuffer(m_gl_target, m_gl_target: m_buffer_id); glBufferData(, size: size, nullptr: nullptr, m_gl_target: get_gl_usage()); glBindBuffer(, _log: 0); print(MES::, "<OpenGL_Buffer> 创建缓冲区: 大小: "<OpenGL_Buffer> 创建缓冲区: 大小 = " + std::to_string(size) + ", ID: ID = " + std::to_string(m_buffer_id) | `public:` | 未提供说明 |
| `default: throw rhi_error("未知的缓冲区类型")` | "未知的缓冲区类型": "未知的缓冲区类型" | `default: throw` | 未提供说明 |
| `glGenBuffers(1, &m_buffer_id)` | 1: 1, m_buffer_id: & | `构造` | 未提供说明 |
| `throw rhi_error("创建OpenGL缓冲区失败")` | "创建OpenGL缓冲区失败": "创建OpenGL缓冲区失败" | `throw` | 未提供说明 |
| `glBindBuffer(m_gl_target, m_buffer_id)` | m_gl_target: m_gl_target, m_buffer_id: m_buffer_id | `构造` | 分配缓冲区存储 |
| `glBufferData(m_gl_target, size, nullptr, get_gl_usage())` | m_gl_target: m_gl_target, size: size, nullptr: nullptr, get_gl_usage(): get_gl_usage() | `构造` | 未提供说明 |
| `glBindBuffer(m_gl_target, 0)` | m_gl_target: m_gl_target, 0: 0 | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Buffer> 创建缓冲区: 大小=" + std::to_string(size) + ", ID=" + std::to_string(m_buffer_id))` | _log: MES::, "<OpenGL_Buffer> 创建缓冲区: 大小: "<OpenGL_Buffer> 创建缓冲区: 大小 = " + std::to_string(size) + ", ID: ID = " + std::to_string(m_buffer_id) | `构造` | 未提供说明 |
| `unmap()` | 无 | `构造` | 未提供说明 |
| `gl_bind_state_erase_handle(m_buffer_id)` | m_buffer_id: m_buffer_id | `构造` | 镜像按句柄失效：glDeleteBuffers 会解除该缓冲在所有绑定点的绑定， 而句柄会被后续 glGenBuffers 复用 |
| `glDeleteBuffers(1, &m_buffer_id)` | 1: 1, m_buffer_id: & | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Buffer> 销毁缓冲区: ID=" + std::to_string(m_buffer_id))` | _log: MES::, ID: "<OpenGL_Buffer> 销毁缓冲区: = " + std::to_string(m_buffer_id) | `构造` | 未提供说明 |
| `void* map() override { if (m_mapped_data) { return m_mapped_data; } if (!ensure_storage()) { throw rhi_error("缓冲区显存分配失败（GL_OUT_OF_MEMORY），无法映射: " + std::to_string(m_buffer_id)); } if (m_buffer_id == 0) { throw rhi_error("缓冲区未创建或已销毁"); } glBindBuffer(m_gl_target, m_buffer_id); while (glGetError() != GL_NO_ERROR); m_mapped_data = glMapBuffer(m_gl_target, GL_READ_WRITE); GLenum error = glGetError(); if (!m_mapped_data \|\| error != GL_NO_ERROR) { m_mapped_data = nullptr; glBindBuffer(m_gl_target, 0); throw rhi_error("映射OpenGL缓冲区失败，错误码: " + std::to_string(error) + "，缓冲区ID: " + std::to_string(m_buffer_id)); } return m_mapped_data; }` | ) override { if (m_mapped_data) { return m_mapped_data; } if (!ensure_storage()) { throw rhi_error("缓冲区显存分配失败（GL_OUT_OF_MEMORY），无法映射: " + std::to_string(m_buffer_id)); } if (m_buffer_id =: ) override { if (m_mapped_data) { return m_mapped_data; } if (!ensure_storage()) { throw rhi_error("缓冲区显存分配失败（GL_OUT_OF_MEMORY），无法映射: " + std::to_string(m_buffer_id)); } if (m_buffer_id = = 0) { throw rhi_error("缓冲区未创建或已销毁"); } glBindBuffer(m_gl_target, m_mapped_data: m_buffer_id); while (glGetError() != GL_NO_ERROR); = glMapBuffer(m_gl_target, m_mapped_data: GL_READ_WRITE); GLenum error = glGetError(); if (!m_mapped_data \|\| error != GL_NO_ERROR) { = nullptr; glBindBuffer(m_gl_target, 0); throw rhi_error("映射OpenGL缓冲区失败，错误码: " + std::to_string(error) + "，缓冲区ID: " + std::to_string(m_buffer_id): 0); throw rhi_error("映射OpenGL缓冲区失败，错误码: " + std::to_string(error) + "，缓冲区ID: " + std::to_string(m_buffer_id) | `void*` | 未提供说明 |
| `throw rhi_error("缓冲区显存分配失败（GL_OUT_OF_MEMORY），无法映射: " + std::to_string(m_buffer_id))` | "缓冲区显存分配失败（GL_OUT_OF_MEMORY），无法映射: " + std::to_string(m_buffer_id): "缓冲区显存分配失败（GL_OUT_OF_MEMORY），无法映射: " + std::to_string(m_buffer_id) | `throw` | 未提供说明 |
| `throw rhi_error("缓冲区未创建或已销毁")` | "缓冲区未创建或已销毁": "缓冲区未创建或已销毁" | `throw` | 未提供说明 |
| `m_mapped_data = glMapBuffer(m_gl_target, GL_READ_WRITE)` | m_gl_target: m_gl_target, GL_READ_WRITE: GL_READ_WRITE | `m_mapped_data =` | 使用简单的读写映射 |
| `GLenum error = glGetError()` | 无 | `GLenum error =` | 未提供说明 |
| `throw rhi_error("映射OpenGL缓冲区失败，错误码: " + std::to_string(error) + "，缓冲区ID: " + std::to_string(m_buffer_id))` | "映射OpenGL缓冲区失败，错误码: " + std::to_string(error) + "，缓冲区ID: " + std::to_string(m_buffer_id): "映射OpenGL缓冲区失败，错误码: " + std::to_string(error) + "，缓冲区ID: " + std::to_string(m_buffer_id) | `throw` | 未提供说明 |
| `void unmap() override { if (!m_mapped_data) { return; } glBindBuffer(m_gl_target, m_buffer_id); glUnmapBuffer(m_gl_target); glBindBuffer(m_gl_target, 0); m_mapped_data = nullptr; }` | m_gl_target: ) override { if (!m_mapped_data) { return; } glBindBuffer(, m_gl_target: m_buffer_id); glUnmapBuffer(m_gl_target); glBindBuffer(, 0: 0 | `void` | 未提供说明 |
| `glUnmapBuffer(m_gl_target)` | m_gl_target: m_gl_target | `构造` | 未提供说明 |
| `size_t get_size() const override { return m_size; }` | 无 | `size_t` | 未提供说明 |
| `buffer_type get_type() const override { return m_type; }` | 无 | `buffer_type` | 未提供说明 |
| `bool readback_data(void* dst, size_t size, size_t offset = 0) override { if (!dst \|\| size == 0 \|\| offset + size > m_size) return false; if (!ensure_storage()) return false; glBindBuffer(m_gl_target, m_buffer_id); void* mapped = glMapBufferRange(m_gl_target, static_cast<GLintptr>(offset), static_cast<GLsizeiptr>(size), GL_MAP_READ_BIT); if (!mapped) { glBindBuffer(m_gl_target, 0); return false; } memcpy(dst, mapped, size); glUnmapBuffer(m_gl_target); glBindBuffer(m_gl_target, 0); return true; }` | dst: void*, size: size_t, mapped: size_t offset = 0) override { if (!dst \|\| size == 0 \|\| offset + size > m_size) return false; if (!ensure_storage()) return false; glBindBuffer(m_gl_target, m_buffer_id); void* = glMapBufferRange(m_gl_target, static_cast<GLintptr>(offset), static_cast<GLsizeiptr>(size), GL_MAP_READ_BIT); if (!mapped) { glBindBuffer(m_gl_target, 0); return false; } memcpy(dst, mapped, size); glUnmapBuffer(m_gl_target); glBindBuffer(m_gl_target, 0 | `bool` | GPU→CPU 读回缓冲区数据 |
| `void* mapped = glMapBufferRange(m_gl_target, static_cast<GLintptr>(offset), static_cast<GLsizeiptr>(size), GL_MAP_READ_BIT)` | m_gl_target: m_gl_target, static_cast<GLintptr>(offset): static_cast<GLintptr>(offset), static_cast<GLsizeiptr>(size): static_cast<GLsizeiptr>(size), GL_MAP_READ_BIT: GL_MAP_READ_BIT | `void* mapped =` | 未提供说明 |
| `memcpy(dst, mapped, size)` | dst: dst, mapped: mapped, size: size | `构造` | 未提供说明 |
| `void upload_data(const void* data, size_t size, size_t offset = 0) { if (!ensure_storage()) { throw rhi_error("缓冲区显存分配失败（GL_OUT_OF_MEMORY），无法上传: " + std::to_string(m_buffer_id)); } if (offset + size > m_size) { throw rhi_error("缓冲区数据上传超出范围"); } glBindBuffer(m_gl_target, m_buffer_id); glBufferSubData(m_gl_target, offset, size, data); }` | data: const void*, size: size_t, offset: size_t = 0) { if (!ensure_storage()) { throw rhi_error("缓冲区显存分配失败（GL_OUT_OF_MEMORY），无法上传: " + std::to_string(m_buffer_id)); } if (offset + size > m_size) { throw rhi_error("缓冲区数据上传超出范围"); } glBindBuffer(m_gl_target, m_buffer_id); glBufferSubData(m_gl_target, offset, size, data | `void` | 上传数据到缓冲区 |
| `throw rhi_error("缓冲区显存分配失败（GL_OUT_OF_MEMORY），无法上传: " + std::to_string(m_buffer_id))` | "缓冲区显存分配失败（GL_OUT_OF_MEMORY），无法上传: " + std::to_string(m_buffer_id): "缓冲区显存分配失败（GL_OUT_OF_MEMORY），无法上传: " + std::to_string(m_buffer_id) | `throw` | 未提供说明 |
| `throw rhi_error("缓冲区数据上传超出范围")` | "缓冲区数据上传超出范围": "缓冲区数据上传超出范围" | `throw` | 未提供说明 |
| `glBufferSubData(m_gl_target, offset, size, data)` | m_gl_target: m_gl_target, offset: offset, size: size, data: data | `构造` | 未提供说明 |
| `GLenum get_gl_target() const { return m_gl_target; }` | 无 | `GLenum` | 获取OpenGL目标 |
| `void set_overflow(bool v) override { m_overflow = v; }` | v: bool | `void` | 标记/查询溢出模式：溢出缓冲在回池（GPU 确认完成后）时释放 VRAM |
| `bool is_overflow() const override { return m_overflow; }` | 无 | `bool` | 未提供说明 |
| `bool ensure_storage() override { if (!m_storage_released) return true; if (m_buffer_id == 0) return false; glBindBuffer(m_gl_target, m_buffer_id); while (glGetError() != GL_NO_ERROR) {} glBufferData(m_gl_target, static_cast<GLsizeiptr>(m_size), nullptr, get_gl_usage()); const GLenum err = glGetError(); glBindBuffer(m_gl_target, 0); if (err == GL_OUT_OF_MEMORY) { print(MES::_err, "<OpenGL_Buffer> 显存重新分配失败: GL_OUT_OF_MEMORY (ID={}, 大小={} 字节)", m_buffer_id, m_size); return false; } m_storage_released = false; return true; }` | ) override { if (!m_storage_released) return true; if (m_buffer_id =: ) override { if (!m_storage_released) return true; if (m_buffer_id = = 0) return false; glBindBuffer(m_gl_target, m_buffer_id); while (glGetError() !: m_buffer_id); while (glGetError() ! = GL_NO_ERROR) {} glBufferData(m_gl_target, static_cast<GLsizeiptr>(m_size): static_cast<GLsizeiptr>(m_size), nullptr: nullptr, err: get_gl_usage()); const GLenum = glGetError(); glBindBuffer(m_gl_target, 0); if (err =: 0); if (err = = GL_OUT_OF_MEMORY) { print(MES::_err, "<OpenGL_Buffer> 显存重新分配失败: GL_OUT_OF_MEMORY (ID={}, 大小: "<OpenGL_Buffer> 显存重新分配失败: GL_OUT_OF_MEMORY (ID={}, 大小 = {} 字节)", m_buffer_id: m_buffer_id, m_size: m_size | `bool` | 确保 VRAM 已分配：若存储已被 release_storage 释放则重新 glBufferData 分配（大小 = m_size，即桶大小） |
| `glBufferData(m_gl_target, static_cast<GLsizeiptr>(m_size), nullptr, get_gl_usage())` | m_gl_target: m_gl_target, static_cast<GLsizeiptr>(m_size): static_cast<GLsizeiptr>(m_size), nullptr: nullptr, get_gl_usage(): get_gl_usage() | `构造` | 未提供说明 |
| `print(MES::_err, "<OpenGL_Buffer> 显存重新分配失败: GL_OUT_OF_MEMORY (ID={}, 大小={} 字节)", m_buffer_id, m_size)` | _err: MES::, "<OpenGL_Buffer> 显存重新分配失败: GL_OUT_OF_MEMORY (ID={}, 大小: "<OpenGL_Buffer> 显存重新分配失败: GL_OUT_OF_MEMORY (ID={}, 大小 = {} 字节)", m_buffer_id: m_buffer_id, m_size: m_size | `构造` | 未提供说明 |
| `void release_storage() override { if (m_storage_released \|\| m_buffer_id == 0) return; glBindBuffer(m_gl_target, m_buffer_id); glBufferData(m_gl_target, 0, nullptr, get_gl_usage()); glBindBuffer(m_gl_target, 0); m_storage_released = true; }` | ) override { if (m_storage_released \|\| m_buffer_id =: ) override { if (m_storage_released \|\| m_buffer_id = = 0) return; glBindBuffer(m_gl_target, m_gl_target: m_buffer_id); glBufferData(, 0: 0, nullptr: nullptr, m_gl_target: get_gl_usage()); glBindBuffer(, 0: 0 | `void` | 释放 VRAM 但保留 GL 句柄：glBufferData(size=0) 归还显存， 对象句柄保留，后续 ensure_storage 可重新分配（构造后立即释放的稳妥方案） |
| `glBufferData(m_gl_target, 0, nullptr, get_gl_usage())` | m_gl_target: m_gl_target, 0: 0, nullptr: nullptr, get_gl_usage(): get_gl_usage() | `构造` | 未提供说明 |
| `bool is_storage_released() const override { return m_storage_released; }` | 无 | `bool` | 查询存储是否已释放（VRAM 未分配） |
| `private: GLenum get_gl_usage() const { if (static_cast<int>(m_properties) & static_cast<int>(memory_property::host_visible)) { if (static_cast<int>(m_properties) & static_cast<int>(memory_property::host_coherent)) { return GL_DYNAMIC_DRAW; } return GL_STREAM_DRAW; } return GL_STATIC_DRAW; }` | ) const { if (static_cast<int>(m_properties) & static_cast<int>(memory_property::host_visible)) { if (static_cast<int>(m_properties) & static_cast<int>(memory_property::host_coherent): ) const { if (static_cast<int>(m_properties) & static_cast<int>(memory_property::host_visible)) { if (static_cast<int>(m_properties) & static_cast<int>(memory_property::host_coherent) | `private: GLenum` | 未提供说明 |

### `gl_texture`

继承关系：`public texture`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~gl_texture() override` | 无 | `析构` | 未提供说明 |
| `public: gl_texture(texture_type type, texture_format format, extents3d extents, uint32_t mip_levels, uint32_t array_layers, texture_usage usage) : m_type(type), m_format(format), m_extents(extents), m_mip_levels(mip_levels), m_array_layers(array_layers), m_usage(usage), m_texture_id(0) { glGenTextures(1, &m_texture_id); if (m_texture_id == 0) { throw rhi_error("创建OpenGL纹理失败"); } m_gl_target = gl_utils::to_gl_target(type); const uint32_t bind_unit = gl_current_texture_unit(); const uint64_t bind_index = (uint64_t(m_gl_target) << 32) \| bind_unit; glBindTexture(m_gl_target, m_texture_id); gl_bind_state_erase_key(gl_bind_kind_texture, bind_index); glTexParameteri(m_gl_target, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(m_gl_target, GL_TEXTURE_MAG_FILTER, GL_LINEAR); glTexParameteri(m_gl_target, GL_TEXTURE_WRAP_S, GL_REPEAT); glTexParameteri(m_gl_target, GL_TEXTURE_WRAP_T, GL_REPEAT); glTexParameteri(m_gl_target, GL_TEXTURE_WRAP_R, GL_REPEAT); GLenum internal_format = gl_utils::to_gl_internal_format(format); if (type == texture_type::texture_2d) { glTexImage2D(m_gl_target, 0, internal_format, extents.width, extents.height, 0, gl_utils::to_gl_format(format), gl_utils::to_gl_type(format), nullptr); } else if (type == texture_type::texture_3d) { glTexImage3D(m_gl_target, 0, internal_format, extents.width, extents.height, extents.depth, 0, gl_utils::to_gl_format(format), gl_utils::to_gl_type(format), nullptr); } glBindTexture(m_gl_target, 0); gl_bind_state_set(gl_bind_kind_texture, bind_index, 0); print(MES::_log, "<OpenGL_Texture> 创建纹理: ID=" + std::to_string(m_texture_id) + ", 大小=" + std::to_string(extents.width) + "x" + std::to_string(extents.height) + "x" + std::to_string(extents.depth)); }` | type: texture_type, format: texture_format, extents: extents3d, mip_levels: uint32_t, array_layers: uint32_t, texture_usage usage) : m_type(type), m_format(format), m_extents(extents), m_mip_levels(mip_levels), m_array_layers(array_layers), m_usage(usage), m_texture_id(0) { glGenTextures(1: texture_usage usage) : m_type(type), m_format(format), m_extents(extents), m_mip_levels(mip_levels), m_array_layers(array_layers), m_usage(usage), m_texture_id(0) { glGenTextures(1, &m_texture_id); if (m_texture_id == 0) { throw rhi_error("创建OpenGL纹理失败"); } m_gl_target = gl_utils::to_gl_target(type); const uint32_t bind_unit = gl_current_texture_unit(); const uint64_t bind_index = (uint64_t(m_gl_target) << 32) \| bind_unit; glBindTexture(m_gl_target, m_texture_id); gl_bind_state_erase_key(gl_bind_kind_texture, bind_index); glTexParameteri(m_gl_target, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(m_gl_target, GL_TEXTURE_MAG_FILTER, GL_LINEAR); glTexParameteri(m_gl_target, GL_TEXTURE_WRAP_S, GL_REPEAT); glTexParameteri(m_gl_target, GL_TEXTURE_WRAP_T, GL_REPEAT); glTexParameteri(m_gl_target, GL_TEXTURE_WRAP_R, GL_REPEAT); GLenum internal_format = gl_utils::to_gl_internal_format(format); if (type == texture_type::texture_2d) { glTexImage2D(m_gl_target, 0, internal_format, extents.width, extents.height, 0, gl_utils::to_gl_format(format), gl_utils::to_gl_type(format), nullptr); } else if (type == texture_type::texture_3d) { glTexImage3D(m_gl_target, 0, internal_format, extents.width, extents.height, extents.depth, 0, gl_utils::to_gl_format(format), gl_utils::to_gl_type(format), nullptr); } glBindTexture(m_gl_target, 0); gl_bind_state_set(gl_bind_kind_texture, bind_index, 0); print(MES::_log, "<OpenGL_Texture> 创建纹理: ID=" + std::to_string(m_texture_id) + ", 大小: &m_texture_id); if (m_texture_id == 0) { throw rhi_error("创建OpenGL纹理失败"); } m_gl_target = gl_utils::to_gl_target(type); const uint32_t bind_unit = gl_current_texture_unit(); const uint64_t bind_index = (uint64_t(m_gl_target) << 32) \| bind_unit; glBindTexture(m_gl_target, m_texture_id); gl_bind_state_erase_key(gl_bind_kind_texture, bind_index); glTexParameteri(m_gl_target, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(m_gl_target, GL_TEXTURE_MAG_FILTER, GL_LINEAR); glTexParameteri(m_gl_target, GL_TEXTURE_WRAP_S, GL_REPEAT); glTexParameteri(m_gl_target, GL_TEXTURE_WRAP_T, GL_REPEAT); glTexParameteri(m_gl_target, GL_TEXTURE_WRAP_R, GL_REPEAT); GLenum internal_format = gl_utils::to_gl_internal_format(format); if (type == texture_type::texture_2d) { glTexImage2D(m_gl_target, 0, internal_format, extents.width, extents.height, 0, gl_utils::to_gl_format(format), gl_utils::to_gl_type(format), nullptr); } else if (type == texture_type::texture_3d) { glTexImage3D(m_gl_target, 0, internal_format, extents.width, extents.height, extents.depth, 0, gl_utils::to_gl_format(format), gl_utils::to_gl_type(format), nullptr); } glBindTexture(m_gl_target, 0); gl_bind_state_set(gl_bind_kind_texture, bind_index, 0); print(MES::_log, "<OpenGL_Texture> 创建纹理: ID=" + std::to_string(m_texture_id) + ", 大小 = " + std::to_string(extents.width) + "x" + std::to_string(extents.height) + "x" + std::to_string(extents.depth) | `public:` | 未提供说明 |
| `glGenTextures(1, &m_texture_id)` | 1: 1, m_texture_id: & | `构造` | 未提供说明 |
| `throw rhi_error("创建OpenGL纹理失败")` | "创建OpenGL纹理失败": "创建OpenGL纹理失败" | `throw` | 未提供说明 |
| `m_gl_target = gl_utils::to_gl_target(type)` | type: type | `m_gl_target =` | 未提供说明 |
| `const uint32_t bind_unit = gl_current_texture_unit()` | 无 | `const uint32_t bind_unit =` | 隐式绑定路径（不经 gl_bind_cached）：本路径在**当前活跃纹理单元**上裸绑 本对象、随后裸解绑为 0，实际 GL 状态已变而不经镜像登记 ⇒ 若镜像中该单元 仍记着旧句柄，后继 gl_bind_cached 会对该绑定点误判命中而跳过 bind（着色器 读到空绑定点且全程 success —— 静默错值） |
| `glBindTexture(m_gl_target, m_texture_id)` | m_gl_target: m_gl_target, m_texture_id: m_texture_id | `构造` | 绑定并分配纹理存储 |
| `gl_bind_state_erase_key(gl_bind_kind_texture, bind_index)` | gl_bind_kind_texture: gl_bind_kind_texture, bind_index: bind_index | `构造` | 未提供说明 |
| `glTexParameteri(m_gl_target, GL_TEXTURE_MIN_FILTER, GL_LINEAR)` | m_gl_target: m_gl_target, GL_TEXTURE_MIN_FILTER: GL_TEXTURE_MIN_FILTER, GL_LINEAR: GL_LINEAR | `构造` | 设置纹理参数 |
| `glTexParameteri(m_gl_target, GL_TEXTURE_MAG_FILTER, GL_LINEAR)` | m_gl_target: m_gl_target, GL_TEXTURE_MAG_FILTER: GL_TEXTURE_MAG_FILTER, GL_LINEAR: GL_LINEAR | `构造` | 未提供说明 |
| `glTexParameteri(m_gl_target, GL_TEXTURE_WRAP_S, GL_REPEAT)` | m_gl_target: m_gl_target, GL_TEXTURE_WRAP_S: GL_TEXTURE_WRAP_S, GL_REPEAT: GL_REPEAT | `构造` | 未提供说明 |
| `glTexParameteri(m_gl_target, GL_TEXTURE_WRAP_T, GL_REPEAT)` | m_gl_target: m_gl_target, GL_TEXTURE_WRAP_T: GL_TEXTURE_WRAP_T, GL_REPEAT: GL_REPEAT | `构造` | 未提供说明 |
| `glTexParameteri(m_gl_target, GL_TEXTURE_WRAP_R, GL_REPEAT)` | m_gl_target: m_gl_target, GL_TEXTURE_WRAP_R: GL_TEXTURE_WRAP_R, GL_REPEAT: GL_REPEAT | `构造` | 未提供说明 |
| `GLenum internal_format = gl_utils::to_gl_internal_format(format)` | format: format | `GLenum internal_format =` | 分配纹理存储 |
| `glTexImage2D(m_gl_target, 0, internal_format, extents.width, extents.height, 0, gl_utils::to_gl_format(format), gl_utils::to_gl_type(format), nullptr)` | m_gl_target: m_gl_target, 0: 0, internal_format: internal_format, width: extents., height: extents., 0: 0, gl_utils::to_gl_format(format): gl_utils::to_gl_format(format), gl_utils::to_gl_type(format): gl_utils::to_gl_type(format), nullptr: nullptr | `构造` | 未提供说明 |
| `glTexImage3D(m_gl_target, 0, internal_format, extents.width, extents.height, extents.depth, 0, gl_utils::to_gl_format(format), gl_utils::to_gl_type(format), nullptr)` | m_gl_target: m_gl_target, 0: 0, internal_format: internal_format, width: extents., height: extents., depth: extents., 0: 0, gl_utils::to_gl_format(format): gl_utils::to_gl_format(format), gl_utils::to_gl_type(format): gl_utils::to_gl_type(format), nullptr: nullptr | `构造` | 未提供说明 |
| `glBindTexture(m_gl_target, 0)` | m_gl_target: m_gl_target, 0: 0 | `构造` | 未提供说明 |
| `gl_bind_state_set(gl_bind_kind_texture, bind_index, 0)` | gl_bind_kind_texture: gl_bind_kind_texture, bind_index: bind_index, 0: 0 | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Texture> 创建纹理: ID=" + std::to_string(m_texture_id) + ", 大小=" + std::to_string(extents.width) + "x" + std::to_string(extents.height) + "x" + std::to_string(extents.depth))` | _log: MES::, ID: "<OpenGL_Texture> 创建纹理: = " + std::to_string(m_texture_id) + ", 大小: 大小 = " + std::to_string(extents.width) + "x" + std::to_string(extents.height) + "x" + std::to_string(extents.depth) | `构造` | 未提供说明 |
| `gl_bind_state_erase_handle(m_texture_id)` | m_texture_id: m_texture_id | `构造` | 同 ~gl_buffer：glDeleteTextures 解除该纹理在所有纹理单元的绑定， 句柄（名字空间独立于 buffer/sampler）可能被后续 glGenTextures 复用， 故按句柄清除镜像全部条目，避免复用同名后误跳 bind |
| `glDeleteTextures(1, &m_texture_id)` | 1: 1, m_texture_id: & | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Texture> 销毁纹理: ID=" + std::to_string(m_texture_id))` | _log: MES::, ID: "<OpenGL_Texture> 销毁纹理: = " + std::to_string(m_texture_id) | `构造` | 未提供说明 |
| `texture_type get_type() const override { return m_type; }` | 无 | `texture_type` | 未提供说明 |
| `texture_format get_format() const override { return m_format; }` | 无 | `texture_format` | 未提供说明 |
| `extents3d get_extents() const override { return m_extents; }` | 无 | `extents3d` | 未提供说明 |
| `uint32_t get_mip_levels() const override { return m_mip_levels; }` | 无 | `uint32_t` | 未提供说明 |
| `uint32_t get_array_layers() const override { return m_array_layers; }` | 无 | `uint32_t` | 未提供说明 |
| `void upload_data(const void* data, uint32_t mip_level = 0) override { const uint32_t bind_unit = gl_current_texture_unit(); const uint64_t bind_index = (uint64_t(m_gl_target) << 32) \| bind_unit; glBindTexture(m_gl_target, m_texture_id); gl_bind_state_erase_key(gl_bind_kind_texture, bind_index); if (m_type == texture_type::texture_2d) { glTexSubImage2D(m_gl_target, mip_level, 0, 0, m_extents.width, m_extents.height, gl_utils::to_gl_format(m_format), gl_utils::to_gl_type(m_format), data); } else if (m_type == texture_type::texture_3d) { glTexSubImage3D(m_gl_target, mip_level, 0, 0, 0, m_extents.width, m_extents.height, m_extents.depth, gl_utils::to_gl_format(m_format), gl_utils::to_gl_type(m_format), data); } glBindTexture(m_gl_target, 0); gl_bind_state_set(gl_bind_kind_texture, bind_index, 0); }` | data: const void*, uint32_t mip_level = 0) override { const uint32_t bind_unit = gl_current_texture_unit(); const uint64_t bind_index = (uint64_t(m_gl_target) << 32) \| bind_unit; glBindTexture(m_gl_target, m_texture_id); gl_bind_state_erase_key(gl_bind_kind_texture, bind_index); if (m_type == texture_type::texture_2d) { glTexSubImage2D(m_gl_target, mip_level, 0, 0, m_extents.width, m_extents.height, gl_utils::to_gl_format(m_format), gl_utils::to_gl_type(m_format), data); } else if (m_type =: uint32_t mip_level = 0) override { const uint32_t bind_unit = gl_current_texture_unit(); const uint64_t bind_index = (uint64_t(m_gl_target) << 32) \| bind_unit; glBindTexture(m_gl_target, m_texture_id); gl_bind_state_erase_key(gl_bind_kind_texture, bind_index); if (m_type == texture_type::texture_2d) { glTexSubImage2D(m_gl_target, mip_level, 0, 0, m_extents.width, m_extents.height, gl_utils::to_gl_format(m_format), gl_utils::to_gl_type(m_format), data); } else if (m_type = = texture_type::texture_3d) { glTexSubImage3D(m_gl_target, mip_level, 0, 0, 0, m_extents.width, m_extents.height, m_extents.depth, gl_utils::to_gl_format(m_format), gl_utils::to_gl_type(m_format), data); } glBindTexture(m_gl_target, 0); gl_bind_state_set(gl_bind_kind_texture, bind_index, 0 | `void` | 上传纹理数据 |
| `glTexSubImage2D(m_gl_target, mip_level, 0, 0, m_extents.width, m_extents.height, gl_utils::to_gl_format(m_format), gl_utils::to_gl_type(m_format), data)` | m_gl_target: m_gl_target, mip_level: mip_level, 0: 0, 0: 0, width: m_extents., height: m_extents., gl_utils::to_gl_format(m_format): gl_utils::to_gl_format(m_format), gl_utils::to_gl_type(m_format): gl_utils::to_gl_type(m_format), data: data | `构造` | 未提供说明 |
| `glTexSubImage3D(m_gl_target, mip_level, 0, 0, 0, m_extents.width, m_extents.height, m_extents.depth, gl_utils::to_gl_format(m_format), gl_utils::to_gl_type(m_format), data)` | m_gl_target: m_gl_target, mip_level: mip_level, 0: 0, 0: 0, 0: 0, width: m_extents., height: m_extents., depth: m_extents., gl_utils::to_gl_format(m_format): gl_utils::to_gl_format(m_format), gl_utils::to_gl_type(m_format): gl_utils::to_gl_type(m_format), data: data | `构造` | 未提供说明 |
| `bool readback_pixels( void* dst, texture_format fmt, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t mip_level = 0 ) override { if (!dst) return false; glBindTexture(m_gl_target, m_texture_id); GLenum gl_format = gl_utils::to_gl_format(fmt); GLenum gl_type = gl_utils::to_gl_type(fmt); glGetTexImage(m_gl_target, static_cast<GLint>(mip_level), gl_format, gl_type, dst); glBindTexture(m_gl_target, 0); return true; }` | dst: void*, fmt: texture_format, x: uint32_t, y: uint32_t, w: uint32_t, h: uint32_t, mip_level: uint32_t = 0 ) override { if (!dst) return false; glBindTexture(m_gl_target, gl_type: m_texture_id); GLenum gl_format = gl_utils::to_gl_format(fmt); GLenum = gl_utils::to_gl_type(fmt); glGetTexImage(m_gl_target, static_cast<GLint>(mip_level): static_cast<GLint>(mip_level), gl_format: gl_format, gl_type: gl_type, m_gl_target: dst); glBindTexture(, 0: 0 | `bool` | GPU→CPU 纹理像素读回 |
| `GLenum gl_format = gl_utils::to_gl_format(fmt)` | fmt: fmt | `GLenum gl_format =` | 未提供说明 |
| `GLenum gl_type = gl_utils::to_gl_type(fmt)` | fmt: fmt | `GLenum gl_type =` | 未提供说明 |
| `glGetTexImage(m_gl_target, static_cast<GLint>(mip_level), gl_format, gl_type, dst)` | m_gl_target: m_gl_target, static_cast<GLint>(mip_level): static_cast<GLint>(mip_level), gl_format: gl_format, gl_type: gl_type, dst: dst | `构造` | 使用兼容性更好的 glGetTexImage（通过绑定纹理操作） |
| `void* get_native_handle() const override { return reinterpret_cast<void*>(static_cast<uintptr_t>(m_texture_id)); }` | ) const override { return reinterpret_cast<void*>(static_cast<uintptr_t>(m_texture_id): ) const override { return reinterpret_cast<void*>(static_cast<uintptr_t>(m_texture_id) | `void*` | 获取原生句柄（返回 OpenGL 纹理 ID） |
| `void generate_mipmaps() { glBindTexture(m_gl_target, m_texture_id); glGenerateMipmap(m_gl_target); glBindTexture(m_gl_target, 0); }` | m_gl_target: ) { glBindTexture(, m_gl_target: m_texture_id); glGenerateMipmap(m_gl_target); glBindTexture(, 0: 0 | `void` | 生成Mipmap |
| `glGenerateMipmap(m_gl_target)` | m_gl_target: m_gl_target | `构造` | 未提供说明 |
| `void bind(uint32_t unit) const { glActiveTexture(GL_TEXTURE0 + unit); glBindTexture(m_gl_target, m_texture_id); }` | m_gl_target: uint32_t unit) const { glActiveTexture(GL_TEXTURE0 + unit); glBindTexture(, m_texture_id: m_texture_id | `void` | 绑定到纹理单元 |
| `glActiveTexture(GL_TEXTURE0 + unit)` | unit: GL_TEXTURE0 + | `构造` | 未提供说明 |
| `void unbind(uint32_t unit) const { glActiveTexture(GL_TEXTURE0 + unit); glBindTexture(m_gl_target, 0); gl_bind_state_set(gl_bind_kind_texture, (uint64_t(m_gl_target) << 32) \| unit, 0); }` | m_gl_target: uint32_t unit) const { glActiveTexture(GL_TEXTURE0 + unit); glBindTexture(, gl_bind_kind_texture: 0); gl_bind_state_set(, (uint64_t(m_gl_target) << 32) \| unit, 0: (uint64_t(m_gl_target) << 32) \| unit, 0 | `void` | 解绑 ⚠️ 预防性登记（非缺陷修复）：本方法当前全仓**零生产调用者** —— 此处的镜像 登记是为满足 gl_bind_state.h 的不变式"所有经由本后端发出的绑定都登记到镜像" （规则③），而不是修复一个已发生的事故 |
| `gl_bind_state_set(gl_bind_kind_texture, (uint64_t(m_gl_target) << 32) \| unit, 0)` | gl_bind_kind_texture: gl_bind_kind_texture, (uint64_t(m_gl_target) << 32) \| unit, 0: (uint64_t(m_gl_target) << 32) \| unit, 0 | `构造` | 未提供说明 |
| `GLuint get_gl_texture() const { return m_texture_id; }` | 无 | `GLuint` | 获取OpenGL纹理ID |
| `GLenum get_gl_target() const { return m_gl_target; }` | 无 | `GLenum` | 获取OpenGL目标 |

### `gl_sampler`

继承关系：`public sampler`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~gl_sampler() override` | 无 | `析构` | 未提供说明 |
| `public: gl_sampler(filter_mode mag_filter, filter_mode min_filter, address_mode address_u, address_mode address_v, address_mode address_w, compare_op compare_op) : m_mag_filter(mag_filter), m_min_filter(min_filter), m_address_u(address_u), m_address_v(address_v), m_address_w(address_w), m_compare_op(compare_op), m_sampler_id(0) { glGenSamplers(1, &m_sampler_id); if (m_sampler_id == 0) { throw rhi_error("创建OpenGL采样器失败"); } glSamplerParameteri(m_sampler_id, GL_TEXTURE_MAG_FILTER, gl_utils::to_gl_filter(mag_filter)); glSamplerParameteri(m_sampler_id, GL_TEXTURE_MIN_FILTER, gl_utils::to_gl_filter(min_filter)); glSamplerParameteri(m_sampler_id, GL_TEXTURE_WRAP_S, gl_utils::to_gl_wrap(address_u)); glSamplerParameteri(m_sampler_id, GL_TEXTURE_WRAP_T, gl_utils::to_gl_wrap(address_v)); glSamplerParameteri(m_sampler_id, GL_TEXTURE_WRAP_R, gl_utils::to_gl_wrap(address_w)); if (compare_op != compare_op::never) { glSamplerParameteri(m_sampler_id, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE); glSamplerParameteri(m_sampler_id, GL_TEXTURE_COMPARE_FUNC, gl_utils::to_gl_compare_op(compare_op)); } print(MES::_log, "<OpenGL_Sampler> 创建采样器: ID=" + std::to_string(m_sampler_id)); }` | mag_filter: filter_mode, min_filter: filter_mode, address_u: address_mode, address_v: address_mode, address_w: address_mode, compare_op compare_op) : m_mag_filter(mag_filter), m_min_filter(min_filter), m_address_u(address_u), m_address_v(address_v), m_address_w(address_w), m_compare_op(compare_op), m_sampler_id(0) { glGenSamplers(1: compare_op compare_op) : m_mag_filter(mag_filter), m_min_filter(min_filter), m_address_u(address_u), m_address_v(address_v), m_address_w(address_w), m_compare_op(compare_op), m_sampler_id(0) { glGenSamplers(1, &m_sampler_id); if (m_sampler_id =: &m_sampler_id); if (m_sampler_id = = 0) { throw rhi_error("创建OpenGL采样器失败"); } glSamplerParameteri(m_sampler_id, GL_TEXTURE_MAG_FILTER: GL_TEXTURE_MAG_FILTER, m_sampler_id: gl_utils::to_gl_filter(mag_filter)); glSamplerParameteri(, GL_TEXTURE_MIN_FILTER: GL_TEXTURE_MIN_FILTER, m_sampler_id: gl_utils::to_gl_filter(min_filter)); glSamplerParameteri(, GL_TEXTURE_WRAP_S: GL_TEXTURE_WRAP_S, m_sampler_id: gl_utils::to_gl_wrap(address_u)); glSamplerParameteri(, GL_TEXTURE_WRAP_T: GL_TEXTURE_WRAP_T, m_sampler_id: gl_utils::to_gl_wrap(address_v)); glSamplerParameteri(, GL_TEXTURE_WRAP_R: GL_TEXTURE_WRAP_R, gl_utils::to_gl_wrap(address_w)); if (compare_op !: gl_utils::to_gl_wrap(address_w)); if (compare_op ! = compare_op::never) { glSamplerParameteri(m_sampler_id, GL_TEXTURE_COMPARE_MODE: GL_TEXTURE_COMPARE_MODE, m_sampler_id: GL_COMPARE_REF_TO_TEXTURE); glSamplerParameteri(, GL_TEXTURE_COMPARE_FUNC: GL_TEXTURE_COMPARE_FUNC, _log: gl_utils::to_gl_compare_op(compare_op)); } print(MES::, ID: "<OpenGL_Sampler> 创建采样器: = " + std::to_string(m_sampler_id) | `public:` | 未提供说明 |
| `glGenSamplers(1, &m_sampler_id)` | 1: 1, m_sampler_id: & | `构造` | 未提供说明 |
| `throw rhi_error("创建OpenGL采样器失败")` | "创建OpenGL采样器失败": "创建OpenGL采样器失败" | `throw` | 未提供说明 |
| `glSamplerParameteri(m_sampler_id, GL_TEXTURE_MAG_FILTER, gl_utils::to_gl_filter(mag_filter))` | m_sampler_id: m_sampler_id, GL_TEXTURE_MAG_FILTER: GL_TEXTURE_MAG_FILTER, gl_utils::to_gl_filter(mag_filter): gl_utils::to_gl_filter(mag_filter) | `构造` | 设置采样器参数 |
| `glSamplerParameteri(m_sampler_id, GL_TEXTURE_MIN_FILTER, gl_utils::to_gl_filter(min_filter))` | m_sampler_id: m_sampler_id, GL_TEXTURE_MIN_FILTER: GL_TEXTURE_MIN_FILTER, gl_utils::to_gl_filter(min_filter): gl_utils::to_gl_filter(min_filter) | `构造` | 未提供说明 |
| `glSamplerParameteri(m_sampler_id, GL_TEXTURE_WRAP_S, gl_utils::to_gl_wrap(address_u))` | m_sampler_id: m_sampler_id, GL_TEXTURE_WRAP_S: GL_TEXTURE_WRAP_S, gl_utils::to_gl_wrap(address_u): gl_utils::to_gl_wrap(address_u) | `构造` | 未提供说明 |
| `glSamplerParameteri(m_sampler_id, GL_TEXTURE_WRAP_T, gl_utils::to_gl_wrap(address_v))` | m_sampler_id: m_sampler_id, GL_TEXTURE_WRAP_T: GL_TEXTURE_WRAP_T, gl_utils::to_gl_wrap(address_v): gl_utils::to_gl_wrap(address_v) | `构造` | 未提供说明 |
| `glSamplerParameteri(m_sampler_id, GL_TEXTURE_WRAP_R, gl_utils::to_gl_wrap(address_w))` | m_sampler_id: m_sampler_id, GL_TEXTURE_WRAP_R: GL_TEXTURE_WRAP_R, gl_utils::to_gl_wrap(address_w): gl_utils::to_gl_wrap(address_w) | `构造` | 未提供说明 |
| `glSamplerParameteri(m_sampler_id, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE)` | m_sampler_id: m_sampler_id, GL_TEXTURE_COMPARE_MODE: GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE: GL_COMPARE_REF_TO_TEXTURE | `构造` | 未提供说明 |
| `glSamplerParameteri(m_sampler_id, GL_TEXTURE_COMPARE_FUNC, gl_utils::to_gl_compare_op(compare_op))` | m_sampler_id: m_sampler_id, GL_TEXTURE_COMPARE_FUNC: GL_TEXTURE_COMPARE_FUNC, gl_utils::to_gl_compare_op(compare_op): gl_utils::to_gl_compare_op(compare_op) | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Sampler> 创建采样器: ID=" + std::to_string(m_sampler_id))` | _log: MES::, ID: "<OpenGL_Sampler> 创建采样器: = " + std::to_string(m_sampler_id) | `构造` | 未提供说明 |
| `gl_bind_state_erase_handle(m_sampler_id)` | m_sampler_id: m_sampler_id | `构造` | 同 ~gl_buffer：glDeleteSamplers 解除该采样器在所有采样器单元的绑定， 句柄可能被后续 glGenSamplers 复用，故按句柄清除镜像条目 |
| `glDeleteSamplers(1, &m_sampler_id)` | 1: 1, m_sampler_id: & | `构造` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Sampler> 销毁采样器: ID=" + std::to_string(m_sampler_id))` | _log: MES::, ID: "<OpenGL_Sampler> 销毁采样器: = " + std::to_string(m_sampler_id) | `构造` | 未提供说明 |
| `void bind(uint32_t unit) const { glBindSampler(unit, m_sampler_id); }` | unit: uint32_t unit) const { glBindSampler(, m_sampler_id: m_sampler_id | `void` | 绑定到纹理单元 |
| `glBindSampler(unit, m_sampler_id)` | unit: unit, m_sampler_id: m_sampler_id | `构造` | 未提供说明 |
| `void unbind(uint32_t unit) const { glBindSampler(unit, 0); gl_bind_state_set(gl_bind_kind_sampler, unit, 0); }` | unit: uint32_t unit) const { glBindSampler(, gl_bind_kind_sampler: 0); gl_bind_state_set(, unit: unit, 0: 0 | `void` | 解绑 ⚠️ 预防性登记（非缺陷修复）：本方法当前全仓**零生产调用者**，理由同 gl_texture::unbind —— 只为满足"所有经由本后端发出的绑定都登记到镜像" |
| `glBindSampler(unit, 0)` | unit: unit, 0: 0 | `构造` | 未提供说明 |
| `gl_bind_state_set(gl_bind_kind_sampler, unit, 0)` | gl_bind_kind_sampler: gl_bind_kind_sampler, unit: unit, 0: 0 | `构造` | 未提供说明 |
| `GLuint get_gl_sampler() const { return m_sampler_id; }` | 无 | `GLuint` | 获取OpenGL采样器ID |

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

