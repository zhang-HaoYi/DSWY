# types

> 模块文件：`include/rhi/types.h`（声明） / 无独立 `.cpp`
> 职责：定义 extents2d、extents3d、rect2d、clear_value、vertex_input_attribute 等接口。
> 交叉链接：[rhi 分支总览](README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/types.h` 的职责是：定义 extents2d、extents3d、rect2d、clear_value、vertex_input_attribute 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `extents2d` | 结构体定义 | 具体后端或调用方按接口使用 |
| `extents3d` | 结构体定义 | 具体后端或调用方按接口使用 |
| `rect2d` | 结构体定义 | 具体后端或调用方按接口使用 |
| `clear_value` | 结构体定义 | 具体后端或调用方按接口使用 |
| `vertex_input_attribute` | 顶点输入属性描述 | 具体后端或调用方按接口使用 |
| `vertex_input_binding` | 顶点输入绑定描述 | 具体后端或调用方按接口使用 |

设计要点：

- `extents2d`：结构体定义
- `extents3d`：结构体定义
- `rect2d`：结构体定义
- `clear_value`：结构体定义

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/types.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `chrono` | 由源码声明引入 |
| `#include` | `cstdint` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `optional` | 由源码声明引入 |
| `#include` | `stdexcept` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `backend_type`

渲染后端类型

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `none` | `0` | 未提供说明 |
| `opengl` | `1` | 未提供说明 |
| `vulkan` | `2` | 未提供说明 |
| `directx12` | `3` | 未提供说明 |
| `metal` | `4` | 未提供说明 |
| `webui` | `5` | 未提供说明 |

### `command_queue_type`

按提交顺序执行、无并行（符合"就繁原则"，DX 直接实现，GL 软/空位实现）

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `graphics` | `0` | DIRECT：图形 + 计算（渲染/计算默认队列） |
| `compute` | `1` | COMPUTE：纯计算，可与 graphics/copy 并行（DX 计算队列） |
| `copy` | `2` | COPY：上传/读回（DX 原生 COPY 队列） |

### `shader_stage`

着色器阶段

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `vertex` | `0` | 未提供说明 |
| `fragment` | `1` | 未提供说明 |
| `geometry` | `2` | 未提供说明 |
| `compute` | `3` | 未提供说明 |
| `tess_control` | `4` | 未提供说明 |
| `tess_evaluation` | `5` | 未提供说明 |

### `primitive_topology`

图元拓扑

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `point_list` | `0` | 未提供说明 |
| `line_list` | `1` | 未提供说明 |
| `line_strip` | `2` | 未提供说明 |
| `triangle_list` | `3` | 未提供说明 |
| `triangle_strip` | `4` | 未提供说明 |
| `triangle_fan` | `5` | 未提供说明 |
| `line_list_with_adjacency` | `6` | 未提供说明 |
| `line_strip_with_adjacency` | `7` | 未提供说明 |
| `triangle_list_with_adjacency` | `8` | 未提供说明 |
| `triangle_strip_with_adjacency` | `9` | 未提供说明 |
| `patch_list` | `10` | 未提供说明 |

### `front_face`

前向面方向

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `clockwise` | `0` | 未提供说明 |
| `counter_clockwise` | `1` | 未提供说明 |

### `depth_bounds_test`

深度边界测试

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `disabled` | `0` | 未提供说明 |
| `enabled` | `1` | 未提供说明 |

### `stencil_op`

模板操作

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `keep` | `0` | 未提供说明 |
| `zero` | `1` | 未提供说明 |
| `replace` | `2` | 未提供说明 |
| `increment_and_clamp` | `3` | 未提供说明 |
| `decrement_and_clamp` | `4` | 未提供说明 |
| `invert` | `5` | 未提供说明 |
| `increment_and_wrap` | `6` | 未提供说明 |
| `decrement_and_wrap` | `7` | 未提供说明 |

### `blend_factor`

混合因子

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `zero` | `0` | 未提供说明 |
| `one` | `1` | 未提供说明 |
| `src_color` | `2` | 未提供说明 |
| `one_minus_src_color` | `3` | 未提供说明 |
| `dst_color` | `4` | 未提供说明 |
| `one_minus_dst_color` | `5` | 未提供说明 |
| `src_alpha` | `6` | 未提供说明 |
| `one_minus_src_alpha` | `7` | 未提供说明 |
| `dst_alpha` | `8` | 未提供说明 |
| `one_minus_dst_alpha` | `9` | 未提供说明 |
| `constant_color` | `10` | 未提供说明 |
| `one_minus_constant_color` | `11` | 未提供说明 |
| `constant_alpha` | `12` | 未提供说明 |
| `one_minus_constant_alpha` | `13` | 未提供说明 |
| `src_alpha_saturate` | `14` | 未提供说明 |
| `src1_color` | `15` | 未提供说明 |
| `one_minus_src1_color` | `16` | 未提供说明 |
| `src1_alpha` | `17` | 未提供说明 |
| `one_minus_src1_alpha` | `18` | 未提供说明 |

### `blend_op`

混合操作

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `add` | `0` | 未提供说明 |
| `subtract` | `1` | 未提供说明 |
| `reverse_subtract` | `2` | 未提供说明 |
| `min` | `3` | 未提供说明 |
| `max` | `4` | 未提供说明 |

### `color_component_flag`

颜色组件标志

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `r` | `1 << 0` | 未提供说明 |
| `g` | `1 << 1` | 未提供说明 |
| `b` | `1 << 2` | 未提供说明 |
| `a` | `1 << 3` | 未提供说明 |
| `rgba` | `r | g | b | a` | 未提供说明 |

### `index_type`

索引类型

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `uint16` | `0` | 未提供说明 |
| `uint32` | `1` | 未提供说明 |

### `load_op`

加载操作

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `load` | `0` | 未提供说明 |
| `clear` | `1` | 未提供说明 |
| `dont_care` | `2` | 未提供说明 |

### `store_op`

存储操作

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `store` | `0` | 未提供说明 |
| `dont_care` | `1` | 未提供说明 |

### `buffer_type`

缓冲区类型

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `vertex` | `0` | 未提供说明 |
| `index` | `1` | 未提供说明 |
| `uniform` | `2` | 未提供说明 |
| `storage` | `3` | 未提供说明 |
| `staging` | `4` | 未提供说明 |

### `buffer_usage`

缓冲区使用标志

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `none` | `0` | 未提供说明 |
| `transfer_src` | `1 << 0` | 未提供说明 |
| `transfer_dst` | `1 << 1` | 未提供说明 |
| `vertex_buffer` | `1 << 2` | 未提供说明 |
| `index_buffer` | `1 << 3` | 未提供说明 |
| `uniform_buffer` | `1 << 4` | 未提供说明 |
| `storage_buffer` | `1 << 5` | 未提供说明 |

### `memory_property`

内存属性

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `none` | `0` | 未提供说明 |
| `host_visible` | `1 << 0` | 未提供说明 |
| `host_coherent` | `1 << 1` | 未提供说明 |
| `device_local` | `1 << 2` | 未提供说明 |

### `texture_format`

纹理格式

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `none` | `0` | 未提供说明 |
| `r8_unorm` | `1` | 未提供说明 |
| `r8g8_unorm` | `2` | 未提供说明 |
| `r8g8b8_unorm` | `3` | 未提供说明 |
| `r8g8b8a8_unorm` | `4` | 未提供说明 |
| `r8g8b8a8_srgb` | `5` | 未提供说明 |
| `b8g8r8a8_unorm` | `6` | 未提供说明 |
| `b8g8r8a8_srgb` | `7` | 未提供说明 |
| `r16_unorm` | `8` | 未提供说明 |
| `r16g16_unorm` | `9` | 未提供说明 |
| `r16g16b16a16_unorm` | `10` | 未提供说明 |
| `r16g16b16a16_float` | `11` | 未提供说明 |
| `r16g16_float` | `12` | 未提供说明 |
| `r32_float` | `13` | 未提供说明 |
| `r32g32_float` | `14` | 未提供说明 |
| `r32g32b32_float` | `15` | 未提供说明 |
| `r32g32b32a32_float` | `16` | 未提供说明 |
| `d16_unorm` | `17` | 未提供说明 |
| `d24_unorm_s8_uint` | `18` | 未提供说明 |
| `d32_float` | `19` | 未提供说明 |
| `d32_float_s8_uint` | `20` | 未提供说明 |
| `bc1_rgb_unorm` | `21` | 未提供说明 |
| `bc1_rgba_unorm` | `22` | 未提供说明 |
| `bc2_unorm` | `23` | 未提供说明 |
| `bc3_unorm` | `24` | 未提供说明 |
| `bc4_unorm` | `25` | 未提供说明 |
| `bc5_unorm` | `26` | 未提供说明 |
| `bc6h_ufloat` | `27` | 未提供说明 |
| `bc7_unorm` | `28` | 未提供说明 |

### `texture_type`

纹理类型

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `texture_2d` | `0` | 未提供说明 |
| `texture_3d` | `1` | 未提供说明 |
| `texture_cube` | `2` | 未提供说明 |

### `texture_usage`

纹理使用标志

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `none` | `0` | 未提供说明 |
| `transfer_src` | `1 << 0` | 未提供说明 |
| `transfer_dst` | `1 << 1` | 未提供说明 |
| `sampled` | `1 << 2` | 未提供说明 |
| `storage` | `1 << 3` | 未提供说明 |
| `color_attachment` | `1 << 4` | 未提供说明 |
| `depth_stencil_attachment` | `1 << 5` | 未提供说明 |

### `filter_mode`

采样器过滤模式

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `nearest` | `0` | 未提供说明 |
| `linear` | `1` | 未提供说明 |

### `address_mode`

采样器地址模式

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `repeat` | `0` | 未提供说明 |
| `mirrored_repeat` | `1` | 未提供说明 |
| `clamp_to_edge` | `2` | 未提供说明 |
| `clamp_to_border` | `3` | 未提供说明 |

### `compare_op`

比较操作

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `never` | `0` | 未提供说明 |
| `less` | `1` | 未提供说明 |
| `equal` | `2` | 未提供说明 |
| `less_or_equal` | `3` | 未提供说明 |
| `greater` | `4` | 未提供说明 |
| `not_equal` | `5` | 未提供说明 |
| `greater_or_equal` | `6` | 未提供说明 |
| `always` | `7` | 未提供说明 |

### `cull_mode`

剔除模式

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `none` | `0` | 未提供说明 |
| `front` | `1` | 未提供说明 |
| `back` | `2` | 未提供说明 |

### `polygon_mode`

多边形模式

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `fill` | `0` | 未提供说明 |
| `line` | `1` | 未提供说明 |
| `point` | `2` | 未提供说明 |

### `vertex_format`

顶点格式

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `none` | `0` | 未提供说明 |
| `float32x1` | `1` | 未提供说明 |
| `float32x2` | `2` | 未提供说明 |
| `float32x3` | `3` | 未提供说明 |
| `float32x4` | `4` | 未提供说明 |
| `int32x1` | `5` | 未提供说明 |
| `int32x2` | `6` | 未提供说明 |
| `int32x3` | `7` | 未提供说明 |
| `int32x4` | `8` | 未提供说明 |
| `uint32x1` | `9` | 未提供说明 |
| `uint32x2` | `10` | 未提供说明 |
| `uint32x3` | `11` | 未提供说明 |
| `uint32x4` | `12` | 未提供说明 |
| `unorm8x4` | `13` | 归一化 RGBA8（UI 顶点色：4×uint8 → [0,1]） |

### `resource_state`

资源状态

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `undefined` | `0` | 未提供说明 |
| `common` | `1` | 未提供说明 |
| `vertex_and_constant_buffer` | `2` | 未提供说明 |
| `index_buffer` | `3` | 未提供说明 |
| `uniform_buffer` | `4` | 未提供说明 |
| `render_target` | `5` | 未提供说明 |
| `depth_write` | `6` | 未提供说明 |
| `depth_read` | `7` | 未提供说明 |
| `shader_resource` | `8` | 未提供说明 |
| `unordered_access` | `9` | 未提供说明 |
| `copy_source` | `10` | 未提供说明 |
| `copy_destination` | `11` | 未提供说明 |

### `fence_wait_kind`

未标记的 wait 记 other

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `batch_tail` | `0` | end_batch_submit / flush_batch / 拆批·单算子 submit_and_wait |
| `transfer` | `1` | upload/download/flush_pending_uploads 终点 wait_for_queue |
| `other` | `2` | 未分类（析构 wait 等） |
| `count` | `3` | 未提供说明 |

### `struct extents2d`

结构体定义

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `width` | `uint32_t` | `见定义` | 未提供说明 |
| `height` | `uint32_t` | `见定义` | 未提供说明 |

### `struct extents3d`

结构体定义

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `width` | `uint32_t` | `见定义` | 未提供说明 |
| `height` | `uint32_t` | `见定义` | 未提供说明 |
| `depth` | `uint32_t` | `见定义` | 未提供说明 |

### `struct rect2d`

结构体定义

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `x` | `int32_t` | `见定义` | 未提供说明 |
| `y` | `int32_t` | `见定义` | 未提供说明 |
| `width` | `uint32_t` | `见定义` | 未提供说明 |
| `height` | `uint32_t` | `见定义` | 未提供说明 |

### `struct clear_value`

结构体定义

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `union` | `union` | `见定义` | 未提供说明 |

### `struct vertex_input_attribute`

顶点输入属性描述

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `location` | `uint32_t` | `见定义` | 未提供说明 |
| `binding` | `uint32_t` | `见定义` | 未提供说明 |
| `format` | `vertex_format` | `见定义` | 未提供说明 |
| `offset` | `uint32_t` | `见定义` | 未提供说明 |

### `struct vertex_input_binding`

顶点输入绑定描述

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `binding` | `uint32_t` | `见定义` | 未提供说明 |
| `stride` | `uint32_t` | `见定义` | 未提供说明 |
| `input_rate_instance` | `bool` | `见定义` | 未提供说明 |

### `struct vertex_input_state`

顶点输入状态

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `bindings` | `std::vector<vertex_input_binding>` | `见定义` | 未提供说明 |
| `attributes` | `std::vector<vertex_input_attribute>` | `见定义` | 未提供说明 |

### `struct input_assembly_state`

输入装配状态

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `topology` | `primitive_topology` | `primitive_topology::triangle_list` | 未提供说明 |
| `primitive_restart_enable` | `bool` | `false` | 未提供说明 |

### `struct viewport`

视口

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `x` | `float` | `0.0f` | 未提供说明 |
| `y` | `float` | `0.0f` | 未提供说明 |
| `width` | `float` | `0.0f` | 未提供说明 |
| `height` | `float` | `0.0f` | 未提供说明 |
| `min_depth` | `float` | `0.0f` | 未提供说明 |
| `max_depth` | `float` | `1.0f` | 未提供说明 |

### `struct scissor`

裁剪矩形

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `x` | `int32_t` | `0` | 未提供说明 |
| `y` | `int32_t` | `0` | 未提供说明 |
| `width` | `uint32_t` | `0` | 未提供说明 |
| `height` | `uint32_t` | `0` | 未提供说明 |

### `struct rasterization_state`

光栅化状态

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `depth_clamp_enable` | `bool` | `false` | 未提供说明 |
| `rasterizer_discard_enable` | `bool` | `false` | 未提供说明 |
| `polygon_mode_` | `polygon_mode` | `polygon_mode::fill` | 未提供说明 |
| `cull_mode_` | `cull_mode` | `cull_mode::back` | 未提供说明 |
| `front_face_` | `front_face` | `front_face::counter_clockwise` | 未提供说明 |
| `depth_bias_enable` | `bool` | `false` | 未提供说明 |
| `depth_bias_constant_factor` | `float` | `0.0f` | 未提供说明 |
| `depth_bias_clamp` | `float` | `0.0f` | 未提供说明 |
| `depth_bias_slope_factor` | `float` | `0.0f` | 未提供说明 |
| `line_width` | `float` | `1.0f` | 未提供说明 |

### `struct multisample_state`

多重采样状态

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `rasterization_samples` | `uint32_t` | `1` | 未提供说明 |
| `sample_shading_enable` | `bool` | `false` | 未提供说明 |
| `min_sample_shading` | `float` | `0.0f` | 未提供说明 |
| `sample_mask` | `uint32_t` | `0xFFFFFFFF` | 未提供说明 |
| `alpha_to_coverage_enable` | `bool` | `false` | 未提供说明 |
| `alpha_to_one_enable` | `bool` | `false` | 未提供说明 |

### `struct stencil_op_state`

模板操作状态

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `fail_op` | `stencil_op` | `stencil_op::keep` | 未提供说明 |
| `pass_op` | `stencil_op` | `stencil_op::keep` | 未提供说明 |
| `depth_fail_op` | `stencil_op` | `stencil_op::keep` | 未提供说明 |
| `compare_op_` | `compare_op` | `compare_op::always` | 未提供说明 |
| `compare_mask` | `uint32_t` | `0xFF` | 未提供说明 |
| `write_mask` | `uint32_t` | `0xFF` | 未提供说明 |
| `reference` | `uint32_t` | `0` | 未提供说明 |

### `struct depth_stencil_state`

深度模板状态

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `depth_test_enable` | `bool` | `true` | 未提供说明 |
| `depth_write_enable` | `bool` | `true` | 未提供说明 |
| `depth_compare_op` | `compare_op` | `compare_op::less` | 未提供说明 |
| `depth_bounds_test_enable` | `bool` | `false` | 未提供说明 |
| `stencil_test_enable` | `bool` | `false` | 未提供说明 |
| `front` | `stencil_op_state` | `见定义` | 未提供说明 |
| `back` | `stencil_op_state` | `见定义` | 未提供说明 |
| `min_depth_bounds` | `float` | `0.0f` | 未提供说明 |
| `max_depth_bounds` | `float` | `1.0f` | 未提供说明 |

### `struct color_blend_attachment_state`

颜色混合附件状态

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `blend_enable` | `bool` | `false` | 未提供说明 |
| `src_color_blend_factor` | `blend_factor` | `blend_factor::one` | 未提供说明 |
| `dst_color_blend_factor` | `blend_factor` | `blend_factor::zero` | 未提供说明 |
| `color_blend_op` | `blend_op` | `blend_op::add` | 未提供说明 |
| `src_alpha_blend_factor` | `blend_factor` | `blend_factor::one` | 未提供说明 |
| `dst_alpha_blend_factor` | `blend_factor` | `blend_factor::zero` | 未提供说明 |
| `alpha_blend_op` | `blend_op` | `blend_op::add` | 未提供说明 |

### `struct color_blend_state`

颜色混合状态

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `logic_op_enable` | `bool` | `false` | 未提供说明 |
| `attachments` | `std::vector<color_blend_attachment_state>` | `见定义` | 未提供说明 |
| `blend_constants` | `float blend_constants[4]` | `见定义` | 未提供说明 |

### `struct pipeline_rendering_state`

管线渲染状态

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `color_attachment_formats` | `std::vector<texture_format>` | `见定义` | 未提供说明 |
| `depth_attachment_format` | `texture_format` | `texture_format::none` | 未提供说明 |
| `stencil_attachment_format` | `texture_format` | `texture_format::none` | 未提供说明 |

### `struct graphics_pipeline_create_info`

图形管线创建信息

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | `见定义` | 未提供说明 |
| `vertex_input` | `vertex_input_state` | `见定义` | 未提供说明 |
| `input_assembly` | `input_assembly_state` | `见定义` | 未提供说明 |
| `viewport_state` | `viewport` | `见定义` | 未提供说明 |
| `scissor_state` | `scissor` | `见定义` | 未提供说明 |
| `rasterization` | `rasterization_state` | `见定义` | 未提供说明 |
| `multisample` | `multisample_state` | `见定义` | 未提供说明 |
| `depth_stencil` | `depth_stencil_state` | `见定义` | 未提供说明 |
| `color_blend` | `color_blend_state` | `见定义` | 未提供说明 |
| `rendering` | `pipeline_rendering_state` | `见定义` | 未提供说明 |

### `struct attachment_description`

附件描述

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `format` | `texture_format` | `texture_format::none` | 未提供说明 |
| `samples` | `uint32_t` | `1` | 未提供说明 |
| `color_load_op` | `rhi::load_op` | `rhi::load_op::clear` | 未提供说明 |
| `color_store_op` | `rhi::store_op` | `rhi::store_op::store` | 未提供说明 |
| `stencil_load_op` | `rhi::load_op` | `rhi::load_op::dont_care` | 未提供说明 |
| `stencil_store_op` | `rhi::store_op` | `rhi::store_op::dont_care` | 未提供说明 |
| `initial_layout` | `resource_state` | `resource_state::undefined` | 未提供说明 |
| `final_layout` | `resource_state` | `resource_state::render_target` | 未提供说明 |

### `struct attachment_reference`

附件引用

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `attachment` | `uint32_t` | `0` | 未提供说明 |
| `layout` | `resource_state` | `resource_state::render_target` | 未提供说明 |

### `struct subpass_description`

子通道描述

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `color_attachments` | `std::vector<attachment_reference>` | `见定义` | 未提供说明 |
| `input_attachments` | `std::vector<attachment_reference>` | `见定义` | 未提供说明 |
| `depth_stencil_attachment` | `std::optional<attachment_reference>` | `见定义` | 未提供说明 |
| `resolve_attachments` | `std::vector<attachment_reference>` | `见定义` | 未提供说明 |
| `preserve_attachment_mask` | `uint32_t` | `0` | 未提供说明 |

### `struct render_pass_create_info`

渲染通道创建信息

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `attachments` | `std::vector<attachment_description>` | `见定义` | 未提供说明 |
| `subpasses` | `std::vector<subpass_description>` | `见定义` | 未提供说明 |

### `class rhi_error`

RHI错误类

无公开字段。

### `class fence_wait_kind_guard`

RAII：在作用域内把当前线程的 fence wait kind 设为 kind，析构还原

无公开字段。

### `class fence_wait_elapsed`

kind 与同一次 note 一致

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `t0_` | `std::chrono::steady_clock::time_point` | `见定义` | 未提供说明 |

## 4. API 参考

### `clear_value`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `clear_value() { for (int i = 0; i < 4; ++i) value.color[i] = 0.0f; }` | i: ) { for (int = 0; i < 4; ++i | `构造` | 未提供说明 |
| `static clear_value color_clear(float r, float g, float b, float a) { clear_value cv; cv.value.color[0] = r; cv.value.color[1] = g; cv.value.color[2] = b; cv.value.color[3] = a; return cv; }` | r: float, g: float, b: float, a: float | `clear_value` | 未提供说明 |
| `static clear_value depth_stencil_clear(float depth, uint32_t stencil) { clear_value cv; cv.value.depth_stencil.depth = depth; cv.value.depth_stencil.stencil = stencil; return cv; }` | depth: float, stencil: uint32_t | `clear_value` | 未提供说明 |

### `color_blend_attachment_state`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `uint8_t color_write_mask = static_cast<uint8_t>(color_component_flag::rgba)` | rgba: color_component_flag:: | `uint8_t color_write_mask =` | 未提供说明 |

### `rhi_error`

继承关系：`public std::runtime_error`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `explicit rhi_error(const char* message) : std::runtime_error(message)` | message: const char* message) : std::runtime_error( | `构造` | 未提供说明 |
| `public: explicit rhi_error(const std::string& message) : std::runtime_error(message) {}` | message: const std::string& message) : std::runtime_error( | `public: explicit` | 未提供说明 |

### `fence_wait_kind_guard`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~fence_wait_kind_guard()` | 无 | `析构` | 未提供说明 |
| `public: explicit fence_wait_kind_guard(fence_wait_kind kind) : prev_(current_fence_wait_kind()) { set_current_fence_wait_kind(kind); }` | kind: fence_wait_kind kind) : prev_(current_fence_wait_kind()) { set_current_fence_wait_kind( | `public: explicit` | 未提供说明 |
| `set_current_fence_wait_kind(kind)` | kind: kind | `构造` | 未提供说明 |
| `set_current_fence_wait_kind(prev_)` | prev_: prev_ | `构造` | 未提供说明 |

### `fence_wait_elapsed`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~fence_wait_elapsed()` | 无 | `析构` | 未提供说明 |
| `fence_wait_elapsed& operator=(const fence_wait_elapsed&) = delete` | 无 | `见签名` | 未提供说明 |
| `public: fence_wait_elapsed() : kind_(current_fence_wait_kind()), t0_(std::chrono::steady_clock::now()) {}` | ) : kind_(current_fence_wait_kind()), t0_(std::chrono::steady_clock::now(): ) : kind_(current_fence_wait_kind()), t0_(std::chrono::steady_clock::now() | `public:` | 未提供说明 |
| `const auto us = std::chrono::duration_cast<std::chrono::microseconds>( std::chrono::steady_clock::now() - t0_).count()` | std::chrono::steady_clock::now() - t0_).count(: std::chrono::steady_clock::now() - t0_).count( | `const auto us =` | 未提供说明 |
| `add_fence_wait_us(kind_, us > 0 ? static_cast<uint64_t>(us) : 0ull)` | kind_: kind_, ull: us > 0 ? static_cast<uint64_t>(us) : 0 | `构造` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void note_fence_wait()` | 无 | `void` | 记一次 fence wait（用当前线程的 kind） |
| `void note_fence_wait(fence_wait_kind kind)` | kind: fence_wait_kind | `void` | 记一次 fence wait（显式 kind，不改线程当前 kind） |
| `void set_current_fence_wait_kind(fence_wait_kind kind)` | kind: fence_wait_kind | `void` | 线程局部当前 kind（默认 other） |
| `fence_wait_kind current_fence_wait_kind()` | 无 | `fence_wait_kind` | 未提供说明 |
| `uint64_t fence_wait_count()` | 无 | `uint64_t` | 总计（≡ 各分项之和） |
| `uint64_t fence_wait_count(fence_wait_kind kind)` | kind: fence_wait_kind | `uint64_t` | 分项 |
| `void reset_fence_wait_count()` | 无 | `void` | 未提供说明 |
| `void add_fence_wait_us(fence_wait_kind kind, uint64_t us)` | kind: fence_wait_kind, us: uint64_t | `void` | ── T5-R0：在既有次数记账旁增加耗时累计（纯观测）── µs 精度原子累加（分桶与次数共用既有 fence_wait_kind |
| `uint64_t fence_wait_us()` | 无 | `uint64_t` | 耗时·总计 / 分项（µs） |
| `uint64_t fence_wait_us(fence_wait_kind kind)` | kind: fence_wait_kind | `uint64_t` | 未提供说明 |
| `uint64_t fence_wait_ms()` | 无 | `uint64_t` | 耗时·总计 / 分项（ms = µs/1000 截断 |
| `uint64_t fence_wait_ms(fence_wait_kind kind)` | kind: fence_wait_kind | `uint64_t` | 未提供说明 |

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

