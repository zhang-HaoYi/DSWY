/**
 * @file http_parser.hpp
 * @brief HTTP 协议解析器
 *
 * 解析原始 HTTP 文本为请求/响应对象，支持 Content-Length 和 chunked 传输
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#include "http_request.hpp"
#include "http_response.hpp"
#include <string>
#include <vector>
#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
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
 * @brief HTTP 解析异常
 */
class DSWY_API http_parse_error : public std::runtime_error {
public:
    explicit http_parse_error(const std::string& message);
};

/**
 * @brief HTTP 解析器
 */
class DSWY_API http_parser {
public:
    /**
     * @brief 从原始文本解析 HTTP 请求
     * @param raw 原始 HTTP 请求文本（含头部，不含请求体）
     * @return 解析后的请求对象
     */
    static request parse_request(const std::string& raw);

    /**
     * @brief 尝试从流式缓冲区解析一个完整的 HTTP 请求
     *
     * 用于服务器场景：TCP 数据可能分块到达，本方法判断缓冲区中是否包含
     * 一个完整的请求（头部 + Content-Length 指定的 body）。
     *
     * @param buffer 累积的原始数据
     * @param consumed 输出本请求消耗的字节数（含头部和 body）
     * @return 完整请求对象；数据不足时返回 std::nullopt
     */
    static std::optional<request> try_parse_request(const std::string& buffer, size_t& consumed);

    /**
     * @brief 从原始文本解析 HTTP 响应
     * @param raw 原始 HTTP 响应文本（含头部）
     * @return 解析后的响应对象
     */
    static response parse_response(const std::string& raw);

    /**
     * @brief 解析请求行
     * @param line 请求行字符串（如 "GET /path HTTP/1.1"）
     * @param out_method 输出方法
     * @param out_url 输出 URL
     * @param out_version 输出版本
     */
    static void parse_request_line(const std::string& line,
                                   method& out_method,
                                   std::string& out_url,
                                   version& out_version);

    /**
     * @brief 解析状态行
     * @param line 状态行字符串（如 "HTTP/1.1 200 OK"）
     * @param out_version 输出版本
     * @param out_status_code 输出状态码
     * @param out_reason 输出原因短语
     */
    static void parse_status_line(const std::string& line,
                                  version& out_version,
                                  int& out_status_code,
                                  std::string& out_reason);

    /**
     * @brief 解析头部键值对
     * @param header_block 头部块文本
     * @return 头部映射
     */
    static headers_type parse_headers(const std::string& header_block);

    /**
     * @brief 从 socket 读取并解析完整 HTTP 响应
     * @param socket_fn 读取函数，返回读取的字节数
     * @param buffer 缓冲区
     * @param buffer_size 缓冲区大小
     * @param timeout_ms 超时时间
     * @return 解析后的响应对象
     */
    using read_fn = std::function<int(uint8_t* buf, size_t len)>;
    static response read_response(read_fn reader, uint32_t timeout_ms = 30000);

private:
    /**
     * @brief 读取一行（直到 \r\n）
     */
    static std::string read_line(read_fn& reader, std::string& leftover);

    /**
     * @brief 根据头部读取完整响应体
     */
    static void read_body(read_fn& reader, response& resp, const std::string& leftover, uint32_t timeout_ms);

    /**
     * @brief 读取 Content-Length 指定长度的 body
     */
    static std::string read_content_length_body(read_fn& reader, size_t length, std::string& leftover);

    /**
     * @brief 读取 chunked 编码的 body
     */
    static std::string read_chunked_body(read_fn& reader, std::string& leftover);
};

}