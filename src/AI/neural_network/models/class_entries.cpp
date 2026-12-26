// class_entries.cpp - class_name.txt 类别条目格式的解析/序列化/写出实现
//
// 对接口见 include/AI/neural_network/models/class_entries.h。

#include "AI/neural_network/models/class_entries.h"

#include <cstdint>
#include <fstream>
#include <istream>
#include <sstream>
#include <utility>

namespace AI::neural_network {
namespace {

// 去掉首尾的空格与 TAB
std::string trim_ws(const std::string& text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && (text[begin] == ' ' || text[begin] == '\t')) ++begin;
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t')) --end;
    return text.substr(begin, end - begin);
}

// 严格解析非负十进制整数（仅数字，不接受正负号/空格/尾巴）
bool parse_uint_strict(const std::string& text, int& out) {
    if (text.empty()) return false;
    std::int64_t value = 0;
    for (char c : text) {
        if (c < '0' || c > '9') return false;
        value = value * 10 + (c - '0');
        if (value > 0x7fffffffLL) return false;
    }
    out = static_cast<int>(value);
    return true;
}

// 解析逗号分隔的整数列表（元素去首尾空白；空元素报错）
bool parse_int_list(const std::string& text, std::vector<int>& out) {
    if (text.empty()) return false;
    std::vector<int> values;
    std::size_t begin = 0;
    while (true) {
        const std::size_t comma = text.find(',', begin);
        const std::string token = trim_ws(comma == std::string::npos
            ? text.substr(begin)
            : text.substr(begin, comma - begin));
        int value = 0;
        if (!parse_uint_strict(token, value)) return false;
        values.push_back(value);
        if (comma == std::string::npos) break;
        begin = comma + 1;
    }
    out = std::move(values);
    return true;
}

// 扩展格式类名转义：反斜杠/TAB/CR/LF 与行首 # 用反斜杠转义
std::string escape_name(const std::string& name) {
    std::string out;
    out.reserve(name.size());
    for (std::size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (i == 0 && c == '#') {
            out += "\\#";
        } else if (c == '\\') {
            out += "\\\\";
        } else if (c == '\t') {
            out += "\\t";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c == '\n') {
            out += "\\n";
        } else {
            out += c;
        }
    }
    return out;
}

// 扩展格式类名反转义；未知转义/悬空反斜杠返回 false
bool unescape_name(const std::string& text, std::string& out) {
    std::string value;
    value.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c != '\\') {
            value += c;
            continue;
        }
        if (i + 1 >= text.size()) return false;
        const char next = text[++i];
        switch (next) {
            case '\\': value += '\\'; break;
            case 't': value += '\t'; break;
            case 'r': value += '\r'; break;
            case 'n': value += '\n'; break;
            case '#': value += '#'; break;
            default: return false;
        }
    }
    out = std::move(value);
    return true;
}

}  // namespace

std::vector<std::string> ClassEntries::names() const {
    std::vector<std::string> out;
    out.reserve(entries.size());
    for (const auto& e : entries) out.push_back(e.name);
    return out;
}

ClassEntries class_entries_from_names(const std::vector<std::string>& names) {
    ClassEntries out;
    out.entries.reserve(names.size());
    for (const auto& name : names) {
        ClassEntry e;
        e.name = name;
        out.entries.push_back(std::move(e));
    }
    return out;
}

