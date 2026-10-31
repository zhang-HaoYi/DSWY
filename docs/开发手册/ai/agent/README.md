# AI Agent 模块 — 开发者手册

> 最后更新：2026-10-31

## 文档导航

| # | 文档 | 内容概要 | 适用读者 |
|---|------|----------|----------|
| 1 | [轮转引擎 agent](./agent.md) | `agent_loop` 生命周期、回调契约、状态机与单轮时序、配置项与错误分级 | 库/宿主开发者 |
| 2 | [预设装载器 preset](./preset.md) | `<exe目录>/config` 三段文本的装载、缺失容忍与热重载 | 所有开发者 |
| 3 | [上下文装配器 context_builder](./context_builder.md) | 段落顺序、八个输入字段与确定性渲染 | 所有开发者 |
| 4 | [输出解析器 output_parser](./output_parser.md) | 标记协议与整体 JSON 封底的形式规格、判定顺序、脏输出行为 | 所有开发者 |
| 5 | [感知接口 perception](./perception.md) | 截图与焦点窗口两个纯抽象、默认适配器与替换指引 | 宿主 / 感知增强者 |
| 6 | [内嵌工具集 embedded_tools](./embedded_tools.md) | 五个内置工具的参数、返回样张、失败语义与调用示例 | 宿主 / 工具调用方 |
| 7 | [工具模块 · 内嵌通道](../tool/03_embedded_tools.md) | C++ 回调注册通道、执行器双通道分发与并发策略 | 库开发者 |
| 8 | [模块架构 01_architecture](./01_architecture.md) | 分层架构、依赖方向、构建与运行期注册点、部署与接入 | 库/宿主开发者 |

## 快速开始

```cpp
#include "AI/client/factory.h"
#include "AI/agent/agent.hpp"

// 主客户端必填（配置来自 res/llm_config.json），外援客户端可空；
// 工具清单在构造期只扫描一次
auto main_client = AI::llm::create_llm_client_from_config();
AI::agent::agent_loop loop(main_client, nullptr, AI::agent::load_preset());

loop.set_on_turn([](const AI::agent::agent_turn& turn) {
    // 每轮的回答、摘要、工具调用与状态；回调在工作线程发出
});
loop.set_on_error([](const AI::agent::agent_error& error) {
    // 只有模型侧硬错会到这里：LLM 退避耗尽 / 摘要重试耗尽
});

loop.start();          // 启动后自行轮转，用户静默时 [用户输入] 留空
loop.submit("你好");   // 入队即返，工作线程在下一轮消费
loop.stop();           // 轮次边界生效；start() 可重启，轮次与记忆保留
```

## 模块结构

```text
AI/agent/
├── include/AI/agent/
│   ├── agent.hpp             # 轮转引擎 agent_loop 与回调类型
│   ├── preset.hpp            # 预设三段文本与装载/重载
│   ├── context_builder.hpp   # AgentInput、ToolDoc 与上下文渲染
│   ├── output_parser.hpp     # AgentOutput 与双协议解析
│   ├── perception.hpp        # screen_grabber / foreground_prober 抽象
│   └── embedded_tools.hpp    # 五个内置内嵌工具与内存态宿主
├── src/AI/agent/
│   ├── agent.cpp             # 轮转主循环、工具块配额、故障停
│   ├── tool_bridge.cpp       # 工具清单文档化与执行（两套 JSON 类型的唯一互转点）
│   ├── preset.cpp            # 预设读取（exe 目录基准）
│   ├── context_builder.cpp   # 确定性渲染（工具与参数按名升序）
│   ├── output_parser.cpp     # 标记协议 + 整体 JSON 封底
│   ├── perception_cv.cpp     # 默认感知适配器（目录内唯一引用 CV 的文件）
│   └── embedded_tools.cpp    # user_profile / task_list / focus_window /
│                             # screen_capture / sleep
├── tests/ai/agent/           # 单元测试（详见下文「单元测试」）
│   ├── test_ai_agent_main.cpp     # test_ai_agent 统一入口
│   ├── test_ai_agent_context.cpp  # 上下文渲染确定性（6 例）
│   ├── test_ai_agent_parser.cpp   # 双协议脏输出矩阵（10 例）
│   ├── test_ai_agent_loop.cpp     # 轮转引擎（15 例，FakeClient 注入）
│   ├── test_ai_agent_bridge.cpp   # json_value 桥接点唯一性（独立 exe，1 例）
│   └── agent_test_common.hpp      # FakeClient / Fake 感知适配器 / TurnRecorder
└── docs/开发手册/ai/agent/   # 本目录手册
```

各文档与源码一一对应；接入方式、线程与回调约定以 [轮转引擎 agent](./agent.md) 为准。

## 单元测试

`tests/ai/agent/` 用 `debug::test` 框架覆盖本模块全部行为约定；LLM 侧一律注入 FakeClient（子类化 `AI::llm::llm_client` 覆盖 `chat()`，按脚本序列返回响应并记录调用次数与入参 messages），**不依赖网络、不依赖本地 LLM、不做 LM Studio 联调**；感知适配器同样注入 fake，构造期不触碰 CV / 桌面捕获。

```bash
# 构建（需先重配置打开测试开关：cmake -S . -B build -DMYLIB_BUILD_TESTS=ON）
cmake --build build --config Release --target test_ai_agent test_ai_agent_bridge

# 运行（工作目录无关：fixture 由 CMake 复制到 exe 旁，路径基准是 exe 目录）
build/tests/Release/ai/agent/test_ai_agent.exe
build/tests/Release/ai/agent/test_ai_agent_bridge.exe <源码根目录>
```

| 套件 | 覆盖点 | 用例数 |
|---|---|---|
| `ai_agent_ctx` | 渲染逐字节确定性、六段落顺序、缺失字段空占位、【记忆】严格等值、【可用工具】名字典序、三通道共存 | 6 |
| `ai_agent_parser` | 标记乱序/空段/重复标记/多工具调用、文本兜底、JSON 封底接受与收紧拒绝、BOM+CRLF、脏矩阵 noexcept | 10 |
| `ai_agent_loop` | stop 边界零新调用、重启保留轮次与记忆、摘要重试（渲染逐字节相同）、摘要/LLM 硬错故障停、工具块配额与强制收束、记忆滚动、双通道同渲染、外援一次性 _war、min_interval、sleep 上限夹取（注入 cap）、恒不自停、bat 脚本工具端到端、图像 part 通道 | 15 |
| `ai_agent_bridge` | `json_value ↔ nlohmann` 转换只出现在 `src/AI/agent/tool_bridge.cpp`（源码根目录经参数传入，不依赖 CWD） | 1 |

注意事项：

- **fixture 只复制 bat 格式脚本工具**（`test_tool_bat`）：agent 构造期每次调一次 `init_tool_list` 扫描 exe 旁 `res/tools`，bat 非 py——不建 venv、不装依赖；py 格式工具的 venv/pip 链路由 `test_ai_tool` / `test_ai_tool_init` 回归覆盖。
- `agent_loop` 恒不自停，所有用例都以「回调内 stop() 或故障停 + 超时兜底」收束，任何断言失败路径都不会挂死测试进程。
- 用 `debug::test` 断言宏时注意：`DEBUG_ASSERT_EQ` 会把实参绑定成引用，**不要**直接写 `DEBUG_ASSERT_EQ(recorder.turn(0).tools[0].name, …)` 这类对「返回临时对象」的容器元素子对象取引用的表达式（临时对象在语句末销毁即悬空）；先落成命名局部变量再断言。
