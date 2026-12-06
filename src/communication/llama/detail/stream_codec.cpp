/**
 * @file stream_codec.cpp
 * @brief 流式 HTTP 响应体的增量解码与 SSE 事件解析
 * @details 解码器与解析器都不触碰套接字：合成字节流即可单测。分块解码器
 *          按读取块增量喂入，避免 http_client 的 4096 字节静默截断。
 */

#include "communication/llama/detail/stream_codec.hpp"

#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace comm {
namespace llama {
namespace detail {
namespace {

bool parse_hex_size(std::string_view line, std::size_t& value) {
    std::size_t pos = 0;
    while (pos < line.size() && line[pos] != ';') ++pos;
    std::size_t end = pos;
    while (end > 0 && (line[end - 1] == ' ' || line[end - 1] == '\t')) --end;
    if (end == 0) return false;
    std::size_t out = 0;
    for (std::size_t i = 0; i < end; ++i) {
        const char c = line[i];
        int digit = -1;
        if (c >= '0' && c <= '9') digit = c - '0';
        else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
        if (digit < 0) return false;
        out = (out << 4) | static_cast<std::size_t>(digit);
        if (out > (1ull << 62)) return false;
    }
    value = out;
    return true;
}

bool is_space(char c) {
    return c == ' ' || c == '\t';
}

void emit_event(std::vector<std::string>& data_lines, SseParser::EventHandler on_event,
                void* context) {
    SseEvent event;
    for (std::size_t i = 0; i < data_lines.size(); ++i) {
        if (i != 0) event.data += '\n';
        event.data += data_lines[i];
    }
    data_lines.clear();
    on_event(event, context);
}

}  // namespace

bool ChunkedDecoder::feed(std::string_view bytes, std::string& out, bool& waiting,
                          bool& finished) {
    waiting = false;
    finished = false;
    buffer_.append(bytes.data(), bytes.size());

    for (;;) {
        if (phase_ == Phase::size) {
            const std::size_t line_end = buffer_.find("\r\n");
            if (line_end == std::string::npos) {
                waiting = true;
                return true;
            }
            if (!parse_hex_size(std::string_view(buffer_).substr(0, line_end), remaining_)) {
                return false;
            }
            buffer_.erase(0, line_end + 2);
            if (remaining_ == 0) {
                phase_ = Phase::trailer;
            } else {
                phase_ = Phase::data;
            }
            continue;
        }

        if (phase_ == Phase::data) {
            if (buffer_.size() < remaining_) {
                out.append(buffer_);
                remaining_ -= buffer_.size();
                buffer_.clear();
                waiting = true;
                return true;
            }
            out.append(buffer_, 0, remaining_);
            buffer_.erase(0, remaining_);
            remaining_ = 0;
            phase_ = Phase::data_crlf;
            continue;
        }

        if (phase_ == Phase::data_crlf) {
            if (buffer_.size() < 2) {
                waiting = true;
                return true;
            }
            if (buffer_.compare(0, 2, "\r\n") != 0) return false;
            buffer_.erase(0, 2);
            phase_ = Phase::size;
            continue;
        }

        if (buffer_.size() < 2) {
            waiting = true;
            return true;
        }
        if (buffer_.compare(0, 2, "\r\n") == 0) {
            finished = true;
            return true;
        }
        const std::size_t line_end = buffer_.find("\r\n");
        if (line_end == std::string::npos) {
            waiting = true;
            return true;
        }
        buffer_.erase(0, line_end + 2);
    }
}

void SseParser::feed(std::string_view bytes, EventHandler on_event, void* context) {
    buffer_.append(bytes.data(), bytes.size());
    for (;;) {
        const std::size_t line_end = buffer_.find('\n');
        if (line_end == std::string::npos) break;
        // 必须先拷贝再 erase：string_view 指向 buffer_，erase 会令其失效。
        const std::string line(buffer_.data(), line_end);
        buffer_.erase(0, line_end + 1);
        dispatch_line(line, on_event, context);
    }
}

void SseParser::flush(EventHandler on_event, void* context) {
    if (!buffer_.empty()) {
        const std::string tail = buffer_;
        buffer_.clear();
        dispatch_line(tail, on_event, context);
    }
    if (!data_lines_.empty()) emit_event(data_lines_, on_event, context);
}

void SseParser::dispatch_line(const std::string& line, EventHandler on_event, void* context) {
    std::size_t length = line.size();
    if (length > 0 && line[length - 1] == '\r') --length;
    if (length == 0) {
        if (!data_lines_.empty()) emit_event(data_lines_, on_event, context);
        return;
    }
    std::size_t colon = 0;
    while (colon < length && line[colon] != ':') ++colon;
    if (colon == 0) return;
    std::size_t value_begin = (colon < length) ? colon + 1 : length;
    while (value_begin < length && is_space(line[value_begin])) ++value_begin;
    if (line.compare(0, colon, "data") == 0) {
        data_lines_.emplace_back(line, value_begin, length - value_begin);
    }
}

}  // namespace detail
}  // namespace llama
}  // namespace comm
