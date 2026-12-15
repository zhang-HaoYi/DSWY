# vk_device

> 模块文件：`include/rhi/vulkan/vk_device.h`（header-only，全 inline）
> 职责：Vulkan 设备实现——`rhi::device` 资源工厂（buffer/texture/sampler/fence/semaphore 真实现，T5–T8 占位抛 `not_implemented`）、`supports_feature` 诚实口径（C14）、`get_device_info` 真实查询、上传/读回（含批量读回）、原生队列族访问（T5 铺路）。
> 交叉链接：[device](../device.md)、[vk_context](vk_context.md)、[vk_resources](vk_resources.md)、[vk_backend](vk_backend.md)、[vk_utils](vk_utils.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [API 参考](#3-api-参考)
4. [行为详解](#4-行为详解)
5. [常见问题](#5-常见问题)

## 1. 模块定位

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `vk_device : device` | 全套工厂 + 特性/信息查询 + 上传读回 | `vk_context::get_device()` 创建；持 `shared_ptr<vk_gpu_core>` |
| `vk_fence : fence` | 原生 `VkFence`（wait/reset/is_signaled） | `create_fence` |
| `vk_semaphore : semaphore` | 原生 `VkSemaphore`（空接口不动，vk 自建子类） | `create_semaphore` |
| T5–T8 占位 | `create_shader/pipeline_layout/graphics·compute_pipeline/command_pool/descriptor_pool/swapchain/render_pass/framebuffer` | 抛 `rhi_error("not_implemented: vk … （Tn）")`——**不含**「未注册」子串，与 C9 信号可区分 |

## 2. 引入方式与依赖

```cpp
#include <rhi/vulkan/vk_device.h>   // 仅 MYLIB_RHI_HAS_VULKAN 构建有效
```

依赖：`../device.h`（抽象面）、`vk_resources.h`（buffer/texture/sampler）、`vk_utils.h`（`vk_gpu_core`/映射/拷贝）、`vk_backend.h`（特性表）、`message/print.hpp`。

## 3. API 参考

### T4 真实现工厂

| API | 说明 |
|---|---|
| `create_buffer(size, type, usage, properties)` | → `vk_buffer`（见 [vk_resources](vk_resources.md)） |
| `create_texture(type, format, extents, mips, layers, usage)` | → `vk_texture`；无 `VkFormat` 的格式抛 `rhi_error` |
| `create_sampler(mag, min, u, v, w, compare)` | → `vk_sampler` |
| `create_fence(signaled)` / `create_semaphore()` | → `vk_fence` / `vk_semaphore` |
| `create_staging_buffer(size, type, direction)` | host_visible+coherent 的 `vk_buffer`（direction 不改变分配） |

### 特性 / 信息

| API | 说明 |
|---|---|
| `supports_feature(name)` | `vk_features_lookup(core->features_table, name)`；表外字符串一律 false（C14） |
| `get_features_table()` | 设备特性表引用（与 `get_vk_features()` 进程缓存同源） |
| `get_device_info()` | 见「行为详解」（真实 `vkPhysicalDeviceLimits` 查询） |
| `supports_texture_format(fmt)` | `vk_to_format`（无格式 → false）+ `vkGetPhysicalDeviceFormatProperties` 非零能力 |

### 上传 / 读回

| API | 说明 |
|---|---|
| `upload_buffer_to_gpu(staging, data, size)` | `ensure_storage`（C4 链路）→ host-visible map 写 / device-local 内部 staging 拷贝 |
| `download_buffer_from_gpu(staging, out, size)` | `ensure_storage` → `vkQueueWaitIdle`（对齐 GL `glFinish` 语义）→ map 读 / 内部拷贝读 |
| `download_buffers_from_gpu(reqs)` | **覆写批量**：参数预检 → 一次 `vkQueueWaitIdle` → 逐条读（N 次全同步收敛为 1 次，对齐 GL 批量优化） |
| `upload_to_device_local(dst, data, size)` / `readback_from_device_local(src, out, size)` | vk 原生扩展：device-local 缓冲的 staging 往返 |

### vk 原生扩展

`get_core()`、`get_vk_device()`、`get_physical_device()`、`graphics/compute/transfer_queue_family()`、`has_dedicated_compute/transfer_queue()`。

## 4. 行为详解

### 4.1 get_device_info 字段口径（全部真实查询）

| device_info 字段 | 来源 |
|---|---|
| `device_name` | `VkPhysicalDeviceProperties::deviceName` |
| `max_compute_work_group_size` | `limits.maxComputeWorkGroupSize[0]`（与 GL 的 X 口径一致） |
| `max_compute_work_group_count[3]` | `limits.maxComputeWorkGroupCount[0..2]` |
| `max_compute_shared_memory_size` | `limits.maxComputeSharedMemorySize`（单位字节，单个 workgroup 的 LDS 上限） |
| `max_storage_buffer_size` | `limits.maxStorageBufferRange` |
| `dedicated_video_memory` | `VkPhysicalDeviceMemoryProperties` 中 `DEVICE_LOCAL` 堆容量合计 |
| `dedicated_system_memory` | 非 `DEVICE_LOCAL` 堆容量合计 |

（对比：DX12 侧为保守占位默认；vk 按 C3/C5 原生能力取真值，测试以独立重查逐项断言。）

### 4.2 supports_feature 诚实口径（C14）

映射与 [vk_utils](vk_utils.md) §5.4 字段口径表一致：core bit 直取、核心保证字段恒 true、扩展门控字段查扩展/版本。测试 `supports_feature_honest_consistency` 以独立重查的 `vkGetPhysicalDeviceFeatures2` + 设备扩展枚举三方比对，并断言表外字符串（`variable_rate_shading`/`sampler_feedback`/`tiled_resources` 等 GL/DX12 专属项）一律 false。

### 4.3 T5–T8 占位语义

未实现工厂一律抛 `not_implemented: vk <api> 尚未实现（Tn …）`，**不静默返回空**；文案不含「未注册」，与 C9 两类信号可区分。T5（command/render_pass/framebuffer）、T6（pipeline/descriptor）、T7（shader）、T8（swapchain）逐任务替换。

## 5. 常见问题

**Q：为什么 download 要 `vkQueueWaitIdle`？**
A：与 GL 的 `glFinish` 同语义（读回前确保 GPU 写完成）。T5 落地 fence/延迟提交后可收敛为按提交点等待；当前口径保证正确性优先。

**Q：`upload_buffer_to_gpu` 对 device-local 缓冲为何也能工作？**
A：自动转内部 staging 拷贝（vk 原生能力面）；GL 只能 map、DX12 走 COPY 队列——RHI 抹平差异，vk 内部按原生取最佳（C1/C3）。

**Q：staging 的 direction 参数被忽略了吗？**
A：vk 内存类型由 `host_visible` 语义决定，upload/readback 共用同一 host 可见缓冲（与 GL 同口径）；`direction` 保留为接口兼容参数（不改变分配）。
