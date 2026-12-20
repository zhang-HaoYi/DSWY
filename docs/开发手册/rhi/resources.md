# resources

> 模块文件：`include/rhi/resources.h`（声明） / 无独立 `.cpp`
> 职责：定义 buffer、texture、sampler、shader、pipeline_layout 等接口。
> 交叉链接：[rhi 分支总览](README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/resources.h` 的职责是：定义 buffer、texture、sampler、shader、pipeline_layout 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `buffer` | 缓冲区接口 | 具体后端或调用方按接口使用 |
| `texture` | 纹理接口 | 具体后端或调用方按接口使用 |
| `sampler` | 采样器接口 | 具体后端或调用方按接口使用 |
| `shader` | 着色器接口 | 具体后端或调用方按接口使用 |
| `pipeline_layout` | 管线布局接口 | 具体后端或调用方按接口使用 |
| `graphics_pipeline` | 图形管线接口 | 具体后端或调用方按接口使用 |

设计要点：

- `buffer`：缓冲区接口
- `texture`：纹理接口
- `sampler`：采样器接口
- `shader`：着色器接口

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/resources.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `types.h` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class buffer`

缓冲区接口

无公开字段。

### `class texture`

纹理接口

无公开字段。

### `class sampler`

采样器接口

无公开字段。

### `class shader`

着色器接口

无公开字段。

### `class pipeline_layout`

管线布局接口

无公开字段。

### `class graphics_pipeline`

图形管线接口

无公开字段。

### `class compute_pipeline`

计算管线接口

无公开字段。

### `class command_pool`

命令池接口

无公开字段。

### `class command_buffer`

命令缓冲区接口

无公开字段。

### `class fence`

同步对象接口

无公开字段。

### `class semaphore`

同步对象接口

无公开字段。

### `class swapchain`

交换链接口

无公开字段。

### `class render_pass`

渲染通道接口

无公开字段。

### `class framebuffer`

帧缓冲区接口

无公开字段。

## 4. API 参考

### `buffer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~buffer() = default` | 无 | `析构` | 未提供说明 |
| `virtual void* map() = 0` | 无 | `void*` | 映射内存 |
| `virtual void unmap() = 0` | 无 | `void` | 未提供说明 |
| `virtual size_t get_size() const = 0` | 无 | `size_t` | 获取大小 |
| `virtual buffer_type get_type() const = 0` | 无 | `buffer_type` | 获取缓冲区类型 |
| `virtual bool readback_data(void* dst, size_t size, size_t offset = 0) = 0` | dst: void*, size: size_t, offset: size_t = 0 | `bool` | GPU→CPU 读回缓冲区内容 @param dst 目标内存指针（由调用方分配） @param size 读回字节数 @param offset 读回起始偏移 @return true 成功 OpenGL: glGetNamedBufferSubData 或 glMapNamedBufferRange(GL_MAP_READ_BIT) DX12: Map READBACK heap → memcpy → Unmap |
| `virtual void set_overflow(bool )` | bool: bool | `void` | ===== 显存溢出模式接口（VRAM 卸载）===== 默认空实现（非池化后端 / 无溢出支持时安全退化，行为与原来完全一致）： 溢出缓冲数据驻留主机内存（gpu_tensor.host_data），VRAM 仅在「使用期」 （upload→dispatch→download）分配 |
| `virtual bool is_overflow() const` | 无 | `bool` | 未提供说明 |
| `public: buffer() = default` | 无 | `public:` | 未提供说明 |
| `virtual bool ensure_storage() { return true; }` | 无 | `bool` | 确保 VRAM 已分配（存储被释放时重新分配） |
| `virtual void release_storage() {}` | 无 | `void` | 释放 VRAM 但保留对象句柄（数据仍驻留主机内存，可后续 ensure_storage 重建） |
| `virtual bool is_storage_released() const { return false; }` | 无 | `bool` | 查询存储是否已释放（VRAM 未分配） |

### `texture`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~texture() = default` | 无 | `析构` | 未提供说明 |
| `virtual texture_type get_type() const = 0` | 无 | `texture_type` | 获取纹理信息 |
| `virtual texture_format get_format() const = 0` | 无 | `texture_format` | 未提供说明 |
| `virtual extents3d get_extents() const = 0` | 无 | `extents3d` | 未提供说明 |
| `virtual uint32_t get_mip_levels() const = 0` | 无 | `uint32_t` | 未提供说明 |
| `virtual uint32_t get_array_layers() const = 0` | 无 | `uint32_t` | 未提供说明 |
| `virtual void upload_data(const void* data, uint32_t mip_level = 0) = 0` | data: const void*, mip_level: uint32_t = 0 | `void` | 上传纹理数据（跨后端统一接口） |
| `virtual void* get_native_handle() const = 0` | 无 | `void*` | 获取原生句柄（用于后端间桥接） OpenGL: 返回 GLuint 纹理ID DX12: 返回 ID3D12Resource* |
| `virtual bool readback_pixels( void* dst, texture_format fmt, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t mip_level = 0 ) = 0` | dst: void*, fmt: texture_format, x: uint32_t, y: uint32_t, w: uint32_t, h: uint32_t, mip_level: uint32_t = 0 | `bool` | GPU→CPU 纹理像素读回 @param dst 目标内存（由调用方分配） @param fmt 目标像素格式 @param x,y,w,h 读回区域（全范围传 0,0,extents.width,extents.height） @param mip_level 多级渐进层级 @return true 成功 OpenGL: glGetTextureImage DX12: CopyTextureRegion → staging READBACK buffer → memcpy |
| `public: texture() = default` | 无 | `public:` | 未提供说明 |

### `sampler`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~sampler() = default` | 无 | `析构` | 未提供说明 |
| `public: sampler() = default` | 无 | `public:` | 未提供说明 |

### `shader`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~shader() = default` | 无 | `析构` | 未提供说明 |
| `public: shader() = default` | 无 | `public:` | 未提供说明 |

### `pipeline_layout`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~pipeline_layout() = default` | 无 | `析构` | 未提供说明 |
| `virtual void bind_descriptor_set(descriptor_set* set, uint32_t set_index = 0) = 0` | set: descriptor_set*, set_index: uint32_t = 0 | `void` | 未提供说明 |
| `virtual descriptor_set* get_descriptor_set(uint32_t set_index = 0) const = 0` | set_index: uint32_t = 0 | `descriptor_set*` | 未提供说明 |
| `public: pipeline_layout() = default` | 无 | `public:` | 未提供说明 |

### `graphics_pipeline`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~graphics_pipeline() = default` | 无 | `析构` | 未提供说明 |
| `public: graphics_pipeline() = default` | 无 | `public:` | 未提供说明 |

### `compute_pipeline`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~compute_pipeline() = default` | 无 | `析构` | 未提供说明 |
| `public: compute_pipeline() = default` | 无 | `public:` | 未提供说明 |

### `command_pool`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~command_pool() = default` | 无 | `析构` | 未提供说明 |
| `virtual std::unique_ptr<command_buffer> create_command_buffer() = 0` | 无 | `std::unique_ptr<command_buffer>` | 创建命令缓冲区 |
| `public: command_pool() = default` | 无 | `public:` | 未提供说明 |

### `command_buffer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~command_buffer() = default` | 无 | `析构` | 未提供说明 |
| `virtual void begin() = 0` | 无 | `void` | 命令记录 |
| `virtual void end() = 0` | 无 | `void` | 未提供说明 |
| `virtual void resource_barrier() = 0` | 无 | `void` | 资源屏障（基类接口，支持跨后端） |
| `virtual void uav_barrier(buffer& )` | buffer&: buffer& | `void` | UAV 写后内存可见性屏障（DX12 需要，其他后端默认空操作） |
| `virtual void transition_resource( texture& tex, resource_state old_state, resource_state new_state ) = 0; virtual void transition_resource( buffer& buf, resource_state old_state, resource_state new_state ) = 0; virtual void draw(uint32_t vertex_count, uint32_t instance_count = 1) = 0; virtual void draw_indexed(uint32_t index_count, uint32_t instance_count = 1, uint32_t first_index = 0, int32_t vertex_offset = 0, uint32_t first_instance = 0) = 0; virtual void dispatch(uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z) = 0; virtual void bind_compute_pipeline( compute_pipeline* pipeline, pipeline_layout* layout ) = 0; virtual void bind_compute_descriptor_set( descriptor_set* set, uint32_t set_index = 0 ) = 0; virtual void set_compute_root_constants( uint32_t binding_index, uint32_t count, const void* data ) = 0; virtual bool submit_and_wait() = 0; virtual bool submit_deferred(uint64_t& out_token)` | tex: texture&, old_state: resource_state, resource_state new_state ): resource_state new_state ) = 0; virtual void transition_resource( buffer& buf, old_state: resource_state, resource_state new_state ): resource_state new_state ) = 0; virtual void draw(uint32_t vertex_count, uint32_t instance_count = 1): uint32_t instance_count = 1) = 0; virtual void draw_indexed(uint32_t index_count, instance_count: uint32_t = 1, first_index: uint32_t = 0, vertex_offset: int32_t = 0, uint32_t first_instance = 0): uint32_t first_instance = 0) = 0; virtual void dispatch(uint32_t group_count_x, group_count_y: uint32_t, uint32_t group_count_z): uint32_t group_count_z) = 0; virtual void bind_compute_pipeline( compute_pipeline* pipeline, pipeline_layout* layout ): pipeline_layout* layout ) = 0; virtual void bind_compute_descriptor_set( descriptor_set* set, uint32_t set_index = 0 ): uint32_t set_index = 0 ) = 0; virtual void set_compute_root_constants( uint32_t binding_index, count: uint32_t, const void* data ) = 0; virtual bool submit_and_wait(): const void* data ) = 0; virtual bool submit_and_wait() = 0; virtual bool submit_deferred(uint64_t& out_token | `void` | 资源状态转换（跨后端统一接口） |
| `public: command_buffer() = default` | 无 | `public:` | 未提供说明 |
| `virtual void transition_resource( texture& tex, resource_state old_state, resource_state new_state ) = 0` | tex: texture&, old_state: resource_state, new_state: resource_state | `void` | 资源状态转换（跨后端统一接口） |
| `virtual void transition_resource( buffer& buf, resource_state old_state, resource_state new_state ) = 0` | buf: buffer&, old_state: resource_state, new_state: resource_state | `void` | 未提供说明 |
| `virtual void draw(uint32_t vertex_count, uint32_t instance_count = 1) = 0` | vertex_count: uint32_t, instance_count: uint32_t = 1 | `void` | 绘制命令 |
| `virtual void draw_indexed(uint32_t index_count, uint32_t instance_count = 1, uint32_t first_index = 0, int32_t vertex_offset = 0, uint32_t first_instance = 0) = 0` | index_count: uint32_t, instance_count: uint32_t = 1, first_index: uint32_t = 0, vertex_offset: int32_t = 0, first_instance: uint32_t = 0 | `void` | 未提供说明 |
| `virtual void dispatch(uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z) = 0` | group_count_x: uint32_t, group_count_y: uint32_t, group_count_z: uint32_t | `void` | 计算命令 |
| `virtual void bind_compute_pipeline( compute_pipeline* pipeline, pipeline_layout* layout ) = 0` | pipeline: compute_pipeline*, layout: pipeline_layout* | `void` | 绑定计算管线和管线布局 OpenGL: 记录 program + layout，dispatch 时 glUseProgram DX12: cmd_list->SetComputeRootSignature + SetPipelineState |
| `virtual void bind_compute_descriptor_set( descriptor_set* set, uint32_t set_index = 0 ) = 0` | set: descriptor_set*, set_index: uint32_t = 0 | `void` | 绑定描述符集（包含 UBO/SSBO/texture 等资源绑定） OpenGL: 记录 set，dispatch 时绑定 UBO/SSBO 到 shader DX12: cmd_list->SetComputeRootDescriptorTable |
| `virtual void set_compute_root_constants( uint32_t binding_index, uint32_t count, const void* data ) = 0` | binding_index: uint32_t, count: uint32_t, data: const void* | `void` | 推送常量 / 根常量 OpenGL: 记录，dispatch 时 glUniform* 或 glProgramUniform* DX12: cmd_list->SetComputeRoot32BitConstants |
| `virtual bool submit_and_wait() = 0` | 无 | `bool` | 提交命令并等待 GPU 完成 OpenGL: glFinish() DX12: ExecuteCommandLists + fence wait |
| `virtual bool submit_deferred(uint64_t& out_token) { out_token = k_deferred_invalid_token; bool ok = submit_and_wait(); out_token = ok ? k_deferred_completed_token : k_deferred_invalid_token; return ok; }` | ok: uint64_t& out_token) { out_token = k_deferred_invalid_token; bool = submit_and_wait( | `bool` | ===== T2-A：延迟提交（提交不等待）——批尾同步收窄(T5)/亚批流水(T13)基建 ===== 提交命令但不阻塞等 GPU：DX12 = ExecuteCommandLists + Signal（返回 DIRECT 队列 fence 值，wait 只等该值 = 提交时刻前缀，非整卡 wait） |
| `virtual bool wait_deferred(uint64_t token) { (void)token; return true; }` | void: uint64_t token) { ( | `bool` | 等待 submit_deferred 返回的句柄至 GPU 完成（超时/失败返回 false） |
| `virtual std::string take_last_error() { return {}; }` | 无 | `std::string` | 取走并清空后端记录的最近错误描述（如 GL 错误码 + 组数/绑定点/缓冲字节数等上下文细节） 默认无记录（返回空串） |
| `virtual void copy_buffer(const buffer& src, const buffer& dst, size_t size) = 0` | src: const buffer&, dst: const buffer&, size: size_t | `void` | 复制命令 |
| `virtual void copy_buffer_to_texture(const buffer& src, texture& dst) = 0` | src: const buffer&, dst: texture& | `void` | 未提供说明 |
| `virtual void clear_color(texture& texture, const clear_value& value) = 0` | texture: texture&, value: const clear_value& | `void` | 清除命令 |
| `virtual void clear_depth_stencil(texture& texture, float depth, uint32_t stencil) = 0` | texture: texture&, depth: float, stencil: uint32_t | `void` | 未提供说明 |
| `virtual void begin_render_pass(const render_pass& render_pass, const framebuffer& framebuffer) = 0` | render_pass: const render_pass&, framebuffer: const framebuffer& | `void` | 渲染命令 |
| `virtual void end_render_pass() = 0` | 无 | `void` | 未提供说明 |
| `virtual void bind_graphics_pipeline(graphics_pipeline* pipeline, pipeline_layout* layout = nullptr) = 0` | pipeline: graphics_pipeline*, layout: pipeline_layout* = nullptr | `void` | 绑定图形管线 |
| `virtual void bind_vertex_buffer(uint32_t binding, buffer& buf, size_t offset = 0, size_t stride = 0) = 0` | binding: uint32_t, buf: buffer&, offset: size_t = 0, stride: size_t = 0 | `void` | 绑定顶点缓冲区 |
| `virtual void bind_index_buffer(buffer& buf, size_t offset = 0, index_type type = index_type::uint32) = 0` | buf: buffer&, offset: size_t = 0, type: index_type = index_type::uint32 | `void` | 绑定索引缓冲区 |
| `virtual void set_viewport(float x, float y, float width, float height, float min_depth = 0.0f, float max_depth = 1.0f) = 0` | x: float, y: float, width: float, height: float, min_depth: float = 0.0f, max_depth: float = 1.0f | `void` | 设置视口 |
| `virtual void set_scissor(int32_t x, int32_t y, uint32_t width, uint32_t height) = 0` | x: int32_t, y: int32_t, width: uint32_t, height: uint32_t | `void` | 设置裁剪矩形 |
| `virtual void set_graphics_uniform_matrix4f( uint32_t location, const float* matrix ) = 0` | location: uint32_t, matrix: const float* | `void` | 设置图形管线 uniform 4x4 矩阵 OpenGL: glProgramUniformMatrix4fv DX12: SetGraphicsRoot32BitConstants |
| `virtual void set_graphics_uniform_int( uint32_t location, int value ) = 0` | location: uint32_t, value: int | `void` | 设置图形管线 uniform int OpenGL: glProgramUniform1i DX12: SetGraphicsRoot32BitConstant |
| `virtual void bind_graphics_texture( uint32_t slot, texture* tex ) = 0` | slot: uint32_t, tex: texture* | `void` | 绑定纹理到指定槽位 OpenGL: glActiveTexture(GL_TEXTURE0 + slot) + glBindTexture DX12: SetGraphicsRootDescriptorTable |
| `virtual void bind_graphics_texture_table( uint32_t first_slot, texture* const* textures, uint32_t count )` | first_slot: uint32_t, textures: texture* const*, count: uint32_t | `void` | 一次绑定多张贴图到连续槽位（T2b，2026-12-19）。**非纯虚、带默认实现**：默认体循环 count 次调 bind_graphics_texture(first_slot + i, textures[i])，textures 为空或 count 为 0 直接返回。**槽位契约**：textures[i] 落到 first_slot + i 槽，非零 first_slot 是受支持用法（不是保留值），DX12 覆写按同一偏移落槽 ⇒ 同一调用在两后端落到同一组槽位。差异边界：默认实现不触碰 first_slot 之前的槽位，DX12 覆写因描述符表从 t0 起整体映射，会把这些低位槽填成本批第一个有效 SRV 的占位描述符。GL / WebUI / 调试包装不写 override 即走默认体，行为与逐次调旧接口逐位一致；DX12 覆写为设备级共享 SRV 表堆 + 一次描述符表绑定，详见 include/rhi/directx12/README.md §12b |
| `virtual void set_blend_state( bool enabled, blend_factor src_color = blend_factor::src_alpha, blend_factor dst_color = blend_factor::one_minus_src_alpha, blend_factor src_alpha = blend_factor::one, blend_factor dst_alpha = blend_factor::one_minus_src_alpha ) = 0` | enabled: bool, src_color: blend_factor = blend_factor::src_alpha, dst_color: blend_factor = blend_factor::one_minus_src_alpha, src_alpha: blend_factor = blend_factor::one, dst_alpha: blend_factor = blend_factor::one_minus_src_alpha | `void` | 启用/禁用混合，设置混合因子 OpenGL: glEnable(GL_BLEND) + glBlendFuncSeparate DX12: 在 PSO 中预设，此处仅开关 |
| `virtual void set_blend_color( float r, float g, float b, float a ) = 0` | r: float, g: float, b: float, a: float | `void` | 设置混合常量色 OpenGL: glBlendColor DX12: OMSetBlendFactor |

### `fence`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~fence() = default` | 无 | `析构` | 未提供说明 |
| `virtual void wait() = 0` | 无 | `void` | 未提供说明 |
| `virtual void reset() = 0` | 无 | `void` | 未提供说明 |
| `virtual bool is_signaled() = 0` | 无 | `bool` | 未提供说明 |
| `public: fence() = default` | 无 | `public:` | 未提供说明 |

### `semaphore`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~semaphore() = default` | 无 | `析构` | 未提供说明 |
| `public: semaphore() = default` | 无 | `public:` | 未提供说明 |

### `swapchain`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~swapchain() = default` | 无 | `析构` | 未提供说明 |
| `virtual uint32_t acquire_next_image() = 0` | 无 | `uint32_t` | 未提供说明 |
| `virtual void present(uint32_t image_index) = 0` | image_index: uint32_t | `void` | 未提供说明 |
| `virtual extents2d get_extents() const = 0` | 无 | `extents2d` | 未提供说明 |
| `virtual uint32_t get_image_count() const = 0` | 无 | `uint32_t` | 未提供说明 |
| `virtual std::unique_ptr<texture> get_image(uint32_t index) = 0` | index: uint32_t | `std::unique_ptr<texture>` | 未提供说明 |
| `public: swapchain() = default` | 无 | `public:` | 未提供说明 |

### `render_pass`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~render_pass() = default` | 无 | `析构` | 未提供说明 |
| `public: render_pass() = default` | 无 | `public:` | 未提供说明 |

### `framebuffer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~framebuffer() = default` | 无 | `析构` | 未提供说明 |
| `virtual extents2d get_extents() const = 0` | 无 | `extents2d` | 未提供说明 |
| `public: framebuffer() = default` | 无 | `public:` | 未提供说明 |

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

