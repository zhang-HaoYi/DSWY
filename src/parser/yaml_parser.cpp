/// @file yaml_parser.cpp
/// @brief 通用 YAML 值类型与解析器实现

#include "parser/yaml/yaml_value.h"
#include "parser/yaml/yaml_parser.h"

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace parser::yaml {

// ═══════════════════════════════════════════════════
// yaml_value 值类型：类型查询
// ═══════════════════════════════════════════════════

value_type yaml_value::type() const {
    return std::visit([](const auto& v) -> value_type {
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T, std::nullptr_t>) return value_type::null;
        else if constexpr (std::is_same_v<T, bool>) return value_type::boolean;
        else if constexpr (std::is_same_v<T, double>) return value_type::number;
        else if constexpr (std::is_same_v<T, std::string>) return value_type::string;
        else if constexpr (std::is_same_v<T, sequence_type>) return value_type::sequence;
        else if constexpr (std::is_same_v<T, mapping_type>) return value_type::mapping;
        return value_type::null;
    }, data_);
}

// ═══════════════════════════════════════════════════
// yaml_value 值类型：访问器
// ═══════════════════════════════════════════════════

bool yaml_value::as_boolean() const {
    if (auto* p = std::get_if<bool>(&data_)) return *p;
    throw std::runtime_error("yaml_value 不是布尔类型");
}

double yaml_value::as_number() const {
    if (auto* p = std::get_if<double>(&data_)) return *p;
    throw std::runtime_error("yaml_value 不是数字类型");
}

int yaml_value::as_int() const {
    return static_cast<int>(as_number());
}

const std::string& yaml_value::as_string() const {
    if (auto* p = std::get_if<std::string>(&data_)) return *p;
    throw std::runtime_error("yaml_value 不是字符串类型");
}

const yaml_value::sequence_type& yaml_value::as_sequence() const {
    if (auto* p = std::get_if<sequence_type>(&data_)) return *p;
    throw std::runtime_error("yaml_value 不是序列类型");
}

yaml_value::sequence_type& yaml_value::as_sequence() {
    if (auto* p = std::get_if<sequence_type>(&data_)) return *p;
    throw std::runtime_error("yaml_value 不是序列类型");
}

const yaml_value::mapping_type& yaml_value::as_mapping() const {
    if (auto* p = std::get_if<mapping_type>(&data_)) return *p;
    throw std::runtime_error("yaml_value 不是映射类型");
}

yaml_value::mapping_type& yaml_value::as_mapping() {
    if (auto* p = std::get_if<mapping_type>(&data_)) return *p;
    throw std::runtime_error("yaml_value 不是映射类型");
}

// ═══════════════════════════════════════════════════
// yaml_value 值类型：运算符
// ═══════════════════════════════════════════════════

const yaml_value& yaml_value::operator[](const std::string& key) const {
    static const yaml_value null_value;
    if (type() != value_type::mapping) return null_value;
    for (const auto& kv : std::get<mapping_type>(data_)) {
        if (kv.first == key) return kv.second;
    }
    return null_value;
}

yaml_value& yaml_value::operator[](const std::string& key) {
    if (type() != value_type::mapping) data_ = mapping_type{};
    auto& mp = std::get<mapping_type>(data_);
    for (auto& kv : mp) {
        if (kv.first == key) return kv.second;
    }
    mp.emplace_back(key, yaml_value());
    return mp.back().second;
}

const yaml_value& yaml_value::operator[](std::size_t index) const {
    const auto& seq = as_sequence();
    if (index < seq.size()) return seq[index];
    throw std::out_of_range("yaml_value 序列越界");
}

yaml_value& yaml_value::operator[](std::size_t index) {
    auto& seq = as_sequence();
    if (index >= seq.size()) throw std::out_of_range("yaml_value 序列越界");
    return seq[index];
}

std::size_t yaml_value::size() const {
    switch (type()) {
        case value_type::sequence: return as_sequence().size();
        case value_type::mapping:  return as_mapping().size();
        case value_type::null:     return 0;
        default:                   return 1;
    }
}

bool yaml_value::has(const std::string& key) const {
    if (type() != value_type::mapping) return false;
    for (const auto& kv : std::get<mapping_type>(data_)) {
        if (kv.first == key) return true;
    }
    return false;
}

