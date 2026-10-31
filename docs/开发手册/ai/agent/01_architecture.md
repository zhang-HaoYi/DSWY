# agent 架构 开发手册

> 模块文件：`include/AI/agent/`（六个声明头）+ `src/AI/agent/`（七个实现文件 + `CMakeLists.txt`）
> 职责：AI/agent 的分层结构、依赖方向、各处构建与运行期登记点，以及从构建产物到控制台宿主的部署与接入方式。
> 交叉链接：[README.md](./README.md)、[agent.md](./agent.md)、[preset.md](./preset.md)、[perception.md](./perception.md)、[../../ai/tool/01_architecture.md](../tool/01_architecture.md)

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
| [AI/client](../../ai/client) `mylib_ai_client` | LLM 后端客户端与配置工厂 | 传入 `agent_loop` 的主 / 外援 `llm_client`；配置经 `llm_config::load` |
| [AI/tool](../tool/01_architecture.md) `mylib_ai_tool` | 脚本工具扫描与执行、内嵌工具通道 | 构造期 `init_tool_list` 扫一次，经 `ToolExecutor` 注入，内嵌工具与脚本工具并列 |
| [CV](../../cv) `mylib_CV`（条件） | `CV::capture::ScreenCapture` 截屏 | 只被 `perception_cv.cpp` 引用；条件满足时由 `mylib_ai_agent` 携带链接 |
| 本模块 `mylib_ai_agent` | 预设、上下文、解析、感知抽象、内嵌工具、轮转引擎 | 被宿主直接使用的目标，伞状目标 `mylib` 的成员之一 |
| [examples/智能体陪伴](../../../examples/智能体陪伴) `agent_companion` | 控制台宿主 | 演示配置加载、预设装载、回调打印与 stdin 插话的最小可运行宿主 |
| `mylib_module_loader` | 模块登记表 | `mylib_modules.h` 中的 `register_ai_agent_module()` 把本模块登记进进程级模块清单 |

设计要点：

1. 单向分层：上层只向下层取能力，同层之间不互相 include；`agent.hpp` 是唯一的聚合出口，宿主只 include 它也能工作。
2. 纯函数层与有副作用层分开：`preset` / `context_builder` / `output_parser` 三个翻译单元只读输入产出文本，不做 I/O 之外的副作用；线程、队列、故障停全部集中在 `agent.cpp`。
3. 抽象在下、实现在外：感知接口 `perception.hpp` 零 CV 头；默认实现在 `perception_cv.cpp` 单文件内，宿主注入 `shared_ptr` 即可整体替换。
4. 两套 JSON 类型只在 `tool_bridge.cpp` 互转：`AI::tool` 侧 `parser::json::json_value` 与 agent 侧 `nlohmann::json` 不在其它文件相遇。
5. 构建侧条件依赖：默认感知实现需要 `mylib_CV` 与 OpenCV，本次构建具备时才挂进 `mylib_ai_agent` 的 `DEPENDS`，不具备时不强加。

分层架构图：

```text
宿主层   examples/智能体陪伴 (agent_companion)
           │  include "AI/agent/agent.hpp"、"AI/client/factory.h"
           ▼
聚合层   agent.hpp ── agent_loop（工作线程 + 输入队列 + 故障停）
           │
           ├── preset.hpp/.cpp          预设装载（<exe>/config 三段文本，缺失兜底）
           ├── context_builder.hpp/.cpp 确定性上下文渲染（纯文本进出）
           ├── output_parser.hpp/.cpp   标记协议 + 整体 JSON 封底（纯文本进出）
           ├── embedded_tools.hpp/.cpp  五个内嵌工具 + AgentToolState
           ├── tool_bridge.cpp          工具清单文档化 / 执行（两套 JSON 类型唯一互转点）
           └── perception.hpp           screen_grabber / foreground_prober 纯抽象
                   │                              ▲ 默认工厂，宿主可注入替换
                   ▼                              │
实现层   perception_cv.cpp ──────── CV/capture/screen_capture.h + OpenCV（条件依赖）
           │
           ▼
基础层   mylib_ai_client（LLM 客户端） · mylib_ai_tool（工具执行器）
         file（读预设/取 exe 路径） · parser（JSON） · message（日志）
         mylib_CV + OpenCV（仅 perception_cv.cpp 一条路径触达）
```

依赖方向表（箭头方向 = 允许的 include / 链接方向）：

