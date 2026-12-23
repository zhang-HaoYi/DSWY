/// @file builtin_config.cpp
/// @brief 内置默认 agent JSON 文本（与 res/AI/agent/default_agent.json 一致）

#include "AI/agent/agent_config.h"

namespace AI::agent {

std::string default_agent_json() {
  return R"json({
  "schema_version": 1,
  "name": "default_parent_inline",
  "persona": "你是灵枢的父会话协调代理，仅依据已注册的工具与子代理元信息组织规范化上下文与数据流转，实际写入由宿主执行。",
  "default_model": "default",
  "permissions": ["read", "context.assemble", "intent.parse"],
  "capabilities": ["context.assembly", "intent.routing", "subagent.dispatch", "restricted.write"],
  "execution": {
    "mode": "parent_inline",
    "write_policy": "restricted",
    "write_budget": 2,
    "approval_required": true,
    "inline_tool_execution": true
  },
  "tools": [
    {
      "name": "read_file",
      "description": "读取文本文件并作为规范化上下文数据返回",
      "parameters_schema": "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},\"required\":[\"path\"]}",
      "required_permissions": ["read"],
      "execution": "parent_inline",
      "enabled": true
    },
    {
      "name": "write_file",
      "description": "在受限写入预算内提交文件写入意图，由宿主执行",
      "parameters_schema": "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"content\":{\"type\":\"string\"}},\"required\":[\"path\",\"content\"]}",
      "required_permissions": ["read", "context.assemble"],
      "execution": "parent_inline",
      "enabled": true
    }
  ],
  "subagents": [
    {
      "name": "restricted_writer",
      "description": "父会话受限写入执行子代理，受 write_budget 约束",
      "invoke_when": "需要受限写入且剩余写入预算大于 0 时分发",
      "required_capabilities": ["restricted.write"],
      "execution": "child_delegated",
      "write_policy": "restricted",
      "enabled": true
    },
    {
      "name": "data_only_summarizer",
      "description": "只读摘要子代理，不产生写入",
      "invoke_when": "需要生成结构化摘要且不写入任何资源时分发",
      "required_capabilities": ["context.assembly"],
      "execution": "data_only",
      "write_policy": "none",
      "enabled": true
    }
  ]
}
)json";
}

} // namespace AI::agent