std::vector<std::string> yaml_value::keys() const {
    std::vector<std::string> result;
    if (type() != value_type::mapping) return result;
    for (const auto& kv : std::get<mapping_type>(data_)) result.push_back(kv.first);
    return result;
}

bool yaml_value::operator==(const yaml_value& other) const {
    if (type() != other.type()) return false;
    switch (type()) {
        case value_type::null:    return true;
        case value_type::boolean: return as_boolean() == other.as_boolean();
        case value_type::number:  return as_number() == other.as_number();
        case value_type::string:  return as_string() == other.as_string();
        case value_type::sequence: return as_sequence() == other.as_sequence();
        case value_type::mapping:  return as_mapping() == other.as_mapping();
        default: return false;
    }
}

// ═══════════════════════════════════════════════════
// 解析器内部实现
// ═══════════════════════════════════════════════════

namespace {

struct line {
    std::string   content;  // 去除前导空格后的内容
    std::string   raw;      // 原始行（含前导空格）
    std::size_t   indent = 0;
    std::size_t   number = 0;
    bool          blank = false;
};

/// 字符串裁剪空白
std::string trim(const std::string& s) {
    std::size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

/// 前导空白数量
std::size_t leading_space(const std::string& s) {
    std::size_t n = 0;
    while (n < s.size() && (s[n] == ' ' || s[n] == '\t')) {
        // 制表符按 1 列计，缩进一致性交由解析判定
        ++n;
    }
    return n;
}

/// 判断一个字符是否为行内注释起点的有效分隔（'#' 前是空白或行首）
std::size_t find_comment_start(const std::string& s) {
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '#' && (i == 0 || s[i - 1] == ' ' || s[i - 1] == '\t'))
            return i;
    }
    return std::string::npos;
}

/// 在字符串中查找行内分隔符 ':'，会跳过成对引号内容
bool find_key_colon(const std::string& s, std::size_t& colon) {
    char quote = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (quote != 0) {
            if (c == quote) quote = 0;
            continue;
        }
        if (c == '"' || c == '\'') { quote = c; continue; }
        if (c == ':') { colon = i; return true; }
    }
    return false;
}

/// 标量构造：自动识别 null/bool/number/string
yaml_value make_scalar(const std::string& raw) {
    std::string v = raw;
    // 剥离行内注释（仅当目标非引号包夹）
    auto cpos = find_comment_start(v);
    if (cpos != std::string::npos) v = trim(v.substr(0, cpos));

    if (v.empty() || v == "~" || v == "null" || v == "Null" || v == "NULL")
        return yaml_value(); // null

    // 布尔
    if (v == "true" || v == "True" || v == "TRUE" || v == "yes" || v == "Yes") return yaml_value(true);
    if (v == "false" || v == "False" || v == "FALSE" || v == "no" || v == "No") return yaml_value(false);

    // 引号字符串
    if (v.size() >= 2 && (v.front() == '"' || v.front() == '\'')) {
        char q = v.front();
        if (v.back() == q) {
            std::string inner = v.substr(1, v.size() - 2);
            if (q == '"') {
                std::string unesc;
                for (std::size_t i = 0; i < inner.size(); ++i) {
                    if (inner[i] == '\\' && i + 1 < inner.size()) {
                        char e = inner[++i];
                        switch (e) {
                            case 'n': unesc += '\n'; break;
                            case 't': unesc += '\t'; break;
                            case 'r': unesc += '\r'; break;
                            case '\\': unesc += '\\'; break;
                            case '"': unesc += '"'; break;
                            default: unesc += '\\'; unesc += e; break;
                        }
                    } else {
                        unesc += inner[i];
                    }
                }
                return yaml_value(unesc);
            }
            return yaml_value(inner);
        }
    }

    // 数字
    {
        char* end = nullptr;
        double d = std::strtod(v.c_str(), &end);
        if (end && end != v.c_str() && *end == '\0') {
            return yaml_value(d);
        }
    }

    return yaml_value(v); // 其余按字符串
}

/// 流式解析器（内联 '[..]'、'{..}'、标量）
class flow_parser {
public:
    flow_parser(const std::string& s) : s_(s), pos_(0) {}

    bool parse(yaml_value& out) {
        skip_ws();
        if (pos_ >= s_.size()) { out = yaml_value(); return true; }
        char c = s_[pos_];
        if (c == '[') { return parse_seq(out); }
        if (c == '{') { return parse_map(out); }
        if (c == '"' || c == '\'') { return parse_quoted(out); }
        return parse_scalar(out);
    }

