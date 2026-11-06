# webui_types

> 模块文件：`include/rhi/webui/core/webui_types.h`（声明） / 无独立 `.cpp`
> 职责：定义 handle、buffer_tag、texture_tag、shader_tag、program_tag 等接口。
> 交叉链接：[rhi 分支总览](../../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/webui/core/webui_types.h` 的职责是：定义 handle、buffer_tag、texture_tag、shader_tag、program_tag 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `handle` | Handle 类型 - 用于安全引用资源 | 具体后端或调用方按接口使用 |
| `buffer_tag` | Handle 标签类型 | 具体后端或调用方按接口使用 |
| `texture_tag` | Handle 标签类型 | 具体后端或调用方按接口使用 |
| `shader_tag` | Handle 标签类型 | 具体后端或调用方按接口使用 |
| `program_tag` | Handle 标签类型 | 具体后端或调用方按接口使用 |
| `pipeline_tag` | Handle 标签类型 | 具体后端或调用方按接口使用 |

设计要点：

- `handle`：Handle 类型 - 用于安全引用资源
- `buffer_tag`：Handle 标签类型
- `texture_tag`：Handle 标签类型
- `shader_tag`：Handle 标签类型

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/webui/core/webui_types.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `cstdint` | 由源码声明引入 |
| `#include` | `atomic` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `resource_type`

资源类型枚举

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `buffer` | `0` | 未提供说明 |
| `texture` | `1` | 未提供说明 |
| `shader` | `2` | 未提供说明 |
| `program` | `3` | 未提供说明 |
| `pipeline` | `4` | 未提供说明 |
| `command_buffer` | `5` | 未提供说明 |
| `framebuffer` | `6` | 未提供说明 |
| `renderbuffer` | `7` | 未提供说明 |
| `sampler` | `8` | 未提供说明 |
| `vertex_array` | `9` | 未提供说明 |

### `command_type`

命令类型枚举

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `initialize` | `0` | 未提供说明 |
| `create_buffer` | `1` | 未提供说明 |
| `delete_buffer` | `2` | 未提供说明 |
| `bind_buffer` | `3` | 未提供说明 |
| `buffer_data` | `4` | 未提供说明 |
| `buffer_sub_data` | `5` | 未提供说明 |
| `create_texture` | `6` | 未提供说明 |
| `delete_texture` | `7` | 未提供说明 |
| `bind_texture` | `8` | 未提供说明 |
| `tex_image_2d` | `9` | 未提供说明 |
| `tex_sub_image_2d` | `10` | 未提供说明 |
| `tex_parameter` | `11` | 未提供说明 |
| `create_shader` | `12` | 未提供说明 |
| `delete_shader` | `13` | 未提供说明 |
| `shader_source` | `14` | 未提供说明 |
| `compile_shader` | `15` | 未提供说明 |
| `create_program` | `16` | 未提供说明 |
| `delete_program` | `17` | 未提供说明 |
| `attach_shader` | `18` | 未提供说明 |
| `link_program` | `19` | 未提供说明 |
| `use_program` | `20` | 未提供说明 |
| `get_uniform_location` | `21` | 未提供说明 |
| `uniform_1f` | `22` | 未提供说明 |
| `uniform_2f` | `23` | 未提供说明 |
| `uniform_3f` | `24` | 未提供说明 |
| `uniform_4f` | `25` | 未提供说明 |
| `uniform_1i` | `26` | 未提供说明 |
| `uniform_2i` | `27` | 未提供说明 |
| `uniform_3i` | `28` | 未提供说明 |
| `uniform_4i` | `29` | 未提供说明 |
| `uniform_matrix_2fv` | `30` | 未提供说明 |
| `uniform_matrix_3fv` | `31` | 未提供说明 |
| `uniform_matrix_4fv` | `32` | 未提供说明 |
| `create_vertex_array` | `33` | 未提供说明 |
| `delete_vertex_array` | `34` | 未提供说明 |
| `bind_vertex_array` | `35` | 未提供说明 |
| `vertex_attrib_pointer` | `36` | 未提供说明 |
| `enable_vertex_attrib` | `37` | 未提供说明 |
| `disable_vertex_attrib` | `38` | 未提供说明 |
| `draw_arrays` | `39` | 未提供说明 |
| `draw_elements` | `40` | 未提供说明 |
| `draw_arrays_instanced` | `41` | 未提供说明 |
| `draw_elements_instanced` | `42` | 未提供说明 |
| `enable` | `43` | 未提供说明 |
| `disable` | `44` | 未提供说明 |
| `viewport` | `45` | 未提供说明 |
| `clear_color` | `46` | 未提供说明 |
| `clear` | `47` | 未提供说明 |
| `blend_func` | `48` | 未提供说明 |
| `depth_func` | `49` | 未提供说明 |
| `cull_face` | `50` | 未提供说明 |
| `front_face` | `51` | 未提供说明 |
| `create_framebuffer` | `52` | 未提供说明 |
| `delete_framebuffer` | `53` | 未提供说明 |
| `bind_framebuffer` | `54` | 未提供说明 |
| `framebuffer_texture_2d` | `55` | 未提供说明 |
| `check_framebuffer_status` | `56` | 未提供说明 |
| `create_renderbuffer` | `57` | 未提供说明 |
| `delete_renderbuffer` | `58` | 未提供说明 |
| `bind_renderbuffer` | `59` | 未提供说明 |
| `renderbuffer_storage` | `60` | 未提供说明 |
| `finish` | `61` | 未提供说明 |
| `flush` | `62` | 未提供说明 |
| `begin_batch` | `63` | 未提供说明 |
| `end_batch` | `64` | 未提供说明 |

### `class handle`

Handle 类型 - 用于安全引用资源

无公开字段。

### `struct buffer_tag`

Handle 标签类型

无公开字段。

### `struct texture_tag`

Handle 标签类型

无公开字段。

### `struct shader_tag`

Handle 标签类型

无公开字段。

### `struct program_tag`

Handle 标签类型

无公开字段。

### `struct pipeline_tag`

Handle 标签类型

无公开字段。

### `struct command_buffer_tag`

Handle 标签类型

无公开字段。

### `struct framebuffer_tag`

Handle 标签类型

无公开字段。

### `struct renderbuffer_tag`

Handle 标签类型

无公开字段。

### `struct sampler_tag`

Handle 标签类型

无公开字段。

### `struct vertex_array_tag`

Handle 标签类型

无公开字段。

## 4. API 参考

### `handle`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `explicit handle(uint32_t id) : id_(id)` | id: uint32_t id) : id_( | `构造` | 未提供说明 |
| `public: handle() : id_(0) {}` | ) : id_(0: ) : id_(0 | `public:` | 未提供说明 |
| `uint32_t id() const { return id_; }` | 无 | `uint32_t` | 未提供说明 |
| `bool is_valid() const { return id_ != 0; }` | 无 | `bool` | 未提供说明 |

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

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。

