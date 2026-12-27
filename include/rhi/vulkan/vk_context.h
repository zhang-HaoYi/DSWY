#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


// ============================================================================
// include/rhi/vulkan/vk_context.h — Vulkan 渲染上下文（T4a）
//
// 生命周期（对齐 context.h 纯虚面：initialize/shutdown/get_device/
// get_backend_type/is_valid，参照 dx12_context/gl_context 实现）：
//   initialize()：
//     ① C15 validation 请求判定 + VK_LAYER_PATH 注入 + layer/扩展可用性检查
//        （请求时缺失 → 显式失败，禁止静默跳过）
//     ② vkCreateInstance（apiVersion = min(loader, 1.2)，下限要求 1.1）
//     ③ debug utils messenger（消息回调落仓库日志 + error 计数）
//     ④ 物理设备枚举 + 选择策略（vk_select_queue_families / 打分选型）
//     ⑤ 特性/属性查询（vkQuery_features → vk_features 表 + 进程缓存）
//     ⑥ 逻辑设备创建（三队列族各 1 队列；pEnabledFeatures = 真实查询值；
//        设备扩展按枚举结果启用）
//     ⑦ 内部 immediate-submit 命令池
//   shutdown()：wait idle → 内部池 → device → messenger → instance（幂等）
//
// 手册：docs/开发手册/rhi/vulkan/vk_context.md（C12 同批产出）
// ============================================================================

#if defined(DSWY_RHI_HAS_VULKAN)

#include "../context.h"
#include "../types.h"
#include "vk_backend.h"
#include "vk_device.h"
#include "vk_utils.h"
#include "../../message/print.hpp"

