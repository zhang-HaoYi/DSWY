#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


// ============================================================================
// include/rhi/vulkan/vk_utils.h — Vulkan 后端通用工具层（T4）
//
// 职责（全部为 vk 原生实现，C3：不为对齐 DX12/GL 引中间翻译层）：
//   1. C15 Validation 注入：validation 请求判定（debug 默认开 / 环境变量强制）、
//      VK_LAYER_PATH 自动定位（vcpkg layer JSON 与 vulkan-1.dll 同目录）、
//      layer 缺失 → 显式失败（禁止静默跳过）、VK_EXT_debug_utils 消息回调
//      落仓库日志体系（message/print.hpp）+ 进程级 error/warning 计数器
//      （门禁断言用：vk_validation_error_count()）。
//   2. 枚举/映射：texture_format→VkFormat、buffer/texture usage→Vk 标志、
//      filter/address/compare→Vk 枚举、texel 字节数、format aspect。
//   3. 适配器与队列族：原生枚举 + 选择策略（独立/集显打分，跳过软件设备）、
//      graphics/compute/copy 三队列族挑选（为 T5 三队列铺路，缺省回退共享
//      graphics 族）。
//   4. 特性查询：vkGetPhysicalDeviceFeatures2 链 Vulkan11/12/13 特性结构 +
//      设备扩展枚举 → vk_backend.h 的 vk_features 表（C14 诚实口径）。
//   5. vk_gpu_core：context/device/资源共享的后端核心状态（实例、设备、队列、
//      内部分配跟踪、immediate submit）。资源与 device 以 shared_ptr 持有，
//      生命周期契约仍是「context 比 device 长寿、device 比资源长寿」。
//
// 手册：docs/开发手册/rhi/vulkan/vk_utils.md（C12 同批产出）
// ============================================================================

#if defined(DSWY_RHI_HAS_VULKAN)

#include "vk_backend.h"          // vk_features 表 + set_vk_features_cache（T4 填充）
#include "../types.h"
#include "../../debug/env.hpp"  // T3：统一 env 解析 dswy::debug::env_on
#include "../../message/print.hpp"

#include <vulkan/vulkan.h>

