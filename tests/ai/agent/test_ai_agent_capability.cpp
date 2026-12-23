// test_ai_agent_capability.cpp
// 覆盖 capability_gate::evaluate / consume / reset_budget 与 C9 五类决策
#include "debug/test.hpp"
#include "AI/agent/agent_capability.h"
#include <filesystem>
#include <string>

namespace {

using namespace AI::agent;

agent_definition make_parent_inline() {
    agent_definition def;
    def.name = "parent_agent";
    def.permissions = {"read", "write"};
    def.capabilities = {"context.assembly", "restricted.write"};
    def.execution.mode = execution_mode::parent_inline;
    def.execution.write = write_policy::restricted;
    def.execution.write_budget = 2;
    def.execution.approval_required = true;
    def.execution.inline_tool_execution = true;
    tool_definition tool;
    tool.name = "read_file";
    tool.execution = execution_mode::parent_inline;
    def.tools.push_back(tool);
    subagent_definition sub;
    sub.name = "restricted_writer";
    sub.execution = execution_mode::child_delegated;
    sub.write = write_policy::restricted;
    def.subagents.push_back(sub);
    return def;
}

capability_request make_request(const std::string& target, bool requires_write = false) {
    capability_request req;
    req.target_name = target;
    req.requires_write = requires_write;
    req.write_cost = 1;
    req.requested_mode = execution_mode::parent_inline;
    return req;
}

} // namespace

DEBUG_TEST(ai_agent_capability, parent_inline_allowed_and_budget) {
    capability_gate gate(make_parent_inline());
    DEBUG_ASSERT_STREQ(gate.definition().name.c_str(), "parent_agent");

    const auto read_req = make_request("read_file");
    const auto read_decision = gate.evaluate(read_req);
    DEBUG_ASSERT_TRUE(read_decision.status == capability_check::allowed);
    DEBUG_ASSERT_EQ(read_decision.remaining_write_budget, static_cast<std::size_t>(2));
    DEBUG_ASSERT_EQ(gate.consume(read_req).remaining_write_budget, static_cast<std::size_t>(2));

    const auto write_req = make_request("read_file", true);
    const auto first = gate.consume(write_req);
    DEBUG_ASSERT_TRUE(first.status == capability_check::allowed);
    DEBUG_ASSERT_EQ(first.remaining_write_budget, static_cast<std::size_t>(1));
}

DEBUG_TEST(ai_agent_capability, restricted_write_budget_exhausted) {
    capability_gate gate(make_parent_inline());
    auto req = make_request("read_file", true);
    req.write_cost = 2;
    const auto first = gate.consume(req);
    DEBUG_ASSERT_TRUE(first.status == capability_check::allowed);
    DEBUG_ASSERT_EQ(first.remaining_write_budget, static_cast<std::size_t>(0));

    const auto second = gate.evaluate(req);
    DEBUG_ASSERT_TRUE(second.status == capability_check::denied_write_budget_exhausted);
    DEBUG_ASSERT_FALSE(second.reason.empty());
    DEBUG_ASSERT_TRUE(gate.consume(req).status == capability_check::denied_write_budget_exhausted);

    gate.reset_budget();
    DEBUG_ASSERT_TRUE(gate.evaluate(req).status == capability_check::allowed);
    DEBUG_ASSERT_EQ(gate.consume(req).remaining_write_budget, static_cast<std::size_t>(0));
}

DEBUG_TEST(ai_agent_capability, approval_required) {
    auto def = make_parent_inline();
    def.execution.write = write_policy::full;
    def.execution.approval_required = true;
    capability_gate gate(def);
    const auto denied = gate.evaluate(make_request("read_file", true));
    DEBUG_ASSERT_TRUE(denied.status == capability_check::denied_approval_required);

    def.execution.approval_required = false;
    capability_gate open_gate(def);
    DEBUG_ASSERT_TRUE(open_gate.evaluate(make_request("read_file", true)).status ==
                      capability_check::allowed);
}

DEBUG_TEST(ai_agent_capability, missing_capability_and_permission) {
    capability_gate gate(make_parent_inline());
    auto req = make_request("read_file");
    req.required_capabilities = {"context.assembly", "unknown.capability"};
    const auto cap_decision = gate.evaluate(req);
    DEBUG_ASSERT_TRUE(cap_decision.status == capability_check::denied_missing_capability);
    DEBUG_ASSERT_TRUE(gate.consume(req).status == capability_check::denied_missing_capability);

    req.required_capabilities.clear();
    req.required_permissions = {"admin"};
    DEBUG_ASSERT_TRUE(gate.evaluate(req).status == capability_check::denied_missing_permission);
    DEBUG_ASSERT_TRUE(gate.consume(req).status == capability_check::denied_missing_permission);
}

DEBUG_TEST(ai_agent_capability, not_registered) {
    capability_gate gate(make_parent_inline());
    const auto decision = gate.evaluate(make_request("ghost_tool"));
    DEBUG_ASSERT_TRUE(decision.status == capability_check::denied_not_registered);
    DEBUG_ASSERT_FALSE(decision.reason.empty());
    DEBUG_ASSERT_TRUE(gate.consume(make_request("ghost_tool")).status ==
                      capability_check::denied_not_registered);
}

DEBUG_TEST(ai_agent_capability, write_policy_denials) {
    auto def = make_parent_inline();
    def.execution.write = write_policy::none;
    capability_gate none_gate(def);
    DEBUG_ASSERT_TRUE(none_gate.evaluate(make_request("read_file", true)).status ==
                      capability_check::denied_write_policy);

    def.execution.write = write_policy::restricted;
    def.execution.inline_tool_execution = false;
    capability_gate no_inline_gate(def);
    DEBUG_ASSERT_TRUE(no_inline_gate.evaluate(make_request("read_file", true)).status ==
                      capability_check::denied_write_policy);

    def.execution.inline_tool_execution = true;
    def.execution.mode = execution_mode::data_only;
    capability_gate data_gate(def);
    DEBUG_ASSERT_TRUE(data_gate.evaluate(make_request("read_file", true)).status ==
                      capability_check::denied_write_policy);
}

DEBUG_TEST(ai_agent_capability, evaluate_does_not_consume_budget) {
    capability_gate gate(make_parent_inline());
    const auto req = make_request("read_file", true);
    for (int i = 0; i < 5; ++i) {
        const auto decision = gate.evaluate(req);
        DEBUG_ASSERT_TRUE(decision.status == capability_check::allowed);
        DEBUG_ASSERT_EQ(decision.remaining_write_budget, static_cast<std::size_t>(2));
    }
    DEBUG_ASSERT_EQ(gate.consume(req).remaining_write_budget, static_cast<std::size_t>(1));
    DEBUG_ASSERT_TRUE(gate.consume(req).status == capability_check::allowed);
    DEBUG_ASSERT_TRUE(gate.consume(req).status == capability_check::denied_write_budget_exhausted);
    DEBUG_ASSERT_FALSE(std::filesystem::exists("agent_capability_side_effect.txt"));
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}