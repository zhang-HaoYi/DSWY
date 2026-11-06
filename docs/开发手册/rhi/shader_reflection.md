# shader_reflection

> 模块文件：`include/rhi/shader_reflection.h`（声明） / 无独立 `.cpp`
> 职责：定义 uniform_member、uniform_buffer_info、texture_info、storage_buffer_info、vertex_input_info 等接口。
> 交叉链接：[rhi 分支总览](README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/shader_reflection.h` 的职责是：定义 uniform_member、uniform_buffer_info、texture_info、storage_buffer_info、vertex_input_info 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `uniform_member` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `uniform_buffer_info` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `texture_info` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `storage_buffer_info` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `vertex_input_info` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `fragment_output_info` | 类型定义与接口 | 具体后端或调用方按接口使用 |

设计要点：


## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/shader_reflection.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `types.h` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `unordered_map` | 由源码声明引入 |
| `#include` | `optional` | 由源码声明引入 |
| `#include` | `variant` | 由源码声明引入 |
| `#include` | `cstdint` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `uniform_type`

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `unknown` | `0` | 未提供说明 |
| `bool_` | `1` | 未提供说明 |
| `int_` | `2` | 未提供说明 |
| `uint` | `3` | 未提供说明 |
| `float_` | `4` | 未提供说明 |
| `double_` | `5` | 未提供说明 |
| `vec2` | `6` | 未提供说明 |
| `vec3` | `7` | 未提供说明 |
| `vec4` | `8` | 未提供说明 |
| `ivec2` | `9` | 未提供说明 |
| `ivec3` | `10` | 未提供说明 |
| `ivec4` | `11` | 未提供说明 |
| `uvec2` | `12` | 未提供说明 |
| `uvec3` | `13` | 未提供说明 |
| `uvec4` | `14` | 未提供说明 |
| `dvec2` | `15` | 未提供说明 |
| `dvec3` | `16` | 未提供说明 |
| `dvec4` | `17` | 未提供说明 |
| `mat2` | `18` | 未提供说明 |
| `mat3` | `19` | 未提供说明 |
| `mat4` | `20` | 未提供说明 |
| `mat2x3` | `21` | 未提供说明 |
| `mat2x4` | `22` | 未提供说明 |
| `mat3x2` | `23` | 未提供说明 |
| `mat3x4` | `24` | 未提供说明 |
| `mat4x2` | `25` | 未提供说明 |
| `mat4x3` | `26` | 未提供说明 |
| `sampler1d` | `27` | 未提供说明 |
| `sampler2d` | `28` | 未提供说明 |
| `sampler3d` | `29` | 未提供说明 |
| `sampler_cube` | `30` | 未提供说明 |
| `sampler2d_shadow` | `31` | 未提供说明 |
| `sampler_cube_shadow` | `32` | 未提供说明 |
| `image1d` | `33` | 未提供说明 |
| `image2d` | `34` | 未提供说明 |
| `image3d` | `35` | 未提供说明 |
| `image_cube` | `36` | 未提供说明 |
| `uniform_buffer` | `37` | 未提供说明 |
| `shader_storage_buffer` | `38` | 未提供说明 |

### `struct uniform_member`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | `见定义` | 未提供说明 |
| `type` | `uniform_type` | `见定义` | 未提供说明 |
| `offset` | `uint32_t` | `见定义` | 未提供说明 |
| `size` | `uint32_t` | `见定义` | 未提供说明 |
| `array_size` | `uint32_t` | `见定义` | 未提供说明 |
| `members` | `std::vector<uniform_member>` | `见定义` | 未提供说明 |

### `struct uniform_buffer_info`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | `见定义` | 未提供说明 |
| `binding` | `uint32_t` | `见定义` | 未提供说明 |
| `size` | `uint32_t` | `见定义` | 未提供说明 |
| `set` | `uint32_t` | `见定义` | 未提供说明 |
| `members` | `std::vector<uniform_member>` | `见定义` | 未提供说明 |

### `struct texture_info`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | `见定义` | 未提供说明 |
| `type` | `uniform_type` | `见定义` | 未提供说明 |
| `binding` | `uint32_t` | `见定义` | 未提供说明 |
| `set` | `uint32_t` | `见定义` | 未提供说明 |
| `array_size` | `uint32_t` | `见定义` | 未提供说明 |

### `struct storage_buffer_info`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | `见定义` | 未提供说明 |
| `binding` | `uint32_t` | `见定义` | 未提供说明 |
| `set` | `uint32_t` | `见定义` | 未提供说明 |
| `size` | `uint32_t` | `见定义` | 未提供说明 |
| `stride` | `uint32_t` | `见定义` | 未提供说明 |

### `struct vertex_input_info`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | `见定义` | 未提供说明 |
| `location` | `uint32_t` | `见定义` | 未提供说明 |
| `type` | `uniform_type` | `见定义` | 未提供说明 |
| `component_count` | `uint32_t` | `见定义` | 未提供说明 |

### `struct fragment_output_info`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | `见定义` | 未提供说明 |
| `location` | `uint32_t` | `见定义` | 未提供说明 |
| `type` | `uniform_type` | `见定义` | 未提供说明 |
| `component_count` | `uint32_t` | `见定义` | 未提供说明 |

### `struct shader_reflection_data`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `uniform_buffers` | `std::vector<uniform_buffer_info>` | `见定义` | 未提供说明 |
| `textures` | `std::vector<texture_info>` | `见定义` | 未提供说明 |
| `images` | `std::vector<texture_info>` | `见定义` | 未提供说明 |
| `storage_buffers` | `std::vector<storage_buffer_info>` | `见定义` | 未提供说明 |
| `vertex_inputs` | `std::vector<vertex_input_info>` | `见定义` | 未提供说明 |
| `fragment_outputs` | `std::vector<fragment_output_info>` | `见定义` | 未提供说明 |
| `uniform_buffer_bindings` | `std::unordered_map<std::string, uint32_t>` | `见定义` | 未提供说明 |
| `texture_bindings` | `std::unordered_map<std::string, uint32_t>` | `见定义` | 未提供说明 |
| `storage_buffer_bindings` | `std::unordered_map<std::string, uint32_t>` | `见定义` | 未提供说明 |
| `push_constant_size` | `uint32_t` | `0` | 未提供说明 |
| `compute_work_group_size` | `uint32_t compute_work_group_size[3]` | `见定义` | 未提供说明 |

## 4. API 参考

### `shader_reflection_data`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `const storage_buffer_info* find_storage_buffer(const std::string& name) const` | name: const std::string& | `const storage_buffer_info*` | 未提供说明 |
| `void clear() { uniform_buffers.clear(); textures.clear(); images.clear(); storage_buffers.clear(); vertex_inputs.clear(); fragment_outputs.clear(); uniform_buffer_bindings.clear(); texture_bindings.clear(); storage_buffer_bindings.clear(); push_constant_size = 0; compute_work_group_size[0] = 1; compute_work_group_size[1] = 1; compute_work_group_size[2] = 1; }` | ) { uniform_buffers.clear(); textures.clear(); images.clear(); storage_buffers.clear(); vertex_inputs.clear(); fragment_outputs.clear(); uniform_buffer_bindings.clear(); texture_bindings.clear(); storage_buffer_bindings.clear(: ) { uniform_buffers.clear(); textures.clear(); images.clear(); storage_buffers.clear(); vertex_inputs.clear(); fragment_outputs.clear(); uniform_buffer_bindings.clear(); texture_bindings.clear(); storage_buffer_bindings.clear( | `void` | 未提供说明 |
| `uniform_buffers.clear()` | 无 | `uniform_buffers.` | 未提供说明 |
| `const uniform_buffer_info* find_uniform_buffer(const std::string& name) const { auto it = uniform_buffer_bindings.find(name); if (it != uniform_buffer_bindings.end()) { return &uniform_buffers[it->second]; } return nullptr; }` | const std::string& name) const { auto it = uniform_buffer_bindings.find(name); if (it !: const std::string& name) const { auto it = uniform_buffer_bindings.find(name); if (it ! = uniform_buffer_bindings.end() | `const uniform_buffer_info*` | 未提供说明 |
| `auto it = uniform_buffer_bindings.find(name)` | name: name | `auto it = uniform_buffer_bindings.` | 未提供说明 |
| `const texture_info* find_texture(const std::string& name) const { auto it = texture_bindings.find(name); if (it != texture_bindings.end()) { return &textures[it->second]; } return nullptr; }` | const std::string& name) const { auto it = texture_bindings.find(name); if (it !: const std::string& name) const { auto it = texture_bindings.find(name); if (it ! = texture_bindings.end() | `const texture_info*` | 未提供说明 |
| `const storage_buffer_info* find_storage_buffer(const std::string& name) const { auto it = storage_buffer_bindings.find(name); if (it != storage_buffer_bindings.end()) { return &storage_buffers[it->second]; } return nullptr; }` | const std::string& name) const { auto it = storage_buffer_bindings.find(name); if (it !: const std::string& name) const { auto it = storage_buffer_bindings.find(name); if (it ! = storage_buffer_bindings.end() | `const storage_buffer_info*` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `uint32_t get_uniform_type_size(uniform_type type)` | type: uniform_type | `uint32_t` | 未提供说明 |
| `uint32_t get_uniform_type_alignment(uniform_type type)` | type: uniform_type | `uint32_t` | 未提供说明 |
| `std::string uniform_type_to_string(uniform_type type)` | type: uniform_type | `std::string` | 未提供说明 |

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

