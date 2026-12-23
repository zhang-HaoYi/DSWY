// test_ai_agent_config.cpp
// 覆盖 parse_agent_definition / load_agent_definition / to_json / default_agent_json
#include "debug/test.hpp"
#include "AI/agent/agent_config.h"
#include "file/file.hpp"
#include "parser/json/json_value.h"
#include <filesystem>
#include <string>

namespace {

using parser::json::json_value;

std::filesystem::path sample_path() {
    return std::filesystem::path("res/AI/agent/default_agent.json");
}

} // namespace

DEBUG_TEST(ai_agent_config, minimal_defaults) {
    const auto root = json_value::parse(R"({"name":"minimal"})");
    const auto parsed = AI::agent::parse_agent_definition(root);
    DEBUG_ASSERT_TRUE(parsed.ok());
    const auto& def = parsed.value();
    DEBUG_ASSERT_EQ(def.schema_version, 1);
    DEBUG_ASSERT_STREQ(def.name.c_str(), "minimal");
    DEBUG_ASSERT_TRUE(def.persona.empty());
    DEBUG_ASSERT_TRUE(def.default_model.empty());
    DEBUG_ASSERT_TRUE(def.permissions.empty());
    DEBUG_ASSERT_TRUE(def.capabilities.empty());
    DEBUG_ASSERT_TRUE(def.tools.empty());
    DEBUG_ASSERT_TRUE(def.subagents.empty());
    DEBUG_ASSERT_TRUE(def.execution.mode == AI::agent::execution_mode::data_only);
    DEBUG_ASSERT_TRUE(def.execution.write == AI::agent::write_policy::none);
    DEBUG_ASSERT_EQ(def.execution.write_budget, static_cast<std::size_t>(0));
    DEBUG_ASSERT_TRUE(def.execution.approval_required);
    DEBUG_ASSERT_FALSE(def.execution.inline_tool_execution);
}

DEBUG_TEST(ai_agent_config, full_fields) {
    const auto root = json_value::parse(R"({
      "schema_version": 1,
      "name": "full_agent",
      "persona": "persona text",
      "default_model": "alias_01",
      "permissions": ["read", "write"],
      "capabilities": ["context.assembly", "restricted.write"],
      "execution": {
        "mode": "parent_inline",
        "write_policy": "restricted",
        "write_budget": 3,
        "approval_required": false,
        "inline_tool_execution": true
      },
      "tools": [{
        "name": "tool_a", "description": "desc", "parameters_schema": "{}",
        "required_permissions": ["read"], "execution": "parent_inline", "enabled": true
      }],
      "subagents": [{
        "name": "sub_b", "description": "sub desc", "invoke_when": "when needed",
        "required_capabilities": ["context.assembly"], "execution": "child_delegated",
        "write_policy": "restricted", "enabled": false
      }]
    })");
    const auto parsed = AI::agent::parse_agent_definition(root);
    DEBUG_ASSERT_TRUE(parsed.ok());
    const auto& def = parsed.value();
    DEBUG_ASSERT_STREQ(def.persona.c_str(), "persona text");
    DEBUG_ASSERT_STREQ(def.default_model.c_str(), "alias_01");
    DEBUG_ASSERT_EQ(def.permissions.size(), static_cast<std::size_t>(2));
    DEBUG_ASSERT_EQ(def.capabilities.size(), static_cast<std::size_t>(2));
    DEBUG_ASSERT_TRUE(def.execution.mode == AI::agent::execution_mode::parent_inline);
    DEBUG_ASSERT_TRUE(def.execution.write == AI::agent::write_policy::restricted);
    DEBUG_ASSERT_EQ(def.execution.write_budget, static_cast<std::size_t>(3));
    DEBUG_ASSERT_FALSE(def.execution.approval_required);
    DEBUG_ASSERT_TRUE(def.execution.inline_tool_execution);
    DEBUG_ASSERT_EQ(def.tools.size(), static_cast<std::size_t>(1));
    DEBUG_ASSERT_STREQ(def.tools[0].name.c_str(), "tool_a");
    DEBUG_ASSERT_STREQ(def.tools[0].parameters_schema.c_str(), "{}");
    DEBUG_ASSERT_EQ(def.tools[0].required_permissions.size(), static_cast<std::size_t>(1));
    DEBUG_ASSERT_EQ(def.subagents.size(), static_cast<std::size_t>(1));
    DEBUG_ASSERT_STREQ(def.subagents[0].invoke_when.c_str(), "when needed");
    DEBUG_ASSERT_TRUE(def.subagents[0].write == AI::agent::write_policy::restricted);
    DEBUG_ASSERT_FALSE(def.subagents[0].enabled);
}

