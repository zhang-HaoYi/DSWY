# queue_transport 模块手册

> 模块文件：`include/message/node/queue_transport.h`（声明）+ `src/message/node/queue_transport.cpp`（实现）
> 职责：进程内异步队列传输——订阅双注册（本节点 bus 队列 + 共享路由桥接），publish 立即返回，消费由 `spin_once` 驱动。
> 相关：[README.md](../README.md) · [core/message_bus.md](../core/message_bus.md) · [node/intra_router.md](./intra_router.md) · [node/intra_process_transport.md](./intra_process_transport.md)（同步对照）

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：与 `intra_process_transport` 的区别——同步直调 vs 异步队列；两者共用 `intra_router` 扇出。
- 设计要点：
  1. 订阅双注册：`bus_->subscribe`（per-node 队列，`spin_once` 消费）+ `intra_router::subscribe`（桥接，把其他节点的 publish 回灌进本节点 bus）。
  2. publish 统一经 `intra_router` 扇出，回流到各节点自己的 bus 队列。
  3. `sub_map_`（bus_id→router_id）保证 unsubscribe/shutdown 成对注销两侧句柄。

## 2. 引入方式与依赖

```cpp
#include "message/node/queue_transport.h"
```

内部引入：`transport.h`、`../core/message_bus.h`（连带 message_queue/message_tree）与 `<string>/<functional>/<memory>/<unordered_map>/<mutex>`。实现另引 `intra_router.h`。链接 `mylib_message_node`。

## 3. 类型定义

### `class MYLIB_API queue_transport : public transport`

`struct config`：

| 字段 | 类型 | 默认值 |
|---|---|---|
| `queue_capacity` | `size_t` | `100` |
| `overflow` | `message::core::overflow_policy` | `drop_oldest` |

构造时转成 `message_bus::config`（`consumer_mode` 固定 `single`）。

## 4. API 参考

```cpp
explicit queue_transport(config cfg = {});
~queue_transport() override;                      // 调 shutdown()

// transport 接口
void publish(const std::string& topic, const std::string& data) override;
uint64_t subscribe(const std::string& topic,
                   std::function<void(const std::string&)> callback) override;
void unsubscribe(uint64_t id) override;
std::vector<std::string> get_subscribed_topics() const override;
void advertise_service(const std::string& name,
                       std::function<std::string(const std::string&)> handler) override;
std::string call_service(const std::string& host, int port,
                         const std::string& service_name,
                         const std::string& request, int timeout_ms = 5000) override;
void start() override;      // running_=true
void shutdown() override;
bool is_running() const override;
const char* get_type() const override;            // "queue_transport"

// 专有
void spin_once();
message::core::message_bus& get_bus();
std::shared_ptr<message::core::message_queue<std::string>> get_queue(const std::string& topic);
size_t get_subscriber_count(const std::string& topic) const;
```

| 函数 | 行为（与实现一致） |
|---|---|
| `publish` | `running_` 为 false 丢弃；否则 `intra_router::publish` 扇出（含本节点回流） |
| `subscribe` | ① `bus_->subscribe(topic, cb)` 得 bus_id；② router 桥接回调 `[this,topic](data){ if(running_) bus_->publish(topic,data); }` 得 router_id；记 `sub_map_`/`sub_topics_`；返回 bus_id |
| `unsubscribe` | 查 `sub_map_` 取 router_id → router 反注册 → `bus_->unsubscribe(id)` |
| `call_service` | 仅查本实例 `services_`，未注册返回 `""`；⚠️ `host/port/timeout_ms` 忽略（`[[maybe_unused]]`） |
| `spin_once` | `bus_->spin_once()`（每队列每轮一条，见 [core/message_bus.md §5](../core/message_bus.md)） |
| `shutdown` | `running_=false`；swap 出 `sub_map_` 逐个 router 反注册（先共享路由防残留 `this` 桥接）；`bus_->shutdown()` |

## 5. 行为详解

| 事项 | 事实 |
|---|---|
| 回调执行时机 | `spin_once` 里、发布线程之外；未调 `spin_once` 消息只积压在队列 |
| 桥接回调捕获 | ⚠️ 捕获 `this`（裸指针）——`shutdown` 已成对注销，但直接析构而未 shutdown 的路径依赖析构函数兜底（析构调 `shutdown`） |
| 队列溢出 | 由 bus 的 `overflow_policy` 决定（默认丢最旧） |
| `get_queue` | 透传 `bus_->get_queue(topic)`（首次调用会注册空回调订阅） |
| `get_subscriber_count` | `bus_->subscriber_count(topic)`（tree 匹配数，含通配命中） |

## 6. 完整示例

```cpp
#include "message/node/queue_transport.h"
#include <iostream>

int main() {
    message::node::queue_transport t;                  // ① 默认 config
    t.start();
    t.subscribe("q", [](const std::string& d) {
        std::cout << "async: " << d << "\n";           // ② 回调在 spin_once 时执行
    });
    t.publish("q", "m1");                              // ③ 立即返回，仅入队
    t.spin_once();                                     // ④ 驱动消费
    t.shutdown();
}
```

预期输出：

```text
async: m1
```

## 7. 常见问题

**消息发布了但回调不执行？**
结论：`queue_transport` 是异步语义，回调由 `spin_once()` 驱动（每队列每轮一条）；没有 spin 就只积压。对照：`intra_process_transport` 的回调在 `publish` 里同步执行。