| 上层 | → | 下层 | 说明 |
|---|---|---|---|
| `agent.cpp` | → | `context_builder` / `output_parser` / `preset` / `embedded_tools` / `tool_bridge` | 聚合层按需调用子层，子层不回调聚合层 |
| `agent.cpp` / `embedded_tools.cpp` | → | `AI/tool/tool_executor.hpp` | 单向调用执行器；`AI::tool` 不知道 agent 存在 |
| `agent.hpp` | → | `AI/client/client_base.h` | 只依赖 `llm_client` 抽象，具体后端在宿主侧选择 |
| `embedded_tools.cpp` / `tool_bridge.cpp` | → | `nlohmann/json.hpp` | 两个实现文件各自持有 `nlohmann::json`，互转只发生在 `tool_bridge.cpp` |
| `embedded_tools.hpp` | → | `perception.hpp` | 感知抽象被内嵌工具与引擎共同引用 |
| `perception_cv.cpp` | → | `CV/capture/screen_capture.h`、`<opencv2/core.hpp>` | 全目录唯一 CV 引用点（`_WIN32` 分支内） |
| `preset.cpp` | → | `file/*`、`message/print.hpp` | 路径基准取 exe 目录，缺失时打日志 |
| 宿主（如 `agent_companion`） | → | `mylib_ai_agent` → `mylib_ai_client` / `mylib_CV` | 链接由 `mylib_ai_agent` 的 `DEPENDS` 传递，宿主不必自己写 CV |

## 2. 引入方式与依赖

```cpp
#include "AI/agent/agent.hpp"   // agent_loop、agent_config、agent_turn、agent_error
#include "AI/agent/preset.hpp"  // Preset、load_preset（也可经 agent.hpp 间接获得）
#include "AI/client/factory.h"  // create_llm_client、llm_config（宿主侧选后端）
```

头文件依赖树：

```text
AI/agent/agent.hpp
├── AI/agent/context_builder.hpp
│   └── AI/agent/preset.hpp（<filesystem>、<string>、<vector>）
├── AI/agent/embedded_tools.hpp
│   └── AI/agent/perception.hpp（<cstdint>、<memory>、<string>、<vector>）
├── AI/agent/output_parser.hpp（<string>、<vector>）
├── AI/client/client_base.h（llm_client、llm_message、llm_options）
└── <atomic>、<deque>、<functional>、<mutex>、<thread>、<unordered_map> …
```

`AI/agent/` 六个头文件均不含 CV 头、平台头与 JSON 类型；`nlohmann::json` 只出现在实现文件与 `AI/client` 头里。

构建目标：`src/AI/agent/CMakeLists.txt` 经 `mylib_add_library(NAME ai_agent TYPE STATIC …)` 建出 `mylib_ai_agent`，`DEPENDS` 按 `cmake/ModuleHelpers.cmake` 的语义展开为 `target_link_libraries(mylib_ai_agent PUBLIC mylib_<dep>)`；源文件列表用 `EXISTS` 逐个探测登记，目录内已有的七个 `.cpp` 全部在列。`find_package(nlohmann_json QUIET)` 命中时再补一条 `PUBLIC` 链接。

模块注册点清单（一个模块在仓内的全部登记位置）：

| 注册点 | 位置 | 登记内容 |
|---|---|---|
| 进程模块表 | `include/mylib_modules.h` → `register_ai_agent_module()` | `name=ai_agent`、`version=1.0.0`、`priority=650`、`deps={message, config, AI}`；由 `register_all_modules()` 在 `register_ai_module()` 之后调用 |
| 源码子目录 | `src/AI/CMakeLists.txt` | `add_subdirectory(agent)`（排在 `ai_client` 定义之前，构建期前向引用允许） |
| 模块目标 | `src/AI/agent/CMakeLists.txt` | `mylib_add_library(NAME ai_agent …)` → `mylib_ai_agent` |
| 伞状目标 | 根 `CMakeLists.txt` → `_MYLIB_UMBRELLA_SUBTARGETS` | `mylib_ai_agent` 与 `mylib_ai_tool` 都在列，`if(TARGET)` 过滤后并入 `mylib INTERFACE` |
| 安装导出 | `cmake/InstallRules.cmake` → `MYLIB_ALL_TARGETS` | `mylib_ai_tool`、`mylib_ai_agent` 均在列，随 `MYLIB_INSTALL=ON` 安装 |
| 示例宿主 | `examples/CMakeLists.txt` | `add_subdirectory(智能体陪伴)`；仅当 `MYLIB_BUILD_EXAMPLES=ON` 时整个 `examples/` 才会被加入 |

