/**
 * @file http_codec.hpp
 * @brief HTTP 报文编解码（实现细节）
 * @details 请求序列化与响应解析独立于套接字，便于单测用合成字节流钉住口径。
 *          响应解析支持 Content-Length 与 Transfer-Encoding: chunked。
 *          约束：detail 符号跨 TU（含单测）使用，以 DSWY_API 导出（非对外承诺 API）；
 *          公共头不得包含。
 */

#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


#include "../llama_error.hpp"
#include "../llama_transport.hpp"
#include <string>

namespace comm::llama::detail {

/**
 * @brief 序列化请求（请求行 + Host/Connection/Content-Length/[Content-Type] + 额外头 + 体）
 * @details 追加 Connection: close（每次请求独立建连）；body 为空发 Content-Length: 0。
 *          路径不含 CR/LF（调用方负责校验，见 socket 传输的参数检查）。
 */
DSWY_API std::string build_request_bytes(const HttpRequest& request);

/**
 * @brief 解析完整响应字节（状态行 + 头部 + 体）
 * @param raw 已收齐的完整响应
 * @details chunked 自动解码；声明的 Content-Length 与实际体长度不符返回 parse_error。
 */
DSWY_API llama_result<HttpResponse> parse_response(const std::string& raw);

/**
 * @brief Transfer-Encoding: chunked 解码
 * @return 解码后的体；分块结构非法返回 parse_error
 */
DSWY_API llama_result<std::string> dechunk(const std::string& body);

/**
 * @brief 判断响应字节是否已收齐（socket 传输的读循环用）
 * @param raw 当前已收到的字节
 * @param complete 输出：true 表示已收齐可解析，false 表示继续读
 * @return false 表示字节流已非法（状态行/头部无法成立），调用方按 parse_error 处理
 * @details 头部未收齐时输出 false 并返回 true（继续读）；有 Content-Length
 *          按其长度判断；chunked 按终止块判断；两者皆无时输出 false，
 *          读到对端关闭后由调用方置 true。
 */
DSWY_API bool response_bytes_complete(const std::string& raw, bool& complete);

} // namespace comm::llama::detail
