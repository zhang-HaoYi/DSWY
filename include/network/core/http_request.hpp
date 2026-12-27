/**
 * @file http_request.hpp
 * @brief HTTP 请求模型
 *
 * 表示一个 HTTP 请求，包含方法、URL、头部、查询参数和请求体
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#include "http_types.hpp"
#include "url_parser.hpp"
#include <string>
#include <functional>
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
 * @brief HTTP 请求体类型
 */
enum class body_type : uint8_t {
    none,                   ///< 无请求体
    text,                   ///< 纯文本
    form_urlencoded,        ///< application/x-www-form-urlencoded
    binary                  ///< 二进制数据
};

/**
 * @brief HTTP 请求对象
 */
struct DSWY_API request {
    method method_ = method::get;           ///< HTTP 方法
    std::string url_;                       ///< 请求 URL
    version version_ = version::http_1_1;   ///< HTTP 版本
    headers_type headers;                   ///< 请求头
    query_params_type query_params;         ///< 查询参数
    std::string body;                       ///< 请求体（文本）
    std::vector<uint8_t> body_binary;       ///< 请求体（二进制）
    body_type body_type_ = body_type::none; ///< 请求体类型
    std::string host;                       ///< 目标主机（Host 头）

    /**
     * @brief 设置请求方法
     */
    request& set_method(method m);

    /**
     * @brief 设置 URL（自动解析查询参数）
     */
    request& set_url(const std::string& url_str);

    /**
     * @brief 设置查询参数
     */
    request& set_query(const std::string& key, const std::string& value);

    /**
     * @brief 设置请求头
     */
    request& set_header(const std::string& key, const std::string& value);

    /**
     * @brief 设置文本请求体
     */
    request& set_body(const std::string& content, const std::string& content_type = mime::text_plain);

    /**
     * @brief 设置二进制请求体
     */
    request& set_body(const uint8_t* data, size_t length, const std::string& content_type = mime::application_octet_stream);

    /**
     * @brief 设置 JSON 请求体
     */
    request& set_json(const std::string& json_str);

    /**
     * @brief 设置表单数据请求体
     */
    request& set_form(const query_params_type& form_data);

    /**
     * @brief 获取指定请求头的值
     * @return 请求头值，不存在时返回空字符串
     */
    std::string get_header(const std::string& key) const;

    /**
     * @brief 检查是否包含指定请求头
     */
    bool has_header(const std::string& key) const;

    /**
     * @brief 构建查询字符串
     */
    std::string build_query_string() const;

    /**
     * @brief 序列化为原始 HTTP 请求文本（不含请求体）
     */
    std::string serialize_head() const;

    /**
     * @brief 获取解析后的 URL
     */
    url parsed_url() const;

private:
    /**
     * @brief 构建表单查询字符串（静态辅助）
     */
    static std::string build_query_string_for(const query_params_type& params);
};

}