    bool ok() const { return !failed_; }

private:
    const std::string& s_;
    std::size_t pos_ = 0;
    bool failed_ = false;

    void skip_ws() { while (pos_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[pos_]))) ++pos_; }

    void fail() { failed_ = true; }

    bool parse_seq(yaml_value& out) {
        ++pos_; // '['
        yaml_value::sequence_type seq;
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; out = yaml_value(std::move(seq)); return true; }
        while (pos_ < s_.size()) {
            yaml_value val;
            if (!parse(val)) { fail(); return false; }
            seq.push_back(std::move(val));
            skip_ws();
            if (pos_ >= s_.size()) break;
            if (s_[pos_] == ',') { ++pos_; continue; }
            if (s_[pos_] == ']') { ++pos_; break; }
            fail(); return false;
        }
        out = yaml_value(std::move(seq));
        return true;
    }

    bool parse_map(yaml_value& out) {
        ++pos_; // '{'
        yaml_value::mapping_type mp;
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; out = yaml_value(std::move(mp)); return true; }
        while (pos_ < s_.size()) {
            skip_ws(); // 每个键前跳过空白（逗号后可能有空格）
            if (pos_ >= s_.size()) break;
            // 键（含引号）
            std::string key;
            char c = s_[pos_];
            if (c == '"' || c == '\'') {
                if (!read_quoted_raw(key)) { fail(); return false; }
            } else {
                while (pos_ < s_.size() && s_[pos_] != ':' && s_[pos_] != '}') key += s_[pos_++];
                // 剥掉键的尾随空白
                while (!key.empty() && std::isspace(static_cast<unsigned char>(key.back()))) key.pop_back();
            }
            skip_ws();
            if (pos_ >= s_.size() || s_[pos_] != ':') { fail(); return false; }
            ++pos_; // ':'
            yaml_value val;
            if (!parse(val)) { fail(); return false; }
            // 保序新增
            mp.emplace_back(key, std::move(val));
            skip_ws();
            if (pos_ >= s_.size()) break;
            if (s_[pos_] == ',') { ++pos_; continue; }
            if (s_[pos_] == '}') { ++pos_; break; }
            fail(); return false;
        }
        out = yaml_value(std::move(mp));
        return true;
    }

    bool read_quoted_raw(std::string& out) {
        char q = s_[pos_++];
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '\'') { return true; } // 单引号内不做转义
            if (c == '"') {
                if (pos_ < s_.size() && s_[pos_] == '"') { out += '"'; ++pos_; continue; }
                return true;
            }
            out += c;
        }
        return false;
    }

    bool parse_quoted(yaml_value& out) {
        std::string inner;
        if (!read_quoted_raw(inner)) { fail(); return false; }
        out = yaml_value(inner);
        return true;
    }

    bool parse_scalar(yaml_value& out) {
        std::string tok;
        int depth = 0;
        char quote = 0;
        while (pos_ < s_.size()) {
            char c = s_[pos_];
            if (quote != 0) {
                tok += c; ++pos_;
                if (c == quote) quote = 0;
                continue;
            }
            if (c == '"' || c == '\'') { quote = c; tok += c; ++pos_; continue; }
            if (c == '[' || c == '{') { ++depth; tok += c; ++pos_; continue; }
            if (c == ']' || c == '}') {
                if (depth == 0) break;
                --depth; tok += c; ++pos_; continue;
            }
            if ((c == ',' && depth == 0)) break;
            tok += c; ++pos_;
        }
        if (depth != 0) { fail(); return false; }
        out = make_scalar(tok);
        return true;
    }
};

/// 主解析器实现
class parser_impl {
public:
    explicit parser_impl(std::string_view text) { preprocess(text); }

    bool run(yaml_value& root, std::string& err, std::size_t& err_line) {
        err_.clear();
        err_line = 0;
        std::size_t i = 0;
        skip_blanks(i);
        if (i >= lines_.size()) { root = yaml_value(); return true; }
        const std::size_t base = lines_[i].indent;
        if (is_seq_item(i, base)) {
            if (!parse_seq_block(i, base, root)) { err = err_; err_line = err_line_; return false; }
        } else {
            if (!parse_map_block(i, base, root)) { err = err_; err_line = err_line_; return false; }
        }
        return true;
    }

private:
    std::vector<line> lines_;
    std::string err_;
    std::size_t err_line_ = 0;

