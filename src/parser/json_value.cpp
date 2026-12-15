/// @file json_value.cpp
/// @brief JSON 值类型实现：类型查询、访问器、解析与序列化

#include "parser/json/json_value.h"
#include <stdexcept>
#include <sstream>
#include <cmath>
#include <limits>

namespace parser::json {

// ═══════════════════════════════════════════════════
// 类型查询
// ═══════════════════════════════════════════════════

value_type json_value::type() const {
    return std::visit([](const auto& v) -> value_type {
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T, std::nullptr_t>) return value_type::null;
        else if constexpr (std::is_same_v<T, bool>) return value_type::boolean;
        else if constexpr (std::is_same_v<T, double>) return value_type::number;
        else if constexpr (std::is_same_v<T, std::string>) return value_type::string;
        else if constexpr (std::is_same_v<T, array_type>) return value_type::array;
        else if constexpr (std::is_same_v<T, object_type>) return value_type::object;
        return value_type::null;
    }, data_);
}

// ═══════════════════════════════════════════════════
// 值获取（类型不匹配抛出异常）
// ═══════════════════════════════════════════════════

bool json_value::as_bool() const {
    if (auto* p = std::get_if<bool>(&data_)) return *p;
    throw std::runtime_error("json_value 不是布尔类型");
}

double json_value::as_number() const {
    if (auto* p = std::get_if<double>(&data_)) return *p;
    throw std::runtime_error("json_value 不是数字类型");
}

int json_value::as_int() const {
    return static_cast<int>(as_number());
}

const std::string& json_value::as_string() const {
    if (auto* p = std::get_if<std::string>(&data_)) return *p;
    throw std::runtime_error("json_value 不是字符串类型");
}

const json_value::array_type& json_value::as_array() const {
    if (auto* p = std::get_if<array_type>(&data_)) return *p;
    throw std::runtime_error("json_value 不是数组类型");
}

const json_value::object_type& json_value::as_object() const {
    if (auto* p = std::get_if<object_type>(&data_)) return *p;
    throw std::runtime_error("json_value 不是对象类型");
}

// ═══════════════════════════════════════════════════
// 运算符重载
// ═══════════════════════════════════════════════════

const json_value& json_value::operator[](const std::string& key) const {
    static const json_value null_value;
    const auto& obj = as_object();
    auto it = obj.find(key);
    return (it != obj.end()) ? it->second : null_value;
}

json_value& json_value::operator[](const std::string& key) {
    if (type() != value_type::object) {
        data_ = object_type{};
    }
    return std::get<object_type>(data_)[key];
}

const json_value& json_value::operator[](std::size_t index) const {
    const auto& arr = as_array();
    if (index < arr.size()) return arr[index];
    throw std::out_of_range("json_value 数组越界");
}

json_value& json_value::operator[](std::size_t index) {
    if (type() != value_type::array) {
        data_ = array_type{};
    }
    auto& arr = std::get<array_type>(data_);
    if (index >= arr.size()) {
        arr.resize(index + 1);
    }
    return arr[index];
}

std::size_t json_value::size() const {
    switch (type()) {
        case value_type::array:  return as_array().size();
        case value_type::object: return as_object().size();
        case value_type::null:   return 0;
        default:                 return 1;
    }
}

// ═══════════════════════════════════════════════════
// 相等比较
// ═══════════════════════════════════════════════════

bool json_value::operator==(const json_value& other) const {
    if (type() != other.type()) return false;
    switch (type()) {
        case value_type::null:    return true;
        case value_type::boolean: return as_bool() == other.as_bool();
        case value_type::number:  return as_number() == other.as_number();
        case value_type::string:  return as_string() == other.as_string();
        case value_type::array:   return as_array() == other.as_array();
        case value_type::object:  return as_object() == other.as_object();
        default: return false;
    }
}

// ═══════════════════════════════════════════════════
// 解析器：内部辅助方法
// ═══════════════════════════════════════════════════

void json_value::parser_state::skip_whitespace() {
    while (pos < input.size()) {
        char c = input[pos];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            ++pos;
        } else {
            break;
        }
    }
}

char json_value::parser_state::peek() const {
    if (pos >= input.size()) return '\0';
    return input[pos];
}

