# web_rhi_bridge

> 模块文件：`include/rhi/webui/web_rhi_bridge.h`（声明） / `src/rhi/web_rhi_bridge.cpp`
> 职责：定义 WebRHIResource、WebRHIBridge 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/webui/web_rhi_bridge.h` 的职责是：定义 WebRHIResource、WebRHIBridge 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `WebRHIResource` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `WebRHIBridge` | 类型定义与接口 | 具体后端或调用方按接口使用 |

设计要点：


## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/webui/web_rhi_bridge.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../types.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `nlohmann/json.hpp` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `map` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `functional` | 由源码声明引入 |

实现文件：

- `src/rhi/web_rhi_bridge.cpp`

链接目标：`mylib_rhi`。

## 3. 类型定义

### `WebRHICommand`

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `None` | `0` | 未提供说明 |
| `Initialize` | `隐式递增` | 未提供说明 |
| `CreateBuffer` | `隐式递增` | 未提供说明 |
| `CreateTexture` | `隐式递增` | 未提供说明 |
| `CreateShader` | `隐式递增` | 未提供说明 |
| `CreatePipeline` | `隐式递增` | 未提供说明 |
| `CreateVertexArray` | `隐式递增` | 未提供说明 |
| `DeleteBuffer` | `隐式递增` | 未提供说明 |
| `DeleteTexture` | `隐式递增` | 未提供说明 |
| `DeleteShader` | `隐式递增` | 未提供说明 |
| `DeletePipeline` | `隐式递增` | 未提供说明 |
| `DeleteVertexArray` | `隐式递增` | 未提供说明 |
| `BindBuffer` | `隐式递增` | 未提供说明 |
| `BindTexture` | `隐式递增` | 未提供说明 |
| `BindPipeline` | `隐式递增` | 未提供说明 |
| `BindVertexArray` | `隐式递增` | 未提供说明 |
| `BufferData` | `隐式递增` | 未提供说明 |
| `BufferSubData` | `隐式递增` | 未提供说明 |
| `TexImage2D` | `隐式递增` | 未提供说明 |
| `TexSubImage2D` | `隐式递增` | 未提供说明 |
| `Uniform1f` | `隐式递增` | 未提供说明 |
| `Uniform2f` | `隐式递增` | 未提供说明 |
| `Uniform3f` | `隐式递增` | 未提供说明 |
| `Uniform4f` | `隐式递增` | 未提供说明 |
| `Uniform1i` | `隐式递增` | 未提供说明 |
| `Uniform2i` | `隐式递增` | 未提供说明 |
| `Uniform3i` | `隐式递增` | 未提供说明 |
| `Uniform4i` | `隐式递增` | 未提供说明 |
| `UniformMatrix3fv` | `隐式递增` | 未提供说明 |
| `UniformMatrix4fv` | `隐式递增` | 未提供说明 |
| `Viewport` | `隐式递增` | 未提供说明 |
| `ClearColor` | `隐式递增` | 未提供说明 |
| `Clear` | `隐式递增` | 未提供说明 |
| `DrawArrays` | `隐式递增` | 未提供说明 |
| `DrawElements` | `隐式递增` | 未提供说明 |
| `DrawArraysInstanced` | `隐式递增` | 未提供说明 |
| `DrawElementsInstanced` | `隐式递增` | 未提供说明 |
| `Enable` | `隐式递增` | 未提供说明 |
| `Disable` | `隐式递增` | 未提供说明 |
| `BlendFunc` | `隐式递增` | 未提供说明 |
| `DepthFunc` | `隐式递增` | 未提供说明 |
| `CullFace` | `隐式递增` | 未提供说明 |
| `FrontFace` | `隐式递增` | 未提供说明 |
| `PolygonMode` | `隐式递增` | 未提供说明 |
| `ReadPixels` | `隐式递增` | 未提供说明 |
| `GetError` | `隐式递增` | 未提供说明 |
| `Finish` | `隐式递增` | 未提供说明 |

### `struct WebRHIResource`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `id` | `uint32_t` | `见定义` | 未提供说明 |
| `type` | `std::string` | `见定义` | 未提供说明 |
| `properties` | `json` | `见定义` | 未提供说明 |

### `class WebRHIBridge`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `resources_` | `std::map<uint32_t, WebRHIResource>` | `见定义` | 未提供说明 |
| `next_resource_id_` | `uint32_t` | `见定义` | 未提供说明 |
| `resources_mutex_` | `mutable std::mutex` | `见定义` | 未提供说明 |

## 4. API 参考

### `WebRHIBridge`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `WebRHIBridge()` | 无 | `构造` | 未提供说明 |
| `~WebRHIBridge()` | 无 | `析构` | 未提供说明 |
| `void set_command_callback(CommandCallback callback)` | callback: CommandCallback | `void` | 未提供说明 |
| `json create_initialize_command(int width, int height)` | width: int, height: int | `json` | 未提供说明 |
| `json create_buffer_command(uint32_t buffer_id, const std::string& target, size_t size, const std::string& usage)` | buffer_id: uint32_t, target: const std::string&, size: size_t, usage: const std::string& | `json` | 未提供说明 |
| `json create_texture_command(uint32_t texture_id, const std::string& target, int width, int height, const std::string& format, const std::string& internal_format, const std::string& type)` | texture_id: uint32_t, target: const std::string&, width: int, height: int, format: const std::string&, internal_format: const std::string&, type: const std::string& | `json` | 未提供说明 |
| `json create_shader_command(uint32_t shader_id, const std::string& type, const std::string& source)` | shader_id: uint32_t, type: const std::string&, source: const std::string& | `json` | 未提供说明 |
| `json create_program_command(uint32_t program_id, uint32_t vertex_shader_id, uint32_t fragment_shader_id)` | program_id: uint32_t, vertex_shader_id: uint32_t, fragment_shader_id: uint32_t | `json` | 未提供说明 |
| `json create_vertex_array_command(uint32_t vao_id)` | vao_id: uint32_t | `json` | 未提供说明 |
| `json create_vertex_attribute_command(uint32_t vao_id, uint32_t index, int size, const std::string& type, bool normalized, int stride, int offset)` | vao_id: uint32_t, index: uint32_t, size: int, type: const std::string&, normalized: bool, stride: int, offset: int | `json` | 未提供说明 |
| `json bind_buffer_command(uint32_t buffer_id, const std::string& target)` | buffer_id: uint32_t, target: const std::string& | `json` | 未提供说明 |
| `json bind_texture_command(uint32_t texture_id, const std::string& target)` | texture_id: uint32_t, target: const std::string& | `json` | 未提供说明 |
| `json bind_vertex_array_command(uint32_t vao_id)` | vao_id: uint32_t | `json` | 未提供说明 |
| `json use_program_command(uint32_t program_id)` | program_id: uint32_t | `json` | 未提供说明 |
| `json buffer_data_command(uint32_t buffer_id, const std::string& target, const std::vector<uint8_t>& data, const std::string& usage)` | buffer_id: uint32_t, target: const std::string&, data: const std::vector<uint8_t>&, usage: const std::string& | `json` | 未提供说明 |
| `json buffer_sub_data_command(uint32_t buffer_id, const std::string& target, int offset, const std::vector<uint8_t>& data)` | buffer_id: uint32_t, target: const std::string&, offset: int, data: const std::vector<uint8_t>& | `json` | 未提供说明 |
| `json tex_image_2d_command(uint32_t texture_id, const std::string& target, int level, const std::string& internal_format, int width, int height, const std::string& format, const std::string& type, const std::vector<uint8_t>& data)` | texture_id: uint32_t, target: const std::string&, level: int, internal_format: const std::string&, width: int, height: int, format: const std::string&, type: const std::string&, data: const std::vector<uint8_t>& | `json` | 未提供说明 |
| `json tex_sub_image_2d_command(uint32_t texture_id, const std::string& target, int level, int xoffset, int yoffset, int width, int height, const std::string& format, const std::string& type, const std::vector<uint8_t>& data)` | texture_id: uint32_t, target: const std::string&, level: int, xoffset: int, yoffset: int, width: int, height: int, format: const std::string&, type: const std::string&, data: const std::vector<uint8_t>& | `json` | 未提供说明 |
| `json uniform_command(uint32_t program_id, const std::string& name, const json& value)` | program_id: uint32_t, name: const std::string&, value: const json& | `json` | 未提供说明 |
| `json uniform_matrix_command(uint32_t program_id, const std::string& name, const std::vector<float>& matrix, bool transpose = false)` | program_id: uint32_t, name: const std::string&, matrix: const std::vector<float>&, transpose: bool = false | `json` | 未提供说明 |
| `json viewport_command(int x, int y, int width, int height)` | x: int, y: int, width: int, height: int | `json` | 未提供说明 |
| `json clear_color_command(float r, float g, float b, float a)` | r: float, g: float, b: float, a: float | `json` | 未提供说明 |
| `json clear_command(const std::string& mask)` | mask: const std::string& | `json` | 未提供说明 |
| `json draw_arrays_command(const std::string& mode, int first, int count)` | mode: const std::string&, first: int, count: int | `json` | 未提供说明 |
| `json draw_elements_command(const std::string& mode, int count, const std::string& type, int offset)` | mode: const std::string&, count: int, type: const std::string&, offset: int | `json` | 未提供说明 |
| `json draw_arrays_instanced_command(const std::string& mode, int first, int count, int instance_count)` | mode: const std::string&, first: int, count: int, instance_count: int | `json` | 未提供说明 |
| `json draw_elements_instanced_command(const std::string& mode, int count, const std::string& type, int offset, int instance_count)` | mode: const std::string&, count: int, type: const std::string&, offset: int, instance_count: int | `json` | 未提供说明 |
| `json enable_command(const std::string& capability)` | capability: const std::string& | `json` | 未提供说明 |
| `json disable_command(const std::string& capability)` | capability: const std::string& | `json` | 未提供说明 |
| `json blend_func_command(const std::string& sfactor, const std::string& dfactor)` | sfactor: const std::string&, dfactor: const std::string& | `json` | 未提供说明 |
| `json depth_func_command(const std::string& func)` | func: const std::string& | `json` | 未提供说明 |
| `json cull_face_command(const std::string& mode)` | mode: const std::string& | `json` | 未提供说明 |
| `json front_face_command(const std::string& mode)` | mode: const std::string& | `json` | 未提供说明 |
| `json polygon_mode_command(const std::string& face, const std::string& mode)` | face: const std::string&, mode: const std::string& | `json` | 未提供说明 |
| `json read_pixels_command(int x, int y, int width, int height, const std::string& format, const std::string& type)` | x: int, y: int, width: int, height: int, format: const std::string&, type: const std::string& | `json` | 未提供说明 |
| `json finish_command()` | 无 | `json` | 未提供说明 |
| `void send_command(const json& command)` | command: const json& | `void` | 未提供说明 |
| `uint32_t generate_resource_id()` | 无 | `uint32_t` | 未提供说明 |
| `void register_resource(uint32_t id, const std::string& type, const json& properties = json())` | id: uint32_t, type: const std::string&, properties: const json& = json() | `void` | 未提供说明 |
| `void unregister_resource(uint32_t id)` | id: uint32_t | `void` | 未提供说明 |
| `WebRHIResource get_resource(uint32_t id) const` | id: uint32_t | `WebRHIResource` | 未提供说明 |
| `std::string rhi_to_webgl_primitive_topology(primitive_topology topology)` | topology: primitive_topology | `std::string` | 未提供说明 |
| `std::string rhi_to_webgl_blend_factor(blend_factor factor)` | factor: blend_factor | `std::string` | 未提供说明 |
| `std::string rhi_to_webgl_blend_op(blend_op op)` | op: blend_op | `std::string` | 未提供说明 |
| `std::string rhi_to_webgl_compare_op(compare_op op)` | op: compare_op | `std::string` | 未提供说明 |
| `std::string rhi_to_webgl_cull_mode(cull_mode mode)` | mode: cull_mode | `std::string` | 未提供说明 |
| `std::string rhi_to_webgl_front_face(front_face face)` | face: front_face | `std::string` | 未提供说明 |
| `std::string rhi_to_webgl_polygon_mode(polygon_mode mode)` | mode: polygon_mode | `std::string` | 未提供说明 |
| `std::string rhi_to_webgl_texture_format(texture_format format)` | format: texture_format | `std::string` | 未提供说明 |
| `std::string rhi_to_webgl_vertex_format(vertex_format format)` | format: vertex_format | `std::string` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `WebRHIBridge::WebRHIBridge() : next_resource_id_(1)` | ) : next_resource_id_(1: ) : next_resource_id_(1 | `构造` | 未提供说明 |
| `WebRHIBridge::~WebRHIBridge()` | 无 | `WebRHIBridge::~` | 未提供说明 |
| `void WebRHIBridge::set_command_callback(CommandCallback callback)` | callback: CommandCallback | `void` | 未提供说明 |
| `json WebRHIBridge::uniform_matrix_command(uint32_t program_id, const std::string& name, const std::vector<float>& matrix, bool transpose)` | program_id: uint32_t, name: const std::string&, matrix: const std::vector<float>&, transpose: bool | `json` | 未提供说明 |
| `void WebRHIBridge::send_command(const json& command)` | command: const json& | `void` | 未提供说明 |
| `uint32_t WebRHIBridge::generate_resource_id()` | 无 | `uint32_t` | 未提供说明 |
| `void WebRHIBridge::register_resource(uint32_t id, const std::string& type, const json& properties)` | id: uint32_t, type: const std::string&, properties: const json& | `void` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(resources_mutex_)` | resources_mutex_: resources_mutex_ | `std::lock_guard<std::mutex>` | 未提供说明 |
| `void WebRHIBridge::unregister_resource(uint32_t id)` | id: uint32_t | `void` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(resources_mutex_)` | resources_mutex_: resources_mutex_ | `std::lock_guard<std::mutex>` | 未提供说明 |
| `WebRHIResource WebRHIBridge::get_resource(uint32_t id)` | id: uint32_t | `WebRHIResource` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(resources_mutex_)` | resources_mutex_: resources_mutex_ | `std::lock_guard<std::mutex>` | 未提供说明 |