    void fail(const std::string& msg, std::size_t linenum) {
        if (err_.empty()) { err_ = msg; err_line_ = linenum; }
    }

    void preprocess(std::string_view text) {
        std::size_t n = 1;
        std::size_t start = 0;
        while (start <= text.size()) {
            std::size_t nl = text.find('\n', start);
            std::string raw;
            if (nl == std::string_view::npos) { raw = std::string(text.substr(start)); start = text.size() + 1; }
            else { raw = std::string(text.substr(start, nl - start)); start = nl + 1; }
            if (raw.size() && raw.back() == '\r') raw.pop_back();

            line L;
            L.raw = raw;
            L.number = n++;
            L.indent = leading_space(raw);
            L.content = trim(raw);

            // 空行 / 注释 / 文档标记视为可跳过
            if (L.content.empty()) { L.blank = true; lines_.push_back(L); continue; }
            if (L.content[0] == '#') { L.blank = true; lines_.push_back(L); continue; }
            if (L.content == "---" || L.content == "...") { L.blank = true; lines_.push_back(L); continue; }
            lines_.push_back(std::move(L));
        }
    }

    void skip_blanks(std::size_t& i) const {
        while (i < lines_.size() && lines_[i].blank) ++i;
    }

    bool is_seq_item(std::size_t i, std::size_t base) const {
        if (i >= lines_.size() || lines_[i].indent != base || lines_[i].blank) return false;
        return lines_[i].content[0] == '-';
    }

    void err_indent(const std::string& why, std::size_t linenum) {
        fail("非法的缩进：" + why, linenum);
    }

    // 解析一个块，块首元素缩进为 base
    bool parse_any_block(std::size_t& i, std::size_t base, yaml_value& out) {
        skip_blanks(i);
        if (i >= lines_.size()) { out = yaml_value(); return true; }
        if (lines_[i].indent != base) { err_indent("块首缩进不一致", lines_[i].number); return false; }
        if (is_seq_item(i, base)) return parse_seq_block(i, base, out);
        return parse_map_block(i, base, out);
    }

    bool parse_seq_block(std::size_t& i, std::size_t base, yaml_value& out) {
        yaml_value::sequence_type seq;
        while (true) {
            skip_blanks(i);
            if (i >= lines_.size()) break;
            const line& l = lines_[i];
            if (l.indent < base) break;
            if (l.indent > base) { err_indent("序列项缩进不一致", l.number); return false; }
            if (l.content[0] != '-') break; // 同缩进的非序列项（如父映射嵌套序列判别）
            std::size_t nstart = 1;
            while (nstart < l.content.size() &&
                   (l.content[nstart] == ' ' || l.content[nstart] == '\t')) ++nstart;
            std::string rest = l.content.substr(nstart);
            ++i;

            yaml_value item;
            rest = trim(rest);
            if (rest.empty()) {
                // 嵌套块或 null
                std::size_t j = i;
                skip_blanks(j);
                if (j < lines_.size() && lines_[j].indent > base) {
                    if (!parse_any_block(i, lines_[j].indent, item)) return false;
                } else {
                    item = yaml_value();
                }
            } else if (rest[0] == '[' || rest[0] == '{') {
                flow_parser fp(rest);
                if (!fp.parse(item)) { fail("内联流解析失败", l.number); return false; }
                if (rest[0] == '[') { /* 内联序列自身占据整行，不继续跨行 */ }
                else if (rest[0] == '{') { /* 内联映射同理 */ }
            } else {
                std::size_t colon = 0;
                if (find_key_colon(rest, colon)) {
                    // 序列元素是以 - 开头的映射，可能跨行延续
                    if (!parse_item_map(rest, i, base, l.number, item)) return false;
                } else {
                    item = make_scalar(rest);
                }
            }
            seq.push_back(std::move(item));
        }
        out = yaml_value(std::move(seq));
        return true;
    }