char json_value::parser_state::advance() {
    if (pos >= input.size()) return '\0';
    return input[pos++];
}

bool json_value::parser_state::match(char c) {
    skip_whitespace();
    if (peek() == c) {
        ++pos;
        return true;
    }
    return false;
}

bool json_value::parser_state::match_string(std::string_view s) {
    skip_whitespace();
    if (pos + s.size() > input.size()) return false;
    if (input.substr(pos, s.size()) == s) {
        pos += s.size();
        return true;
    }
    return false;
}

// ═══════════════════════════════════════════════════
// 解析器：解析各类型值
// ═══════════════════════════════════════════════════

json_value json_value::parser_state::parse_value() {
    skip_whitespace();
    if (pos >= input.size()) return json_value();

    char c = peek();
    if (c == 'n') return parse_null();
    if (c == 't' || c == 'f') return parse_bool();
    if (c == '"') return parse_string_value();
    if (c == '[') return parse_array();
    if (c == '{') return parse_object();
    if (c == '-' || (c >= '0' && c <= '9')) return parse_number();

    return json_value();
}

json_value json_value::parser_state::parse_null() {
    if (match_string("null")) return json_value();
    throw std::runtime_error("JSON 解析错误：期望 null");
}

json_value json_value::parser_state::parse_bool() {
    if (match_string("true"))  return json_value(true);
    if (match_string("false")) return json_value(false);
    throw std::runtime_error("JSON 解析错误：期望布尔值");
}

json_value json_value::parser_state::parse_number() {
    skip_whitespace();
    std::size_t start = pos;

    if (peek() == '-') ++pos;
    if (pos >= input.size() || input[pos] < '0' || input[pos] > '9') {
        throw std::runtime_error("JSON 解析错误：无效的数字");
    }
    if (input[pos] == '0') {
        ++pos;
    } else {
        while (pos < input.size() && input[pos] >= '0' && input[pos] <= '9') ++pos;
    }

    if (pos < input.size() && input[pos] == '.') {
        ++pos;
        if (pos >= input.size() || input[pos] < '0' || input[pos] > '9') {
            throw std::runtime_error("JSON 解析错误：小数点后需要数字");
        }
        while (pos < input.size() && input[pos] >= '0' && input[pos] <= '9') ++pos;
    }

    if (pos < input.size() && (input[pos] == 'e' || input[pos] == 'E')) {
        ++pos;
        if (pos < input.size() && (input[pos] == '+' || input[pos] == '-')) ++pos;
        if (pos >= input.size() || input[pos] < '0' || input[pos] > '9') {
            throw std::runtime_error("JSON 解析错误：指数部分需要数字");
        }
        while (pos < input.size() && input[pos] >= '0' && input[pos] <= '9') ++pos;
    }

    std::string num_str(input.substr(start, pos - start));
    double val = std::stod(num_str);
    return json_value(val);
}

json_value json_value::parser_state::parse_string_value() {
    return json_value(parse_string_raw());
}

std::string json_value::parser_state::parse_string_raw() {
    if (!match('"')) {
        throw std::runtime_error("JSON 解析错误：期望双引号");
    }

    std::string result;
    while (pos < input.size()) {
        char c = advance();
        if (c == '"') return result;
        if (c == '\\') {
            if (pos >= input.size()) throw std::runtime_error("JSON 解析错误：意外的字符串结束");
            char esc = advance();
            switch (esc) {
                case '"':  result += '"'; break;
                case '\\': result += '\\'; break;
                case '/':  result += '/'; break;
                case 'b':  result += '\b'; break;
                case 'f':  result += '\f'; break;
                case 'n':  result += '\n'; break;
                case 'r':  result += '\r'; break;
                case 't':  result += '\t'; break;
                case 'u': {
                    if (pos + 4 > input.size()) throw std::runtime_error("JSON 解析错误：Unicode 转义不完整");
                    std::string hex(input.substr(pos, 4));
                    pos += 4;
                    unsigned int cp = static_cast<unsigned int>(std::stoul(hex, nullptr, 16));
                    if (cp < 0x80) {
                        result += static_cast<char>(cp);
                    } else if (cp < 0x800) {
                        result += static_cast<char>(0xC0 | (cp >> 6));
                        result += static_cast<char>(0x80 | (cp & 0x3F));
                    } else {
                        result += static_cast<char>(0xE0 | (cp >> 12));
                        result += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                        result += static_cast<char>(0x80 | (cp & 0x3F));
                    }
                    break;
                }
                default:
                    result += '\\';
                    result += esc;
                    break;
            }
        } else {
            result += c;
        }
    }
    throw std::runtime_error("JSON 解析错误：字符串未闭合");
}

