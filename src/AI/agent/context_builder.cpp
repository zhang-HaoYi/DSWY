#include "AI/agent/context_builder.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace AI::agent {

    namespace {

        // 输入字段的八个标签（顺序即渲染顺序）
        constexpr const char* k_label_user_profile = "[用户画像]";
        constexpr const char* k_label_user_intent = "[用户意图]";
        constexpr const char* k_label_screen_content = "[屏幕内容]";
        constexpr const char* k_label_task_list = "[任务列表]";
        constexpr const char* k_label_user_message = "[用户输入]";
        constexpr const char* k_label_memory = "[记忆]";
        constexpr const char* k_label_tool_results = "[工具结果]";
        constexpr const char* k_label_helper_reply = "[外援回复]";

        // 输出字段的四个标签
        constexpr const char* k_label_tool = "[工具]";
        constexpr const char* k_label_helper = "[外援]";
        constexpr const char* k_label_answer = "[回答]";
        constexpr const char* k_label_summary = "[摘要]";

        // 六个段落标题
        constexpr const char* k_section_persona = "[助手人设]";
        constexpr const char* k_section_rule = "[核心规则]";
        constexpr const char* k_section_input = "【输入字段】";
        constexpr const char* k_section_output = "【输出字段】";
        constexpr const char* k_section_tools = "【可用工具】";
        constexpr const char* k_section_example = "【示例】";

        // 【输出字段】段首说明：四项必须全出现、无值留空（与标题同行）
        constexpr const char* k_output_note = "（四者必须全部出现，无值的留空）";

        // 输出字段的占位说明：渲染侧不填内容，只给出该字段该写什么
        constexpr const char* k_placeholder_tool = "<工具调用，无则留空>";
        constexpr const char* k_placeholder_helper = "<当前状态|所需帮助 格式，无则留空>";
        constexpr const char* k_placeholder_answer = "<回复文本，多数情况留空>";
        constexpr const char* k_placeholder_summary = "<本轮摘要，必填>";

        // 【可用工具】段的空占位
        constexpr const char* k_tools_placeholder = "（无可用工具）";

        // 工具条目的缺项占位
        constexpr const char* k_no_description = "（无描述）";
        constexpr const char* k_no_parameters = "（无参数）";

        // 段落与条目之间的空行分隔符
        constexpr const char* k_blank_line = "\n\n";

        // 去掉正文尾部的换行。
        //
        // 预设正文来自文件，通常自带末尾换行；不裁剪就会在段落分隔处多出一个空行，
        // 破坏「段与段之间恰好一个空行」的约定。只裁尾部换行，正文内部的换行原样保留。
        std::string strip_trailing_newlines(const std::string& text) {
            size_t end = text.size();
            while (end > 0 && (text[end - 1] == '\n' || text[end - 1] == '\r')) {
                --end;
            }
            return text.substr(0, end);
        }

        // 追加一段（标题 + 可选正文）。
        //
        // 段间分隔只在这里落地：缓冲非空就先补一个空行，因此段落顺序完全由调用顺序决定。
        // 正文为空时标题照样写入，形成显式空占位，而不是整段省略。
        void append_section(std::string& out, const std::string& heading, const std::string& body) {
            if (!out.empty()) {
                out += k_blank_line;
            }
            out += heading;
            const std::string trimmed = strip_trailing_newlines(body);
            if (!trimmed.empty()) {
                out += '\n';
                out += trimmed;
            }
        }

        // 追加一行「标签 内容」：内容为空时只写标签，不留行尾空格；
        // 内容里的换行原样保留（工具结果/外援回复可能是多行原文）
        void append_labeled_line(std::string& out, const char* label, const std::string& content) {
            out += label;
            if (!content.empty()) {
                out += ' ';
                out += content;
            }
            out += '\n';
        }

        // 渲染单个工具条目：名称 / 描述 / 参数三要素，缺项给占位，三行恒在
        std::string render_one_tool(const ToolDoc& tool) {
            std::string item;
            item += "工具名: ";
            item += tool.name;
            item += '\n';
            item += "描述: ";
            item += tool.description.empty() ? std::string(k_no_description) : tool.description;
            item += '\n';
            item += "参数: ";
            item += tool.parameters_text.empty() ? std::string(k_no_parameters) : tool.parameters_text;
            return item;
        }

    }  // namespace

    std::string render_tools(const std::vector<ToolDoc>& tools) {
        if (tools.empty()) {
            return k_tools_placeholder;
        }

        // 按 name 字典序升序：这是渲染确定性的唯一来源，与入参容器、调用方遍历序无关。
        // 用稳定排序，同名条目仍保持入参顺序，同名多次出现时结果同样可重现。
        std::vector<const ToolDoc*> sorted;
        sorted.reserve(tools.size());
        for (const ToolDoc& tool : tools) {
            sorted.push_back(&tool);
        }
        std::stable_sort(sorted.begin(), sorted.end(),
                         [](const ToolDoc* lhs, const ToolDoc* rhs) {
                             return lhs->name < rhs->name;
                         });

        std::string out;
        for (size_t i = 0; i < sorted.size(); ++i) {
            if (i != 0) {
                out += k_blank_line;   // 逐条之间空一行，便于模型分辨条目边界
            }
            out += render_one_tool(*sorted[i]);
        }
        return out;
    }

    std::string render_context(const Preset& preset,
                               const AgentInput& input,
                               const std::vector<ToolDoc>& tools) {
        std::string out;
        out.reserve(2048);

        // 第 1 段：助手人设（预设全文；缺失时只剩标题，形成空占位）
        append_section(out, k_section_persona, preset.character_setting);

        // 第 2 段：核心规则
        append_section(out, k_section_rule, preset.rule);

        // 第 3 段：输入字段。八行恒在、顺序固定；
        // [记忆]、[工具结果]、[外援回复] 是三块互不覆盖的子段，每轮同时渲染。
        {
            std::string body;
            append_labeled_line(body, k_label_user_profile, input.user_profile);
            append_labeled_line(body, k_label_user_intent, input.user_intent);
            append_labeled_line(body, k_label_screen_content, input.screen_content);
            append_labeled_line(body, k_label_task_list, input.task_list);
            append_labeled_line(body, k_label_user_message, input.user_message);
            append_labeled_line(body, k_label_memory, input.memory);
            append_labeled_line(body, k_label_tool_results, input.tool_results);
            append_labeled_line(body, k_label_helper_reply, input.helper_reply);
            append_section(out, k_section_input, body);
        }

        // 第 4 段：输出字段。四行恒在；渲染侧不填内容，只给出该字段该写什么。
        // 段首说明与标题同行，形状为「【输出字段】（四者必须全部出现，无值的留空）」。
        {
            std::string heading = k_section_output;
            heading += k_output_note;

            std::string body;
            append_labeled_line(body, k_label_tool, k_placeholder_tool);
            append_labeled_line(body, k_label_helper, k_placeholder_helper);
            append_labeled_line(body, k_label_answer, k_placeholder_answer);
            append_labeled_line(body, k_label_summary, k_placeholder_summary);
            append_section(out, heading, body);
        }

        // 第 5 段：可用工具（render_tools 已保证排序与空占位）
        append_section(out, k_section_tools, render_tools(tools));

        // 第 6 段：示例（预设全文；缺失时只剩标题，形成空占位）
        append_section(out, k_section_example, preset.example);

        out += '\n';   // 全函数统一以单个换行结尾，尾部不再追加空行
        return out;
    }

}
