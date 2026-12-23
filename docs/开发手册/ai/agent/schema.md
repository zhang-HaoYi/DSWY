# agent JSON schema 说明

> 适用范围：res/AI/agent/default_agent.json、src/AI/agent/builtin_config.cpp、parse_agent_definition 与 load_agent_definition 的输入。
> 职责：定义 agent 配置全部字段、类型、枚举取值、缺省值与校验口径。
> 交叉链接：[README.md](README.md)、[agent_config.md](agent_config.md)、验收测试 [test_ai_agent_config.cpp](../../../../tests/ai/agent/test_ai_agent_config.cpp)。

## 目录

- [1 顶层字段](#1-顶层字段)
- [2 execution 对象](#2-execution-对象)
- [3 tools 数组元素](#3-tools-数组元素)
- [4 subagents 数组元素](#4-subagents-数组元素)
- [5 校验与错误口径](#5-校验与错误口径)
- [6 内置样张要点](#6-内置样张要点)

## 1 顶层字段

| 字段 | 类型 | 必填 | 默认值 | 语义 |
|---|---|---|---|---|
| schema_version | int | 否 | 1 | 配置格式版本；非 1 拒绝 |
| name | string | 是 | 无 | agent 定义名，注册表键名；不可为空 |
| persona | string | 否 | 空串 | 人设文本，进入 system_prompt |
| default_model | string | 否 | 空串 | 默认模型别名/标识；纯字符串，不绑定后端实现 |
| permissions | string[] | 否 | 空数组 | agent 持有的权限标签集合 |
| capabilities | string[] | 否 | 空数组 | agent 具备的能力标签集合 |
| execution | object | 否 | 见 §2 | 执行策略 |
| tools | object[] | 否 | 空数组 | 工具声明，见 §3 |
| subagents | object[] | 否 | 空数组 | 子代理声明，见 §4 |

## 2 execution 对象

| 字段 | 类型 | 必填 | 默认值 | 语义 |
|---|---|---|---|---|
| mode | enum | 否 | data_only | parent_inline（父会话内联执行）/ child_delegated（子代理委派）/ data_only（仅数据） |
| write_policy | enum | 否 | none | none / restricted（父会话写入受限）/ full |
| write_budget | int | 否 | 0 | 受限写入预算次数；0 表示不允许写入；不可为负 |
| approval_required | bool | 否 | true | 超预算或敏感写入是否需宿主审批 |
| inline_tool_execution | bool | 否 | false | 是否允许在父会话内联执行工具 |

## 3 tools 数组元素

| 字段 | 类型 | 必填 | 默认值 | 语义 |
|---|---|---|---|---|
| name | string | 是 | 无 | 工具名，对应 agent.tool. 注册键；不可为空 |
| description | string | 否 | 空串 | 工具说明，进入上下文渲染 |
| parameters_schema | string | 否 | 空串 | 参数 schema 文本（JSON 字符串形式，框架不解释） |
| required_permissions | string[] | 否 | 空数组 | 调用该工具所需权限标签 |
| execution | enum | 否 | data_only | 工具执行模式，取值同 §2 mode |
| enabled | bool | 否 | true | 是否参与上下文装配与意图校验 |

## 4 subagents 数组元素

| 字段 | 类型 | 必填 | 默认值 | 语义 |
|---|---|---|---|---|
| name | string | 是 | 无 | 子代理名，对应 agent.subagent. 注册键；不可为空 |
| description | string | 否 | 空串 | 子代理简介 |
| invoke_when | string | 否 | 空串 | 调用时机，进入上下文渲染与分发意图 |
| required_capabilities | string[] | 否 | 空数组 | 分发该子代理所需能力标签 |
| execution | enum | 否 | data_only | 子代理执行模式，取值同 §2 mode |
| write_policy | enum | 否 | none | 子代理写入策略，取值同 §2 write_policy |
| enabled | bool | 否 | true | 是否参与上下文装配与意图校验 |

## 5 校验与错误口径

```text
parse_agent_definition(root)  -> mylib::result<agent_definition, mylib::error_code>
load_agent_definition(path)   -> mylib::result<agent_definition, mylib::error_code>
```

| 情形 | 错误码 | 说明 |
|---|---|---|
| 根节点不是 JSON 对象 | invalid_argument | 输入结构非法 |
| 缺少 name 或 name 为空 | invalid_argument | name 为唯一必填字段 |
| schema_version 非 1 | unsupported | 拒绝未知版本 |
| 字段类型不符、枚举非法、write_budget 为负或小数 | invalid_argument | 逐字段校验 |
| json_value::parse 抛异常 | parse_error | 在解析边界捕获并转换为 result |
| 文件读取失败 | io_error | file::read_text 返回错误 |

## 6 内置样张要点

res/AI/agent/default_agent.json 与 src/AI/agent/builtin_config.cpp 的 default_agent_json() 文本逐字一致：

| 项 | 取值 | 体现的能力区分 |
|---|---|---|
| execution.mode / write_policy | parent_inline / restricted | 父会话内联执行且写入受限 |
| execution.write_budget / approval_required | 2 / true | 两次受限写入预算，超预算需宿主审批 |
| execution.inline_tool_execution | true | 允许父会话内联工具，实际执行归宿主 |
| tools | read_file、write_file | 只读工具与需写入预算的工具并列声明 |
| subagents | restricted_writer、data_only_summarizer | 子代理委派受限写入与只读摘要的分工 |
