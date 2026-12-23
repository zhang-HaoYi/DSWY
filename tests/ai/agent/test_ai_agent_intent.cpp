// test_ai_agent_intent.cpp
// 覆盖 parse_intent / validate_intent、脏输出与权限拒绝
#include "debug/test.hpp"
#include "AI/agent/agent_intent.h"
#include <string>

namespace {

using namespace AI::agent;

agent_definition make_def() {
    agent_definition def;
    def.name = "intent_agent";
    def.permissions = {"read"};
    def.capabilities = {"cap_dispatch"};
    def.execution.mode = execution_mode::parent_inline;
    def.execution.write = write_policy::restricted;
    def.execution.write_budget = 1;
    def.execution.inline_tool_execution = true;

    tool_definition tool;
    tool.name = "read_file";
    tool.required_permissions = {"read"};
    tool.execution = execution_mode::parent_inline;
    def.tools.push_back(tool);
    tool_definition admin_tool;
    admin_tool.name = "admin_tool";
    admin_tool.required_permissions = {"admin"};
    def.tools.push_back(admin_tool);

    subagent_definition sub;
    sub.name = "writer";
    sub.required_capabilities = {"cap_dispatch"};
    sub.execution = execution_mode::child_delegated;
    sub.write = write_policy::restricted;
    def.subagents.push_back(sub);
    subagent_definition no_cap_sub;
    no_cap_sub.name = "no_cap_sub";
    no_cap_sub.required_capabilities = {"cap_missing"};
    def.subagents.push_back(no_cap_sub);
    return def;
}

void register_all(agent_registry& reg, const agent_definition& def) {
    for (const auto& t : def.tools) DEBUG_ASSERT_TRUE(reg.register_tool(t).ok());
    for (const auto& s : def.subagents) DEBUG_ASSERT_TRUE(reg.register_subagent(s).ok());
}

} // namespace

DEBUG_TEST(ai_agent_intent, parse_all_tags) {
    const auto answer = parse_intent("[回答] 这是最终答复");
    DEBUG_ASSERT_TRUE(answer.ok());
    DEBUG_ASSERT_TRUE(answer.value().kind == intent_kind::answer);
    DEBUG_ASSERT_STREQ(answer.value().content.c_str(), "这是最终答复");

    const auto summary = parse_intent("  [摘要] 段落摘要  ");
    DEBUG_ASSERT_TRUE(summary.ok());
    DEBUG_ASSERT_TRUE(summary.value().kind == intent_kind::summary);
    DEBUG_ASSERT_STREQ(summary.value().content.c_str(), "段落摘要");

    const auto tool = parse_intent(R"([工具] {"name":"read_file","arguments":{"path":"a.txt"}})");
    DEBUG_ASSERT_TRUE(tool.ok());
    DEBUG_ASSERT_TRUE(tool.value().kind == intent_kind::tool_call);
    DEBUG_ASSERT_STREQ(tool.value().tool_name.c_str(), "read_file");
    DEBUG_ASSERT_TRUE(tool.value().tool_arguments["path"].as_string() == "a.txt");

    const auto dispatch = parse_intent(R"([分发] {"name":"writer","invoke_when":"需要写入"})");
    DEBUG_ASSERT_TRUE(dispatch.ok());
    DEBUG_ASSERT_TRUE(dispatch.value().kind == intent_kind::subagent_dispatch);
    DEBUG_ASSERT_STREQ(dispatch.value().subagent_name.c_str(), "writer");
    DEBUG_ASSERT_STREQ(dispatch.value().invoke_when.c_str(), "需要写入");

    const auto plain_dispatch = parse_intent("[分发] writer");
    DEBUG_ASSERT_TRUE(plain_dispatch.ok());
    DEBUG_ASSERT_STREQ(plain_dispatch.value().subagent_name.c_str(), "writer");

    const auto blank = parse_intent("  \n\t ");
    DEBUG_ASSERT_TRUE(blank.ok());
    DEBUG_ASSERT_TRUE(blank.value().kind == intent_kind::empty);
}

