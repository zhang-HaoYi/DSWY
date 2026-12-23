// test_ai_agent_registry.cpp
// 覆盖 agent_registry 全部方法、前缀隔离、幂等与冲突
#include "debug/test.hpp"
#include "AI/agent/agent_registry.h"
#include "runtime/registry/registry.hpp"
#include <algorithm>
#include <string>

namespace {

using namespace AI::agent;

agent_definition make_def(const std::string& name) {
    agent_definition def;
    def.name = name;
    def.persona = "persona_" + name;
    def.default_model = "model_a";
    def.permissions = {"read"};
    def.capabilities = {"cap_a"};
    def.execution.mode = execution_mode::parent_inline;
    def.execution.write = write_policy::restricted;
    def.execution.write_budget = 4;
    return def;
}

tool_definition make_tool(const std::string& name) {
    tool_definition tool;
    tool.name = name;
    tool.description = "desc_" + name;
    tool.parameters_schema = "{}";
    tool.required_permissions = {"read"};
    tool.execution = execution_mode::parent_inline;
    return tool;
}

subagent_definition make_sub(const std::string& name) {
    subagent_definition sub;
    sub.name = name;
    sub.description = "sub_" + name;
    sub.invoke_when = "invoke_" + name;
    sub.required_capabilities = {"cap_a"};
    sub.execution = execution_mode::child_delegated;
    sub.write = write_policy::none;
    return sub;
}

bool contains(const std::vector<std::string>& items, const std::string& value) {
    return std::find(items.begin(), items.end(), value) != items.end();
}

} // namespace

DEBUG_TEST(ai_agent_registry, definition_crud) {
    runtime::registry::KeyValueRegistry store;
    agent_registry reg(store);
    const auto def = make_def("agent_a");
    DEBUG_ASSERT_TRUE(reg.register_definition(def).ok());
    DEBUG_ASSERT_TRUE(reg.has_definition("agent_a"));
    DEBUG_ASSERT_FALSE(reg.has_definition("agent_b"));
    DEBUG_ASSERT_EQ(reg.list_definitions().size(), static_cast<std::size_t>(1));

    const auto got = reg.get_definition("agent_a");
    DEBUG_ASSERT_TRUE(got.ok());
    DEBUG_ASSERT_STREQ(got.value().name.c_str(), "agent_a");
    DEBUG_ASSERT_STREQ(got.value().persona.c_str(), "persona_agent_a");
    DEBUG_ASSERT_EQ(got.value().execution.write_budget, static_cast<std::size_t>(4));

    DEBUG_ASSERT_TRUE(reg.remove_definition("agent_a"));
    DEBUG_ASSERT_FALSE(reg.remove_definition("agent_a"));
    DEBUG_ASSERT_FALSE(reg.get_definition("agent_a").ok());
}

DEBUG_TEST(ai_agent_registry, conflict_and_overwrite) {
    runtime::registry::KeyValueRegistry store;
    agent_registry reg(store);
    DEBUG_ASSERT_TRUE(reg.register_definition(make_def("same")).ok());
    DEBUG_ASSERT_TRUE(reg.register_definition(make_def("same")).error() == mylib::error_code::already_exists);
    auto updated = make_def("same");
    updated.default_model = "model_b";
    DEBUG_ASSERT_TRUE(reg.register_definition(updated, true).ok());
    DEBUG_ASSERT_STREQ(reg.get_definition("same").value().default_model.c_str(), "model_b");

    DEBUG_ASSERT_TRUE(reg.register_tool(make_tool("t")).ok());
    DEBUG_ASSERT_TRUE(reg.register_tool(make_tool("t")).error() == mylib::error_code::already_exists);
    DEBUG_ASSERT_TRUE(reg.register_tool(make_tool("t"), true).ok());

    DEBUG_ASSERT_TRUE(reg.register_subagent(make_sub("s")).ok());
    DEBUG_ASSERT_TRUE(reg.register_subagent(make_sub("s")).error() == mylib::error_code::already_exists);
    DEBUG_ASSERT_TRUE(reg.register_subagent(make_sub("s"), true).ok());
}

