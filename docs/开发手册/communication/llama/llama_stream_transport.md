# communication / llama llama_stream_transport 开发手册

> **定位**：通用流式 HTTP 传输反哺（SSE）——在 send 期间逐块读取响应体、按 SSE 事件解析并回调，作为 HttpTransport 收齐式实现之外的并列能力。
> 模块文件：声明 `include/communication/llama/llama_stream_transport.hpp`、`include/communication/llama/detail/stream_codec.hpp`（实现 `src/communication/llama/stream_socket_transport.cpp` 与 `detail/stream_codec.cpp`）
> 命名空间：`comm::llama`（detail 层在 `comm::llama::detail`）
> 职责：绕开 http_client 的 chunked 4096 静默截断缺陷，直接走 socket 读；按 SSE 事件边界判结束，不依赖对端 EOF；不改变既有收齐式 HttpTransport 行为。
> 交叉：收齐式传输 [llama_api.md](./llama_api.md) 第 3 节、总览 [README.md](./README.md)。

## 目录

- [1 最小开始](#1-最小开始)
- [2 API 参考](#2-api-参考)
- [3 事件与结束语义](#3-事件与结束语义)
- [4 实现机制](#4-实现机制)
- [5 常见问题](#5-常见问题)

## 1 最小开始

构建与测试（`<build树>` 换成你的构建目录）：

```bash
cmake --build <build树> --config Release --target mylib_communication_llama
cmake --build <build树> --config Release --target test_llama_stream_transport
ctest --test-dir <build树> -C Release -R "^test_llama_stream_transport$" --output-on-failure
```

最小可运行示例：

```cpp
#include "communication/llama/llama_stream_transport.hpp"

comm::llama::HttpRequest request;
request.host = "127.0.0.1";
request.port = 8080;
request.method = "POST";
request.path = "/completion";
request.body = R"({"prompt":"你好","stream":true})";
request.content_type = "application/json";

auto transport = comm::llama::make_stream_socket_transport();
auto result = transport->send_stream(
    request,
    [](const comm::llama::StreamEvent& event) {
        if (event.type == comm::llama::StreamEvent::Type::data) {
            // event.data 为一个完整 SSE 事件（多行 data 以换行拼接）
        } else if (event.type == comm::llama::StreamEvent::Type::done) {
            // 流结束
        }
    });
```

## 2 API 参考

```cpp
struct StreamEvent {
    enum class Type { data, done, error };
    Type type = Type::data;
    std::string data;
};

using StreamCallback = std::function<void(const StreamEvent&)>;

class MYLIB_API StreamTransport {
    virtual llama_result<void> send_stream(const HttpRequest& request,
                                           StreamCallback callback) = 0;
};

MYLIB_API std::shared_ptr<StreamTransport> make_stream_socket_transport();
```

| 接口 | 处理流程（与实现一致） |
|------|------------------------|
| `send_stream(request, callback)` | 校验参数；非阻塞 connect + select + SO_ERROR；发请求；逐块读响应头与体；chunked 增量解码或 Content-Length 定界；SSE 按空行分派事件；每个完整事件回调一次 |
| 返回值 | 成功仅表示请求已被接受并开始流式处理；流末 / 错误均通过回调的 done / error 事件通知 |
| 回调事件 | `data`（含一行或多行 data 拼接）、`done`（流结束）、`error`（解析失败） |

## 3 事件与结束语义

| 事件 | 触发条件 |
|------|----------|
| `data` | 解析器遇到空行（事件边界），多行 data 字段按规范以换行拼接；末尾无空行的残留事件在流结束时冲刷派发 |
| `done` | chunked 收到 0 长度终止块，或 Content-Length 收满；回调 done 后传输结束 |
| `error` | chunked 分块长度非法、响应体结构非法等；随后 send_stream 返回 parse_error |

不依赖 EOF：流式实现仅按 chunked 终止块 / Content-Length 判定结束，避免 ProcessPipe::detach 句柄继承导致 stdout 无 EOF 时挂死（见 `src/communication/core/process_pipe.cpp`）。

## 4 实现机制

| 组件 | 位置 | 说明 |
|------|------|------|
| `ChunkedDecoder` | `detail/stream_codec.hpp` / `detail/stream_codec.cpp` | 增量分块解码，状态在多次 feed 间保持；跨 recv 边界拼接分块长度行与数据；超过 4096 字节的分块不被截断 |
| `SseParser` | `detail/stream_codec.hpp` / `detail/stream_codec.cpp` | 按换行拆分，收集空行之前的 data 行，忽略 event/id/retry 与注释行 |
| `StreamSocketTransport` | `src/communication/llama/stream_socket_transport.cpp` | 复用 `detail::build_request_bytes` 生成请求；先解析头部，再按读取块喂给解码链；不引入新第三方依赖 |
| 收齐式兼容 | `detail/socket_transport.cpp` / `HttpTransport` | 既有收齐式 transport 完全不变；流式是并列新接口，不改 `make_socket_transport()` 行为 |

## 5 常见问题

- **与收齐式的区别**：`HttpTransport::send` 等待完整响应体后一次返回；`StreamTransport::send_stream` 边读边回调，不堆叠完整响应体。
- **为什么不用 http_client**：其 chunked 实现只读首个 4096 字节缓冲且按 Content-Length 判定，超长分块被静默截断；本实现直接走 socket 规避。
- **事件边界**：SSE 以空行分隔；仅 `data:` 行进入事件数据，`event:`/`id:`/`retry:` 与冒号开头注释行忽略。
- **测试**：`test_llama_stream_transport`（tests/communication/llama/）覆盖增量 chunked 解码、SSE 事件边界、多行 data、超 4096 字节分块回环回调与连接拒绝；`test_llama` 不回归。
