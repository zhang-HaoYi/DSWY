# debug_device

> 模块文件：`include/rhi/debug/debug_device.h`（声明） / 无独立 `.cpp`
> 职责：定义 debug_device 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

> **R1b 起：关闭态整头消失。** 本头受整头 `#if DSWY_RHI_DEBUG_ENABLE` 包裹 —— `DSWY_RHI_DEBUG_ENABLE=0` 时
> 本模块的类型 / 函数 / 字符串**全部不存在**（C3 关闭态零成本），包含本头的 TU 在关闭态下只拿到宏层。
> 例外：`perf_timeline.h` **不做**整头包裹，它由自有开关 `DSWY_PERF_TIMELINE` 控制（T1 契约，且被
> `dx12_perf_timeline.h` / `dx12_backend_register.cpp` / `profile_layer.cpp` 真实包含）。
> 运行期级别 `debug_level` 与 `RHI_TRACE` 宏在**两态都存在**，定义点见 [rhi_debug_config](rhi_debug_config.md)。

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/debug/debug_device.h` 的职责是：定义 debug_device 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `debug_device` | 调试设备包装器 | 具体后端或调用方按接口使用 |

设计要点：

- `debug_device`：调试设备包装器

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/debug/debug_device.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `debug_resource.h` | 由源码声明引入 |
| `#include` | `../device.h` | 由源码声明引入 |
| `#include` | `sstream` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `dswy_rhi` 决定。

## 3. 类型定义

### `class debug_device`

调试设备包装器

无公开字段。

## 4. API 参考

### `debug_device`

