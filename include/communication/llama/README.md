# communication / llama —— llama-server 子进程生命周期与 HTTP 接口

> 位置：`include/communication/llama/`（公共头）+ `src/communication/llama/`（实现，细节在 `detail/`）
> 命名空间：`comm::llama`（detail 层在 `comm::llama::detail`）
> CMake 目标：`dswy_communication_llama`（`dswy_add_library`，仅 PUBLIC 依赖 `communication`，不链任何 UI/示例目标）

## 模块概述

本模块是 comm 反哺的 llama IPC 面：**llama-server 子进程生命周期 + 对它的 HTTP 薄封装**，供 `--llama`/`--install` 命令链与未来推理调用。本阶段不含真实推理业务，也不依赖真实 llama.cpp 可执行文件（那是后续 T6 的事）。

| 能力 | 入口 | 说明 |
|------|------|------|
| 子进程生命周期 | `LlamaServer` | argv 化启动（`comm::ProcessPipe`，不经文本 shell）、`/health` 就绪轮询（超时 + 进程死亡检测）、优雅停机 + 强制兜底、状态/句柄/PID 管理 |
| HTTP 接口封装 | `LlamaApi` | `health` / `wait_ready` / `props_json` / `complete` 四个高层方法 + `get` / `post` 通用扩展点，返回结构化结果与 `LlamaError` |
| 传输层抽象 | `HttpTransport` | 可注入、可 mock；默认实现是内置最小 HTTP/1.1 客户端（`detail/socket_transport`），**不依赖 httplib、不依赖 network 模块** |
| 编解码细节 | `detail/http_codec` / `detail/json_field` | 请求序列化、响应解析（Content-Length 与 chunked）、顶层 JSON 字段提取与字面量编码 |

设计要点：

- **生命周期与传输分离**：`LlamaServer` 只管进程与状态机，HTTP 全部经 `LlamaApi`；`LlamaApi` 只依赖抽象 `HttpTransport`。测试用注入的 mock 编排响应，也可把传输指向任意端点。
- **错误模型**：统一 `llama_result<T> = dswy::result<T, LlamaError>` + ADL `error_message`；HTTP 状态码不是传输错误（`health` 对 503 返回 `ready=false` 的成功），高层方法（`complete`/`props_json`）才把非 2xx 映射为 `http_error`。
- **就绪语义**：`LlamaServer::wait_ready` 每轮先查进程存活再打 `/health`——进程死亡立刻返回 `process_not_running`（状态置 `failed`），传输错误按未就绪重试，总超时返回 `timeout`。
- **停机语义**：`stop()` 先 POST `shutdown_path`（默认 `/admin/shutdown`，可配置、置空则跳过），在 `stop_grace_ms` 内等进程自行退出；端点缺失/非 2xx/等待超时一律**强制兜底**（`ProcessPipe::stop`，先等 1s 再强杀）。析构只做强制兜底、不发 HTTP，保证析构快速返回。

## 最小开始

构建（复用仓库基线配置；`build/t2` 为 T2 专属构建树示例）：

```text
cmake -S . -B build/t2 -G "Visual Studio 18 2026" -A x64 ^
  -DCMAKE_TOOLCHAIN_FILE=E:/Environment/c++/vcpkg/scripts/buildsystems/vcpkg.cmake ^
  -DDSWY_VCPKG_ROOT=E:/Environment/c++/vcpkg -DDSWY_BUILD_TESTS=ON
cmake --build build/t2 --config Release --target dswy_communication_llama
```

最小可运行示例（启动 → 等就绪 → 推理 → 停止）：

```cpp
#include "communication/llama/llama_server.hpp"

comm::llama::ServerConfig config;
config.executable_path = "D:/llama/llama-server.exe";   // llama-server 可执行文件（UTF-8）
config.model_path = "D:/models/qwen.gguf";
config.port = 8080;

comm::llama::LlamaServer server;
if (auto started = server.start(config); !started.ok()) {
    return 1;                                           // started.error_string() 给出中文原因
}
if (auto ready = server.wait_ready(); !ready.ok()) {    // 超时 / 进程死亡均带原因
    server.stop();
    return 1;
}
comm::llama::CompletionRequest request;
request.prompt = "你好";
request.n_predict = 64;
auto reply = server.api().complete(request);            // reply.value().content 为生成文本
auto stopped = server.stop();                           // 优雅停机，失败自动强制兜底
```

