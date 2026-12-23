/// @file agent_registry.h
/// @brief runtime::registry 之上的定义、工具与子代理登记及已注册过滤

#pragma once

#include <string>
#include <vector>

#include "AI/agent/agent_config.h"
#include "runtime/registry/registry.hpp"

namespace AI::agent {

class agent_registry {
public:
  static constexpr const char* kDefinitionPrefix = "agent.def.";
  static constexpr const char* kToolPrefix = "agent.tool.";
  static constexpr const char* kSubagentPrefix = "agent.subagent.";
  explicit agent_registry(
      runtime::registry::KeyValueRegistry& store = runtime::registry::registry("ai.agent"));

  mylib::result<void, mylib::error_code> register_definition(
      const agent_definition& def, bool overwrite = false);
  mylib::result<agent_definition, mylib::error_code> get_definition(
      const std::string& name) const;
  bool has_definition(const std::string& name) const;
  bool remove_definition(const std::string& name);
  std::vector<std::string> list_definitions() const;

  mylib::result<void, mylib::error_code> register_tool(
      const tool_definition& tool, bool overwrite = false);
  mylib::result<tool_definition, mylib::error_code> get_tool(const std::string& name) const;
  std::vector<std::string> list_tools() const;

  mylib::result<void, mylib::error_code> register_subagent(
      const subagent_definition& sub, bool overwrite = false);
  mylib::result<subagent_definition, mylib::error_code> get_subagent(
      const std::string& name) const;
  std::vector<std::string> list_subagents() const;
private:
  runtime::registry::KeyValueRegistry& store_;
};

} // namespace AI::agent