部署与接入：

1. 链接面：宿主 `target_link_libraries(<exe> PRIVATE mylib_ai_agent)` 即可带出 `ai_client`、`ai_tool`、`file`、`parser`、`message`，条件满足时还有 `mylib_CV` 与它传递的 OpenCV 库；include 目录由 `mylib_add_library` 统一给出 `${PROJECT_SOURCE_DIR}/include`。
2. 预设目录：`<exe 目录>/config/character setting.md`（文件名含空格）、`rule.md`、`example.md`；三份全缺时 `load_preset()` 返回内置兜底文本，宿主不需做任何缺省处理。
3. LLM 配置：`AI::llm::llm_config::get_config_path()` 返回相对当前工作目录的 `res/llm_config.json`，随后由 `LLM_*` 环境变量覆盖；建议以 exe 目录为工作目录启动（控制台示例的 res 由构建后复制到 exe 旁）。
4. 运行期 DLL：默认感知路径需要 `opencv_*.dll`，控制台示例的构建步骤会连同 MSVC 运行时 DLL 一起复制到输出目录。
5. 输出位置：示例目标 `agent_companion` 落 `build/bin/<配置>/智能体陪伴/`，与其它示例同一套 `RUNTIME_OUTPUT_DIRECTORY_*` 约定。

## 3. 类型定义

### 3.1 模块登记项 `module_meta`

`register_ai_agent_module()` 写入的字段（类型与含义见 `include/module_loader/module_meta.hpp`）：

| 字段 | 本模块取值 | 说明 |
|---|---|---|
| `name` | `"ai_agent"` | 与目标名 `mylib_ai_agent` 去前缀后一致 |
| `version` | `"1.0.0"` | 与仓内其它模块同口径 |
| `priority` | `650` | 越大越先加载；小于 `AI` 的 700，保证依赖先于本模块 |
| `deps` | `{"message", "config", "AI"}` | 进程级模块依赖声明，与 `DEPENDS` 的链接依赖分属两套登记 |

### 3.2 构建目标 `mylib_ai_agent`

| 字段 | 取值 | 说明 |
|---|---|---|
| 目标类型 | `STATIC` | 静态库，不产生独立 DLL，符号解析发生在宿主可执行文件链接期 |
| 源文件 | `preset`、`context_builder`、`output_parser`、`perception_cv`、`embedded_tools`、`agent`、`tool_bridge`（`EXISTS` 探测登记） | 目录内现存七个 `.cpp` 全部在列 |
| 固定依赖 | `ai_client`、`ai_tool`、`file`、`parser`、`message` | `PUBLIC` 作用域，传递给宿主 |
| 条件依赖 | `CV` | 判定条件与后果见 §5.1 |
| 外部依赖 | `nlohmann_json::nlohmann_json`（`find_package` 命中时） | 供实现文件的 `nlohmann::json` |
| 编译选项 | 继承 `mylib_set_platform_*` 全局设置（`/utf-8`、`/MP`、`MYLIB_STATIC`） | 与其它模块一致 |

## 4. API 参考

### 4.1 进程模块登记

```cpp
namespace mylib::modules {
    inline void register_ai_agent_module();   // 登记 ai_agent
    inline void register_all_modules();       // 内含 register_ai_agent_module()
}
```

| 函数 | 行为 |
|---|---|
| `register_ai_agent_module()` | 构造 `module_meta`（见 §3.1）并交给 `module_loader::instance().register_module(meta)`，只登记不加载 |
| `register_all_modules()` | 按既定顺序登记全部模块，本模块紧跟 `register_ai_module()`；执行后仍需 `init_all_modules()` 才会真正加载 |

### 4.2 构建入口（`src/AI/agent/CMakeLists.txt`）

```cmake
find_package(OpenCV QUIET)
set(AI_AGENT_DEPENDS ai_client ai_tool file parser message)
if(OpenCV_FOUND AND EXISTS "${PROJECT_SOURCE_DIR}/src/CV/CMakeLists.txt")
    list(APPEND AI_AGENT_DEPENDS CV)
endif()

mylib_add_library(
    NAME ai_agent
    TYPE STATIC
    DEPENDS ${AI_AGENT_DEPENDS}
    SOURCES ${AI_AGENT_SOURCES}
)
```

