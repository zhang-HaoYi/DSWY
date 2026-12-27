/**
 * @file llama_transport.hpp
 * @brief llama HTTP 传输层抽象
 * @details 把「HTTP 传输」从「子进程生命周期」中拆出：上层 LlamaApi 只依赖
 *          抽象 HttpTransport，测试可注入 mock，生产默认走内置最小 HTTP/1.1
 *          客户端（detail/socket_transport，无外部依赖）。
 */

#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


#include "llama_error.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace comm::llama {

/**
 * @brief HTTP 请求（传输层无关：目标地址 + 方法 + 路径 + 体）
 */
struct HttpRequest {
    std::string host = "127.0.0.1";   ///< 目标主机
    std::uint16_t port = 0;           ///< 目标端口（0 视为参数非法）
    std::string method = "GET";       ///< 方法（大写惯例：GET/POST）
    std::string path = "/";           ///< 请求路径（必须以 / 开头，可带 query）
    std::string body;                 ///< 请求体（空则不发体）
    std::string content_type;         ///< 请求体类型；空且体为空时不发该头
    int timeout_ms = 3000;            ///< 本次请求连接+发送+读取的总超时
    std::vector<std::pair<std::string, std::string>> headers;  ///< 额外头部（追加在标准头之后）
};

/**
 * @brief HTTP 响应（结构化状态码 + 原始体）
 */
struct HttpResponse {
    int status_code = 0;   ///< 状态码（未收到响应时为 0）
    std::string body;      ///< 响应体（chunked 已解码）

    /// 2xx 视为成功
    [[nodiscard]] bool ok() const noexcept {
        return status_code >= 200 && status_code < 300;
    }
};

/**
 * @brief HTTP 传输层抽象（可注入、可 mock）
 * @details 实现方负责把 HttpRequest 送上线并回填 HttpResponse；
 *          传输层失败用 LlamaError 表达（connection_failed/request_failed/
 *          timeout/invalid_argument/parse_error），HTTP 状态码不是传输错误。
 */
class DSWY_API HttpTransport {
public:
    HttpTransport() = default;
    virtual ~HttpTransport() = default;

    HttpTransport(const HttpTransport&) = default;
    HttpTransport& operator=(const HttpTransport&) = default;
    HttpTransport(HttpTransport&&) = default;
    HttpTransport& operator=(HttpTransport&&) = default;

    /// 送一次请求；返回结构化响应或传输错误
    virtual llama_result<HttpResponse> send(const HttpRequest& request) = 0;
};

/**
 * @brief 创建默认传输（内置最小 HTTP/1.1 客户端，无外部依赖）
 * @details 每次请求独立建连、发完即关（Connection: close），面向本机
 *          llama-server 的小 JSON 报文场景。
 */
DSWY_API std::shared_ptr<HttpTransport> make_socket_transport();

} // namespace comm::llama