DEBUG_TEST(ai_agent_registry, tool_and_subagent_crud) {
    runtime::registry::KeyValueRegistry store;
    agent_registry reg(store);
    DEBUG_ASSERT_TRUE(reg.register_tool(make_tool("read_file")).ok());
    DEBUG_ASSERT_TRUE(reg.register_tool(make_tool("write_file")).ok());
    DEBUG_ASSERT_TRUE(reg.register_subagent(make_sub("writer")).ok());

    const auto tool = reg.get_tool("read_file");
    DEBUG_ASSERT_TRUE(tool.ok());
    DEBUG_ASSERT_STREQ(tool.value().description.c_str(), "desc_read_file");
    DEBUG_ASSERT_EQ(tool.value().required_permissions.size(), static_cast<std::size_t>(1));
    DEBUG_ASSERT_TRUE(tool.value().execution == execution_mode::parent_inline);

    const auto sub = reg.get_subagent("writer");
    DEBUG_ASSERT_TRUE(sub.ok());
    DEBUG_ASSERT_STREQ(sub.value().invoke_when.c_str(), "invoke_writer");
    DEBUG_ASSERT_EQ(sub.value().required_capabilities.size(), static_cast<std::size_t>(1));

    DEBUG_ASSERT_EQ(reg.list_tools().size(), static_cast<std::size_t>(2));
    DEBUG_ASSERT_EQ(reg.list_subagents().size(), static_cast<std::size_t>(1));
    DEBUG_ASSERT_TRUE(reg.get_tool("missing").error() == mylib::error_code::not_found);
    DEBUG_ASSERT_TRUE(reg.get_subagent("missing").error() == mylib::error_code::not_found);
    DEBUG_ASSERT_TRUE(reg.get_definition("missing").error() == mylib::error_code::not_found);
    DEBUG_ASSERT_FALSE(reg.register_definition(agent_definition{}).ok());
    DEBUG_ASSERT_FALSE(reg.register_tool(tool_definition{}).ok());
    DEBUG_ASSERT_FALSE(reg.register_subagent(subagent_definition{}).ok());
}

DEBUG_TEST(ai_agent_registry, prefix_isolation) {
    runtime::registry::KeyValueRegistry store;
    agent_registry reg(store);
    DEBUG_ASSERT_TRUE(reg.register_definition(make_def("shared")).ok());
    DEBUG_ASSERT_TRUE(reg.register_tool(make_tool("shared")).ok());
    DEBUG_ASSERT_TRUE(reg.register_subagent(make_sub("shared")).ok());
    DEBUG_ASSERT_TRUE(store.set_string("other.tool.shared", "{}").ok());
    DEBUG_ASSERT_TRUE(store.set_string("agent.unknown.shared", "{}").ok());

    DEBUG_ASSERT_TRUE(store.has_key(std::string(agent_registry::kDefinitionPrefix) + "shared"));
    DEBUG_ASSERT_TRUE(store.has_key(std::string(agent_registry::kToolPrefix) + "shared"));
    DEBUG_ASSERT_TRUE(store.has_key(std::string(agent_registry::kSubagentPrefix) + "shared"));
    DEBUG_ASSERT_EQ(reg.list_definitions().size(), static_cast<std::size_t>(1));
    DEBUG_ASSERT_EQ(reg.list_tools().size(), static_cast<std::size_t>(1));
    DEBUG_ASSERT_EQ(reg.list_subagents().size(), static_cast<std::size_t>(1));
    DEBUG_ASSERT_FALSE(contains(reg.list_tools(), "other.tool.shared"));
    DEBUG_ASSERT_TRUE(reg.remove_definition("shared"));
    DEBUG_ASSERT_TRUE(reg.get_tool("shared").ok());
    DEBUG_ASSERT_TRUE(reg.get_subagent("shared").ok());
}

DEBUG_TEST(ai_agent_registry, default_global_store) {
    agent_registry reg;
    const auto def = make_def("default_store_probe");
    if (reg.has_definition(def.name)) {
        DEBUG_ASSERT_TRUE(reg.remove_definition(def.name));
    }
    DEBUG_ASSERT_TRUE(reg.register_definition(def).ok());
    DEBUG_ASSERT_TRUE(reg.get_definition(def.name).ok());
    DEBUG_ASSERT_TRUE(reg.remove_definition(def.name));
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}