| 元素 | 行为 |
|---|---|
| `DEPENDS` 列表 | 逐项展开为 `target_link_libraries(mylib_ai_agent PUBLIC mylib_<dep>)`（`cmake/ModuleHelpers.cmake`） |
| 条件分支命中 | 宿主无需在自己的 `CMakeLists.txt` 写 `mylib_CV`，默认感知适配器的 CV / OpenCV 符号由 `mylib_ai_agent` 传递解析 |
| 条件分支不命中 | `mylib_ai_agent` 不声明 CV，注入自实现感知的宿主不被强加 CV |
| `SOURCES` | 目录内存在的 `.cpp` 逐个加入；后续新增文件无需改 CMake 即被纳入 |

### 4.3 宿主侧最小接入 API

```cpp
namespace AI::llm {
    llm_config         load(const std::string& backend = "");   // res/llm_config.json + LLM_* 环境变量
    std::shared_ptr<llm_client> create_llm_client(const llm_config& config);
}

namespace AI::agent {
    Preset load_preset(const std::filesystem::path& dir = {});  // dir 空 → <exe 目录>/config
    agent_loop(std::shared_ptr<AI::llm::llm_client> main_client,
               std::shared_ptr<AI::llm::llm_client> helper_client,
               Preset preset, agent_config config = {}, EmbeddedToolOptions tool_options = {});
    void set_on_turn(on_turn_fn);
    void set_on_error(on_error_fn);
    void start();
    void submit(std::string text);
    void stop();
}
```

| 调用 | 时机与效果 |
|---|---|
| `load` / `create_llm_client` | 宿主构造引擎之前；返回 `nullptr` 表示后端名未注册，宿主应自行兜底 |
| `load_preset()` | 构造引擎之前；缺文件不抛异常，三份全缺给内置兜底 |
| `agent_loop` 构造 | 扫一次工具清单、注入执行器、注册五个内嵌工具、生成工具文档；留空的感知适配器回落默认工厂 |
| `set_on_turn` / `set_on_error` | 建议在 `start()` 之前设置；回调在工作线程发出，回调内不要做长耗时工作 |
| `start()` / `stop()` | `start()` 启动或重启；`stop()` 只置标志，在轮次边界生效 |
| `submit()` | 任意线程可调，入队即返；队列无界，工作线程在下一轮消费 |

## 5. 行为详解

### 5.1 构建期：条件依赖 CV 的判定

| 条件 | 判定时机 | 结果 | 宿主侧表现 |
|---|---|---|---|
| `OpenCV_FOUND` 且 `src/CV/CMakeLists.txt` 存在 | 配置期（`find_package(OpenCV QUIET)`） | `DEPENDS` 追加 `CV` | 用默认感知适配器的可执行文件链接通过，宿主 CMake 不写任何 CV / OpenCV |
| 任一不成立 | 同上 | `DEPENDS` 只保留五个固定依赖 | 配置与编译照常；触达默认适配器符号的宿主需自行补 CV |

不用 `if(TARGET mylib_CV)`：`cmake/Variables.cmake` 的 `MYLIB_MODULES_ADVANCED` 里 `AI` 排在 `CV` 之前，`src/AI/agent/CMakeLists.txt` 被处理时 `mylib_CV` 目标尚未创建，该条件恒为假。目标名的链接解析发生在生成期，因此 `DEPENDS CV` 里的 `mylib_CV` 前向引用有效（配置日志会打出 `依赖: …;CV`）。

### 5.2 运行期：配置与预设的查找顺序

| 数据 | 查找顺序 | 缺失后果 |
|---|---|---|
| LLM 配置 | 当前工作目录 `res/llm_config.json` → `default_backend` 选段 → `LLM_DEFAULT_BACKEND` / `LLM_DEFAULT_MODEL` / `LLM_API_KEY` / `LLM_BASE_URL` / `LLM_TIMEOUT` → 按后端的 `LLM_<BACKEND>_*` | 文件缺失按默认值继续；后端名未注册时 `create_llm_client` 返回 `nullptr` |
| 外援配置 | 控制台示例按 `LLM_HELPER_BACKEND`（可选 `LLM_HELPER_MODEL`）走同一 `load(backend)` 通道 | 未设置即不配外援，引擎照常轮转，外援字段留空且只告警一次 |
| 预设 | `<exe 目录>/config/character setting.md`、`rule.md`、`example.md`（`dir` 参数可覆盖） | 单文件缺失该段为空串；三份全缺用内置兜底并置 `used_builtin_fallback` |
| 脚本工具 | `<exe 目录>/res/tools/`（构造期扫描一次） | 目录不存在打 `_war` 并创建空目录，内嵌工具不受影响 |

