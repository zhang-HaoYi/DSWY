/**
 * @file http_response.hpp
 * @brief HTTP 响应模型
 *
 * 表示一个 HTTP 响应，包含状态码、头部和响应体
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#include "http_types.hpp"
#include <string>
#include <vector>
#include <cstdint>
#include <optional>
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
 * @brief HTTP 响应对象
 */
struct DSWY_API response {
    version version_ = version::http_1_1;   ///< HTTP 版本
    int status_code = 0;                     ///< 状态码
    std::string reason_phrase;               ///< 原因短语
    headers_type headers;                    ///< 响应头
    std::string body;                        ///< 响应体文本
    std::vector<uint8_t> body_binary;        ///< 响应体二进制

    /**
     * @brief 检查响应是否成功（2xx 状态码）
     */
    bool is_success() const;

    /**
     * @brief 检查是否为重定向（3xx 状态码）
     */
    bool is_redirect() const;

    /**
     * @brief 检查是否为客户端错误（4xx 状态码）
     */
    bool is_client_error() const;

    /**
     * @brief 检查是否为服务器错误（5xx 状态码）
     */
    bool is_server_error() const;

    /**
     * @brief 获取 Location 头（重定向目标）
     * @return Location 值，不存在时返回空 optional
     */
    std::optional<std::string> location() const;

    /**
     * @brief 获取 Content-Type
     */
    std::string content_type() const;

    /**
     * @brief 获取 Content-Length
     * @return 内容长度，未设置时返回 -1
     */
    int64_t content_length() const;

    /**
     * @brief 获取指定响应头的值
     */
    std::string get_header(const std::string& key) const;

    /**
     * @brief 检查是否包含指定响应头
     */
    bool has_header(const std::string& key) const;

    /**
     * @brief 检查连接是否应该关闭
     */
    bool should_close() const;

    /**
     * @brief 检查是否支持分块传输
     */
    bool is_chunked() const;
};

}