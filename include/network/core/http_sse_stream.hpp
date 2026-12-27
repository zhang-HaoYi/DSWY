// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

/**
 * http_sse_stream.hpp — SSE 流式 POST 扩展
 *
 * 基于 http_connection 的 chunked transfer reading + SSE 事件分发
 * 用于 LLM 流式输出等 Server-Sent Events 场景
 */

#include "http_connection.hpp"
#include <string>
#include <functional>
#include "../../config.hpp"
// ==============================================================================
// 变量别名向后兼容区（DSWY_API / MYLIB_* 旧名统一由 network_compat.hpp 回写）
// ==============================================================================
#include "../network_compat.hpp"

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）

namespace network::http {

struct DSWY_API sse_event {
    std::string event_type;   // SSE event: 字段 (默认 "message")
    std::string data;         // SSE data: 字段 (可能多行拼接)
    std::string id;           // SSE id: 字段 (可选)
};

using sse_event_callback = std::function<bool(const sse_event&)>;

class DSWY_API http_sse_stream {
public:
    explicit http_sse_stream(http_connection& conn);
    ~http_sse_stream() = default;

    http_sse_stream(const http_sse_stream&) = delete;
    http_sse_stream& operator=(const http_sse_stream&) = delete;

    /**
     * 发送 POST 并开始流式读取 SSE
     * @param path 请求路径 (如 "/v1/chat/completions")
     * @param body_str JSON 请求体（已序列化的字符串）
     * @param callback 每条 SSE 事件回调，返回 true 继续，false 中断
     * @return 是否正常完成 (false = 中断或错误)
     */
    bool post_stream(const std::string& path,
                     const std::string& body_str,
                     sse_event_callback callback);

private:
    http_connection& conn_;

    void send_request_head(const std::string& path,
                           const std::string& host,
                           const std::string& body_str);

    bool read_line(std::string& line);

    void parse_sse_line(const std::string& line, sse_event& current,
                        sse_event_callback& callback);

    /**
     * 将原始 socket 字节流按 chunked 编码解码后追加到 read_buf_
     * 用于响应头检测到 Transfer-Encoding: chunked 时的透明解码
     */
    void decode_chunked_append(const uint8_t* data, size_t len);

    std::string read_buf_;
    size_t read_pos_ = 0;
    bool chunked_mode_ = false;
    size_t current_chunk_size_ = 0;
    bool stream_done_ = false;
    std::string chunk_header_buf_;   ///< chunked 编码：累积不完整的 chunk size 行
};

} // namespace network::http