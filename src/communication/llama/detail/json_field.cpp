/**
 * @file json_field.cpp
 * @brief 最小 JSON 字段工具实现
 * @details 顶层字段定位策略：进入根对象后逐键扫描，非目标键的值整段跳过
 *          （skip_value 按嵌套深度与字符串状态推进），因此嵌套对象里的
 *          同名键不会被误命中。字符串反转义支持全部标准转义与 \uXXXX
 *          （含代理对合并），UTF-8 原文透传。
 */

#include "communication/llama/detail/json_field.hpp"

#include <cctype>
#include <cstddef>
#include <cstdio>
#include <string>

namespace comm::llama::detail {
namespace {

using llama_result_str = llama_result<std::string>;
using llama_result_int = llama_result<long long>;

void skip_ws(const std::string& text, std::size_t& pos) {
    while (pos < text.size() &&
           (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\r' || text[pos] == '\n')) {
        ++pos;
    }
}

int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/// 读 4 位十六进制（pos 指向首字符），失败返回 false
bool read_hex4(const std::string& text, std::size_t& pos, unsigned& code) {
    if (pos + 4 > text.size()) return false;
    code = 0;
    for (int i = 0; i < 4; ++i) {
        const int digit = hex_digit(text[pos + static_cast<std::size_t>(i)]);
        if (digit < 0) return false;
        code = (code << 4) | static_cast<unsigned>(digit);
    }
    pos += 4;
    return true;
}

/// 把码点编码为 UTF-8 追加到 out（孤立代理位按 U+FFFD 处理）
void append_utf8(std::string& out, unsigned code) {
    if (code >= 0xD800 && code <= 0xDFFF) {
        code = 0xFFFD;
    }
    if (code <= 0x7F) {
        out += static_cast<char>(code);
    } else if (code <= 0x7FF) {
        out += static_cast<char>(0xC0 | (code >> 6));
        out += static_cast<char>(0x80 | (code & 0x3F));
    } else if (code <= 0xFFFF) {
        out += static_cast<char>(0xE0 | (code >> 12));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (code >> 18));
        out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    }
}

/**
 * @brief 解析字符串字面量（pos 指向开引号）
 * @return 成功时 out 为反转义结果，pos 越过闭引号
 */
llama_result_str parse_string(const std::string& text, std::size_t& pos, std::string& out) {
    if (pos >= text.size() || text[pos] != '"') {
        return llama_result_str::failure(LlamaError::parse_error, "期望字符串起始引号");
    }
    ++pos;
    out.clear();
    while (pos < text.size()) {
        const char c = text[pos];
        if (c == '"') {
            ++pos;
            // 复制而非移动：out 是调用方的变量（字段名/值都靠它带回），移走会清空它
            return llama_result_str::success(out);
        }
        if (static_cast<unsigned char>(c) < 0x20) {
            return llama_result_str::failure(LlamaError::parse_error, "字符串含未转义控制字符");
        }
        if (c == '\\') {
            ++pos;
            if (pos >= text.size()) {
                return llama_result_str::failure(LlamaError::parse_error, "转义序列被截断");
            }
            const char esc = text[pos++];
            switch (esc) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    unsigned code = 0;
                    if (!read_hex4(text, pos, code)) {
                        return llama_result_str::failure(LlamaError::parse_error, "unicode 转义非法");
                    }
                    if (code >= 0xD800 && code <= 0xDBFF) {
                        // 高位代理：期待紧随的低位代理 \uXXXX
                        if (pos + 1 < text.size() && text[pos] == '\\' && pos + 2 < text.size() &&
                            text[pos + 1] == 'u') {
                            std::size_t low_pos = pos + 2;
                            unsigned low = 0;
                            if (read_hex4(text, low_pos, low) && low >= 0xDC00 && low <= 0xDFFF) {
                                code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                                pos = low_pos;
                            } else {
                                code = 0xFFFD;
                            }
                        } else {
                            code = 0xFFFD;
                        }
                    }
                    append_utf8(out, code);
                    break;
                }
                default:
                    return llama_result_str::failure(LlamaError::parse_error, "未知转义字符");
            }
            continue;
        }
        out += c;
        ++pos;
    }
    return llama_result_str::failure(LlamaError::parse_error, "字符串缺少闭引号");
}

/// 跳过任意一个值（字符串/数字/字面量/对象/数组），pos 指向值首字符
bool skip_value(const std::string& text, std::size_t& pos) {
    if (pos >= text.size()) return false;
    const char c = text[pos];
    if (c == '"') {
        std::string scratch;
        return parse_string(text, pos, scratch).ok();
    }
    if (c == '{' || c == '[') {
        const char open = c;
        const char close = (c == '{') ? '}' : ']';
        int depth = 0;
        while (pos < text.size()) {
            const char cur = text[pos];
            if (cur == '"') {
                std::string scratch;
                if (!parse_string(text, pos, scratch).ok()) return false;
                continue;
            }
            if (cur == open) {
                ++depth;
            } else if (cur == close) {
                --depth;
                ++pos;
                if (depth == 0) return true;
                continue;
            }
            ++pos;
        }
        return false;
    }
    // 数字 / true / false / null：推进到分隔符
    while (pos < text.size()) {
        const char cur = text[pos];
        if (cur == ',' || cur == '}' || cur == ']' || cur == ' ' || cur == '\t' || cur == '\r' ||
            cur == '\n') {
            return true;
        }
        ++pos;
    }
    return true;
}

} // namespace

