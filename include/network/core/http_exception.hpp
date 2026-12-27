/**
 * @file http_exception.hpp
 * @brief HTTP 异常体系
 *
 * 定义 HTTP 层面的异常类型，覆盖网络错误、超时、TLS、重定向等场景
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#include "network/network_error.hpp"
#include <string>
#include "../../config.hpp"
// ==============================================================================
// 变量别名向后兼容区（DSWY_API / MYLIB_* 旧名统一由 network_compat.hpp 回写）
// ==============================================================================
#include "../network_compat.hpp"

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


namespace network::http {

/**
 * @brief HTTP 异常基类
 */
class DSWY_API http_exception : public network::network_exception {
public:
    http_exception(const std::string& message, int error_code = 0);
};

/**
 * @brief HTTP 连接超时异常
 */
class DSWY_API http_connect_timeout : public http_exception {
public:
    http_connect_timeout(const std::string& host, uint16_t port);
};

/**
 * @brief HTTP 读取超时异常
 */
class DSWY_API http_read_timeout : public http_exception {
public:
    explicit http_read_timeout(uint32_t timeout_ms);
};

/**
 * @brief HTTP 写入超时异常
 */
class DSWY_API http_write_timeout : public http_exception {
public:
    explicit http_write_timeout(uint32_t timeout_ms);
};

/**
 * @brief TLS/SSL 握手异常
 */
class DSWY_API http_tls_error : public http_exception {
public:
    explicit http_tls_error(const std::string& detail);
};

/**
 * @brief HTTP 重定向异常（超过最大重定向次数）
 */
class DSWY_API http_redirect_limit_exceeded : public http_exception {
public:
    http_redirect_limit_exceeded(uint32_t limit, const std::string& last_url);
};

/**
 * @brief HTTP 协议解析异常
 */
class DSWY_API http_protocol_error : public http_exception {
public:
    explicit http_protocol_error(const std::string& detail);
};

/**
 * @brief HTTP 连接失败异常
 */
class DSWY_API http_connection_failed : public http_exception {
public:
    http_connection_failed(const std::string& host, uint16_t port, const std::string& detail);
};

}