继承关系：`public device`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~debug_device() override` | 无 | `析构` | 未提供说明 |
| `public: debug_device(std::unique_ptr<device> inner_device) : inner(std::move(inner_device)) { RHI_DEBUG_INFO("调试设备已创建"); }` | std::unique_ptr<device> inner_device) : inner(std::move(inner_device)) { RHI_DEBUG_INFO("调试设备已创建": std::unique_ptr<device> inner_device) : inner(std::move(inner_device)) { RHI_DEBUG_INFO("调试设备已创建" | `public:` | 未提供说明 |
| `RHI_DEBUG_INFO("调试设备已创建")` | "调试设备已创建": "调试设备已创建" | `构造` | 未提供说明 |
| `RHI_DEBUG_INFO("调试设备已销毁")` | "调试设备已销毁": "调试设备已销毁" | `构造` | 未提供说明 |
| `resource_tracker::get_instance().check_leaks()` | ).check_leaks(: ).check_leaks( | `构造` | 在销毁前检查资源泄漏 |
| `std::unique_ptr<buffer> create_buffer( size_t size, buffer_type type, buffer_usage usage, memory_property properties ) override { RHI_DEBUG_API_CALL("device::create_buffer"); std::ostringstream oss; oss << "创建缓冲区 - 大小: " << size << ", 类型: " << static_cast<int>(type) << ", 用法: " << static_cast<int>(usage); RHI_DEBUG_VERBOSE(oss.str()); try { auto inner_buffer = inner->create_buffer(size, type, usage, properties); return std::make_unique<debug_buffer>(std::move(inner_buffer)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建缓冲区失败: ") + e.what()); throw; } }` | size: size_t, type: buffer_type, usage: buffer_usage, inner_buffer: memory_property properties ) override { RHI_DEBUG_API_CALL("device::create_buffer"); std::ostringstream oss; oss << "创建缓冲区 - 大小: " << size << ", 类型: " << static_cast<int>(type) << ", 用法: " << static_cast<int>(usage); RHI_DEBUG_VERBOSE(oss.str()); try { auto = inner->create_buffer(size, type, usage, properties); return std::make_unique<debug_buffer>(std::move(inner_buffer)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建缓冲区失败: ") + e.what() | `std::unique_ptr<buffer>` | 创建缓冲区 |
| `RHI_DEBUG_API_CALL("device::create_buffer")` | "device::create_buffer": "device::create_buffer" | `构造` | 未提供说明 |
| `RHI_DEBUG_VERBOSE(oss.str())` | oss.str(): oss.str() | `构造` | 未提供说明 |
| `auto inner_buffer = inner->create_buffer(size, type, usage, properties)` | size: size, type: type, usage: usage, properties: properties | `auto inner_buffer = inner->` | 未提供说明 |
| `RHI_DEBUG_ERROR(std::string("创建缓冲区失败: ") + e.what())` | std::string("创建缓冲区失败: ") + e.what(): std::string("创建缓冲区失败: ") + e.what() | `构造` | 未提供说明 |
| `std::unique_ptr<texture> create_texture( texture_type type, texture_format format, extents3d extents, uint32_t mip_levels, uint32_t array_layers, texture_usage usage ) override { RHI_DEBUG_API_CALL("device::create_texture"); std::ostringstream oss; oss << "创建纹理 - 类型: " << static_cast<int>(type) << ", 格式: " << static_cast<int>(format) << ", 尺寸: " << extents.width << "x" << extents.height << "x" << extents.depth << ", Mip层级: " << mip_levels << ", 数组层: " << array_layers; RHI_DEBUG_VERBOSE(oss.str()); try { auto inner_texture = inner->create_texture(type, format, extents, mip_levels, array_layers, usage); return std::make_unique<debug_texture>(std::move(inner_texture)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建纹理失败: ") + e.what()); throw; } }` | type: texture_type, format: texture_format, extents: extents3d, mip_levels: uint32_t, array_layers: uint32_t, inner_texture: texture_usage usage ) override { RHI_DEBUG_API_CALL("device::create_texture"); std::ostringstream oss; oss << "创建纹理 - 类型: " << static_cast<int>(type) << ", 格式: " << static_cast<int>(format) << ", 尺寸: " << extents.width << "x" << extents.height << "x" << extents.depth << ", Mip层级: " << mip_levels << ", 数组层: " << array_layers; RHI_DEBUG_VERBOSE(oss.str()); try { auto = inner->create_texture(type, format, extents, mip_levels, array_layers, usage); return std::make_unique<debug_texture>(std::move(inner_texture)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建纹理失败: ") + e.what() | `std::unique_ptr<texture>` | 创建纹理 |
| `RHI_DEBUG_API_CALL("device::create_texture")` | "device::create_texture": "device::create_texture" | `构造` | 未提供说明 |
| `auto inner_texture = inner->create_texture(type, format, extents, mip_levels, array_layers, usage)` | type: type, format: format, extents: extents, mip_levels: mip_levels, array_layers: array_layers, usage: usage | `auto inner_texture = inner->` | 未提供说明 |
| `RHI_DEBUG_ERROR(std::string("创建纹理失败: ") + e.what())` | std::string("创建纹理失败: ") + e.what(): std::string("创建纹理失败: ") + e.what() | `构造` | 未提供说明 |
| `std::unique_ptr<sampler> create_sampler( filter_mode mag_filter, filter_mode min_filter, address_mode address_u, address_mode address_v, address_mode address_w, compare_op compare_op = compare_op::never ) override { RHI_DEBUG_API_CALL("device::create_sampler"); std::ostringstream oss; oss << "创建采样器 - 放大过滤: " << static_cast<int>(mag_filter) << ", 缩小过滤: " << static_cast<int>(min_filter); RHI_DEBUG_VERBOSE(oss.str()); try { auto inner_sampler = inner->create_sampler(mag_filter, min_filter, address_u, address_v, address_w, compare_op); return std::make_unique<debug_sampler>(std::move(inner_sampler)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建采样器失败: ") + e.what()); throw; } }` | mag_filter: filter_mode, min_filter: filter_mode, address_u: address_mode, address_v: address_mode, address_w: address_mode, inner_sampler: compare_op compare_op = compare_op::never ) override { RHI_DEBUG_API_CALL("device::create_sampler"); std::ostringstream oss; oss << "创建采样器 - 放大过滤: " << static_cast<int>(mag_filter) << ", 缩小过滤: " << static_cast<int>(min_filter); RHI_DEBUG_VERBOSE(oss.str()); try { auto = inner->create_sampler(mag_filter, min_filter, address_u, address_v, address_w, compare_op); return std::make_unique<debug_sampler>(std::move(inner_sampler)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建采样器失败: ") + e.what() | `std::unique_ptr<sampler>` | 创建采样器 |
| `RHI_DEBUG_API_CALL("device::create_sampler")` | "device::create_sampler": "device::create_sampler" | `构造` | 未提供说明 |
| `auto inner_sampler = inner->create_sampler(mag_filter, min_filter, address_u, address_v, address_w, compare_op)` | mag_filter: mag_filter, min_filter: min_filter, address_u: address_u, address_v: address_v, address_w: address_w, compare_op: compare_op | `auto inner_sampler = inner->` | 未提供说明 |
| `RHI_DEBUG_ERROR(std::string("创建采样器失败: ") + e.what())` | std::string("创建采样器失败: ") + e.what(): std::string("创建采样器失败: ") + e.what() | `构造` | 未提供说明 |
| `std::unique_ptr<shader> create_shader( const std::string& shader_code, const std::string& entry_point ) override { RHI_DEBUG_API_CALL("device::create_shader"); RHI_DEBUG_VERBOSE("创建着色器 - 入口点: " + entry_point); try { auto inner_shader = inner->create_shader(shader_code, entry_point); return std::make_unique<debug_shader>(std::move(inner_shader)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建着色器失败: ") + e.what()); throw; } }` | shader_code: const std::string&, inner_shader: const std::string& entry_point ) override { RHI_DEBUG_API_CALL("device::create_shader"); RHI_DEBUG_VERBOSE("创建着色器 - 入口点: " + entry_point); try { auto = inner->create_shader(shader_code, entry_point); return std::make_unique<debug_shader>(std::move(inner_shader)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建着色器失败: ") + e.what() | `std::unique_ptr<shader>` | 创建着色器 |
| `RHI_DEBUG_API_CALL("device::create_shader")` | "device::create_shader": "device::create_shader" | `构造` | 未提供说明 |
| `RHI_DEBUG_VERBOSE("创建着色器 - 入口点: " + entry_point)` | entry_point: "创建着色器 - 入口点: " + | `构造` | 未提供说明 |
| `auto inner_shader = inner->create_shader(shader_code, entry_point)` | shader_code: shader_code, entry_point: entry_point | `auto inner_shader = inner->` | 未提供说明 |
| `RHI_DEBUG_ERROR(std::string("创建着色器失败: ") + e.what())` | std::string("创建着色器失败: ") + e.what(): std::string("创建着色器失败: ") + e.what() | `构造` | 未提供说明 |
| `std::unique_ptr<pipeline_layout> create_pipeline_layout() override { RHI_DEBUG_API_CALL("device::create_pipeline_layout"); try { auto inner_layout = inner->create_pipeline_layout(); return std::make_unique<debug_pipeline_layout>(std::move(inner_layout)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建管线布局失败: ") + e.what()); throw; } }` | inner_layout: ) override { RHI_DEBUG_API_CALL("device::create_pipeline_layout"); try { auto = inner->create_pipeline_layout(); return std::make_unique<debug_pipeline_layout>(std::move(inner_layout)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建管线布局失败: ") + e.what() | `std::unique_ptr<pipeline_layout>` | 创建管线布局 |
| `RHI_DEBUG_API_CALL("device::create_pipeline_layout")` | "device::create_pipeline_layout": "device::create_pipeline_layout" | `构造` | 未提供说明 |
| `auto inner_layout = inner->create_pipeline_layout()` | 无 | `auto inner_layout = inner->` | 未提供说明 |
| `RHI_DEBUG_ERROR(std::string("创建管线布局失败: ") + e.what())` | std::string("创建管线布局失败: ") + e.what(): std::string("创建管线布局失败: ") + e.what() | `构造` | 未提供说明 |
| `std::unique_ptr<graphics_pipeline> create_graphics_pipeline( const graphics_pipeline_create_info& create_info, shader* vertex_shader, shader* fragment_shader, const std::unique_ptr<pipeline_layout>& layout, const std::unique_ptr<render_pass>& render_pass ) override { RHI_DEBUG_API_CALL("device::create_graphics_pipeline"); RHI_DEBUG_VERBOSE("创建图形管线: " + create_info.name); try { auto inner_pipeline = inner->create_graphics_pipeline(create_info, vertex_shader, fragment_shader, layout, render_pass); return std::make_unique<debug_graphics_pipeline>(std::move(inner_pipeline)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建图形管线失败: ") + e.what()); throw; } }` | create_info: const graphics_pipeline_create_info&, vertex_shader: shader*, fragment_shader: shader*, layout: const std::unique_ptr<pipeline_layout>&, inner_pipeline: const std::unique_ptr<render_pass>& render_pass ) override { RHI_DEBUG_API_CALL("device::create_graphics_pipeline"); RHI_DEBUG_VERBOSE("创建图形管线: " + create_info.name); try { auto = inner->create_graphics_pipeline(create_info, vertex_shader, fragment_shader, layout, render_pass); return std::make_unique<debug_graphics_pipeline>(std::move(inner_pipeline)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建图形管线失败: ") + e.what() | `std::unique_ptr<graphics_pipeline>` | 创建图形管线 |
| `RHI_DEBUG_API_CALL("device::create_graphics_pipeline")` | "device::create_graphics_pipeline": "device::create_graphics_pipeline" | `构造` | 未提供说明 |
| `RHI_DEBUG_VERBOSE("创建图形管线: " + create_info.name)` | name: "创建图形管线: " + create_info. | `构造` | 未提供说明 |
| `auto inner_pipeline = inner->create_graphics_pipeline(create_info, vertex_shader, fragment_shader, layout, render_pass)` | create_info: create_info, vertex_shader: vertex_shader, fragment_shader: fragment_shader, layout: layout, render_pass: render_pass | `auto inner_pipeline = inner->` | 未提供说明 |
| `RHI_DEBUG_ERROR(std::string("创建图形管线失败: ") + e.what())` | std::string("创建图形管线失败: ") + e.what(): std::string("创建图形管线失败: ") + e.what() | `构造` | 未提供说明 |
| `std::unique_ptr<compute_pipeline> create_compute_pipeline( shader* compute_shader, const std::unique_ptr<pipeline_layout>& layout ) override { RHI_DEBUG_API_CALL("device::create_compute_pipeline"); RHI_DEBUG_VERBOSE("创建计算管线"); try { auto inner_pipeline = inner->create_compute_pipeline(compute_shader, layout); return std::make_unique<debug_compute_pipeline>(std::move(inner_pipeline)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建计算管线失败: ") + e.what()); throw; } }` | compute_shader: shader*, inner_pipeline: const std::unique_ptr<pipeline_layout>& layout ) override { RHI_DEBUG_API_CALL("device::create_compute_pipeline"); RHI_DEBUG_VERBOSE("创建计算管线"); try { auto = inner->create_compute_pipeline(compute_shader, layout); return std::make_unique<debug_compute_pipeline>(std::move(inner_pipeline)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建计算管线失败: ") + e.what() | `std::unique_ptr<compute_pipeline>` | 创建计算管线 |
| `RHI_DEBUG_API_CALL("device::create_compute_pipeline")` | "device::create_compute_pipeline": "device::create_compute_pipeline" | `构造` | 未提供说明 |
| `RHI_DEBUG_VERBOSE("创建计算管线")` | "创建计算管线": "创建计算管线" | `构造` | 未提供说明 |
| `auto inner_pipeline = inner->create_compute_pipeline(compute_shader, layout)` | compute_shader: compute_shader, layout: layout | `auto inner_pipeline = inner->` | 未提供说明 |
| `RHI_DEBUG_ERROR(std::string("创建计算管线失败: ") + e.what())` | std::string("创建计算管线失败: ") + e.what(): std::string("创建计算管线失败: ") + e.what() | `构造` | 未提供说明 |
| `std::unique_ptr<command_pool> create_command_pool() override { RHI_DEBUG_API_CALL("device::create_command_pool"); try { auto inner_pool = inner->create_command_pool(); return std::make_unique<debug_command_pool>(std::move(inner_pool)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建命令池失败: ") + e.what()); throw; } }` | inner_pool: ) override { RHI_DEBUG_API_CALL("device::create_command_pool"); try { auto = inner->create_command_pool(); return std::make_unique<debug_command_pool>(std::move(inner_pool)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建命令池失败: ") + e.what() | `std::unique_ptr<command_pool>` | 创建命令池 |
| `RHI_DEBUG_API_CALL("device::create_command_pool")` | "device::create_command_pool": "device::create_command_pool" | `构造` | 未提供说明 |
| `auto inner_pool = inner->create_command_pool()` | 无 | `auto inner_pool = inner->` | 未提供说明 |
| `RHI_DEBUG_ERROR(std::string("创建命令池失败: ") + e.what())` | std::string("创建命令池失败: ") + e.what(): std::string("创建命令池失败: ") + e.what() | `构造` | 未提供说明 |
| `std::unique_ptr<descriptor_pool> create_descriptor_pool( const descriptor_pool_create_info& create_info ) override { RHI_DEBUG_API_CALL("device::create_descriptor_pool"); try { auto inner_pool = inner->create_descriptor_pool(create_info); return std::make_unique<debug_descriptor_pool>(std::move(inner_pool)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建描述符池失败: ") + e.what()); throw; } }` | inner_pool: const descriptor_pool_create_info& create_info ) override { RHI_DEBUG_API_CALL("device::create_descriptor_pool"); try { auto = inner->create_descriptor_pool(create_info); return std::make_unique<debug_descriptor_pool>(std::move(inner_pool)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建描述符池失败: ") + e.what() | `std::unique_ptr<descriptor_pool>` | 创建描述符池 |
| `RHI_DEBUG_API_CALL("device::create_descriptor_pool")` | "device::create_descriptor_pool": "device::create_descriptor_pool" | `构造` | 未提供说明 |
| `auto inner_pool = inner->create_descriptor_pool(create_info)` | create_info: create_info | `auto inner_pool = inner->` | 未提供说明 |
| `RHI_DEBUG_ERROR(std::string("创建描述符池失败: ") + e.what())` | std::string("创建描述符池失败: ") + e.what(): std::string("创建描述符池失败: ") + e.what() | `构造` | 未提供说明 |
| `std::unique_ptr<fence> create_fence(bool signaled = false) override { RHI_DEBUG_API_CALL("device::create_fence"); std::ostringstream oss; oss << "创建围栏 - 初始状态: " << (signaled ? "已触发" : "未触发"); RHI_DEBUG_VERBOSE(oss.str()); try { auto inner_fence = inner->create_fence(signaled); return std::make_unique<debug_fence>(std::move(inner_fence)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建围栏失败: ") + e.what()); throw; } }` | inner_fence: bool signaled = false) override { RHI_DEBUG_API_CALL("device::create_fence"); std::ostringstream oss; oss << "创建围栏 - 初始状态: " << (signaled ? "已触发" : "未触发"); RHI_DEBUG_VERBOSE(oss.str()); try { auto = inner->create_fence(signaled); return std::make_unique<debug_fence>(std::move(inner_fence)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建围栏失败: ") + e.what() | `std::unique_ptr<fence>` | 创建围栏 |
| `RHI_DEBUG_API_CALL("device::create_fence")` | "device::create_fence": "device::create_fence" | `构造` | 未提供说明 |
| `auto inner_fence = inner->create_fence(signaled)` | signaled: signaled | `auto inner_fence = inner->` | 未提供说明 |
| `RHI_DEBUG_ERROR(std::string("创建围栏失败: ") + e.what())` | std::string("创建围栏失败: ") + e.what(): std::string("创建围栏失败: ") + e.what() | `构造` | 未提供说明 |
| `std::unique_ptr<semaphore> create_semaphore() override { RHI_DEBUG_API_CALL("device::create_semaphore"); try { auto inner_semaphore = inner->create_semaphore(); return std::make_unique<debug_semaphore>(std::move(inner_semaphore)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建信号量失败: ") + e.what()); throw; } }` | inner_semaphore: ) override { RHI_DEBUG_API_CALL("device::create_semaphore"); try { auto = inner->create_semaphore(); return std::make_unique<debug_semaphore>(std::move(inner_semaphore)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建信号量失败: ") + e.what() | `std::unique_ptr<semaphore>` | 创建信号量 |
| `RHI_DEBUG_API_CALL("device::create_semaphore")` | "device::create_semaphore": "device::create_semaphore" | `构造` | 未提供说明 |
| `auto inner_semaphore = inner->create_semaphore()` | 无 | `auto inner_semaphore = inner->` | 未提供说明 |
| `RHI_DEBUG_ERROR(std::string("创建信号量失败: ") + e.what())` | std::string("创建信号量失败: ") + e.what(): std::string("创建信号量失败: ") + e.what() | `构造` | 未提供说明 |
| `std::unique_ptr<swapchain> create_swapchain( void* window_handle, extents2d extents ) override { RHI_DEBUG_API_CALL("device::create_swapchain"); std::ostringstream oss; oss << "创建交换链 - 尺寸: " << extents.width << "x" << extents.height; RHI_DEBUG_VERBOSE(oss.str()); try { auto inner_swapchain = inner->create_swapchain(window_handle, extents); return std::make_unique<debug_swapchain>(std::move(inner_swapchain)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建交换链失败: ") + e.what()); throw; } }` | window_handle: void*, inner_swapchain: extents2d extents ) override { RHI_DEBUG_API_CALL("device::create_swapchain"); std::ostringstream oss; oss << "创建交换链 - 尺寸: " << extents.width << "x" << extents.height; RHI_DEBUG_VERBOSE(oss.str()); try { auto = inner->create_swapchain(window_handle, extents); return std::make_unique<debug_swapchain>(std::move(inner_swapchain)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建交换链失败: ") + e.what() | `std::unique_ptr<swapchain>` | 创建交换链 |
| `RHI_DEBUG_API_CALL("device::create_swapchain")` | "device::create_swapchain": "device::create_swapchain" | `构造` | 未提供说明 |
| `auto inner_swapchain = inner->create_swapchain(window_handle, extents)` | window_handle: window_handle, extents: extents | `auto inner_swapchain = inner->` | 未提供说明 |
| `RHI_DEBUG_ERROR(std::string("创建交换链失败: ") + e.what())` | std::string("创建交换链失败: ") + e.what(): std::string("创建交换链失败: ") + e.what() | `构造` | 未提供说明 |
| `std::unique_ptr<render_pass> create_render_pass( const render_pass_create_info& create_info ) override { RHI_DEBUG_API_CALL("device::create_render_pass"); try { auto inner_render_pass = inner->create_render_pass(create_info); return std::make_unique<debug_render_pass>(std::move(inner_render_pass)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建渲染通道失败: ") + e.what()); throw; } }` | inner_render_pass: const render_pass_create_info& create_info ) override { RHI_DEBUG_API_CALL("device::create_render_pass"); try { auto = inner->create_render_pass(create_info); return std::make_unique<debug_render_pass>(std::move(inner_render_pass)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建渲染通道失败: ") + e.what() | `std::unique_ptr<render_pass>` | 创建渲染通道 |
| `RHI_DEBUG_API_CALL("device::create_render_pass")` | "device::create_render_pass": "device::create_render_pass" | `构造` | 未提供说明 |
| `auto inner_render_pass = inner->create_render_pass(create_info)` | create_info: create_info | `auto inner_render_pass = inner->` | 未提供说明 |
| `RHI_DEBUG_ERROR(std::string("创建渲染通道失败: ") + e.what())` | std::string("创建渲染通道失败: ") + e.what(): std::string("创建渲染通道失败: ") + e.what() | `构造` | 未提供说明 |
| `std::unique_ptr<framebuffer> create_framebuffer( render_pass* render_pass, extents2d extents ) override { RHI_DEBUG_API_CALL("device::create_framebuffer"); std::ostringstream oss; oss << "创建帧缓冲区 - 尺寸: " << extents.width << "x" << extents.height; RHI_DEBUG_VERBOSE(oss.str()); try { auto inner_framebuffer = inner->create_framebuffer(render_pass, extents); return std::make_unique<debug_framebuffer>(std::move(inner_framebuffer)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建帧缓冲区失败: ") + e.what()); throw; } }` | render_pass: render_pass*, inner_framebuffer: extents2d extents ) override { RHI_DEBUG_API_CALL("device::create_framebuffer"); std::ostringstream oss; oss << "创建帧缓冲区 - 尺寸: " << extents.width << "x" << extents.height; RHI_DEBUG_VERBOSE(oss.str()); try { auto = inner->create_framebuffer(render_pass, extents); return std::make_unique<debug_framebuffer>(std::move(inner_framebuffer)); } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("创建帧缓冲区失败: ") + e.what() | `std::unique_ptr<framebuffer>` | 创建帧缓冲区 |
| `RHI_DEBUG_API_CALL("device::create_framebuffer")` | "device::create_framebuffer": "device::create_framebuffer" | `构造` | 未提供说明 |
| `auto inner_framebuffer = inner->create_framebuffer(render_pass, extents)` | render_pass: render_pass, extents: extents | `auto inner_framebuffer = inner->` | 未提供说明 |
| `RHI_DEBUG_ERROR(std::string("创建帧缓冲区失败: ") + e.what())` | std::string("创建帧缓冲区失败: ") + e.what(): std::string("创建帧缓冲区失败: ") + e.what() | `构造` | 未提供说明 |
| `backend_type get_backend_type() const override { return inner->get_backend_type(); }` | ) const override { return inner->get_backend_type(: ) const override { return inner->get_backend_type( | `backend_type` | 获取设备特性 |
| `return inner->get_backend_type()` | 无 | `return inner->` | 未提供说明 |
| `bool supports_feature(const std::string& feature) const override { return inner->supports_feature(feature); }` | feature: const std::string& feature) const override { return inner->supports_feature( | `bool` | 未提供说明 |
| `return inner->supports_feature(feature)` | feature: feature | `return inner->` | 未提供说明 |
| `device* get_inner() const { return inner.get(); }` | ) const { return inner.get(: ) const { return inner.get( | `device*` | 获取内部设备 |
| `return inner.get()` | 无 | `return inner.` | 获取内部设备 |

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

