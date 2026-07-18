#pragma once

/**
 * client_error.h — AI/client 模块统一错误码
 *
 * 设计:
 *  - 为 AI 客户端模块提供领域错误枚举
 *  - 通过 mylib::result<T, client_error> 统一返回值
 *  - ADL 提供中文错误描述与 mylib::error_code 映射
 */

#include <string>
#include "mylib/result.hpp"

namespace AI {
namespace llm {

// ========== AI 客户端领域错误码 ==========

enum class client_error {
    success = 0,              // 成功
    config_not_found,         // 配置文件不存在
    config_parse_error,       // 配置文件解析失败
    config_load_error,        // 配置文件加载失败
    cache_load_error,         // 缓存加载失败
    cache_save_error,         // 缓存保存失败
    cache_miss,               // 缓存未命中
    backend_not_registered,   // 后端未注册
    backend_not_available,    // 后端不可用
    network_error,            // 网络错误
    request_timeout,          // 请求超时
    parse_error,              // 响应解析错误
    unsupported_operation,    // 不支持的操作
    internal_error            // 内部错误
};

// ========== 统一结果类型别名 ==========

template<typename T>
using client_result = mylib::result<T, client_error>;

// ========== ADL 中文错误描述 ==========

inline std::string error_message(client_error e) {
    switch (e) {
        case client_error::success:              return "成功";
        case client_error::config_not_found:     return "配置文件不存在";
        case client_error::config_parse_error:   return "配置文件解析失败";
        case client_error::config_load_error:    return "配置文件加载失败";
        case client_error::cache_load_error:     return "缓存加载失败";
        case client_error::cache_save_error:     return "缓存保存失败";
        case client_error::cache_miss:           return "缓存未命中";
        case client_error::backend_not_registered: return "后端未注册";
        case client_error::backend_not_available:  return "后端不可用";
        case client_error::network_error:        return "网络错误";
        case client_error::request_timeout:      return "请求超时";
        case client_error::parse_error:          return "响应解析错误";
        case client_error::unsupported_operation: return "不支持的操作";
        case client_error::internal_error:       return "内部错误";
        default:                                 return "未知客户端错误";
    }
}

// ========== 映射到项目级通用错误码 ==========

inline mylib::error_code to_mylib_error(client_error e) {
    switch (e) {
        case client_error::success:              return mylib::error_code::success;
        case client_error::config_not_found:     return mylib::error_code::not_found;
        case client_error::config_parse_error:   return mylib::error_code::parse_error;
        case client_error::config_load_error:    return mylib::error_code::io_error;
        case client_error::cache_load_error:     return mylib::error_code::io_error;
        case client_error::cache_save_error:     return mylib::error_code::io_error;
        case client_error::cache_miss:           return mylib::error_code::not_found;
        case client_error::backend_not_registered: return mylib::error_code::not_found;
        case client_error::backend_not_available:  return mylib::error_code::unavailable;
        case client_error::network_error:        return mylib::error_code::io_error;
        case client_error::request_timeout:      return mylib::error_code::timeout;
        case client_error::parse_error:          return mylib::error_code::parse_error;
        case client_error::unsupported_operation: return mylib::error_code::unsupported;
        case client_error::internal_error:       return mylib::error_code::internal_error;
        default:                                 return mylib::error_code::unknown;
    }
}

} // namespace llm
} // namespace AI
