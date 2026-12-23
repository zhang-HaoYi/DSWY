# agent_context 开发手册

> 模块文件：include/AI/agent/agent_context.h + src/AI/agent/agent_context.cpp。
> 职责：按 def + history + reg 装配规范化上下文，并确定性渲染为文本。
> 交叉链接：[README.md](README.md)、[agent_registry.md](agent_registry.md)、验收测试 [test_ai_agent_context.cpp](../../../../tests/ai/agent/test_ai_agent_context.cpp)。

## 目录

- [1 类型定义](#1-类型定义)
- [2 API 参考](#2-api-参考)
- [3 装配与渲染口径](#3-装配与渲染口径)
- [4 最小示例](#4-最小示例)
- [5 易错点](#5-易错点)

## 1 类型定义

| 类型 | 字段 |
|---|---|
| message_entry | role、content |
| history_view | messages（vector<message_entry>） |
| agent_context | system_prompt、messages、tools、subagents、omitted_names |

## 2 API 参考

```cpp
namespace AI::agent {
mylib::result<agent_context, mylib::error_code> build_context(
    const agent_definition& def, const history_view& history, const agent_registry& reg);
std::string render_agent_context(const agent_context& ctx);
}
```

## 3 装配与渲染口径

| 部分 | 规则 |
|---|---|
| system_prompt | 由 name、default_model、persona、execution 五个子字段、permissions、capabilities 顺序拼装 |
| messages | 原样拷贝 history.messages，不改写角色与内容 |
| tools | 仅纳入 def.tools 中 enabled 且 reg.get_tool(name).ok() 的声明，保持声明顺序 |
| subagents | 仅纳入 def.subagents 中 enabled 且 reg.get_subagent(name).ok() 的声明，保持声明顺序 |
| omitted_names | 按声明顺序记录未启用或未注册的工具与子代理名 |
| 渲染分段 | [system]、[history]、[tools]、[subagents]，非空 omitted 时追加 [omitted] |

def.name 为空时返回 invalid_argument；其余输入不会失败。相同输入必然得到逐字相同的渲染文本，不依赖底层 unordered_map 键序。

## 4 最小示例

```cpp
#include "AI/agent/agent_context.h"
#include <iostream>

int main() {
    runtime::registry::KeyValueRegistry store;
    AI::agent::agent_registry reg(store);
    AI::agent::agent_definition def;
    def.name = "demo";
    if (!AI::agent::build_context(def, AI::agent::history_view{}, reg).ok()) return 1;
    return 0;
}
```

预期行为：返回 ok 的 agent_context，system_prompt 包含 Agent: demo，render_agent_context 输出四个固定分段。

## 5 易错点

- build_context 只检查注册表是否存在键，不执行工具或子代理；未注册项不会进入上下文，而是列入 omitted_names。
- 渲染结果是纯文本，未对 content 转义；宿主若将其作为结构化协议传输需另加编码。
