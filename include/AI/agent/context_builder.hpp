#pragma once
// 上下文装配器
// 把预设（人设 / 规则 / 示例）、单轮输入字段与可用工具文档拼成一份送模型的上下文串。
//
// 设计要点：
//   1. 本模块只做字符串拼接，不读文件、不做 IO、不打日志，同一输入两次渲染逐字节相等。
//   2. 本模块不出现任何 JSON 类型。脚本工具的 call_word 是无序容器，
//      其文本化由 tool_bridge 负责转换成这里的中立结构 ToolDoc，
//      渲染侧再按工具名字典序重排，从而与遍历序无关。
//   3. 字段为空时保留标签行（显式空占位），不整段省略。

#include "preset.hpp"

#include <string>
#include <vector>

namespace AI::agent {

    /// 工具文档（中立结构：不含任何 JSON 类型，全部为渲染好的纯文本）
    ///
    /// 由上层把脚本工具的 call_word 与内嵌工具描述转换而来；
    /// 本结构只承载纯文本，因此渲染结果不受任何容器的遍历序影响。
    struct ToolDoc {
        std::string name;            ///< 工具名（渲染时按此字典序升序排序，保证确定性）
        std::string description;     ///< 功能描述
        std::string parameters_text; ///< 参数说明的纯文本（由上层从 call_word.parameters 转好；
                                     ///< 例如每行一个 "参数名 (类型) 描述"）
    };

    /// 一代智能体的单轮输入字段
    ///
    /// 八个字段各自对应【输入字段】段里的一行标签；空串表示该轮没有该信息，
    /// 但仍渲染标签行（显式空占位），让模型看到字段存在且为空。
    struct AgentInput {
        std::string user_profile;    ///< [用户画像] 精简画像
        std::string user_intent;     ///< [用户意图] 焦点窗口、剪贴板、时间等
        std::string screen_content;  ///< [屏幕内容] 截图说明或 OCR 文本；图像本身走多模态 part，不进这里
        std::string task_list;       ///< [任务列表] 任务及状态
        std::string user_message;    ///< [用户输入] 用户消息（可空，允许用户静默）
        std::string memory;          ///< [记忆] 上轮摘要（最近一条非空摘要）
        std::string tool_results;    ///< [工具结果] 本流转工具块结果原文（框架内部子段）
        std::string helper_reply;    ///< [外援回复] 最近一次外援回复原文（框架内部子段）
    };

    /// 渲染【可用工具】段：按 ToolDoc::name 字典序升序排序后逐条输出（确定性要求）
    ///
    /// 条目格式：工具名 / 描述 / 参数说明三行，条目之间空一行。
    /// tools 为空时返回明确占位文本，不留空白段。
    std::string render_tools(const std::vector<ToolDoc>& tools);

    /// 渲染完整上下文
    ///
    /// 段落顺序固定：人设 → 规则 → 【输入字段】 → 【输出字段】 → 【可用工具】 → 【示例】；
    /// 段与段之间一个空行，返回值以单个换行结尾。
    std::string render_context(const Preset& preset,
                               const AgentInput& input,
                               const std::vector<ToolDoc>& tools);

}
