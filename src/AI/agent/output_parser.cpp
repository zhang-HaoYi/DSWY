#include "AI/agent/output_parser.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

// 输出字段双协议解析器实现。
//
// 判定顺序（写死，不随输入变化）：
//   1. 剥掉串首 UTF-8 BOM 后按行扫描四个标记；识别到任意一个 → 按标记协议产出。
//   2. 一个标记都没有 → 整体 JSON 封底门：非抛解析，须为 object 且至少含
//      tool/helper/answer/summary 之一才接受。
//   3. 两者皆不成立 → ok=false，调用方按空输出继续轮转。
//
// 约束：整个 parse_output 不抛异常（noexcept + 全路径 catch）；
// 不打日志、不做长度截断、不依赖任何无序容器的遍历序。

namespace AI::agent {

    namespace {

        using json = nlohmann::json;

        // ---- 标记协议的四个标签（行首出现才算标记） ------------------------------
        // 四个标签都以 ']' 结尾，因此输入侧的 [工具结果] / [外援回复] 不会被
        // 误认成 [工具] / [外援]（第 4 个字符分别是 '结' / '回' 而不是 ']'）。
        constexpr const char* k_label_tool = "[工具]";
        constexpr const char* k_label_helper = "[外援]";
        constexpr const char* k_label_answer = "[回答]";
        constexpr const char* k_label_summary = "[摘要]";

        // ---- JSON 封底门要求的四个已知键（固定顺序的静态数组，不遍历 JSON 对象）--
        constexpr const char* k_json_keys[] = {"tool", "helper", "answer", "summary"};

        struct Section {
            bool found = false;   // 该标记是否出现过
            std::string text;     // 首次出现为先、其余出现追加，'\n' 连接
        };

        struct Sections {
            Section tool;
            Section helper;
            Section answer;
            Section summary;
        };

        bool is_space(char c) {
            return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
        }

        // 裁掉首尾空白（不碰内部字符）
        std::string trim(const std::string& s) {
            size_t begin = 0;
            size_t end = s.size();
            while (begin < end && is_space(s[begin])) ++begin;
            while (end > begin && is_space(s[end - 1])) --end;
            return s.substr(begin, end - begin);
        }

        // 剥掉串首 UTF-8 BOM：不剥的话首个标记行会以 BOM 开头而匹配不上
        std::string strip_bom(const std::string& s) {
            if (s.size() >= 3 &&
                static_cast<unsigned char>(s[0]) == 0xEF &&
                static_cast<unsigned char>(s[1]) == 0xBB &&
                static_cast<unsigned char>(s[2]) == 0xBF) {
                return s.substr(3);
            }
            return s;
        }

        // 按 '\n' 拆行，行尾残留的 '\r' 一并去掉（兼容 CRLF 输出）；
        // 末行无换行也正常成行，空串返回空表
        std::vector<std::string> split_lines(const std::string& text) {
            std::vector<std::string> lines;
            size_t begin = 0;
            while (begin <= text.size()) {
                size_t pos = text.find('\n', begin);
                if (pos == std::string::npos) {
                    std::string last = text.substr(begin);
                    if (!last.empty() && last.back() == '\r') last.pop_back();
                    if (!last.empty() || lines.empty()) lines.push_back(std::move(last));
                    // 末行只有换行符时上面已随上一轮截走；这里仅在整体非空时补最后一段
                    break;
                }
                std::string line = text.substr(begin, pos - begin);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                lines.push_back(std::move(line));
                begin = pos + 1;
            }
            return lines;
        }

        // 行首（跳过缩进）匹配四个标签之一；命中返回标签指针并回填内容起始位置
        const char* match_label(const std::string& line, size_t& content_pos) {
            size_t i = 0;
            while (i < line.size() && is_space(line[i])) ++i;
            if (i >= line.size()) return nullptr;
            for (const char* label : {k_label_tool, k_label_helper, k_label_answer, k_label_summary}) {
                const size_t len = std::char_traits<char>::length(label);
                if (line.size() - i >= len && line.compare(i, len, label) == 0) {
                    content_pos = i + len;
                    return label;
                }
            }
            return nullptr;
        }

        // JSON 文本化：非字符串值按紧凑 JSON 落成文本；UTF-8 非法字节替换而不抛
        std::string dump_relaxed(const json& j) {
            return j.dump(-1, ' ', false, json::error_handler_t::replace);
        }

        // JSON 字段取文本：字符串原样，null/缺失为空串，其余为紧凑 JSON 文本
        std::string text_of(const json& value) {
            if (value.is_string()) return value.get<std::string>();
            if (value.is_null()) return std::string();
            return dump_relaxed(value);
        }

        // 取 object 的 "args" 键文本：缺失或 null → "{}"（无参数的规范形态）
        std::string args_of(const json& object) {
            const auto it = object.find("args");
            if (it == object.end() || it->is_null()) return std::string("{}");
            return dump_relaxed(*it);
        }

        // 从 JSON 形态提取工具调用：
        //   string          → 一条调用，参数 "{}"
        //   object + name   → 一条调用，参数取 "args"（缺失/null 为 "{}"）
        //   array           → 逐元素递归，能识别的入表、不能识别的确定性跳过
        //   其余形态        → 不产生调用
        void collect_calls(const json& value, std::vector<ToolCall>& out) {
            if (value.is_string()) {
                ToolCall call;
                call.name = value.get<std::string>();
                call.args_json = "{}";
                out.push_back(std::move(call));
                return;
            }
            if (value.is_object()) {
                const auto it = value.find("name");
                if (it != value.end() && it->is_string()) {
                    ToolCall call;
                    call.name = it->get<std::string>();
                    call.args_json = args_of(value);
                    out.push_back(std::move(call));
                }
                return;
            }
            if (value.is_array()) {
                for (const json& element : value) {
                    collect_calls(element, out);
                }
            }
            // number / bool / null：不产生调用
        }

