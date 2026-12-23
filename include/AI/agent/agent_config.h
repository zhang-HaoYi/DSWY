/// @file agent_config.h
/// @brief AI::agent 配置数据结构、JSON 解析校验与序列化

#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

#include "mylib/result.hpp"
#include "parser/json/json_value.h"

namespace AI::agent {

enum class execution_mode { parent_inline, child_delegated, data_only };
enum class write_policy { none, restricted, full };

struct execution_policy {
  execution_mode mode = execution_mode::data_only;
  write_policy write = write_policy::none;
  std::size_t write_budget = 0;
  bool approval_required = true;
  bool inline_tool_execution = false;
};

struct tool_definition {
  std::string name;
  std::string description;
  std::string parameters_schema;
  std::vector<std::string> required_permissions;
  execution_mode execution = execution_mode::data_only;
  bool enabled = true;
};

struct subagent_definition {
  std::string name;
  std::string description;
  std::string invoke_when;
  std::vector<std::string> required_capabilities;
  execution_mode execution = execution_mode::data_only;
  write_policy write = write_policy::none;
  bool enabled = true;
};

struct agent_definition {
  int schema_version = 1;
  std::string name;
  std::string persona;
  std::string default_model;
  std::vector<std::string> permissions;
  std::vector<std::string> capabilities;
  execution_policy execution;
  std::vector<tool_definition> tools;
  std::vector<subagent_definition> subagents;
};

mylib::result<agent_definition, mylib::error_code> parse_agent_definition(
    const parser::json::json_value& root) noexcept;
mylib::result<agent_definition, mylib::error_code> load_agent_definition(
    const std::filesystem::path& path) noexcept;
parser::json::json_value to_json(const agent_definition& def);
std::string default_agent_json();

} // namespace AI::agent
