# communication / llama —— llama-server 子进程生命周期与 HTTP 接口手册

> **定位**：comm 反哺的 llama IPC 面开发手册总览——llama-server 子进程生命周期（启动/探活/停机）+ 对它的 HTTP 薄封装，供灵枢 `--llama`/`--install` 命令链与未来推理调用。
> 模块文件：`include/communication/llama/`（6 公共头 + detail 4 头）+ `src/communication/llama/`（同名实现）
> 命名空间：`comm::llama`（detail 层在 `comm::llama::detail`）
> CMake 目标：`dswy_communication_llama`（`src/communication/CMakeLists.txt` 注册，独立目标可单独构建，仅 PUBLIC 依赖 `communication`，不链任何 UI/示例目标）
> 交叉：生命周期门面 [llama_server.md](./llama_server.md)、HTTP 客户端 [llama_api.md](./llama_api.md)；姊妹模块 [../git/git_client.md](../git/git_client.md)；源码侧 README `include/communication/llama/README.md`。

## 目录

- [1 最小开始](#1-最小开始)
- [2 模块概述](#2-模块概述)
- [3 类型与错误速查](#3-类型与错误速查)
- [4 分册索引](#4-分册索引)
- [5 注意事项](#5-注意事项)

## 1 最小开始

构建与测试（`<build树>` 换成你的构建目录）：

```bash
# 只编库目标
cmake --build <build树> --config Release --target dswy_communication_llama

# 编库级测试（连带编库；自包含夹具，不需要真实 llama.cpp）
cmake --build <build树> --config Release --target test_llama
cmake --build <build树> --config Release --target test_llama_stream_transport

# 跑库级测试（CTest 退出码 0 = 全部通过）
ctest --test-dir <build树> -C Release -R "^test_llama" --output-on-failure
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

## 2 模块概述

| 能力 | 入口 | 说明 |
|------|------|------|
| 子进程生命周期 | `LlamaServer` | argv 化启动（`comm::ProcessPipe`，不经文本 shell）、`/health` 就绪轮询（超时 + 进程死亡检测）、优雅停机 + 强制兜底、状态/句柄/PID 管理 |
| HTTP 接口封装 | `LlamaApi` | health / wait_ready / props_json / complete 四个高层方法 + get / post 通用扩展点 |
| 传输层抽象 | `HttpTransport` | 可注入、可 mock；默认实现内置最小 HTTP/1.1 客户端（detail/socket_transport），不依赖 httplib、不依赖 network 模块 |
| 流式传输 | `StreamTransport` | 并列于收齐式 HttpTransport；send 期间逐块读、按 SSE 事件回调；绕开 http_client 的 chunked 4096 截断，不依赖 EOF |
| 编解码细节 | `detail/http_codec` / `detail/json_field` / `detail/stream_codec` | 请求序列化、响应解析（Content-Length 与 chunked）、顶层 JSON 字段提取、增量 chunked 解码与 SSE 事件解析 |

设计要点：

- **生命周期与传输分离**：LlamaServer 只管进程与状态机，HTTP 全部经 LlamaApi；LlamaApi 只依赖抽象 HttpTransport。
- **错误模型**：`llama_result<T> = dswy::result<T, LlamaError>` + ADL `error_message`；HTTP 状态码不是传输错误（health 对 503 返回 ready=false 的成功），高层方法才把非 2xx 映射为 http_error。
- **就绪语义**：每轮先查进程存活再打 /health——进程死亡立刻返回 process_not_running（状态置 failed），传输错误按未就绪重试，总超时返回 timeout。
- **停机语义**：stop() 先 POST shutdown_path（默认 /admin/shutdown，可配置、置空则跳过），在 stop_grace_ms 内等进程自行退出；否则强制兜底（ProcessPipe::stop，先等 1s 再强杀）。析构只做强制兜底、不发 HTTP。

## 3 类型与错误速查

值类型（`include/communication/llama/llama_types.hpp`）：`ServerConfig`（executable_path/model_path/host/port/ctx_size/threads/extra_args/working_dir/shutdown_path/ready_timeout_ms=30000/ready_interval_ms=100/stop_grace_ms=3000）、`ServerState`（idle/running/stopping/stopped/failed）、`StopReport`（graceful/was_running）、`HealthReport`（ready/status_code/status/body）、`CompletionRequest`（prompt/n_predict/temperature/stop）、`CompletionResponse`（content/stop_reason/tokens_predicted/raw_json）。

错误（`llama_error.hpp`，13 值，首项 success=0）：invalid_argument / not_found / executable_not_found / process_start_failed / process_not_running / invalid_state / timeout / connection_failed / request_failed / parse_error / http_error / internal_error。

## 4 分册索引

| 分册 | 覆盖头 | 内容 |
|------|--------|------|
| [llama_server.md](./llama_server.md) | `llama_server.hpp` | LlamaServer：start/wait_ready/stop/状态与句柄管理、状态机、停机时序 |
| [llama_api.md](./llama_api.md) | `llama_api.hpp` + `llama_transport.hpp` | LlamaApi 四高层方法 + get/post 扩展点；HttpTransport 抽象与默认 socket 传输 |
| [llama_stream_transport.md](./llama_stream_transport.md) | `llama_stream_transport.hpp` + `detail/stream_codec.hpp` | 通用流式 HttpTransport 反哺：SSE 事件回调、增量 chunked 解码、超 4096 分块不截断 |

> 纯类型/错误头按母本惯例在本页速查（llama_types/llama_error），不单独成册。

## 5 注意事项

- **不依赖真实 llama.cpp**：库级测试用 `test_llama --fixture-server` 夹具（自复用为子进程）与注入 mock，自包含可重复。
- **优雅停机依赖服务端点**：llama-server 主线版本没有 shutdown HTTP 端点，stop() 会立即走强制兜底（设计内行为）；带 /admin/shutdown 的服务（如灵枢后端）走优雅路径。
- **线程约束**：LlamaServer / LlamaApi 非线程安全，单线程使用；每线程各自构造 LlamaApi 实例。
- **默认传输定位**：收齐式传输面向本机小 JSON 报文，Connection: close 每请求一连；流式响应（stream=true）走并列的 StreamTransport（`make_stream_socket_transport`），大文件下载仍不在能力范围。
- **就绪 ≠ 存活**：process_alive() 只说明进程在，health().ready 才说明模型加载完成。
- **公共头约束**：公共头不得 include `communication/process_pipe.hpp` 或 detail 头；detail 头符号跨 TU（含单测）使用，以 `DSWY_API` 导出（非对外承诺 API）。
