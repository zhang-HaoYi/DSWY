// tests/ai/agent/test_ai_agent_context.cpp
// 上下文装配器（context_builder）测试：渲染确定性、段落顺序、空占位、
// 【记忆】严格等于传入摘要、【可用工具】按名字典序。
//
// 对应 T9 覆盖清单第 1 条（方案 §6 T3/T17 质量门的落地用例）。
// 本文件零 IO、零线程：render_context 是纯字符串拼接，直接构造入参断言。

#include "agent_test_common.hpp"

#include "AI/agent/context_builder.hpp"

#include <string>
#include <vector>

using namespace AI::agent;
using agent_test::contains;
using agent_test::make_preset;

namespace {

    // 段落顺序断言所需的六个标题（顺序即渲染顺序）
    const std::vector<std::string>& section_headings() {
        static const std::vector<std::string> headings = {
            "[助手人设]", "[核心规则]", "【输入字段】", "【输出字段】", "【可用工具】", "【示例】",
        };
        return headings;
    }

    // 取子串位置；未找到返回 std::string::npos（调用方逐个判）
    std::size_t pos_of(const std::string& text, const std::string& needle) {
        return text.find(needle);
    }

    AgentInput sample_input() {
        AgentInput input;
        input.user_profile = "画像：夜猫子";
        input.user_intent = "时间: 固定\n焦点窗口: 编辑器";
        input.screen_content = "一行截图说明";
        input.task_list = "1. [ ] 写测试";
        input.user_message = "帮我看看";
        input.memory = "上一轮摘要甲";
        input.tool_results = "第1轮 sleep: {\"status\":\"success\"}";
        input.helper_reply = "外援回复乙";
        return input;
    }

    std::vector<ToolDoc> sample_tools() {
        std::vector<ToolDoc> tools;
        tools.push_back(ToolDoc{"zeta_tool", "Z 描述", "z 参数"});
        tools.push_back(ToolDoc{"alpha_tool", "A 描述", "a 参数"});
        tools.push_back(ToolDoc{"mid_tool", "M 描述", "m 参数"});
        return tools;
    }

}  // namespace

// 测试 1：同一输入两次 render_context 逐字节相等（无时间戳、无随机序）
DEBUG_TEST(ai_agent_ctx, render_deterministic) {
    const std::string first = render_context(make_preset(), sample_input(), sample_tools());
    const std::string second = render_context(make_preset(), sample_input(), sample_tools());
    DEBUG_ASSERT_EQ(first, second);
    DEBUG_ASSERT_FALSE(first.empty());
}

// 测试 2：段落顺序固定：人设 → 规则 → 【输入字段】 → 【输出字段】 → 【可用工具】 → 【示例】
DEBUG_TEST(ai_agent_ctx, section_order_fixed) {
    const std::string rendered = render_context(make_preset(), sample_input(), sample_tools());
    std::size_t previous = 0;
    bool first = true;
    for (const std::string& heading : section_headings()) {
        const std::size_t position = pos_of(rendered, heading);
        DEBUG_ASSERT_NE(position, std::string::npos);
        if (first) {
            first = false;
        } else {
            // 布尔断言：避免字符串比较对不同位数数值的误判
            DEBUG_ASSERT_TRUE(position > previous);
        }
        previous = position;
    }
}

// 测试 3：缺失字段渲染为空占位而非省略整段（预设三段全空 + 输入字段全空）
DEBUG_TEST(ai_agent_ctx, missing_fields_render_placeholders) {
    const Preset empty_preset;                 // 三段正文全空串
    const AgentInput empty_input;              // 八个输入字段全空串
    const std::string rendered = render_context(empty_preset, empty_input, {});

    // 六个段落标题全部在场（空正文时标题单独成段 = 显式空占位）
    for (const std::string& heading : section_headings()) {
        DEBUG_ASSERT_NE(pos_of(rendered, heading), std::string::npos);
    }

    // 八个输入字段标签行恒在；内容为空时只有标签、不留行尾空格
    const std::vector<std::string> labels = {
        "[用户画像]", "[用户意图]", "[屏幕内容]", "[任务列表]",
        "[用户输入]", "[记忆]",     "[工具结果]", "[外援回复]",
    };
    for (const std::string& label : labels) {
        DEBUG_ASSERT_TRUE(contains(rendered, label + "\n"));
    }

    // 【输出字段】四行恒在并注明「无值则留空」
    DEBUG_ASSERT_TRUE(contains(rendered, "（四者必须全部出现，无值的留空）"));
    DEBUG_ASSERT_TRUE(contains(rendered, "[工具] <工具调用，无则留空>"));
    DEBUG_ASSERT_TRUE(contains(rendered, "[外援] <当前状态|所需帮助 格式，无则留空>"));
    DEBUG_ASSERT_TRUE(contains(rendered, "[回答] <回复文本，多数情况留空>"));
    DEBUG_ASSERT_TRUE(contains(rendered, "[摘要] <本轮摘要，必填>"));

    // 工具清单为空时给明确占位
    DEBUG_ASSERT_TRUE(contains(rendered, "（无可用工具）"));
}