#include <memory>
#include <string>
#include <vector>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace vulkan {

    class vk_context : public context {
    public:
        vk_context() = default;

        ~vk_context() override {
            shutdown();   // 析构兜底（幂等，同 gl_context 模式）
        }

        // ── context 纯虚面 ──

        bool initialize() override {
            if (m_initialized) {
                print(MES::_war, "<VK_Context> 上下文已经初始化");
                return true;
            }

            m_core = std::make_shared<vk_gpu_core>();
            std::string err;

            // ① C15：validation 请求判定（debug 默认 / 环境变量强制）
            const bool want_validation = vk_validation_requested();

            // ② instance（含 C15 layer/扩展可用性前置检查）
            if (!create_instance(want_validation, err)) {
                print(MES::_err, "<VK_Context> 初始化失败: {}", err);
                m_core->shutdown();
                m_core.reset();
                return false;
            }

            // ③ debug messenger（C15：请求 validation 时必须成功，否则显式失败）
            if (want_validation) {
                if (!vk_create_debug_messenger(m_core->instance, m_core->debug_messenger, err)) {
                    print(MES::_err, "<VK_Context> 初始化失败: {}", err);
                    m_core->shutdown();
                    m_core.reset();
                    return false;
                }
                m_core->validation_active = true;
            }

            // ④ 物理设备选择
            if (!pick_physical_device(err)) {
                print(MES::_err, "<VK_Context> 初始化失败: {}", err);
                m_core->shutdown();
                m_core.reset();
                return false;
            }

            // ⑤ 逻辑设备 + 队列
            if (!create_logical_device(err)) {
                print(MES::_err, "<VK_Context> 初始化失败: {}", err);
                m_core->shutdown();
                m_core.reset();
                return false;
            }

            // ⑥ 内部 immediate-submit 命令池
            if (!m_core->create_immediate_pool(err)) {
                print(MES::_err, "<VK_Context> 初始化失败: {}", err);
                m_core->shutdown();
                m_core.reset();
                return false;
            }

            // ⑦ 特性表填充（C14：supports_feature 与本表一致）+ 进程缓存
            m_core->features_table = m_feature_query.table;
            set_vk_features_cache(m_core->features_table);

            m_initialized = true;
            print(MES::_inf, "<VK_Context> Vulkan 上下文初始化成功");
            print(MES::_inf, "  - 设备: {}", m_core->props.deviceName);
            print(MES::_inf, "  - 设备 API 版本: {}.{}.{}",
                  VK_API_VERSION_MAJOR(m_core->props.apiVersion),
                  VK_API_VERSION_MINOR(m_core->props.apiVersion),
                  VK_API_VERSION_PATCH(m_core->props.apiVersion));
            print(MES::_inf, "  - 队列族: graphics={} compute={}({}) transfer={}({})",
                  m_core->graphics_family, m_core->compute_family,
                  m_core->dedicated_compute_family ? "独立" : "共享",
                  m_core->transfer_family,
                  m_core->dedicated_transfer_family ? "独立" : "共享");
            print(MES::_inf, "  - Validation: {}（DSWY_RHI_VK_VALIDATION 可强制开关）",
                  m_core->validation_active ? "ON" : "OFF");
            return true;
        }

        void shutdown() override {
            if (!m_initialized && !m_core) return;
            print(MES::_inf, "<VK_Context> 关闭 Vulkan 上下文...");
            if (m_core) {
                m_core->shutdown();   // 幂等：wait idle → 池 → device → messenger → instance
                m_core.reset();
            }
            m_initialized = false;
            m_feature_query = {};
            print(MES::_inf, "<VK_Context> Vulkan 上下文已关闭");
        }

        std::unique_ptr<device> get_device() override {
            // 抽象契约（include/rhi/context.h）：未初始化/已 shutdown 时 get_device 返回空指针
            if (!m_initialized || !m_core || m_core->device == VK_NULL_HANDLE) {
                return nullptr;
            }
            return std::make_unique<vk_device>(m_core);
        }

        backend_type get_backend_type() const override {
            return backend_type::vulkan;
        }

        bool is_valid() const override {
            return m_initialized && m_core && m_core->device != VK_NULL_HANDLE;
        }

        // ── vk 原生扩展访问 ──

        std::shared_ptr<vk_gpu_core> get_core() const { return m_core; }
        VkInstance get_instance() const { return m_core ? m_core->instance : VK_NULL_HANDLE; }
        VkPhysicalDevice get_physical_device() const { return m_core ? m_core->physical : VK_NULL_HANDLE; }

        /// 本次初始化是否启用了 validation（C15 门禁断言用）
        bool validation_active() const { return m_core && m_core->validation_active; }

        /// 当前设备特性表（C14 断言基准）
        const vk_features& get_features_table() const {
            static const vk_features kEmpty{};
            return m_core ? m_core->features_table : kEmpty;
        }

    private:
        bool create_instance(bool want_validation, std::string& err) {
            // loader 版本：要求 ≥1.1（features2 为 core 1.1），封顶按 1.2 请求
            uint32_t loader_version = VK_API_VERSION_1_0;
            auto pfn_enum_version = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
                vkGetInstanceProcAddr(nullptr, "vkEnumerateInstanceVersion"));
            if (pfn_enum_version) pfn_enum_version(&loader_version);
            if (loader_version < VK_API_VERSION_1_1) {
                err = "Vulkan loader 版本 < 1.1（缺少 vkGetPhysicalDeviceFeatures2 能力）";
                return false;
            }
            const uint32_t api_version = (loader_version > VK_API_VERSION_1_2)
                ? VK_API_VERSION_1_2 : loader_version;

            std::vector<const char*> layers;
            std::vector<const char*> extensions;

            if (want_validation) {
                // C15：先保证 layer 可发现（VK_LAYER_PATH 注入），再枚举校验；
                // 缺失/枚举失败 → 显式失败，禁止静默跳过。
                vk_ensure_layer_search_path();
                std::string missing;
                if (!vk_validation_layer_available(missing)) {
                    err = "C15: validation layer 缺失或枚举失败（" + missing +
                          "）——请求 validation 时初始化显式失败，禁止静默跳过";
                    return false;
                }
                if (!vk_instance_extension_available(VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
                    err = std::string("C15: 实例扩展缺失（") +
                          VK_EXT_DEBUG_UTILS_EXTENSION_NAME +
                          "）——请求 validation 时初始化显式失败";
                    return false;
                }
                layers.push_back("VK_LAYER_KHRONOS_validation");
                extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            }

            VkApplicationInfo app{};
            app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
            app.pApplicationName = "mylib-rhi-vulkan";
            app.applicationVersion = VK_MAKE_API_VERSION(0, 1, 0, 0);
            app.pEngineName = "mylib";
            app.engineVersion = VK_MAKE_API_VERSION(0, 1, 0, 0);
            app.apiVersion = api_version;

            VkInstanceCreateInfo ci{};
            ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
            ci.pApplicationInfo = &app;
            ci.enabledLayerCount = static_cast<uint32_t>(layers.size());
            ci.ppEnabledLayerNames = layers.empty() ? nullptr : layers.data();
            ci.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
            ci.ppEnabledExtensionNames = extensions.empty() ? nullptr : extensions.data();

            VkResult r = vkCreateInstance(&ci, nullptr, &m_core->instance);
            if (r != VK_SUCCESS) {
                err = std::string("vkCreateInstance 失败: ") + vk_result_string(r);
                return false;
            }
            return true;
        }

        bool pick_physical_device(std::string& err) {
            auto candidates = vk_enumerate_physical_candidates(m_core->instance);
            if (candidates.empty()) {
                err = "无可用物理设备（vkEnumeratePhysicalDevices 返回空）";
                return false;
            }
            const int best = vk_choose_physical_device(candidates);
            if (best < 0) {
                err = "无满足 graphics 队列族要求的物理设备（软件设备不计）";
                return false;
            }

            uint32_t count = 0;
            vkEnumeratePhysicalDevices(m_core->instance, &count, nullptr);
            std::vector<VkPhysicalDevice> devices(count);
            vkEnumeratePhysicalDevices(m_core->instance, &count, devices.data());
            devices.resize(count);
            const uint32_t index = static_cast<uint32_t>(best);
            if (index >= devices.size()) {
                err = "物理设备索引越界";
                return false;
            }
            m_core->physical = devices[index];

            vkGetPhysicalDeviceProperties(m_core->physical, &m_core->props);
            vkGetPhysicalDeviceMemoryProperties(m_core->physical, &m_core->mem_props);

            vk_queue_family_indices qf = vk_select_queue_families(m_core->physical);
            if (!qf.valid()) {
                err = "所选物理设备无 graphics 队列族";
                return false;
            }
            m_core->graphics_family = qf.graphics;
            m_core->compute_family = qf.compute;
            m_core->transfer_family = qf.transfer;
            m_core->dedicated_compute_family = qf.dedicated_compute;
            m_core->dedicated_transfer_family = qf.dedicated_transfer;

            auto exts = vk_enumerate_device_extension_names(m_core->physical);
            m_core->has_memory_budget_ext = vk_has_extension(exts, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);

            // 特性/属性查询（core 特性 + vk_features 表，C14 数据源）
            m_feature_query = vk_query_features(m_core->physical, m_core->props);
            m_core->core_features = m_feature_query.core;
            return true;
        }

        bool create_logical_device(std::string& err) {
            // 三队列族去重，各 1 条队列（T5 三队列并行铺路）
            const auto families = [&]() {
                vk_queue_family_indices qf;
                qf.graphics = m_core->graphics_family;
                qf.compute = m_core->compute_family;
                qf.transfer = m_core->transfer_family;
                return qf.unique_families();
            }();

            std::vector<VkDeviceQueueCreateInfo> queue_infos;
            const float priority = 1.0f;
            for (uint32_t fam : families) {
                VkDeviceQueueCreateInfo qi{};
                qi.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
                qi.queueFamilyIndex = fam;
                qi.queueCount = 1;
                qi.pQueuePriorities = &priority;
                queue_infos.push_back(qi);
            }

            // 设备扩展：按枚举结果启用（VK_EXT_memory_budget → 预算口径诊断）
            std::vector<const char*> dev_exts;
            if (m_core->has_memory_budget_ext) {
                dev_exts.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
            }

            VkDeviceCreateInfo ci{};
            ci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
            ci.queueCreateInfoCount = static_cast<uint32_t>(queue_infos.size());
            ci.pQueueCreateInfos = queue_infos.data();
            ci.enabledExtensionCount = static_cast<uint32_t>(dev_exts.size());
            ci.ppEnabledExtensionNames = dev_exts.empty() ? nullptr : dev_exts.data();
            ci.pEnabledFeatures = &m_core->core_features;   // 真实查询值（全部支持项）

            VkResult r = vkCreateDevice(m_core->physical, &ci, nullptr, &m_core->device);
            if (r != VK_SUCCESS) {
                err = std::string("vkCreateDevice 失败: ") + vk_result_string(r);
                return false;
            }

            vkGetDeviceQueue(m_core->device, m_core->graphics_family, 0, &m_core->graphics_queue);
            vkGetDeviceQueue(m_core->device, m_core->compute_family, 0, &m_core->compute_queue);
            vkGetDeviceQueue(m_core->device, m_core->transfer_family, 0, &m_core->transfer_queue);
            if (!m_core->graphics_queue) {
                err = "vkGetDeviceQueue(graphics) 返回空队列";
                return false;
            }
            return true;
        }

        std::shared_ptr<vk_gpu_core> m_core;
        vk_feature_query_result m_feature_query{};
        bool m_initialized = false;
    };

} // namespace vulkan
} // namespace rhi

#endif // DSWY_RHI_HAS_VULKAN