DEBUG_TEST(ai_agent_intent, dirty_output) {
    DEBUG_ASSERT_TRUE(parse_intent("模型自由发挥的脏输出").error() == mylib::error_code::invalid_argument);
    DEBUG_ASSERT_TRUE(parse_intent("[工具] not-json").error() == mylib::error_code::parse_error);
    DEBUG_ASSERT_TRUE(parse_intent(R"([工具] {"arguments":{}})").error() == mylib::error_code::invalid_argument);
    DEBUG_ASSERT_TRUE(parse_intent("[分发] ").error() == mylib::error_code::invalid_argument);
    DEBUG_ASSERT_TRUE(parse_intent(R"([分发] {"invoke_when":"x"})").error() == mylib::error_code::invalid_argument);
}

DEBUG_TEST(ai_agent_intent, validate_answer_and_summary) {
    runtime::registry::KeyValueRegistry store;
    agent_registry reg(store);
    const auto def = make_def();
    capability_gate gate(def);
    const auto answer = parse_intent("[回答] ok");
    const auto summary = parse_intent("[摘要] ok");
    DEBUG_ASSERT_TRUE(answer.ok() && summary.ok());
    DEBUG_ASSERT_TRUE(validate_intent(answer.value(), def, reg, gate).ok());
    DEBUG_ASSERT_TRUE(validate_intent(summary.value(), def, reg, gate).ok());
    DEBUG_ASSERT_TRUE(validate_intent(parse_intent("").value(), def, reg, gate).ok());
}

DEBUG_TEST(ai_agent_intent, validate_tool_registered_and_permission) {
    runtime::registry::KeyValueRegistry store;
    agent_registry reg(store);
    const auto def = make_def();
    capability_gate gate(def);

    const auto unregistered = parse_intent(R"([工具] {"name":"read_file"})");
    DEBUG_ASSERT_TRUE(unregistered.ok());
    DEBUG_ASSERT_TRUE(validate_intent(unregistered.value(), def, reg, gate).error() == mylib::error_code::not_found);

    register_all(reg, def);
    DEBUG_ASSERT_TRUE(validate_intent(unregistered.value(), def, reg, gate).ok());

    const auto denied = parse_intent(R"([工具] {"name":"admin_tool"})");
    DEBUG_ASSERT_TRUE(denied.ok());
    DEBUG_ASSERT_TRUE(validate_intent(denied.value(), def, reg, gate).error() == mylib::error_code::unavailable);
}

DEBUG_TEST(ai_agent_intent, validate_subagent_and_budget) {
    runtime::registry::KeyValueRegistry store;
    agent_registry reg(store);
    const auto def = make_def();
    capability_gate gate(def);
    const auto dispatch = parse_intent(R"([分发] {"name":"writer"})");
    DEBUG_ASSERT_TRUE(dispatch.ok());
    DEBUG_ASSERT_TRUE(validate_intent(dispatch.value(), def, reg, gate).error() == mylib::error_code::not_found);

    register_all(reg, def);
    const auto first = validate_intent(dispatch.value(), def, reg, gate);
    DEBUG_ASSERT_TRUE(first.ok());
    const auto second = validate_intent(dispatch.value(), def, reg, gate);
    DEBUG_ASSERT_FALSE(second.ok());
    DEBUG_ASSERT_TRUE(second.message().find("预算耗尽") != std::string::npos);

    gate.reset_budget();
    const auto no_cap = parse_intent(R"([分发] {"name":"no_cap_sub"})");
    DEBUG_ASSERT_TRUE(no_cap.ok());
    DEBUG_ASSERT_TRUE(validate_intent(no_cap.value(), def, reg, gate).error() == mylib::error_code::unavailable);
}

DEBUG_TEST(ai_agent_intent, data_only_rejects_dispatch) {
    runtime::registry::KeyValueRegistry store;
    agent_registry reg(store);
    auto def = make_def();
    def.execution.mode = execution_mode::data_only;
    register_all(reg, def);
    capability_gate gate(def);
    const auto dispatch = parse_intent("[分发] writer");
    DEBUG_ASSERT_TRUE(dispatch.ok());
    DEBUG_ASSERT_TRUE(validate_intent(dispatch.value(), def, reg, gate).error() == mylib::error_code::unsupported);
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}