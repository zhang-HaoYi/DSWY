// test_ai_agent_context.cpp
// 覆盖 build_context / render_agent_context 与已注册过滤
#include "debug/test.hpp"
#include "AI/agent/agent_context.h"
#include <algorithm>
#include <string>

namespace {

using namespace AI::agent;

bool contains(const std::vector<std::string>& items, const std::string& value) {
    return std::find(items.begin(), items.end(), value) != items.end();
}

} // namespace

DEBUG_TEST(ai_agent_context, build_and_filter) {
    runtime::registry::KeyValueRegistry store;
    agent_registry reg(store);

    agent_definition def;
    def.name = "ctx_agent";
    def.persona = "ctx_persona";
    def.default_model = "ctx_model";
    def.permissions = {"read", "write"};
    def.capabilities = {"cap_ctx"};
    def.execution.mode = execution_mode::parent_inline;
    def.execution.write = write_policy::restricted;
    def.execution.write_budget = 1;

    tool_definition t1;
    t1.name = "registered_tool";
    t1.description = "tool_one";
    tool_definition t2;
    t2.name = "unregistered_tool";
    t2.description = "tool_two";
    tool_definition t3;
    t3.name = "disabled_tool";
    t3.enabled = false;
    def.tools = {t1, t2, t3};

    subagent_definition s1;
    s1.name = "registered_sub";
    s1.invoke_when = "when_ok";
    subagent_definition s2;
    s2.name = "unregistered_sub";
    def.subagents = {s1, s2};

    DEBUG_ASSERT_TRUE(reg.register_tool(t1).ok());
    DEBUG_ASSERT_TRUE(reg.register_subagent(s1).ok());

    history_view history;
    history.messages.push_back({"user", "hello"});
    history.messages.push_back({"assistant", "world"});

    const auto result = build_context(def, history, reg);
    DEBUG_ASSERT_TRUE(result.ok());
    const auto& ctx = result.value();
    DEBUG_ASSERT_TRUE(ctx.system_prompt.find("ctx_persona") != std::string::npos);
    DEBUG_ASSERT_TRUE(ctx.system_prompt.find("ctx_model") != std::string::npos);
    DEBUG_ASSERT_TRUE(ctx.system_prompt.find("parent_inline") != std::string::npos);
    DEBUG_ASSERT_TRUE(ctx.system_prompt.find("restricted") != std::string::npos);
    DEBUG_ASSERT_EQ(ctx.messages.size(), static_cast<std::size_t>(2));
    DEBUG_ASSERT_STREQ(ctx.messages[0].role.c_str(), "user");
    DEBUG_ASSERT_STREQ(ctx.messages[1].content.c_str(), "world");
    DEBUG_ASSERT_EQ(ctx.tools.size(), static_cast<std::size_t>(1));
    DEBUG_ASSERT_STREQ(ctx.tools[0].name.c_str(), "registered_tool");
    DEBUG_ASSERT_EQ(ctx.subagents.size(), static_cast<std::size_t>(1));
    DEBUG_ASSERT_STREQ(ctx.subagents[0].name.c_str(), "registered_sub");
    DEBUG_ASSERT_EQ(ctx.omitted_names.size(), static_cast<std::size_t>(3));
    DEBUG_ASSERT_TRUE(contains(ctx.omitted_names, "unregistered_tool"));
    DEBUG_ASSERT_TRUE(contains(ctx.omitted_names, "disabled_tool"));
    DEBUG_ASSERT_TRUE(contains(ctx.omitted_names, "unregistered_sub"));
}

DEBUG_TEST(ai_agent_context, render_deterministic) {
    runtime::registry::KeyValueRegistry store;
    agent_registry reg(store);
    agent_definition def;
    def.name = "render_agent";
    def.persona = "p";
    tool_definition tool;
    tool.name = "t";
    tool.description = "d";
    tool.required_permissions = {"read"};
    def.tools.push_back(tool);
    subagent_definition sub;
    sub.name = "s";
    sub.description = "sd";
    sub.invoke_when = "iw";
    sub.required_capabilities = {"cap"};
    def.subagents.push_back(sub);
    DEBUG_ASSERT_TRUE(reg.register_tool(tool).ok());
    DEBUG_ASSERT_TRUE(reg.register_subagent(sub).ok());

    history_view history;
    history.messages.push_back({"user", "request"});
    const auto first = build_context(def, history, reg);
    const auto second = build_context(def, history, reg);
    DEBUG_ASSERT_TRUE(first.ok() && second.ok());
    const auto rendered = render_agent_context(first.value());
    DEBUG_ASSERT_STREQ(rendered.c_str(), render_agent_context(second.value()).c_str());
    DEBUG_ASSERT_TRUE(rendered.find("[system]") != std::string::npos);
    DEBUG_ASSERT_TRUE(rendered.find("[history]") != std::string::npos);
    DEBUG_ASSERT_TRUE(rendered.find("[tools]") != std::string::npos);
    DEBUG_ASSERT_TRUE(rendered.find("[subagents]") != std::string::npos);
    DEBUG_ASSERT_TRUE(rendered.find("user: request") != std::string::npos);
    DEBUG_ASSERT_TRUE(rendered.find("- t: d") != std::string::npos);
    DEBUG_ASSERT_TRUE(rendered.find("invoke_when=iw") != std::string::npos);
    DEBUG_ASSERT_TRUE(rendered.find("[omitted]") == std::string::npos);
}

DEBUG_TEST(ai_agent_context, empty_definition_rejected) {
    runtime::registry::KeyValueRegistry store;
    agent_registry reg(store);
    const auto result = build_context(agent_definition{}, history_view{}, reg);
    DEBUG_ASSERT_TRUE(result.error() == mylib::error_code::invalid_argument);
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
