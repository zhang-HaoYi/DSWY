# communication / llama llama_server 开发手册

> **定位**：llama-server 子进程生命周期门面（PIMPL）——启动、就绪轮询、停止与状态/句柄管理。
> 模块文件：声明 `include/communication/llama/llama_server.hpp`（实现 `src/communication/llama/llama_server.cpp`，细节在 `detail/server_process.*`）
> 命名空间：`comm::llama`
> 职责：argv 化启动（comm::ProcessPipe，不经文本 shell）、/health 就绪轮询（超时 + 进程死亡检测）、优雅停机 + 强制兜底、状态/句柄/PID 管理。
> 交叉：HTTP 接口 [llama_api.md](./llama_api.md)、总览 [README.md](./README.md)；进程管道底座 [../process_pipe.md](../process_pipe.md)。

## 目录

- [1 模块定位](#1-模块定位)
- [2 API 参考](#2-api-参考)
- [3 状态机与停机时序](#3-状态机与停机时序)
- [4 完整示例](#4-完整示例)
- [5 常见问题](#5-常见问题)

## 1 模块定位

进程管道与 HTTP 传输均为实现细节：本头不引入 `communication/process_pipe.hpp`，也不引入 detail 头（公共头约束）。PIMPL，不可拷贝、可移动；单线程使用。

## 2 API 参考

```cpp
llama_result<void> start(const ServerConfig& config);
llama_result<void> wait_ready();
llama_result<void> wait_ready(int timeout_ms, int interval_ms,
                              std::shared_ptr<HttpTransport> transport = nullptr);
llama_result<StopReport> stop();
ServerState state() const noexcept;
bool process_alive() const;
unsigned long process_exit_code() const;
unsigned long process_id() const;
void* native_process_handle() const;
const ServerConfig& config() const noexcept;
LlamaApi api(std::shared_ptr<HttpTransport> transport = nullptr) const;
```

| API | 处理流程（与实现一致） |
|---|---|
| `start(config)` | executable_path 必填、port 须 1..65535；可执行文件先做存在性校验（executable_not_found）；进程仍在运行时重复 start 返回 invalid_state；上一轮已停止/失败后允许再次 start（重新拉起）。argv 由 detail::server_process 的 build_server_argv 构造（数值字段 0 不生成对应开关，extra_args 原样单参透传） |
| `wait_ready()`（无参） | 用 config 的 ready_timeout_ms（默认 30000）/ready_interval_ms（默认 100）轮询 |
| `wait_ready(timeout_ms, interval_ms, transport)` | 每次轮询先查进程存活：进程退出返回 process_not_running 并把状态置 failed；传输错误按未就绪重试；总超时返回 timeout |
| `stop()` | shutdown_path 非空时先 POST 该端点（默认 /admin/shutdown），在 stop_grace_ms（默认 3000）内等进程自行退出；端点缺失/非 2xx/等待超时一律强制兜底（ProcessPipe::stop，先等 1s 再强杀）。幂等：已停止的实例再次 stop 返回 was_running=false 的成功；未启动返回 invalid_state |
| `process_exit_code()` | 未退出/未知为 0；强停后为停止方写入值 |
| `native_process_handle()` | Windows 为 HANDLE，POSIX 为 pid 转指针；无则 nullptr |
| `api(transport)` | 取本进程 HTTP 接口面；未 start 时按配置默认值（127.0.0.1:8080）构造 |

## 3 状态机与停机时序

状态机（`ServerState`，llama_types.hpp）：

```text
idle --start--> running --stop()--> stopping --> stopped
                     |                 |
                     |（等待就绪期间退出 / 强停失败）
                     v
                   failed  --start--> running（failed 可再次 start）
```

停机时序（stop 的三段）：

1. 优雅尝试：POST shutdown_path（2xx 才算发出成功）→ 在 stop_grace_ms 内等待进程自行退出；
2. 强制兜底：端点缺失 / 请求失败 / 等待超时 → ProcessPipe::stop（先等 1s 再强杀）；
3. 结果上报：StopReport.graceful 标记是否优雅停机、was_running 标记调用时进程是否仍在运行。

析构：若进程仍存活只做强制停止，不发 HTTP，保证析构快速返回（优雅停机请显式调用 stop）。

## 4 完整示例

```cpp
#include "communication/llama/llama_server.hpp"

comm::llama::LlamaServer server;
comm::llama::ServerConfig cfg;
cfg.executable_path = "D:/llama/llama-server.exe";
cfg.model_path = "D:/models/qwen.gguf";
cfg.port = 8080;
cfg.ctx_size = 4096;                              // 生成 --ctx-size 4096
cfg.extra_args = {"--n-gpu-layers", "99"};        // 原样透传，含空格/元字符也按单参数传递
if (auto s = server.start(cfg); !s.ok()) return 1;
if (auto r = server.wait_ready(); !r.ok()) { server.stop(); return 1; }

auto reply = server.api().complete([] {
    comm::llama::CompletionRequest req;
    req.prompt = "写一首诗";
    req.temperature = 0.7f;
    return req;
}());
// reply.value().content / stop_reason / tokens_predicted

auto report = server.stop();                      // report.value().graceful / was_running
```

## 5 常见问题

- **stop() 立即走强制兜底**：llama-server 主线版本没有 shutdown HTTP 端点，这是设计内行为不是故障；ServerConfig::shutdown_path 置空可跳过优雅尝试。
- **重复 start 报 invalid_state**：running 态不允许再次 start；failed/stopped 后允许重新拉起。
- **wait_ready 返回 process_not_running**：等待就绪期间子进程已退出（如模型路径非法），状态置 failed；先查 executable_path 与 model_path。
- **测试不需要真实 llama.cpp**：库级测试 `test_llama`（tests/communication/llama/）用 `--fixture-server` 夹具（本程序自复用为子进程，提供延迟就绪/拒绝停机/快速退出/截断响应等剧本）与 mock 传输。
