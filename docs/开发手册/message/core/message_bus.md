# message_bus 模块手册

> 模块文件：`include/message/core/message_bus.h`（声明）+ `src/message/core/message_bus.cpp`（实现）
> 职责：进程内消息总线——串联 [core/message_tree.md](./message_tree.md)（路由）与 [core/message_queue.md](./message_queue.md)（每订阅者缓冲），publish 入队、`spin_once` 驱动消费。
> 相关：[README.md](../README.md) · [node/queue_transport.md](../node/queue_transport.md)（内部复用本类）

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：不做跨进程、不做通配解析（委托 tree）、不做阻塞消费（`spin_once` 一次一条/队列）。
- 设计要点：
  1. `subscribe` 为每个订阅创建**独立队列**，tree 回调只做 `queue->push(data)`。
  2. `spin_once` 把队列/回调表快照到局部后在锁外执行回调，避免回调里再订阅/取消死锁。
  3. 拉取模式：`get_queue(topic)` 可绕过回调直接从队列取消息。

## 2. 引入方式与依赖

```cpp
#include "message/core/message_bus.h"
```

内部引入：`message_tree.h`、`message_queue.h`、`../../config.hpp` 与 `<string>/<functional>/<memory>/<unordered_map>/<mutex>/<cstdint>`。链接 `message` 基础库。

## 3. 类型定义

### `class message::core::message_bus`（`MYLIB_API`）

`struct config`：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `queue_capacity` | `size_t` | `100` | 每个订阅者队列容量 |
| `overflow` | `overflow_policy` | `drop_oldest` | 溢出策略 |
| `mode` | `consumer_mode` | `single` | 消费者模式 |

## 4. API 参考

```cpp
message_bus();
explicit message_bus(config cfg);
~message_bus();                                   // 调 shutdown()

void publish(const std::string& topic, const std::string& data);
uint64_t subscribe(const std::string& pattern,
                   std::function<void(const std::string& data)> callback);
void unsubscribe(uint64_t id);
std::shared_ptr<message_queue<std::string>> get_queue(const std::string& topic);
void spin_once();
size_t subscriber_count(const std::string& topic) const;
size_t pending_count(const std::string& topic) const;
void shutdown();
```

| 函数 | 行为（与实现一致） |
|---|---|
| `publish` | 直接 `tree_.publish(topic, data)`；匹配订阅的 tree 回调把 data push 进各自队列 |
| `subscribe` | 建独立队列 → `tree_.subscribe(pattern, [queue]{queue->push(data);})` → 登记 `queues_[id]`、`callbacks_[id]`、`topic_queues_[pattern]` → 返回 id |
| `unsubscribe` | `tree_.unsubscribe(id)` + 删 `queues_`/`callbacks_` 两项。⚠️ 不删 `topic_queues_`（残留映射，见 §5） |
| `get_queue` | `topic_queues_` 命中直接返回；否则新建队列并 `tree_.subscribe(topic, 入队回调)`（精确 pattern，回调为空操作）登记后返回 |
| `spin_once` | 快照两张表 → 每个队列 `try_pop` **一条** → 有回调则调用 |
| `subscriber_count` | `tree_.match_count(topic)` |
| `pending_count` | `topic_queues_[topic]->size()`；查不到返回 0 |
| `shutdown` | 全部队列 `shutdown()`（唤醒阻塞消费者）；⚠️ 不清 tree 订阅 |

## 5. 行为详解

| 事项 | 事实 |
|---|---|
| 消费速率 | ⚠️ `spin_once` 每队列每轮**只 pop 一条**；积压 N 条需要调 N 次或外层循环 |
| 回调异常 | `spin_once` 未捕获回调异常，会向调用方传播 |
| `unsubscribe` 残留 | `topic_queues_` 不清理：同 pattern 的 `get_queue` 仍返回旧队列（已无 tree 订阅、不再进新消息） |
| `get_queue` 的副作用 | 首次调用会真的往 tree 注册一个订阅（空回调 + 入队），因此 `subscriber_count` 会 +1 |
| 并发 | 表操作在 `mtx_`；队列自身线程安全；tree 自带读写锁 |
| 析构 | `~message_bus` 调 `shutdown()`（幂等） |

## 6. 完整示例

```cpp
#include "message/core/message_bus.h"
#include <iostream>

int main() {
    message::core::message_bus::config cfg;
    cfg.queue_capacity = 10;
    message::core::message_bus bus(cfg);                 // ① 构造

    bus.subscribe("log/+", [](const std::string& d) {    // ② 订阅（+ 单级通配）
        std::cout << "got " << d << "\n";
    });
    bus.publish("log/inf", "hello");                     // ③ 入队
    bus.spin_once();                                     // ④ 驱动消费（每队列一条）
    std::cout << "pending=" << bus.pending_count("log/+") << "\n";
}
```

预期输出：

```text
got hello
pending=0
```

## 7. 常见问题

**调了一次 `spin_once` 为什么还有积压？**
结论：实现对每个队列每轮只 `try_pop` 一条（`spin_once` 的 for 循环内单次 pop）；批量消费需循环调用 `spin_once` 直到 `pending_count` 归零。