#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace vulkan {

    // ==========================================================================
    // 0. VkResult 诊断
    // ==========================================================================

    inline const char* vk_result_string(VkResult r) {
        switch (r) {
            case VK_SUCCESS: return "VK_SUCCESS";
            case VK_NOT_READY: return "VK_NOT_READY";
            case VK_TIMEOUT: return "VK_TIMEOUT";
            case VK_EVENT_SET: return "VK_EVENT_SET";
            case VK_EVENT_RESET: return "VK_EVENT_RESET";
            case VK_INCOMPLETE: return "VK_INCOMPLETE";
            case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
            case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
            case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
            case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
            case VK_ERROR_MEMORY_MAP_FAILED: return "VK_ERROR_MEMORY_MAP_FAILED";
            case VK_ERROR_LAYER_NOT_PRESENT: return "VK_ERROR_LAYER_NOT_PRESENT";
            case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
            case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
            case VK_ERROR_INCOMPATIBLE_DRIVER: return "VK_ERROR_INCOMPATIBLE_DRIVER";
            case VK_ERROR_TOO_MANY_OBJECTS: return "VK_ERROR_TOO_MANY_OBJECTS";
            case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
            case VK_ERROR_FRAGMENTED_POOL: return "VK_ERROR_FRAGMENTED_POOL";
            case VK_ERROR_OUT_OF_POOL_MEMORY: return "VK_ERROR_OUT_OF_POOL_MEMORY";
            case VK_ERROR_INVALID_EXTERNAL_HANDLE: return "VK_ERROR_INVALID_EXTERNAL_HANDLE";
            case VK_ERROR_FRAGMENTATION: return "VK_ERROR_FRAGMENTATION";
            case VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS: return "VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS";
            case VK_ERROR_SURFACE_LOST_KHR: return "VK_ERROR_SURFACE_LOST_KHR";
            case VK_ERROR_NATIVE_WINDOW_IN_USE_KHR: return "VK_ERROR_NATIVE_WINDOW_IN_USE_KHR";
            case VK_SUBOPTIMAL_KHR: return "VK_SUBOPTIMAL_KHR";
            case VK_ERROR_OUT_OF_DATE_KHR: return "VK_ERROR_OUT_OF_DATE_KHR";
            default: return "VK_ERROR_<未知>";
        }
    }

    /// 失败即抛 rhi_error（含 VkResult 文案），成功静默——vk 资源创建统一入口
    inline void vk_check(VkResult r, const char* what) {
        if (r != VK_SUCCESS) {
            throw rhi_error(std::string(what) + " 失败: " + vk_result_string(r));
        }
    }

    // ==========================================================================
    // 1. C15：Validation 请求判定 / layer 发现 / debug messenger / 计数器
    // ==========================================================================

    /// 进程级 validation 消息计数（门禁断言：error 必须为 0）
    /// 落在函数局部静态（跨 TU 同址，无 ODR 分裂——与 backend_registry 同款手法）
    struct vk_validation_counters {
        std::atomic<uint64_t> errors{0};
        std::atomic<uint64_t> warnings{0};
        std::atomic<uint64_t> infos{0};
        std::atomic<uint64_t> messenger_created{0};
    };

    inline vk_validation_counters& vk_validation_state() {
        static vk_validation_counters s;
        return s;
    }

    /// 自上次 reset 以来的 validation error 数（C15 零 error 门禁断言口径）
    inline uint64_t vk_validation_error_count() {
        return vk_validation_state().errors.load(std::memory_order_relaxed);
    }
    inline uint64_t vk_validation_warning_count() {
        return vk_validation_state().warnings.load(std::memory_order_relaxed);
    }
    inline uint64_t vk_validation_info_count() {
        return vk_validation_state().infos.load(std::memory_order_relaxed);
    }
    /// 清零（测试夹具在每个用例前调用，使各用例独立断言）
    inline void vk_validation_reset_counters() {
        auto& s = vk_validation_state();
        s.errors.store(0, std::memory_order_relaxed);
        s.warnings.store(0, std::memory_order_relaxed);
        s.infos.store(0, std::memory_order_relaxed);
    }

    // 环境变量读取统一走 include/debug/env.hpp 的 dswy::debug::env_on（T3）：
    // 原始值读取用 env_on(name, out)，真值判定用 env_on(name)，不再各自实现。

    /// 环境变量写入（VK_LAYER_PATH 自动注入用）
    inline void vk_env_set(const char* name, const std::string& value) {
#ifdef _WIN32
        SetEnvironmentVariableA(name, value.c_str());
#else
        setenv(name, value.c_str(), 1);
#endif
    }

    /// C15 validation 请求判定（优先级从高到低）：
    ///   DSWY_RHI_VK_VALIDATION=1|on|enable|true  → 强制开（Release 门禁通道）
    ///   DSWY_RHI_VK_VALIDATION=0|off|disable|false → 强制关（覆盖 debug 默认）
    ///   未设置 → debug 构建（_DEBUG）默认开、Release 默认关
    inline bool vk_validation_requested() {
        std::string v;
        if (dswy::debug::env_on(DSWY_RHI_VK_VALIDATION, v)) {
            for (auto& c : v) c = static_cast<char>(::tolower(static_cast<unsigned char>(c)));
            if (v == "1" || v == "on" || v == "enable" || v == "true") return true;
            if (v == "0" || v == "off" || v == "disable" || v == "false") return false;
        }
#ifdef _DEBUG
        return true;
#else
        return false;
#endif
    }

    /// VK_LAYER_PATH 未设置时的自动注入（best-effort）：仅当「vulkan-1.dll 所在
    /// 目录」确实含 VkLayer_khronos_validation.json 时才注入——VK_LAYER_PATH 会
    /// 替换 loader 默认搜索路径，指向无 manifest 的目录（如 System32 的
    /// 系统 loader）会反而破坏 registry/默认搜索，故必须先验证 manifest 存在。
    /// vcpkg 布局（layer JSON 与 loader 同放 bin/）在 loader 即 vcpkg loader 时
    /// 命中；系统 loader 场景（exe 按名加载到 System32\vulkan-1.dll）不注入，
    /// 由调用方（测试/宿主）以 VK_LAYER_PATH 显式指定——找不到 layer 时
    /// vk_context 按 C15 显式失败，绝不静默跳过。
    inline bool vk_file_exists(const std::string& path) {
#ifdef _WIN32
        return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES;
#else
        return access(path.c_str(), F_OK) == 0;
#endif
    }

    inline void vk_ensure_layer_search_path() {
        std::string existing;
        if (dswy::debug::env_on("VK_LAYER_PATH", existing) ||
            dswy::debug::env_on("VK_ADD_LAYER_PATH", existing)) {
            return;  // 调用方已指定，不覆盖
        }
#ifdef _WIN32
        HMODULE mod = GetModuleHandleA("vulkan-1.dll");
        if (!mod) return;  // loader 未加载：按默认路径查找
        char path[MAX_PATH] = {};
        DWORD n = GetModuleFileNameA(mod, path, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) return;
        std::string full(path, n);
        size_t pos = full.find_last_of("\\/");
        if (pos == std::string::npos) return;
        std::string dir = full.substr(0, pos);
        // 仅当该目录确有 validation layer manifest 才注入（避免替换默认搜索）
        if (!vk_file_exists(dir + "\\VkLayer_khronos_validation.json")) {
            print(MES::_log, "<VK_Utils> loader 同目录无 validation manifest（{}），"
                  "保持默认 layer 搜索（缺失将按 C15 显式失败）", dir);
            return;
        }
        vk_env_set("VK_LAYER_PATH", dir);
        print(MES::_log, "<VK_Utils> VK_LAYER_PATH 已注入为 loader 同目录: {}", dir);
#else
        (void)existing;  // Linux：依赖系统 SDK / 显式 VK_LAYER_PATH（少改动约束）
#endif
    }

    /// 纯判定函数（可单测）：请求 validation 时，枚举结果必须含
    /// VK_LAYER_KHRONOS_validation，否则显式失败（C15 禁止静默跳过）。
    /// 返回 true = 满足；false = missing_out 写入缺失 layer 名。
    inline bool vk_validation_layer_satisfied(const std::vector<VkLayerProperties>& layers,
                                              std::string& missing_out) {
        for (const auto& l : layers) {
            if (std::strcmp(l.layerName, "VK_LAYER_KHRONOS_validation") == 0) return true;
        }
        missing_out = "VK_LAYER_KHRONOS_validation";
        return false;
    }

    /// 枚举 instance 层；枚举失败也按「不满足」处理（调用方显式失败）
    inline bool vk_validation_layer_available(std::string& missing_out) {
        uint32_t count = 0;
        VkResult r = vkEnumerateInstanceLayerProperties(&count, nullptr);
        if (r != VK_SUCCESS || count == 0) {
            missing_out = std::string("VK_LAYER_KHRONOS_validation（vkEnumerateInstanceLayerProperties 失败或为空: ") +
                          vk_result_string(r) + "）";
            return false;
        }
        std::vector<VkLayerProperties> layers(count);
        r = vkEnumerateInstanceLayerProperties(&count, layers.data());
        if (r != VK_SUCCESS) {
            missing_out = "VK_LAYER_KHRONOS_validation（枚举失败: " + std::string(vk_result_string(r)) + "）";
            return false;
        }
        layers.resize(count);
        return vk_validation_layer_satisfied(layers, missing_out);
    }

    /// debug_utils 扩展可用性（instance 层级，nullptr layer = 全局）
    inline bool vk_instance_extension_available(const char* name) {
        uint32_t count = 0;
        if (vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr) != VK_SUCCESS) return false;
        std::vector<VkExtensionProperties> exts(count);
        if (vkEnumerateInstanceExtensionProperties(nullptr, &count, exts.data()) != VK_SUCCESS) return false;
        exts.resize(count);
        for (const auto& e : exts) {
            if (std::strcmp(e.extensionName, name) == 0) return true;
        }
        return false;
    }

    /// debug utils 消息回调：落仓库日志体系（message/print.hpp），并按严重度
    /// 累加进程级计数器（error 计数 = C15 零 error 门禁断言口径）。
    inline VKAPI_ATTR VkBool32 VKAPI_CALL vk_debug_utils_callback(
        VkDebugUtilsMessageSeverityFlagBitsEXT severity,
        VkDebugUtilsMessageTypeFlagsEXT /*types*/,
        const VkDebugUtilsMessengerCallbackDataEXT* data,
        void* /*user_data*/)
    {
        auto& st = vk_validation_state();
        const char* msg = (data && data->pMessage) ? data->pMessage : "<无消息>";
        if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
            st.errors.fetch_add(1, std::memory_order_relaxed);
            print(MES::_err, "<VK_Validation> {}", msg);
        } else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
            st.warnings.fetch_add(1, std::memory_order_relaxed);
            print(MES::_war, "<VK_Validation> {}", msg);
        } else {
            st.infos.fetch_add(1, std::memory_order_relaxed);
            print(MES::_log, "<VK_Validation> {}", msg);
        }
        return VK_FALSE;  // 不拦截后续回调
    }

    inline VkDebugUtilsMessengerCreateInfoEXT vk_debug_messenger_create_info() {
        VkDebugUtilsMessengerCreateInfoEXT ci{};
        ci.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        ci.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                             VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT |
                             VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT;
        ci.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                         VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                         VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        ci.pfnUserCallback = vk_debug_utils_callback;
        ci.pUserData = nullptr;
        return ci;
    }

    /// 创建 debug messenger（vkGetInstanceProcAddr 动态取函数）。
    /// 返回 false + err：proc 为空 / 创建失败 —— 调用方按 C15 显式失败。
    inline bool vk_create_debug_messenger(VkInstance instance, VkDebugUtilsMessengerEXT& out,
                                          std::string& err) {
        out = VK_NULL_HANDLE;
        auto fn = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
        if (!fn) {
            err = "vkGetInstanceProcAddr(vkCreateDebugUtilsMessengerEXT) 返回空（C15 显式失败）";
            return false;
        }
        VkDebugUtilsMessengerCreateInfoEXT ci = vk_debug_messenger_create_info();
        VkResult r = fn(instance, &ci, nullptr, &out);
        if (r != VK_SUCCESS) {
            err = std::string("vkCreateDebugUtilsMessengerEXT 失败: ") + vk_result_string(r);
            out = VK_NULL_HANDLE;
            return false;
        }
        vk_validation_state().messenger_created.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    /// 销毁 debug messenger（幂等；必须在 vkDestroyInstance 之前）
    inline void vk_destroy_debug_messenger(VkInstance instance, VkDebugUtilsMessengerEXT& messenger) {
        if (!messenger || !instance) return;
        auto fn = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
        if (fn) fn(instance, messenger, nullptr);
        messenger = VK_NULL_HANDLE;
    }

    // ==========================================================================
    // 2. 枚举/格式映射
    // ==========================================================================

    /// texture_format → VkFormat；无对应 Vk 格式（如 r8g8b8_unorm——Vulkan 无
    /// 24 位 RGB 核心格式）返回 VK_FORMAT_UNDEFINED ⇒ supports_texture_format
    /// 诚实返回 false、create_texture 显式失败。
    inline VkFormat vk_to_format(texture_format f) {
        switch (f) {
            case texture_format::r8_unorm:             return VK_FORMAT_R8_UNORM;
            case texture_format::r8g8_unorm:           return VK_FORMAT_R8G8_UNORM;
            case texture_format::r8g8b8_unorm:         return VK_FORMAT_UNDEFINED;
            case texture_format::r8g8b8a8_unorm:       return VK_FORMAT_R8G8B8A8_UNORM;
            case texture_format::r8g8b8a8_srgb:        return VK_FORMAT_R8G8B8A8_SRGB;
            case texture_format::b8g8r8a8_unorm:       return VK_FORMAT_B8G8R8A8_UNORM;
            case texture_format::b8g8r8a8_srgb:        return VK_FORMAT_B8G8R8A8_SRGB;
            case texture_format::r16_unorm:            return VK_FORMAT_R16_UNORM;
            case texture_format::r16g16_unorm:         return VK_FORMAT_R16G16_UNORM;
            case texture_format::r16g16b16a16_unorm:   return VK_FORMAT_R16G16B16A16_UNORM;
            case texture_format::r16g16b16a16_float:   return VK_FORMAT_R16G16B16A16_SFLOAT;
            case texture_format::r16g16_float:         return VK_FORMAT_R16G16_SFLOAT;
            case texture_format::r32_float:            return VK_FORMAT_R32_SFLOAT;
            case texture_format::r32g32_float:         return VK_FORMAT_R32G32_SFLOAT;
            case texture_format::r32g32b32_float:      return VK_FORMAT_R32G32B32_SFLOAT;
            case texture_format::r32g32b32a32_float:   return VK_FORMAT_R32G32B32A32_SFLOAT;
            case texture_format::r32_uint:             return VK_FORMAT_R32_UINT;
            case texture_format::r32g32_uint:          return VK_FORMAT_R32G32_UINT;
            case texture_format::d16_unorm:            return VK_FORMAT_D16_UNORM;
            case texture_format::d24_unorm_s8_uint:    return VK_FORMAT_D24_UNORM_S8_UINT;
            case texture_format::d32_float:            return VK_FORMAT_D32_SFLOAT;
            case texture_format::d32_float_s8_uint:    return VK_FORMAT_D32_SFLOAT_S8_UINT;
            case texture_format::bc1_rgb_unorm:        return VK_FORMAT_BC1_RGB_UNORM_BLOCK;
            case texture_format::bc1_rgba_unorm:       return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
            case texture_format::bc2_unorm:            return VK_FORMAT_BC2_UNORM_BLOCK;
            case texture_format::bc3_unorm:            return VK_FORMAT_BC3_UNORM_BLOCK;
            case texture_format::bc4_unorm:            return VK_FORMAT_BC4_UNORM_BLOCK;
            case texture_format::bc5_unorm:            return VK_FORMAT_BC5_UNORM_BLOCK;
            case texture_format::bc6h_ufloat:          return VK_FORMAT_BC6H_UFLOAT_BLOCK;
            case texture_format::bc7_unorm:            return VK_FORMAT_BC7_UNORM_BLOCK;
            default:                                   return VK_FORMAT_UNDEFINED;
        }
    }

    /// 非压缩格式的单 texel 字节数；压缩/未知返回 0（调用方显式失败）
    inline size_t vk_format_texel_size(VkFormat f) {
        switch (f) {
            case VK_FORMAT_R8_UNORM:
            case VK_FORMAT_R8_SINT:
            case VK_FORMAT_R8_UINT:                    return 1;
            case VK_FORMAT_R8G8_UNORM:                 return 2;
            case VK_FORMAT_R16_UNORM:
            case VK_FORMAT_R16_SFLOAT:                 return 2;
            case VK_FORMAT_R8G8B8A8_UNORM:
            case VK_FORMAT_R8G8B8A8_SRGB:
            case VK_FORMAT_B8G8R8A8_UNORM:
            case VK_FORMAT_B8G8R8A8_SRGB:
            case VK_FORMAT_A2B10G10R10_UNORM_PACK32:   return 4;
            case VK_FORMAT_R16G16_UNORM:
            case VK_FORMAT_R16G16_SFLOAT:              return 4;
            case VK_FORMAT_R32_SFLOAT:
            case VK_FORMAT_R32_UINT:
            case VK_FORMAT_R32_SINT:
            case VK_FORMAT_D16_UNORM:                  return 4;
            case VK_FORMAT_R16G16B16A16_UNORM:
            case VK_FORMAT_R16G16B16A16_SFLOAT:        return 8;
            case VK_FORMAT_R32G32_SFLOAT:
            case VK_FORMAT_R32G32_UINT:                return 8;
            case VK_FORMAT_D24_UNORM_S8_UINT:
            case VK_FORMAT_D32_SFLOAT:                 return 4;
            case VK_FORMAT_D32_SFLOAT_S8_UINT:         return 8;
            case VK_FORMAT_R32G32B32_SFLOAT:           return 12;
            case VK_FORMAT_R32G32B32A32_SFLOAT:        return 16;
            default:                                   return 0;  // 压缩块格式等（T4 不覆盖）
        }
    }

    /// depth/stencil aspect 掩码（创建 image view 用）
    inline VkImageAspectFlags vk_format_aspect(VkFormat f) {
        switch (f) {
            case VK_FORMAT_D16_UNORM:
            case VK_FORMAT_D32_SFLOAT:                 return VK_IMAGE_ASPECT_DEPTH_BIT;
            case VK_FORMAT_D24_UNORM_S8_UINT:
            case VK_FORMAT_D32_SFLOAT_S8_UINT:         return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
            case VK_FORMAT_S8_UINT:                    return VK_IMAGE_ASPECT_STENCIL_BIT;
            default:                                   return VK_IMAGE_ASPECT_COLOR_BIT;
        }
    }

    /// buffer_type + buffer_usage → VkBufferUsageFlags。
    /// 恒并入 TRANSFER_SRC|TRANSFER_DST：拷贝用途由本后端内部 staging 路径
    /// 使用（无该标志 validation 会报错）；与 GL/DX12 无此概念的差异属 vk 原生
    /// 能力面（C3/C5）。
    inline VkBufferUsageFlags vk_to_buffer_usage(buffer_type type, buffer_usage usage) {
        VkBufferUsageFlags flags = VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                   VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        switch (type) {
            case buffer_type::vertex:   flags |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT; break;
            case buffer_type::index:    flags |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT; break;
            case buffer_type::uniform:  flags |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT; break;
            case buffer_type::storage:  flags |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT; break;
            case buffer_type::staging:  break;  // 仅传输
        }
        const auto u = static_cast<int>(usage);
        if (u & static_cast<int>(buffer_usage::transfer_src))   flags |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        if (u & static_cast<int>(buffer_usage::transfer_dst))   flags |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if (u & static_cast<int>(buffer_usage::vertex_buffer))  flags |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
        if (u & static_cast<int>(buffer_usage::index_buffer))   flags |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
        if (u & static_cast<int>(buffer_usage::uniform_buffer)) flags |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
        if (u & static_cast<int>(buffer_usage::storage_buffer)) flags |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        return flags;
    }

    /// memory_property → VkMemoryPropertyFlags
    inline VkMemoryPropertyFlags vk_to_memory_property(memory_property p) {
        VkMemoryPropertyFlags flags = 0;
        const auto v = static_cast<int>(p);
        if (v & static_cast<int>(memory_property::host_visible)) flags |= VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
        if (v & static_cast<int>(memory_property::host_coherent)) flags |= VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        if (v & static_cast<int>(memory_property::device_local)) flags |= VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        return flags;
    }

    /// texture_usage → VkImageUsageFlags（恒并入 TRANSFER_SRC|DST：本后端
    /// upload/readback 内部 staging 拷贝需要）
    inline VkImageUsageFlags vk_to_image_usage(texture_usage u) {
        VkImageUsageFlags flags = VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                  VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        const auto v = static_cast<int>(u);
        if (v & static_cast<int>(texture_usage::sampled))                flags |= VK_IMAGE_USAGE_SAMPLED_BIT;
        if (v & static_cast<int>(texture_usage::storage))                flags |= VK_IMAGE_USAGE_STORAGE_BIT;
        if (v & static_cast<int>(texture_usage::color_attachment))       flags |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        if (v & static_cast<int>(texture_usage::depth_stencil_attachment)) flags |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        return flags;
    }

    inline VkFilter vk_to_filter(filter_mode m) {
        return m == filter_mode::linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    }

    inline VkSamplerAddressMode vk_to_address_mode(address_mode m) {
        switch (m) {
            case address_mode::repeat:          return VK_SAMPLER_ADDRESS_MODE_REPEAT;
            case address_mode::mirrored_repeat: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
            case address_mode::clamp_to_edge:   return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            case address_mode::clamp_to_border: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
            default:                            return VK_SAMPLER_ADDRESS_MODE_REPEAT;
        }
    }

    inline VkCompareOp vk_to_compare_op(compare_op op) {
        switch (op) {
            case compare_op::never:          return VK_COMPARE_OP_NEVER;
            case compare_op::less:           return VK_COMPARE_OP_LESS;
            case compare_op::equal:          return VK_COMPARE_OP_EQUAL;
            case compare_op::less_or_equal:  return VK_COMPARE_OP_LESS_OR_EQUAL;
            case compare_op::greater:        return VK_COMPARE_OP_GREATER;
            case compare_op::not_equal:      return VK_COMPARE_OP_NOT_EQUAL;
            case compare_op::greater_or_equal: return VK_COMPARE_OP_GREATER_OR_EQUAL;
            case compare_op::always:         return VK_COMPARE_OP_ALWAYS;
            default:                         return VK_COMPARE_OP_NEVER;
        }
    }

    inline VkImageType vk_to_image_type(texture_type t) {
        switch (t) {
            case texture_type::texture_3d:  return VK_IMAGE_TYPE_3D;
            case texture_type::texture_cube:
            case texture_type::texture_2d:
            default:                        return VK_IMAGE_TYPE_2D;
        }
    }

    inline VkImageViewType vk_to_image_view_type(texture_type t, uint32_t array_layers) {
        switch (t) {
            case texture_type::texture_3d:  return VK_IMAGE_VIEW_TYPE_3D;
            case texture_type::texture_cube:
                                          return VK_IMAGE_VIEW_TYPE_CUBE;
            default:
                return array_layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
        }
    }

    // ==========================================================================
    // 3. 队列族挑选 / 适配器选择
    // ==========================================================================

    /// 三队列族（T5 铺路）：graphics 必需；compute/transfer 优先独立族
    /// （可与 graphics 并行），无独立族时回退共享 graphics 族。
    struct vk_queue_family_indices {
        uint32_t graphics = VK_QUEUE_FAMILY_IGNORED;
        uint32_t compute  = VK_QUEUE_FAMILY_IGNORED;
        uint32_t transfer = VK_QUEUE_FAMILY_IGNORED;
        bool dedicated_compute = false;
        bool dedicated_transfer = false;

        bool valid() const { return graphics != VK_QUEUE_FAMILY_IGNORED; }
        /// 去重后的族集合（创建 VkDeviceQueueCreateInfo 用）
        std::vector<uint32_t> unique_families() const {
            std::vector<uint32_t> v;
            auto push = [&v](uint32_t f) {
                if (f == VK_QUEUE_FAMILY_IGNORED) return;
                for (uint32_t x : v) if (x == f) return;
                v.push_back(f);
            };
            push(graphics); push(compute); push(transfer);
            return v;
        }
    };

    /// 单设备的队列族挑选（原生 vkGetPhysicalDeviceQueueFamilyProperties）
    inline vk_queue_family_indices vk_select_queue_families(VkPhysicalDevice physical) {
        vk_queue_family_indices out;
        uint32_t count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
        if (count == 0) return out;
        std::vector<VkQueueFamilyProperties> props(count);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, props.data());
        props.resize(count);

        for (uint32_t i = 0; i < count; ++i) {
            const auto flags = props[i].queueFlags;
            if ((flags & VK_QUEUE_GRAPHICS_BIT) && out.graphics == VK_QUEUE_FAMILY_IGNORED) {
                out.graphics = i;
            }
        }
        if (out.graphics == VK_QUEUE_FAMILY_IGNORED) return out;  // 无 graphics 族 ⇒ 设备不可用

        // 独立 compute 族：有 COMPUTE 且【不是】graphics 族（真并行）
        for (uint32_t i = 0; i < count; ++i) {
            const auto flags = props[i].queueFlags;
            if ((flags & VK_QUEUE_COMPUTE_BIT) && i != out.graphics) {
                out.compute = i;
                out.dedicated_compute = true;
                break;
            }
        }
        if (out.compute == VK_QUEUE_FAMILY_IGNORED) out.compute = out.graphics;

        // 独立 transfer 族：有 TRANSFER 且不含 GRAPHICS/COMPUTE（纯拷贝族）
        for (uint32_t i = 0; i < count; ++i) {
            const auto flags = props[i].queueFlags;
            if ((flags & VK_QUEUE_TRANSFER_BIT) &&
                !(flags & VK_QUEUE_GRAPHICS_BIT) && !(flags & VK_QUEUE_COMPUTE_BIT)) {
                out.transfer = i;
                out.dedicated_transfer = true;
                break;
            }
        }
        if (out.transfer == VK_QUEUE_FAMILY_IGNORED) {
            // 次选：非 graphics 的 TRANSFER 族（含 compute+transfer）
            for (uint32_t i = 0; i < count; ++i) {
                const auto flags = props[i].queueFlags;
                if ((flags & VK_QUEUE_TRANSFER_BIT) && i != out.graphics) {
                    out.transfer = i;
                    out.dedicated_transfer = true;
                    break;
                }
            }
        }
        if (out.transfer == VK_QUEUE_FAMILY_IGNORED) out.transfer = out.graphics;
        return out;
    }

    /// 适配器候选（原生枚举结果 + 选择策略输入）
    struct vk_physical_candidate {
        uint32_t index = 0;
        std::string name;
        uint32_t vendor_id = 0;
        VkPhysicalDeviceType type = VK_PHYSICAL_DEVICE_TYPE_OTHER;
        int score = -1;                    // <0 = 不可用
        bool has_graphics = false;
        bool dedicated_compute = false;
        bool dedicated_transfer = false;
        bool memory_budget_ext = false;
    };

    /// 设备扩展枚举（名字列表）
    inline std::vector<std::string> vk_enumerate_device_extension_names(VkPhysicalDevice physical) {
        std::vector<std::string> out;
        uint32_t count = 0;
        if (vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr) != VK_SUCCESS) return out;
        std::vector<VkExtensionProperties> exts(count);
        if (vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, exts.data()) != VK_SUCCESS) return out;
        exts.resize(count);
        out.reserve(exts.size());
        for (const auto& e : exts) out.emplace_back(e.extensionName);
        return out;
    }

    inline bool vk_has_extension(const std::vector<std::string>& exts, const char* name) {
        for (const auto& e : exts) {
            if (e == name) return true;
        }
        return false;
    }

    /// 选择策略打分（可自带后端专属方法，C3 原生）：
    ///   无 graphics 族 / 软件设备（TYPE_CPU）→ 不可用；
    ///   独立 +100、集显 +50、虚拟 +10；独立 compute 族 +10、独立 transfer 族 +10、
    ///   VK_EXT_memory_budget +5（诊断口径）。同分取先枚举者。
    inline int vk_score_physical_device(const vk_physical_candidate& c) {
        if (!c.has_graphics) return -1;
        int score = 0;
        switch (c.type) {
            case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   score += 100; break;
            case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: score += 50;  break;
            case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:     score += 10;  break;
            case VK_PHYSICAL_DEVICE_TYPE_CPU:             score -= 1000; break;
            default:                                      score += 1;   break;
        }
        if (c.dedicated_compute) score += 10;
        if (c.dedicated_transfer) score += 10;
        if (c.memory_budget_ext) score += 5;
        return score;
    }

    /// 枚举全部物理设备候选（带分数）
    inline std::vector<vk_physical_candidate> vk_enumerate_physical_candidates(VkInstance instance) {
        std::vector<vk_physical_candidate> out;
        uint32_t count = 0;
        if (vkEnumeratePhysicalDevices(instance, &count, nullptr) != VK_SUCCESS || count == 0) return out;
        std::vector<VkPhysicalDevice> devices(count);
        if (vkEnumeratePhysicalDevices(instance, &count, devices.data()) != VK_SUCCESS) return out;
        devices.resize(count);

        out.reserve(devices.size());
        for (uint32_t i = 0; i < devices.size(); ++i) {
            vk_physical_candidate c;
            c.index = i;
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(devices[i], &props);
            c.name = props.deviceName;
            c.vendor_id = props.vendorID;
            c.type = props.deviceType;
            vk_queue_family_indices qf = vk_select_queue_families(devices[i]);
            c.has_graphics = qf.valid();
            c.dedicated_compute = qf.dedicated_compute;
            c.dedicated_transfer = qf.dedicated_transfer;
            auto exts = vk_enumerate_device_extension_names(devices[i]);
            c.memory_budget_ext = vk_has_extension(exts, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
            c.score = vk_score_physical_device(c);
            out.push_back(std::move(c));
        }
        return out;
    }

    /// 从候选中选最优（-1 = 全部不可用）
    inline int vk_choose_physical_device(const std::vector<vk_physical_candidate>& candidates) {
        int best = -1, best_score = -1;
        for (int i = 0; i < static_cast<int>(candidates.size()); ++i) {
            if (candidates[i].score > best_score) {
                best_score = candidates[i].score;
                best = i;
            }
        }
        return best_score >= 0 ? best : -1;
    }

    // ==========================================================================
    // 4. 特性查询（vk_features 表按真实能力填充，C14）
    // ==========================================================================

    /// 特性查询结果：原始 core 特性（vkCreateDevice pEnabledFeatures 用）
    /// + vk_backend.h 的 vk_features 表（supports_feature 基准）
    struct vk_feature_query_result {
        VkPhysicalDeviceFeatures core{};   // vkGetPhysicalDeviceFeatures2 的 features
        vk_features table{};               // RHI 语义表
    };

    /// vkGetPhysicalDeviceFeatures2 链 Vulkan11/12/13 特性结构（按设备版本
    /// 条件链入，结构体零初始化），并枚举设备扩展补全扩展门控字段。
    /// 字段口径（每个字段的来源在 vk_backend.md 手册逐项列明）：
    ///   core feature bit → 直取；compute_shader / uniform_buffer /
    ///   shader_storage_buffer → Vulkan 核心保证（无 feature bit）恒 true；
    ///   raytracing / mesh_shader / conservative_rasterization →
    ///   设备扩展枚举；timeline_semaphore / descriptor_indexing /
    ///   dynamic_rendering → 1.2/1.3 特性结构或扩展名。
    inline vk_feature_query_result vk_query_features(VkPhysicalDevice physical,
                                                     const VkPhysicalDeviceProperties& props) {
        vk_feature_query_result out;

        VkPhysicalDeviceFeatures2 f2{};
        f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        VkPhysicalDeviceVulkan11Features f11{};
        f11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
        VkPhysicalDeviceVulkan12Features f12{};
        f12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        VkPhysicalDeviceVulkan13Features f13{};
        f13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;

        const bool has11 = props.apiVersion >= VK_API_VERSION_1_1;
        const bool has12 = props.apiVersion >= VK_API_VERSION_1_2;
        const bool has13 = props.apiVersion >= VK_API_VERSION_1_3;
        if (has13) { f2.pNext = &f11; f11.pNext = &f12; f12.pNext = &f13; }
        else if (has12) { f2.pNext = &f11; f11.pNext = &f12; }
        else if (has11) { f2.pNext = &f11; }

        vkGetPhysicalDeviceFeatures2(physical, &f2);
        out.core = f2.features;

        const auto exts = vk_enumerate_device_extension_names(physical);

        auto& t = out.table;
        t.compute_shader             = true;   // Vulkan 核心保证（无 feature bit）
        t.tessellation               = f2.features.tessellationShader != VK_FALSE;
        t.geometry_shader            = f2.features.geometryShader != VK_FALSE;
        t.multi_draw_indirect        = f2.features.multiDrawIndirect != VK_FALSE;
        t.uniform_buffer             = true;   // Vulkan 核心保证（无 feature bit）
        t.shader_storage_buffer      = true;   // 同上
        t.texture_filter_anisotropic = f2.features.samplerAnisotropy != VK_FALSE;
        t.texture_compression_bc     = f2.features.textureCompressionBC != VK_FALSE;
        t.raytracing = vk_has_extension(exts, "VK_KHR_acceleration_structure") ||
                       vk_has_extension(exts, "VK_KHR_ray_query") ||
                       vk_has_extension(exts, "VK_KHR_ray_tracing_pipeline");
        t.mesh_shader = vk_has_extension(exts, "VK_EXT_mesh_shader") ||
                        vk_has_extension(exts, "VK_NV_mesh_shader");
        t.conservative_rasterization = vk_has_extension(exts, "VK_EXT_conservative_rasterization");
        t.timeline_semaphore = (has12 && f12.timelineSemaphore != VK_FALSE) ||
                               vk_has_extension(exts, "VK_KHR_timeline_semaphore");
        t.descriptor_indexing = (has12 && f12.descriptorIndexing != VK_FALSE) ||
                                vk_has_extension(exts, "VK_EXT_descriptor_indexing");
        t.dynamic_rendering = (has13 && f13.dynamicRendering != VK_FALSE) ||
                              vk_has_extension(exts, "VK_KHR_dynamic_rendering");
        return out;
    }

    /// supports_feature 字符串 → vk_features 字段（表外一律 false，C14 诚实口径）。
    /// 字符串即表字段名（vk_backend.md 列出全集）。
    inline bool vk_features_lookup(const vk_features& f, const std::string& feature) {
        if (feature == "compute_shader")             return f.compute_shader;
        if (feature == "tessellation")               return f.tessellation;
        if (feature == "geometry_shader")            return f.geometry_shader;
        if (feature == "multi_draw_indirect")        return f.multi_draw_indirect;
        if (feature == "shader_storage_buffer")      return f.shader_storage_buffer;
        if (feature == "uniform_buffer")             return f.uniform_buffer;
        if (feature == "texture_filter_anisotropic") return f.texture_filter_anisotropic;
        if (feature == "texture_compression_bc")     return f.texture_compression_bc;
        if (feature == "raytracing")                 return f.raytracing;
        if (feature == "mesh_shader")                return f.mesh_shader;
        if (feature == "conservative_rasterization") return f.conservative_rasterization;
        if (feature == "timeline_semaphore")         return f.timeline_semaphore;
        if (feature == "descriptor_indexing")        return f.descriptor_indexing;
        if (feature == "dynamic_rendering")          return f.dynamic_rendering;
        return false;  // 表外字符串（含 GL/DX12 专属项）一律 false
    }

    // ==========================================================================
    // 5. 内存类型查找
    // ==========================================================================

    /// 找内存类型：required 必须全部满足；preferred 在满足者中优先。
    /// 返回 -1 = 无匹配（调用方显式失败，不静默降级）。
    inline int vk_find_memory_type(VkPhysicalDevice physical, uint32_t type_bits,
                                   VkMemoryPropertyFlags required,
                                   VkMemoryPropertyFlags preferred) {
        VkPhysicalDeviceMemoryProperties mem{};
        vkGetPhysicalDeviceMemoryProperties(physical, &mem);
        int fallback = -1;
        for (uint32_t i = 0; i < mem.memoryTypeCount; ++i) {
            if (!(type_bits & (1u << i))) continue;
            const VkMemoryPropertyFlags flags = mem.memoryTypes[i].propertyFlags;
            if ((flags & required) != required) continue;
            if ((flags & preferred) == preferred) return static_cast<int>(i);
            if (fallback < 0) fallback = static_cast<int>(i);
        }
        return fallback;
    }

    // ==========================================================================
    // 6. vk_gpu_core —— context/device/资源共享的后端核心状态
    // ==========================================================================

    /// 分配跟踪条目（vk_vram_monitor 的 used 口径 = 本后端自身分配总量，
    /// 自洽、可断言相对变化；硬件 heapUsage 报告本机存在固定缺陷不入账）
    struct vk_gpu_core {
        // ── 实例/调试 ──
        VkInstance instance = VK_NULL_HANDLE;
        VkDebugUtilsMessengerEXT debug_messenger = VK_NULL_HANDLE;
        bool validation_active = false;

        // ── 物理/逻辑设备 ──
        VkPhysicalDevice physical = VK_NULL_HANDLE;
        VkDevice device = VK_NULL_HANDLE;
        VkPhysicalDeviceProperties props{};
        VkPhysicalDeviceFeatures core_features{};      // vkCreateDevice pEnabledFeatures
        VkPhysicalDeviceMemoryProperties mem_props{};
        vk_features features_table{};                  // C14 supports_feature 基准

        // ── 队列族（T5 三队列） ──
        uint32_t graphics_family = 0;
        uint32_t compute_family = 0;
        uint32_t transfer_family = 0;
        bool dedicated_compute_family = false;
        bool dedicated_transfer_family = false;
        VkQueue graphics_queue = VK_NULL_HANDLE;
        VkQueue compute_queue = VK_NULL_HANDLE;
        VkQueue transfer_queue = VK_NULL_HANDLE;

        // ── 设备扩展 ──
        bool has_memory_budget_ext = false;

        // ── 内部分配跟踪（monitor used 口径） ──
        mutable std::mutex alloc_mutex;
        std::unordered_map<VkDeviceMemory, VkDeviceSize> alloc_sizes;
        std::atomic<uint64_t> allocated_bytes{0};

        // ── 内部 immediate submit（graphics 族命令池，互斥串行） ──
        std::mutex immed_mutex;
        VkCommandPool immed_pool = VK_NULL_HANDLE;

        /// 创建内部命令池（initialize 末尾调用）
        bool create_immediate_pool(std::string& err) {
            if (immed_pool != VK_NULL_HANDLE) return true;
            VkCommandPoolCreateInfo ci{};
            ci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
            ci.flags = 0;                       // 长期复用，不 RESET（record 间不重置）
            ci.queueFamilyIndex = graphics_family;
            VkResult r = vkCreateCommandPool(device, &ci, nullptr, &immed_pool);
            if (r != VK_SUCCESS) {
                err = std::string("vkCreateCommandPool(内部 immediate) 失败: ") + vk_result_string(r);
                return false;
            }
            return true;
        }

        /// 一次性录制-提交-等待（T4 staging 拷贝 / 纹理上传读回用；
        /// T5 起正式 command pool/buffer 落地后内部路径可换轨）。
        /// graphics_queue 上串行执行，fence 等待完成后返回 ⇒ 结果立即可见。
        bool immediate_submit(const std::function<void(VkCommandBuffer)>& record,
                              std::string* err_out = nullptr) {
            auto fail = [&](const std::string& m) {
                if (err_out) *err_out = m;
                print(MES::_err, "<VK_Utils> immediate_submit 失败: {}", m);
                return false;
            };
            if (!device || immed_pool == VK_NULL_HANDLE || !graphics_queue) {
                return fail("设备/命令池/队列未就绪");
            }
            std::lock_guard<std::mutex> lk(immed_mutex);

            VkCommandBufferAllocateInfo ai{};
            ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            ai.commandPool = immed_pool;
            ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            ai.commandBufferCount = 1;
            VkCommandBuffer cmd = VK_NULL_HANDLE;
            VkResult r = vkAllocateCommandBuffers(device, &ai, &cmd);
            if (r != VK_SUCCESS) return fail(std::string("vkAllocateCommandBuffers: ") + vk_result_string(r));

            VkCommandBufferBeginInfo bi{};
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            r = vkBeginCommandBuffer(cmd, &bi);
            if (r != VK_SUCCESS) {
                vkFreeCommandBuffers(device, immed_pool, 1, &cmd);
                return fail(std::string("vkBeginCommandBuffer: ") + vk_result_string(r));
            }
            record(cmd);
            r = vkEndCommandBuffer(cmd);
            if (r != VK_SUCCESS) {
                vkFreeCommandBuffers(device, immed_pool, 1, &cmd);
                return fail(std::string("vkEndCommandBuffer: ") + vk_result_string(r));
            }

            VkFenceCreateInfo fi{};
            fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
            VkFence fence = VK_NULL_HANDLE;
            r = vkCreateFence(device, &fi, nullptr, &fence);
            if (r != VK_SUCCESS) {
                vkFreeCommandBuffers(device, immed_pool, 1, &cmd);
                return fail(std::string("vkCreateFence: ") + vk_result_string(r));
            }

            VkSubmitInfo si{};
            si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            si.commandBufferCount = 1;
            si.pCommandBuffers = &cmd;
            r = vkQueueSubmit(graphics_queue, 1, &si, fence);
            if (r == VK_SUCCESS) {
                r = vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
            }
            vkDestroyFence(device, fence, nullptr);
            vkFreeCommandBuffers(device, immed_pool, 1, &cmd);
            if (r != VK_SUCCESS) return fail(std::string("提交/等待: ") + vk_result_string(r));
            return true;
        }

        /// 分配设备内存并计入跟踪（vk_vram_monitor used 口径的数据源）。
        /// out_type_index：实际选中的内存类型索引（调用方据此判定
        /// host_visible/coherent，避免二次选型与分配实际选择漂移）。
        VkResult allocate_memory(const VkMemoryRequirements& reqs, VkMemoryPropertyFlags flags,
                                 VkDeviceMemory& out, VkDeviceSize& out_size,
                                 uint32_t* out_type_index = nullptr) {
            out = VK_NULL_HANDLE;
            out_size = 0;
            if (out_type_index) *out_type_index = 0;
            int type = vk_find_memory_type(physical, reqs.memoryTypeBits, flags, flags);
            if (type < 0) return VK_ERROR_FORMAT_NOT_SUPPORTED;  // 无匹配内存类型
            VkMemoryAllocateInfo ai{};
            ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            ai.allocationSize = reqs.size;
            ai.memoryTypeIndex = static_cast<uint32_t>(type);
            VkResult r = vkAllocateMemory(device, &ai, nullptr, &out);
            if (r != VK_SUCCESS) { out = VK_NULL_HANDLE; return r; }
            {
                std::lock_guard<std::mutex> lk(alloc_mutex);
                alloc_sizes[out] = reqs.size;
                allocated_bytes.fetch_add(reqs.size, std::memory_order_relaxed);
            }
            out_size = reqs.size;
            if (out_type_index) *out_type_index = static_cast<uint32_t>(type);
            return VK_SUCCESS;
        }

        /// 释放设备内存并减记跟踪
        void free_memory(VkDeviceMemory mem) {
            if (mem == VK_NULL_HANDLE) return;
            VkDeviceSize size = 0;
            {
                std::lock_guard<std::mutex> lk(alloc_mutex);
                auto it = alloc_sizes.find(mem);
                if (it != alloc_sizes.end()) { size = it->second; alloc_sizes.erase(it); }
            }
            vkFreeMemory(device, mem, nullptr);
            if (size > 0) allocated_bytes.fetch_sub(size, std::memory_order_relaxed);
        }

        /// 当前后端自身分配总量（字节）
        uint64_t own_allocated_bytes() const {
            return allocated_bytes.load(std::memory_order_relaxed);
        }

        /// 销毁核心对象（幂等；顺序：wait idle → 内部池 → device →
        /// debug messenger → instance）。资源对象必须先于本调用销毁
        /// （context/device 生命周期契约，与 GL/DX12 一致）。
        void shutdown() {
            if (device != VK_NULL_HANDLE) {
                vkDeviceWaitIdle(device);
            }
            if (immed_pool != VK_NULL_HANDLE && device != VK_NULL_HANDLE) {
                vkDestroyCommandPool(device, immed_pool, nullptr);
            }
            immed_pool = VK_NULL_HANDLE;
            if (device != VK_NULL_HANDLE) {
                vkDestroyDevice(device, nullptr);
                device = VK_NULL_HANDLE;
            }
            // 分配跟踪清账（device 已销毁，条目失效）
            {
                std::lock_guard<std::mutex> lk(alloc_mutex);
                alloc_sizes.clear();
            }
            allocated_bytes.store(0, std::memory_order_relaxed);
            // messenger 必须先于 instance 销毁（C15）
            if (debug_messenger != VK_NULL_HANDLE && instance != VK_NULL_HANDLE) {
                vk_destroy_debug_messenger(instance, debug_messenger);
            }
            debug_messenger = VK_NULL_HANDLE;
            if (instance != VK_NULL_HANDLE) {
                vkDestroyInstance(instance, nullptr);
                instance = VK_NULL_HANDLE;
            }
            physical = VK_NULL_HANDLE;
            graphics_queue = compute_queue = transfer_queue = VK_NULL_HANDLE;
            validation_active = false;
        }

        ~vk_gpu_core() {
            // 兜底（正常路径由 vk_context::shutdown 调 shutdown()）：
            // 仍持有对象时销毁——按契约这是调用方顺序错误，但不静默泄漏。
            shutdown();
        }
    };

    // ==========================================================================
    // 7. staging 拷贝助手（device-local buffer 的 CPU↔GPU 内部搬运）
    //    全部走 vk_gpu_core::immediate_submit（原生一次性提交，C3）
    // ==========================================================================

    /// 临时 host 可见缓冲（immediate 拷贝的暂存）
    struct vk_temp_host_buffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkDeviceSize size = 0;
    };

    inline bool vk_create_temp_host_buffer(vk_gpu_core* core, VkDeviceSize size,
                                           vk_temp_host_buffer& out, std::string& err) {
        out = {};
        out.size = size;
        VkBufferCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        ci.size = size;
        ci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VkResult r = vkCreateBuffer(core->device, &ci, nullptr, &out.buffer);
        if (r != VK_SUCCESS) {
            err = std::string("vkCreateBuffer(临时 staging): ") + vk_result_string(r);
            return false;
        }
        VkMemoryRequirements reqs{};
        vkGetBufferMemoryRequirements(core->device, out.buffer, &reqs);
        VkDeviceSize allocated = 0;
        r = core->allocate_memory(reqs,
                                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                  out.memory, allocated);
        if (r != VK_SUCCESS) {
            vkDestroyBuffer(core->device, out.buffer, nullptr);
            out.buffer = VK_NULL_HANDLE;
            err = std::string("临时 staging 内存分配失败: ") + vk_result_string(r);
            return false;
        }
        r = vkBindBufferMemory(core->device, out.buffer, out.memory, 0);
        if (r != VK_SUCCESS) {
            core->free_memory(out.memory);
            vkDestroyBuffer(core->device, out.buffer, nullptr);
            out = {};
            err = std::string("vkBindBufferMemory(临时 staging): ") + vk_result_string(r);
            return false;
        }
        return true;
    }

    inline void vk_destroy_temp_host_buffer(vk_gpu_core* core, vk_temp_host_buffer& b) {
        if (!core || !core->device) { b = {}; return; }
        if (b.buffer) vkDestroyBuffer(core->device, b.buffer, nullptr);
        if (b.memory) core->free_memory(b.memory);
        b = {};
    }

    /// host → device-local buffer 拷贝（staging 上传路径）
    inline bool vk_copy_host_to_buffer(vk_gpu_core* core, VkBuffer dst, VkDeviceSize dst_offset,
                                       const void* src, VkDeviceSize size) {
        if (!core || !dst || !src || size == 0) return false;
        std::string err;
        vk_temp_host_buffer tmp;
        if (!vk_create_temp_host_buffer(core, size, tmp, err)) {
            print(MES::_err, "<VK_Utils> upload staging 创建失败: {}", err);
            return false;
        }
        void* mapped = nullptr;
        VkResult r = vkMapMemory(core->device, tmp.memory, 0, VK_WHOLE_SIZE, 0, &mapped);
        if (r != VK_SUCCESS) {
            vk_destroy_temp_host_buffer(core, tmp);
            print(MES::_err, "<VK_Utils> upload staging map 失败: {}", vk_result_string(r));
            return false;
        }
        std::memcpy(mapped, src, static_cast<size_t>(size));
        vkUnmapMemory(core->device, tmp.memory);

        bool ok = core->immediate_submit([&](VkCommandBuffer cmd) {
            VkBufferCopy region{};
            region.srcOffset = 0;
            region.dstOffset = dst_offset;
            region.size = size;
            vkCmdCopyBuffer(cmd, tmp.buffer, dst, 1, &region);
        }, &err);
        if (!ok) print(MES::_err, "<VK_Utils> upload 拷贝提交失败: {}", err);
        vk_destroy_temp_host_buffer(core, tmp);
        return ok;
    }

    /// device-local buffer → host 拷贝（staging 读回路径）
    inline bool vk_copy_buffer_to_host(vk_gpu_core* core, VkBuffer src, VkDeviceSize src_offset,
                                       void* dst, VkDeviceSize size) {
        if (!core || !src || !dst || size == 0) return false;
        std::string err;
        vk_temp_host_buffer tmp;
        if (!vk_create_temp_host_buffer(core, size, tmp, err)) {
            print(MES::_err, "<VK_Utils> readback staging 创建失败: {}", err);
            return false;
        }
        bool ok = core->immediate_submit([&](VkCommandBuffer cmd) {
            VkBufferCopy region{};
            region.srcOffset = src_offset;
            region.dstOffset = 0;
            region.size = size;
            vkCmdCopyBuffer(cmd, src, tmp.buffer, 1, &region);
        }, &err);
        if (!ok) {
            print(MES::_err, "<VK_Utils> readback 拷贝提交失败: {}", err);
            vk_destroy_temp_host_buffer(core, tmp);
            return false;
        }
        void* mapped = nullptr;
        VkResult r = vkMapMemory(core->device, tmp.memory, 0, VK_WHOLE_SIZE, 0, &mapped);
        if (r != VK_SUCCESS) {
            vk_destroy_temp_host_buffer(core, tmp);
            print(MES::_err, "<VK_Utils> readback staging map 失败: {}", vk_result_string(r));
            return false;
        }
        std::memcpy(dst, mapped, static_cast<size_t>(size));
        vkUnmapMemory(core->device, tmp.memory);
        vk_destroy_temp_host_buffer(core, tmp);
        return true;
    }

} // namespace vulkan
} // namespace rhi

#endif // DSWY_RHI_HAS_VULKAN
