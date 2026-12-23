# agent_capability 开发手册

> 模块文件：include/AI/agent/agent_capability.h + src/AI/agent/agent_capability.cpp。
> 职责：能力与执行策略纯校验、受限写入预算计数；不执行任何真实写入或线程调度。
> 交叉链接：[README.md](README.md)、[agent_config.md](agent_config.md)、[schema.md](schema.md)、验收测试 [test_ai_agent_capability.cpp](../../../../tests/ai/agent/test_ai_agent_capability.cpp)。

## 目录

- [1 类型定义](#1-类型定义)
- [2 API 参考](#2-api-参考)
- [3 判定顺序与预算口径](#3-判定顺序与预算口径)
- [4 五类关键决策](#4-五类关键决策)
- [5 最小示例](#5-最小示例)
- [6 易错点](#6-易错点)

## 1 类型定义

| 类型 | 字段或取值 |
|---|---|
| capability_check | allowed、denied_missing_capability、denied_missing_permission、denied_write_policy、denied_write_budget_exhausted、denied_approval_required、denied_not_registered |
| capability_request | target_name、required_permissions、required_capabilities、requires_write、write_cost、requested_mode |
| capability_decision | status、reason、effective_policy、remaining_write_budget |
| capability_gate | 私有 definition_ 与 used_write_budget_；构造时接收 agent_definition |

## 2 API 参考

```cpp
namespace AI::agent {
class capability_gate {
public:
  explicit capability_gate(agent_definition def);
  capability_decision evaluate(const capability_request& req) const;
  capability_decision consume(const capability_request& req);
  void reset_budget();
  const agent_definition& definition() const noexcept;
};
}
```

| 方法 | 语义 |
|---|---|
| evaluate | 纯校验，判定当前请求是否允许，不消耗预算 |
| consume | 先 evaluate；允许且 requires_write 且 write_policy 为 restricted 时累加 write_cost |
| reset_budget | 将 used_write_budget_ 归零 |
| definition | 返回构造时持有的 agent_definition 只读引用 |

## 3 判定顺序与预算口径

| 顺序 | 判定 | 说明 |
|---|---|---|
| 1 | denied_not_registered | target_name 非空且不等于 def.name 时，须在 def.tools 或 def.subagents 中已声明且 enabled |
| 2 | denied_missing_capability | required_capabilities 中任意标签不在 def.capabilities |
| 3 | denied_missing_permission | required_permissions 中任意标签不在 def.permissions |
| 4 | denied_write_policy | requires_write 且 write_policy 为 none、mode 为 data_only，或 parent_inline 下 inline_tool_execution 为 false |
| 5 | denied_approval_required | requires_write 且 write_policy 为 full 且 approval_required 为 true |
| 6 | denied_write_budget_exhausted | requires_write 且 restricted 下剩余预算小于有效 write_cost（write_cost 为 0 时按 1 计） |

remaining_write_budget 在 restricted 策略下等于 write_budget 减去已用预算；在 none 或 full 下为 0。consume 累加时对 write_budget 做上限截断，不会溢出。

## 4 五类关键决策

| 决策 | 触发条件 | 测试覆盖 |
|---|---|---|
| 父会话内联执行 | mode=parent_inline、write_policy=restricted、inline_tool_execution=true、预算内写入 | parent_inline_allowed_and_budget |
| 父会话受限写入预算耗尽 | 连续 consume 超出 write_budget | restricted_write_budget_exhausted |
| 需审批 | write_policy=full 且 approval_required=true | approval_required |
| 能力缺失 | required_capabilities 含 def.capabilities 之外标签 | missing_capability_and_permission |
| 未注册 | target_name 不在 def 的已启用 tools/subagents 中 | not_registered |

## 5 最小示例

```cpp
#include "AI/agent/agent_capability.h"

AI::agent::capability_gate make_gate() {
    AI::agent::agent_definition def;
    def.name = "parent";
    def.execution.mode = AI::agent::execution_mode::parent_inline;
    def.execution.write = AI::agent::write_policy::restricted;
    def.execution.write_budget = 1;
    def.execution.inline_tool_execution = true;
    AI::agent::tool_definition tool;
    tool.name = "write_file";
    def.tools.push_back(tool);
    return AI::agent::capability_gate(def);
}
```

预期行为：对 write_file 发起 requires_write=true 的 consume 第一次返回 allowed 且 remaining_write_budget 为 0，第二次返回 denied_write_budget_exhausted。

## 6 易错点

- capability_gate 的 not_registered 指当前 def 中已声明且启用；runtime::registry 层面的已注册事实由 [agent_registry.md](agent_registry.md) 与 validate_intent 双重校验。
- 本类不写文件、不发消息、不启线程，宿主负责落实审批与实际写入。
