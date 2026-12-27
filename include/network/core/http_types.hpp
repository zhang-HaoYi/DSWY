/**
 * @file http_types.hpp
 * @brief HTTP 基础类型定义
 *
 * 定义 HTTP 协议使用的枚举、常量和基础类型
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#include <cstdint>
#include <string>
#include <map>
#include <vector>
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
 * @brief HTTP 方法枚举
 */
enum class method : uint8_t {
    get,
    post,
    put,
    del,       // DELETE 避免与宏冲突
    head,
    options,
    patch
};

/**
 * @brief 将 HTTP 方法转换为字符串
 */
DSWY_API const char* method_to_string(method m);

/**
 * @brief 将字符串解析为 HTTP 方法
 */
DSWY_API method string_to_method(const std::string& str);

/**
 * @brief HTTP 版本
 */
enum class version : uint8_t {
    http_1_0,
    http_1_1,
    http_2_0
};

/**
 * @brief 将 HTTP 版本转换为字符串
 */
DSWY_API const char* version_to_string(version v);

/**
 * @brief HTTP 状态码分类
 */
enum class status_class : uint8_t {
    informational = 1,  // 1xx
    success = 2,        // 2xx
    redirection = 3,    // 3xx
    client_error = 4,   // 4xx
    server_error = 5    // 5xx
};

/**
 * @brief 获取状态码所属分类
 */
DSWY_API status_class get_status_class(int status_code);

/**
 * @brief 常用 HTTP 状态码
 */
namespace status {
    constexpr int ok = 200;
    constexpr int created = 201;
    constexpr int accepted = 202;
    constexpr int no_content = 204;
    constexpr int moved_permanently = 301;
    constexpr int found = 302;
    constexpr int not_modified = 304;
    constexpr int bad_request = 400;
    constexpr int unauthorized = 401;
    constexpr int forbidden = 403;
    constexpr int not_found = 404;
    constexpr int method_not_allowed = 405;
    constexpr int request_timeout = 408;
    constexpr int payload_too_large = 413;
    constexpr int internal_server_error = 500;
    constexpr int bad_gateway = 502;
    constexpr int service_unavailable = 503;
}

/**
 * @brief 获取状态码对应的默认原因短语
 */
DSWY_API const char* default_reason_phrase(int status_code);

/**
 * @brief 常用 MIME 类型
 */
namespace mime {
    constexpr const char* text_plain = "text/plain";
    constexpr const char* text_html = "text/html";
    constexpr const char* text_css = "text/css";
    constexpr const char* text_javascript = "text/javascript";
    constexpr const char* application_json = "application/json";
    constexpr const char* application_xml = "application/xml";
    constexpr const char* application_octet_stream = "application/octet-stream";
    constexpr const char* application_form_urlencoded = "application/x-www-form-urlencoded";
    constexpr const char* multipart_form_data = "multipart/form-data";
    constexpr const char* image_png = "image/png";
    constexpr const char* image_jpeg = "image/jpeg";
    constexpr const char* image_gif = "image/gif";
}

/**
 * @brief HTTP 头部键值对
 */
using headers_type = std::map<std::string, std::string, std::less<>>;

/**
 * @brief 查询参数键值对
 */
using query_params_type = std::map<std::string, std::string, std::less<>>;

}