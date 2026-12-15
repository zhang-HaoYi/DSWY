# vk_vram_monitor

> 模块文件：`include/rhi/vulkan/vk_vram_monitor.h`（header-only，全 inline）
> 职责：Vulkan 显存容量与使用量查询——`total`（预算/堆容量）+ `used`（本后端自分配跟踪），对齐 `gl_vram_monitor`/`dx12_vram_monitor` 接口职责。
> 交叉链接：[vk_buffer_pool](vk_buffer_pool.md)、[vk_utils](vk_utils.md)、[gl_vram_monitor](../opengl/gl_vram_monitor.md)

## 目录

1. [模块定位](#1-模块定位)
2. [API 参考](#2-api-参考)
3. [口径决策（重要）](#3-口径决策重要)
4. [常见问题](#4-常见问题)

## 1. 模块定位

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `vk_vram_monitor` | `query_usage(total, used)` / `total_bytes()` / `used_bytes()` / `available()` | `vk_buffer_pool` 持有（溢出状态机采样源）；测试断言相对变化 |
| `hardware_report(budget, heap_usage)` | 硬件原始报告（`VkPhysicalDeviceMemoryBudgetPropertiesEXT`） | **仅诊断**，不入 used 口径 |

## 2. API 参考

| API | 返回 | 说明 |
|---|---|---|
| `vk_vram_monitor()` / `vk_vram_monitor(shared_ptr<vk_gpu_core>)` | | 默认构造可用（不可查询）；带 core 后可查询 |
| `bool query_usage(size_t& total, size_t& used)` | 成功 true | total 每次刷新；used = 自分配跟踪 clamp ≤ total；无 core/physical → false |
| `size_t total_bytes()` / `size_t used_bytes()` | 字节 | 惰性刷新；不可用返回 0 |
| `bool available() const` | | core + physical 就绪 |
| `bool hardware_report(size_t& budget, size_t& heap_usage) const` | | `VK_EXT_memory_budget` 可用时按 **device-local 堆索引**取 `heapBudget/heapUsage`；否则 false |

## 3. 口径决策（重要）

- **total（容量）**：`VK_EXT_memory_budget` 可用（设备扩展枚举命中并在 `vkCreateDevice` 启用）→ `vkGetPhysicalDeviceMemoryProperties2` 链 `VkPhysicalDeviceMemoryBudgetPropertiesEXT::heapBudget[device-local 堆]`；否则回退 `DEVICE_LOCAL` 堆容量。
- **used（已用）**：**本后端自身分配跟踪**（`vk_gpu_core::own_allocated_bytes` = `vkAllocateMemory` 累计 − `vkFreeMemory` 累计）。
- **为什么不采用硬件 `heapUsage`**：本机显存报告存在**固定缺陷**——核显恒报 100%、<1G 独显也报 100%（用户确认）。硬件值不自洽、不可作断言基准；若入账，溢出阈值（85%）会恒触发、测试不可控。自分配跟踪**自洽且相对变化可信**：分配 +N 字节 ⇒ used 恰 +N（测试 `vram_monitor_relative_consistency` 断言）。硬件原始值经 `hardware_report()` 暴露，仅供日志/诊断对照。
- **退化语义**（与 GL/DX12 监听器同口径）：`query_usage` 失败 → 调用方（池）按 `pct=-1` 处理 → 溢出状态机**状态保持**（不进不退），不做显存管理。

## 4. 常见问题

**Q：used 只统计本后端分配，会漏掉其它进程/其它 API 的占用吗？**
A：会——这是「自洽口径」的代价。溢出管理语义随之变为「本后端分配占驱动预算的比例」，对训练/推理这种单进程大分配场景等价且更稳定；跨进程全局水位监控需要硬件报告（修复其固定缺陷后）才可入账，已留 `hardware_report()` 通道。

**Q：`VkPhysicalDeviceMemoryBudgetPropertiesEXT` 需要启用扩展吗？**
A：`vk_context` 在设备扩展枚举命中 `VK_EXT_memory_budget` 时于 `vkCreateDevice` 启用（`vk_gpu_core::has_memory_budget_ext` 同步记录），`hardware_report` 只在该标记为真时查询，避免未启用扩展下的无效 pNext。