## 5. 行为详解

实现路径：

- `src/rhi/web_rhi_bridge.cpp`

实现函数清单：

| 函数 | 返回 | 实现文件 |
|---|---|---|
| `json WebRHIBridge::create_initialize_command(int width, int height)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::create_buffer_command(uint32_t buffer_id, const std::string& target, size_t size, const std::string& usage)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::create_texture_command(uint32_t texture_id, const std::string& target, int width, int height, const std::string& format, const std::string& internal_format, const std::string& type)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::create_shader_command(uint32_t shader_id, const std::string& type, const std::string& source)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::create_program_command(uint32_t program_id, uint32_t vertex_shader_id, uint32_t fragment_shader_id)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::create_vertex_array_command(uint32_t vao_id)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::create_vertex_attribute_command(uint32_t vao_id, uint32_t index, int size, const std::string& type, bool normalized, int stride, int offset)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::bind_buffer_command(uint32_t buffer_id, const std::string& target)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::bind_texture_command(uint32_t texture_id, const std::string& target)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::bind_vertex_array_command(uint32_t vao_id)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::use_program_command(uint32_t program_id)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::buffer_data_command(uint32_t buffer_id, const std::string& target, const std::vector<uint8_t>& data, const std::string& usage)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::buffer_sub_data_command(uint32_t buffer_id, const std::string& target, int offset, const std::vector<uint8_t>& data)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::tex_image_2d_command(uint32_t texture_id, const std::string& target, int level, const std::string& internal_format, int width, int height, const std::string& format, const std::string& type, const std::vector<uint8_t>& data)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::tex_sub_image_2d_command(uint32_t texture_id, const std::string& target, int level, int xoffset, int yoffset, int width, int height, const std::string& format, const std::string& type, const std::vector<uint8_t>& data)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::uniform_command(uint32_t program_id, const std::string& name, const json& value)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::viewport_command(int x, int y, int width, int height)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::clear_color_command(float r, float g, float b, float a)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::clear_command(const std::string& mask)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::draw_arrays_command(const std::string& mode, int first, int count)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::draw_elements_command(const std::string& mode, int count, const std::string& type, int offset)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::draw_arrays_instanced_command(const std::string& mode, int first, int count, int instance_count)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::draw_elements_instanced_command(const std::string& mode, int count, const std::string& type, int offset, int instance_count)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::enable_command(const std::string& capability)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::disable_command(const std::string& capability)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::blend_func_command(const std::string& sfactor, const std::string& dfactor)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::depth_func_command(const std::string& func)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::cull_face_command(const std::string& mode)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::front_face_command(const std::string& mode)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::polygon_mode_command(const std::string& face, const std::string& mode)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::read_pixels_command(int x, int y, int width, int height, const std::string& format, const std::string& type)` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `json WebRHIBridge::finish_command()` | `json` | `src/rhi/web_rhi_bridge.cpp` |
| `std::string WebRHIBridge::rhi_to_webgl_primitive_topology(primitive_topology topology)` | `std::string` | `src/rhi/web_rhi_bridge.cpp` |
| `std::string WebRHIBridge::rhi_to_webgl_blend_factor(blend_factor factor)` | `std::string` | `src/rhi/web_rhi_bridge.cpp` |
| `std::string WebRHIBridge::rhi_to_webgl_blend_op(blend_op op)` | `std::string` | `src/rhi/web_rhi_bridge.cpp` |
| `std::string WebRHIBridge::rhi_to_webgl_compare_op(compare_op op)` | `std::string` | `src/rhi/web_rhi_bridge.cpp` |
| `std::string WebRHIBridge::rhi_to_webgl_cull_mode(cull_mode mode)` | `std::string` | `src/rhi/web_rhi_bridge.cpp` |
| `std::string WebRHIBridge::rhi_to_webgl_front_face(front_face face)` | `std::string` | `src/rhi/web_rhi_bridge.cpp` |
| `std::string WebRHIBridge::rhi_to_webgl_polygon_mode(polygon_mode mode)` | `std::string` | `src/rhi/web_rhi_bridge.cpp` |
| `std::string WebRHIBridge::rhi_to_webgl_texture_format(texture_format format)` | `std::string` | `src/rhi/web_rhi_bridge.cpp` |
| `std::string WebRHIBridge::rhi_to_webgl_vertex_format(vertex_format format)` | `std::string` | `src/rhi/web_rhi_bridge.cpp` |

实现未使用 `false` 或 `nullptr` 作为统一失败返回；读写接口按函数签名返回统计值、句柄或 `void`。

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

