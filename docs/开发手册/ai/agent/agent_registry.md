# agent_registry 开发手册

> 模块文件：include/AI/agent/agent_registry.h + src/AI/agent/agent_registry.cpp。
> 职责：在 runtime::registry::KeyValueRegistry 之上以三类前缀隔离存放 agent 定义、工具与子代理 JSON 字符串。
> 交叉链接：[README.md](README.md)、[agent_config.md](agent_config.md)、验收测试 [test_ai_agent_registry.cpp](../../../../tests/ai/agent/test_ai_agent_registry.cpp)。

## 目录

- [1 键前缀与存储](#1-键前缀与存储)
- [2 API 参考](#2-api-参考)
- [3 幂等与冲突](#3-幂等与冲突)
- [4 最小示例](#4-最小示例)
- [5 易错点](#5-易错点)

## 1 键前缀与存储

| 常量 | 取值 | 用途 |
|---|---|---|
| kDefinitionPrefix | agent.def. | agent_definition 序列化 JSON 字符串 |
| kToolPrefix | agent.tool. | tool_definition 序列化 JSON 字符串 |
| kSubagentPrefix | agent.subagent. | subagent_definition 序列化 JSON 字符串 |

默认底表为 runtime::registry::registry("ai.agent")；构造时也可注入独立 KeyValueRegistry（单测使用）。list_* 返回按键名排序后的名称列表，键序不受 unordered_map 影响。

## 2 API 参考

```cpp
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
}
```

## 3 幂等与冲突

| 情形 | 返回 |
|---|---|
| 同名键已存在且 overwrite=false | already_exists |
| 同名键已存在且 overwrite=true | 覆盖写成功 |
| 名称为空 | invalid_argument |
| 读取不存在的键 | not_found |
| 底表值损坏或 JSON 解析失败 | parse_error |
| remove_definition 对不存在的键 | false |

## 4 最小示例

```cpp
#include "AI/agent/agent_registry.h"

int main() {
    runtime::registry::KeyValueRegistry store;
    AI::agent::agent_registry reg(store);
    AI::agent::tool_definition tool;
    tool.name = "read_file";
    tool.description = "读取文本";
    if (!reg.register_tool(tool).ok()) return 1;
    return reg.get_tool("read_file").ok() ? 0 : 1;
}
```

预期行为：底表出现 agent.tool.read_file，get_tool 返回完整字段；get_tool("missing") 返回 not_found。

## 5 易错点

- runtime::registry 无类型指纹，严禁用裸键写入 agent. 空间；三类前缀保证同名定义、工具、子代理互不覆盖。
- 注册表只回答「是否已登记」，不负责执行工具或子代理；权限与预算由 [agent_capability.md](agent_capability.md) 判定。
