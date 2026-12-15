# multi_gpu

> 模块文件：`include/rhi/multi_gpu.h`（声明） / 无独立 `.cpp`
> 职责：定义 gpu_adapter_info、gpu_selection_config、gpu_selection_result、gpu_work_item、multi_gpu_config 等接口。
> 交叉链接：[rhi 分支总览](README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/multi_gpu.h` 的职责是：定义 gpu_adapter_info、gpu_selection_config、gpu_selection_result、gpu_work_item、multi_gpu_config 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `gpu_adapter_info` | multi_gpu.h * @brief 多GPU适配器管理及计算着色器高级调度 * * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度） | 具体后端或调用方按接口使用 |
| `gpu_selection_config` | multi_gpu.h * @brief 多GPU适配器管理及计算着色器高级调度 * * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度） | 具体后端或调用方按接口使用 |
| `gpu_selection_result` | multi_gpu.h * @brief 多GPU适配器管理及计算着色器高级调度 * * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度） | 具体后端或调用方按接口使用 |
| `gpu_work_item` | multi_gpu.h * @brief 多GPU适配器管理及计算着色器高级调度 * * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度） | 具体后端或调用方按接口使用 |
| `multi_gpu_config` | multi_gpu.h * @brief 多GPU适配器管理及计算着色器高级调度 * * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度） | 具体后端或调用方按接口使用 |
| `multi_gpu_statistics` | multi_gpu.h * @brief 多GPU适配器管理及计算着色器高级调度 * * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度） | 具体后端或调用方按接口使用 |

设计要点：

- `gpu_adapter_info`：multi_gpu.h * @brief 多GPU适配器管理及计算着色器高级调度 * * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度）
- `gpu_selection_config`：multi_gpu.h * @brief 多GPU适配器管理及计算着色器高级调度 * * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度）
- `gpu_selection_result`：multi_gpu.h * @brief 多GPU适配器管理及计算着色器高级调度 * * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度）
- `gpu_work_item`：multi_gpu.h * @brief 多GPU适配器管理及计算着色器高级调度 * * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度）

与 `runtime::device` 的职责边界（两者共存，不是替换）：

- `runtime::device::GpuProbe`（`include/runtime/device/gpu_info.hpp`，默认注册 nvidia-smi 后端）面向灵枢资源闸门/非图形场景，只给静态容量（`vram_bytes`）+ 设备清单 + 系统 RAM 可用量，**无 `used_bytes`/`usage_pct`**；本模块与 `dx12_vram_monitor`/`gl_vram_monitor`/`vk_vram_monitor` 负责适配器枚举、选择策略与上下文绑定（LUID 对齐）的实时水位监控，供 buffer pool 溢出控制使用。
- `nvidia-smi` 输出不含 LUID，无法与 GL/DX12 上下文所在适配器对齐；用它替代 rhi 监视器会复现 2026-11-01 绑错适配器事故（GL 在独显跑却按核显预算报 100%），故两条链路各守其职，不互相替换。
- `runtime::device::query_gpu_usage`（`include/runtime/device/gpu_discovery.hpp`）是资源闸门侧的容量取数口：nvidia-smi 主腿 + CIM Win32_VideoController 回退，命令腿非零退出/空输出/解析不出都会上抛为 `gpu_usage::probe_failed` 与 `probe_error`，与「确认无 GPU」严格区分；本模块的适配器枚举、选择策略与 LUID 水位监控不依赖它，也不被它替换。

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/multi_gpu.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `types.h` | 由源码声明引入 |
| `#include` | `device.h` | 由源码声明引入 |
| `#include` | `../message/print.hpp` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `functional` | 由源码声明引入 |
| `#include` | `mutex` | 由源码声明引入 |
| `#include` | `atomic` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `gpu_vendor`

multi_gpu.h * @brief 多GPU适配器管理及计算着色器高级调度 * * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度）

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `unknown` | `0` | 未提供说明 |
| `nvidia` | `1` | 未提供说明 |
| `amd` | `2` | 未提供说明 |
| `intel` | `3` | 未提供说明 |
| `microsoft` | `4` | 未提供说明 |
| `qualcomm` | `5` | 未提供说明 |
| `arm` | `6` | 未提供说明 |
| `broadcom` | `7` | 未提供说明 |

### `multi_gpu_mode`

multi_gpu.h * @brief 多GPU适配器管理及计算着色器高级调度 * * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度）

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `disabled` | `0` | 未提供说明 |
| `explicit_afr` | `1` | 未提供说明 |
| `implicit_sfr` | `2` | 未提供说明 |
| `load_balancing` | `3` | 未提供说明 |
| `priority_based` | `4` | 未提供说明 |

### `gpu_priority`

multi_gpu.h * @brief 多GPU适配器管理及计算着色器高级调度 * * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度）

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `low` | `0` | 未提供说明 |
| `medium` | `1` | 未提供说明 |
| `high` | `2` | 未提供说明 |
| `ultra` | `3` | 未提供说明 |

### `gpu_selection_mode`

multi_gpu.h * @brief 多GPU适配器管理及计算着色器高级调度 * * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度）

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `default_gpu` | `0` | 未提供说明 |
| `manual` | `1` | 未提供说明 |
| `best_performance` | `2` | 未提供说明 |
| `most_memory` | `3` | 未提供说明 |
| `prefer_discrete` | `4` | 未提供说明 |
| `prefer_integrated` | `5` | 未提供说明 |

### `struct gpu_adapter_info`

multi_gpu.h * @brief 多GPU适配器管理及计算着色器高级调度 * * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | `见定义` | 未提供说明 |
| `description` | `std::string` | `见定义` | 未提供说明 |
| `vendor` | `gpu_vendor` | `gpu_vendor::unknown` | 未提供说明 |
| `vendor_id` | `uint32_t` | `0` | 未提供说明 |
| `device_id` | `uint32_t` | `0` | 未提供说明 |
| `dedicated_video_memory` | `size_t` | `0` | 未提供说明 |
| `dedicated_system_memory` | `size_t` | `0` | 未提供说明 |
| `shared_system_memory` | `size_t` | `0` | 未提供说明 |
| `adapter_luid` | `uint64_t` | `0` | 未提供说明 |
| `is_software` | `bool` | `false` | 未提供说明 |
| `supports_raytracing` | `bool` | `false` | 未提供说明 |
| `supports_mesh_shader` | `bool` | `false` | 未提供说明 |
| `compute_units` | `uint32_t` | `0` | 未提供说明 |
| `max_work_group_size` | `uint32_t` | `0` | 未提供说明 |

### `struct gpu_selection_config`

multi_gpu.h * @brief 多GPU适配器管理及计算着色器高级调度 * * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `mode` | `gpu_selection_mode` | `gpu_selection_mode::default_gpu` | 未提供说明 |
| `selected_gpu_index` | `uint32_t` | `0` | 未提供说明 |
| `selected_adapter_luid` | `uint64_t` | `0` | 未提供说明 |
| `selected_gpu_name` | `std::string` | `见定义` | 未提供说明 |
| `allow_fallback` | `bool` | `true` | 未提供说明 |
| `enable_multi_gpu_compat` | `bool` | `true` | 未提供说明 |

### `struct gpu_selection_result`

multi_gpu.h * @brief 多GPU适配器管理及计算着色器高级调度 * * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `success` | `bool` | `false` | 未提供说明 |
| `selected_index` | `uint32_t` | `0` | 未提供说明 |
| `selected_name` | `std::string` | `见定义` | 未提供说明 |
| `message` | `std::string` | `见定义` | 未提供说明 |

### `struct gpu_work_item`

multi_gpu.h * @brief 多GPU适配器管理及计算着色器高级调度 * * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `group_count_x` | `uint32_t` | `1` | 未提供说明 |
| `group_count_y` | `uint32_t` | `1` | 未提供说明 |
| `group_count_z` | `uint32_t` | `1` | 未提供说明 |
| `target_gpu_index` | `uint32_t` | `0` | 未提供说明 |
| `priority` | `gpu_priority` | `gpu_priority::medium` | 未提供说明 |
| `user_data` | `void*` | `nullptr` | 未提供说明 |

### `struct multi_gpu_config`

multi_gpu.h * @brief 多GPU适配器管理及计算着色器高级调度 * * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `mode` | `multi_gpu_mode` | `multi_gpu_mode::disabled` | 未提供说明 |
| `enable_load_balancing` | `bool` | `true` | 未提供说明 |
| `enable_affinity_mask` | `bool` | `false` | 未提供说明 |
| `affinity_mask` | `uint32_t` | `0xFFFFFFFF` | 未提供说明 |
| `gpu_load_threshold` | `float` | `0.8f` | 未提供说明 |
| `max_queued_items` | `uint32_t` | `1024` | 未提供说明 |
| `enable_priority_scheduling` | `bool` | `true` | 未提供说明 |

### `struct multi_gpu_statistics`

multi_gpu.h * @brief 多GPU适配器管理及计算着色器高级调度 * * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `active_gpu_count` | `uint32_t` | `0` | 未提供说明 |
| `gpu_utilizations` | `std::vector<float>` | `见定义` | 未提供说明 |
| `queued_work_items` | `std::vector<uint32_t>` | `见定义` | 未提供说明 |
| `completed_work_items` | `std::vector<uint32_t>` | `见定义` | 未提供说明 |
| `total_execution_time_us` | `std::vector<uint64_t>` | `见定义` | 未提供说明 |
| `total_items_processed` | `uint64_t` | `0` | 未提供说明 |
| `items_per_second` | `uint64_t` | `0` | 未提供说明 |

### `class gpu_adapter`

multi_gpu.h * @brief 多GPU适配器管理及计算着色器高级调度 * * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度）

无公开字段。

### `class gpu_selector`

multi_gpu.h * @brief 多GPU适配器管理及计算着色器高级调度 * * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `success` | `result.` | `true` | 未提供说明 |
| `message` | `result.` | `"选择最佳性能GPU"` | 未提供说明 |
| `result` | `return` | `见定义` | 未提供说明 |
| `best_idx` | `size_t` | `0` | 未提供说明 |
| `max_memory` | `size_t` | `0` | 未提供说明 |

### `class multi_gpu_manager`

选择结果已折入 <DX12_Context> "GPU选择信息"块，降级为 _log（写盘保留可追溯）

无公开字段。

### `class compute_shader_advanced`

选择结果已折入 <DX12_Context> "GPU选择信息"块，降级为 _log（写盘保留可追溯）

无公开字段。

## 4. API 参考

### `gpu_work_item`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `std::function<void(void*, bool)> completion_callback` | void*: void*, bool: bool | `构造` | 未提供说明 |

### `gpu_adapter`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual const gpu_adapter_info& get_info() const = 0` | 无 | `const gpu_adapter_info&` | 未提供说明 |
| `virtual std::unique_ptr<device> create_device() = 0` | 无 | `std::unique_ptr<device>` | 未提供说明 |
| `virtual bool is_valid() const = 0` | 无 | `bool` | 未提供说明 |
| `virtual backend_type get_backend_type() const = 0` | 无 | `backend_type` | 未提供说明 |
| `public: virtual ~gpu_adapter() = default` | 无 | `public: virtual ~` | 未提供说明 |

### `gpu_selector`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void set_config(const gpu_selection_config& config)` | config: const gpu_selection_config& | `void` | 未提供说明 |
| `gpu_selection_result select_best_performance_gpu(const std::vector<std::unique_ptr<gpu_adapter>>& adapters) { gpu_selection_result result; size_t best_idx = 0; uint32_t best_score = 0; for (size_t i = 0; i < adapters.size(); ++i) { const auto& info = adapters[i]->get_info(); uint32_t score = calculate_performance_score(info); if (score > best_score) { best_score = score; best_idx = i; } } result.selected_index = static_cast<uint32_t>(best_idx); result.selected_name = adapters[best_idx]->get_info().name` | selected_name: const std::vector<std::unique_ptr<gpu_adapter>>& adapters) { gpu_selection_result result; size_t best_idx = 0; uint32_t best_score = 0; for (size_t i = 0; i < adapters.size(); ++i) { const auto& info = adapters[i]->get_info(); uint32_t score = calculate_performance_score(info); if (score > best_score) { best_score = score; best_idx = i; } } result.selected_index = static_cast<uint32_t>(best_idx); result. = adapters[best_idx]->get_info( | `gpu_selection_result` | 未提供说明 |
| `} gpu_selection_result select_most_memory_gpu(const std::vector<std::unique_ptr<gpu_adapter>>& adapters) { gpu_selection_result result` | adapters: const std::vector<std::unique_ptr<gpu_adapter>>& | `} gpu_selection_result` | 未提供说明 |
| `for (size_t i = 0; i < adapters.size(); ++i) { const auto& info = adapters[i]->get_info(); size_t total_memory = info.dedicated_video_memory + info.dedicated_system_memory; if (total_memory > max_memory) { max_memory = total_memory; best_idx = i; }` | total_memory: size_t i = 0; i < adapters.size(); ++i) { const auto& info = adapters[i]->get_info(); size_t = info.dedicated_video_memory + info.dedicated_system_memory; if (total_memory > max_memory | `构造` | 未提供说明 |
| `} result.selected_index = static_cast<uint32_t>(best_idx)` | best_idx: best_idx | `} result.selected_index =` | 未提供说明 |
| `result.selected_name = adapters[best_idx]->get_info().name; result.success = true; result.message = "选择最大显存GPU"; return result; } gpu_selection_result select_prefer_discrete_gpu(const std::vector<std::unique_ptr<gpu_adapter>>& adapters) { gpu_selection_result result; for (size_t i = 0` | message: ).name; result.success = true; result. = "选择最大显存GPU"; return result; } gpu_selection_result select_prefer_discrete_gpu(const std::vector<std::unique_ptr<gpu_adapter>>& adapters | `result.selected_name = adapters[best_idx]->` | 未提供说明 |
| `i < adapters.size(); ++i)` | i: ); ++ | `i < adapters.` | 未提供说明 |
| `if (m_config.allow_fallback)` | allow_fallback: m_config. | `构造` | 未提供说明 |
| `uint32_t calculate_performance_score(const gpu_adapter_info& info)` | info: const gpu_adapter_info& | `uint32_t` | 未提供说明 |
| `public: static gpu_selector& instance() { static gpu_selector selector; return selector; }` | 无 | `public: static gpu_selector&` | 未提供说明 |
| `void set_config(const gpu_selection_config& config) { std::lock_guard<std::mutex> lock(m_mutex); m_config = config; m_selection_cached = false; print(MES::_log, "<GPU_Selector> 配置已更新，模式: " + selection_mode_to_string(config.mode)); }` | m_selection_cached: const gpu_selection_config& config) { std::lock_guard<std::mutex> lock(m_mutex); m_config = config; = false; print(MES::_log, "<GPU_Selector> 配置已更新，模式: " + selection_mode_to_string(config.mode): "<GPU_Selector> 配置已更新，模式: " + selection_mode_to_string(config.mode) | `void` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(m_mutex)` | m_mutex: m_mutex | `std::lock_guard<std::mutex>` | 未提供说明 |
| `print(MES::_log, "<GPU_Selector> 配置已更新，模式: " + selection_mode_to_string(config.mode))` | _log: MES::, "<GPU_Selector> 配置已更新，模式: " + selection_mode_to_string(config.mode): "<GPU_Selector> 配置已更新，模式: " + selection_mode_to_string(config.mode) | `构造` | 配置信息已折入 <DX12_Context> "GPU选择信息"块，降级为 _log（写盘保留可追溯） |
| `const gpu_selection_config& get_config() const { return m_config; }` | 无 | `const gpu_selection_config&` | 未提供说明 |
| `gpu_selection_result select_gpu(const std::vector<std::unique_ptr<gpu_adapter>>& adapters) { std::lock_guard<std::mutex> lock(m_mutex); gpu_selection_result result; if (adapters.empty()) { result.message = "没有可用的GPU适配器"; print(MES::_err, "<GPU_Selector> " + result.message); return result; } if (m_selection_cached && m_cached_result.success) { return m_cached_result; } switch (m_config.mode) { case gpu_selection_mode::default_gpu: result = select_default_gpu(adapters); break; case gpu_selection_mode::manual: result = select_manual_gpu(adapters); break; case gpu_selection_mode::best_performance: result = select_best_performance_gpu(adapters); break; case gpu_selection_mode::most_memory: result = select_most_memory_gpu(adapters); break; case gpu_selection_mode::prefer_discrete: result = select_prefer_discrete_gpu(adapters); break; case gpu_selection_mode::prefer_integrated: result = select_prefer_integrated_gpu(adapters); break; default: result = select_default_gpu(adapters); break; } if (result.success) { m_selection_cached = true; m_cached_result = result; print(MES::_log, "<GPU_Selector> 选择GPU: " + result.selected_name + " (索引: " + std::to_string(result.selected_index) + ")"); } return result; }` | message: const std::vector<std::unique_ptr<gpu_adapter>>& adapters) { std::lock_guard<std::mutex> lock(m_mutex); gpu_selection_result result; if (adapters.empty()) { result. = "没有可用的GPU适配器"; print(MES::_err, m_cached_result: "<GPU_Selector> " + result.message); return result; } if (m_selection_cached && m_cached_result.success) { return m_cached_result; } switch (m_config.mode) { case gpu_selection_mode::default_gpu: result = select_default_gpu(adapters); break; case gpu_selection_mode::manual: result = select_manual_gpu(adapters); break; case gpu_selection_mode::best_performance: result = select_best_performance_gpu(adapters); break; case gpu_selection_mode::most_memory: result = select_most_memory_gpu(adapters); break; case gpu_selection_mode::prefer_discrete: result = select_prefer_discrete_gpu(adapters); break; case gpu_selection_mode::prefer_integrated: result = select_prefer_integrated_gpu(adapters); break; default: result = select_default_gpu(adapters); break; } if (result.success) { m_selection_cached = true; = result; print(MES::_log, "<GPU_Selector> 选择GPU: " + result.selected_name + " (索引: " + std::to_string(result.selected_index) + ")": "<GPU_Selector> 选择GPU: " + result.selected_name + " (索引: " + std::to_string(result.selected_index) + ")" | `gpu_selection_result` | 未提供说明 |
| `print(MES::_err, "<GPU_Selector> " + result.message)` | _err: MES::, message: "<GPU_Selector> " + result. | `构造` | 未提供说明 |
| `case gpu_selection_mode::default_gpu: result = select_default_gpu(adapters)` | adapters: adapters | `case gpu_selection_mode::default_gpu: result =` | 未提供说明 |
| `case gpu_selection_mode::manual: result = select_manual_gpu(adapters)` | adapters: adapters | `case gpu_selection_mode::manual: result =` | 未提供说明 |
| `case gpu_selection_mode::best_performance: result = select_best_performance_gpu(adapters)` | adapters: adapters | `case gpu_selection_mode::best_performance: result =` | 未提供说明 |
| `case gpu_selection_mode::most_memory: result = select_most_memory_gpu(adapters)` | adapters: adapters | `case gpu_selection_mode::most_memory: result =` | 未提供说明 |
| `case gpu_selection_mode::prefer_discrete: result = select_prefer_discrete_gpu(adapters)` | adapters: adapters | `case gpu_selection_mode::prefer_discrete: result =` | 未提供说明 |
| `case gpu_selection_mode::prefer_integrated: result = select_prefer_integrated_gpu(adapters)` | adapters: adapters | `case gpu_selection_mode::prefer_integrated: result =` | 未提供说明 |
| `print(MES::_log, "<GPU_Selector> 选择GPU: " + result.selected_name + " (索引: " + std::to_string(result.selected_index) + ")")` | _log: MES::, "<GPU_Selector> 选择GPU: " + result.selected_name + " (索引: " + std::to_string(result.selected_index) + ")": "<GPU_Selector> 选择GPU: " + result.selected_name + " (索引: " + std::to_string(result.selected_index) + ")" | `构造` | 选择结果已折入 <DX12_Context> "GPU选择信息"块，降级为 _log（写盘保留可追溯） |
| `void clear_cache() { std::lock_guard<std::mutex> lock(m_mutex); m_selection_cached = false; }` | m_mutex: ) { std::lock_guard<std::mutex> lock( | `void` | 未提供说明 |
| `bool is_gpu_selected() const { return m_selection_cached && m_cached_result.success; }` | 无 | `bool` | 未提供说明 |
| `uint32_t get_selected_gpu_index() const { return m_cached_result.selected_index; }` | 无 | `uint32_t` | 未提供说明 |
| `private: gpu_selector() = default` | 无 | `private:` | 未提供说明 |
| `~gpu_selector() = default` | 无 | `析构` | 未提供说明 |
| `gpu_selection_result select_default_gpu(const std::vector<std::unique_ptr<gpu_adapter>>& adapters) { gpu_selection_result result; result.selected_index = 0; result.selected_name = adapters[0]->get_info().name; result.success = true; result.message = "使用默认GPU"; return result; }` | selected_name: const std::vector<std::unique_ptr<gpu_adapter>>& adapters) { gpu_selection_result result; result.selected_index = 0; result. = adapters[0]->get_info( | `gpu_selection_result` | 未提供说明 |
| `gpu_selection_result select_manual_gpu(const std::vector<std::unique_ptr<gpu_adapter>>& adapters) { gpu_selection_result result; if (m_config.selected_gpu_index < adapters.size()) { result.selected_index = m_config.selected_gpu_index; result.selected_name = adapters[m_config.selected_gpu_index]->get_info().name; result.success = true; result.message = "手动选择GPU成功"; return result; } if (m_config.selected_adapter_luid != 0) { for (size_t i = 0; i < adapters.size(); ++i) { if (adapters[i]->get_info().adapter_luid == m_config.selected_adapter_luid) { result.selected_index = static_cast<uint32_t>(i); result.selected_name = adapters[i]->get_info().name; result.success = true; result.message = "通过LUID选择GPU成功"; return result; } } } if (!m_config.selected_gpu_name.empty()) { for (size_t i = 0; i < adapters.size(); ++i) { if (adapters[i]->get_info().name.find(m_config.selected_gpu_name) != std::string::npos) { result.selected_index = static_cast<uint32_t>(i); result.selected_name = adapters[i]->get_info().name; result.success = true; result.message = "通过名称选择GPU成功"; return result; } } } if (m_config.allow_fallback) { return select_default_gpu(adapters); } result.message = "手动选择GPU失败，未找到匹配的GPU"; return result; }` | message: const std::vector<std::unique_ptr<gpu_adapter>>& adapters) { gpu_selection_result result; if (m_config.selected_gpu_index < adapters.size()) { result.selected_index = m_config.selected_gpu_index; result.selected_name = adapters[m_config.selected_gpu_index]->get_info().name; result.success = true; result.message = "手动选择GPU成功"; return result; } if (m_config.selected_adapter_luid != 0) { for (size_t i = 0; i < adapters.size(); ++i) { if (adapters[i]->get_info().adapter_luid == m_config.selected_adapter_luid) { result.selected_index = static_cast<uint32_t>(i); result.selected_name = adapters[i]->get_info().name; result.success = true; result.message = "通过LUID选择GPU成功"; return result; } } } if (!m_config.selected_gpu_name.empty()) { for (size_t i = 0; i < adapters.size(); ++i) { if (adapters[i]->get_info().name.find(m_config.selected_gpu_name) != std::string::npos) { result.selected_index = static_cast<uint32_t>(i); result.selected_name = adapters[i]->get_info().name; result.success = true; result. = "通过名称选择GPU成功"; return result; } } } if (m_config.allow_fallback) { return select_default_gpu(adapters | `gpu_selection_result` | 未提供说明 |
| `i < adapters.size()` | 无 | `i < adapters.` | 未提供说明 |
| `const auto& info = adapters[i]->get_info()` | 无 | `const auto& info = adapters[i]->` | 未提供说明 |
| `uint32_t score = calculate_performance_score(info)` | info: info | `uint32_t score =` | 未提供说明 |
| `gpu_selection_result select_most_memory_gpu(const std::vector<std::unique_ptr<gpu_adapter>>& adapters) { gpu_selection_result result; size_t best_idx = 0; size_t max_memory = 0; for (size_t i = 0; i < adapters.size(); ++i) { const auto& info = adapters[i]->get_info(); size_t total_memory = info.dedicated_video_memory + info.dedicated_system_memory; if (total_memory > max_memory) { max_memory = total_memory; best_idx = i; } } result.selected_index = static_cast<uint32_t>(best_idx); result.selected_name = adapters[best_idx]->get_info().name; result.success = true; result.message = "选择最大显存GPU"; return result; }` | selected_name: const std::vector<std::unique_ptr<gpu_adapter>>& adapters) { gpu_selection_result result; size_t best_idx = 0; size_t max_memory = 0; for (size_t i = 0; i < adapters.size(); ++i) { const auto& info = adapters[i]->get_info(); size_t total_memory = info.dedicated_video_memory + info.dedicated_system_memory; if (total_memory > max_memory) { max_memory = total_memory; best_idx = i; } } result.selected_index = static_cast<uint32_t>(best_idx); result. = adapters[best_idx]->get_info( | `gpu_selection_result` | 未提供说明 |
| `gpu_selection_result select_prefer_discrete_gpu(const std::vector<std::unique_ptr<gpu_adapter>>& adapters) { gpu_selection_result result; for (size_t i = 0; i < adapters.size(); ++i) { const auto& info = adapters[i]->get_info(); if (info.vendor == gpu_vendor::nvidia \|\| info.vendor == gpu_vendor::amd) { if (!info.is_software && info.dedicated_video_memory > 0) { result.selected_index = static_cast<uint32_t>(i); result.selected_name = info.name; result.success = true; result.message = "选择独立GPU"; return result; } } } if (m_config.allow_fallback) { return select_best_performance_gpu(adapters); } result.message = "未找到独立GPU"; return result; }` | message: const std::vector<std::unique_ptr<gpu_adapter>>& adapters) { gpu_selection_result result; for (size_t i = 0; i < adapters.size(); ++i) { const auto& info = adapters[i]->get_info(); if (info.vendor == gpu_vendor::nvidia \|\| info.vendor == gpu_vendor::amd) { if (!info.is_software && info.dedicated_video_memory > 0) { result.selected_index = static_cast<uint32_t>(i); result.selected_name = info.name; result.success = true; result. = "选择独立GPU"; return result; } } } if (m_config.allow_fallback) { return select_best_performance_gpu(adapters | `gpu_selection_result` | 未提供说明 |
| `gpu_selection_result select_prefer_integrated_gpu(const std::vector<std::unique_ptr<gpu_adapter>>& adapters) { gpu_selection_result result; for (size_t i = 0; i < adapters.size(); ++i) { const auto& info = adapters[i]->get_info(); if (info.vendor == gpu_vendor::intel) { if (info.dedicated_video_memory == 0 \|\| info.dedicated_video_memory < 512 * 1024 * 1024) { result.selected_index = static_cast<uint32_t>(i); result.selected_name = info.name; result.success = true; result.message = "选择集成GPU"; return result; } } } if (m_config.allow_fallback) { return select_default_gpu(adapters); } result.message = "未找到集成GPU"; return result; }` | message: const std::vector<std::unique_ptr<gpu_adapter>>& adapters) { gpu_selection_result result; for (size_t i = 0; i < adapters.size(); ++i) { const auto& info = adapters[i]->get_info(); if (info.vendor == gpu_vendor::intel) { if (info.dedicated_video_memory == 0 \|\| info.dedicated_video_memory < 512 * 1024 * 1024) { result.selected_index = static_cast<uint32_t>(i); result.selected_name = info.name; result.success = true; result. = "选择集成GPU"; return result; } } } if (m_config.allow_fallback) { return select_default_gpu(adapters | `gpu_selection_result` | 未提供说明 |
| `uint32_t calculate_performance_score(const gpu_adapter_info& info) { uint32_t score = 0; if (info.vendor == gpu_vendor::nvidia) score += 100; else if (info.vendor == gpu_vendor::amd) score += 90; else if (info.vendor == gpu_vendor::intel) score += 50; score += static_cast<uint32_t>(info.dedicated_video_memory / (1024 * 1024 * 100)); if (info.supports_raytracing) score += 20; if (info.supports_mesh_shader) score += 15; if (!info.is_software) score += 30; return score; }` | const gpu_adapter_info& info) { uint32_t score = 0; if (info.vendor == gpu_vendor::nvidia) score += 100; else if (info.vendor == gpu_vendor::amd) score += 90; else if (info.vendor == gpu_vendor::intel) score += 50; score += static_cast<uint32_t>(info.dedicated_video_memory / (1024 * 1024 * 100)); if (info.supports_raytracing) score += 20; if (info.supports_mesh_shader) score +: const gpu_adapter_info& info) { uint32_t score = 0; if (info.vendor == gpu_vendor::nvidia) score += 100; else if (info.vendor == gpu_vendor::amd) score += 90; else if (info.vendor == gpu_vendor::intel) score += 50; score += static_cast<uint32_t>(info.dedicated_video_memory / (1024 * 1024 * 100)); if (info.supports_raytracing) score += 20; if (info.supports_mesh_shader) score + = 15; if (!info.is_software | `uint32_t` | 未提供说明 |
| `public: std::string selection_mode_to_string(gpu_selection_mode mode) { switch (mode) { case gpu_selection_mode::default_gpu: return "默认"; case gpu_selection_mode::manual: return "手动"; case gpu_selection_mode::best_performance: return "最佳性能"; case gpu_selection_mode::most_memory: return "最大显存"; case gpu_selection_mode::prefer_discrete: return "优先独立"; case gpu_selection_mode::prefer_integrated: return "优先集成"; default: return "未知"; } }` | mode: gpu_selection_mode mode) { switch ( | `public: std::string` | 未提供说明 |

### `multi_gpu_manager`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bool initialize(backend_type backend)` | backend: backend_type | `bool` | 未提供说明 |
| `const gpu_adapter_info* get_adapter_info(uint32_t index) const { if (index >= m_adapters.size()) return nullptr; return &m_adapters[index]->get_info()` | uint32_t index) const { if (index >: uint32_t index) const { if (index > = m_adapters.size()) return nullptr; return &m_adapters[index]->get_info( | `const gpu_adapter_info*` | 未提供说明 |
| `} bool create_devices() { std::lock_guard<std::mutex> lock(m_mutex)` | m_mutex: ) { std::lock_guard<std::mutex> lock( | `} bool` | 未提供说明 |
| `m_devices.clear()` | 无 | `m_devices.` | 未提供说明 |
| `for (auto& adapter : m_adapters)` | m_adapters: auto& adapter : | `构造` | 未提供说明 |
| `print(MES::_inf, "<MultiGPU> 创建设备数量: " + std::to_string(m_devices.size())); return !m_devices.empty(); } bool create_device_with_selection()` | _inf: MES::, "<MultiGPU> 创建设备数量: " + std::to_string(m_devices.size())); return !m_devices.empty(); } bool create_device_with_selection(: "<MultiGPU> 创建设备数量: " + std::to_string(m_devices.size())); return !m_devices.empty(); } bool create_device_with_selection( | `构造` | 未提供说明 |
| `bool create_devices_for_crossfire() { std::lock_guard<std::mutex> lock(m_mutex); if (m_adapters.empty()) { print(MES::_err, "<MultiGPU> 没有可用的GPU适配器"); return false; } auto& selector = gpu_selector::instance(); const auto& sel_config = selector.get_config(); m_devices.clear(); if (sel_config.enable_multi_gpu_compat && m_config.mode != multi_gpu_mode::disabled) { for (auto& adapter : m_adapters) { auto device = adapter->create_device(); if (device) { m_devices.push_back(std::move(device)); } } print(MES::_inf, "<MultiGPU> 交火模式创建设备数量: " + std::to_string(m_devices.size())); } else { auto selection_result = selector.select_gpu(m_adapters); if (!selection_result.success) { print(MES::_err, "<MultiGPU> GPU选择失败: " + selection_result.message); return false; } m_primary_gpu_index = selection_result.selected_index; auto device = m_adapters[selection_result.selected_index]->create_device(); if (!device) { print(MES::_err, "<MultiGPU> 创建选中GPU设备失败"); return false; } m_devices.push_back(std::move(device)); print(MES::_inf, "<MultiGPU> 单GPU模式创建设备: " + selection_result.selected_name); } return !m_devices.empty()` | _err: ) { std::lock_guard<std::mutex> lock(m_mutex); if (m_adapters.empty()) { print(MES::, device: "<MultiGPU> 没有可用的GPU适配器"); return false; } auto& selector = gpu_selector::instance(); const auto& sel_config = selector.get_config(); m_devices.clear(); if (sel_config.enable_multi_gpu_compat && m_config.mode != multi_gpu_mode::disabled) { for (auto& adapter : m_adapters) { auto device = adapter->create_device(); if (device) { m_devices.push_back(std::move(device)); } } print(MES::_inf, "<MultiGPU> 交火模式创建设备数量: " + std::to_string(m_devices.size())); } else { auto selection_result = selector.select_gpu(m_adapters); if (!selection_result.success) { print(MES::_err, "<MultiGPU> GPU选择失败: " + selection_result.message); return false; } m_primary_gpu_index = selection_result.selected_index; auto = m_adapters[selection_result.selected_index]->create_device(); if (!device) { print(MES::_err, "<MultiGPU> 创建选中GPU设备失败"); return false; } m_devices.push_back(std::move(device)); print(MES::_inf, "<MultiGPU> 单GPU模式创建设备: " + selection_result.selected_name); } return !m_devices.empty( | `bool` | 未提供说明 |
| `} gpu_adapter* get_selected_adapter() { auto& selector = gpu_selector::instance()` | selector: ) { auto& = gpu_selector::instance( | `} gpu_adapter*` | 未提供说明 |
| `if (!selector.is_gpu_selected())` | !selector.is_gpu_selected(): !selector.is_gpu_selected() | `构造` | 未提供说明 |
| `uint32_t idx = selector.get_selected_gpu_index(); if (idx >= m_adapters.size())` | ); if (idx >: ); if (idx > = m_adapters.size() | `uint32_t idx = selector.` | 未提供说明 |
| `return m_adapters[idx].get(); } uint32_t get_primary_gpu_index() const` | ); } uint32_t get_primary_gpu_index(: ); } uint32_t get_primary_gpu_index( | `return m_adapters[idx].` | 未提供说明 |
| `void set_primary_gpu_index(uint32_t index)` | index: uint32_t | `void` | 未提供说明 |
| `public: static multi_gpu_manager& instance() { static multi_gpu_manager mgr; return mgr; }` | 无 | `public: static multi_gpu_manager&` | 未提供说明 |
| `bool initialize(backend_type backend) { std::lock_guard<std::mutex> lock(m_mutex); if (m_initialized) { print(MES::_war, "<MultiGPU> 管理器已初始化"); return true; } m_backend = backend; m_adapters.clear(); m_devices.clear(); print(MES::_inf, "<MultiGPU> 初始化多GPU管理器，后端: " + backend_type_to_string(backend)); m_initialized = true; return true; }` | _war: backend_type backend) { std::lock_guard<std::mutex> lock(m_mutex); if (m_initialized) { print(MES::, m_backend: "<MultiGPU> 管理器已初始化"); return true; } = backend; m_adapters.clear(); m_devices.clear(); print(MES::_inf, "<MultiGPU> 初始化多GPU管理器，后端: " + backend_type_to_string(backend): "<MultiGPU> 初始化多GPU管理器，后端: " + backend_type_to_string(backend) | `bool` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(m_mutex)` | m_mutex: m_mutex | `std::lock_guard<std::mutex>` | 未提供说明 |
| `print(MES::_war, "<MultiGPU> 管理器已初始化")` | _war: MES::, "<MultiGPU> 管理器已初始化": "<MultiGPU> 管理器已初始化" | `构造` | 未提供说明 |
| `print(MES::_inf, "<MultiGPU> 初始化多GPU管理器，后端: " + backend_type_to_string(backend))` | _inf: MES::, "<MultiGPU> 初始化多GPU管理器，后端: " + backend_type_to_string(backend): "<MultiGPU> 初始化多GPU管理器，后端: " + backend_type_to_string(backend) | `构造` | 未提供说明 |
| `void shutdown() { std::lock_guard<std::mutex> lock(m_mutex); if (!m_initialized) return; m_devices.clear(); m_adapters.clear(); m_initialized = false; m_config.mode = multi_gpu_mode::disabled; print(MES::_inf, "<MultiGPU> 多GPU管理器已关闭"); }` | mode: ) { std::lock_guard<std::mutex> lock(m_mutex); if (!m_initialized) return; m_devices.clear(); m_adapters.clear(); m_initialized = false; m_config. = multi_gpu_mode::disabled; print(MES::_inf, "<MultiGPU> 多GPU管理器已关闭": "<MultiGPU> 多GPU管理器已关闭" | `void` | 未提供说明 |
| `print(MES::_inf, "<MultiGPU> 多GPU管理器已关闭")` | _inf: MES::, "<MultiGPU> 多GPU管理器已关闭": "<MultiGPU> 多GPU管理器已关闭" | `构造` | 未提供说明 |
| `void register_adapter(std::unique_ptr<gpu_adapter> adapter) { if (!adapter \|\| !adapter->is_valid()) { print(MES::_err, "<MultiGPU> 无效的适配器"); return; } std::lock_guard<std::mutex> lock(m_mutex); m_adapters.push_back(std::move(adapter)); print(MES::_inf, "<MultiGPU> 注册GPU适配器: " + std::to_string(m_adapters.size())); }` | std::unique_ptr<gpu_adapter> adapter) { if (!adapter \|\| !adapter->is_valid()) { print(MES::_err, "<MultiGPU> 无效的适配器"); return; } std::lock_guard<std::mutex> lock(m_mutex); m_adapters.push_back(std::move(adapter)); print(MES::_inf, "<MultiGPU> 注册GPU适配器: " + std::to_string(m_adapters.size()): std::unique_ptr<gpu_adapter> adapter) { if (!adapter \|\| !adapter->is_valid()) { print(MES::_err, "<MultiGPU> 无效的适配器"); return; } std::lock_guard<std::mutex> lock(m_mutex); m_adapters.push_back(std::move(adapter)); print(MES::_inf, "<MultiGPU> 注册GPU适配器: " + std::to_string(m_adapters.size()) | `void` | 未提供说明 |
| `print(MES::_err, "<MultiGPU> 无效的适配器")` | _err: MES::, "<MultiGPU> 无效的适配器": "<MultiGPU> 无效的适配器" | `构造` | 未提供说明 |
| `m_adapters.push_back(std::move(adapter))` | std::move(adapter): std::move(adapter) | `m_adapters.` | 未提供说明 |
| `print(MES::_inf, "<MultiGPU> 注册GPU适配器: " + std::to_string(m_adapters.size()))` | _inf: MES::, "<MultiGPU> 注册GPU适配器: " + std::to_string(m_adapters.size()): "<MultiGPU> 注册GPU适配器: " + std::to_string(m_adapters.size()) | `构造` | 未提供说明 |
| `uint32_t get_adapter_count() const { return static_cast<uint32_t>(m_adapters.size()); }` | ) const { return static_cast<uint32_t>(m_adapters.size(): ) const { return static_cast<uint32_t>(m_adapters.size() | `uint32_t` | 未提供说明 |
| `return &m_adapters[index]->get_info()` | 无 | `return &m_adapters[index]->` | 未提供说明 |
| `bool create_devices() { std::lock_guard<std::mutex> lock(m_mutex); m_devices.clear(); for (auto& adapter : m_adapters) { auto device = adapter->create_device(); if (device) { m_devices.push_back(std::move(device)); } } print(MES::_inf, "<MultiGPU> 创建设备数量: " + std::to_string(m_devices.size())); return !m_devices.empty(); }` | device: ) { std::lock_guard<std::mutex> lock(m_mutex); m_devices.clear(); for (auto& adapter : m_adapters) { auto = adapter->create_device(); if (device) { m_devices.push_back(std::move(device)); } } print(MES::_inf, "<MultiGPU> 创建设备数量: " + std::to_string(m_devices.size())); return !m_devices.empty( | `bool` | 未提供说明 |
| `auto device = adapter->create_device()` | 无 | `auto device = adapter->` | 未提供说明 |
| `m_devices.push_back(std::move(device))` | std::move(device): std::move(device) | `m_devices.` | 未提供说明 |
| `print(MES::_inf, "<MultiGPU> 创建设备数量: " + std::to_string(m_devices.size()))` | _inf: MES::, "<MultiGPU> 创建设备数量: " + std::to_string(m_devices.size()): "<MultiGPU> 创建设备数量: " + std::to_string(m_devices.size()) | `构造` | 未提供说明 |
| `return !m_devices.empty()` | 无 | `return !m_devices.` | 未提供说明 |
| `bool create_device_with_selection() { std::lock_guard<std::mutex> lock(m_mutex); if (m_adapters.empty()) { print(MES::_err, "<MultiGPU> 没有可用的GPU适配器"); return false; } auto& selector = gpu_selector::instance(); auto selection_result = selector.select_gpu(m_adapters); if (!selection_result.success) { print(MES::_err, "<MultiGPU> GPU选择失败: " + selection_result.message); return false; } m_primary_gpu_index = selection_result.selected_index; if (selection_result.selected_index >= m_adapters.size()) { print(MES::_err, "<MultiGPU> 选择的GPU索引超出范围"); return false; } auto device = m_adapters[selection_result.selected_index]->create_device(); if (!device) { print(MES::_err, "<MultiGPU> 创建选中GPU设备失败"); return false; } m_devices.clear(); m_devices.push_back(std::move(device)); print(MES::_inf, "<MultiGPU> 创建选中GPU设备: " + selection_result.selected_name); return true; }` | _err: ) { std::lock_guard<std::mutex> lock(m_mutex); if (m_adapters.empty()) { print(MES::, selection_result: "<MultiGPU> 没有可用的GPU适配器"); return false; } auto& selector = gpu_selector::instance(); auto = selector.select_gpu(m_adapters); if (!selection_result.success) { print(MES::_err, device: "<MultiGPU> GPU选择失败: " + selection_result.message); return false; } m_primary_gpu_index = selection_result.selected_index; if (selection_result.selected_index >= m_adapters.size()) { print(MES::_err, "<MultiGPU> 选择的GPU索引超出范围"); return false; } auto = m_adapters[selection_result.selected_index]->create_device(); if (!device) { print(MES::_err, "<MultiGPU> 创建选中GPU设备失败"); return false; } m_devices.clear(); m_devices.push_back(std::move(device)); print(MES::_inf, "<MultiGPU> 创建选中GPU设备: " + selection_result.selected_name | `bool` | 未提供说明 |
| `print(MES::_err, "<MultiGPU> 没有可用的GPU适配器")` | _err: MES::, "<MultiGPU> 没有可用的GPU适配器": "<MultiGPU> 没有可用的GPU适配器" | `构造` | 未提供说明 |
| `auto& selector = gpu_selector::instance()` | 无 | `auto& selector =` | 未提供说明 |
| `auto selection_result = selector.select_gpu(m_adapters)` | m_adapters: m_adapters | `auto selection_result = selector.` | 未提供说明 |
| `print(MES::_err, "<MultiGPU> GPU选择失败: " + selection_result.message)` | _err: MES::, message: "<MultiGPU> GPU选择失败: " + selection_result. | `构造` | 未提供说明 |
| `print(MES::_err, "<MultiGPU> 选择的GPU索引超出范围")` | _err: MES::, "<MultiGPU> 选择的GPU索引超出范围": "<MultiGPU> 选择的GPU索引超出范围" | `构造` | 未提供说明 |
| `print(MES::_err, "<MultiGPU> 创建选中GPU设备失败")` | _err: MES::, "<MultiGPU> 创建选中GPU设备失败": "<MultiGPU> 创建选中GPU设备失败" | `构造` | 未提供说明 |
| `print(MES::_inf, "<MultiGPU> 创建选中GPU设备: " + selection_result.selected_name)` | _inf: MES::, selected_name: "<MultiGPU> 创建选中GPU设备: " + selection_result. | `构造` | 未提供说明 |
| `const auto& sel_config = selector.get_config()` | 无 | `const auto& sel_config = selector.` | 未提供说明 |
| `print(MES::_inf, "<MultiGPU> 交火模式创建设备数量: " + std::to_string(m_devices.size()))` | _inf: MES::, "<MultiGPU> 交火模式创建设备数量: " + std::to_string(m_devices.size()): "<MultiGPU> 交火模式创建设备数量: " + std::to_string(m_devices.size()) | `构造` | 未提供说明 |
| `print(MES::_inf, "<MultiGPU> 单GPU模式创建设备: " + selection_result.selected_name)` | _inf: MES::, selected_name: "<MultiGPU> 单GPU模式创建设备: " + selection_result. | `构造` | 未提供说明 |
| `gpu_adapter* get_selected_adapter() { auto& selector = gpu_selector::instance(); if (!selector.is_gpu_selected()) { return nullptr; } uint32_t idx = selector.get_selected_gpu_index(); if (idx >= m_adapters.size()) { return nullptr; } return m_adapters[idx].get(); }` | ) { auto& selector = gpu_selector::instance(); if (!selector.is_gpu_selected()) { return nullptr; } uint32_t idx = selector.get_selected_gpu_index(); if (idx >: ) { auto& selector = gpu_selector::instance(); if (!selector.is_gpu_selected()) { return nullptr; } uint32_t idx = selector.get_selected_gpu_index(); if (idx > = m_adapters.size()) { return nullptr; } return m_adapters[idx].get( | `gpu_adapter*` | 未提供说明 |
| `uint32_t idx = selector.get_selected_gpu_index()` | 无 | `uint32_t idx = selector.` | 未提供说明 |
| `return m_adapters[idx].get()` | 无 | `return m_adapters[idx].` | 未提供说明 |
| `uint32_t get_primary_gpu_index() const { return m_primary_gpu_index; }` | 无 | `uint32_t` | 未提供说明 |
| `void set_primary_gpu_index(uint32_t index) { if (index < m_devices.size()) { m_primary_gpu_index = index; print(MES::_inf, "<MultiGPU> 设置主GPU索引: " + std::to_string(index)); } }` | m_primary_gpu_index: uint32_t index) { if (index < m_devices.size()) { = index; print(MES::_inf, "<MultiGPU> 设置主GPU索引: " + std::to_string(index) | `void` | 未提供说明 |
| `print(MES::_inf, "<MultiGPU> 设置主GPU索引: " + std::to_string(index))` | _inf: MES::, "<MultiGPU> 设置主GPU索引: " + std::to_string(index): "<MultiGPU> 设置主GPU索引: " + std::to_string(index) | `构造` | 未提供说明 |
| `device* get_device(uint32_t index) { if (index >= m_devices.size()) return nullptr; return m_devices[index].get(); }` | uint32_t index) { if (index >: uint32_t index) { if (index > = m_devices.size()) return nullptr; return m_devices[index].get( | `device*` | 未提供说明 |
| `uint32_t get_device_count() const { return static_cast<uint32_t>(m_devices.size()); }` | ) const { return static_cast<uint32_t>(m_devices.size(): ) const { return static_cast<uint32_t>(m_devices.size() | `uint32_t` | 未提供说明 |
| `void set_config(const multi_gpu_config& config) { std::lock_guard<std::mutex> lock(m_mutex); m_config = config; print(MES::_inf, "<MultiGPU> 配置已更新，模式: " + std::to_string(static_cast<int>(config.mode))); }` | m_config: const multi_gpu_config& config) { std::lock_guard<std::mutex> lock(m_mutex); = config; print(MES::_inf, "<MultiGPU> 配置已更新，模式: " + std::to_string(static_cast<int>(config.mode)): "<MultiGPU> 配置已更新，模式: " + std::to_string(static_cast<int>(config.mode)) | `void` | 未提供说明 |
| `print(MES::_inf, "<MultiGPU> 配置已更新，模式: " + std::to_string(static_cast<int>(config.mode)))` | _inf: MES::, "<MultiGPU> 配置已更新，模式: " + std::to_string(static_cast<int>(config.mode)): "<MultiGPU> 配置已更新，模式: " + std::to_string(static_cast<int>(config.mode)) | `构造` | 未提供说明 |
| `multi_gpu_statistics get_statistics() const { std::lock_guard<std::mutex> lock(m_mutex); return m_statistics; }` | m_mutex: ) const { std::lock_guard<std::mutex> lock( | `multi_gpu_statistics` | 未提供说明 |
| `void reset_statistics() { std::lock_guard<std::mutex> lock(m_mutex); m_statistics = multi_gpu_statistics{}; m_statistics.active_gpu_count = static_cast<uint32_t>(m_devices.size()); m_statistics.gpu_utilizations.resize(m_devices.size(), 0.0f); m_statistics.queued_work_items.resize(m_devices.size(), 0); m_statistics.completed_work_items.resize(m_devices.size(), 0); m_statistics.total_execution_time_us.resize(m_devices.size(), 0); }` | active_gpu_count: ) { std::lock_guard<std::mutex> lock(m_mutex); m_statistics = multi_gpu_statistics{}; m_statistics. = static_cast<uint32_t>(m_devices.size()); m_statistics.gpu_utilizations.resize(m_devices.size(), 0.0f); m_statistics.queued_work_items.resize(m_devices.size(): 0.0f); m_statistics.queued_work_items.resize(m_devices.size(), 0); m_statistics.completed_work_items.resize(m_devices.size(): 0); m_statistics.completed_work_items.resize(m_devices.size(), 0); m_statistics.total_execution_time_us.resize(m_devices.size(): 0); m_statistics.total_execution_time_us.resize(m_devices.size(), 0: 0 | `void` | 未提供说明 |
| `m_statistics.gpu_utilizations.resize(m_devices.size(), 0.0f)` | m_devices.size(): m_devices.size(), f: 0.0 | `m_statistics.gpu_utilizations.` | 未提供说明 |
| `m_statistics.queued_work_items.resize(m_devices.size(), 0)` | m_devices.size(): m_devices.size(), 0: 0 | `m_statistics.queued_work_items.` | 未提供说明 |
| `uint32_t select_optimal_gpu(const gpu_work_item& item) { if (m_devices.empty()) return 0; if (m_devices.size() == 1) return 0; switch (m_config.mode) { case multi_gpu_mode::explicit_afr: return select_afr_gpu(); case multi_gpu_mode::load_balancing: return select_load_balanced_gpu(); case multi_gpu_mode::priority_based: return select_priority_gpu(item); default: return 0; } }` | const gpu_work_item& item) { if (m_devices.empty()) return 0; if (m_devices.size() =: const gpu_work_item& item) { if (m_devices.empty()) return 0; if (m_devices.size() = = 1) return 0; switch (m_config.mode) { case multi_gpu_mode::explicit_afr: return select_afr_gpu(); case multi_gpu_mode::load_balancing: return select_load_balanced_gpu(); case multi_gpu_mode::priority_based: return select_priority_gpu(item | `uint32_t` | 未提供说明 |
| `case multi_gpu_mode::explicit_afr: return select_afr_gpu()` | 无 | `case multi_gpu_mode::explicit_afr: return` | 未提供说明 |
| `case multi_gpu_mode::load_balancing: return select_load_balanced_gpu()` | 无 | `case multi_gpu_mode::load_balancing: return` | 未提供说明 |
| `case multi_gpu_mode::priority_based: return select_priority_gpu(item)` | item: item | `case multi_gpu_mode::priority_based: return` | 未提供说明 |
| `bool is_initialized() const { return m_initialized; }` | 无 | `bool` | 未提供说明 |
| `backend_type get_backend() const { return m_backend; }` | 无 | `backend_type` | 未提供说明 |
| `private: multi_gpu_manager() = default` | 无 | `private:` | 未提供说明 |
| `~multi_gpu_manager() = default` | 无 | `析构` | 未提供说明 |
| `uint32_t select_afr_gpu() { uint32_t selected = m_afr_index % m_devices.size(); m_afr_index++; return selected; }` | selected: ) { uint32_t = m_afr_index % m_devices.size( | `uint32_t` | 未提供说明 |
| `uint32_t selected = m_afr_index % m_devices.size()` | 无 | `uint32_t selected = m_afr_index % m_devices.` | 未提供说明 |
| `uint32_t select_load_balanced_gpu() { if (m_statistics.gpu_utilizations.empty()) return 0; uint32_t min_idx = 0; float min_load = m_statistics.gpu_utilizations[0]; for (size_t i = 1; i < m_statistics.gpu_utilizations.size(); ++i) { if (m_statistics.gpu_utilizations[i] < min_load) { min_load = m_statistics.gpu_utilizations[i]; min_idx = static_cast<uint32_t>(i); } } return min_idx; }` | min_idx: ) { if (m_statistics.gpu_utilizations.empty()) return 0; uint32_t min_idx = 0; float min_load = m_statistics.gpu_utilizations[0]; for (size_t i = 1; i < m_statistics.gpu_utilizations.size(); ++i) { if (m_statistics.gpu_utilizations[i] < min_load) { min_load = m_statistics.gpu_utilizations[i]; = static_cast<uint32_t>(i | `uint32_t` | 未提供说明 |
| `uint32_t select_priority_gpu(const gpu_work_item& item) { if (item.target_gpu_index < m_devices.size()) { return item.target_gpu_index; } return select_load_balanced_gpu(); }` | const gpu_work_item& item) { if (item.target_gpu_index < m_devices.size()) { return item.target_gpu_index; } return select_load_balanced_gpu(: const gpu_work_item& item) { if (item.target_gpu_index < m_devices.size()) { return item.target_gpu_index; } return select_load_balanced_gpu( | `uint32_t` | 未提供说明 |
| `std::string backend_type_to_string(backend_type type) { switch (type) { case backend_type::opengl: return "OpenGL"; case backend_type::directx12: return "DirectX 12"; case backend_type::vulkan: return "Vulkan"; case backend_type::metal: return "Metal"; default: return "Unknown"; } }` | type: backend_type type) { switch ( | `std::string` | 未提供说明 |

### `compute_shader_advanced`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~compute_shader_advanced()` | 无 | `析构` | 未提供说明 |
| `bool initialize(std::shared_ptr<device> dev, uint32_t gpu_index = 0)` | dev: std::shared_ptr<device>, gpu_index: uint32_t = 0 | `bool` | 未提供说明 |
| `bool set_shader(const std::string& source, const std::string& entry_point = "main") { if (!m_device) return false; m_shader = m_device->create_shader(source, entry_point); if (!m_shader) { print(MES::_err, "<ComputeShaderAdvanced> 创建着色器失败"); return false; } m_layout = m_device->create_pipeline_layout()` | source: const std::string&, m_layout: const std::string& entry_point = "main") { if (!m_device) return false; m_shader = m_device->create_shader(source, entry_point); if (!m_shader) { print(MES::_err, "<ComputeShaderAdvanced> 创建着色器失败"); return false; } = m_device->create_pipeline_layout( | `bool` | 未提供说明 |
| `if (!m_layout)` | m_layout: ! | `构造` | 未提供说明 |
| `m_pipeline = m_device->create_compute_pipeline(m_shader.get(), m_layout.get())` | m_shader.get(): m_shader.get(), m_layout.get(): m_layout.get() | `m_pipeline = m_device->` | 未提供说明 |
| `if (!m_pipeline)` | m_pipeline: ! | `构造` | 未提供说明 |
| `return true; } void dispatch(uint32_t x, uint32_t y = 1, uint32_t z = 1)` | x: uint32_t, y: uint32_t = 1, z: uint32_t = 1 | `return true; } void` | 未提供说明 |
| `void dispatch_async(uint32_t x, uint32_t y, uint32_t z, std::function<void(bool)> callback = nullptr)` | x: uint32_t, y: uint32_t, z: uint32_t, callback: std::function<void(bool)> = nullptr | `void` | 未提供说明 |
| `device* get_device() const` | 无 | `device*` | 未提供说明 |
| `public: compute_shader_advanced() = default` | 无 | `public:` | 未提供说明 |
| `shutdown()` | 无 | `构造` | 未提供说明 |
| `bool initialize(std::shared_ptr<device> dev, uint32_t gpu_index = 0) { if (!dev) { print(MES::_err, "<ComputeShaderAdvanced> 设备为空"); return false; } m_device = dev; m_gpu_index = gpu_index; m_command_pool = m_device->create_command_pool(); if (!m_command_pool) { print(MES::_err, "<ComputeShaderAdvanced> 创建命令池失败"); return false; } m_initialized = true; print(MES::_inf, "<ComputeShaderAdvanced> 初始化成功，GPU索引: " + std::to_string(gpu_index)); return true; }` | dev: std::shared_ptr<device>, gpu_index: uint32_t = 0) { if (!dev) { print(MES::_err, m_initialized: "<ComputeShaderAdvanced> 设备为空"); return false; } m_device = dev; m_gpu_index = gpu_index; m_command_pool = m_device->create_command_pool(); if (!m_command_pool) { print(MES::_err, "<ComputeShaderAdvanced> 创建命令池失败"); return false; } = true; print(MES::_inf, "<ComputeShaderAdvanced> 初始化成功，GPU索引: " + std::to_string(gpu_index) | `bool` | 未提供说明 |
| `print(MES::_err, "<ComputeShaderAdvanced> 设备为空")` | _err: MES::, "<ComputeShaderAdvanced> 设备为空": "<ComputeShaderAdvanced> 设备为空" | `构造` | 未提供说明 |
| `m_command_pool = m_device->create_command_pool()` | 无 | `m_command_pool = m_device->` | 未提供说明 |
| `print(MES::_err, "<ComputeShaderAdvanced> 创建命令池失败")` | _err: MES::, "<ComputeShaderAdvanced> 创建命令池失败": "<ComputeShaderAdvanced> 创建命令池失败" | `构造` | 未提供说明 |
| `print(MES::_inf, "<ComputeShaderAdvanced> 初始化成功，GPU索引: " + std::to_string(gpu_index))` | _inf: MES::, "<ComputeShaderAdvanced> 初始化成功，GPU索引: " + std::to_string(gpu_index): "<ComputeShaderAdvanced> 初始化成功，GPU索引: " + std::to_string(gpu_index) | `构造` | 未提供说明 |
| `void shutdown() { m_pipeline.reset(); m_layout.reset(); m_shader.reset(); m_command_pool.reset(); m_device.reset(); m_initialized = false; }` | ) { m_pipeline.reset(); m_layout.reset(); m_shader.reset(); m_command_pool.reset(); m_device.reset(: ) { m_pipeline.reset(); m_layout.reset(); m_shader.reset(); m_command_pool.reset(); m_device.reset( | `void` | 未提供说明 |
| `m_pipeline.reset()` | 无 | `m_pipeline.` | 未提供说明 |
| `bool set_shader(const std::string& source, const std::string& entry_point = "main") { if (!m_device) return false; m_shader = m_device->create_shader(source, entry_point); if (!m_shader) { print(MES::_err, "<ComputeShaderAdvanced> 创建着色器失败"); return false; } m_layout = m_device->create_pipeline_layout(); if (!m_layout) { print(MES::_err, "<ComputeShaderAdvanced> 创建管线布局失败"); return false; } m_pipeline = m_device->create_compute_pipeline(m_shader.get(), m_layout.get()); if (!m_pipeline) { print(MES::_err, "<ComputeShaderAdvanced> 创建计算管线失败"); return false; } return true; }` | source: const std::string&, m_pipeline: const std::string& entry_point = "main") { if (!m_device) return false; m_shader = m_device->create_shader(source, entry_point); if (!m_shader) { print(MES::_err, "<ComputeShaderAdvanced> 创建着色器失败"); return false; } m_layout = m_device->create_pipeline_layout(); if (!m_layout) { print(MES::_err, "<ComputeShaderAdvanced> 创建管线布局失败"); return false; } = m_device->create_compute_pipeline(m_shader.get(), m_layout.get()); if (!m_pipeline) { print(MES::_err, "<ComputeShaderAdvanced> 创建计算管线失败" | `bool` | 未提供说明 |
| `m_shader = m_device->create_shader(source, entry_point)` | source: source, entry_point: entry_point | `m_shader = m_device->` | 未提供说明 |
| `print(MES::_err, "<ComputeShaderAdvanced> 创建着色器失败")` | _err: MES::, "<ComputeShaderAdvanced> 创建着色器失败": "<ComputeShaderAdvanced> 创建着色器失败" | `构造` | 未提供说明 |
| `m_layout = m_device->create_pipeline_layout()` | 无 | `m_layout = m_device->` | 未提供说明 |
| `print(MES::_err, "<ComputeShaderAdvanced> 创建管线布局失败")` | _err: MES::, "<ComputeShaderAdvanced> 创建管线布局失败": "<ComputeShaderAdvanced> 创建管线布局失败" | `构造` | 未提供说明 |
| `print(MES::_err, "<ComputeShaderAdvanced> 创建计算管线失败")` | _err: MES::, "<ComputeShaderAdvanced> 创建计算管线失败": "<ComputeShaderAdvanced> 创建计算管线失败" | `构造` | 未提供说明 |
| `void dispatch(uint32_t x, uint32_t y = 1, uint32_t z = 1) { if (!m_initialized \|\| !m_command_pool) return; auto cmd = m_command_pool->create_command_buffer(); if (!cmd) return; cmd->begin(); cmd->dispatch(x, y, z); cmd->end(); }` | x: uint32_t, y: uint32_t = 1, cmd: uint32_t z = 1) { if (!m_initialized \|\| !m_command_pool) return; auto = m_command_pool->create_command_buffer(); if (!cmd) return; cmd->begin(); cmd->dispatch(x, y, z); cmd->end( | `void` | 未提供说明 |
| `auto cmd = m_command_pool->create_command_buffer()` | 无 | `auto cmd = m_command_pool->` | 未提供说明 |
| `cmd->begin()` | 无 | `cmd->` | 未提供说明 |
| `cmd->dispatch(x, y, z)` | x: x, y: y, z: z | `cmd->` | 未提供说明 |
| `cmd->end()` | 无 | `cmd->` | 未提供说明 |
| `void dispatch_async(uint32_t x, uint32_t y, uint32_t z, std::function<void(bool)> callback = nullptr) { if (!m_initialized) { if (callback) callback(false); return; } dispatch(x, y, z); if (callback) callback(true); }` | x: uint32_t, y: uint32_t, z: uint32_t, callback: std::function<void(bool)> = nullptr) { if (!m_initialized) { if (callback) callback(false); return; } dispatch(x, y: y, true: z); if (callback) callback( | `void` | 未提供说明 |
| `if (callback) callback(false)` | false: callback) callback( | `构造` | 未提供说明 |
| `void dispatch_multi_gpu(const std::vector<gpu_work_item>& items) { auto& manager = multi_gpu_manager::instance(); for (const auto& item : items) { uint32_t gpu_idx = manager.select_optimal_gpu(item); auto* dev = manager.get_device(gpu_idx); if (dev) { dispatch(item.group_count_x, item.group_count_y, item.group_count_z); } } }` | dev: const std::vector<gpu_work_item>& items) { auto& manager = multi_gpu_manager::instance(); for (const auto& item : items) { uint32_t gpu_idx = manager.select_optimal_gpu(item); auto* = manager.get_device(gpu_idx); if (dev) { dispatch(item.group_count_x, group_count_y: item., group_count_z: item. | `void` | 未提供说明 |
| `auto& manager = multi_gpu_manager::instance()` | 无 | `auto& manager =` | 未提供说明 |
| `uint32_t gpu_idx = manager.select_optimal_gpu(item)` | item: item | `uint32_t gpu_idx = manager.` | 未提供说明 |
| `auto* dev = manager.get_device(gpu_idx)` | gpu_idx: gpu_idx | `auto* dev = manager.` | 未提供说明 |
| `dispatch(item.group_count_x, item.group_count_y, item.group_count_z)` | group_count_x: item., group_count_y: item., group_count_z: item. | `构造` | 未提供说明 |
| `std::unique_ptr<buffer> create_storage_buffer(size_t size) { if (!m_device) return nullptr; return m_device->create_buffer(size, buffer_type::storage, buffer_usage::storage_buffer, memory_property::device_local); }` | device_local: size_t size) { if (!m_device) return nullptr; return m_device->create_buffer(size, buffer_type::storage, buffer_usage::storage_buffer, memory_property:: | `std::unique_ptr<buffer>` | 未提供说明 |
| `return m_device->create_buffer(size, buffer_type::storage, buffer_usage::storage_buffer, memory_property::device_local)` | size: size, storage: buffer_type::, storage_buffer: buffer_usage::, device_local: memory_property:: | `return m_device->` | 未提供说明 |
| `bool is_initialized() const { return m_initialized; }` | 无 | `bool` | 未提供说明 |
| `device* get_device() const { return m_device.get(); }` | ) const { return m_device.get(: ) const { return m_device.get( | `device*` | 未提供说明 |
| `return m_device.get()` | 无 | `return m_device.` | 未提供说明 |
| `uint32_t get_gpu_index() const { return m_gpu_index; }` | 无 | `uint32_t` | 未提供说明 |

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

