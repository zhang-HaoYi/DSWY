# command_bridge

> 模块文件：`include/rhi/webui/bridge/command_bridge.h`（声明） / 无独立 `.cpp`
> 职责：定义 command_bridge 等接口。
> 交叉链接：[rhi 分支总览](../../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/webui/bridge/command_bridge.h` 的职责是：定义 command_bridge 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `command_bridge` | command_bridge.h * @brief 命令桥接层 * * 将 C++ RHI 命令翻译为 WebGL JSON 命令 | 具体后端或调用方按接口使用 |

设计要点：

- `command_bridge`：command_bridge.h * @brief 命令桥接层 * * 将 C++ RHI 命令翻译为 WebGL JSON 命令

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/webui/bridge/command_bridge.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../core/webui_types.h` | 由源码声明引入 |
| `#include` | `nlohmann/json.hpp` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `cstdint` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class command_bridge`

command_bridge.h * @brief 命令桥接层 * * 将 C++ RHI 命令翻译为 WebGL JSON 命令

无公开字段。

## 4. API 参考

### `command_bridge`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `inline json translate_buffer_delete(uint32_t id)` | id: uint32_t | `json` | 未提供说明 |
| `inline json translate_buffer_bind(uint32_t id, const std::string& target)` | id: uint32_t, target: const std::string& | `json` | 未提供说明 |
| `inline json translate_buffer_data(uint32_t id, const std::string& target, const std::vector<uint8_t>& data, const std::string& usage)` | id: uint32_t, target: const std::string&, data: const std::vector<uint8_t>&, usage: const std::string& | `json` | 未提供说明 |
| `inline json translate_buffer_sub_data(uint32_t id, const std::string& target, size_t offset, const std::vector<uint8_t>& data)` | id: uint32_t, target: const std::string&, offset: size_t, data: const std::vector<uint8_t>& | `json` | 未提供说明 |
| `inline json translate_texture_create(uint32_t id, int width, int height, const std::string& format)` | id: uint32_t, width: int, height: int, format: const std::string& | `json` | 纹理命令 |
| `inline json translate_texture_delete(uint32_t id)` | id: uint32_t | `json` | 未提供说明 |
| `inline json translate_texture_bind(uint32_t id, const std::string& target)` | id: uint32_t, target: const std::string& | `json` | 未提供说明 |
| `inline json translate_tex_image_2d(uint32_t id, const std::string& target, int level, const std::string& internal_format, int width, int height, const std::string& format, const std::string& type, const std::vector<uint8_t>& data)` | id: uint32_t, target: const std::string&, level: int, internal_format: const std::string&, width: int, height: int, format: const std::string&, type: const std::string&, data: const std::vector<uint8_t>& | `json` | 未提供说明 |
| `inline json translate_tex_sub_image_2d(uint32_t id, const std::string& target, int level, int xoffset, int yoffset, int width, int height, const std::string& format, const std::string& type, const std::vector<uint8_t>& data)` | id: uint32_t, target: const std::string&, level: int, xoffset: int, yoffset: int, width: int, height: int, format: const std::string&, type: const std::string&, data: const std::vector<uint8_t>& | `json` | 未提供说明 |
| `inline json translate_shader_create(uint32_t id, const std::string& type)` | id: uint32_t, type: const std::string& | `json` | 着色器命令 |
| `inline json translate_shader_delete(uint32_t id)` | id: uint32_t | `json` | 未提供说明 |
| `inline json translate_shader_source(uint32_t id, const std::string& source)` | id: uint32_t, source: const std::string& | `json` | 未提供说明 |
| `inline json translate_shader_compile(uint32_t id)` | id: uint32_t | `json` | 未提供说明 |
| `inline json translate_program_create(uint32_t id)` | id: uint32_t | `json` | 程序命令 |
| `inline json translate_program_delete(uint32_t id)` | id: uint32_t | `json` | 未提供说明 |
| `inline json translate_program_attach_shader(uint32_t program_id, uint32_t shader_id)` | program_id: uint32_t, shader_id: uint32_t | `json` | 未提供说明 |
| `inline json translate_program_link(uint32_t id)` | id: uint32_t | `json` | 未提供说明 |
| `inline json translate_program_use(uint32_t id)` | id: uint32_t | `json` | 未提供说明 |
| `inline json translate_uniform_location(uint32_t program_id, const std::string& name)` | program_id: uint32_t, name: const std::string& | `json` | Uniform 命令 |
| `inline json translate_uniform_1f(uint32_t location, float v0)` | location: uint32_t, v0: float | `json` | 未提供说明 |
| `inline json translate_uniform_2f(uint32_t location, float v0, float v1)` | location: uint32_t, v0: float, v1: float | `json` | 未提供说明 |
| `inline json translate_uniform_3f(uint32_t location, float v0, float v1, float v2)` | location: uint32_t, v0: float, v1: float, v2: float | `json` | 未提供说明 |
| `inline json translate_uniform_4f(uint32_t location, float v0, float v1, float v2, float v3)` | location: uint32_t, v0: float, v1: float, v2: float, v3: float | `json` | 未提供说明 |
| `inline json translate_uniform_1i(uint32_t location, int v0)` | location: uint32_t, v0: int | `json` | 未提供说明 |
| `inline json translate_uniform_matrix_3fv(uint32_t location, const std::vector<float>& matrix, bool transpose = false)` | location: uint32_t, matrix: const std::vector<float>&, transpose: bool = false | `json` | 未提供说明 |
| `inline json translate_uniform_matrix_4fv(uint32_t location, const std::vector<float>& matrix, bool transpose = false)` | location: uint32_t, matrix: const std::vector<float>&, transpose: bool = false | `json` | 未提供说明 |
| `inline json translate_vertex_array_create(uint32_t id)` | id: uint32_t | `json` | 顶点数组命令 |
| `inline json translate_vertex_array_delete(uint32_t id)` | id: uint32_t | `json` | 未提供说明 |
| `inline json translate_vertex_array_bind(uint32_t id)` | id: uint32_t | `json` | 未提供说明 |
| `inline json translate_vertex_attrib_pointer(uint32_t index, int size, const std::string& type, bool normalized, int stride, int offset)` | index: uint32_t, size: int, type: const std::string&, normalized: bool, stride: int, offset: int | `json` | 未提供说明 |
| `inline json translate_draw_arrays(const std::string& mode, int first, int count)` | mode: const std::string&, first: int, count: int | `json` | 绘制命令 |
| `inline json translate_draw_elements(const std::string& mode, int count, const std::string& type, int offset)` | mode: const std::string&, count: int, type: const std::string&, offset: int | `json` | 未提供说明 |
| `inline json translate_draw_arrays_instanced(const std::string& mode, int first, int count, int instance_count)` | mode: const std::string&, first: int, count: int, instance_count: int | `json` | 未提供说明 |
| `inline json translate_draw_elements_instanced(const std::string& mode, int count, const std::string& type, int offset, int instance_count)` | mode: const std::string&, count: int, type: const std::string&, offset: int, instance_count: int | `json` | 未提供说明 |
| `inline json translate_enable(const std::string& capability)` | capability: const std::string& | `json` | 状态命令 |
| `inline json translate_disable(const std::string& capability)` | capability: const std::string& | `json` | 未提供说明 |
| `inline json translate_viewport(int x, int y, int width, int height)` | x: int, y: int, width: int, height: int | `json` | 未提供说明 |
| `inline json translate_clear_color(float r, float g, float b, float a)` | r: float, g: float, b: float, a: float | `json` | 未提供说明 |
| `inline json translate_clear(const std::string& mask)` | mask: const std::string& | `json` | 未提供说明 |
| `inline json translate_blend_func(const std::string& sfactor, const std::string& dfactor)` | sfactor: const std::string&, dfactor: const std::string& | `json` | 未提供说明 |
| `inline json translate_depth_func(const std::string& func)` | func: const std::string& | `json` | 未提供说明 |
| `inline json translate_framebuffer_create(uint32_t id)` | id: uint32_t | `json` | 帧缓冲命令 |
| `inline json translate_framebuffer_delete(uint32_t id)` | id: uint32_t | `json` | 未提供说明 |
| `inline json translate_framebuffer_bind(uint32_t id)` | id: uint32_t | `json` | 未提供说明 |
| `inline json translate_framebuffer_texture_2d(uint32_t target, uint32_t attachment, uint32_t texture_target, uint32_t texture_id, int level)` | target: uint32_t, attachment: uint32_t, texture_target: uint32_t, texture_id: uint32_t, level: int | `json` | 未提供说明 |
| `inline json translate_finish()` | 无 | `json` | 同步命令 |
| `inline json translate_flush()` | 无 | `json` | 未提供说明 |
| `public: inline json translate_buffer_create(uint32_t id, size_t size, const std::string& target, const std::string& usage)` | id: uint32_t, size: size_t, target: const std::string&, usage: const std::string& | `public: inline json` | 缓冲区命令 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `json command_bridge::translate_buffer_create(uint32_t id, size_t size, const std::string& target, const std::string& usage)` | id: uint32_t, size: size_t, target: const std::string&, usage: const std::string& | `json` | 命令桥接层 |
| `json command_bridge::translate_buffer_delete(uint32_t id)` | id: uint32_t | `json` | 命令桥接层 |
| `json command_bridge::translate_buffer_bind(uint32_t id, const std::string& target)` | id: uint32_t, target: const std::string& | `json` | 命令桥接层 |
| `json command_bridge::translate_buffer_data(uint32_t id, const std::string& target, const std::vector<uint8_t>& data, const std::string& usage)` | id: uint32_t, target: const std::string&, data: const std::vector<uint8_t>&, usage: const std::string& | `json` | 命令桥接层 |
| `json command_bridge::translate_buffer_sub_data(uint32_t id, const std::string& target, size_t offset, const std::vector<uint8_t>& data)` | id: uint32_t, target: const std::string&, offset: size_t, data: const std::vector<uint8_t>& | `json` | 命令桥接层 |
| `json command_bridge::translate_texture_create(uint32_t id, int width, int height, const std::string& format)` | id: uint32_t, width: int, height: int, format: const std::string& | `json` | 命令桥接层 |
| `json command_bridge::translate_texture_delete(uint32_t id)` | id: uint32_t | `json` | 命令桥接层 |
| `json command_bridge::translate_texture_bind(uint32_t id, const std::string& target)` | id: uint32_t, target: const std::string& | `json` | 命令桥接层 |
| `json command_bridge::translate_tex_image_2d(uint32_t id, const std::string& target, int level, const std::string& internal_format, int width, int height, const std::string& format, const std::string& type, const std::vector<uint8_t>& data)` | id: uint32_t, target: const std::string&, level: int, internal_format: const std::string&, width: int, height: int, format: const std::string&, type: const std::string&, data: const std::vector<uint8_t>& | `json` | 命令桥接层 |
| `json command_bridge::translate_tex_sub_image_2d(uint32_t id, const std::string& target, int level, int xoffset, int yoffset, int width, int height, const std::string& format, const std::string& type, const std::vector<uint8_t>& data)` | id: uint32_t, target: const std::string&, level: int, xoffset: int, yoffset: int, width: int, height: int, format: const std::string&, type: const std::string&, data: const std::vector<uint8_t>& | `json` | 命令桥接层 |
| `json command_bridge::translate_shader_create(uint32_t id, const std::string& type)` | id: uint32_t, type: const std::string& | `json` | 命令桥接层 |
| `json command_bridge::translate_shader_delete(uint32_t id)` | id: uint32_t | `json` | 命令桥接层 |
| `json command_bridge::translate_shader_source(uint32_t id, const std::string& source)` | id: uint32_t, source: const std::string& | `json` | 命令桥接层 |
| `json command_bridge::translate_shader_compile(uint32_t id)` | id: uint32_t | `json` | 命令桥接层 |
| `json command_bridge::translate_program_create(uint32_t id)` | id: uint32_t | `json` | 命令桥接层 |
| `json command_bridge::translate_program_delete(uint32_t id)` | id: uint32_t | `json` | 命令桥接层 |
| `json command_bridge::translate_program_attach_shader(uint32_t program_id, uint32_t shader_id)` | program_id: uint32_t, shader_id: uint32_t | `json` | 命令桥接层 |
| `json command_bridge::translate_program_link(uint32_t id)` | id: uint32_t | `json` | 命令桥接层 |
| `json command_bridge::translate_program_use(uint32_t id)` | id: uint32_t | `json` | 命令桥接层 |
| `json command_bridge::translate_uniform_location(uint32_t program_id, const std::string& name)` | program_id: uint32_t, name: const std::string& | `json` | 命令桥接层 |
| `json command_bridge::translate_uniform_1f(uint32_t location, float v0)` | location: uint32_t, v0: float | `json` | 命令桥接层 |
| `json command_bridge::translate_uniform_2f(uint32_t location, float v0, float v1)` | location: uint32_t, v0: float, v1: float | `json` | 命令桥接层 |
| `json command_bridge::translate_uniform_3f(uint32_t location, float v0, float v1, float v2)` | location: uint32_t, v0: float, v1: float, v2: float | `json` | 命令桥接层 |
| `json command_bridge::translate_uniform_4f(uint32_t location, float v0, float v1, float v2, float v3)` | location: uint32_t, v0: float, v1: float, v2: float, v3: float | `json` | 命令桥接层 |
| `json command_bridge::translate_uniform_1i(uint32_t location, int v0)` | location: uint32_t, v0: int | `json` | 命令桥接层 |
| `json command_bridge::translate_uniform_matrix_3fv(uint32_t location, const std::vector<float>& matrix, bool transpose)` | location: uint32_t, matrix: const std::vector<float>&, transpose: bool | `json` | 命令桥接层 |
| `json command_bridge::translate_uniform_matrix_4fv(uint32_t location, const std::vector<float>& matrix, bool transpose)` | location: uint32_t, matrix: const std::vector<float>&, transpose: bool | `json` | 命令桥接层 |
| `json command_bridge::translate_vertex_array_create(uint32_t id)` | id: uint32_t | `json` | 命令桥接层 |
| `json command_bridge::translate_vertex_array_delete(uint32_t id)` | id: uint32_t | `json` | 命令桥接层 |
| `json command_bridge::translate_vertex_array_bind(uint32_t id)` | id: uint32_t | `json` | 命令桥接层 |
| `json command_bridge::translate_vertex_attrib_pointer(uint32_t index, int size, const std::string& type, bool normalized, int stride, int offset)` | index: uint32_t, size: int, type: const std::string&, normalized: bool, stride: int, offset: int | `json` | 命令桥接层 |
| `json command_bridge::translate_draw_arrays(const std::string& mode, int first, int count)` | mode: const std::string&, first: int, count: int | `json` | 命令桥接层 |
| `json command_bridge::translate_draw_elements(const std::string& mode, int count, const std::string& type, int offset)` | mode: const std::string&, count: int, type: const std::string&, offset: int | `json` | 命令桥接层 |
| `json command_bridge::translate_draw_arrays_instanced(const std::string& mode, int first, int count, int instance_count)` | mode: const std::string&, first: int, count: int, instance_count: int | `json` | 命令桥接层 |
| `json command_bridge::translate_draw_elements_instanced(const std::string& mode, int count, const std::string& type, int offset, int instance_count)` | mode: const std::string&, count: int, type: const std::string&, offset: int, instance_count: int | `json` | 命令桥接层 |
| `json command_bridge::translate_enable(const std::string& capability)` | capability: const std::string& | `json` | 命令桥接层 |
| `json command_bridge::translate_disable(const std::string& capability)` | capability: const std::string& | `json` | 命令桥接层 |
| `json command_bridge::translate_viewport(int x, int y, int width, int height)` | x: int, y: int, width: int, height: int | `json` | 命令桥接层 |
| `json command_bridge::translate_clear_color(float r, float g, float b, float a)` | r: float, g: float, b: float, a: float | `json` | 命令桥接层 |
| `json command_bridge::translate_clear(const std::string& mask)` | mask: const std::string& | `json` | 命令桥接层 |
| `json command_bridge::translate_blend_func(const std::string& sfactor, const std::string& dfactor)` | sfactor: const std::string&, dfactor: const std::string& | `json` | 命令桥接层 |
| `json command_bridge::translate_depth_func(const std::string& func)` | func: const std::string& | `json` | 命令桥接层 |
| `json command_bridge::translate_framebuffer_create(uint32_t id)` | id: uint32_t | `json` | 命令桥接层 |
| `json command_bridge::translate_framebuffer_delete(uint32_t id)` | id: uint32_t | `json` | 命令桥接层 |
| `json command_bridge::translate_framebuffer_bind(uint32_t id)` | id: uint32_t | `json` | 命令桥接层 |
| `json command_bridge::translate_framebuffer_texture_2d(uint32_t target, uint32_t attachment, uint32_t texture_target, uint32_t texture_id, int level)` | target: uint32_t, attachment: uint32_t, texture_target: uint32_t, texture_id: uint32_t, level: int | `json` | 命令桥接层 |
| `json command_bridge::translate_finish()` | 无 | `json` | 命令桥接层 |
| `json command_bridge::translate_flush()` | 无 | `json` | 命令桥接层 |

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