llama_result<std::string> json_string_field(const std::string& json, std::string_view key) {
    std::size_t pos = 0;
    skip_ws(json, pos);
    if (pos >= json.size() || json[pos] != '{') {
        return llama_result_str::failure(LlamaError::parse_error, "根节点不是对象");
    }
    ++pos;
    for (;;) {
        skip_ws(json, pos);
        if (pos >= json.size()) {
            return llama_result_str::failure(LlamaError::parse_error, "对象未闭合");
        }
        if (json[pos] == '}') {
            return llama_result_str::failure(LlamaError::not_found, "字段不存在");
        }
        if (json[pos] == ',') {
            ++pos;
            continue;
        }
        if (json[pos] != '"') {
            return llama_result_str::failure(LlamaError::parse_error, "期望字段名");
        }
        std::string field_name;
        if (!parse_string(json, pos, field_name).ok()) {
            return llama_result_str::failure(LlamaError::parse_error, "字段名解析失败");
        }
        skip_ws(json, pos);
        if (pos >= json.size() || json[pos] != ':') {
            return llama_result_str::failure(LlamaError::parse_error, "字段名后缺少冒号");
        }
        ++pos;
        skip_ws(json, pos);
        const bool hit = (field_name == key);
        if (hit) {
            if (pos >= json.size() || json[pos] != '"') {
                return llama_result_str::failure(LlamaError::parse_error, "字段不是字符串");
            }
            std::string value;
            auto parsed = parse_string(json, pos, value);
            if (!parsed.ok()) return parsed;
            return llama_result_str::success(std::move(value));
        }
        if (pos >= json.size() || !skip_value(json, pos)) {
            return llama_result_str::failure(LlamaError::parse_error, "字段值解析失败");
        }
    }
}

llama_result<long long> json_int_field(const std::string& json, std::string_view key) {
    std::size_t pos = 0;
    skip_ws(json, pos);
    if (pos >= json.size() || json[pos] != '{') {
        return llama_result_int::failure(LlamaError::parse_error, "根节点不是对象");
    }
    ++pos;
    for (;;) {
        skip_ws(json, pos);
        if (pos >= json.size()) {
            return llama_result_int::failure(LlamaError::parse_error, "对象未闭合");
        }
        if (json[pos] == '}') {
            return llama_result_int::failure(LlamaError::not_found, "字段不存在");
        }
        if (json[pos] == ',') {
            ++pos;
            continue;
        }
        if (json[pos] != '"') {
            return llama_result_int::failure(LlamaError::parse_error, "期望字段名");
        }
        std::string field_name;
        if (!parse_string(json, pos, field_name).ok()) {
            return llama_result_int::failure(LlamaError::parse_error, "字段名解析失败");
        }
        skip_ws(json, pos);
        if (pos >= json.size() || json[pos] != ':') {
            return llama_result_int::failure(LlamaError::parse_error, "字段名后缺少冒号");
        }
        ++pos;
        skip_ws(json, pos);
        if (field_name == key) {
            std::size_t number_start = pos;
            if (pos < json.size() && json[pos] == '-') ++pos;
            const std::size_t digits_start = pos;
            while (pos < json.size() && json[pos] >= '0' && json[pos] <= '9') ++pos;
            if (pos == digits_start) {
                return llama_result_int::failure(LlamaError::parse_error, "字段不是整数");
            }
            // 整数后必须是分隔符（拒绝 3.5 / 3e2 这类非整数字面量）
            if (pos < json.size()) {
                const char c = json[pos];
                if (c != ',' && c != '}' && c != ']' && c != ' ' && c != '\t' && c != '\r' &&
                    c != '\n') {
                    return llama_result_int::failure(LlamaError::parse_error, "字段不是整数");
                }
            }
            try {
                const long long value =
                    std::stoll(json.substr(number_start, pos - number_start));
                return llama_result_int::success(value);
            } catch (...) {
                return llama_result_int::failure(LlamaError::parse_error, "整数溢出");
            }
        }
        if (pos >= json.size() || !skip_value(json, pos)) {
            return llama_result_int::failure(LlamaError::parse_error, "字段值解析失败");
        }
    }
}

std::string json_quote(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 2);
    out += '"';
    for (const unsigned char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buffer[8];
                    std::snprintf(buffer, sizeof(buffer), "\\u%04x", c);
                    out += buffer;
                } else {
                    out += static_cast<char>(c);  // UTF-8 原文透传
                }
                break;
        }
    }
    out += '"';
    return out;
}

std::string json_string_array(const std::vector<std::string>& items) {
    std::string out = "[";
    bool first = true;
    for (const auto& item : items) {
        if (!first) out += ',';
        first = false;
        out += json_quote(item);
    }
    out += ']';
    return out;
}

} // namespace comm::llama::detail