        // JSON 封底门：整体须为 object 且至少含四个已知键之一
        bool accept_json(const json& value) {
            if (!value.is_object()) return false;
            for (const char* key : k_json_keys) {
                if (value.contains(key)) return true;
            }
            return false;
        }

        // 标记协议主扫描：某标记后的内容收集到下一标记行为止；
        // 重复出现时先冲刷上一段，首次内容在前、其余内容以 '\n' 追加在后；
        // 首个标记之前的散文行直接丢弃。
        void scan_markers(const std::vector<std::string>& lines, Sections& sections) {
            Section* current = nullptr;
            std::string chunk;

            // 冲刷当前段：空内容不产生连接换行（空段就是空值）
            auto flush = [&]() {
                if (current != nullptr && !chunk.empty()) {
                    if (current->text.empty()) {
                        current->text = std::move(chunk);
                    } else {
                        current->text += '\n';
                        current->text += chunk;
                    }
                }
                chunk.clear();
            };

            for (const std::string& line : lines) {
                size_t content_pos = 0;
                const char* label = match_label(line, content_pos);
                if (label == nullptr) {
                    if (current == nullptr) continue;   // 标记前的散文：丢弃
                    if (chunk.empty()) {
                        chunk = line;
                    } else {
                        chunk += '\n';
                        chunk += line;
                    }
                    continue;
                }

                flush();   // 新标记行到此为止，先归档上一段

                if (label == k_label_tool)          current = &sections.tool;
                else if (label == k_label_helper)   current = &sections.helper;
                else if (label == k_label_answer)   current = &sections.answer;
                else                                current = &sections.summary;

                current->found = true;
                chunk = trim(line.substr(content_pos));   // 标签同行余文作为本段开头
            }
            flush();   // 末段收集到输入结尾
        }

        // [工具] 段解析：
        //   1. 空段（纯空白）→ 0 条调用。
        //   2. 整段能被 JSON 解析 → 按 JSON 形态提取，到此为止（形态不产调用即 0 条）。
        //   3. 否则逐行：每行同样先试 JSON；该行不是 JSON → “名称 参数”文本兜底。
        std::vector<ToolCall> parse_tool_segment(const std::string& segment) {
            std::vector<ToolCall> calls;
            const std::string whole = trim(segment);
            if (whole.empty()) return calls;

            json parsed = json::parse(whole, nullptr, false);   // 非抛模式
            if (!parsed.is_discarded()) {
                collect_calls(parsed, calls);
                return calls;
            }

            for (const std::string& line : split_lines(whole)) {
                const std::string one = trim(line);
                if (one.empty()) continue;

                json parsed_line = json::parse(one, nullptr, false);
                if (!parsed_line.is_discarded()) {
                    collect_calls(parsed_line, calls);
                    continue;
                }

                // 文本兜底：第一个空白前是名称，其后到行尾全部是参数原文
                size_t split = 0;
                while (split < one.size() && !is_space(one[split])) ++split;
                ToolCall call;
                call.name = one.substr(0, split);
                if (split < one.size()) {
                    call.args_json = trim(one.substr(split));
                }
                if (call.args_json.empty()) call.args_json = "{}";
                calls.push_back(std::move(call));
            }
            return calls;
        }

    }  // namespace

    AgentOutput parse_output(const std::string& raw) noexcept {
        try {
            AgentOutput out;
            out.raw = raw;

            // 第 1 步：标记协议（为主）
            Sections sections;
            scan_markers(split_lines(strip_bom(raw)), sections);
            const bool any_marker = sections.tool.found || sections.helper.found ||
                                    sections.answer.found || sections.summary.found;
            if (any_marker) {
                out.ok = true;
                out.tool_calls = parse_tool_segment(sections.tool.text);
                out.helper_request = trim(sections.helper.text);
                out.answer = trim(sections.answer.text);
                out.summary = trim(sections.summary.text);
                return out;
            }

            // 第 2 步：整体 JSON 封底（{}、纯数组、纯字符串、纯数字都在这里被拒）
            const json parsed = json::parse(strip_bom(raw), nullptr, false);
            if (!parsed.is_discarded() && accept_json(parsed)) {
                out.ok = true;
                if (parsed.contains("tool")) {
                    collect_calls(parsed.at("tool"), out.tool_calls);
                }
                if (parsed.contains("helper")) out.helper_request = text_of(parsed.at("helper"));
                if (parsed.contains("answer")) out.answer = text_of(parsed.at("answer"));
                if (parsed.contains("summary")) out.summary = text_of(parsed.at("summary"));
                return out;
            }

            // 第 3 步：两套协议皆失败 → ok=false，调用方按空输出继续轮转
            out.ok = false;
            return out;
        } catch (...) {
            // 全路径收敛：任何异常（内存、JSON 序列化等）都转成失败结果，不向外抛
            AgentOutput failed;
            failed.ok = false;
            try {
                failed.raw = raw;
            } catch (...) {
            }
            return failed;
        }
    }

}