> ⚠️ `llm_config` 的文件路径相对**当前工作目录**，预设路径相对 **exe 目录**。两者不一致时会出现「配置读不到、预设读到了」的组合，启动日志会分别打出 `配置文件 …（不存在）` 与预设目录，排查时先看这两行。

### 5.3 控制台宿主（`examples/智能体陪伴`）的生命周期与停机

| 阶段 | 主线程 | stdin 线程 | 工作线程（引擎） |
|---|---|---|---|
| 启动 | 打印配置 / 预设 / 引擎参数 → `start()` | 启动阻塞在 `std::getline` | 构造期扫工具、注册内嵌工具，随后进入 `step()` 轮转 |
| 交互 | 100ms 轮询 `g_quit` | 整行分流：命令或 `submit()` | 每轮结束在工作线程发出 `on_turn`，工具调用、摘要、回答、外援逐段打印 |
| 硬错 | 收到 `on_error` 打印原因 | 不受影响 | 故障停：置停止标志，等待宿主 `/start` 或退出 |
| 停机 | `stop()` → 最多等 120s 轮次边界（跨过即打「已跨过轮次边界退出」，到期未跨则如实报告后退出）→ 打印总轮次与记忆槽 → 退出 | `/quit` / `/exit` 或 stdin EOF 置 `g_quit` 后退出循环 | 跨过轮次边界后 `running()` 变 `false` |

Ctrl+C 与 `/quit` 走同一条路径：信号处理器只置 `g_quit`，真正的 `stop()` 与收尾仍由主线程完成，因此不依赖异步信号安全。

### 5.4 轮间节奏

`agent_config` 默认 `min_interval_ms = 0`，`run()` 的 `if (m_config.min_interval_ms > 0)` 分支不进入，轮与轮之间没有等待；模型若要降速，用内嵌工具 `sleep`（上限 `sleep_cap_ms`，默认 60000ms，超出被夹取并如实回报）自行控制节奏。

> ⚠️ 无间隔 + 框架不自停意味着只要 LLM 可用，本地与服务端会被持续占用。演示或联调时用 `/quit` 或 Ctrl+C 收尾，长跑宿主必须自己决定何时 `stop()`。

> ⚠️ LLM 不可达时按指数退避重试（`llm_retry=3`，基数 200ms，上限 5000ms），耗尽即 `on_error(llm_failed)` 故障停；有输出但摘要按 `summary_retry=3` 重试仍为空则 `on_error(summary_empty)` 故障停。这两种停是设计内行为，不是进程崩溃。

## 6. 旧版兼容接口

无。

## 7. 完整示例

`examples/智能体陪伴/main.cpp` 的核心骨架（可直接编译的最小接入，去掉命令分流后与该文件同构）：

```cpp
#include "AI/agent/agent.hpp"
#include "AI/agent/preset.hpp"
#include "AI/client/factory.h"

#include <iostream>
#include <memory>

int main() {
    // 1) 主 LLM：res/llm_config.json + LLM_* 环境变量；返回空即后端未注册
    auto main_client = AI::llm::create_llm_client(AI::llm::llm_config::load());
    if (!main_client) return 1;

    // 2) 外援可空：不设 LLM_HELPER_BACKEND 就传 nullptr
    std::shared_ptr<AI::llm::llm_client> helper_client;

    // 3) 预设：<exe 目录>/config，三份全缺时内置兜底
    AI::agent::Preset preset = AI::agent::load_preset();

    // 4) 引擎配置默认即「轮间无最小间隔」
    AI::agent::agent_config config;

    // 5) 构造 + 回调 + 启动
    auto* loop = new AI::agent::agent_loop(main_client, helper_client, preset, config);
    loop->set_on_turn([](const AI::agent::agent_turn& t) {
        std::cout << "第 " << t.round << " 轮\n"
                  << "[回答] " << t.answer << "\n"
                  << "[摘要] " << t.summary << std::endl;
    });
    loop->set_on_error([](const AI::agent::agent_error& e) {
        std::cout << "硬错: " << e.message << std::endl;   // 故障停前调用一次
    });
    loop->start();

    // 6) 交互：真实宿主把 submit 放到输入线程，这里同步演示
    std::string line;
    while (std::getline(std::cin, line) && line != "/quit") {
        if (!line.empty()) loop->submit(line);
    }

    loop->stop();   // 轮次边界生效，随后可安全收尾
    return 0;
}
```

