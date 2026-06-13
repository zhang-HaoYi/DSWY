#pragma once

/**
 * @file debug_macros.h
 * @brief RHI调试宏定义
 * 
 * 提供编译时调试开关和调试辅助宏
 */

#include "../../message/print.hpp"

namespace rhi {
namespace debug {

// 编译时调试开关（通过预处理器定义控制）
#ifndef RHI_DEBUG_ENABLE
    #ifdef _DEBUG
        #define RHI_DEBUG_ENABLE 1
    #else
        #define RHI_DEBUG_ENABLE 0
    #endif
#endif

// 调试日志级别
enum class debug_level {
    none = 0,       // 不输出任何调试信息
    error = 1,      // 仅输出错误
    warning = 2,    // 输出错误和警告
    info = 3,       // 输出错误、警告和信息
    verbose = 4,    // 输出所有调试信息（包括详细跟踪）
    all = 5         // 输出所有可能的调试信息
};

// 全局调试级别（运行时可配置）
inline debug_level current_debug_level = 
#if RHI_DEBUG_ENABLE
    debug_level::info;
#else
    debug_level::error;
#endif

// 调试日志输出宏
#if RHI_DEBUG_ENABLE
    #define RHI_DEBUG_LOG(level, message) \
        do { \
            if (::rhi::debug::should_log(::rhi::debug::debug_level::level)) { \
                print(MES::_log, "[RHI_DEBUG] " + std::string(message)); \
            } \
        } while(0)

    #define RHI_DEBUG_ERROR(message) \
        do { \
            print(MES::_err, "[RHI_DEBUG_ERROR] " + std::string(message)); \
        } while(0)

    #define RHI_DEBUG_WARN(message) \
        do { \
            if (::rhi::debug::should_log(::rhi::debug::debug_level::warning)) { \
                print(MES::_war, "[RHI_DEBUG_WARN] " + std::string(message)); \
            } \
        } while(0)

    #define RHI_DEBUG_INFO(message) \
        do { \
            if (::rhi::debug::should_log(::rhi::debug::debug_level::info)) { \
                print(MES::_log, "[RHI_DEBUG_INFO] " + std::string(message)); \
            } \
        } while(0)

    #define RHI_DEBUG_VERBOSE(message) \
        do { \
            if (::rhi::debug::should_log(::rhi::debug::debug_level::verbose)) { \
                print(MES::_log, "[RHI_DEBUG_VERBOSE] " + std::string(message)); \
            } \
        } while(0)

    // API调用追踪宏
    #define RHI_DEBUG_API_CALL(api_name, ...) \
        do { \
            if (::rhi::debug::should_log(::rhi::debug::debug_level::verbose)) { \
                print(MES::_log, "[RHI_API] " + std::string(api_name)); \
            } \
        } while(0)

    // 资源创建追踪宏
    #define RHI_DEBUG_RESOURCE_CREATE(resource_type, resource_ptr) \
        do { \
            if (::rhi::debug::should_log(::rhi::debug::debug_level::info)) { \
                std::ostringstream oss; \
                oss << "[RHI_RESOURCE] 创建 " << resource_type << ": " << resource_ptr; \
                print(MES::_log, oss.str()); \
            } \
        } while(0)

    // 资源销毁追踪宏
    #define RHI_DEBUG_RESOURCE_DESTROY(resource_type, resource_ptr) \
        do { \
            if (::rhi::debug::should_log(::rhi::debug::debug_level::info)) { \
                std::ostringstream oss; \
                oss << "[RHI_RESOURCE] 销毁 " << resource_type << ": " << resource_ptr; \
                print(MES::_log, oss.str()); \
            } \
        } while(0)
#else
    #define RHI_DEBUG_LOG(level, message) ((void)0)
    #define RHI_DEBUG_ERROR(message) ((void)0)
    #define RHI_DEBUG_WARN(message) ((void)0)
    #define RHI_DEBUG_INFO(message) ((void)0)
    #define RHI_DEBUG_VERBOSE(message) ((void)0)
    #define RHI_DEBUG_API_CALL(api_name, ...) ((void)0)
    #define RHI_DEBUG_RESOURCE_CREATE(resource_type, resource_ptr) ((void)0)
    #define RHI_DEBUG_RESOURCE_DESTROY(resource_type, resource_ptr) ((void)0)
#endif

// 判断是否应该输出指定级别的日志
inline bool should_log(debug_level level) {
    return static_cast<int>(level) <= static_cast<int>(current_debug_level);
}

// 设置调试级别
inline void set_debug_level(debug_level level) {
    current_debug_level = level;
    print(MES::_log, "[RHI_DEBUG] 调试级别设置为: " + std::to_string(static_cast<int>(level)));
}

// 获取当前调试级别
inline debug_level get_debug_level() {
    return current_debug_level;
}

// 检查调试模式是否启用
inline bool is_debug_enabled() {
#if RHI_DEBUG_ENABLE
    return true;
#else
    return false;
#endif
}

} // namespace debug
} // namespace rhi
