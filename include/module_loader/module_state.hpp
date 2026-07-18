#pragma once

/**
 * @file module_state.hpp
 * @brief 模块运行时状态枚举
 */

namespace mylib {

/**
 * @brief 模块运行时状态枚举
 * 
 * 用于追踪模块的生命周期状态，支持循环依赖检测和状态查询
 */
enum class module_state {
    unregistered,    ///< 未注册
    registered,      ///< 已注册但未初始化
    initializing,    ///< 初始化中（用于循环依赖检测）
    initialized,     ///< 已初始化
    failed,          ///< 初始化失败
    shutting_down    ///< 关闭中
};

} // namespace mylib
