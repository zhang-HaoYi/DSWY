#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


// ============================================================================
// include/rhi/vulkan/vk_vram_monitor.h — Vulkan 显存容量与使用量查询（T4c）
//
// 对齐 gl_vram_monitor / dx12_vram_monitor 的接口与职责，vk 原生写法：
//   - total（容量口径）：VK_EXT_memory_budget 可用时取 vkGetPhysicalDeviceMemory2
//     链 VkMemoryBudgetPropertiesEXT::budget（驱动允许的堆预算），否则回退
//     device-local 堆容量（vkGetPhysicalDeviceMemoryProperties）。
//   - used（已用量口径）：本后端自身分配跟踪（vk_gpu_core::own_allocated_bytes，
//     即 vkAllocateMemory 累计 − vkFreeMemory 累计）。
//     为什么不采用硬件 heapUsage：本机显存报告存在固定缺陷（核显恒报 100%、
//     <1G 独显也报 100%，用户确认）⇒ 硬件值不自洽、不可作断言基准。自分配
//     跟踪自洽、相对变化可信（分配 +N 字节 ⇒ used 恰好 +N），符合「断言以
//     相对变化/自洽为主」的验收口径。硬件原始值经 hardware_report() 暴露，
//     仅供日志/诊断对照，不入 used 账。
//   - available()：核心状态可用即可查询（不依赖窗口/交换链）。
//
// 手册：docs/开发手册/rhi/vulkan/vk_vram_monitor.md（C12 同批产出）
// ============================================================================

#if defined(DSWY_RHI_HAS_VULKAN)

#include "vk_utils.h"
#include "../../message/print.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace vulkan {

    /// 显存查询器：total = 预算/堆容量，used = 本后端自分配跟踪
    class vk_vram_monitor {
    public:
        vk_vram_monitor() = default;
        explicit vk_vram_monitor(std::shared_ptr<vk_gpu_core> core) : m_core(std::move(core)) {}

        /// 查询当前显存使用情况（total 每次刷新预算/堆容量，used 实时读跟踪计数）
        /// 返回 false = 当前无法获取（上下文未初始化等），调用方退化为
        /// 「不做显存管理」的原有行为（与 GL/DX12 监听器同口径）。
        bool query_usage(size_t& total_bytes, size_t& used_bytes) {
            if (!m_core || m_core->physical == VK_NULL_HANDLE) return false;
            if (!m_core->has_memory_budget_ext) {
                // 无 budget 扩展：total = device-local 堆容量
                VkPhysicalDeviceMemoryProperties mem{};
                vkGetPhysicalDeviceMemoryProperties(m_core->physical, &mem);
                VkDeviceSize total = 0;
                for (uint32_t i = 0; i < mem.memoryHeapCount; ++i) {
                    if (mem.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
                        total += mem.memoryHeaps[i].size;
                    }
                }
                if (total == 0) return false;
                m_total_cache = static_cast<size_t>(total);
            } else {
                size_t budget = 0, usage = 0;
                if (!hardware_report(budget, usage) || budget == 0) return false;
                m_total_cache = budget;
            }
            const uint64_t own = m_core->own_allocated_bytes();
            total_bytes = m_total_cache;
            used_bytes = static_cast<size_t>(std::min<uint64_t>(own, m_total_cache));
            return true;
        }

        /// 显存总量（字节）；不可用返回 0（惰性刷新）
        size_t total_bytes() {
            size_t t = 0, u = 0;
            return query_usage(t, u) ? t : 0;
        }

        /// 当前本后端已用显存（字节）；不可用返回 0
        size_t used_bytes() {
            size_t t = 0, u = 0;
            return query_usage(t, u) ? u : 0;
        }

        /// 是否可获取显存信息
        bool available() const {
            return m_core && m_core->physical != VK_NULL_HANDLE;
        }

        /// 诊断：硬件原始报告（budget / heapUsage，按 device-local 堆索引）。
        ///  本机该报告存在固定缺陷（恒 100%），仅供日志对照，不入 used 口径。
        bool hardware_report(size_t& budget, size_t& heap_usage) const {
            if (!m_core || m_core->physical == VK_NULL_HANDLE || !m_core->has_memory_budget_ext) {
                return false;
            }
            VkPhysicalDeviceMemoryProperties2 props2{};
            props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2;
            VkPhysicalDeviceMemoryBudgetPropertiesEXT budget_props{};
            budget_props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT;
            props2.pNext = &budget_props;
            vkGetPhysicalDeviceMemoryProperties2(m_core->physical, &props2);
            // budget/heapUsage 为按堆数组：取首个 DEVICE_LOCAL 堆（通常 idx 0）
            uint32_t heap = 0;
            for (uint32_t i = 0; i < props2.memoryProperties.memoryHeapCount; ++i) {
                if (props2.memoryProperties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
                    heap = i;
                    break;
                }
            }
            budget = static_cast<size_t>(budget_props.heapBudget[heap]);
            heap_usage = static_cast<size_t>(budget_props.heapUsage[heap]);
            return budget > 0;
        }

    private:
        std::shared_ptr<vk_gpu_core> m_core;
        size_t m_total_cache = 0;
    };

} // namespace vulkan
} // namespace rhi

#endif // DSWY_RHI_HAS_VULKAN
