/// @file agent_context.h
/// @brief 规范化 agent 上下文装配与确定性文本渲染

#pragma once

#include <string>
#include <vector>

#include "AI/agent/agent_config.h"
#include "AI/agent/agent_registry.h"
#include "mylib/result.hpp"

namespace AI::agent {

struct message_entry { std::string role; std::string content; };
struct history_view { std::vector<message_entry> messages; };
struct agent_context {
  std::string system_prompt;
  std::vector<message_entry> messages;
  std::vector<tool_definition> tools;
  std::vector<subagent_definition> subagents;
  std::vector<std::string> omitted_names;
};

mylib::result<agent_context, mylib::error_code> build_context(
    const agent_definition& def, const history_view& history, const agent_registry& reg);
std::string render_agent_context(const agent_context& ctx);

} // namespace AI::agent