mylib::result<ClassEntries> parse_class_entries(const std::string& content) {
    // 去掉 UTF-8 BOM
    std::string text = content;
    if (text.size() >= 3 &&
        static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }

    // 按行切分（与旧 getline 语义一致：末尾换行不产生额外空行）
    std::vector<std::string> lines;
    {
        std::istringstream iss(text);
        std::string line;
        while (std::getline(iss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            lines.push_back(line);
        }
    }

    ClassEntries out;
    // 只有首行精确等于扩展头行才按扩展格式解析；其余（含以公共前缀开头的旧类名）
    // 一律按旧纯类名格式逐行原样保留
    const bool extended = !lines.empty() && lines[0] == kClassEntriesHeader;
    if (!extended) {
        for (const auto& line : lines) {
            ClassEntry e;
            e.name = line;
            out.entries.push_back(std::move(e));
        }
        return mylib::result<ClassEntries>::success(std::move(out));
    }

    bool have_kpt_shape = false;
    std::vector<std::size_t> entry_lines;  // 每个条目在文件中的 1-based 行号
    for (std::size_t li = 1; li < lines.size(); ++li) {
        const std::string& line = lines[li];
        const std::string where = "line " + std::to_string(li + 1) + ": ";
        if (line.empty()) continue;

        if (line[0] == '#') {
            if (line.rfind("#kpt_shape=", 0) == 0) {
                if (have_kpt_shape) {
                    return mylib::result<ClassEntries>::failure(
                        mylib::error_code::parse_error, where + "duplicate #kpt_shape");
                }
                std::vector<int> shape;
                const std::string value = line.substr(std::string("#kpt_shape=").size());
                if (!parse_int_list(value, shape)) {
                    return mylib::result<ClassEntries>::failure(
                        mylib::error_code::parse_error,
                        where + "malformed #kpt_shape='" + value + "' (expect K,3)");
                }
                if (shape.size() != 2 || shape[0] < 1 || shape[1] != 3) {
                    return mylib::result<ClassEntries>::failure(
                        mylib::error_code::parse_error,
                        where + "#kpt_shape must be [K,3] with K>=1");
                }
                out.kpt_shape = std::move(shape);
                have_kpt_shape = true;
                continue;
            }
            return mylib::result<ClassEntries>::failure(
                mylib::error_code::parse_error, where + "unknown metadata line '" + line + "'");
        }

        // 条目行：类名 [TAB 属性]
        const std::size_t tab = line.find('\t');
        const std::string raw_name = (tab == std::string::npos)
            ? line : line.substr(0, tab);
        const std::string raw_attrs = (tab == std::string::npos)
            ? std::string() : line.substr(tab + 1);

        ClassEntry e;
        if (!unescape_name(raw_name, e.name)) {
            return mylib::result<ClassEntries>::failure(
                mylib::error_code::parse_error, where + "invalid escape in class name");
        }
        if (e.name.empty()) {
            return mylib::result<ClassEntries>::failure(
                mylib::error_code::parse_error, where + "empty class name");
        }

        const std::string attrs = trim_ws(raw_attrs);
        if (!attrs.empty()) {
            bool have_slot = false;
            std::size_t begin = 0;
            while (true) {
                const std::size_t semi = attrs.find(';', begin);
                const std::string token = trim_ws(
                    semi == std::string::npos ? attrs.substr(begin)
                                              : attrs.substr(begin, semi - begin));
                if (token.empty()) {
                    return mylib::result<ClassEntries>::failure(
                        mylib::error_code::parse_error, where + "empty attribute");
                }
                if (token == "protected") {
                    if (e.protected_flag) {
                        return mylib::result<ClassEntries>::failure(
                            mylib::error_code::parse_error, where + "duplicate attribute protected");
                    }
                    e.protected_flag = true;
                } else if (token.rfind("slot=", 0) == 0) {
                    if (have_slot) {
                        return mylib::result<ClassEntries>::failure(
                            mylib::error_code::parse_error, where + "duplicate attribute slot");
                    }
                    int slot = 0;
                    if (!parse_uint_strict(token.substr(5), slot)) {
                        return mylib::result<ClassEntries>::failure(
                            mylib::error_code::parse_error,
                            where + "malformed slot='" + token + "'");
                    }
                    e.keypoint_slot = slot;
                    have_slot = true;
                } else {
                    return mylib::result<ClassEntries>::failure(
                        mylib::error_code::parse_error, where + "unknown attribute '" + token + "'");
                }
                if (semi == std::string::npos) break;
                begin = semi + 1;
            }
        }
        if (e.protected_flag && e.keypoint_slot >= 0) {
            return mylib::result<ClassEntries>::failure(
                mylib::error_code::parse_error, where + "protected entry cannot carry slot");
        }
        out.entries.push_back(std::move(e));
        entry_lines.push_back(li + 1);
    }

    // 槽位校验：slot 需要 kpt_shape 声明的 K；槽位须在 [0,K) 且每槽至多一个类占用
    if (have_kpt_shape) {
        const int k = out.kpt_shape[0];
        std::vector<bool> used(static_cast<std::size_t>(k), false);
        for (std::size_t i = 0; i < out.entries.size(); ++i) {
            const int slot = out.entries[i].keypoint_slot;
            if (slot < 0) continue;
            const std::string where = "line " + std::to_string(entry_lines[i]) +
                ": entry " + std::to_string(i) + ": ";
            if (slot >= k) {
                return mylib::result<ClassEntries>::failure(
                    mylib::error_code::parse_error,
                    where + "slot " + std::to_string(slot) +
                        " out of range K=" + std::to_string(k));
            }
            if (used[static_cast<std::size_t>(slot)]) {
                return mylib::result<ClassEntries>::failure(
                    mylib::error_code::parse_error,
                    where + "slot " + std::to_string(slot) +
                        " already claimed by another class");
            }
            used[static_cast<std::size_t>(slot)] = true;
        }
    } else {
        for (std::size_t i = 0; i < out.entries.size(); ++i) {
            if (out.entries[i].keypoint_slot >= 0) {
                const std::string where = "line " + std::to_string(entry_lines[i]) +
                    ": entry " + std::to_string(i) + ": ";
                return mylib::result<ClassEntries>::failure(
                    mylib::error_code::parse_error,
                    where + "slot declared without #kpt_shape metadata");
            }
        }
    }
    return mylib::result<ClassEntries>::success(std::move(out));
}

mylib::result<std::string> serialize_class_entries(const ClassEntries& entries) {
    if (!entries.kpt_shape.empty()) {
        if (entries.kpt_shape.size() != 2 || entries.kpt_shape[0] < 1 ||
            entries.kpt_shape[1] != 3) {
            return mylib::result<std::string>::failure(
                mylib::error_code::serialization_error,
                "invalid kpt_shape (expect [K,3] with K>=1)");
        }
    }

    bool need_extended = !entries.kpt_shape.empty();
    for (std::size_t i = 0; i < entries.entries.size(); ++i) {
        const ClassEntry& e = entries.entries[i];
        if (e.protected_flag) need_extended = true;
        if (e.name.find('\n') != std::string::npos ||
            e.name.find('\r') != std::string::npos) {
            need_extended = true;
        }
        if (i == 0 && e.name == kClassEntriesHeader) {
            need_extended = true;
        }
        if (e.protected_flag && e.keypoint_slot >= 0) {
            return mylib::result<std::string>::failure(
                mylib::error_code::serialization_error,
                "entry " + std::to_string(i) + ": protected entry cannot carry slot");
        }
        if (e.keypoint_slot >= 0) {
            if (entries.kpt_shape.empty()) {
                return mylib::result<std::string>::failure(
                    mylib::error_code::serialization_error,
                    "entry " + std::to_string(i) + ": slot requires kpt_shape");
            }
            if (e.keypoint_slot >= entries.kpt_shape[0]) {
                return mylib::result<std::string>::failure(
                    mylib::error_code::serialization_error,
                    "entry " + std::to_string(i) + ": slot " +
                        std::to_string(e.keypoint_slot) + " out of range K=" +
                        std::to_string(entries.kpt_shape[0]));
            }
            need_extended = true;
        }
    }
    if (!need_extended) {
        std::string text;
        for (const auto& e : entries.entries) {
            text += e.name;
            text += '\n';
        }
        return mylib::result<std::string>::success(std::move(text));
    }

    // 扩展格式：槽位唯一性校验
    if (!entries.kpt_shape.empty()) {
        std::vector<bool> used(static_cast<std::size_t>(entries.kpt_shape[0]), false);
        for (std::size_t i = 0; i < entries.entries.size(); ++i) {
            const int slot = entries.entries[i].keypoint_slot;
            if (slot < 0) continue;
            if (used[static_cast<std::size_t>(slot)]) {
                return mylib::result<std::string>::failure(
                    mylib::error_code::serialization_error,
                    "entry " + std::to_string(i) + ": slot " + std::to_string(slot) +
                        " already claimed by another class");
            }
            used[static_cast<std::size_t>(slot)] = true;
        }
    }
    std::string text = std::string(kClassEntriesHeader) + "\n";
    if (!entries.kpt_shape.empty()) {
        text += "#kpt_shape=" + std::to_string(entries.kpt_shape[0]) + "," +
            std::to_string(entries.kpt_shape[1]) + "\n";
    }
    for (std::size_t i = 0; i < entries.entries.size(); ++i) {
        const ClassEntry& e = entries.entries[i];
        if (e.name.empty()) {
            return mylib::result<std::string>::failure(
                mylib::error_code::serialization_error,
                "entry " + std::to_string(i) + ": empty class name cannot be written in extended format");
        }
        text += escape_name(e.name);
        if (e.protected_flag) {
            text += "\tprotected";
        } else if (e.keypoint_slot >= 0) {
            text += "\tslot=" + std::to_string(e.keypoint_slot);
        }
        text += '\n';
    }
    return mylib::result<std::string>::success(std::move(text));
}

mylib::result<void> save_class_entries_file(
        const std::filesystem::path& path, const ClassEntries& entries) {
    auto serialized = serialize_class_entries(entries);
    if (!serialized.ok()) {
        return mylib::result<void>::failure(serialized.error(), serialized.message());
    }
    std::ofstream ofs(path, std::ios::trunc | std::ios::binary);
    if (!ofs.is_open()) {
        return mylib::result<void>::failure(
            mylib::error_code::io_error,
            "Failed to open class_name.txt for writing: " + path.string());
    }
    const std::string& text = serialized.value();
    ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!ofs.good()) {
        return mylib::result<void>::failure(
            mylib::error_code::io_error,
            "Failed to write class_name.txt: " + path.string());
    }
    ofs.flush();
    if (!ofs.good()) {
        return mylib::result<void>::failure(
            mylib::error_code::io_error,
            "Failed to flush class_name.txt: " + path.string());
    }
    ofs.close();
    if (ofs.fail()) {
        return mylib::result<void>::failure(
            mylib::error_code::io_error,
            "Failed to close class_name.txt: " + path.string());
    }
    return mylib::result<void>::success();
}

std::vector<int> unused_keypoint_slots(const ClassEntries& entries) {
    std::vector<int> out;
    if (entries.kpt_shape.empty()) return out;
    const int k = entries.kpt_shape[0];
    std::vector<bool> used(static_cast<std::size_t>(k), false);
    for (const auto& e : entries.entries) {
        if (e.keypoint_slot >= 0 && e.keypoint_slot < k) {
            used[static_cast<std::size_t>(e.keypoint_slot)] = true;
        }
    }
    for (int s = 0; s < k; ++s) {
        if (!used[static_cast<std::size_t>(s)]) out.push_back(s);
    }
    return out;
}

}  // namespace AI::neural_network
