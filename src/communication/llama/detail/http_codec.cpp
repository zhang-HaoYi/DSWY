/**
 * @file http_codec.cpp
 * @brief HTTP 报文编解码实现
 * @details 序列化与解析都不触碰套接字：合成字节流即可单测。解析对
 *          Content-Length 与 chunked 双支持，长度不符按 parse_error 拒绝。
 */

#include "communication/llama/detail/http_codec.hpp"

#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>

namespace comm::llama::detail {
namespace {

/// 头部上限：超过视为字节流非法（防御性，正常响应头部远小于此）
constexpr std::size_t kMaxHeadBytes = 64 * 1024;

std::string to_lower_copy(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string_view trim_view(std::string_view text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && (text[begin] == ' ' || text[begin] == '\t')) ++begin;
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\r' ||
                           text[end - 1] == '\n')) {
        --end;
    }
    return text.substr(begin, end - begin);
}

/// 解析十进制（全数字才成立）；失败输出 ok=false
bool parse_dec(std::string_view text, std::size_t& value) {
    if (text.empty()) return false;
    std::size_t out = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') return false;
        out = out * 10 + static_cast<std::size_t>(c - '0');
        if (out > (1ull << 62)) return false;
    }
    value = out;
    return true;
}

/// 解析十六进制分块长度（允许分块扩展 ";ext"）；失败输出 ok=false
bool parse_hex_size(std::string_view line, std::size_t& value) {
    std::size_t pos = 0;
    while (pos < line.size() && line[pos] != ';') ++pos;
    const std::string_view digits = trim_view(line.substr(0, pos));
    if (digits.empty()) return false;
    std::size_t out = 0;
    for (const char c : digits) {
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

/// 响应头结构：状态码 + 关键头部
struct HeadInfo {
    int status_code = 0;
    bool has_content_length = false;
    std::size_t content_length = 0;
    bool chunked = false;
};

/// 解析状态行与头部；失败返回 parse_error
llama_result<HeadInfo> parse_head(const std::string& head) {
    const std::size_t line_end = head.find("\r\n");
    const std::string_view status_line(head.data(), line_end == std::string::npos ? head.size()
                                                                                : line_end);
    // 状态行：HTTP/x.y <code> <reason>
    const std::size_t first_space = status_line.find(' ');
    if (first_space == std::string_view::npos ||
        status_line.substr(0, first_space).compare(0, 5, "HTTP/") != 0) {
        return llama_result<HeadInfo>::failure(LlamaError::parse_error, "状态行非法");
    }
    std::size_t code_begin = first_space + 1;
    while (code_begin < status_line.size() && status_line[code_begin] == ' ') ++code_begin;
    std::size_t code_end = code_begin;
    while (code_end < status_line.size() && status_line[code_end] != ' ') ++code_end;
    std::size_t code_value = 0;
    if (!parse_dec(status_line.substr(code_begin, code_end - code_begin), code_value) ||
        code_value < 100 || code_value > 999) {
        return llama_result<HeadInfo>::failure(LlamaError::parse_error, "状态码非法");
    }

    HeadInfo info;
    info.status_code = static_cast<int>(code_value);

    // 头部行
    std::size_t pos = (line_end == std::string::npos) ? head.size() : line_end + 2;
    while (pos < head.size()) {
        const std::size_t end = head.find("\r\n", pos);
        const std::string_view line(head.data() + pos,
                                    (end == std::string::npos ? head.size() : end) - pos);
        if (line.empty()) break;
        const std::size_t colon = line.find(':');
        if (colon == std::string_view::npos) {
            return llama_result<HeadInfo>::failure(LlamaError::parse_error, "头部行缺少冒号");
        }
        const std::string name = to_lower_copy(trim_view(line.substr(0, colon)));
        const std::string_view value = trim_view(line.substr(colon + 1));
        if (name == "content-length") {
            std::size_t length = 0;
            if (!parse_dec(value, length)) {
                return llama_result<HeadInfo>::failure(LlamaError::parse_error,
                                                       "Content-Length 非法");
            }
            info.has_content_length = true;
            info.content_length = length;
        } else if (name == "transfer-encoding") {
            if (to_lower_copy(value).find("chunked") != std::string::npos) {
                info.chunked = true;
            }
        }
        if (end == std::string::npos) break;
        pos = end + 2;
    }
    return llama_result<HeadInfo>::success(std::move(info));
}

/// 扫描分块流：返回 0=结构非法，1=已到终止块，2=数据未收齐
int scan_chunks(const std::string& body) {
    std::size_t pos = 0;
    for (;;) {
        const std::size_t line_end = body.find("\r\n", pos);
        if (line_end == std::string::npos) return 2;
        std::size_t size = 0;
        if (!parse_hex_size(std::string_view(body).substr(pos, line_end - pos), size)) return 0;
        pos = line_end + 2;
        if (size == 0) {
            // 终止块：其后允许 trailer 行，空行收尾
            if (pos >= body.size()) return 2;
            if (body.compare(pos, 2, "\r\n") == 0) return 1;
            const std::size_t trailer_end = body.find("\r\n\r\n", pos);
            if (trailer_end == std::string::npos) {
                // 仍在收 trailer，或流非法（提前判定由收齐逻辑兜底）
                return body.size() > pos + kMaxHeadBytes ? 0 : 2;
            }
            return 1;
        }
        if (body.size() < pos + size + 2) return 2;
        if (body.compare(pos + size, 2, "\r\n") != 0) return 0;
        pos += size + 2;
    }
}

} // namespace

std::string build_request_bytes(const HttpRequest& request) {
    std::string out;
    out.reserve(request.body.size() + 256);
    out += request.method;
    out += ' ';
    out += request.path;
    out += " HTTP/1.1\r\n";
    out += "Host: ";
    out += request.host;
    out += ':';
    out += std::to_string(request.port);
    out += "\r\n";
    out += "Connection: close\r\n";
    if (!request.content_type.empty() && !request.body.empty()) {
        out += "Content-Type: ";
        out += request.content_type;
        out += "\r\n";
    }
    out += "Content-Length: ";
    out += std::to_string(request.body.size());
    out += "\r\n";
    for (const auto& header : request.headers) {
        out += header.first;
        out += ": ";
        out += header.second;
        out += "\r\n";
    }
    out += "\r\n";
    out += request.body;
    return out;
}

llama_result<std::string> dechunk(const std::string& body) {
    const int state = scan_chunks(body);
    if (state == 0) {
        return llama_result<std::string>::failure(LlamaError::parse_error, "分块结构非法");
    }
    if (state == 2) {
        return llama_result<std::string>::failure(LlamaError::parse_error, "分块数据不完整");
    }
    std::string out;
    std::size_t pos = 0;
    for (;;) {
        const std::size_t line_end = body.find("\r\n", pos);
        if (line_end == std::string::npos) {
            return llama_result<std::string>::failure(LlamaError::parse_error, "分块结构非法");
        }
        std::size_t size = 0;
        if (!parse_hex_size(std::string_view(body).substr(pos, line_end - pos), size)) {
            return llama_result<std::string>::failure(LlamaError::parse_error, "分块长度非法");
        }
        pos = line_end + 2;
        if (size == 0) {
            return llama_result<std::string>::success(std::move(out));
        }
        if (body.size() < pos + size + 2) {
            return llama_result<std::string>::failure(LlamaError::parse_error, "分块数据不完整");
        }
        out.append(body, pos, size);
        pos += size + 2;
    }
}

bool response_bytes_complete(const std::string& raw, bool& complete) {
    complete = false;
    const std::size_t head_end = raw.find("\r\n\r\n");
    if (head_end == std::string::npos) {
        return raw.size() <= kMaxHeadBytes;  // 头部未收齐：继续读；超限视为非法
    }
    auto head = parse_head(raw.substr(0, head_end));
    if (!head.ok()) return false;
    const std::string body = raw.substr(head_end + 4);
    const HeadInfo& info = head.value();
    if (info.has_content_length) {
        complete = body.size() >= info.content_length;
        return true;
    }
    if (info.chunked) {
        const int state = scan_chunks(body);
        if (state == 0) return false;
        complete = (state == 1);
        return true;
    }
    // 无长度指示：读到对端关闭，由调用方在 EOF 时置 complete
    return true;
}

llama_result<HttpResponse> parse_response(const std::string& raw) {
    const std::size_t head_end = raw.find("\r\n\r\n");
    if (head_end == std::string::npos) {
        return llama_result<HttpResponse>::failure(LlamaError::parse_error, "响应头不完整");
    }
    auto head = parse_head(raw.substr(0, head_end));
    if (!head.ok()) {
        return llama_result<HttpResponse>::failure(head.error(), head.message());
    }
    std::string body = raw.substr(head_end + 4);
    const HeadInfo& info = head.value();
    if (info.has_content_length) {
        if (body.size() < info.content_length) {
            return llama_result<HttpResponse>::failure(
                LlamaError::parse_error,
                "响应体长度不足：声明 " + std::to_string(info.content_length) + " 实际 " +
                    std::to_string(body.size()));
        }
        body.resize(info.content_length);  // 多余字节截断（本模块不流水线）
    } else if (info.chunked) {
        auto decoded = dechunk(body);
        if (!decoded.ok()) {
            return llama_result<HttpResponse>::failure(decoded.error(), decoded.message());
        }
        body = std::move(decoded).value();
    }

    HttpResponse response;
    response.status_code = info.status_code;
    response.body = std::move(body);
    return llama_result<HttpResponse>::success(std::move(response));
}

} // namespace comm::llama::detail
