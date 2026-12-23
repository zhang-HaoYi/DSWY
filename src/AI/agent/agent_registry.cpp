/// @file agent_registry.cpp
/// @brief 基于 runtime::registry 键值表的定义、工具与子代理登记实现

#include "AI/agent/agent_registry.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace AI::agent {
namespace {

const char* to_string(execution_mode mode) {
  switch (mode) {
    case execution_mode::parent_inline:   return "parent_inline";
    case execution_mode::child_delegated: return "child_delegated";
    case execution_mode::data_only:       return "data_only";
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

std::string prefixed(const char* prefix, const std::string& name) {
  return std::string(prefix) + name;
}

mylib::result<void, mylib::error_code> store_json(
    runtime::registry::KeyValueRegistry& store, const std::string& key,
    const parser::json::json_value& value, bool overwrite) {
  if (store.has_key(key) && !overwrite) {
    return mylib::result<void, mylib::error_code>::failure(
        mylib::error_code::already_exists, "键已存在: " + key);
  }
  const auto written = store.set_string(key, value.serialize());
  if (!written.ok()) {
    return mylib::result<void, mylib::error_code>::failure(written.error(), written.message());
  }
  return mylib::result<void, mylib::error_code>::success();
}

template<typename T>
mylib::result<T, mylib::error_code> load_json(
    runtime::registry::KeyValueRegistry& store, const std::string& key,
    mylib::result<T, mylib::error_code> (*parse)(const parser::json::json_value&)) {
  const auto raw = store.get<std::string>(key);
  if (!raw.ok()) {
    return mylib::result<T, mylib::error_code>::failure(
        mylib::error_code::not_found, "未注册条目: " + key);
  }
  try {
    const auto root = parser::json::json_value::parse(raw.value());
    return parse(root);
  } catch (const std::exception& e) {
    return mylib::result<T, mylib::error_code>::failure(
        mylib::error_code::parse_error, std::string("注册表 JSON 损坏: ") + e.what());
  } catch (...) {
    return mylib::result<T, mylib::error_code>::failure(
        mylib::error_code::parse_error, "注册表 JSON 损坏");
  }
}

std::vector<std::string> list_prefixed(runtime::registry::KeyValueRegistry& store,
                                       const char* prefix) {
  std::vector<std::string> names;
  const std::string head(prefix);
  for (const auto& key : store.keys()) {
    if (key.rfind(head, 0) == 0) names.push_back(key.substr(head.size()));
  }
  std::sort(names.begin(), names.end());
  return names;
}

} // namespace

agent_registry::agent_registry(runtime::registry::KeyValueRegistry& store) : store_(store) {}

mylib::result<void, mylib::error_code> agent_registry::register_definition(
    const agent_definition& def, bool overwrite) {
  if (def.name.empty()) {
    return mylib::result<void, mylib::error_code>::failure(
        mylib::error_code::invalid_argument, "agent 定义名不能为空");
  }
  return store_json(store_, prefixed(kDefinitionPrefix, def.name), to_json(def), overwrite);
}

mylib::result<agent_definition, mylib::error_code> agent_registry::get_definition(
    const std::string& name) const {
  return load_json(store_, prefixed(kDefinitionPrefix, name), parse_agent_definition);
}

bool agent_registry::has_definition(const std::string& name) const {
  return store_.has_key(prefixed(kDefinitionPrefix, name));
}

bool agent_registry::remove_definition(const std::string& name) {
  return store_.remove(prefixed(kDefinitionPrefix, name));
}

std::vector<std::string> agent_registry::list_definitions() const {
  return list_prefixed(store_, kDefinitionPrefix);
}

mylib::result<void, mylib::error_code> agent_registry::register_tool(
    const tool_definition& tool, bool overwrite) {
  if (tool.name.empty()) {
    return mylib::result<void, mylib::error_code>::failure(
        mylib::error_code::invalid_argument, "工具名不能为空");
  }
  return store_json(store_, prefixed(kToolPrefix, tool.name), to_json(tool), overwrite);
}

mylib::result<tool_definition, mylib::error_code> agent_registry::get_tool(
    const std::string& name) const {
  return load_json(store_, prefixed(kToolPrefix, name),
                   +[](const parser::json::json_value& root)
                       -> mylib::result<tool_definition, mylib::error_code> {
                     try {
                       if (!root.is_object() || !root["name"].is_string() ||
                           root["name"].as_string().empty()) {
                         return mylib::result<tool_definition, mylib::error_code>::failure(
                             mylib::error_code::invalid_argument, "工具注册表条目无效");
                       }
                       tool_definition tool;
                       tool.name = root["name"].as_string();
                       if (root["description"].is_string())
                         tool.description = root["description"].as_string();
                       if (root["parameters_schema"].is_string())
                         tool.parameters_schema = root["parameters_schema"].as_string();
                       if (root["required_permissions"].is_array()) {
                         for (const auto& item : root["required_permissions"].as_array()) {
                           if (item.is_string()) tool.required_permissions.push_back(item.as_string());
                         }
                       }
                       if (root["execution"].is_string()) {
                         const auto& mode = root["execution"].as_string();
                         if (mode == "parent_inline") tool.execution = execution_mode::parent_inline;
                         else if (mode == "child_delegated") tool.execution = execution_mode::child_delegated;
                         else tool.execution = execution_mode::data_only;
                       }
                       if (root["enabled"].is_boolean()) tool.enabled = root["enabled"].as_bool();
                       return mylib::result<tool_definition, mylib::error_code>::success(std::move(tool));
                     } catch (const std::exception& e) {
                       return mylib::result<tool_definition, mylib::error_code>::failure(
                           mylib::error_code::parse_error, e.what());
                     }
                   });
}

std::vector<std::string> agent_registry::list_tools() const {
  return list_prefixed(store_, kToolPrefix);
}

mylib::result<void, mylib::error_code> agent_registry::register_subagent(
    const subagent_definition& sub, bool overwrite) {
  if (sub.name.empty()) {
    return mylib::result<void, mylib::error_code>::failure(
        mylib::error_code::invalid_argument, "子代理名不能为空");
  }
  return store_json(store_, prefixed(kSubagentPrefix, sub.name), to_json(sub), overwrite);
}

mylib::result<subagent_definition, mylib::error_code> agent_registry::get_subagent(
    const std::string& name) const {
  return load_json(store_, prefixed(kSubagentPrefix, name),
                   +[](const parser::json::json_value& root)
                       -> mylib::result<subagent_definition, mylib::error_code> {
                     try {
                       if (!root.is_object() || !root["name"].is_string() ||
                           root["name"].as_string().empty()) {
                         return mylib::result<subagent_definition, mylib::error_code>::failure(
                             mylib::error_code::invalid_argument, "子代理注册表条目无效");
                       }
                       subagent_definition sub;
                       sub.name = root["name"].as_string();
                       if (root["description"].is_string())
                         sub.description = root["description"].as_string();
                       if (root["invoke_when"].is_string())
                         sub.invoke_when = root["invoke_when"].as_string();
                       if (root["required_capabilities"].is_array()) {
                         for (const auto& item : root["required_capabilities"].as_array()) {
                           if (item.is_string()) sub.required_capabilities.push_back(item.as_string());
                         }
                       }
                       if (root["execution"].is_string()) {
                         const auto& mode = root["execution"].as_string();
                         if (mode == "parent_inline") sub.execution = execution_mode::parent_inline;
                         else if (mode == "child_delegated") sub.execution = execution_mode::child_delegated;
                         else sub.execution = execution_mode::data_only;
                       }
                       if (root["write_policy"].is_string()) {
                         const auto& write = root["write_policy"].as_string();
                         if (write == "restricted") sub.write = write_policy::restricted;
                         else if (write == "full") sub.write = write_policy::full;
                         else sub.write = write_policy::none;
                       }
                       if (root["enabled"].is_boolean()) sub.enabled = root["enabled"].as_bool();
                       return mylib::result<subagent_definition, mylib::error_code>::success(std::move(sub));
                     } catch (const std::exception& e) {
                       return mylib::result<subagent_definition, mylib::error_code>::failure(
                           mylib::error_code::parse_error, e.what());
                     }
                   });
}

std::vector<std::string> agent_registry::list_subagents() const {
  return list_prefixed(store_, kSubagentPrefix);
}

} // namespace AI::agent
