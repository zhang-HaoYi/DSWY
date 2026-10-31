// tests/ai/agent/test_ai_agent_parser.cpp
// 输出字段双协议解析器（output_parser）测试：脏输出矩阵。
//
// 对应 T9 覆盖清单第 2 条（方案 §6 T4 质量门的落地用例）：
//   标记按行切分（空段/乱序/重复标记/多工具调用）；[工具] 单行非法 JSON 时
//   按「名称 参数」文本兜底；JSON 封底收紧（{}、纯数组、纯字符串、纯数字均回退）；
//   两协议皆失败 ok=false；全程不抛异常（parse_output 声明 noexcept）。

#include "agent_test_common.hpp"

#include "AI/agent/output_parser.hpp"

#include <string>

using namespace AI::agent;

// 测试 1：标记协议基本切分（乱序 + 首标记前散文丢弃 + raw 逐字节回存）
DEBUG_TEST(ai_agent_parser, marker_basic_out_of_order) {
    const std::string raw =
        "这是一段模型的开场废话，应被丢弃。\n"
        "[工具]\n"
        "{\"name\":\"sleep\",\"args\":{\"ms\":5}}\n"
        "[回答] 你好呀\n"
        "[外援] 当前状态A|需要帮助B\n"
        "[摘要] 摘要X\n";
    const AgentOutput output = parse_output(raw);

    DEBUG_ASSERT_TRUE(output.ok);
    DEBUG_ASSERT_EQ(output.tool_calls.size(), std::size_t(1));
    DEBUG_ASSERT_EQ(output.tool_calls[0].name, std::string("sleep"));
    DEBUG_ASSERT_EQ(output.tool_calls[0].args_json, std::string("{\"ms\":5}"));
    DEBUG_ASSERT_EQ(output.answer, std::string("你好呀"));
    DEBUG_ASSERT_EQ(output.helper_request, std::string("当前状态A|需要帮助B"));
    DEBUG_ASSERT_EQ(output.summary, std::string("摘要X"));
    DEBUG_ASSERT_EQ(output.raw, raw);
}

// 测试 2：[工具] 段多调用（JSON 数组），顺序即出现顺序；缺 args 时规范形态 "{}"
DEBUG_TEST(ai_agent_parser, tool_segment_multi_calls) {
    const std::string raw =
        "[工具]\n"
        "[{\"name\":\"t1\",\"args\":{\"x\":1}},{\"name\":\"t2\"},{\"name\":\"t3\",\"args\":[1,2]}]\n"
        "[摘要] s\n";
    const AgentOutput output = parse_output(raw);

    DEBUG_ASSERT_TRUE(output.ok);
    DEBUG_ASSERT_EQ(output.tool_calls.size(), std::size_t(3));
    DEBUG_ASSERT_EQ(output.tool_calls[0].name, std::string("t1"));
    DEBUG_ASSERT_EQ(output.tool_calls[0].args_json, std::string("{\"x\":1}"));
    DEBUG_ASSERT_EQ(output.tool_calls[1].name, std::string("t2"));
    DEBUG_ASSERT_EQ(output.tool_calls[1].args_json, std::string("{}"));
    DEBUG_ASSERT_EQ(output.tool_calls[2].name, std::string("t3"));
    DEBUG_ASSERT_EQ(output.tool_calls[2].args_json, std::string("[1,2]"));
}

// 测试 3：[工具] 段单行非法 JSON 时按「名称 参数」文本兜底；JSON 行与文本行混排
DEBUG_TEST(ai_agent_parser, tool_segment_text_fallback) {
    const std::string raw =
        "[工具]\n"
        "sleep 500\n"
        "{\"name\":\"task_list\",\"args\":{\"action\":\"list\"}}\n"
        "bare_tool\n"
        "[摘要] s\n";
    const AgentOutput output = parse_output(raw);

    DEBUG_ASSERT_TRUE(output.ok);
    DEBUG_ASSERT_EQ(output.tool_calls.size(), std::size_t(3));
    DEBUG_ASSERT_EQ(output.tool_calls[0].name, std::string("sleep"));
    DEBUG_ASSERT_EQ(output.tool_calls[0].args_json, std::string("500"));
    DEBUG_ASSERT_EQ(output.tool_calls[1].name, std::string("task_list"));
    DEBUG_ASSERT_EQ(output.tool_calls[1].args_json, std::string("{\"action\":\"list\"}"));
    DEBUG_ASSERT_EQ(output.tool_calls[2].name, std::string("bare_tool"));
    DEBUG_ASSERT_EQ(output.tool_calls[2].args_json, std::string("{}"));
}

// 测试 4：空段 / 重复标记（先到为主、其余以换行追加）/ 同行内容
DEBUG_TEST(ai_agent_parser, empty_segment_and_duplicates) {
    // 空 [工具] 段 → 0 条调用；[摘要] 同行有内容
    const std::string empty_tool =
        "[工具]\n"
        "[摘要] 同行摘要\n";
    const AgentOutput first = parse_output(empty_tool);
    DEBUG_ASSERT_TRUE(first.ok);
    DEBUG_ASSERT_TRUE(first.tool_calls.empty());
    DEBUG_ASSERT_EQ(first.summary, std::string("同行摘要"));

    // 重复标记：首次内容在前，其余追加在后（'\n' 连接）
    const std::string duplicated =
        "[回答] 第一遍\n"
        "[摘要] 摘要一\n"
        "[回答] 第二遍\n"
        "[摘要] 摘要二\n";
    const AgentOutput second = parse_output(duplicated);
    DEBUG_ASSERT_TRUE(second.ok);
    DEBUG_ASSERT_EQ(second.answer, std::string("第一遍\n第二遍"));
    DEBUG_ASSERT_EQ(second.summary, std::string("摘要一\n摘要二"));
}

