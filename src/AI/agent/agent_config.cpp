/// @file agent_config.cpp
/// @brief agent_definition 的 JSON 解析、校验与序列化实现

#include "AI/agent/agent_config.h"

#include <cmath>
#include <stdexcept>
#include <utility>

#include "file/file.hpp"

namespace AI::agent {
namespace {

struct config_error {
  mylib::error_code code;
  std::string message;
};

[[noreturn]] void fail(mylib::error_code code, const std::string& message) {
  throw config_error{code, message};
}

const parser::json::json_value& field(const parser::json::json_value& obj,
                                      const std::string& key) {
  return obj[key];
}

std::string require_string(const parser::json::json_value& obj, const std::string& key,
                           bool required) {
  const auto& v = field(obj, key);
  if (v.is_null()) {
    if (required) fail(mylib::error_code::invalid_argument, "缺少必填字段: " + key);
    return {};
  }
  if (!v.is_string()) {
    fail(mylib::error_code::invalid_argument, "字段类型错误，应为字符串: " + key);
  }
  return v.as_string();
}

bool optional_bool(const parser::json::json_value& obj, const std::string& key, bool fallback) {
  const auto& v = field(obj, key);
  if (v.is_null()) return fallback;
  if (!v.is_boolean()) {
    fail(mylib::error_code::invalid_argument, "字段类型错误，应为布尔值: " + key);
  }
  return v.as_bool();
}

int optional_int(const parser::json::json_value& obj, const std::string& key, int fallback) {
  const auto& v = field(obj, key);
  if (v.is_null()) return fallback;
  if (!v.is_number()) {
    fail(mylib::error_code::invalid_argument, "字段类型错误，应为整数: " + key);
  }
  const double raw = v.as_number();
  if (!std::isfinite(raw) || raw != std::floor(raw)) {
    fail(mylib::error_code::invalid_argument, "字段不是整数: " + key);
  }
  return static_cast<int>(raw);
}

std::size_t optional_size(const parser::json::json_value& obj, const std::string& key,
                          std::size_t fallback) {
  const int raw = optional_int(obj, key, static_cast<int>(fallback));
  if (raw < 0) fail(mylib::error_code::invalid_argument, "字段不能为负数: " + key);
  return static_cast<std::size_t>(raw);
}

std::vector<std::string> optional_string_array(const parser::json::json_value& obj,
                                               const std::string& key) {
  std::vector<std::string> out;
  const auto& v = field(obj, key);
  if (v.is_null()) return out;
  if (!v.is_array()) {
    fail(mylib::error_code::invalid_argument, "字段类型错误，应为字符串数组: " + key);
  }
  for (const auto& item : v.as_array()) {
    if (!item.is_string()) {
      fail(mylib::error_code::invalid_argument, "数组元素应为字符串: " + key);
    }
    out.push_back(item.as_string());
  }
  return out;
}

execution_mode parse_mode(const std::string& text, const std::string& key) {
  if (text == "parent_inline") return execution_mode::parent_inline;
  if (text == "child_delegated") return execution_mode::child_delegated;
  if (text == "data_only") return execution_mode::data_only;
  fail(mylib::error_code::invalid_argument, "未知的 execution.mode 取值: " + key + "=" + text);
}

write_policy parse_write_policy(const std::string& text, const std::string& key) {
  if (text == "none") return write_policy::none;
  if (text == "restricted") return write_policy::restricted;
  if (text == "full") return write_policy::full;
  fail(mylib::error_code::invalid_argument, "未知的 write_policy 取值: " + key + "=" + text);
}

const char* to_string(execution_mode mode) {
  switch (mode) {
    case execution_mode::parent_inline:  return "parent_inline";
    case execution_mode::child_delegated: return "child_delegated";
    case execution_mode::data_only:      return "data_only";
  }
  return "data_only";
}

const char* to_string(write_policy policy) {
  switch (policy) {
    case write_policy::none:       return "none";
    case write_policy::restricted: return "restricted";
    case write_policy::full:       return "full";
  }
  return "none";
}

parser::json::json_value string_array_json(const std::vector<std::string>& items) {
  parser::json::json_value::array_type arr;
  arr.reserve(items.size());
  for (const auto& item : items) arr.emplace_back(item);
  return parser::json::json_value(std::move(arr));
}

execution_policy parse_execution(const parser::json::json_value& root) {
  execution_policy policy;
  const auto& exec = field(root, "execution");
  if (exec.is_null()) return policy;
  if (!exec.is_object()) {
    fail(mylib::error_code::invalid_argument, "execution 应为对象");
  }
  const auto mode_text = require_string(exec, "mode", false);
  const auto write_text = require_string(exec, "write_policy", false);
  if (!mode_text.empty()) policy.mode = parse_mode(mode_text, "execution.mode");
  if (!write_text.empty()) policy.write = parse_write_policy(write_text, "execution.write_policy");
  policy.write_budget = optional_size(exec, "write_budget", 0);
  policy.approval_required = optional_bool(exec, "approval_required", true);
  policy.inline_tool_execution = optional_bool(exec, "inline_tool_execution", false);
  return policy;
}

parser::json::json_value to_json(const execution_policy& policy) {
  parser::json::json_value::object_type obj;
  obj["mode"] = parser::json::json_value(to_string(policy.mode));
  obj["write_policy"] = parser::json::json_value(to_string(policy.write));
  obj["write_budget"] = parser::json::json_value(static_cast<int>(policy.write_budget));
  obj["approval_required"] = parser::json::json_value(policy.approval_required);
  obj["inline_tool_execution"] = parser::json::json_value(policy.inline_tool_execution);
  return parser::json::json_value(std::move(obj));
}

tool_definition parse_tool(const parser::json::json_value& item) {
  if (!item.is_object()) fail(mylib::error_code::invalid_argument, "tools 元素应为对象");
  tool_definition tool;
  tool.name = require_string(item, "name", true);
  if (tool.name.empty()) fail(mylib::error_code::invalid_argument, "工具 name 不能为空");
  tool.description = require_string(item, "description", false);
  tool.parameters_schema = require_string(item, "parameters_schema", false);
  tool.required_permissions = optional_string_array(item, "required_permissions");
  const auto mode_text = require_string(item, "execution", false);
  if (!mode_text.empty()) tool.execution = parse_mode(mode_text, "tools[].execution");
  tool.enabled = optional_bool(item, "enabled", true);
  return tool;
}

parser::json::json_value to_json(const tool_definition& tool) {
  parser::json::json_value::object_type obj;
  obj["name"] = parser::json::json_value(tool.name);
  obj["description"] = parser::json::json_value(tool.description);
  obj["parameters_schema"] = parser::json::json_value(tool.parameters_schema);
  obj["required_permissions"] = string_array_json(tool.required_permissions);
  obj["execution"] = parser::json::json_value(to_string(tool.execution));
  obj["enabled"] = parser::json::json_value(tool.enabled);
  return parser::json::json_value(std::move(obj));
}

subagent_definition parse_subagent(const parser::json::json_value& item) {
  if (!item.is_object()) fail(mylib::error_code::invalid_argument, "subagents 元素应为对象");
  subagent_definition sub;
  sub.name = require_string(item, "name", true);
  if (sub.name.empty()) fail(mylib::error_code::invalid_argument, "子代理 name 不能为空");
  sub.description = require_string(item, "description", false);
  sub.invoke_when = require_string(item, "invoke_when", false);
  sub.required_capabilities = optional_string_array(item, "required_capabilities");
  const auto mode_text = require_string(item, "execution", false);
  const auto write_text = require_string(item, "write_policy", false);
  if (!mode_text.empty()) sub.execution = parse_mode(mode_text, "subagents[].execution");
  if (!write_text.empty()) sub.write = parse_write_policy(write_text, "subagents[].write_policy");
  sub.enabled = optional_bool(item, "enabled", true);
  return sub;
}

parser::json::json_value to_json(const subagent_definition& sub) {
  parser::json::json_value::object_type obj;
  obj["name"] = parser::json::json_value(sub.name);
  obj["description"] = parser::json::json_value(sub.description);
  obj["invoke_when"] = parser::json::json_value(sub.invoke_when);
  obj["required_capabilities"] = string_array_json(sub.required_capabilities);
  obj["execution"] = parser::json::json_value(to_string(sub.execution));
  obj["write_policy"] = parser::json::json_value(to_string(sub.write));
  obj["enabled"] = parser::json::json_value(sub.enabled);
  return parser::json::json_value(std::move(obj));
}

} // namespace

mylib::result<agent_definition, mylib::error_code> parse_agent_definition(
    const parser::json::json_value& root) noexcept {
  try {
    if (!root.is_object()) {
      return mylib::result<agent_definition, mylib::error_code>::failure(
          mylib::error_code::invalid_argument, "agent 定义根节点应为 JSON 对象");
    }
    agent_definition def;
    def.schema_version = optional_int(root, "schema_version", 1);
    if (def.schema_version != 1) {
      return mylib::result<agent_definition, mylib::error_code>::failure(
          mylib::error_code::unsupported, "不支持的 schema_version: " +
              std::to_string(def.schema_version));
    }
    def.name = require_string(root, "name", true);
    if (def.name.empty()) {
      return mylib::result<agent_definition, mylib::error_code>::failure(
          mylib::error_code::invalid_argument, "name 不能为空");
    }
    def.persona = require_string(root, "persona", false);
    def.default_model = require_string(root, "default_model", false);
    def.permissions = optional_string_array(root, "permissions");
    def.capabilities = optional_string_array(root, "capabilities");
    def.execution = parse_execution(root);

    const auto& tools = field(root, "tools");
    if (!tools.is_null()) {
      if (!tools.is_array()) {
        return mylib::result<agent_definition, mylib::error_code>::failure(
            mylib::error_code::invalid_argument, "tools 应为数组");
      }
      for (const auto& item : tools.as_array()) def.tools.push_back(parse_tool(item));
    }

    const auto& subagents = field(root, "subagents");
    if (!subagents.is_null()) {
      if (!subagents.is_array()) {
        return mylib::result<agent_definition, mylib::error_code>::failure(
            mylib::error_code::invalid_argument, "subagents 应为数组");
      }
      for (const auto& item : subagents.as_array()) def.subagents.push_back(parse_subagent(item));
    }
    return mylib::result<agent_definition, mylib::error_code>::success(std::move(def));
  } catch (const config_error& e) {
    return mylib::result<agent_definition, mylib::error_code>::failure(e.code, e.message);
  } catch (const std::exception& e) {
    return mylib::result<agent_definition, mylib::error_code>::failure(
        mylib::error_code::parse_error, e.what());
  } catch (...) {
    return mylib::result<agent_definition, mylib::error_code>::failure(
        mylib::error_code::parse_error, "未知的 JSON 解析异常");
  }
}

mylib::result<agent_definition, mylib::error_code> load_agent_definition(
    const std::filesystem::path& path) noexcept {
  try {
    const auto text = file::read_text(path);
    if (!text.ok()) {
      return mylib::result<agent_definition, mylib::error_code>::failure(
          mylib::error_code::io_error, text.error_string());
    }
    const auto root = parser::json::json_value::parse(text.value());
    return parse_agent_definition(root);
  } catch (const std::exception& e) {
    return mylib::result<agent_definition, mylib::error_code>::failure(
        mylib::error_code::parse_error, e.what());
  } catch (...) {
    return mylib::result<agent_definition, mylib::error_code>::failure(
        mylib::error_code::parse_error, "未知的 JSON 解析异常");
  }
}

parser::json::json_value to_json(const agent_definition& def) {
  parser::json::json_value::object_type obj;
  obj["schema_version"] = parser::json::json_value(def.schema_version);
  obj["name"] = parser::json::json_value(def.name);
  obj["persona"] = parser::json::json_value(def.persona);
  obj["default_model"] = parser::json::json_value(def.default_model);
  obj["permissions"] = string_array_json(def.permissions);
  obj["capabilities"] = string_array_json(def.capabilities);
  obj["execution"] = to_json(def.execution);

  parser::json::json_value::array_type tools;
  tools.reserve(def.tools.size());
  for (const auto& tool : def.tools) tools.push_back(to_json(tool));
  obj["tools"] = parser::json::json_value(std::move(tools));

  parser::json::json_value::array_type subagents;
  subagents.reserve(def.subagents.size());
  for (const auto& sub : def.subagents) subagents.push_back(to_json(sub));
  obj["subagents"] = parser::json::json_value(std::move(subagents));

  return parser::json::json_value(std::move(obj));
}

} // namespace AI::agent
