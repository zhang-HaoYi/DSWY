# service_server 模块手册

> 模块文件：`include/message/node/service_server.h`（声明 + 全部实现内联在头文件中，无对应 `.cpp`）
> 职责：RPC 服务端模板——注册命名服务，接收 `ReqT` 请求、返回 `RespT` 响应（同进程直调 / 跨进程 HTTP 同一接口）。
> 相关：[README.md](../README.md) · [node/message_base.md](./message_base.md) · [node/service_client.md](./service_client.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：只做请求/响应信封与 handler 调度；传输细节（本地直调还是 HTTP）由 [node/transport.md](./transport.md) 实现决定。
- 设计要点：`advertise()` 把"字符串信封 ↔ 类型化 handler"的转换 lambda 注册进 transport，序列化口径固定为 `message_base` 请求/响应信封。

## 2. 引入方式与依赖

```cpp
#include "message/node/service_server.h"
```

内部引入：`message_base.h`、`transport.h`、`<string>/<functional>/<memory>`。header-only 模板。

## 3. 类型定义

### `template<typename ReqT = nlohmann::json, typename RespT = nlohmann::json> class service_server`

| 成员 | 说明 |
|---|---|
| `using Handler = std::function<RespT(const ReqT&)>` | 业务处理函数 |

## 4. API 参考

```cpp
service_server() = default;
service_server(std::string name, std::shared_ptr<transport> transport);

void set_handler(Handler handler);
void advertise();
std::string get_name() const;
bool valid() const;
operator bool() const;
```

`advertise()` 注册的转换 lambda 流程（与实现一致）：
1. `message_base::deserialize_request(request_data)` → `payload.get<ReqT>()`。
2. 调 `handler_(req)` 得 `RespT`。
3. `message_base{payload=resp}.serialize_response()` 返回。
4. 任何异常 → 返回 `{"response":{"error":"service handler failed"},"ok":true}` 信封。

| 函数 | 成功 | 失败 |
|---|---|---|
| `advertise` | handler 注册进 transport | `transport_` 或 `handler_` 为空时直接 return（不注册） |
| `valid()` | transport 非空且 name 非空 | — |

## 5. 行为详解

| 事项 | 事实 |
|---|---|
| ⚠️ 错误响应也是 `ok:true` | 处理失败时 `serialize_response()` 固定写 `"ok":true`，错误信息放在 `response.error` 里；调用方不能靠信封的 `ok` 判成败 |
| 生命周期 | 转换 lambda 捕获 `this`；`service_server` 对象必须比 transport 上的注册活得久，提前析构会悬垂（实现无反注册接口） |
| 类型转换失败 | 请求 `get<ReqT>()` 失败同样走 catch，返回上述错误信封 |
| 同进程语义 | `intra_process_transport`/`queue_transport` 的 `call_service` 在调用方线程同步执行 handler |

## 6. 完整示例

```cpp
#include "message/node/node_handle.h"

int main() {
    auto node = message::node::node_handle::create("srv");
    // ① 注册服务（ReqT/RespT 都用 json）
    auto svc = node->advertise_service<nlohmann::json, nlohmann::json>(
        "/get_detection", [](const nlohmann::json& req) -> nlohmann::json {
            return {{"detections", nlohmann::json::array()},
                    {"echo", req.value("id", 0)}};   // ② 业务处理
        });
    if (svc) { /* 服务已注册，对象保活 */ }          // ③ 保活到不再需要服务
}
```

## 7. 常见问题

**怎么判断服务端处理失败？**
结论：看响应体 `response` 里是否有 `error` 字段（如 `{"error":"service handler failed"}`）；信封的 `ok` 恒为 `true`，不是成败标志。依据：`advertise()` 的 catch 分支（见 §4 流程第 4 步）。
