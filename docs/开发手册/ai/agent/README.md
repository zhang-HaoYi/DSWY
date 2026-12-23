# AI::agent 分支开发手册

> 适用范围：My_lib/include/AI/agent/ + src/AI/agent/（静态库目标 mylib_ai_agent）与内置样张 res/AI/agent/default_agent.json。
> 职责：配置驱动、后端无关的 agent 基础——把人设、工具、权限、能力、默认模型、子代理简介与调用时机从 JSON 装配为规范化数据结构，提供能力/执行策略校验、写入预算门控、runtime 注册表过滤、上下文装配与渲染、意图解析与校验、MES::_log 时间窗节流日志。
> 交叉链接：[schema.md](schema.md)、验收测试 [tests/ai/agent/](../../../../tests/ai/agent/)。
> 边界：不接入任何 LLM 后端、不发 HTTP/SSE 请求、不执行命令或写入文件、无常驻线程与 agent_loop；数据流转的驱动权归宿主。

## 目录

- [1 这个分支是什么](#1-这个分支是什么)
- [2 文件清单与分册索引](#2-文件清单与分册索引)
- [3 公共约定](#3-公共约定)
- [4 最小开始](#4-最小开始)
- [5 构建与依赖](#5-构建与依赖)
- [6 验收测试清单](#6-验收测试清单)
- [7 易错点](#7-易错点)

## 1 这个分支是什么

本分支把 agent 描述为一份可校验的 JSON 配置，并在纯数据层完成流转：

| 关注点 | 实现模块 | 说明 |
|---|---|---|
| 配置解析与序列化 | [agent_config.md](agent_config.md) | json_value 解析、字段校验、to_json 往返、default_agent_json 内置文本 |
| 能力与执行策略 | [agent_capability.md](agent_capability.md) | parent_inline / child_delegated / data_only、写策略、写入预算计数 |
| 已注册事实 | [agent_registry.md](agent_registry.md) | runtime::registry 命名前缀隔离的定义/工具/子代理登记 |
| 上下文装配 | [agent_context.md](agent_context.md) | 按 def + history + reg 装配规范化上下文并确定性渲染 |
| 意图解析与校验 | [agent_intent.md](agent_intent.md) | [回答] / [工具] / [分发] / [摘要] 标记协议与注册表/权限/策略校验 |
| 日志防洪峰 | [agent_log.md](agent_log.md) | MES::_log 时间窗节流、默认静默与抑制计数 |

公共约定：

| 约定 | 说明 |
|---|---|
| 命名空间 | 一律 AI::agent（STANDARDS §1.3） |
| 错误处理 | 统一 mylib::result<T, mylib::error_code>（include/mylib/result.hpp） |
| 配置权威 | JSON 字段口径见 [schema.md](schema.md) 与 res/AI/agent/default_agent.json |
| 注册事实 | 工具与子代理是否可用以 runtime::registry::registry("ai.agent") 中的键为准 |
| 纯数据层 | 能力门控只做判定与预算计数，不执行任何真实写入或线程调度 |
## 2 文件清单与分册索引

### 2.1 对外头文件与分册

| 头文件 | 手册 | 职责 |
|---|---|---|
| include/AI/agent/agent_config.h | [agent_config.md](agent_config.md) | 配置结构、解析/校验/序列化、内置默认 JSON 入口 |
| include/AI/agent/agent_capability.h | [agent_capability.md](agent_capability.md) | capability_gate 纯校验与预算计数 |
| include/AI/agent/agent_registry.h | [agent_registry.md](agent_registry.md) | 定义/工具/子代理登记与已注册过滤 |
| include/AI/agent/agent_context.h | [agent_context.md](agent_context.md) | build_context 与 render_agent_context |
| include/AI/agent/agent_intent.h | [agent_intent.md](agent_intent.md) | parse_intent 与 validate_intent |
| include/AI/agent/agent_log.h | [agent_log.md](agent_log.md) | agent_trace_gate 与 agent_trace |
| include/AI/agent/agent.h | 本页 | 聚合头，一行引入全部公开 API |
| res/AI/agent/default_agent.json | [schema.md](schema.md) | 内置默认配置落盘样张，与 builtin_config.cpp 文本一致 |

### 2.2 实现与构建

| 相对路径 | 性质 | 说明 |
|---|---|---|
| src/AI/agent/agent_config.cpp | 实现 | 配置解析、字段校验、to_json 与 load_agent_definition |
| src/AI/agent/builtin_config.cpp | 纯实现 TU | 持有内置默认 JSON 文本，实现 default_agent_json |
| src/AI/agent/agent_capability.cpp | 实现 | 判定顺序与受限写入预算计数 |
| src/AI/agent/agent_registry.cpp | 实现 | 三类前缀键的 JSON 字符串存取与列表 |
| src/AI/agent/agent_context.cpp | 实现 | 系统提示词、历史、工具、子代理与省略名单装配 |
| src/AI/agent/agent_intent.cpp | 实现 | 标记协议解析与已注册/权限/策略校验 |
| src/AI/agent/agent_log.cpp | 实现 | steady_clock 时间窗、抑制计数、MES::_log 输出 |
| src/AI/agent/CMakeLists.txt | 构建脚本 | mylib_add_library(NAME ai_agent TYPE STATIC DEPENDS parser runtime message file) |
| tests/ai/agent/CMakeLists.txt | 测试脚本 | 6 个单目标 CTest 与聚合目标 test_ai_agent |

## 3 公共约定

| 约定 | 说明 |
|---|---|
| 枚举取值 | execution_mode：parent_inline / child_delegated / data_only；write_policy：none / restricted / full |
| 意图标记 | [回答] / [工具] / [分发] / [摘要]，与具体模型后端无关 |
| 前缀隔离 | agent.def. / agent.tool. / agent.subagent. 三类键前缀互不覆盖 |
| 渲染确定性 | 工具与子代理按 def 中声明顺序渲染，不依赖 unordered_map 键序 |
| 日志默认 | agent_trace_enabled() 默认 false，agent_trace 静默；显式开启后仍受时间窗节流 |
## 4 最小开始

```cpp
#include "AI/agent/agent.h"
#include <iostream>

int main() {
    auto def = AI::agent::load_agent_definition("res/AI/agent/default_agent.json");
    if (!def.ok()) return 1;

    runtime::registry::KeyValueRegistry store;
    AI::agent::agent_registry reg(store);
    for (const auto& tool : def.value().tools) reg.register_tool(tool);
    for (const auto& sub : def.value().subagents) reg.register_subagent(sub);

    AI::agent::history_view history;
    history.messages.push_back({"user", "你好"});
    auto ctx = AI::agent::build_context(def.value(), history, reg);
    if (ctx.ok()) std::cout << AI::agent::render_agent_context(ctx.value());

    AI::agent::capability_gate gate(def.value());
    auto intent = AI::agent::parse_intent("[回答] 已完成上下文装配");
    if (intent.ok()) AI::agent::validate_intent(intent.value(), def.value(), reg, gate);
    return 0;
}
```

预期输出：包含 [system]、[history]（user: 你好）、[tools]（read_file 与 write_file）、[subagents]（restricted_writer 与 data_only_summarizer）四段的确定性文本；默认配置的工具与子代理均已注册，无 [omitted] 段。
## 5 构建与依赖

CMake 目标 mylib_ai_agent（STATIC），DEPENDS 仅 parser、runtime、message、file。已登记到根 CMakeLists.txt 伞状目标、cmake/InstallRules.cmake、src/AI/CMakeLists.txt、tests/ai/CMakeLists.txt 与 include/mylib_modules.h（register_ai_agent_module）。

构建与测试步骤见根 README.md：配置、构建 mylib_ai_agent 与 test_ai_agent，再用 CTest 过滤 ^test_ai_agent_ 运行六个用例；test_ai_agent_config 的 POST_BUILD 规则把 res/AI/agent/default_agent.json 复制到测试工作目录 res/AI/agent/ 下。
## 6 验收测试清单

| 测试文件 | 覆盖接口 |
|---|---|
| [test_ai_agent_config.cpp](../../../../tests/ai/agent/test_ai_agent_config.cpp) | parse_agent_definition / load_agent_definition / to_json / default_agent_json、内置样张 |
| [test_ai_agent_capability.cpp](../../../../tests/ai/agent/test_ai_agent_capability.cpp) | evaluate / consume / reset_budget 与 C9 五类决策 |
| [test_ai_agent_registry.cpp](../../../../tests/ai/agent/test_ai_agent_registry.cpp) | 定义/工具/子代理 CRUD、前缀隔离、冲突与幂等 |
| [test_ai_agent_context.cpp](../../../../tests/ai/agent/test_ai_agent_context.cpp) | build_context / render_agent_context、已注册过滤 |
| [test_ai_agent_intent.cpp](../../../../tests/ai/agent/test_ai_agent_intent.cpp) | parse_intent / validate_intent、脏输出与权限拒绝 |
| [test_ai_agent_log.cpp](../../../../tests/ai/agent/test_ai_agent_log.cpp) | agent_trace_gate / agent_trace、默认静默与时间窗放行 |

## 7 易错点

- parser::json::json_value 与 json_parser.h 不可同 TU 包含；json_value::parse 失败抛异常，解析入口已在边界转 mylib::result。
- json_value::object_type 是 unordered_map，序列化后键序不稳定，断言不要依赖键序。
- const operator[] 缺键返回静态 null；非 const operator[] 会插入 null 并破坏原值。
- runtime::registry 无类型指纹，必须严格使用 agent. 三类前缀隔离；未注册工具/子代理会被 build_context 省略、被 validate_intent 拒绝。
- MES::_log 在 set_log_enable(false) 时仍异步落盘，热路径必须由 agent_trace 门控，不要改用 LOG_INFO/LOG_WARN/LOG_ERROR。
