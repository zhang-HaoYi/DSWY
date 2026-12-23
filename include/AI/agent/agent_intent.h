/// @file agent_intent.h
/// @brief 后端无关输出意图解析与已注册、权限、策略校验

#pragma once

#include <string>

#include "AI/agent/agent_capability.h"
#include "AI/agent/agent_config.h"
#include "AI/agent/agent_registry.h"
#include "mylib/result.hpp"
#include "parser/json/json_value.h"

namespace AI::agent {

enum class intent_kind { answer, tool_call, subagent_dispatch, summary, empty };
struct agent_intent {
  intent_kind kind = intent_kind::empty;
  std::string content;
  std::string tool_name;
  parser::json::json_value tool_arguments;
  std::string subagent_name;
  std::string invoke_when;
  std::string raw;
};

mylib::result<agent_intent, mylib::error_code> parse_intent(const std::string& raw) noexcept;
mylib::result<void, mylib::error_code> validate_intent(
    const agent_intent& intent, const agent_definition& def,
    const agent_registry& reg, capability_gate& gate);

} // namespace AI::agent