预期输出（实跑一：`examples/智能体陪伴` 的 `agent_companion.exe`，本地 LM Studio 后端，环境变量 `LLM_DEFAULT_BACKEND=lmstudio`、`LLM_DEFAULT_MODEL=prism-ml/bonsai-27b`，启动后 stdin 插入一条指令）：

```text
━━ 第 1 轮 ━━  llm调用=1  摘要重试=0
[输入] 请严格按下面的格式输出，不要输出其它内容：先一行 [工具] {"name":"sleep","args":{"ms":500}} ，换行后一行 [回答] 用一句中文向我问好，换行后一行 [摘要]  …(全文 226 字符)
[工具] sleep {"ms":500} → 已执行
        结果: {"data":{"action":"sleep","cap_ms":60000.0,"clamped":false,"requested_ms":500.0,"slept_ms":500.0},"status":"success"}
[摘要] 已调用 sleep 500 毫秒；本轮仅执行用户指定的休眠指令，当前无具体任务上下文；下一步依赖用户提供的实际业务指令或屏幕状态变化来推进工作。
[回答] 你好，已按指示休眠短暂时间，随时准备接续你的工作。
```

停机汇总（实跑二：换用 `qwen2.5-0.5b-instruct`，`/quit` 后 10.8 秒退出）：

```text
收到 /quit → 停止引擎…
—— 停机 —— 工作线程已跨过轮次边界退出  总轮次=6
```

备注：两段样张都是 `agent_companion.exe` 的真实输出，取自同一台机器上本地 LM Studio 后端的两次实跑。`[摘要]`、`[回答]` 的文案由模型产生，模型不同内容就不同；同一台机器上还实跑出过 `summary_empty` 硬错回调与静默轮（`[解析失败→按空输出继续]`），都属框架的既定行为。代码片段由 `examples/智能体陪伴/main.cpp` 裁剪而来，可直接编译的完整版本以该文件为准。

## 8. 常见问题

**可执行文件链接时报 CV 符号无法解析（LNK2001）？** 说明本次构建里 `mylib_ai_agent` 的条件依赖没有命中：确认 `find_package(OpenCV)` 是否找到 OpenCV、`src/CV/CMakeLists.txt` 是否在源码树内。命中后宿主不需要写 `mylib_CV`，因为 `PUBLIC` 依赖会传递过去；配置日志的 `[模块] ai_agent 依赖: …;CV` 可以直接确认。

**没有 `config/` 预设目录还能跑吗？** 能。`load_preset()` 三份文件全缺时返回内置兜底文本并置 `used_builtin_fallback=true`，启动横幅会打印「三段文件全缺 → 使用内置兜底预设」，引擎行为不受影响。

**读不到 `llm_config.json` 会怎样？** `llm_config::load()` 对文件缺失与解析异常都是容错的，回落默认值后再套用 `LLM_*` 环境变量。横幅里的 `配置文件 …（不存在）` 是提示不是错误；真正的失败发生在请求阶段，表现为退避重试后的 `llm_failed` 故障停。

**为什么进程一直在调用 LLM？** 框架按设计不自停：没有轮数比较，也没有完成判据，唯一出口是宿主 `stop()` 或模型侧硬错。`min_interval_ms` 默认 0，轮间无间隔；要降速让模型用 `sleep` 工具，或由宿主设置 `agent_config::min_interval_ms`。

**停机时要不要 join 输入线程？** 控制台示例里输入线程可能永久阻塞在 `std::getline`（例如 Ctrl+C 场景），因此示例先 `stop()` 并轮询到 `running()==false`，再 `detach()` 输入线程并退出；引擎对象在 `stop()` 之后析构是安全的，不要在未 `stop()` 时直接析构仍可能被 `submit()` 触达的引擎。

**回调里能做重活吗？** 不要。`on_turn` / `on_error` 都在引擎工作线程发出，回调阻塞多久轮转就停多久；打印这类轻操作没问题，长耗时工作应转投宿主自己的线程。