// 测试 4：【记忆】严格等于传入的最近一条非空摘要（整行匹配，不多不少）
DEBUG_TEST(ai_agent_ctx, memory_line_exact) {
    AgentInput input = sample_input();
    input.memory = "摘要内容A";
    const std::string rendered = render_context(make_preset(), input, sample_tools());

    DEBUG_ASSERT_TRUE(contains(rendered, "[记忆] 摘要内容A\n"));

    // 「[记忆] 」标签在渲染串里只出现一次，且其后紧跟的内容就是传入摘要
    std::size_t count = 0;
    for (std::size_t at = rendered.find("[记忆] "); at != std::string::npos;
         at = rendered.find("[记忆] ", at + 1)) {
        ++count;
    }
    DEBUG_ASSERT_EQ(count, std::size_t(1));
}

// 测试 5：【可用工具】按工具名字典序输出，与入参顺序无关
DEBUG_TEST(ai_agent_ctx, tools_sorted_by_name) {
    std::vector<ToolDoc> reversed;
    reversed.push_back(ToolDoc{"zeta_tool", "Z 描述", "z 参数"});
    reversed.push_back(ToolDoc{"mid_tool", "M 描述", "m 参数"});
    reversed.push_back(ToolDoc{"alpha_tool", "A 描述", "a 参数"});

    std::vector<ToolDoc> shuffled = reversed;
    std::swap(shuffled[0], shuffled[1]);

    const std::string rendered_a = render_context(make_preset(), sample_input(), reversed);
    const std::string rendered_b = render_context(make_preset(), sample_input(), shuffled);

    // 入参顺序不同，渲染结果仍逐字节相等
    DEBUG_ASSERT_EQ(rendered_a, rendered_b);

    // 名字典序升序出现
    const std::size_t alpha = rendered_a.find("工具名: alpha_tool");
    const std::size_t mid = rendered_a.find("工具名: mid_tool");
    const std::size_t zeta = rendered_a.find("工具名: zeta_tool");
    DEBUG_ASSERT_NE(alpha, std::string::npos);
    DEBUG_ASSERT_NE(mid, std::string::npos);
    DEBUG_ASSERT_NE(zeta, std::string::npos);
    DEBUG_ASSERT_TRUE(alpha < mid);
    DEBUG_ASSERT_TRUE(mid < zeta);

    // 每个条目三要素齐备（名称 / 描述 / 参数）
    DEBUG_ASSERT_TRUE(contains(rendered_a, "描述: A 描述"));
    DEBUG_ASSERT_TRUE(contains(rendered_a, "参数: a 参数"));
}

// 测试 6：双通道子段（[工具结果] / [外援回复]）与【记忆】同时渲染、互不覆盖
DEBUG_TEST(ai_agent_ctx, dual_channels_coexist) {
    const std::string rendered = render_context(make_preset(), sample_input(), sample_tools());

    const std::size_t memory = pos_of(rendered, "[记忆] 上一轮摘要甲\n");
    const std::size_t tools = pos_of(rendered, "[工具结果] 第1轮 sleep: ");
    const std::size_t helper = pos_of(rendered, "[外援回复] 外援回复乙\n");
    DEBUG_ASSERT_NE(memory, std::string::npos);
    DEBUG_ASSERT_NE(tools, std::string::npos);
    DEBUG_ASSERT_NE(helper, std::string::npos);

    // 三行都落在【输入字段】段内（依次出现、互不顶替）
    const std::size_t input_section = pos_of(rendered, "【输入字段】");
    const std::size_t output_section = pos_of(rendered, "【输出字段】");
    DEBUG_ASSERT_NE(input_section, std::string::npos);
    DEBUG_ASSERT_NE(output_section, std::string::npos);
    DEBUG_ASSERT_TRUE(input_section < memory);
    DEBUG_ASSERT_TRUE(memory < tools);
    DEBUG_ASSERT_TRUE(tools < helper);
    DEBUG_ASSERT_TRUE(helper < output_section);
}

// 测试入口见 test_ai_agent_main.cpp（多翻译单元共用一个 main）
