# communication / aria2 detail/aria2_rpc_transport 开发手册

> 模块文件：声明 `include/communication/aria2/detail/aria2_rpc_transport.hpp`，实现 `src/communication/aria2/detail/aria2_rpc_transport.cpp`
> 命名空间：`aria2_rpc::detail`　依赖：`cpp-httplib`、`nlohmann_json`
> 职责：封装 HTTP/JSON-RPC 协议通信，负责请求构建与响应解析。
> 交叉：主册 [../aria2_rpc.md](../aria2_rpc.md)、类型 [aria2_types.md](./aria2_types.md)。

## 1. 模块定位

`rpc_transport` 是 aria2_client 与 aria2c 之间的薄传输层：把一个 JSON-RPC 方法名 + params 转成对 `/jsonrpc` 的 HTTP POST，并把响应解析成 `rpc_response`。每次请求新建 `httplib::Client`，用 `std::mutex mutex_` 串行化。

## 2. API 参考

```cpp
rpc_transport(const std::string& host, int port);
rpc_response send_request(const std::string& method, const nlohmann::json& params = nlohmann::json::array());
void set_timeout(int connect_sec, int read_sec, int write_sec);
static std::pair<std::string,int> parse_url(const std::string& url);
```

| 项 | 默认值 | 说明 |
|---|---|---|
| `connect_timeout_` | 10 | 连接超时（秒） |
| `read_timeout_` | 30 | 读超时（秒） |
| `write_timeout_` | 10 | 写超时（秒） |

`send_request` 处理流程（与实现一致）：① 持锁；② 构 `{jsonrpc:"2.0", method, id:generate_id(), params}`；③ `httplib::Client client(host_,port_)` + 三段超时；④ `client.Post("/jsonrpc", request.dump(), "application/json")`；⑤ `!res`→`comm::detail::throw_error("HTTP 请求失败: "+httplib::to_string(err))`；⑥ `status!=200`→抛"HTTP 请求返回错误状态码: N"；⑦ `json::parse(res->body)` 异常→抛"解析 RPC 响应失败"；⑧ `rpc_response::parse_from_json` 返回。

`parse_url(url)`（与实现一致）：

| 输入 | host | port |
|---|---|---|
| `"http://localhost:6800/jsonrpc"` | `localhost` | 6800 |
| `"http://192.168.1.10:6800/jsonrpc"` | `192.168.1.10` | 6800 |
| 无 `:` 或仅路径 | 取 `://` 后到 `/` 前 | 6800（默认） |
| 完全不含 host | `localhost` | 6800 |

> ⚠️ **`parse_url` 不解析 scheme**：`http://` 与 `https://` 都按 host 处理，传输层固定走 `httplib::Client`（明文 HTTP）。需要 HTTPS/TLS 须改 `httplib::SSLClient`，当前实现不支持。
>
> ⚠️ **`send_request` 全部失败路径抛异常**，不返回错误码；调用方（aria2_client）据此 `throw_error` 或直接让异常上浮。

## 3. 完整示例

```cpp
aria2_rpc::detail::rpc_transport t("localhost", 6800);
auto resp = t.send_request("aria2.getVersion");
if (!resp.has_error()) {
    // resp.result 为 nlohmann::json
}
```

## 待确认清单

- [ ] `generate_id()` 的随机源与长度未逐字核对（仅确认存在于 `detail` 自由函数）。
