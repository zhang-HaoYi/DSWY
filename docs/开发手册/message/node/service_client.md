# service_client 模块手册

> 模块文件：`include/message/node/service_client.h`（声明 + 全部实现内联在头文件中，无对应 `.cpp`）
> 职责：RPC 客户端模板——向同进程/远程服务发 `ReqT` 请求并等待 `RespT` 响应，超时/失败返回 `std::nullopt`。
> 相关：[README.md](../README.md) · [node/message_base.md](./message_base.md) · [node/service_server.md](./service_server.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：只做请求信封组装、转发、响应解包；网络/超时实现委托 transport 的 `call_service`。
- 设计要点：所有失败都归一为 `std::nullopt`（transport 空、超时空响应、解析/类型失败）。

## 2. 引入方式与依赖

```cpp
#include "message/node/service_client.h"
```

内部引入：`message_base.h`、`transport.h`、`<string>/<functional>/<memory>/<optional>`。header-only 模板。

## 3. 类型定义

### `template<typename ReqT = nlohmann::json, typename RespT = nlohmann::json> class service_client`

| 成员 | 默认值 | 说明 |
|---|---|---|
| `target_host_` | 构造传入 | 目标主机（同进程可空） |
| `target_port_` | `0` | 目标端口（同进程传 0） |

## 4. API 参考

```cpp
service_client() = default;
service_client(std::string name, std::string host, int port,
               std::shared_ptr<transport> transport);

std::optional<RespT> call(const ReqT& req, int timeout_ms = 5000);
std::string get_name() const;
std::string get_target_host() const;
int get_target_port() const;
void set_target(const std::string& host, int port);
bool valid() const;
operator bool() const;
```

`call(req, timeout_ms)` 流程（与实现一致）：
1. `transport_` 为空 → `std::nullopt`。
2. 组装 `message_base{topic=name_, payload=req}.serialize_request()`。
3. `transport_->call_service(host, port, name_, raw_request, timeout_ms)` 得 `raw_response`。
4. 空响应 → `std::nullopt`（服务不存在/超时/网络失败的统一信号）。
5. `deserialize_response` → `payload.get<RespT>()`；任何异常 → `std::nullopt`。

| 场景 | 返回 |
|---|---|
| 成功 | `RespT` 值 |
| transport 空 / 服务未注册 / 超时 / 非法响应 / 类型不匹配 | `std::nullopt` |

## 5. 行为详解

| 事项 | 事实 |
|---|---|
| 失败不可分辨 | ⚠️ 所有失败都是 `nullopt`，无法区分"服务不存在"与"超时"；排错需看服务端日志/transport 层 |
| 服务端错误信封 | 服务端 handler 抛异常时返回 `{"response":{"error":…},"ok":true}`——`call` 会把它当**成功**解析（RespT=json 时拿到含 error 的对象）；RespT 为结构化类型时 `get` 失败才变 `nullopt`（见 [service_server.md §5](./service_server.md)） |
| 同进程 | `intra_process`/`queue` transport 忽略 host/port/timeout，直接查本地服务表 |
| `set_target` | 可改打目标（复用同一 client 调不同节点的同名服务） |

## 6. 完整示例

```cpp
#include "message/node/node_handle.h"
#include <iostream>

int main() {
    auto node = message::node::node_handle::create("cli");
    // ① 同进程：host 留空、port 传 0
    auto client = node->create_service_client<nlohmann::json, nlohmann::json>(
        "/get_detection", "", 0);
    // ② 调用（超时 5 s）
    auto result = client.call({{"image_id", 1}});
    if (result) {
        std::cout << result->dump() << "\n";     // ③ 成功
    } else {
        std::cout << "service call failed\n";    // ④ 失败统一信号
    }
}
```

## 7. 常见问题

**`call` 返回 `nullopt` 是超时还是服务不存在？**
结论：分不出来——transport 失败一律返回空响应字符串，`call` 归一为 `nullopt`。需要区分时先用 [node/node_master.md](./node_master.md) 的 `find_service_provider` 确认服务已注册，或查服务端日志。