运行库级测试（自包含夹具，不需要真实 llama.cpp，CTest 退出码 0）：

```text
cmake --build build/t2 --config Release --target test_llama
ctest --test-dir build/t2 -C Release -R "^test_llama$" --output-on-failure
```

## 核心类与函数表

| 类型 / 函数 | 头文件 | 关键成员 | 说明 |
|-------------|--------|----------|------|
| `LlamaError` | `llama_error.hpp` | 十一项枚举 | 模块领域错误；`error_string()` 经 ADL 输出中文描述，`to_dswy_error()` 映射项目级错误码（旧名 `to_mylib_error()` 在别名区内联转发） |
| `llama_result<T>` | `llama_error.hpp` | `ok()` / `value()` / `error_string()` | 统一返回类型别名 |
| `ServerConfig` | `llama_types.hpp` | `executable_path`、`model_path`、`host/port`、`ctx_size/threads`、`extra_args`、`shutdown_path`、`ready_timeout_ms`、`ready_interval_ms`、`stop_grace_ms` | 启动与运行配置；数值 0 表示省略对应命令行开关 |
| `ServerState` | `llama_types.hpp` | `idle/running/stopping/stopped/failed` | 进程状态机（含 `operator<<`） |
| `StopReport` | `llama_types.hpp` | `graceful`、`was_running` | `stop()` 结构化结果 |
| `HealthReport` | `llama_types.hpp` | `ready`、`status_code`、`status`、`body` | `/health` 结构化结果（503 = 未就绪的成功） |
| `CompletionRequest` | `llama_types.hpp` | `prompt`、`n_predict`、`temperature`、`stop` | 推理请求；负值/空值字段不写入 JSON |
| `CompletionResponse` | `llama_types.hpp` | `content`、`stop_reason`、`tokens_predicted`、`raw_json` | 推理响应（兼容旧字段名 `stop`，原始体保底） |
| `HttpTransport` | `llama_transport.hpp` | `send(HttpRequest)` | 传输层抽象（虚基类）；`HttpRequest` 携带目标地址与总超时 |
| `make_socket_transport()` | `llama_transport.hpp` | — | 默认传输工厂：内置最小 HTTP/1.1 客户端，每次请求独立建连 |
| `LlamaApi` | `llama_api.hpp` | `health()`、`wait_ready()`、`props_json()`、`complete()`、`get()`、`post()`、`base_url()` | 单端点 HTTP 客户端；`get/post` 为扩展点（非 2xx 原样透传） |
| `LlamaServer` | `llama_server.hpp` | `start()`、`wait_ready()`、`stop()`、`state()`、`process_alive()`、`process_exit_code()`、`process_id()`、`native_process_handle()`、`api()` | 生命周期门面（PIMPL，不暴露进程管道头） |

## 文件结构树

```
include/communication/llama/
├── llama_error.hpp          # LlamaError / llama_result / error_message（ADL）
├── llama_types.hpp          # ServerConfig / ServerState / StopReport / 健康与推理结果类型
├── llama_transport.hpp      # HttpRequest / HttpResponse / HttpTransport 抽象 + 默认传输工厂
├── llama_api.hpp            # LlamaApi（health/wait_ready/props/complete/get/post）
├── llama_server.hpp         # LlamaServer 生命周期门面（PIMPL）
├── README.md                # 本文件
└── detail/                  # 实现细节头（跨 TU/单测使用故以 DSWY_API 导出，非对外承诺 API；公共头不得包含）
    ├── http_codec.hpp       # 请求序列化 / 响应解析 / chunked 解码 / 收齐判定
    ├── json_field.hpp       # 顶层字段提取（字符串/整数）+ JSON 字面量编码
    └── server_process.hpp   # ServerProcess（ProcessPipe 薄包装）+ build_server_argv

src/communication/llama/     # 同名实现（*.cpp + detail/*.cpp）
tests/communication/llama/   # test_llama.cpp（debug::test，自包含夹具）
```

## 使用示例

