# typed_endpoint 模块手册

> 模块文件：`include/message/node/typed_endpoint.h`（声明 + 全部实现内联在头文件中，无对应 `.cpp`）
> 职责：类型化发布者/订阅者——把 [node/typed_payload.md](./typed_payload.md) 的 traits 与 [node/transport.md](./transport.md) 的两条通道接起来，编译期自动选 JSON/二进制轨。
> 相关：[README.md](../README.md) · [node/node_handle.md](./node_handle.md)（`advertise_typed`/`subscribe_typed` 创建）

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：选路规则编译期定死，同一 topic 只绑定一种载荷类型；与既有 `publisher<T>`/`subscriber<T>` **完全并存**（JSON 语义零改动）。
- 设计要点：
  1. `payload_traits<T>::is_json==true` → 走 `transport::publish`（message_base JSON 路径）；`false` → 走 `publish_binary`（超 MTU 由 transport 分片）。
  2. 二进制轨前置校验 `transport::supports_binary()`，不支持时 `valid()==false` 且 `error()` 给出原因，**不静默丢数据**。
  3. 订阅回调用 `shared_state`（回调体 + `alive` 标志）与移动语义解耦，lambda 捕获 `shared_ptr` 而非 `this`。

## 2. 引入方式与依赖

```cpp
#include "message/node/typed_endpoint.h"
```

内部引入：`transport.h`、`typed_payload.h`（连带 `message_base`/nlohmann）与 `<atomic>/<string>/<utility>/<vector>`。header-only 模板。

## 3. 类型定义

| 类型 | 说明 |
|---|---|
| `template<typename MsgT> class typed_publisher` | 双轨发布者 |
| `template<typename MsgT> class typed_subscriber` | 双轨订阅者；`using callback_type = std::function<void(const MsgT&)>` |
| `shared_state`（订阅者私有） | `std::atomic<bool> alive` + `callback_type cb`，回调体持有的共享状态 |

## 4. API 参考

### 4.1 `typed_publisher<MsgT>`

```cpp
typed_publisher() = default;
typed_publisher(std::string topic, std::shared_ptr<transport> transport);

void publish(const MsgT& msg);
std::string get_topic() const;
bool valid() const;
operator bool() const;
const std::string& error() const;
static constexpr const char* track_name();          // "json" / "binary"
```

| 函数 | 行为（与实现一致） |
|---|---|
| 构造 | 二进制轨且 `transport->supports_binary()==false` → `error_="transport 不支持二进制载荷通道（§4.4 二进制轨不可用）"`，`valid()` 变 false |
| `publish` | `valid()` 为假静默 return；JSON 轨拼 `{"topic","type":"json","payload"}` 文档走 `publish`；二进制轨 `payload_traits::to_bytes` 后走 `publish_binary` |
| `valid()` | transport 非空 && topic 非空 && `error_` 空 |

### 4.2 `typed_subscriber<MsgT>`

```cpp
typed_subscriber() = default;
typed_subscriber(std::string topic, std::shared_ptr<transport> transport);
~typed_subscriber();                                 // unsubscribe()
// 可移动、不可拷贝

void set_callback(callback_type cb);
void subscribe();
void unsubscribe();
std::string get_topic() const;
bool is_subscribed() const;
bool valid() const;
operator bool() const;
const std::string& error() const;
uint64_t subscription_id() const;
static constexpr const char* track_name();
```

`subscribe()` 流程（与实现一致）：
1. 未订阅、transport/`state_`/回调齐备才继续；`alive` 置 true。
2. JSON 轨：`transport_->subscribe(topic, lambda)`；lambda 解 `message_base_doc::payload_of(data)`（只取 `payload` 字段）→ `get<MsgT>` → 回调；异常静默吞。`sub_id_==0` 时 `error_="transport::subscribe 返回 0（未注册）"`。
3. 二进制轨：先校验 `supports_binary()`（不支持则记 error 并 return）；`subscribe_binary`，`from_bytes` 成功才回调；`sub_id_==0` 记 error。
4. `subscribed_ = (sub_id_ != 0)`。

`unsubscribe()`：先 `alive=false`（迟到回调不踩失效回调体）→ `transport_->unsubscribe(sub_id_)` → 清零。

## 5. 行为详解

| 事项 | 事实 |
|---|---|
| JSON 轨零回归 | `make_json_text` 生成的文档结构与 `message_base::serialize()` 一致（`type` 固定 `"json"`） |
| 与 `subscriber<T>` 差异 | ⚠️ `subscribe` 返回 0 会被识别为失败（`subscribed_=false` + error）；旧 `subscriber<T>` 无此校验 |
| 移动语义 | 回调体捕获 `shared_ptr<shared_state>`，对象移动/析构后回调安全（`alive` 置 false 即失效） |
| 回调线程 | 由 transport 决定（同步 transport 在发布线程；http/组播在接收线程） |
| 二进制轨要求 | transport 必须 `supports_binary()`（当前仅 [node/udp_mcast_transport.md](./udp_mcast_transport.md)） |

## 6. 完整示例

```cpp
#include "message/node/node_handle.h"
#include <iostream>

struct odom_msg { double x, y; };   // POD → 二进制轨

int main() {
    auto node = message::node::node_handle::create("robot");
    // ① JSON 轨（与 advertise<json> 同路径）
    auto jpub = node->advertise_typed<nlohmann::json>("/battery");
    jpub.publish({{"percent", 86}});

    // ② 二进制轨需要支持二进制的 transport（如 udp_mcast）
    auto sub = node->subscribe_typed<odom_msg>("/odom",
        [](const odom_msg& m) { std::cout << m.x << "\n"; });
    if (!sub.valid()) {
        std::cout << sub.error() << "\n";   // ③ 前置校验失败原因
    }
    std::cout << jpub.track_name() << "\n"; // ④ 轨道名（json）
}
```

## 7. 常见问题

**`typed_publisher` 的 `valid()` 为什么是 false？**
结论：二进制轨（POD 类型）要求 transport `supports_binary()==true`；`intra_process`/`queue`/`http` 都不支持，构造时会把原因写进 `error()`（如"transport 不支持二进制载荷通道"）。JSON 轨无此要求。
