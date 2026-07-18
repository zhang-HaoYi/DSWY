#pragma once

/**
 * @file module_exception.hpp
 * @brief 模块加载器异常类
 */

#include <stdexcept>
#include <string>

namespace mylib {

/**
 * @brief 模块加载器异常类
 * 
 * 用于报告模块注册、加载、初始化过程中的各类错误
 */
class module_exception : public std::runtime_error {
public:
    /**
     * @brief 异常类型枚举
     */
    enum class type {
        not_registered,        ///< 模块未注册
        already_loaded,        ///< 模块已加载
        circular_dependency,   ///< 循环依赖
        init_failed,           ///< 初始化失败
        dependency_failed,     ///< 依赖模块初始化失败
        shutdown_failed        ///< 关闭失败
    };

    /**
     * @brief 构造函数
     * @param error_type 异常类型
     * @param message 错误描述信息
     */
    module_exception(type error_type, std::string message)
        : std::runtime_error(message)
        , error_type_(error_type) {}

    /**
     * @brief 获取异常类型
     * @return 异常类型枚举值
     */
    type get_error_type() const noexcept {
        return error_type_;
    }

    /**
     * @brief 获取异常类型名称（用于日志输出）
     * @param t 异常类型
     * @return 类型名称字符串
     */
    static const char* type_name(type t) noexcept {
        switch (t) {
            case type::not_registered:      return "not_registered";
            case type::already_loaded:      return "already_loaded";
            case type::circular_dependency: return "circular_dependency";
            case type::init_failed:         return "init_failed";
            case type::dependency_failed:   return "dependency_failed";
            case type::shutdown_failed:     return "shutdown_failed";
            default:                        return "unknown";
        }
    }

private:
    type error_type_;  ///< 异常类型
};

} // namespace mylib