DEBUG_TEST(ai_agent_config, invalid_inputs) {
    DEBUG_ASSERT_FALSE(AI::agent::parse_agent_definition(json_value(std::string("text"))).ok());
    DEBUG_ASSERT_FALSE(AI::agent::parse_agent_definition(json_value::parse(R"({})")).ok());
    DEBUG_ASSERT_FALSE(AI::agent::parse_agent_definition(
        json_value::parse(R"({"name":"x","schema_version":2})")).ok());
    DEBUG_ASSERT_FALSE(AI::agent::parse_agent_definition(
        json_value::parse(R"({"name":"x","execution":{"mode":"unknown"}})")).ok());
    DEBUG_ASSERT_FALSE(AI::agent::parse_agent_definition(
        json_value::parse(R"({"name":"x","execution":{"write_policy":"bad"}})")).ok());
    DEBUG_ASSERT_FALSE(AI::agent::parse_agent_definition(
        json_value::parse(R"({"name":"x","execution":{"write_budget":-1}})")).ok());
    DEBUG_ASSERT_FALSE(AI::agent::parse_agent_definition(
        json_value::parse(R"({"name":"x","permissions":"read"})")).ok());
    DEBUG_ASSERT_FALSE(AI::agent::parse_agent_definition(
        json_value::parse(R"({"name":"x","tools":[{}]})")).ok());
    DEBUG_ASSERT_TRUE(AI::agent::load_agent_definition(
        std::filesystem::path("nonexistent_agent_definition_file_12345.json")).error() ==
        mylib::error_code::io_error);
}

DEBUG_TEST(ai_agent_config, to_json_roundtrip) {
    const auto root = json_value::parse(R"({
      "name": "roundtrip", "persona": "p", "default_model": "m",
      "permissions": ["read"], "capabilities": ["cap"],
      "execution": {"mode":"parent_inline","write_policy":"restricted",
                    "write_budget":2,"approval_required":false,"inline_tool_execution":true},
      "tools": [{"name":"t","description":"d","parameters_schema":"{}",
                 "required_permissions":["read"],"execution":"parent_inline","enabled":true}],
      "subagents": [{"name":"s","description":"sd","invoke_when":"iw",
                     "required_capabilities":["cap"],"execution":"child_delegated",
                     "write_policy":"none","enabled":true}]
    })");
    const auto first = AI::agent::parse_agent_definition(root);
    DEBUG_ASSERT_TRUE(first.ok());
    const auto serialized = AI::agent::to_json(first.value()).serialize();
    const auto second = AI::agent::parse_agent_definition(json_value::parse(serialized));
    DEBUG_ASSERT_TRUE(second.ok());
    DEBUG_ASSERT_TRUE(AI::agent::to_json(first.value()) == AI::agent::to_json(second.value()));
}

DEBUG_TEST(ai_agent_config, builtin_matches_sample_file) {
    const auto text = AI::agent::default_agent_json();
    DEBUG_ASSERT_FALSE(text.empty());
    const auto loaded_text = file::read_text(sample_path());
    DEBUG_ASSERT_TRUE(loaded_text.ok());
    DEBUG_ASSERT_STREQ(text.c_str(), loaded_text.value().c_str());
}

DEBUG_TEST(ai_agent_config, load_default_sample_definition) {
    const auto parsed = AI::agent::load_agent_definition(sample_path());
    DEBUG_ASSERT_TRUE(parsed.ok());
    const auto& def = parsed.value();
    DEBUG_ASSERT_EQ(def.schema_version, 1);
    DEBUG_ASSERT_STREQ(def.name.c_str(), "default_parent_inline");
    DEBUG_ASSERT_FALSE(def.persona.empty());
    DEBUG_ASSERT_FALSE(def.default_model.empty());
    DEBUG_ASSERT_FALSE(def.permissions.empty());
    DEBUG_ASSERT_FALSE(def.capabilities.empty());
    DEBUG_ASSERT_TRUE(def.execution.mode == AI::agent::execution_mode::parent_inline);
    DEBUG_ASSERT_TRUE(def.execution.write == AI::agent::write_policy::restricted);
    DEBUG_ASSERT_EQ(def.execution.write_budget, static_cast<std::size_t>(2));
    DEBUG_ASSERT_TRUE(def.execution.inline_tool_execution);
    DEBUG_ASSERT_EQ(def.tools.size(), static_cast<std::size_t>(2));
    DEBUG_ASSERT_EQ(def.subagents.size(), static_cast<std::size_t>(2));
    for (const auto& tool : def.tools) {
        DEBUG_ASSERT_FALSE(tool.name.empty());
        DEBUG_ASSERT_FALSE(tool.parameters_schema.empty());
        DEBUG_ASSERT_FALSE(tool.required_permissions.empty());
    }
    for (const auto& sub : def.subagents) {
        DEBUG_ASSERT_FALSE(sub.name.empty());
        DEBUG_ASSERT_FALSE(sub.invoke_when.empty());
        DEBUG_ASSERT_FALSE(sub.required_capabilities.empty());
    }
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
