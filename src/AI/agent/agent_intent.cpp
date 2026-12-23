/// @file agent_intent.cpp
/// @brief 后端无关意图标记解析与已注册、权限、策略校验实现

#include "AI/agent/agent_intent.h"

#include <algorithm>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace AI::agent {
namespace {

using mylib::error_code;
using mylib::result;

std::string trim(const std::string& text) {
  const auto first = text.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) return {};
  const auto last = text.find_last_not_of(" \t\r\n");
  return text.substr(first, last - first + 1);
}

bool starts_with(const std::string& text, const std::string& prefix) {
  return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

result<void, error_code> failure(error_code code, const std::string& message) {
  return result<void, error_code>::failure(code, message);
}

constexpr std::string_view kAnswerTag = "[回答]";
constexpr std::string_view kToolTag = "[工具]";
constexpr std::string_view kDispatchTag = "[分发]";
constexpr std::string_view kSummaryTag = "[摘要]";

result<void, error_code> map_decision(const capability_decision& decision) {
  if (decision.status == capability_check::allowed) return result<void, error_code>::success();
  const error_code code = (decision.status == capability_check::denied_not_registered)
      ? error_code::not_found
      : error_code::unavailable;
  return failure(code, decision.reason);
}

} // namespace

result<agent_intent, error_code> parse_intent(const std::string& raw) noexcept {
  try {
    const std::string trimmed = trim(raw);
    agent_intent intent;
    intent.raw = raw;
    if (trimmed.empty()) {
      intent.kind = intent_kind::empty;
      return result<agent_intent, error_code>::success(std::move(intent));
    }

    if (starts_with(trimmed, std::string(kAnswerTag))) {
      intent.kind = intent_kind::answer;
      intent.content = trim(trimmed.substr(kAnswerTag.size()));
    } else if (starts_with(trimmed, std::string(kSummaryTag))) {
      intent.kind = intent_kind::summary;
      intent.content = trim(trimmed.substr(kSummaryTag.size()));
    } else if (starts_with(trimmed, std::string(kToolTag))) {
      const std::string body = trim(trimmed.substr(kToolTag.size()));
      if (body.empty()) {
        return result<agent_intent, error_code>::failure(
            error_code::invalid_argument, "工具意图缺少 JSON 参数体");
      }
      const auto root = parser::json::json_value::parse(body);
      if (!root.is_object() || !root["name"].is_string() || root["name"].as_string().empty()) {
        return result<agent_intent, error_code>::failure(
            error_code::invalid_argument, "工具意图需要包含非空 name 的 JSON 对象");
      }
      intent.kind = intent_kind::tool_call;
      intent.content = body;
      intent.tool_name = root["name"].as_string();
      intent.tool_arguments = root["arguments"].is_object()
          ? root["arguments"]
          : parser::json::json_value(parser::json::json_value::object_type{});
    } else if (starts_with(trimmed, std::string(kDispatchTag))) {
      const std::string body = trim(trimmed.substr(kDispatchTag.size()));
      if (body.empty()) {
        return result<agent_intent, error_code>::failure(
            error_code::invalid_argument, "分发意图缺少子代理名");
      }
      intent.kind = intent_kind::subagent_dispatch;
      intent.content = body;
      if (body.front() == '{') {
        const auto root = parser::json::json_value::parse(body);
        if (!root.is_object() || !root["name"].is_string() || root["name"].as_string().empty()) {
          return result<agent_intent, error_code>::failure(
              error_code::invalid_argument, "分发意图需要包含非空 name 的 JSON 对象");
        }
        intent.subagent_name = root["name"].as_string();
        if (root["invoke_when"].is_string()) intent.invoke_when = root["invoke_when"].as_string();
      } else {
        intent.subagent_name = body;
      }
    } else {
      return result<agent_intent, error_code>::failure(
          error_code::invalid_argument, "无法识别的意图标记: " + trimmed.substr(0, 12));
    }
    return result<agent_intent, error_code>::success(std::move(intent));
  } catch (const std::exception& e) {
    return result<agent_intent, error_code>::failure(
        error_code::parse_error, std::string("意图解析失败: ") + e.what());
  } catch (...) {
    return result<agent_intent, error_code>::failure(error_code::parse_error, "意图解析异常");
  }
}

result<void, error_code> validate_intent(
    const agent_intent& intent, const agent_definition& def,
    const agent_registry& reg, capability_gate& gate) {
  if (intent.kind == intent_kind::empty) {
    return result<void, error_code>::success();
  }
  if (intent.kind == intent_kind::answer || intent.kind == intent_kind::summary) {
    capability_request req;
    req.target_name = def.name;
    return map_decision(gate.evaluate(req));
  }
  if (def.execution.mode == execution_mode::data_only) {
    return failure(error_code::unsupported, "data_only 模式不允许工具调用或子代理分发");
  }

  if (intent.kind == intent_kind::tool_call) {
    const auto decl = std::find_if(def.tools.begin(), def.tools.end(),
                                   [&](const tool_definition& t) { return t.name == intent.tool_name; });
    if (decl == def.tools.end() || !decl->enabled) {
      return failure(error_code::not_found, "工具未在 agent 定义中声明或已停用: " + intent.tool_name);
    }
    if (!reg.get_tool(intent.tool_name).ok()) {
      return failure(error_code::not_found, "工具未注册: " + intent.tool_name);
    }
    capability_request req;
    req.target_name = intent.tool_name;
    req.required_permissions = decl->required_permissions;
    req.requested_mode = decl->execution;
    req.requires_write = false;
    return map_decision(gate.consume(req));
  }

  if (intent.kind == intent_kind::subagent_dispatch) {
    const auto decl = std::find_if(def.subagents.begin(), def.subagents.end(),
                                   [&](const subagent_definition& s) { return s.name == intent.subagent_name; });
    if (decl == def.subagents.end() || !decl->enabled) {
      return failure(error_code::not_found, "子代理未在 agent 定义中声明或已停用: " + intent.subagent_name);
    }
    if (!reg.get_subagent(intent.subagent_name).ok()) {
      return failure(error_code::not_found, "子代理未注册: " + intent.subagent_name);
    }
    capability_request req;
    req.target_name = intent.subagent_name;
    req.required_capabilities = decl->required_capabilities;
    req.requested_mode = decl->execution;
    req.requires_write = (decl->write != write_policy::none);
    req.write_cost = 1;
    return map_decision(gate.consume(req));
  }
  return failure(error_code::unsupported, "未支持的意图类型");
}

} // namespace AI::agent