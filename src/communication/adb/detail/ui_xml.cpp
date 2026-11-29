/**
 * @file ui_xml.cpp
 * @brief UI 布局树采集与 XML 解析实现（T5）
 * @details 本文件包含四块实现：
 *          1. 自包含最小 XML 解析器（容错 + 行列定位 + 上限）；
 *          2. 元素树 → 公共 ui_node 树（bounds/index/depth 与统计）；
 *          3. 设备采集（rm -f → uiautomator dump → exec-out cat → rm -f，失败重试）；
 *          4. rotation 探测（复用 T4 touch_device 的解析函数，口径一致）。
 *          日志（C13）不在本层：采集重试经 on_retry 回调交给上层，由 ui_inspector 打点。
 */

#include "communication/adb/detail/ui_xml.hpp"

#include "communication/adb/detail/touch_device.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <thread>
#include <utility>

namespace comm::adb::detail {
namespace {

// ============================================================================
// 基础工具
// ============================================================================

bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

bool is_name_start(char c) {
    if (c == '_' || c == ':') {
        return true;
    }
    return std::isalpha(static_cast<unsigned char>(c)) != 0;
}

bool is_name_char(char c) {
    if (is_name_start(c)) {
        return true;
    }
    if (c == '-' || c == '.') {
        return true;
    }
    return std::isdigit(static_cast<unsigned char>(c)) != 0;
}

bool starts_with(std::string_view text, std::size_t pos, std::string_view needle) {
    return pos <= text.size() && text.size() - pos >= needle.size() &&
           text.compare(pos, needle.size(), needle) == 0;
}

/// 写带行列定位的错误（行/列由偏移扫描得到）
xml_parse_error make_error(std::string_view text, std::size_t offset, std::string message) {
    xml_parse_error error;
    error.message = std::move(message);
    error.offset = std::min(offset, text.size());
    int line = 1;
    std::size_t line_start = 0;
    for (std::size_t index = 0; index < error.offset; ++index) {
        if (text[index] == '\n') {
            ++line;
            line_start = index + 1;
        }
    }
    error.line = line;
    error.column = static_cast<int>(error.offset - line_start) + 1;
    return error;
}

/// 数值实体/整数解析：返回是否成功；over 用于提前拒绝越界
bool parse_unsigned(std::string_view digits, int base, unsigned long& value) {
    if (digits.empty()) {
        return false;
    }
    value = 0;
    for (const char c : digits) {
        int digit = -1;
        if (c >= '0' && c <= '9') {
            digit = c - '0';
        } else if (base == 16 && c >= 'a' && c <= 'f') {
            digit = c - 'a' + 10;
        } else if (base == 16 && c >= 'A' && c <= 'F') {
            digit = c - 'A' + 10;
        } else {
            return false;
        }
        if (digit >= base) {
            return false;
        }
        value = value * static_cast<unsigned long>(base) + static_cast<unsigned long>(digit);
        if (value > 0x10FFFFul) {
            return false;
        }
    }
    return true;
}

/// 追加一个 Unicode 码点为 UTF-8
void append_utf8(std::string& out, unsigned int code_point) {
    if (code_point <= 0x7Fu) {
        out.push_back(static_cast<char>(code_point));
    } else if (code_point <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (code_point >> 6)));
        out.push_back(static_cast<char>(0x80u | (code_point & 0x3Fu)));
    } else if (code_point <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (code_point >> 12)));
        out.push_back(static_cast<char>(0x80u | ((code_point >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (code_point & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (code_point >> 18)));
        out.push_back(static_cast<char>(0x80u | ((code_point >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((code_point >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (code_point & 0x3Fu)));
    }
}

/**
 * @brief 解码实体引用（&quot; &apos; &amp; &lt; &gt; &#NNN; &#xHHHH;）
 * @param raw 待解码片段
 * @param whole 整篇文本（用于定位）
 * @param base_offset raw 在整篇里的起始偏移
 * @param out 输出
 * @param error 失败时写定位
 * @return 成功 / 非法实体（返回 false，不崩溃）
 */
bool decode_entities(std::string_view raw, std::string_view whole, std::size_t base_offset,
                     std::string& out, xml_parse_error& error) {
    out.reserve(out.size() + raw.size());
    for (std::size_t index = 0; index < raw.size(); ++index) {
        const char c = raw[index];
        if (c != '&') {
            out.push_back(c);
            continue;
        }
        const std::size_t semicolon = raw.find(';', index + 1);
        if (semicolon == std::string_view::npos || semicolon - index > 32) {
            error = make_error(whole, base_offset + index, "实体引用缺少 ';' 或过长");
            return false;
        }
        const std::string_view entity = raw.substr(index + 1, semicolon - index - 1);
        if (entity == "quot") {
            out.push_back('"');
        } else if (entity == "apos") {
            out.push_back('\'');
        } else if (entity == "amp") {
            out.push_back('&');
        } else if (entity == "lt") {
            out.push_back('<');
        } else if (entity == "gt") {
            out.push_back('>');
        } else if (!entity.empty() && entity[0] == '#') {
            std::string_view digits = entity.substr(1);
            int base = 10;
            if (!digits.empty() && (digits[0] == 'x' || digits[0] == 'X')) {
                base = 16;
                digits.remove_prefix(1);
            }
            unsigned long code_point = 0;
            if (!parse_unsigned(digits, base, code_point) || code_point == 0 ||
                (code_point >= 0xD800ul && code_point <= 0xDFFFul)) {
                error = make_error(whole, base_offset + index,
                                   "非法的数值实体 &" + std::string(entity) + ";");
                return false;
            }
            append_utf8(out, static_cast<unsigned int>(code_point));
        } else {
            error = make_error(whole, base_offset + index,
                               "未知实体 &" + std::string(entity) + ";");
            return false;
        }
        index = semicolon;
    }
    return true;
}

std::string_view trim_view(std::string_view text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && is_space(text[begin])) {
        ++begin;
    }
    while (end > begin && is_space(text[end - 1])) {
        --end;
    }
    return text.substr(begin, end - begin);
}

std::string trim_copy(std::string_view text) {
    const std::string_view trimmed = trim_view(text);
    return std::string(trimmed);
}

/// 截取可打印片段（用于错误信息，避免把二进制/超长内容塞进 message）
std::string excerpt(std::string_view text, std::size_t limit = 120) {
    const std::string_view trimmed = trim_view(text);
    std::string out;
    out.reserve(std::min(trimmed.size(), limit));
    for (std::size_t index = 0; index < trimmed.size() && out.size() < limit; ++index) {
        const char c = trimmed[index];
        out.push_back(is_space(c) ? ' ' : c);
    }
    if (trimmed.size() > limit) {
        out += "...";
    }
    return out;
}

std::uint64_t now_us() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

// ============================================================================
// 元素树 → ui_node
// ============================================================================

const std::string& attr_or_empty(const std::map<std::string, std::string>& attrs, const char* name) {
    static const std::string empty;
    const auto it = attrs.find(name);
    return it == attrs.end() ? empty : it->second;
}

/// 递归填充节点（深度受解析上限约束，栈深安全）
adb_result<void> fill_ui_node(const xml_element& element, ui_node& node, int depth,
                              ui_tree_stat& stat) {
    node.tag = element.tag;
    node.attrs = element.attrs;
    node.depth = depth;
    node.resource_id = attr_or_empty(element.attrs, "resource-id");
    node.class_name = attr_or_empty(element.attrs, "class");
    node.package = attr_or_empty(element.attrs, "package");

    // text：text 属性优先；为空时用元素直接文本内容（uiautomator 不写文本内容）
    const std::string& text_attr = attr_or_empty(element.attrs, "text");
    node.text = text_attr.empty() ? trim_copy(element.text) : text_attr;

    // bounds：属性缺失容忍（全 0 矩形）；属性存在但格式非法 → 可见错误
    const auto bounds_it = element.attrs.find("bounds");
    if (bounds_it != element.attrs.end()) {
        if (!decode_bounds(bounds_it->second, node.bounds.left, node.bounds.top,
                           node.bounds.right, node.bounds.bottom)) {
            return adb_result<void>::failure(
                adb_error::parse_error,
                "节点 <" + element.tag + "> 的 bounds 无法解析: \"" + bounds_it->second +
                    "\"（期望 [x1,y1][x2,y2]）");
        }
    }

    // index：index 属性优先；解析失败退回兄弟序号（由调用方在填充后覆盖）
    const auto index_it = element.attrs.find("index");
    if (index_it != element.attrs.end()) {
        int parsed = 0;
        bool valid = !index_it->second.empty() && index_it->second.size() <= 9;
        for (const char c : index_it->second) {
            if (c < '0' || c > '9') {
                valid = false;
                break;
            }
            parsed = parsed * 10 + (c - '0');
        }
        node.index = valid ? parsed : 0;
    }

    ++stat.nodes;
    stat.max_depth = std::max(stat.max_depth, depth);

    node.children.reserve(element.children.size());
    for (std::size_t ordinal = 0; ordinal < element.children.size(); ++ordinal) {
        const xml_element* child_element = element.children[ordinal].get();
        if (child_element == nullptr) {
            continue;
        }
        std::unique_ptr<ui_node> child = std::make_unique<ui_node>();
        auto filled = fill_ui_node(*child_element, *child, depth + 1, stat);
        if (!filled.ok()) {
            return filled;
        }
        // 若子节点自带 index 属性，fill_ui_node 已填过；缺失时用兄弟序号
        if (child_element->attrs.find("index") == child_element->attrs.end()) {
            child->index = static_cast<int>(ordinal);
        }
        node.children.push_back(std::move(child));
    }
    return adb_result<void>::success();
}

// ============================================================================
// 执行面工厂（测试注入）
// ============================================================================

std::mutex& factory_mutex() {
    static std::mutex mutex;
    return mutex;
}

ui_device_factory& factory_storage() {
    static ui_device_factory factory;
    return factory;
}

} // namespace

// ============================================================================
// XML 解析
// ============================================================================

std::string xml_parse_error::to_string() const {
    if (line <= 0) {
        return message;
    }
    return "行 " + std::to_string(line) + " 列 " + std::to_string(column) + "（偏移 " +
           std::to_string(offset) + "）：" + message;
}

bool parse_xml(std::string_view xml, const xml_parse_options& options, xml_element& root,
               xml_parse_error& error) {
    error = {};
    root = xml_element{};

    if (xml.empty()) {
        error = make_error(xml, 0, "输入为空");
        return false;
    }
    if (xml.size() > options.max_input_bytes) {
        error = make_error(xml, 0,
                           "输入 " + std::to_string(xml.size()) + " 字节超过上限 " +
                               std::to_string(options.max_input_bytes) + " 字节");
        return false;
    }

    const std::size_t size = xml.size();
    std::size_t pos = 0;

    // UTF-8 BOM（设备 cat 不会加，但 Windows 侧文件可能有）
    if (starts_with(xml, 0, std::string_view("\xEF\xBB\xBF", 3))) {
        pos = 3;
    }

    std::vector<xml_element*> open; ///< 尚未闭合的元素（根在内）
    bool have_root = false;
    bool root_closed = false;
    std::size_t node_count = 0;

    while (pos < size) {
        if (xml[pos] != '<') {
            // 文本内容：只归属当前打开的最深元素；根之外的前导/尾随文本一律忽略（容错）
            std::size_t next = xml.find('<', pos);
            if (next == std::string_view::npos) {
                next = size;
            }
            if (!open.empty()) {
                std::string decoded;
                if (!decode_entities(xml.substr(pos, next - pos), xml, pos, decoded, error)) {
                    return false;
                }
                open.back()->text += decoded;
            }
            pos = next;
            continue;
        }

        if (starts_with(xml, pos, "<!--")) {
            const std::size_t end = xml.find("-->", pos + 4);
            if (end == std::string_view::npos) {
                error = make_error(xml, pos, "注释未闭合（缺少 -->）");
                return false;
            }
            pos = end + 3;
            continue;
        }
        if (starts_with(xml, pos, "<![CDATA[")) {
            const std::size_t end = xml.find("]]>", pos + 9);
            if (end == std::string_view::npos) {
                error = make_error(xml, pos, "CDATA 段未闭合（缺少 ]]>）");
                return false;
            }
            pos = end + 3;  // CDATA 内容按约定忽略
            continue;
        }
        if (starts_with(xml, pos, "<!")) {
            const std::size_t end = xml.find('>', pos + 2);
            if (end == std::string_view::npos) {
                error = make_error(xml, pos, "声明（<!...>）未闭合");
                return false;
            }
            pos = end + 1;
            continue;
        }
        if (starts_with(xml, pos, "<?")) {
            const std::size_t end = xml.find("?>", pos + 2);
            if (end == std::string_view::npos) {
                error = make_error(xml, pos, "处理指令（<?...?>）未闭合");
                return false;
            }
            pos = end + 2;
            continue;
        }
        if (starts_with(xml, pos, "</")) {
            std::size_t cursor = pos + 2;
            const std::size_t name_start = cursor;
            while (cursor < size && is_name_char(xml[cursor])) {
                ++cursor;
            }
            if (cursor == name_start) {
                error = make_error(xml, pos, "结束标签缺少元素名");
                return false;
            }
            const std::string_view name = xml.substr(name_start, cursor - name_start);
            while (cursor < size && is_space(xml[cursor])) {
                ++cursor;
            }
            if (cursor >= size || xml[cursor] != '>') {
                error = make_error(xml, pos, "结束标签 </" + std::string(name) + "> 未闭合");
                return false;
            }
            if (open.empty()) {
                error = make_error(xml, pos, "多余的结束标签 </" + std::string(name) + ">");
                return false;
            }
            if (open.back()->tag != name) {
                error = make_error(xml, pos,
                                   "结束标签 </" + std::string(name) + "> 与开始标签 <" +
                                       open.back()->tag + "> 不匹配");
                return false;
            }
            open.pop_back();
            pos = cursor + 1;
            if (open.empty() && have_root) {
                root_closed = true;
                break;  // 根元素闭合后的尾随垃圾一律忽略
            }
            continue;
        }

        // 开始标签
        std::size_t cursor = pos + 1;
        if (cursor >= size || !is_name_start(xml[cursor])) {
            error = make_error(xml, pos, "非法的标签起始（'<' 后不是元素名）");
            return false;
        }
        const std::size_t name_start = cursor;
        while (cursor < size && is_name_char(xml[cursor])) {
            ++cursor;
        }
        std::string name(xml.substr(name_start, cursor - name_start));

        std::map<std::string, std::string> attrs;
        bool self_closing = false;
        while (true) {
            while (cursor < size && is_space(xml[cursor])) {
                ++cursor;
            }
            if (cursor >= size) {
                error = make_error(xml, pos, "开始标签 <" + name + "> 未闭合");
                return false;
            }
            if (xml[cursor] == '>') {
                ++cursor;
                break;
            }
            if (xml[cursor] == '/') {
                if (cursor + 1 < size && xml[cursor + 1] == '>') {
                    cursor += 2;
                    self_closing = true;
                    break;
                }
                error = make_error(xml, cursor, "元素 <" + name + "> 的 '/' 之后缺少 '>'");
                return false;
            }
            const std::size_t attr_start = cursor;
            while (cursor < size && is_name_char(xml[cursor])) {
                ++cursor;
            }
            if (cursor == attr_start) {
                error = make_error(xml, cursor,
                                   "元素 <" + name + "> 的属性名非法（字符 '" +
                                       std::string(1, cursor < size ? xml[cursor] : '?') + "'）");
                return false;
            }
            std::string attr_name(xml.substr(attr_start, cursor - attr_start));
            while (cursor < size && is_space(xml[cursor])) {
                ++cursor;
            }
            if (cursor >= size || xml[cursor] != '=') {
                error = make_error(xml, cursor, "属性 " + attr_name + " 缺少 '='");
                return false;
            }
            ++cursor;
            while (cursor < size && is_space(xml[cursor])) {
                ++cursor;
            }
            if (cursor >= size || (xml[cursor] != '"' && xml[cursor] != '\'')) {
                error = make_error(xml, cursor, "属性 " + attr_name + " 的值缺少引号");
                return false;
            }
            const char quote = xml[cursor];
            ++cursor;
            const std::size_t value_start = cursor;
            while (cursor < size && xml[cursor] != quote) {
                ++cursor;
            }
            if (cursor >= size) {
                error = make_error(xml, value_start, "属性 " + attr_name + " 的值未闭合");
                return false;
            }
            std::string value;
            if (!decode_entities(xml.substr(value_start, cursor - value_start), xml, value_start,
                                 value, error)) {
                return false;
            }
            attrs[attr_name] = std::move(value);
            ++cursor;  // 跳过结尾引号
        }

        ++node_count;
        if (node_count > options.max_nodes) {
            error = make_error(xml, pos,
                               "节点数超过上限 " + std::to_string(options.max_nodes) + " 个");
            return false;
        }
        const int depth = static_cast<int>(open.size());
        if (depth > options.max_depth) {
            error = make_error(xml, pos,
                               "嵌套深度 " + std::to_string(depth) + " 超过上限 " +
                                   std::to_string(options.max_depth));
            return false;
        }

        std::unique_ptr<xml_element> element = std::make_unique<xml_element>();
        element->tag = std::move(name);
        element->attrs = std::move(attrs);

        xml_element* raw = nullptr;
        if (!have_root) {
            root = std::move(*element);
            raw = &root;
            have_root = true;
        } else {
            if (open.empty()) {
                // 根已闭合（理论上前面已 break），防御性处理
                break;
            }
            open.back()->children.push_back(std::move(element));
            raw = open.back()->children.back().get();
        }
        pos = cursor;
        if (!self_closing) {
            open.push_back(raw);
        } else if (open.empty() && have_root) {
            root_closed = true;
            break;
        }
    }

    if (!have_root) {
        error = make_error(xml, std::min(pos, size), "未找到 XML 根元素");
        return false;
    }
    if (!root_closed) {
        error = make_error(xml, std::min(pos, size), "根元素 <" + root.tag + "> 未闭合");
        return false;
    }
    return true;
}

// ============================================================================
// 属性解码
// ============================================================================

bool decode_bounds(std::string_view text, int& left, int& top, int& right, int& bottom) {
    std::size_t cursor = 0;
    auto skip_spaces = [&text, &cursor]() {
        while (cursor < text.size() && is_space(text[cursor])) {
            ++cursor;
        }
    };
    auto read_int = [&text, &cursor, &skip_spaces](int& out) {
        skip_spaces();
        bool negative = false;
        if (cursor < text.size() && (text[cursor] == '-' || text[cursor] == '+')) {
            negative = text[cursor] == '-';
            ++cursor;
        }
        if (cursor >= text.size() || text[cursor] < '0' || text[cursor] > '9') {
            return false;
        }
        long long value = 0;
        while (cursor < text.size() && text[cursor] >= '0' && text[cursor] <= '9') {
            value = value * 10 + (text[cursor] - '0');
            if (value > 2147483647ll) {
                return false;  // 越界视为非法（不是可用的像素坐标）
            }
            ++cursor;
        }
        out = static_cast<int>(negative ? -value : value);
        return true;
    };
    auto expect_char = [&text, &cursor, &skip_spaces](char expected) {
        skip_spaces();
        if (cursor >= text.size() || text[cursor] != expected) {
            return false;
        }
        ++cursor;
        return true;
    };

    if (!expect_char('[') || !read_int(left) || !expect_char(',') || !read_int(top) ||
        !expect_char(']') || !expect_char('[') || !read_int(right) || !expect_char(',') ||
        !read_int(bottom) || !expect_char(']')) {
        return false;
    }
    skip_spaces();
    return cursor == text.size();
}

int rotation_from_hierarchy_value(std::string_view value) {
    const std::string_view trimmed = trim_view(value);
    if (trimmed.empty() || trimmed.size() > 4) {
        return -1;
    }
    int parsed = 0;
    for (const char c : trimmed) {
        if (c < '0' || c > '9') {
            return -1;
        }
        parsed = parsed * 10 + (c - '0');
    }
    if (parsed == 0 || parsed == 90 || parsed == 180 || parsed == 270) {
        return parsed;
    }
    if (parsed >= 1 && parsed <= 3) {
        return parsed * 90;  // AOSP Surface 枚举（参考模拟器实测 rotation="1" = 90°）
    }
    return -1;
}

int rotation_from_hierarchy(const xml_element& root) {
    return rotation_from_hierarchy_value(attr_or_empty(root.attrs, "rotation"));
}

// ============================================================================
// 元素树 → 公共节点树
// ============================================================================

adb_result<ui_node> build_ui_tree(const xml_element& root, ui_tree_stat& stat) {
    stat = {};
    ui_node out;
    auto filled = fill_ui_node(root, out, 0, stat);
    if (!filled.ok()) {
        return adb_result<ui_node>::failure(filled.error(), filled.message());
    }
    return adb_result<ui_node>::success(std::move(out));
}

// ============================================================================
// 执行面工厂
// ============================================================================

void set_ui_device_factory_for_testing(ui_device_factory factory) {
    std::lock_guard<std::mutex> lock(factory_mutex());
    factory_storage() = std::move(factory);
}

bool has_ui_device_factory() {
    std::lock_guard<std::mutex> lock(factory_mutex());
    return static_cast<bool>(factory_storage());
}

ui_device_factory get_ui_device_factory() {
    std::lock_guard<std::mutex> lock(factory_mutex());
    return factory_storage();
}

// ============================================================================
// 采集层
// ============================================================================

adb_result<std::string> capture_ui_xml(const ui_device_io& io, const ui_capture_options& options,
                                       ui_capture_report& report) {
    report = ui_capture_report{};
    if (!io.valid()) {
        return adb_result<std::string>::failure(adb_error::invalid_argument,
                                                "UI 采集执行面未就绪（shell/exec_out 为空）");
    }
    if (options.device_tmp_path.empty() || options.device_tmp_path.front() != '/') {
        return adb_result<std::string>::failure(
            adb_error::invalid_argument,
            "设备临时文件路径非法（须为设备绝对路径）: \"" + options.device_tmp_path + "\"");
    }
    for (const char c : options.device_tmp_path) {
        if (static_cast<unsigned char>(c) < 0x20) {
            return adb_result<std::string>::failure(adb_error::invalid_argument,
                                                    "设备临时文件路径含控制字符");
        }
    }

    const int timeout_ms = options.timeout_ms > 0 ? options.timeout_ms : 8000;
    const int attempts = 1 + std::max(0, options.retries);
    const std::uint64_t started = now_us();

    adb_error last_code = adb_error::ui_dump_failed;
    std::string last_message;
    std::string last_dump_error;
    std::string last_cleanup_error;

    for (int attempt = 0; attempt < attempts; ++attempt) {
        report.attempts = attempt + 1;
        if (attempt > 0) {
            if (options.retry_delay_ms > 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(options.retry_delay_ms));
            }
            if (options.on_retry) {
                options.on_retry(attempt, last_message);
            }
        }
        last_message.clear();

        // 1) 预清理：保证随后读到的是本次 dump 写出的文件（不把上一轮残留当结果）
        auto pre_clean = io.shell({"rm", "-f", options.device_tmp_path}, timeout_ms);
        report.pre_clean_ok = pre_clean.ok();
        report.pre_clean_error = pre_clean.ok() ? std::string() : pre_clean.error_string();
        if (!pre_clean.ok()) {
            // F3 fail-closed：预清理失败 ⇒ 无法保证 dump 文件属于本次，直接判本次尝试失败，
            // 绝不执行 dump/cat（否则 dump 也失败时会读到上一轮残留文件而假成功）。
            last_code = pre_clean.error() == adb_error::success ? adb_error::ui_dump_failed
                                                               : pre_clean.error();
            last_message = "设备临时文件预清理失败（fail-closed，未读取可能残留的文件）: " +
                           pre_clean.error_string();
            report.validation_error = last_message;
            continue;
        }

        // 2) dump 落盘：本机实测会 segfault（退出码 139），但文件已写完 → 不直接判失败
        auto dumped = io.shell({"uiautomator", "dump", options.device_tmp_path}, timeout_ms);
        report.dump_command_failed = !dumped.ok();
        report.dump_command_error = dumped.ok() ? std::string() : dumped.error_string();
        if (!dumped.ok()) {
            last_dump_error = report.dump_command_error;
        }

        // 3) 取回文件（无论 dump 命令是否非零退出都取：本设备文件是完整可用的）
        auto fetched = io.exec_out({"cat", options.device_tmp_path}, timeout_ms);

        // 4) 清理设备临时文件（失败不致命，只记录）
        auto cleanup = io.shell({"rm", "-f", options.device_tmp_path}, timeout_ms);
        report.cleanup_ok = cleanup.ok();
        report.cleanup_error = cleanup.ok() ? std::string() : cleanup.error_string();
        if (!cleanup.ok()) {
            last_cleanup_error = report.cleanup_error;
        }

        if (!fetched.ok()) {
            last_code = fetched.error() == adb_error::success ? adb_error::ui_dump_failed
                                                              : fetched.error();
            last_message = "exec-out cat 设备文件失败: " + fetched.error_string();
            report.validation_error = last_message;
            continue;
        }

        std::string xml = std::move(fetched.value());
        const std::string_view trimmed = trim_view(xml);
        if (trimmed.empty()) {
            last_code = adb_error::ui_dump_failed;
            last_message = "设备返回空输出（dump 命令" +
                           std::string(report.dump_command_failed ? "失败: " + report.dump_command_error
                                                                  : "成功") +
                           "）";
            report.validation_error = last_message;
            continue;
        }
        if (trimmed.find('<') == std::string_view::npos) {
            last_code = adb_error::ui_dump_failed;
            last_message = "设备输出不是 XML（" + std::to_string(trimmed.size()) +
                           " 字节，无任何标签）: \"" + excerpt(trimmed) + "\"";
            report.validation_error = last_message;
            continue;
        }

        // 5) 内容校验：能解析成闭合根元素才算成功
        xml_element root;
        xml_parse_error parse_error;
        if (!parse_xml(trimmed, options.parse_limits, root, parse_error)) {
            last_code = adb_error::parse_error;
            last_message = "取回的 XML 无法解析: " + parse_error.to_string();
            report.validation_error = last_message;
            continue;
        }

        report.xml_bytes = static_cast<std::uint64_t>(xml.size());
        report.elapsed_us = now_us() - started;
        return adb_result<std::string>::success(std::move(xml));
    }

    report.elapsed_us = now_us() - started;
    std::string message = "UI 采集失败（尝试 " + std::to_string(report.attempts) + " 次）: " +
                          last_message;
    if (!last_dump_error.empty()) {
        message += "；dump 命令: " + last_dump_error;
    }
    if (!last_cleanup_error.empty()) {
        message += "；清理: " + last_cleanup_error;
    }
    return adb_result<std::string>::failure(last_code, message);
}

// ============================================================================
// rotation 探测（与 T4 touch_device 同口径）
// ============================================================================

int probe_device_rotation(const ui_device_io& io, int timeout_ms, std::string& source) {
    source.clear();
    if (!io.valid()) {
        return -1;
    }
    const int budget = timeout_ms > 0 ? timeout_ms : 8000;

    // 1) dumpsys input 的 SurfaceOrientation（AOSP 0/1/2/3 = 0°/90°/180°/270°）
    auto input = io.shell({"dumpsys", "input"}, budget);
    if (input.ok()) {
        const int orientation = parse_surface_orientation(input.value().out);
        if (orientation >= 0) {
            source = "dumpsys input";
            return orientation * 90;
        }
    }

    // 2) 退路：wm size 面板尺寸 + dumpsys window displays 的 cur=WxH（只能区分 0 与 90）
    auto size = io.shell({"wm", "size"}, budget);
    auto window = io.shell({"dumpsys", "window", "displays"}, budget);
    if (size.ok() && window.ok()) {
        int panel_width = 0;
        int panel_height = 0;
        if (parse_wm_size(size.value().out, panel_width, panel_height)) {
            const int rotation =
                rotation_from_display_cur(window.value().out, panel_width, panel_height);
            if (rotation >= 0) {
                source = "dumpsys window displays";
                return rotation;
            }
        }
    }
    return -1;
}

} // namespace comm::adb::detail
