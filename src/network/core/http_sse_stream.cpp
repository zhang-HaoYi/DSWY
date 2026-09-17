/**
 * @file http_sse_stream.cpp
 * @brief SSE 流式 POST 实现
 *
 * 基于 http_connection 的 chunked transfer reading + SSE 事件分发
 * 用于 LLM 流式输出等 Server-Sent Events 场景
 *
 * 发送路径：构建完整 HTTP 请求（headers + chunked body），
 *           经 send_body_chunk() 一次性投递（不消费响应）。
 * 读取路径：receive_data() 逐块读取 → decode_chunked_append() 透明解码 chunked 编码
 *           → read_buf_ 缓存解码后的纯数据 → read_line() 按 \n 切行。
 */

#include "network/core/http_sse_stream.hpp"
#include "message/print.hpp"
#include <sstream>
#include <algorithm>
#include <stdexcept>

namespace network::http {

// ==================== 构造 ====================

http_sse_stream::http_sse_stream(http_connection& conn)
    : conn_(conn) {}

// ==================== 发送请求 ====================

void http_sse_stream::send_request_head(
    const std::string& path,
    const std::string& host,
    const std::string& body_str)
{
    // 构建完整 HTTP/1.1 请求：请求头 + chunked 编码的请求体
    std::ostringstream req;
    req << "POST " << path << " HTTP/1.1\r\n";
    req << "Host: " << host << "\r\n";
    req << "Content-Type: application/json\r\n";
    req << "Transfer-Encoding: chunked\r\n";
    req << "Accept: text/event-stream\r\n";
    req << "Connection: keep-alive\r\n";
    req << "\r\n";

    // chunked 编码的请求体
    req << std::hex << body_str.size() << "\r\n";
    req << body_str << "\r\n";
    req << "0\r\n\r\n";

    // 经 send_body_chunk() 投递，不消费响应（send_raw 会消费响应，不适用流式场景）
    std::string full_request = req.str();
    conn_.send_body_chunk(
        reinterpret_cast<const uint8_t*>(full_request.data()),
        full_request.size());
}

// ==================== 流式读取主入口 ====================

bool http_sse_stream::post_stream(
    const std::string& path,
    const std::string& body_str,
    sse_event_callback callback)
{
    // 确保连接已建立（send_body_chunk 要求已连接）
    if (!conn_.is_connected()) {
        if (!conn_.connect()) {
            print(MES::_err, "<SSE> Failed to connect to " + conn_.config().host);
            return false;
        }
    }

    // 1. 发送完整请求
    send_request_head(path, conn_.config().host, body_str);

    // 2. 读取响应状态行（如 "HTTP/1.1 200 OK\r\n"）
    std::string status_line;
    if (!read_line(status_line)) {
        print(MES::_err, "<SSE> Failed to read response status line");
        return false;
    }

    // 可选：检查状态码
    {
        std::string trimmed = status_line;
        while (!trimmed.empty() && (trimmed.back() == '\r' || trimmed.back() == '\n'))
            trimmed.pop_back();
        print(MES::_log, "<SSE> Response: " + trimmed);
    }

    // 3. 读取响应头，检测 Transfer-Encoding: chunked
    std::string header_line;
    while (read_line(header_line)) {
        // 去除尾部 \r\n
        std::string trimmed = header_line;
        while (!trimmed.empty() && (trimmed.back() == '\r' || trimmed.back() == '\n'))
            trimmed.pop_back();

        // 空行 = 头部结束
        if (trimmed.empty()) break;

        // 检测 chunked 传输编码
        if (trimmed.find("Transfer-Encoding: chunked") != std::string::npos ||
            trimmed.find("transfer-encoding: chunked") != std::string::npos) {
            chunked_mode_ = true;
        }
    }

    // 4. 读取 SSE 事件流
    sse_event current;
    current.event_type = "message";  // SSE 规范：无 event 字段时默认为 "message"
    std::string line;

    while (read_line(line)) {
        // 去除行尾 \r\n
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
            line.pop_back();

        // 空行 = 事件边界：分发当前事件
        if (line.empty()) {
            if (!current.data.empty()) {
                if (!callback(current)) return false;
            }
            current = sse_event{};
            current.event_type = "message";  // SSE 规范：无 event 字段时默认为 "message"
            continue;
        }

        parse_sse_line(line, current, callback);
    }

    // 刷新最后一个未分发的事件
    if (!current.data.empty()) {
        callback(current);
    }

    return true;
}

// ==================== 行读取（支持 chunked 解码） ====================

bool http_sse_stream::read_line(std::string& line) {
    if (stream_done_) return false;

    while (true) {
        // 从解码后的缓冲区中查找 \n
        auto pos = read_buf_.find('\n', read_pos_);
        if (pos != std::string::npos) {
            line = read_buf_.substr(read_pos_, pos - read_pos_ + 1);
            read_pos_ = pos + 1;
            return true;
        }

        // 压缩缓冲区，避免无限增长
        if (read_pos_ > 0) {
            read_buf_ = read_buf_.substr(read_pos_);
            read_pos_ = 0;
        }

        // 从连接读取更多原始数据
        char buf[4096];
        size_t received = 0;
        if (!conn_.receive_data(reinterpret_cast<uint8_t*>(buf),
                                sizeof(buf), received) || received == 0) {
            stream_done_ = true;
            // 返回缓冲区中剩余的数据（可能不含 \n）
            if (!read_buf_.empty()) {
                line = read_buf_.substr(read_pos_);
                read_buf_.clear();
                read_pos_ = 0;
                return !line.empty();
            }
            return false;
        }

        if (!chunked_mode_) {
            // 非 chunked：原始数据直接进缓冲区
            read_buf_.append(buf, received);
        } else {
            // chunked：透明解码后追加到缓冲区
            decode_chunked_append(reinterpret_cast<const uint8_t*>(buf), received);
        }
    }
}

// ==================== Chunked 编码透明解码 ====================

void http_sse_stream::decode_chunked_append(const uint8_t* data, size_t len) {
    size_t offset = 0;

    while (offset < len && !stream_done_) {
        // ---- 阶段1：读取 chunk size 行（十六进制数字 + \r\n） ----
        if (current_chunk_size_ == 0) {
            // 累积字节直到遇到 \n，形成完整的 chunk size 行
            while (offset < len) {
                char c = static_cast<char>(data[offset++]);
                if (c == '\n') {
                    // chunk_header_buf_ 中现在包含 hex digits + 可能的 \r
                    // 去除尾部 \r\n
                    while (!chunk_header_buf_.empty() &&
                           (chunk_header_buf_.back() == '\r' || chunk_header_buf_.back() == '\n'))
                        chunk_header_buf_.pop_back();

                    // 空行跳过（某些服务器可能发送空行）
                    if (chunk_header_buf_.empty()) continue;

                    // 解析十六进制 chunk 大小（非十六进制数据导致 stoul 抛异常）
                    try {
                        current_chunk_size_ = std::stoul(chunk_header_buf_, nullptr, 16);
                    } catch (...) {
                        stream_done_ = true;
                        return;
                    }
                    chunk_header_buf_.clear();

                    if (current_chunk_size_ == 0) {
                        stream_done_ = true;  // 最后一个 chunk（零长度）
                        return;
                    }
                    break;  // 进入数据读取阶段
                }
                chunk_header_buf_ += c;
            }

            // 如果读完所有原始数据还没凑齐 chunk size 行，等下次 read
            if (current_chunk_size_ == 0 && offset >= len) return;
        }

        // ---- 阶段2：复制 chunk 数据 ----
        if (current_chunk_size_ > 0 && offset < len) {
            size_t available = len - offset;
            size_t to_copy = std::min(available, current_chunk_size_);
            read_buf_.append(reinterpret_cast<const char*>(data + offset), to_copy);
            offset += to_copy;
            current_chunk_size_ -= to_copy;

            // ---- 阶段3：chunk 数据读完后，跳过尾部 \r\n ----
            if (current_chunk_size_ == 0) {
                while (offset < len) {
                    char c = static_cast<char>(data[offset]);
                    if (c == '\r' || c == '\n') {
                        offset++;
                    } else {
                        break;  // 下一个 chunk 的 size 行开始了
                    }
                }
            }
        }
    }
}

// ==================== SSE 行解析 ====================

void http_sse_stream::parse_sse_line(
    const std::string& line,
    sse_event& current,
    sse_event_callback& callback)
{
    // SSE 规范：每行格式为 "field:value" 或 "field: value"
    auto colon = line.find(':');
    if (colon == std::string::npos) return;

    std::string field = line.substr(0, colon);
    std::string value = line.substr(colon + 1);
    // SSE 规范：冒号后的首个空格忽略
    if (!value.empty() && value[0] == ' ') value = value.substr(1);

    if (field == "event") {
        current.event_type = value;
    } else if (field == "data") {
        // 多行 data 用 \n 拼接（SSE 规范）
        if (!current.data.empty()) current.data += "\n";
        current.data += value;
    } else if (field == "id") {
        current.id = value;
    }
    // retry 字段：SSE 规范定义了但本实现暂不处理
}

} // namespace network::http
