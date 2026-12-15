# device

> 模块文件：`include/rhi/device.h`（声明） / 无独立 `.cpp`
> 职责：定义 device_info、device、download_request 等接口。
> 交叉链接：[rhi 分支总览](README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/device.h` 的职责是：定义 device_info、device、download_request 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `device_info` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `device` | 生命周期：device → resources（device 必须比其创建的所有资源存活更久） | 具体后端或调用方按接口使用 |
| `download_request` | 调用方须已关批（不在 Compute 段录制中调用） | 具体后端或调用方按接口使用 |

设计要点：

- `device`：生命周期：device → resources（device 必须比其创建的所有资源存活更久）
- `download_request`：调用方须已关批（不在 Compute 段录制中调用）

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/device.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `types.h` | 由源码声明引入 |
| `#include` | `descriptor_set.h` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `staging_direction`

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `upload` | `0` | CPU → GPU |
| `readback` | `1` | GPU → CPU |
| `bidirectional` | `2` | 未提供说明 |

### `struct device_info`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `device_name` | `std::string` | `见定义` | 未提供说明 |
| `max_compute_work_group_size` | `uint32_t` | `0` | 未提供说明 |
| `max_compute_work_group_count` | `uint32_t max_compute_work_group_count[3]` | `见定义` | GL: GL_MAX_COMPUTE_WORK_GROUP_COUNT（X 可达 2^31-1，Y/Z 通常 65535） |
| `max_compute_shared_memory_size` | `uint32_t` | `0` | 单个 workgroup 可用的共享内存（LDS）上限，单位字节；0 = 未知，调用方按保守值 32768 兜底。GL: GL_MAX_COMPUTE_SHARED_MEMORY_SIZE（0x8262，GL 4.3 核心）；VK: `VkPhysicalDeviceLimits::maxComputeSharedMemorySize`；DX12 无用户可寻址 LDS，恒为 0 |
| `max_storage_buffer_size` | `size_t` | `0` | SSBO 上限。GL: GL_MAX_SHADER_STORAGE_BLOCK_SIZE；DX12 无 GL 式 SSBO，上报硬件单资源地址上限 `2^MaxGPUVirtualAddressBitsPerResource - 1` |
| `dedicated_video_memory` | `size_t` | `0` | 专用显存。DX12 按 LUID 取 DXGI adapter desc；GL 走 NVX/monitor |
| `backend` | `backend_type` | `backend_type::none` | **T10.2 追加**：这些能力值对应的后端 |
| `feature_level` | `uint32_t` | `0` | **T10.2 追加**：`major*10+minor` 编码（DX12 12_2 ⇒ 122；0 = 未知） |
| `feature_level_name` | `std::string` | `""` | **T10.2 追加**：可读名（`12_2` 等；空 = 未知） |
| `fp16_device_support` | `bool` | `false` | **T10.2 追加**：设备/驱动层支持原生 fp16（DX12 `OPTIONS4.Native16BitShaderOpsSupported`） |
| `fp16_shader_compiler_available` | `bool` | `false` | **T10.2 追加**：编译链可用（DX12 DXC cs_6_2 + 16bit-types 预检） |
| `fp16_native_available` | `bool` | `false` | **T10.2 追加**：上面两层的交集 = 真正可运行的 native fp16 |
| `compute_queue_count` | `uint32_t` | `0` | **T10.2 追加**：独立 compute 队列数（0 = 无/未知） |

> **T10.2 变更（2026-11-20）**：上表后 8 个字段全部**追加在既有字段之后**（位置与语义向后兼容，不改前三个既有字段的含义）；能力键查询走 `device::supports_capability(key)`，与图形特性表 `supports_feature` 分工。语义、实测值与单测见 [gpu_backend.md](../../ai/neural_network/v3/gpu_backend.md) §2。

### `class device`

生命周期：device → resources（device 必须比其创建的所有资源存活更久）

无公开字段。

### `struct download_request`

调用方须已关批（不在 Compute 段录制中调用）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `staging` | `buffer*` | `nullptr` | 未提供说明 |
| `out_data` | `void*` | `nullptr` | 未提供说明 |
| `size` | `size_t` | `0` | 未提供说明 |

## 4. API 参考

### `device`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~device() = default` | 无 | `析构` | 未提供说明 |
| `virtual std::unique_ptr<buffer> create_buffer( size_t size, buffer_type type, buffer_usage usage, memory_property properties ) = 0` | size: size_t, type: buffer_type, usage: buffer_usage, properties: memory_property | `std::unique_ptr<buffer>` | 创建缓冲区 |
| `virtual std::unique_ptr<texture> create_texture( texture_type type, texture_format format, extents3d extents, uint32_t mip_levels, uint32_t array_layers, texture_usage usage ) = 0` | type: texture_type, format: texture_format, extents: extents3d, mip_levels: uint32_t, array_layers: uint32_t, usage: texture_usage | `std::unique_ptr<texture>` | 创建纹理 |
| `virtual std::unique_ptr<sampler> create_sampler( filter_mode mag_filter, filter_mode min_filter, address_mode address_u, address_mode address_v, address_mode address_w, compare_op compare_op = compare_op::never ) = 0` | mag_filter: filter_mode, min_filter: filter_mode, address_u: address_mode, address_v: address_mode, address_w: address_mode, compare_op: compare_op = compare_op::never | `std::unique_ptr<sampler>` | 创建采样器 |
| `virtual std::unique_ptr<shader> create_shader( const std::string& shader_code, const std::string& entry_point ) = 0` | shader_code: const std::string&, entry_point: const std::string& | `std::unique_ptr<shader>` | 创建着色器 |
| `virtual std::unique_ptr<pipeline_layout> create_pipeline_layout() = 0` | 无 | `std::unique_ptr<pipeline_layout>` | 创建着色器 |
| `virtual std::unique_ptr<graphics_pipeline> create_graphics_pipeline( const graphics_pipeline_create_info& create_info, shader* vertex_shader, shader* fragment_shader, pipeline_layout* layout, render_pass* render_pass ) = 0` | create_info: const graphics_pipeline_create_info&, vertex_shader: shader*, fragment_shader: shader*, layout: pipeline_layout*, render_pass: render_pass* | `std::unique_ptr<graphics_pipeline>` | 创建图形管线 |
| `virtual std::unique_ptr<compute_pipeline> create_compute_pipeline( shader* compute_shader, pipeline_layout* layout ) = 0` | compute_shader: shader*, layout: pipeline_layout* | `std::unique_ptr<compute_pipeline>` | 创建计算管线 |
| `virtual std::unique_ptr<command_pool> create_command_pool() = 0` | 无 | `std::unique_ptr<command_pool>` | 创建计算管线 |
| `virtual std::unique_ptr<descriptor_pool> create_descriptor_pool( const descriptor_pool_create_info& create_info ) = 0` | create_info: const descriptor_pool_create_info& | `std::unique_ptr<descriptor_pool>` | 创建计算管线 |
| `virtual std::unique_ptr<fence> create_fence(bool signaled = false) = 0` | signaled: bool = false | `std::unique_ptr<fence>` | 创建计算管线 |
| `virtual std::unique_ptr<semaphore> create_semaphore() = 0` | 无 | `std::unique_ptr<semaphore>` | 创建计算管线 |
| `virtual std::unique_ptr<swapchain> create_swapchain( void* window_handle, extents2d extents ) = 0` | window_handle: void*, extents: extents2d | `std::unique_ptr<swapchain>` | 创建计算管线 |
| `virtual std::unique_ptr<render_pass> create_render_pass( const render_pass_create_info& create_info ) = 0` | create_info: const render_pass_create_info& | `std::unique_ptr<render_pass>` | 创建计算管线 |
| `virtual std::unique_ptr<framebuffer> create_framebuffer( render_pass* render_pass, extents2d extents ) = 0` | render_pass: render_pass*, extents: extents2d | `std::unique_ptr<framebuffer>` | 创建帧缓冲区 |
| `virtual backend_type get_backend_type() const = 0` | 无 | `backend_type` | 创建帧缓冲区 |
| `virtual bool supports_feature(const std::string& feature) const = 0` | feature: const std::string& | `bool` | 图形特性表（固定 10 项，诚实口径、表外 false） |
| `virtual bool supports_capability(const std::string& capability) const` | capability: const std::string& | `bool` | **T10.2 新增**：可扩展能力键（`fp16_native` / `fp16_device` / `fp16_compiler` / `compute_queue` / `feature_level_12_0` / `feature_level_12_1` / `feature_level_12_2` / `ssbo_size_reported` / `vram_reported`），非纯虚、默认由 `device_info` 派生，未知键一律 false |
| `virtual device_info get_device_info() const = 0` | 无 | `device_info` | 创建帧缓冲区 |
| `virtual bool supports_texture_format(texture_format format) const = 0` | format: texture_format | `bool` | 创建帧缓冲区 |
| `virtual std::unique_ptr<buffer> create_staging_buffer( size_t size, buffer_type type = buffer_type::storage, staging_direction direction = staging_direction::bidirectional ) = 0` | size: size_t, type: buffer_type = buffer_type::storage, direction: staging_direction = staging_direction::bidirectional | `std::unique_ptr<buffer>` | 创建帧缓冲区 |
| `virtual bool upload_buffer_to_gpu( buffer* staging, const void* data, size_t size ) = 0` | staging: buffer*, data: const void*, size: size_t | `bool` | 创建帧缓冲区 |
| `virtual bool begin_upload_batch()` | 无 | `bool` | 创建帧缓冲区 |
| `virtual bool end_upload_batch()` | 无 | `bool` | 创建帧缓冲区 |
| `public: device() = default` | 无 | `public:` | 未提供说明 |
| `virtual bool is_upload_batch_active() const { return false; }` | 无 | `bool` | 创建帧缓冲区 |
| `virtual bool download_buffer_from_gpu( buffer* staging, void* out_data, size_t size ) = 0` | staging: buffer*, out_data: void*, size: size_t | `bool` | 创建帧缓冲区 |
| `virtual bool download_buffers_from_gpu(const std::vector<download_request>& reqs) { for (const auto& r : reqs) { if (!download_buffer_from_gpu(r.staging, r.out_data, r.size)) return false; } return true; }` | const std::vector<download_request>& reqs) { for (const auto& r : reqs) { if (!download_buffer_from_gpu(r.staging, r.out_data, r.size): const std::vector<download_request>& reqs) { for (const auto& r : reqs) { if (!download_buffer_from_gpu(r.staging, r.out_data, r.size) | `bool` | 创建帧缓冲区 |

## 5. 行为详解

该模块没有独立实现文件。内联方法的行为以头文件定义为准，后端行为由各后端实现决定。

边界与并发约定：

| 项目 | 约定 |
|---|---|
| 生命周期 | `device` 必须比其创建的资源存活更久 |
| 线程 | 设备接口按调用方串行使用；批量上传窗口非线程安全 |
| 资源 | 指针或句柄的生命周期由创建方管理 |

## 6. 常见问题

**为什么返回值需要逐项检查？**  
源码没有统一异常通道，失败分支通过 `false`、`nullptr` 或空对象返回。

**头文件中的默认参数是否可以省略？**  
签名中带有默认值的参数可以省略，省略后的行为等同于在调用处显式传入该默认值。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。

