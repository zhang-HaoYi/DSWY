/// @file agent_context.cpp
/// @brief 规范化上下文装配与确定性文本渲染实现

#include "AI/agent/agent_context.h"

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

std::string join(const std::vector<std::string>& items) {
  std::string out;
  for (std::size_t i = 0; i < items.size(); ++i) {
    if (i > 0) out += ",";
    out += items[i];
  }
  return out;
}

} // namespace

mylib::result<agent_context, mylib::error_code> build_context(
    const agent_definition& def, const history_view& history, const agent_registry& reg) {
  if (def.name.empty()) {
    return mylib::result<agent_context, mylib::error_code>::failure(
        mylib::error_code::invalid_argument, "agent 定义名不能为空");
  }
  agent_context ctx;
  ctx.system_prompt = "Agent: " + def.name + "\n";
  ctx.system_prompt += "DefaultModel: " + def.default_model + "\n";
  ctx.system_prompt += "Persona: " + def.persona + "\n";
  ctx.system_prompt += "Execution: mode=" + std::string(to_string(def.execution.mode)) +
      ", write_policy=" + to_string(def.execution.write) +
      ", write_budget=" + std::to_string(def.execution.write_budget) +
      ", approval_required=" + (def.execution.approval_required ? "true" : "false") +
      ", inline_tool_execution=" + (def.execution.inline_tool_execution ? "true" : "false") + "\n";
  ctx.system_prompt += "Permissions: " + join(def.permissions) + "\n";
  ctx.system_prompt += "Capabilities: " + join(def.capabilities);
  ctx.messages = history.messages;

  for (const auto& tool : def.tools) {
    if (tool.enabled && reg.get_tool(tool.name).ok()) {
      ctx.tools.push_back(tool);
    } else {
      ctx.omitted_names.push_back(tool.name);
    }
  }
  for (const auto& sub : def.subagents) {
    if (sub.enabled && reg.get_subagent(sub.name).ok()) {
      ctx.subagents.push_back(sub);
    } else {
      ctx.omitted_names.push_back(sub.name);
    }
  }
  return mylib::result<agent_context, mylib::error_code>::success(std::move(ctx));
}

std::string render_agent_context(const agent_context& ctx) {
  std::string out = "[system]\n" + ctx.system_prompt + "\n[history]\n";
  for (const auto& msg : ctx.messages) {
    out += msg.role + ": " + msg.content + "\n";
  }
  out += "[tools]\n";
  for (const auto& tool : ctx.tools) {
    out += "- " + tool.name + ": " + tool.description +
        " | mode=" + to_string(tool.execution) +
        " | permissions=" + join(tool.required_permissions) + "\n";
  }
  out += "[subagents]\n";
  for (const auto& sub : ctx.subagents) {
    out += "- " + sub.name + ": " + sub.description +
        " | invoke_when=" + sub.invoke_when +
        " | mode=" + to_string(sub.execution) +
        " | write_policy=" + to_string(sub.write) +
        " | capabilities=" + join(sub.required_capabilities) + "\n";
  }
  if (!ctx.omitted_names.empty()) {
    out += "[omitted]\n" + join(ctx.omitted_names) + "\n";
  }
  return out;
}

} // namespace AI::agent
