/// @file agent_capability.cpp
/// @brief 能力/执行策略校验与受限写入预算计数实现

#include "AI/agent/agent_capability.h"

#include <algorithm>

namespace AI::agent {
namespace {

bool contains(const std::vector<std::string>& items, const std::string& value) {
  return std::find(items.begin(), items.end(), value) != items.end();
}

bool is_declared_target(const agent_definition& def, const std::string& name) {
  if (name.empty() || name == def.name) return true;
  for (const auto& tool : def.tools) {
    if (tool.name == name && tool.enabled) return true;
  }
  for (const auto& sub : def.subagents) {
    if (sub.name == name && sub.enabled) return true;
  }
  return false;
}

capability_decision make_decision(const capability_request& req,
                                  const execution_policy& policy,
                                  capability_check status,
                                  const std::string& reason,
                                  std::size_t remaining) {
  capability_decision decision;
  decision.status = status;
  decision.reason = reason;
  decision.effective_policy = policy;
  decision.remaining_write_budget = remaining;
  (void)req;
  return decision;
}

} // namespace

capability_gate::capability_gate(agent_definition def) : definition_(std::move(def)) {}

capability_decision capability_gate::evaluate(const capability_request& req) const {
  const auto& policy = definition_.execution;
  const std::size_t remaining = (policy.write_budget > used_write_budget_)
      ? (policy.write_budget - used_write_budget_)
      : 0;

  if (!is_declared_target(definition_, req.target_name)) {
    return make_decision(req, policy, capability_check::denied_not_registered,
                         "目标未在当前 agent 定义中登记或已停用: " + req.target_name, remaining);
  }
  for (const auto& capability : req.required_capabilities) {
    if (!contains(definition_.capabilities, capability)) {
      return make_decision(req, policy, capability_check::denied_missing_capability,
                           "缺少能力: " + capability, remaining);
    }
  }
  for (const auto& permission : req.required_permissions) {
    if (!contains(definition_.permissions, permission)) {
      return make_decision(req, policy, capability_check::denied_missing_permission,
                           "缺少权限: " + permission, remaining);
    }
  }
  if (!req.requires_write) {
    return make_decision(req, policy, capability_check::allowed, "只读校验通过", remaining);
  }

  if (policy.write == write_policy::none || policy.mode == execution_mode::data_only) {
    return make_decision(req, policy, capability_check::denied_write_policy,
                         "当前执行策略禁止写入", remaining);
  }
  if (policy.mode == execution_mode::parent_inline && req.requested_mode == execution_mode::parent_inline &&
      !policy.inline_tool_execution) {
    return make_decision(req, policy, capability_check::denied_write_policy,
                         "父会话内联工具执行未开启", remaining);
  }
  if (policy.write == write_policy::full && policy.approval_required) {
    return make_decision(req, policy, capability_check::denied_approval_required,
                         "完整写入策略需宿主审批", remaining);
  }
  if (policy.write == write_policy::restricted) {
    const std::size_t cost = req.write_cost > 0 ? req.write_cost : 1;
    if (remaining < cost) {
      return make_decision(req, policy, capability_check::denied_write_budget_exhausted,
                           "受限写入预算耗尽，剩余 " + std::to_string(remaining) +
                               "，需要 " + std::to_string(cost), remaining);
    }
  }
  return make_decision(req, policy, capability_check::allowed, "写入校验通过", remaining);
}

capability_decision capability_gate::consume(const capability_request& req) {
  auto decision = evaluate(req);
  if (decision.status != capability_check::allowed) return decision;
  if (req.requires_write && definition_.execution.write == write_policy::restricted &&
      req.write_cost > 0) {
    const std::size_t cost = std::min(req.write_cost,
                                      definition_.execution.write_budget - used_write_budget_);
    used_write_budget_ += cost;
    decision.remaining_write_budget = definition_.execution.write_budget - used_write_budget_;
  }
  return decision;
}

void capability_gate::reset_budget() {
  used_write_budget_ = 0;
}

const agent_definition& capability_gate::definition() const noexcept {
  return definition_;
}

} // namespace AI::agent
