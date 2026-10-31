# agent 开发手册

> 模块文件：`include/AI/agent/agent.hpp`（声明）+ `src/AI/agent/agent.cpp`（轮转实现）+ `src/AI/agent/tool_bridge.cpp`（工具桥接）
> 职责：自流转轮转引擎 `agent_loop`——单一工作线程持续执行「装配上下文 → 调主 LLM → 解析输出 → 摘要校验 → 执行工具 / 请求外援 → 回灌 → 下一轮」，直到宿主 `stop()` 或模型侧硬错故障停。
> 交叉链接：[README.md](./README.md)、[preset.md](./preset.md)、[context_builder.md](./context_builder.md)、[output_parser.md](./output_parser.md)、[perception.md](./perception.md)、[embedded_tools.md](./embedded_tools.md)、[../tool/03_embedded_tools.md](../tool/03_embedded_tools.md)

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [旧版兼容接口](#6-旧版兼容接口)
7. [完整示例](#7-完整示例)
8. [常见问题](#8-常见问题)

## 1. 模块定位

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [preset.md](./preset.md) | 从 `<exe目录>/config` 读「人设 / 规则 / 示例」三段文本 | 构造期接收 `Preset`，每轮原样送进渲染，引擎自身不做 IO |
| [context_builder.md](./context_builder.md) | 预设 + 输入字段 + 工具文档 → 上下文串 | 每轮调一次 `render_context`，引擎只负责准备 `AgentInput` 与 `std::vector<ToolDoc>` |
| [output_parser.md](./output_parser.md) | 标记协议为主、整体 JSON 封底的输出解析 | 每次主 LLM 回复后调 `parse_output`，按 `ok` 与 `summary` 分流到静默轮 / 重试 / 正常处置 |
| [perception.md](./perception.md) | 截图与焦点窗口两个纯抽象及默认适配器 | 构造期解析适配器实例并回填给内嵌工具；`[用户意图]` 的焦点窗口取自 `foreground_prober` |
| [embedded_tools.md](./embedded_tools.md) | 五个内置内嵌工具与内存态宿主 `AgentToolState` | 构造期 `register_embedded_tools` 注册；每轮读画像与任务清单回填输入字段 |
| `tool_bridge.cpp`（本模块内部） | 工具清单文档化、工具执行、图像与说明分离 | `agent.cpp` 只经 `bridge::tool_docs` / `bridge::run_tool` 取纯文本结果，自身不接触 JSON 类型 |
| `AI::llm::llm_client`（AI/client） | 后端无关的对话客户端 | 引擎持有主客户端与可空的外援客户端两个 `shared_ptr` |
| `AI::tool::ToolExecutor`（AI/tool） | 内嵌表优先、脚本表兜底的执行器 | 构造期注入扫描好的脚本清单，`execute` 在工作线程内调用 |

设计要点：

1. 永不自停：主循环的条件只有「停止标志 + 会话号」，没有轮数比较、没有完成判据；退出只有两条路——宿主 `stop()` 置位，或模型侧硬错故障停。
2. 只有两类硬错会故障停：主 LLM 指数退避重试耗尽、摘要重试耗尽。工具执行失败、输出解析失败、外援调用失败、感知失败都只转成文本回灌，轮转继续。
3. 单一工作线程 + 无界输入队列：`submit()` 入队即返，`on_turn` / `on_error` 全部在工作线程发出；`stop()` 在轮次边界生效，不打断进行中的 LLM 调用。
4. 状态集中在引擎内：记忆槽、本流转工具结果、最近外援回复、截图说明、工具块计数、强制收束标志、待附图像附件；跨 `start()` / `stop()` 只保留轮次计数与记忆槽。
5. 两套 JSON 类型的互转只发生在 `tool_bridge.cpp`；工具文档按工具名升序、参数按参数名升序产出，渲染结果与无序容器的遍历顺序无关。

## 2. 引入方式与依赖

```cpp
#include "AI/agent/agent.hpp"
```

```text
agent.hpp
├── AI/agent/context_builder.hpp（ToolDoc、AgentInput、render_context）
├── AI/agent/output_parser.hpp（ToolCall、AgentOutput、parse_output）
├── AI/agent/embedded_tools.hpp（AgentToolState、EmbeddedToolOptions、register_embedded_tools）
│   └── AI/agent/perception.hpp（screen_grabber、foreground_prober 与默认工厂）
├── AI/agent/preset.hpp（Preset、load_preset、reload_preset）
├── AI/client/client_base.h（AI::llm::llm_client、llm_message、llm_options、llm_response）
└── <atomic>、<cstddef>、<cstdint>、<deque>、<functional>、<memory>、<mutex>、
    <string>、<thread>、<unordered_map>、<vector>
```

实现文件额外引入：`agent.cpp` 用 `AI/tool/tool_executor.hpp`（执行器与清单）、`AI/agent/perception.hpp`（默认工厂）、`message/print.hpp`（日志）、`<future>`（整块并行）；`tool_bridge.cpp` 用 `nlohmann/json.hpp` 与 `AI/tool/tool_executor.hpp`。

编译目标为 `mylib_ai_agent`（`DEPENDS ai_client ai_tool file parser message`，`find_package` 到 `nlohmann_json` 时公开链接该目标）。感知适配器的实现引用 CV 模块，因此把 `mylib_ai_agent` 链进可执行目标时需要同时链接 `mylib_CV`；头文件本身零 CV 头、零平台头，任何平台都可以直接 include。

## 3. 类型定义

### 3.1 agent_config

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `summary_retry` | `int` | `3` | 有输出而 `[摘要]` 为空时的重试次数（本轮 LLM 调用总数 = 1 + 该值） |
| `max_tool_blocks` | `int` | `2` | 一次流转内可执行的工具块数，超出的块只记状态不执行 |
| `min_interval_ms` | `long long` | `0` | 轮间最小等待毫秒数，`0` 表示不等待 |
| `sleep_cap_ms` | `long long` | `k_default_sleep_cap_ms`（60000） | `sleep` 内嵌工具的夹取上限；仅当 `EmbeddedToolOptions::sleep_cap_ms` 未给正值时生效 |
| `llm_retry` | `int` | `3` | 主 LLM 首次调用之外的重试次数 |
| `llm_backoff_base_ms` | `long long` | `200` | 指数退避基数，第 n 次退避为 `base * 2^n` |
| `llm_backoff_max_ms` | `long long` | `5000` | 单次退避毫秒上限 |
| `tool_result_limit` | `std::size_t` | `8192` | `[工具结果]` 通道渲染前的截断上限（字符），`0` 表示不截断 |
| `helper_reply_limit` | `std::size_t` | `2048` | `[外援回复]` 通道渲染前的截断上限（字符），`0` 表示不截断 |
| `llm_options` | `AI::llm::llm_options` | 默认构造 | 主 LLM 请求参数（模型名、温度、`max_tokens` 等） |
| `helper_llm_options` | `AI::llm::llm_options` | 默认构造 | 外援 LLM 请求参数 |

### 3.2 agent_error_code 与 agent_error

| 名称 | 类型 | 说明 |
|---|---|---|
| `agent_error_code::llm_failed` | 枚举值 | 主 LLM 按指数退避重试后仍然失败 |
| `agent_error_code::summary_empty` | 枚举值 | 有输出但摘要按 `summary_retry` 重试后仍为空 |
| `agent_error::code` | `agent_error_code` | 硬错类别 |
| `agent_error::round` | `std::uint64_t` | 出错时的轮次计数 |
| `agent_error::message` | `std::string` | 人类可读原因，与同一条 `_err` 日志内容一致 |

### 3.3 tool_call_report

| 字段 | 类型 | 说明 |
|---|---|---|
| `name` | `std::string` | 工具名 |
| `args_json` | `std::string` | 参数 JSON 文本；走「名称 参数」文本兜底时可能是非 JSON 原文 |
| `executed` | `bool` | `false` 表示本流转配额已满，该调用被拒绝且未执行 |
| `result` | `std::string` | 回灌文本：结果 JSON 文本，或拒绝 / 失败说明 |

### 3.4 agent_turn

| 字段 | 类型 | 说明 |
|---|---|---|
| `round` | `std::uint64_t` | 轮次计数，轮开始时递增，跨 `start()` / `stop()` 保留 |
| `silent` | `bool` | 静默轮：没有任何输出字段（解析失败也算静默） |
| `parse_failed` | `bool` | 两套协议皆失败，按空输出继续轮转 |
| `aborted` | `bool` | 轮次在 LLM 调用点被 `stop()` 中断 |
| `summary_retried` / `summary_retries` | `bool` / `int` | 本轮是否走过摘要重试及实际重试次数 |
| `llm_calls` | `int` | 本轮主 LLM 实际调用次数（含退避重试与摘要重试） |
| `user_message` | `std::string` | 本轮消费的用户输入，静默时通常为空 |
| `answer` / `summary` | `std::string` | `[回答]` / `[摘要]` 解析结果 |
| `helper_request` / `helper_reply` | `std::string` | `[外援]` 请求原文与本轮外援回复 |
| `tools` | `std::vector<tool_call_report>` | 本轮 `[工具]` 段全部调用及其处置 |
| `tool_block_rejected` | `bool` | 本轮工具块因超配额被拒绝 |

### 3.5 回调类型别名

| 别名 | 签名 |
|---|---|
| `on_turn_fn` | `std::function<void(const agent_turn&)>` |
| `on_error_fn` | `std::function<void(const agent_error&)>` |

## 4. API 参考

### 4.1 构造与析构

```cpp
agent_loop(std::shared_ptr<AI::llm::llm_client> main_client,
           std::shared_ptr<AI::llm::llm_client> helper_client,
           Preset preset,
           agent_config config = {},
           EmbeddedToolOptions tool_options = {});
~agent_loop();
```

| 项 | 行为 |
|---|---|
| `main_client` | 必填；为空时打一条 `_war`，首次调用按硬错（`llm_failed`）处理 |
| `helper_client` | 可空；为空时 `[外援]` 请求被忽略，首次遇到请求打一条 `_war` |
| 工具通道 | 构造体内调用一次 `AI::tool::init_tool_list`，把扫描结果交给 `ToolExecutor(std::vector<ToolList>)` 构造注入，之后不再扫描 |
| 内嵌工具 | 紧接着 `register_embedded_tools` 注册五个内置工具，返回的 `AgentToolState` 由引擎持有 |
| 感知适配器 | `tool_options.prober` / `grabber` 留空时回落默认工厂，同一实例回填给内嵌工具；`sleep_cap_ms` 未给正值时取 `config.sleep_cap_ms` |
| 工具文档 | 构造末尾经 `bridge::tool_docs` 生成一次 `std::vector<ToolDoc>` 并固化，同时记录内嵌工具的 `parallel_safe` 标记 |
| 析构 | 置停止标志并回收工作线程；从工作线程内析构不会自锁（句柄改走分离） |
| 拷贝 | 拷贝与赋值均 `delete`（持有线程与执行器） |

### 4.2 生命周期

```cpp
void start();
void stop();
bool running() const;
```

| 方法 | 行为 |
|---|---|
| `start()` | 递增会话号、复位停止标志、回收上一个工作线程后启动新线程；轮次计数与记忆槽不清零 |
| `stop()` | 只置停止标志并立即返回；工作线程在轮次边界退出；从工作线程（回调）内调用同样安全 |
| `running()` | 工作线程是否仍在轮转；故障停或 `stop()` 被跨过边界后为 `false` |

### 4.3 输入提交

```cpp
void submit(std::string text);
```

无界队列入队即返，不等待、不阻塞；工作线程在每轮开始时出队一条，队列为空则本轮 `[用户输入]` 留空，框架自行继续轮转。

### 4.4 回调注册与回调契约

```cpp
void set_on_turn(on_turn_fn callback);
void set_on_error(on_error_fn callback);
```

| 回调 | 触发时机 | 发出线程 | 频率 | 载荷 |
|---|---|---|---|---|
| `on_turn` | 每一轮结束（含静默轮、解析失败轮、工具块被拒轮；被 `stop()` 中断的轮 `aborted=true`） | 工作线程 | 每轮恰好一次 | `agent_turn` |
| `on_error` | 模型侧硬错、故障停发生前 | 工作线程 | 每次故障恰好一次 | `agent_error` |
| 故障轮 | 只发 `on_error`，不再发 `on_turn` | 工作线程 | — | — |
| 回调内可做的事 | `submit()`、`stop()`、读 `round_count()` / `memory()` / `tool_state()` | — | — | — |
| 回调内的禁忌 | 做长耗时工作、销毁 `agent_loop` | — | — | — |

### 4.5 只读查询

```cpp
std::uint64_t round_count() const;
std::string memory() const;
std::shared_ptr<AgentToolState> tool_state() const;
const agent_config& config() const;
```

| 方法 | 返回 |
|---|---|
| `round_count` | 已开始的轮次数（跨重启保留，故障停后冻结） |
| `memory` | 记忆槽：最近一条非空 `[摘要]` |
| `tool_state` | 内存态宿主，可直接读 `user_profile` 与 `tasks` 作为外部展示 |
| `config` | 构造时生效的配置（构造后不可变） |

### 4.6 内部桥接接口

```cpp
namespace bridge {
    struct tool_run_result { bool ok; std::string text; std::string note;
                             bool has_image; std::string image_base64; std::string image_mime; };
    std::vector<ToolDoc> tool_docs(const AI::tool::ToolExecutor& executor);
    tool_run_result run_tool(AI::tool::ToolExecutor& executor,
                             const std::string& name, const std::string& args_json);
}
```

供本模块内部与测试使用：`tool_docs` 合并脚本清单与内嵌表（同名以内嵌覆盖、按工具名升序），`run_tool` 返回可直接回灌的文本与剥离出的图像；两者的实现都只在 `tool_bridge.cpp`。

## 5. 行为详解

### 5.1 状态机

```text
                          start()
                             │
                             ▼
                 ┌── 工作线程未启动 / 已退出 ──┐
                 │   （stop() 后停留在这里，     │
                 │     start() 可反复重启）      │
                 └─────────────┬───────────────┘
                               │ start()：会话号 +1、停止标志复位
                               ▼
                    ┌──── 轮次开始（轮次 +1）────┐
                    │ 出队用户输入（空则留空）      │
                    │ 装配输入字段 + 渲染上下文      │
                    │ 组装消息（图像 part / 收束）   │
                    └─────────────┬─────────────┘
                                  ▼
                      调主 LLM（指数退避重试）
                    ┌─────────┼──────────────────┐
                    │成功      │ 置位 stop()        │ 重试耗尽
                    ▼          ▼                   ▼
              解析输出     中断轮(on_turn           on_error(llm_failed)
                    │      aborted=true) → 退出        → 故障停
                    ▼
        ┌───────────┼─────────────────────┐
        │两协议皆失败  │有输出但 [摘要] 为空      │有摘要
        ▼           ▼                     ▼
   静默轮(记状态)  同一渲染上下文重试(≤3)   执行工具块 / 请求外援
        │        └─仍空 → on_error(summary_empty)  → 故障停   → 回灌内部状态
        │           └─有摘要 → 与上面合流
        ▼
  非空摘要覆盖记忆槽 → on_turn → 无条件回到「轮次开始」
```

退出条件只有两种：宿主 `stop()`（含会话号换代）、模型侧硬错故障停；循环体内没有提前 `break`、没有轮数上限、没有完成判据。

### 5.2 单轮时序

```text
宿主线程           工作线程                主 LLM          ToolExecutor        外援 LLM
    │ start()         │                     │                  │                 │
    ├────────────────▶│ 轮次+1、出队输入      │                  │                 │
    │                 │ render_context(...)   │                  │                 │
    │                 ├─────────────────────▶│ chat             │                 │
    │                 │◀─────────────────────┤ 失败则指数退避重试  │                 │
    │                 │ parse_output(raw)     │                  │                 │
    │                 │ 摘要为空 → 同一上下文重试│                 │                 │
    │                 │ 有 [工具] ───────────────────────────────▶ execute         │
    │                 │◀───────────────────────────────────────┤ 结果 JSON 文本    │
    │                 │ 有 [外援] ─────────────────────────────────────────────▶ chat
    │                 │◀───────────────────────────────────────────────────────┤ 回复文本
    │◀── on_turn ─────┤ 记忆槽 / 通道状态更新   │                  │                 │
    │ submit(...)      │                     │                  │                 │
    ├────────────────▶│ 下一轮（无条件）        │                  │                 │
    │ stop()           │ 轮次边界退出           │                  │                 │
    ├─────────────────▶│                     │                  │                 │
```

### 5.3 配置项表

| 配置项 | 默认值 | 落地行为 | 边界情形 |
|---|---|---|---|
| `summary_retry` | `3` | 有输出却缺 `[摘要]` 时用**同一份渲染上下文**重试 | 静默轮不重试；重试耗尽仍空 → `on_error(summary_empty)` + 故障停 |
| `max_tool_blocks` | `2` | 每执行一块计数 +1，达到上限后下一轮消息队首注入强制收束 `system` 消息 | 第三块记状态不执行；该轮无工具调用时配额与收束一并复位 |
| `min_interval_ms` | `0` | 每轮结束后的等待，默认不等待 | 等待期间置位 `stop()` 会在 20ms 内返回 |
| `sleep_cap_ms` | `60000` | 传给内嵌 `sleep` 工具的夹取上限 | `tool_options.sleep_cap_ms` 为正值时以它为准 |
| `llm_retry` | `3` | 主 LLM 失败后的重试次数（总尝试 = 1 + 该值） | 耗尽 → `on_error(llm_failed)` + 故障停 |
| `llm_backoff_base_ms` / `llm_backoff_max_ms` | `200` / `5000` | 第 n 次退避 `base * 2^n`，夹到上限 | 退避等待中置位 `stop()` 不再发起下一次调用 |
| `tool_result_limit` | `8192` | `[工具结果]` 渲染前按头部保留 + 截断标注处理 | `0` 表示不截断 |
| `helper_reply_limit` | `2048` | `[外援回复]` 同上 | `0` 表示不截断 |
| `llm_options` / `helper_llm_options` | 默认构造 | 两路请求各自的模型名、温度、`max_tokens` 等 | 由宿主在构造前设置 |

### 5.4 错误分级表

| 情形 | 判定位置 | 处置 | `on_error` | 故障停 | 后续 |
|---|---|---|---|---|---|
| 主 LLM 返回 `error` 或抛异常 | `call_main` | 指数退避重试 `llm_retry` 次 | 耗尽时 `llm_failed` | 是 | `start()` 可重启 |
| 有输出但 `[摘要]` 为空 | `step` 摘要校验 | 同一渲染上下文重试 `summary_retry` 次 | 耗尽时 `summary_empty` | 是 | `start()` 可重启 |
| 两套协议皆失败（`ok=false`） | `parse_output` 之后 | 按空输出继续轮转 | 否 | 否 | 下一轮照常推进 |
| 静默轮（四字段全空） | `step` | 记状态直接进入下一轮 | 否 | 否 | 记忆槽不变 |
| 工具执行失败 | `bridge::run_tool` | 落成 `{"status":"error",...}` 文本回灌 `[工具结果]` | 否 | 否 | 模型下一轮自行处置 |
| 工具块超配额 | `execute_block` | 拒绝执行 + 报告 `tool_block_rejected`，收束指令已注入 | 否 | 否 | 无工具调用的轮次复位配额 |
| 外援调用失败 | `call_helper` | `外援调用失败: ...` 写进 `[外援回复]` | 否 | 否 | 轮转继续 |
| 未配置外援客户端 | `step` | 忽略该字段 + 实例内第一次打一条 `_war` | 否 | 否 | 该实例其余轮次不再重复告警 |
| 感知失败（截图 / 焦点） | 内嵌工具与 `probe()` | `ok=false` + 错误文本，不抛异常 | 否 | 否 | `[屏幕内容]` 写失败说明 |

### 5.5 工具块配额与强制收束

- 一次流转 = 「执行了工具块的轮次」连续段；某轮没有工具调用即视为流转收束，配额计数与收束标志同时复位。
- 计数只统计**已执行**的块：第 1、2 块正常执行，第 3 块起 `execute_block` 直接返回，报告里 `executed=false`、`tool_block_rejected=true`，调用不进内存态、不进 `[工具结果]`。
- 达到 `max_tool_blocks` 后，下一轮消息序列的**队首**插入 `system` 消息（文本以「【强制收束】」开头），本轮起只允许 `[回答]` 与 `[摘要]`；外援请求不受配额限制（它不占工具块）。

### 5.6 事实双通道与截断

- `[工具结果]` 承载本流转各块的原始结果，行格式为 `第N轮 <工具名>: <结果文本>`；`[外援回复]` 承载最近一次外援回复；`[记忆]` 只承载最近一条非空摘要。三者由 `context_builder` 同时渲染，互不覆盖。
- 新流转的第一个工具块执行前会先清掉上一次流转的工具结果，因此该通道的内容始终对应「最近一次（或当前）流转」。
- 两个通道在渲染前按 `tool_result_limit` / `helper_reply_limit` 截断，超出部分保留头部并在末尾追加截断标注。

> ⚠️ 摘要是唯一的记忆来源：引擎绝不会伪造摘要，也绝不会拿工具结果或回答顶替记忆槽。重试三次仍为空时直接故障停，本轮所有产出都不写入记忆。

### 5.7 图像通道

- `screen_capture` 的结果在 `bridge::run_tool` 里分离：`note` 留在回灌文本与 `[屏幕内容]`，`image`（PNG + base64）从文本中剥离。
- 剥离出的图像进引擎的待附队列，**下一轮**消息才附上：消息带图时 `parts = [文本 part, 图像 part ...]`，`content` 仍是纯渲染文本；只附一次即消费。
- `[屏幕内容]` 文本字段只写一行说明；截图失败时该行改为失败说明，不中断轮转。

> ⚠️ base64 永远不会出现在 `content`、任何文本 part、`[屏幕内容]` 或 `[工具结果]` 里，只存在于 `llm_content_part::type_t::image_base64` 的图像 part。

### 5.8 外援通道

- `[外援]` 内容为 `当前状态|所需帮助`，交给独立的第二个 `llm_client`；引擎用「system 说明 + user 请求」两条消息调用它，回复原文写入 `[外援回复]`。
- 未配置外援客户端时该字段被忽略，该实例第一次忽略时打一条 `_war`，此后不再重复。
- 外援失败只把错误文本写进 `[外援回复]`，不进故障停，也不占工具块配额。

### 5.9 停止、重启与轮间节奏

- `stop()` 只置标志：正在进行的 LLM 调用会跑完，但**置位之后不会再发起任何新的 LLM 调用**（含退避重试与摘要重试，退避等待也会立即返回）。
- `start()` 重启时轮次计数与记忆槽保留；若旧线程尚未退出，`start()` 会等它跨过轮次边界再启动。
- 轮间没有最小间隔（默认 `0`），速度由模型经 `sleep` 内嵌工具自行控制；`sleep_cap_ms` 防止挂死。

> ⚠️ 引擎恒不自停且默认无轮间间隔：本地模型会被持续占满。宿主必须在合适的时机调用 `stop()`，并理解它在轮次边界生效的语义。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "AI/agent/agent.hpp"

#include <chrono>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

// 假 LLM 客户端：本地注入，用于在没有推理服务时实测轮转行为
class demo_client : public AI::llm::llm_client {
public:
    uint64_t capabilities() const override { return CHAT; }
    std::string name() const override { return "demo"; }
    bool is_available() const override { return true; }

    AI::llm::llm_response chat(const std::vector<AI::llm::llm_message>& messages,
                               const AI::llm::llm_options& options) override {
        (void)messages;
        (void)options;
        AI::llm::llm_response response;
        response.content = "[回答] 你好，我在。\n[摘要] 用户发起问候，已回应";
        response.done = true;
        return response;
    }
};

int main() {
    using namespace AI::agent;

    // 1. 预设：真实部署从 <exe目录>/config 装载，这里直接给三段文本
    Preset preset;
    preset.character_setting = "你是演示助手";
    preset.rule = "每轮都给出 [摘要]";

    agent_config config;
    config.llm_retry = 1;
    config.llm_backoff_base_ms = 1;

    // 2. 构造：主客户端必填，外援客户端可空；工具清单在构造期只扫描一次
    auto client = std::make_shared<demo_client>();
    agent_loop loop(client, nullptr, preset, config);

    // 3. 回调：全部在工作线程发出
    loop.set_on_turn([&loop](const agent_turn& turn) {
        std::cout << "第 " << turn.round << " 轮：回答=[" << turn.answer
                  << "] 摘要=[" << turn.summary << "] 工具调用=" << turn.tools.size() << "\n";
        if (turn.round >= 3) loop.stop();   // 宿主在回调里停止，stop() 在轮次边界生效
    });
    loop.set_on_error([](const agent_error& error) {
        std::cout << "硬错 code=" << static_cast<int>(error.code)
                  << " message=" << error.message << "\n";
    });

    // 4. 启动；用户输入按需入队，静默时 [用户输入] 留空
    loop.submit("你好");
    loop.start();

    while (loop.round_count() < 3 || loop.running()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    std::cout << "轮次=" << loop.round_count() << " 记忆=" << loop.memory() << "\n";
    return 0;
}
```

**预期输出**（本地注入假客户端实测，逐字取自一次真实运行）：

```text
[24528] |INF|<AI_Tool_Venv> 开始初始化虚拟环境列表
[24528] |INF|<AI_Tool_Venv> 共检测到 0 个虚拟环境
[24528] |WAR|<AI_ToolList> 工具目录不存在
[24528] |ERR|<FILE> mkdir: system error: create_directory: The system cannot find the path specified.: "E:\文档\work_space\C++\My_lib\build\src\AI\agent\Release\res\tools"
[14332] |WAR|<AI_Agent_Perception>前台窗口查询未实现：仓库内没有前台窗口 API，焦点窗口恒为空；增强 CV 后替换 src/AI/agent/perception_cv.cpp 即可启用
第 1 轮：回答=[你好，我在。] 摘要=[用户发起问候，已回应] 工具调用=0
第 2 轮：回答=[你好，我在。] 摘要=[用户发起问候，已回应] 工具调用=0
第 3 轮：回答=[你好，我在。] 摘要=[用户发起问候，已回应] 工具调用=0
轮次=3 记忆=用户发起问候，已回应
```

> 备注：前 5 行是构造期工具目录扫描与默认感知适配器的环境日志（示例可执行文件目录下没有 `res/tools`），与示例逻辑无关；`demo_client` 为本地注入的假客户端，示例未连接任何推理服务。同一份代码另有行为实测：250ms 内推进 51620 轮（`min_interval_ms=0`）、摘要连续 3 次为空时本轮共 4 次调用后触发 `summary_empty`、两个 `parallel_safe` 内嵌工具整块并行耗时 403ms（串行需 ≥800ms）。

## 8. 常见问题

**为什么必须注入主 LLM 客户端，而不是让引擎自己读配置？** 引擎只认 `AI::llm::llm_client` 抽象，配置装载、后端选择与模型切换都留在宿主侧，这样测试可以用假客户端驱动轮转，宿主也能在运行期更换客户端而不改引擎。

**`stop()` 之后为什么还能听到一次 `on_turn`？** `stop()` 在轮次边界生效：已经在进行中的那一轮会走完（含解析、工具与回调），只是不会再发起新的 LLM 调用。需要立即静音的宿主可以在回调里自行忽略 `aborted` 轮次的报告。

**模型一直不写 `[摘要]` 会怎样？** 有输出却缺摘要时，引擎用同一份渲染上下文重试 `summary_retry`（默认 3）次；仍为空则 `on_error(summary_empty)` 并故障停。它不会伪造摘要，也不会把工具结果写进记忆槽，`start()` 重启后轮次与既有记忆照旧。

**`[工具结果]` 会无限膨胀吗？** 不会。该通道只保留最近一次（或当前）流转的结果，且渲染前按 `tool_result_limit` 截断（头部保留 + 标注）；更早的事实由模型自己写进 `[摘要]` 进入记忆槽。

**想换截图或焦点窗口能力怎么办？** 构造时把自定义实现塞进 `EmbeddedToolOptions::grabber` / `prober` 即可，引擎与五个内嵌工具共用同一实例；默认适配器的说明见 [perception.md](./perception.md)。