```cpp
// 1) 只要 HTTP 面（不管理进程）：探活 + 就绪轮询 + 推理
comm::llama::LlamaApi api("127.0.0.1", 8080);
auto health = api.health();                      // 503 也算成功：health.value().ready == false
auto ready = api.wait_ready(30000, 100);         // 超时返回 LlamaError::timeout

comm::llama::CompletionRequest req;
req.prompt = "写一首诗";
req.temperature = 0.7f;
req.stop = {"###"};
auto reply = api.complete(req);
// reply.value().content / stop_reason / tokens_predicted / raw_json

// 2) 扩展新端点不动调用方：直接用 get/post 通用扩展点
auto raw = api.get("/metrics");                  // 非 2xx 也返回成功，用 raw.value().ok() 判定
auto posted = api.post("/admin/shutdown", "");   // 停机端点即这么调

// 3) 注入 mock 传输（单测/仿真）：派生 HttpTransport 实现 send() 即可
struct MyMockTransport : comm::llama::HttpTransport {
    comm::llama::llama_result<comm::llama::HttpResponse> send(
        const comm::llama::HttpRequest& request) override {
        // 返回编排好的状态码/体，或 connection_failed 等传输错误
        return comm::llama::llama_result<comm::llama::HttpResponse>::failure(
            comm::llama::LlamaError::connection_failed, "mock");
    }
};
auto mock = std::make_shared<MyMockTransport>();
comm::llama::LlamaApi simulated("127.0.0.1", 8080, mock);

// 4) 生命周期完整链路
comm::llama::LlamaServer server;
comm::llama::ServerConfig cfg;
cfg.executable_path = "D:/llama/llama-server.exe";
cfg.model_path = "D:/models/qwen.gguf";
cfg.port = 8080;
cfg.extra_args = {"--n-gpu-layers", "99"};       // 原样透传，元字符按单参数传递
server.start(cfg);
server.wait_ready();                             // 进程死亡/超时均带原因返回
auto report = server.stop();                     // report.value().graceful 标记是否优雅停机
```

## 依赖关系

| 方向 | 内容 |
|------|------|
| 依赖 | `communication`（`comm::ProcessPipe` 进程管道、`dswy_message` 日志随之传递） |
| 被依赖 | 无（不参与 communicate 分发/注册器；不进根 CMake 伞状目标，独立目标可单独构建） |
| 明确不引入 | httplib / nlohmann_json / network 模块 / 任何新外部依赖；不下载、不构建 llama.cpp |

## 注意事项

- **不依赖真实 llama.cpp**：本阶段仓库里没有 llama-server 可执行文件；库级测试用 `test_llama --fixture-server` 夹具（本程序自复用为子进程，提供延迟就绪/拒绝停机/快速退出/截断响应等剧本）与注入 mock，自包含、可重复。
- **优雅停机依赖服务端点**：llama-server 主线版本没有 shutdown HTTP 端点，`stop()` 会立即走强制兜底（这是设计内行为，不是故障）；带 `/admin/shutdown` 的服务（如灵枢后端）走优雅路径。`ServerConfig::shutdown_path` 置空可跳过优雅尝试。
- **线程约束**：`LlamaServer` / `LlamaApi` 非线程安全，单线程使用；每个线程需要时各自构造 `LlamaApi` 实例（对象廉价，每次请求独立建连）。
- **默认传输的定位**：面向本机小 JSON 报文（health/props/completion），`Connection: close` 每请求一连；大文件下载、流式响应（`stream=true`）不在其能力范围，需要时注入自定义 `HttpTransport`。
- **就绪 ≠ 存活**：`process_alive()` 只说明进程在，`health().ready` 才说明模型加载完成；`wait_ready` 同时覆盖两者。
- **公共头约束**：本目录公共头不得 include `communication/process_pipe.hpp` 或 `detail/` 头；进程管道只出现在 `detail/server_process`；detail 头符号跨 TU（含单测）使用，以 `DSWY_API` 导出（非对外承诺 API）。
- **C8 独立目标**：`dswy_communication_llama` 只链 `communication`，不链接任何 UI/示例目标；注册于 `src/communication/CMakeLists.txt`，可单独构建。