json_value json_value::parser_state::parse_array() {
    if (!match('[')) throw std::runtime_error("JSON 解析错误：期望 '['");

    array_type arr;
    skip_whitespace();
    if (peek() == ']') { ++pos; return json_value(std::move(arr)); }

    while (true) {
        arr.push_back(parse_value());
        skip_whitespace();
        if (peek() == ',') { ++pos; continue; }
        if (peek() == ']') { ++pos; break; }
        throw std::runtime_error("JSON 解析错误：数组中期望 ',' 或 ']'");
    }
    return json_value(std::move(arr));
}

json_value json_value::parser_state::parse_object() {
    if (!match('{')) throw std::runtime_error("JSON 解析错误：期望 '{'");

    object_type obj;
    skip_whitespace();
    if (peek() == '}') { ++pos; return json_value(std::move(obj)); }

    while (true) {
        std::string key = parse_string_raw();
        if (!match(':')) throw std::runtime_error("JSON 解析错误：对象中期望 ':'");
        obj[key] = parse_value();
        skip_whitespace();
        if (peek() == ',') { ++pos; continue; }
        if (peek() == '}') { ++pos; break; }
        throw std::runtime_error("JSON 解析错误：对象中期望 ',' 或 '}'");
    }
    return json_value(std::move(obj));
}

// ═══════════════════════════════════════════════════
// 公有解析接口
// ═══════════════════════════════════════════════════

json_value json_value::parse(std::string_view json) {
    parser_state state{json, 0};
    auto result = state.parse_value();
    state.skip_whitespace();
    if (state.pos < state.input.size()) {
        throw std::runtime_error("JSON 解析错误：输入中存在多余的字符");
    }
    return result;
}

// ═══════════════════════════════════════════════════
// 序列化
// ═══════════════════════════════════════════════════

static std::string escape_json_string(const std::string& s) {
    std::string result;
    result.reserve(s.size() + 2);
    result += '"';
    for (char c : s) {
        switch (c) {
            case '"':  result += "\\\""; break;
            case '\\': result += "\\\\"; break;
            case '\b': result += "\\b"; break;
            case '\f': result += "\\f"; break;
            case '\n': result += "\\n"; break;
            case '\r': result += "\\r"; break;
            case '\t': result += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                    result += buf;
                } else {
                    result += c;
                }
                break;
        }
    }
    result += '"';
    return result;
}

std::string json_value::serialize() const {
    switch (type()) {
        case value_type::null:    return "null";
        case value_type::boolean: return as_bool() ? "true" : "false";
        case value_type::number: {
            double v = as_number();
            if (std::isnan(v) || std::isinf(v)) return "null";
            if (v == std::floor(v) && std::abs(v) < 1e15) {
                return std::to_string(static_cast<long long>(v));
            }
            std::ostringstream oss;
            // 浮点序列化精度提升到 15 位有效数字：默认 6 位会损失精度、
            // 破坏往返（如标注坐标 534.912011 被写成 534.912）。
            // 默认 float 格式（%g 语义）下 3.14 / 42 等输出不变。
            oss.precision(15);
            oss << v;
            return oss.str();
        }
        case value_type::string:
            return escape_json_string(as_string());
        case value_type::array: {
            const auto& arr = as_array();
            std::string result = "[";
            for (std::size_t i = 0; i < arr.size(); ++i) {
                if (i > 0) result += ",";
                result += arr[i].serialize();
            }
            result += "]";
            return result;
        }
        case value_type::object: {
            const auto& obj = as_object();
            std::string result = "{";
            bool first = true;
            for (const auto& [key, val] : obj) {
                if (!first) result += ",";
                first = false;
                result += escape_json_string(key) + ":" + val.serialize();
            }
            result += "}";
            return result;
        }
    }
    return "null";
}

} // namespace parser::json
