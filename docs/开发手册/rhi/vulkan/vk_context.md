# vk_context

> 模块文件：`include/rhi/vulkan/vk_context.h`（header-only，全 inline）
> 职责：Vulkan 渲染上下文实现——instance 创建（C15 validation 注入链）、debug messenger、物理设备适配器选择、逻辑设备与三队列族创建、`vk_features` 表填充与进程缓存写入、上下文生命周期（对齐 `context.h` 纯虚面）。
> 交叉链接：[context](../context.md)、[vk_backend](vk_backend.md)、[vk_device](vk_device.md)、[vk_utils](vk_utils.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [API 参考](#3-api-参考)
4. [行为详解](#4-行为详解)
5. [常见问题](#5-常见问题)

## 1. 模块定位

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `vk_context : context` | `initialize/shutdown/get_device/get_backend_type/is_valid` 五个纯虚实现 | 经 `backend_registry` 工厂创建（`detail::create_vk_context_instance`，见 [vk_backend](vk_backend.md)） |
| instance 链 | validation 请求判定 → layer/扩展校验 → `vkCreateInstance` → messenger（C15） | 全部委托 [vk_utils](vk_utils.md)；失败一律 `initialize()==false` |
| 适配器/队列 | 物理设备枚举打分选型、三队列族、逻辑设备、内部命令池 | 结果写入 `vk_gpu_core`（与 device/资源共享） |
| 特性表 | `vk_query_features` → `core->features_table` + `set_vk_features_cache()` | [vk_device](vk_device.md) `supports_feature` 与 `get_vk_features()` 同源（C14） |

## 2. 引入方式与依赖

```cpp
#include <rhi/vulkan/vk_context.h>   // 仅 MYLIB_RHI_HAS_VULKAN 构建有效
```

| 依赖 | 用途 |
|---|---|
| `../context.h` | 抽象基类 `context` / `rhi_error` |
| `vk_backend.h` | `vk_features` + `set_vk_features_cache` + `detail::create_vk_context_instance` 声明 |
| `vk_device.h` | `get_device()` 返回 `vk_device`（完整类型） |
| `vk_utils.h` | 注入/枚举/选型/特性查询 + `vk_gpu_core` |

## 3. API 参考

| API | 返回 | 说明 |
|---|---|---|
| `bool initialize() override` | 成功 true | 见「行为详解」初始化链；任一环失败显式 false（已建对象按幂等 `shutdown()` 清理） |
| `void shutdown() override` | — | 幂等：`m_core->shutdown()`（wait idle → 内部池 → device → messenger → instance） |
| `std::unique_ptr<device> get_device() override` | `vk_device` | 未初始化抛 `rhi_error("Vulkan上下文未初始化")`；返回对象持 `shared_ptr<vk_gpu_core>` |
| `backend_type get_backend_type() const override` | `backend_type::vulkan` | |
| `bool is_valid() const override` | | `m_initialized && core && device≠NULL` |
| `std::shared_ptr<vk_gpu_core> get_core() const` | 核心状态 | 池/监视器/测试构造用 |
| `VkInstance get_instance() const` / `VkPhysicalDevice get_physical_device() const` | 原生句柄 | 未初始化返回 `VK_NULL_HANDLE` |
| `bool validation_active() const` | | 本次初始化是否启用了 validation（C15 断言） |
| `const vk_features& get_features_table() const` | | 设备特性表（C14 断言基准） |

析构自动 `shutdown()`（同 `gl_context` 模式）。

## 4. 行为详解

### 4.1 initialize 初始化链

1. **validation 请求判定**（`vk_validation_requested()`：环境变量强制 / debug 默认开 / Release 默认关）；
2. **instance**：loader 版本查询（要求 ≥1.1，apiVersion 取 `min(loader, 1.2)`）；请求时先 `vk_ensure_layer_search_path()` → `vk_validation_layer_available()`（缺失/枚举失败 → **显式失败**）→ `vk_debug_utils` 扩展校验（缺失 → 显式失败）→ `vkCreateInstance`（layer + debug_utils 按需启用）；
3. **debug messenger**：请求时创建（proc 空/失败 → 显式失败）；回调落 `print` 体系 + 进程计数器；
4. **物理设备**：`vk_enumerate_physical_candidates` + `vk_choose_physical_device` 打分选型；`vkGetPhysicalDeviceProperties/MemoryProperties`；`vk_select_queue_families`（graphics 必需）；设备扩展枚举（memory_budget 标记）；`vk_query_features`（core 特性 + `vk_features` 表）；
5. **逻辑设备**：去重队列族各 1 队列（T5 三队列铺路）、`pEnabledFeatures`=真实查询值、按枚举启用 `VK_EXT_memory_budget`；`vkGetDeviceQueue` 取三队列；
6. **内部命令池**：`vk_gpu_core::create_immediate_pool`（graphics 族）；
7. **特性表落地**：`core->features_table` + `set_vk_features_cache()`（进程缓存，`get_vk_features()` 可读）；
8. 打印设备名/版本/队列族/validation 状态。

任一步失败：打 `_err` 日志（含具体原因）→ `m_core->shutdown()` 幂等清理 → `m_core.reset()` → 返回 false。

### 4.2 shutdown 与生命周期契约

- 幂等：未初始化且无 core 时直接返回；
- 销毁顺序由 `vk_gpu_core::shutdown` 固化：`vkDeviceWaitIdle` → 内部命令池 → `vkDestroyDevice` → 分配跟踪清零 → debug messenger → `vkDestroyInstance`；
- **契约**：由 device 创建的资源必须先于 `shutdown()` 销毁（与 GL/DX12 同口径）；`vk_device`/资源以 `shared_ptr<vk_gpu_core>` 保活核心结构体，但设备句柄的销毁时机由 context 决定。

### 4.3 注册 ≠ 可用（C9，T4 后语义）

`context_factory::create(vulkan)` 返回**未初始化**的 `vk_context`（工厂真实化）；`create_with_fallback` 对 vulkan 的创建/初始化失败**不回退、直接抛错**（`context.h` 的 `vk_no_fallback` 分支，文案含「Vulkan 后端已注册」）。

## 5. 常见问题

**Q：Release 构建为什么默认不开 validation？**
A：C15 规定 debug 构建默认注入；Release 通过 `MYLIB_RHI_VK_VALIDATION=1` 强制开启（测试 CMake 已对 vk 测试统一设置），避免发布路径承担 validation 开销。

**Q：initialize 失败后还能再 initialize 吗？**
A：能——失败路径已幂等清理（core 置空、`m_initialized` 保持 false），下次 `initialize()` 从零重来；测试 `layer_missing_fails_explicitly` 的恢复路径即验证此行为。

**Q：为什么不暴露 `initialize_with_window` 之类？**
A：窗口/交换链属 T8（surface/swapchain），T4 为无窗口 headless 初始化；`attach_to_window` 覆写在 T8 落地。
