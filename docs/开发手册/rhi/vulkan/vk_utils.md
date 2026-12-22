# vk_utils

> 模块文件：`include/rhi/vulkan/vk_utils.h`（header-only，全 inline）
> 职责：Vulkan 后端通用工具层——C15 Validation 注入与消息回调、枚举/格式映射、队列族挑选与适配器选择策略、特性查询（`vk_features` 表数据源）、内存类型查找、`vk_gpu_core` 共享核心状态与 staging 拷贝助手。
> 交叉链接：[vk_backend](vk_backend.md)、[vk_context](vk_context.md)、[vk_device](vk_device.md)、[vk_resources](vk_resources.md)、[vk_buffer_pool](vk_buffer_pool.md)、[vk_vram_monitor](vk_vram_monitor.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| Validation 注入（C15） | 请求判定、VK_LAYER_PATH 注入、layer/扩展可用性校验、debug messenger 创建/销毁、进程级 error/warning 计数器 | `vk_context::initialize` 消费；测试以 `vk_validation_error_count()` 断言零 error |
| 枚举/格式映射 | `texture_format→VkFormat`、buffer/texture usage→Vk 标志、filter/address/compare→Vk 枚举、texel 字节数、aspect | `vk_buffer`/`vk_texture`/`vk_sampler` 消费 |
| 队列族/适配器 | 三队列族挑选（graphics/compute/copy，为 T5 铺路）、物理设备打分选择 | `vk_context::pick_physical_device` 消费 |
| 特性查询 | `vkGetPhysicalDeviceFeatures2` 链 Vulkan11/12/13 结构 + 设备扩展枚举 → `vk_features` 表 | `vk_context` 填表 + 写进程缓存；`vk_device::supports_feature` 消费（C14） |
| `vk_gpu_core` | 实例/设备/队列共享状态、内存分配跟踪、内部 immediate submit | context 持有（shared_ptr）；device/资源/池/监视器共享 |
| staging 拷贝助手 | host↔device-local buffer 的一次性提交拷贝 | `vk_buffer`（device-local 路径）消费 |

设计要点：

- **全 inline、函数局部静态**：与 `backend_registry` 同款手法——跨 TU 同址、无静态初始化顺序问题、无 ODR 分裂（计数器/缓存单例）。
- **C15 显式失败**：请求 validation 时 layer 缺失/枚举失败/debug utils 扩展缺失/ messenger 创建失败，一律使 `initialize()` 返回 false，禁止静默跳过。
- **不硬编码环境路径**：VK_LAYER_PATH 自动注入仅在「已加载 vulkan-1.dll 同目录确有 `VkLayer_khronos_validation.json`」时进行（`VK_LAYER_PATH` 会**替换** loader 默认搜索，指向无 manifest 目录反而破坏发现）；vcpkg 布局由测试 CMake 以 `VK_LAYER_PATH` 显式提供（目录从 `Vulkan_LIBRARY` 推导）。

## 2. 引入方式与依赖

```cpp
#include <rhi/vulkan/vk_utils.h>   // 仅 MYLIB_RHI_HAS_VULKAN 构建有效
```

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `vk_backend.h` | `vk_features` 表 + `set_vk_features_cache` |
| `#include` | `../types.h` | RHI 枚举 / `rhi_error` |
| `#include` | `../../message/print.hpp` | 日志落仓库体系 |
| `#include` | `<vulkan/vulkan.h>` | Vk 原生类型（T4 起 vk 头可含 SDK 头；`vk_backend.h` 本身仍不含） |
| `#include` | `<windows.h>`（_WIN32） | 环境变量/模块路径 API（`WIN32_LEAN_AND_MEAN`+`NOMINMAX`） |

头文件整体包在 `#if defined(MYLIB_RHI_HAS_VULKAN)` 内；非 vk 构建不引入任何 Vulkan 符号。

## 3. 类型定义

### `struct vk_validation_counters` / `vk_validation_state()`

进程级 validation 消息计数（函数局部静态单例）：`errors` / `warnings` / `infos` / `messenger_created`（`std::atomic<uint64_t>`）。测试夹具在每用例 `set_up` 前 `vk_validation_reset_counters()` 清零，用例末尾断言 `vk_validation_error_count()==0`（C15 门禁口径）。

### `struct vk_queue_family_indices`

| 字段 | 类型 | 说明 |
|---|---|---|
| `graphics` | `uint32_t` | 必需（无则设备不可用，`valid()` false） |
| `compute` / `transfer` | `uint32_t` | 优先独立族，回退共享 graphics 族（`VK_QUEUE_FAMILY_IGNORED` 表示无） |
| `dedicated_compute` / `dedicated_transfer` | `bool` | 是否为独立族（T5 三队列并行判据） |
| `unique_families()` | 方法 | 去重族列表（`VkDeviceQueueCreateInfo` 用） |

### `struct vk_physical_candidate`

物理设备候选（枚举结果 + 打分输入）：`index/name/vendor_id/type/score/has_graphics/dedicated_compute/dedicated_transfer/memory_budget_ext`。

### `struct vk_feature_query_result`

`VkPhysicalDeviceFeatures core`（`vkCreateDevice::pEnabledFeatures` 用）+ `vk_features table`（C14 表）。

### `struct vk_gpu_core`（后端核心共享状态）

| 分组 | 字段 | 说明 |
|---|---|---|
| 实例/调试 | `instance` / `debug_messenger` / `validation_active` | messenger 必须先于 instance 销毁 |
| 设备 | `physical` / `device` / `props` / `core_features` / `mem_props` / `features_table` | `features_table` = C14 supports_feature 基准 |
| 队列 | `graphics_family/compute_family/transfer_family` + `dedicated_*` + 三个 `VkQueue` | T5 三队列铺路 |
| 扩展 | `has_memory_budget_ext` | 设备扩展枚举结果 |
| 分配跟踪 | `alloc_mutex` / `alloc_sizes` / `allocated_bytes` | `vk_vram_monitor` used 口径数据源 |
| 内部提交 | `immed_mutex` / `immed_pool` + `immediate_submit()` | graphics 族命令池，互斥串行 + fence 等待 |
| 方法 | `create_immediate_pool` / `allocate_memory` / `free_memory` / `own_allocated_bytes` / `shutdown` | `shutdown` 幂等：wait idle → 池 → device → 分配账清零 → messenger → instance |

生命周期：`vk_context` 创建并以 `shared_ptr` 与 `vk_device`/资源/池/监视器共享；销毁顺序契约 = 资源 → device → context（与 GL/DX12 一致），`~vk_gpu_core` 兜底 `shutdown()`。

### `struct vk_temp_host_buffer`

immediate 拷贝的临时 host 缓冲（`buffer/memory/size`），由 `vk_create_temp_host_buffer` / `vk_destroy_temp_host_buffer` 配对管理。

## 4. API 参考

### 错误处理

| API | 说明 |
|---|---|
| `vk_result_string(VkResult)` | 结果码转可读文案 |
| `vk_check(VkResult, const char*)` | 失败抛 `rhi_error`（含文案 + 结果码） |

### C15 Validation

| API | 说明 |
|---|---|
| `vk_validation_requested()` | 请求判定：`MYLIB_RHI_VK_VALIDATION=1/on/enable/true` 强制开；`0/off/disable/false` 强制关；未设置 → debug 默认开、Release 默认关 |
| `vk_validation_error_count()/warning_count()/info_count()/reset_counters()` | 进程级计数（门禁断言口径） |
| `mylib::debug::env_on` / `vk_env_set` | 读统一走 debug/env.hpp 的原始值重载，写保留薄封装（跨平台） |
| `vk_ensure_layer_search_path()` | VK_LAYER_PATH best-effort 注入（见上「不硬编码」） |
| `vk_validation_layer_satisfied(layers, missing)` | 纯判定：枚举结果含 `VK_LAYER_KHRONOS_validation`？（可单测） |
| `vk_validation_layer_available(missing)` | 真实枚举 + 判定（枚举失败按不满足处理） |
| `vk_instance_extension_available(name)` | instance 扩展可用性 |
| `vk_debug_utils_callback` / `vk_debug_messenger_create_info()` | 消息回调（落 `print` 体系）+ 创建信息 |
| `vk_create_debug_messenger` / `vk_destroy_debug_messenger` | 动态函数创建/销毁（失败返回 false + err） |

### 映射

`vk_to_format`、`vk_format_texel_size`、`vk_format_aspect`、`vk_to_buffer_usage`、`vk_to_memory_property`、`vk_to_image_usage`、`vk_to_filter`、`vk_to_address_mode`、`vk_to_compare_op`、`vk_to_image_type`、`vk_to_image_view_type`——全部纯函数。

### 队列/适配器/特性/内存

| API | 说明 |
|---|---|
| `vk_select_queue_families(phys)` | 三族挑选（独立 compute/transfer 优先） |
| `vk_enumerate_device_extension_names` / `vk_has_extension` | 设备扩展枚举与判存 |
| `vk_enumerate_physical_candidates(inst)` / `vk_score_physical_device` / `vk_choose_physical_device` | 枚举 + 打分 + 选型（-1 = 无可用） |
| `vk_query_features(phys, props)` | `vk_features` 表 + raw core 特性（C14 数据源） |
| `vk_features_lookup(table, name)` | 字符串→字段（表外 false） |
| `vk_find_memory_type(phys, bits, required, preferred)` | 内存类型查找（-1 = 无匹配） |

### staging 拷贝

| API | 说明 |
|---|---|
| `vk_copy_host_to_buffer(core, dst, off, src, size)` | host → device-local（临时 staging + immediate submit） |
| `vk_copy_buffer_to_host(core, src, off, dst, size)` | device-local → host（同上反向） |

## 5. 行为详解

### 5.1 C15 注入与失败链

```
vk_validation_requested()
  ├─ 环境变量强制开/关（优先）
  └─ 未设置：_DEBUG → 开；Release → 关
vk_context::initialize（请求时）：
  ① vk_ensure_layer_search_path()   ← VK_LAYER_PATH 未设置才注入（manifest 存在性先验）
  ② vk_validation_layer_available()  ← 缺失/枚举失败 ⇒ initialize=false（显式失败）
  ③ vk_instance_extension_available(VK_EXT_debug_utils)  ← 缺失 ⇒ false
  ④ vkCreateInstance（带 layer + debug_utils 扩展）
  ⑤ vk_create_debug_messenger       ← proc 空/创建失败 ⇒ false
  ⑥ 回调按严重度累加计数器 + print（error=_err / warning=_war / info=_log）
```

### 5.2 队列族选择策略

1. 第一个含 `VK_QUEUE_GRAPHICS_BIT` 的族 = graphics（无则设备不可用）；
2. 独立 compute = 含 COMPUTE 且 ≠ graphics；否则回退 graphics；
3. 独立 transfer = 含 TRANSFER 且不含 GRAPHICS/COMPUTE（纯拷贝族）；次选非 graphics 的含 TRANSFER 族；否则回退 graphics。

### 5.3 适配器打分

无 graphics / `TYPE_CPU`（软件）→ 不可用（-1）；`DISCRETE_GPU` +100、`INTEGRATED_GPU` +50、`VIRTUAL_GPU` +10、其他 +1；独立 compute +10、独立 transfer +10、`VK_EXT_memory_budget` +5；同分取先枚举者。

### 5.4 vk_features 字段口径（C14）

| 字段 | 来源 |
|---|---|
| `compute_shader` / `uniform_buffer` / `shader_storage_buffer` | Vulkan 核心保证（**无 feature bit**，恒 true） |
| `tessellation` / `geometry_shader` / `multi_draw_indirect` / `texture_filter_anisotropic` / `texture_compression_bc` | `vkGetPhysicalDeviceFeatures2` 对应 bit |
| `raytracing` / `mesh_shader` / `conservative_rasterization` | 设备扩展枚举（`VK_KHR_acceleration_structure`/`VK_KHR_ray_query`/`VK_KHR_ray_tracing_pipeline`、`VK_EXT_mesh_shader`/`VK_NV_mesh_shader`、`VK_EXT_conservative_rasterization`） |
| `timeline_semaphore` / `descriptor_indexing` / `dynamic_rendering` | 1.2/1.3 特性结构 bit（按设备版本条件链入）或扩展名回退 |

### 5.5 immediate submit

`vk_gpu_core::immediate_submit(record)`：持 `immed_mutex` → 分配主命令缓冲（ONE_TIME_SUBMIT）→ 录制 → fence 提交到 `graphics_queue` → `vkWaitForFences` → 释放。T4 staging 拷贝/纹理上传读回的唯一提交通道；T5 正式 command pool 落地后内部路径可换轨（接口不变）。

## 6. 常见问题

**Q：为什么不把 VK_LAYER_PATH 硬编码到 vcpkg 目录？**
A：`VK_LAYER_PATH` 会**替换** loader 默认搜索路径；硬编码环境路径既不可移植，指向错误时还会破坏 registry/默认发现。库内只做「loader 同目录且 manifest 存在」的无害注入；测试进程由 CMake 以从 `Vulkan_LIBRARY` 推导的路径显式提供（`tests/rhi/CMakeLists.txt`），生产宿主可自行设置。

**Q：为什么 used 显存口径不取硬件 heapUsage？**
A：本机硬件报告存在固定缺陷（恒 100%，用户确认），不自洽、不可作断言基准；`vk_vram_monitor` 的 used 取本后端自分配跟踪（见 [vk_vram_monitor](vk_vram_monitor.md)），硬件原始值仅作诊断。

**Q：`immediate_submit` 与 T5 的 command buffer 什么关系？**
A：它是 T4 的内部一次性提交通道（原生 VkCommandBuffer + fence），不经过 `rhi::command_pool` 抽象；T5 落地正式录制/三队列后，内部拷贝路径可换轨，`vk_buffer`/`vk_texture` 的外部行为不变。
