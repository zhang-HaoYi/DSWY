# agent_config 开发手册

> 模块文件：include/AI/agent/agent_config.h + src/AI/agent/agent_config.cpp、src/AI/agent/builtin_config.cpp（纯实现 TU）。
> 职责：配置数据结构、JSON 解析校验与序列化、内置默认 JSON 文本入口。
> 交叉链接：[README.md](README.md)、[schema.md](schema.md)、验收测试 [test_ai_agent_config.cpp](../../../../tests/ai/agent/test_ai_agent_config.cpp)。

## 目录

- [1 类型定义](#1-类型定义)
- [2 API 参考](#2-api-参考)
- [3 解析行为](#3-解析行为)
- [4 最小示例](#4-最小示例)
- [5 易错点](#5-易错点)

## 1 类型定义

| 类型 | 字段 |
|---|---|
| execution_mode | parent_inline / child_delegated / data_only |
| write_policy | none / restricted / full |
| execution_policy | mode、write、write_budget（size_t）、approval_required、inline_tool_execution |
| tool_definition | name、description、parameters_schema、required_permissions、execution、enabled |
| subagent_definition | name、description、invoke_when、required_capabilities、execution、write、enabled |
| agent_definition | schema_version、name、persona、default_model、permissions、capabilities、execution、tools、subagents |

字段默认值与 JSON 类型映射见 [schema.md](schema.md)。

## 2 API 参考

```cpp
namespace AI::agent {
mylib::result<agent_definition, mylib::error_code> parse_agent_definition(
    const parser::json::json_value& root) noexcept;
mylib::result<agent_definition, mylib::error_code> load_agent_definition(
    const std::filesystem::path& path) noexcept;
parser::json::json_value to_json(const agent_definition& def);
std::string default_agent_json();
}
```

| 函数 | 参数 | 返回 | 说明 |
|---|---|---|---|
| parse_agent_definition | json_value 根节点 | result<agent_definition> | 逐字段校验，异常在边界转 result |
| load_agent_definition | std::filesystem::path | result<agent_definition> | file::read_text 读 UTF-8 宽路径后 parse |
| to_json | agent_definition | json_value | 输出全部字段，供注册表序列化与测试往返 |
| default_agent_json | 无 | std::string | 内置默认 JSON 文本，与 res/AI/agent/default_agent.json 一致 |

## 3 解析行为

1. 唯一必填字段为 name；schema_version 缺省为 1，非 1 返回 unsupported。
2. 类型不匹配或枚举非法返回 invalid_argument；JSON 语法异常返回 parse_error；文件读取失败返回 io_error。
3. to_json 使用 parser::json::json_value::object_type（unordered_map），序列化后键序不稳定，测试应比较反序列化后的结构而非字符串顺序。
4. const operator[] 缺键返回静态 null；解析只读 const 根，不会向原 json_value 插入键。

## 4 最小示例

```cpp
#include "AI/agent/agent_config.h"
#include "parser/json/json_value.h"
#include <iostream>

int main() {
    auto parsed = AI::agent::parse_agent_definition(
        parser::json::json_value::parse(R"({"name":"demo","persona":"helper"})"));
    if (!parsed.ok()) return 1;
    std::cout << AI::agent::to_json(parsed.value()).serialize() << "\n";
    return 0;
}
```

预期输出：包含 name 为 demo、persona 为 helper 及 execution、tools、subagents 等默认字段的 JSON 对象（键序不固定）。

## 5 易错点

- 禁止同 TU 同时包含 json_value.h 与 json_parser.h。
- json_value::parse 失败抛 std::runtime_error，不要直接让异常穿出 parse_agent_definition 的 noexcept 边界。
- 内置样张与 default_agent_json() 由 [test_ai_agent_config.cpp](../../../../tests/ai/agent/test_ai_agent_config.cpp) 钉死逐字一致，修改需两处同步。
