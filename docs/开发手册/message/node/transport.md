# transport 模块手册

> 模块文件：`include/message/node/transport.h`（声明 + 全部实现内联在头文件中，无对应 `.cpp`；抽象基类）
> 职责：传输层统一接口——topic 发布/订阅、二进制载荷通道、RPC、生命周期，由各具体传输实现。
> 相关：[README.md](../README.md) · [node/intra_process_transport.md](./intra_process_transport.md) · [node/queue_transport.md](./queue_transport.md) · [node/http_transport.md](./http_transport.md) · [node/udp_mcast_transport.md](./udp_mcast_transport.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [API 参考](#3-api-参考)
4. [行为详解](#4-行为详解)
5. [完整示例](#5-完整示例)
6. [常见问题](#6-常见问题)

## 1. 模块定位

- 职责边界：只定义接口契约，不含实现；双轨载荷的选路约定（JSON 走 `publish`、二进制走 `publish_binary`）见 [node/typed_endpoint.md](./typed_endpoint.md)。
- 设计要点：二进制通道是 **additive 扩展**——默认空实现保证既有三个传输零改动即可编译。

## 2. 引入方式与依赖

```cpp
#include "message/node/transport.h"
```

内部引入：`<cstdint>/<string>/<vector>/<functional>/<memory>`、`../../config.hpp`（`MYLIB_API`）。header-only 接口。

## 3. API 参考

```cpp
class MYLIB_API transport {
public:
    virtual ~transport() = default;

    // Topic（纯虚）
    virtual void publish(const std::string& topic, const std::string& data) = 0;
    virtual uint64_t subscribe(const std::string& topic,
                               std::function<void(const std::string&)> callback) = 0;

    // Topic（带默认实现）
    virtual void unsubscribe(uint64_t id);                              // 默认空
    virtual std::vector<std::string> get_subscribed_topics() const;     // 默认 {}

    // 二进制载荷通道（默认实现）
    virtual void publish_binary(const std::string& topic,
                                const std::vector<std::uint8_t>& blob); // 默认静默忽略
    virtual uint64_t subscribe_binary(
        const std::string& topic,
        std::function<void(std::vector<std::uint8_t>)> callback);       // 默认返回 0
    virtual bool supports_binary() const;                               // 默认 false

    // Service（纯虚）
    virtual void advertise_service(const std::string& name,
                                   std::function<std::string(const std::string&)> handler) = 0;
    virtual std::string call_service(const std::string& host, int port,
                                     const std::string& service_name,
                                     const std::string& request,
                                     int timeout_ms = 5000) = 0;

    // 生命周期（纯虚）
    virtual void start() = 0;
    virtual void shutdown() = 0;
    virtual bool is_running() const = 0;
    virtual const char* get_type() const = 0;
};
```

| 接口 | 成功 | 失败/默认 |
|---|---|---|
| `subscribe` | `subscription_id`（用于精确反注册） | 实现各异（`subscribe_binary` 默认 0=未注册） |
| `call_service` | 响应字符串 | 失败返回**空字符串** |
| `publish_binary` | — | 默认实现**静默忽略**（该 transport 不支持二进制） |
| `supports_binary` | `true` | 默认 `false`，typed 端点据此前置校验 |

## 4. 行为详解

| 事项 | 事实 |
|---|---|
| `unsubscribe` 默认空 | ⚠️ 不重写时反注册无效；实现必须真正移除回调，否则残留捕获订阅者 `this` 的 lambda 会 UAF（接口注释明确要求） |
| 二进制通道语义 | 结构化且 > 1 KB 或含数组/栅格（点云/深度图/costmap）的载荷走 `publish_binary`；超 MTU 分片由具体传输负责（[node/fragment_codec.md](./fragment_codec.md)） |
| `timeout_ms` 默认 | `call_service` 默认 5000 ms |

## 5. 完整示例

```cpp
#include "message/node/intra_process_transport.h"

int main() {
    message::node::intra_process_transport t;   // ① 具体实现
    t.start();                                   // ② 生命周期
    auto id = t.subscribe("/a", [](const std::string& s) {});
    t.publish("/a", "data");
    t.unsubscribe(id);                           // ③ 精确反注册
    t.shutdown();
}
```

## 6. 常见问题

**怎么判断一个 transport 支持二进制载荷？**
结论：调 `supports_binary()`；只有 `udp_mcast_transport` 返回 `true`。为假的 transport 调 `publish_binary` 会静默丢弃、`subscribe_binary` 返回 0（默认实现）。