    // 解析形如 "- key: value" 的映射，并可延续后续更深缩进的键
    bool parse_item_map(const std::string& first_rest, std::size_t& i,
                        std::size_t base, std::size_t first_line, yaml_value& out) {
        yaml_value::mapping_type mp;
        if (!parse_pair(first_rest, first_line, mp)) return false;
        // 延续更深缩进的键
        while (true) {
            std::size_t j = i;
            skip_blanks(j);
            if (j >= lines_.size()) break;
            const line& l = lines_[j];
            if (l.indent <= base) break;
            if (is_seq_item(j, l.indent)) break; // 更深子序列交由更高层处理
            std::size_t colon = 0;
            if (!find_key_colon(l.content, colon)) break;
            if (!parse_pair(l.content, l.number, mp)) return false;
            i = j + 1;
        }
        out = yaml_value(std::move(mp));
        return true;
    }

    bool parse_map_block(std::size_t& i, std::size_t base, yaml_value& out) {
        yaml_value::mapping_type mp;
        while (true) {
            skip_blanks(i);
            if (i >= lines_.size()) break;
            const line& l = lines_[i];
            if (l.indent < base) break;
            if (l.indent != base) {
                if (l.content[0] == '-') break;
                err_indent("映射键缩进不一致", l.number);
                return false;
            }
            std::size_t colon = 0;
            if (!find_key_colon(l.content, colon)) {
                if (l.content[0] == '-') break;
                err_indent("映射行缺少 ':'", l.number);
                return false;
            }
            std::string key = trim(l.content.substr(0, colon));
            std::string rest = trim(l.content.substr(colon + 1));
            ++i;

            yaml_value value;
            if (rest.empty()) {
                // 可能是嵌套块
                std::size_t j = i;
                skip_blanks(j);
                if (j < lines_.size() && lines_[j].indent > base) {
                    if (!parse_any_block(i, lines_[j].indent, value)) return false;
                } else {
                    value = yaml_value();
                }
            } else if (rest[0] == '[' || rest[0] == '{') {
                flow_parser fp(rest);
                if (!fp.parse(value)) { fail("内联流解析失败", l.number); return false; }
            } else {
                value = make_scalar(rest);
            }
            // key 若为引号包裹则去除
            if (key.size() >= 2 && (key.front() == '"' || key.front() == '\'') && key.back() == key.front())
                key = key.substr(1, key.size() - 2);
            mp.emplace_back(std::move(key), std::move(value));
        }
        out = yaml_value(std::move(mp));
        return true;
    }

    // 从 "key: value" 解析一对，追加到 mp
    bool parse_pair(const std::string& s, std::size_t linenum, yaml_value::mapping_type& mp) {
        std::size_t colon = 0;
        if (!find_key_colon(s, colon)) {
            fail("映射项缺少 ':'", linenum);
            return false;
        }
        std::string key = trim(s.substr(0, colon));
        std::string rest = trim(s.substr(colon + 1));
        if (key.size() >= 2 && (key.front() == '"' || key.front() == '\'') && key.back() == key.front())
            key = key.substr(1, key.size() - 2);
        yaml_value value;
        if (rest.empty()) {
            value = yaml_value(); // 空值视为 null（内联映射单行，不做续行）
        } else if (rest[0] == '[' || rest[0] == '{') {
            flow_parser fp(rest);
            if (!fp.parse(value)) { fail("内联流解析失败", linenum); return false; }
        } else {
            value = make_scalar(rest);
        }
        mp.emplace_back(std::move(key), std::move(value));
        return true;
    }
};

} // namespace

// ═══════════════════════════════════════════════════
// yaml_parser 公有接口
// ═══════════════════════════════════════════════════

yaml_result yaml_parser::parse(std::string_view text) {
    parser_impl impl(text);
    yaml_value root;
    std::string err;
    std::size_t err_line = 0;
    if (!impl.run(root, err, err_line)) {
        std::string msg = err;
        if (err_line) msg += " (第 " + std::to_string(err_line) + " 行)";
        return yaml_result::failure(error::syntax_error, msg);
    }
    return yaml_result::success(std::move(root));
}

yaml_result yaml_parser::parse_file(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        return yaml_result::failure(error::io_error, "无法打开 YAML 文件: " + path);
    }
    std::ostringstream ss;
    ss << file.rdbuf();
    if (file.bad()) {
        return yaml_result::failure(error::io_error, "读取 YAML 文件失败: " + path);
    }
    return parse(ss.str());
}

yaml_result parse(std::string_view text) {
    yaml_parser p;
    return p.parse(text);
}

yaml_result parse_file(const std::string& path) {
    yaml_parser p;
    return p.parse_file(path);
}

} // namespace parser::yaml