/**
 * @file network_error.hpp
 * @brief 网络异常类
 * 
 * 定义网络模块使用的异常类型
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#include "types.hpp"
#include <stdexcept>
#include "../config.hpp"
// ==============================================================================
// 变量别名向后兼容区（DSWY_API / MYLIB_* 旧名统一由 network_compat.hpp 回写）
// ==============================================================================
#include "network_compat.hpp"

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


namespace network {

/**
 * @brief 网络异常基类
 */
class DSWY_API network_exception : public std::runtime_error {
public:
    network_exception(const std::string& message, int error_code = 0);
    int error_code() const;

private:
    int error_code_;
};

/**
 * @brief 套接字异常
 */
class DSWY_API socket_exception : public network_exception {
public:
    socket_exception(const std::string& operation, int error_code);

private:
    static std::string translate_error_message(int error_code);
};

/**
 * @brief 连接被拒绝异常
 */
class DSWY_API connection_refused_exception : public network_exception {
public:
    connection_refused_exception();
};

/**
 * @brief 连接超时异常
 */
class DSWY_API connection_timeout_exception : public network_exception {
public:
    connection_timeout_exception();
};

/**
 * @brief 连接重置异常
 */
class DSWY_API connection_reset_exception : public network_exception {
public:
    connection_reset_exception();
};

/**
 * @brief 操作将阻塞异常
 */
class DSWY_API would_block_exception : public network_exception {
public:
    would_block_exception();
};

/**
 * @brief 无效套接字异常
 */
class DSWY_API invalid_socket_exception : public network_exception {
public:
    invalid_socket_exception();
};

}