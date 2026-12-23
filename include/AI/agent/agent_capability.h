/// @file agent_capability.h
/// @brief 能力与执行策略校验、写入预算门控（纯判定与计数，不执行写入）

#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "AI/agent/agent_config.h"

namespace AI::agent {

enum class capability_check {
  allowed, denied_missing_capability, denied_missing_permission,
  denied_write_policy, denied_write_budget_exhausted,
  denied_approval_required, denied_not_registered
};

struct capability_request {
  std::string target_name;
  std::vector<std::string> required_permissions;
  std::vector<std::string> required_capabilities;
  bool requires_write = false;
  std::size_t write_cost = 1;
  execution_mode requested_mode = execution_mode::data_only;
};

struct capability_decision {
  capability_check status = capability_check::allowed;
  std::string reason;
  execution_policy effective_policy;
  std::size_t remaining_write_budget = 0;
};

class capability_gate {
public:
  explicit capability_gate(agent_definition def);
  capability_decision evaluate(const capability_request& req) const;
  capability_decision consume(const capability_request& req);
  void reset_budget();
  const agent_definition& definition() const noexcept;
private:
  agent_definition definition_;
  std::size_t used_write_budget_ = 0;
};

} // namespace AI::agent