// 测试 5：输入侧标签不被误认（[工具结果] / [外援回复] ≠ [工具] / [外援]）
DEBUG_TEST(ai_agent_parser, input_labels_not_markers) {
    const std::string raw =
        "[工具结果] 第1轮 sleep: {\"status\":\"success\"}\n"
        "[外援回复] 别人的回复\n"
        "[摘要] 只认摘要\n";
    const AgentOutput output = parse_output(raw);

    DEBUG_ASSERT_TRUE(output.ok);
    DEBUG_ASSERT_TRUE(output.tool_calls.empty());
    DEBUG_ASSERT_TRUE(output.helper_request.empty());
    DEBUG_ASSERT_EQ(output.summary, std::string("只认摘要"));
}

// 测试 6：JSON 封底被接受（object 且至少含一个已知键）
DEBUG_TEST(ai_agent_parser, json_fallback_accepted) {
    const AgentOutput summary_only =
        parse_output("{\"summary\":\"js 摘要\",\"answer\":\"js 回答\"}");
    DEBUG_ASSERT_TRUE(summary_only.ok);
    DEBUG_ASSERT_EQ(summary_only.summary, std::string("js 摘要"));
    DEBUG_ASSERT_EQ(summary_only.answer, std::string("js 回答"));

    const AgentOutput with_tool =
        parse_output("{\"tool\":{\"name\":\"t1\",\"args\":{\"k\":\"v\"}},\"helper\":\"a|b\"}");
    DEBUG_ASSERT_TRUE(with_tool.ok);
    DEBUG_ASSERT_EQ(with_tool.tool_calls.size(), std::size_t(1));
    DEBUG_ASSERT_EQ(with_tool.tool_calls[0].name, std::string("t1"));
    DEBUG_ASSERT_EQ(with_tool.tool_calls[0].args_json, std::string("{\"k\":\"v\"}"));
    DEBUG_ASSERT_EQ(with_tool.helper_request, std::string("a|b"));

    const AgentOutput tool_array = parse_output("{\"tool\":[\"s1\",\"s2\"]}");
    DEBUG_ASSERT_TRUE(tool_array.ok);
    DEBUG_ASSERT_EQ(tool_array.tool_calls.size(), std::size_t(2));
    DEBUG_ASSERT_EQ(tool_array.tool_calls[0].name, std::string("s1"));
    DEBUG_ASSERT_EQ(tool_array.tool_calls[1].args_json, std::string("{}"));
}

// 测试 7：JSON 封底判定收紧：{} / 纯数组 / 纯字符串 / 纯数字 / 未知键均回退失败
DEBUG_TEST(ai_agent_parser, json_fallback_tightened) {
    const char* rejected[] = {
        "{}",
        "[1,2,3]",
        "\"纯字符串\"",
        "42",
        "null",
        "{\"foo\":1}",
        "{不是JSON",
    };
    for (const char* raw : rejected) {
        const AgentOutput output = parse_output(raw);
        DEBUG_ASSERT_FALSE(output.ok);
        DEBUG_ASSERT_TRUE(output.tool_calls.empty());
        DEBUG_ASSERT_TRUE(output.summary.empty());
    }
}

// 测试 8：两协议皆失败 → ok=false，raw 原样回存；空串同样失败
DEBUG_TEST(ai_agent_parser, both_protocols_failed) {
    const std::string garbage = "随便一段没有标记的中文文字，也不是 JSON。";
    const AgentOutput output = parse_output(garbage);
    DEBUG_ASSERT_FALSE(output.ok);
    DEBUG_ASSERT_EQ(output.raw, garbage);

    const AgentOutput empty = parse_output("");
    DEBUG_ASSERT_FALSE(empty.ok);

    const AgentOutput blanks = parse_output("   \n\t \n");
    DEBUG_ASSERT_FALSE(blanks.ok);
}

// 测试 9：BOM 与 CRLF 兼容（首个标记前的 BOM 会剥掉；行尾 \r 不进内容）
DEBUG_TEST(ai_agent_parser, bom_and_crlf) {
    const std::string bom_raw = "\xEF\xBB\xBF[摘要] bom 摘要\r\n[回答] crlf 回答\r\n";
    const AgentOutput output = parse_output(bom_raw);
    DEBUG_ASSERT_TRUE(output.ok);
    DEBUG_ASSERT_EQ(output.summary, std::string("bom 摘要"));
    DEBUG_ASSERT_EQ(output.answer, std::string("crlf 回答"));
}

// 测试 10：脏输出矩阵全程不抛异常（noexcept 契约；异常即用例失败）
namespace {
    // DEBUG_EXPECT_NO_THROW 的宏 lambda 无捕获：脏矩阵遍历收进自由函数再喂给宏
    void parse_whole_dirty_matrix() {
        const char* dirty[] = {
            "",
            " ",
            "\n\n\n",
            "[",
            "[工具]",
            "[工具]\n{",
            "[摘要]",
            "\x01\x02\x03",
            "{\"summary\":",
            "[回答] \xFF\xFE 二进制尾巴",
            "[工具]\n[{\"name\":\"a\"},123,true,null,\"b\"]\n[摘要] 混合数组",
        };
        for (const char* raw : dirty) {
            (void)parse_output(std::string(raw));
        }
    }
}  // namespace

DEBUG_TEST(ai_agent_parser, never_throws_on_dirty_matrix) {
    DEBUG_EXPECT_NO_THROW(parse_whole_dirty_matrix());
}

// 测试入口见 test_ai_agent_main.cpp（多翻译单元共用一个 main）
