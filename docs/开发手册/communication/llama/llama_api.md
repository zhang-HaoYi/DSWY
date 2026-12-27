# communication / llama llama_api 开发手册

> **定位**：llama-server HTTP 接口薄封装（LlamaApi）+ 传输层抽象（HttpTransport / 默认 socket 传输）。
> 模块文件：声明 `include/communication/llama/llama_api.hpp`、`llama_transport.hpp`（实现 `src/communication/llama/llama_api.cpp` 与 `detail/http_codec.*`、`detail/json_field.*`、`detail/socket_transport.cpp`）
> 命名空间：`comm::llama`
> 职责：health 探活 / 就绪轮询 / props 状态查询 / completion 推理四个高层方法，外加 get/post 两个通用扩展点；传输层可注入可 mock。
> 交叉：生命周期门面 [llama_server.md](./llama_server.md)、总览 [README.md](./README.md)。

## 目录

- [1 模块定位](#1-模块定位)
- [2 LlamaApi API 参考](#2-llamaapi-api-参考)
- [3 传输层 HttpTransport](#3-传输层-httptransport)
- [4 完整示例](#4-完整示例)
- [5 常见问题](#5-常见问题)

## 1 模块定位

薄封装：不持有进程、不管理生命周期，只对 host:port 发请求。非线程安全（每个线程各自构造实例即可，对象廉价、每次请求独立建连）。后续新增端点只加方法或直接用 get/post 扩展点，不动调用方。

## 2 LlamaApi API 参考

```cpp
LlamaApi(std::string host, std::uint16_t port);                       // 默认传输
LlamaApi(std::string host, std::uint16_t port,
         std::shared_ptr<HttpTransport> transport);                    // 注入传输

llama_result<HealthReport> health();
llama_result<HealthReport> wait_ready(int timeout_ms, int interval_ms = 100);
llama_result<std::string> props_json();
llama_result<CompletionResponse> complete(const CompletionRequest& request);
llama_result<HttpResponse> get(const std::string& path);
llama_result<HttpResponse> post(const std::string& path, const std::string& body,
                                const std::string& content_type = "application/json");
std::string base_url() const;
```

| API | 处理流程（与实现一致） |
|---|---|
| `health()` | GET /health；任何 HTTP 响应都返回成功（503 = 未就绪，ready=false）；只有传输层失败才是 llama_result 错误 |
| `wait_ready(timeout_ms, interval_ms)` | 轮询 /health 直到就绪或超时；传输错误按「尚未就绪」重试；超时返回 timeout（附最后一次状态） |
| `props_json()` | GET /props，原样 JSON 字符串返回 |
| `complete(request)` | POST /completion；负值/空值字段不写入请求 JSON（n_predict<0、temperature<0、stop 空）；非 2xx 映射 http_error；响应解析 content/stop_reason（兼容旧字段 stop）/tokens_predicted，原始体保底进 raw_json |
| `get(path)` / `post(path, body, content_type)` | 通用扩展点：非 2xx 原样透传（返回原始 HttpResponse，由调用方判定 ok()）；path 以 / 开头；body 空且 content_type 空时不发 Content-Type |

## 3 传输层 HttpTransport

```cpp
struct HttpRequest {
    std::string host = "127.0.0.1";
    std::uint16_t port = 0;          // 0 视为参数非法
    std::string method = "GET";
    std::string path = "/";          // 必须以 / 开头，可带 query
    std::string body;
    std::string content_type;
    int timeout_ms = 3000;           // 连接+发送+读取总超时
    std::vector<std::pair<std::string, std::string>> headers;  // 追加在标准头之后
};

struct HttpResponse {
    int status_code = 0;             // 未收到响应时为 0
    std::string body;                // chunked 已解码
    bool ok() const noexcept;        // 2xx 视为成功
};

class DSWY_API HttpTransport {      // 传输层抽象（可注入、可 mock）
    virtual llama_result<HttpResponse> send(const HttpRequest& request) = 0;
};
DSWY_API std::shared_ptr<HttpTransport> make_socket_transport();
```

- 传输层失败用 LlamaError 表达（connection_failed / request_failed / timeout / invalid_argument / parse_error）；HTTP 状态码不是传输错误。
- 默认传输 `make_socket_transport()`：内置最小 HTTP/1.1 客户端（detail/socket_transport），每请求独立建连、发完即关（Connection: close），无外部依赖（不依赖 httplib、不依赖 network 模块）；响应支持 Content-Length 与 chunked 两种收齐判定。
- 请求序列化 / 响应解析 / 顶层 JSON 字段提取在 `detail/http_codec` 与 `detail/json_field`（detail 符号跨 TU/单测使用，以 `DSWY_API` 导出，非对外承诺 API；公共头不得包含）。

## 4 完整示例

```cpp
#include "communication/llama/llama_api.hpp"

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
auto posted = api.post("/admin/shutdown", "");   // 停机端点即这么调（灵枢后端同款）

// 3) 注入 mock 传输（单测/仿真）
struct MyMockTransport : comm::llama::HttpTransport {
    comm::llama::llama_result<comm::llama::HttpResponse> send(
        const comm::llama::HttpRequest& request) override {
        comm::llama::HttpResponse response;
        response.status_code = 200;
        response.body = "{\"status\":\"ok\"}";
        return comm::llama::llama_result<comm::llama::HttpResponse>::success(response);
    }
};
auto mock = std::make_shared<MyMockTransport>();
comm::llama::LlamaApi simulated("127.0.0.1", 8080, mock);
```

## 5 常见问题

- **health 返回成功但 ready=false**：服务加载模型期间返回 503，属正常状态，用 wait_ready 等就绪。
- **complete 报 http_error**：/completion 返回非 2xx；用 get/post 扩展点或 raw_json 定位原始响应。
- **大响应/流式不适用**：默认收齐式传输面向本机小 JSON 报文，Connection: close 每请求一连；流式（stream=true）改用并列的 `StreamTransport`（`make_stream_socket_transport`，见 [llama_stream_transport.md](./llama_stream_transport.md)），大文件需注入自定义 HttpTransport。
- **线程使用**：LlamaApi 非线程安全；多线程各构造各的实例（成本低）。
- **测试**：`test_llama`（tests/communication/llama/）覆盖四高层方法、get/post 透传、chunked 解码、JSON 字段提取，mock 编排自包含可重复；流式另见 `test_llama_stream_transport`。
