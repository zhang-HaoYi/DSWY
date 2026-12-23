# agent_intent 开发手册

> 模块文件：include/AI/agent/agent_intent.h + src/AI/agent/agent_intent.cpp。
> 职责：后端无关输出意图解析与已注册、权限、能力、执行策略校验。
> 交叉链接：[README.md](README.md)、[agent_capability.md](agent_capability.md)、[agent_registry.md](agent_registry.md)、验收测试 [test_ai_agent_intent.cpp](../../../../tests/ai/agent/test_ai_agent_intent.cpp)。

## 目录

- [1 标记协议](#1-标记协议)
- [2 API 参考](#2-api-参考)
- [3 校验口径](#3-校验口径)
- [4 最小示例](#4-最小示例)
- [5 易错点](#5-易错点)

## 1 标记协议

| 标记 | intent_kind | 负载格式 |
|---|---|---|
| [回答] | answer | 标记后文本为 content |
| [摘要] | summary | 标记后文本为 content |
| [工具] | tool_call | JSON 对象，含非空 name 与可选 arguments 对象 |
| [分发] | subagent_dispatch | JSON 对象（含非空 name 与可选 invoke_when）或纯子代理名 |
| 空串/纯空白 | empty | content 为空 |
| 其他文本 | 解析失败 | invalid_argument 或 parse_error |

## 2 API 参考

```cpp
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
}
```

## 3 校验口径

| 步骤 | 说明 |
|---|---|
| empty | 直接成功，表示无需动作 |
| answer / summary | 以 def.name 为目标执行 agent 级 gate.evaluate |
| data_only 模式 | 拒绝 tool_call 与 subagent_dispatch，返回 unsupported |
| tool_call | 先查 def.tools 中 enabled 声明，再查 reg.get_tool；随后以声明的 required_permissions 调用 gate.consume |
| subagent_dispatch | 先查 def.subagents 中 enabled 声明，再查 reg.get_subagent；随后以 required_capabilities 与 write_policy 调用 gate.consume |

未声明、已停用或未注册均返回 not_found 并附明确原因；权限、能力、策略或预算拒绝返回 unavailable 并附 capability_decision::reason。工具调用默认不推断写入，requires_write 由宿主根据工具语义在 capability_gate 上显式传入；子代理分发以其 write_policy 是否非 none 判定写入并消耗预算。

## 4 最小示例

```cpp
#include "AI/agent/agent_intent.h"

int main() {
    auto intent = AI::agent::parse_intent("[回答] 已装配上下文");
    if (!intent.ok()) return 1;
    runtime::registry::KeyValueRegistry store;
    AI::agent::agent_registry reg(store);
    AI::agent::agent_definition def;
    def.name = "demo";
    AI::agent::capability_gate gate(def);
    return AI::agent::validate_intent(intent.value(), def, reg, gate).ok() ? 0 : 1;
}
```

预期行为：parse_intent 得到 answer，validate_intent 成功；脏输出如自由文本返回 invalid_argument。

## 5 易错点

- 标记含中文，UTF-8 长度为 8 字节而非 6 字节；解析使用 tag.size() 截断，勿手写固定偏移。
- parse_intent 只解析文本，不调用模型后端；validate_intent 不执行工具或子代理，仅校验并更新预算计数。
