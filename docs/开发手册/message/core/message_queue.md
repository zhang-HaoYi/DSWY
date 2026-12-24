# message_queue 模块手册

> 模块文件：`include/message/core/message_queue.h`（声明 + 全部实现内联在头文件中，无对应 `.cpp`）
> 职责：线程安全异步缓冲队列模板——可配置容量、溢出策略与消费者模型（单消费者/竞争/广播）。
> 相关：[README.md](../README.md) · [core/message_bus.md](./message_bus.md)（主要消费方）· [node/queue_transport.md](../node/queue_transport.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：纯内存队列，不感知 topic/路由；路由在 [core/message_tree.md](./message_tree.md)，组合在 [core/message_bus.md](./message_bus.md)。
- 设计要点：
  1. `push`/`pop` 跨线程安全（单锁 + 双条件变量 `cv_`（有数据）/`cv_not_full_`（有空间））。
  2. 溢出策略与消费者模式都是构造期配置（`config`）。
  3. `shutdown()` 唤醒所有等待者；`pop()` 在停止且队列空时返回 `MsgT{}`。

## 2. 引入方式与依赖

```cpp
#include "message/core/message_queue.h"
```

内部引入：`../../config.hpp`（`MYLIB_API`）与 `<cstddef>/<cstdint>/<functional>/<mutex>/<condition_variable>/<queue>/<vector>/<atomic>/<chrono>/<unordered_map>`。header-only；模板类带 `MYLIB_API` 标注。

## 3. 类型定义

### 3.1 `enum class message::core::overflow_policy`

| 取值 | 满时行为 |
|---|---|
| `drop_oldest` | 丢最旧一条，新消息入队，`push` 返回 `true` |
| `drop_newest` | 丢新消息，`push` 返回 `false` |
| `block` | 非阻塞 `push` 中**退化为 reject**（返回 `false`）；真正阻塞用 `push_blocking` |
| `reject` | 立即返回 `false` |

### 3.2 `enum class message::core::consumer_mode`

| 取值 | 语义 |
|---|---|
| `single` | 单消费者 |
| `multi_compete` | 多消费者竞争，谁 pop 到是谁的 |
| `broadcast` | 每个注册消费者按各自偏移读完整历史副本 |

### 3.3 `template<typename MsgT = std::string> class message_queue`（`MYLIB_API`）

`struct config`：

| 字段 | 类型 | 默认值 |
|---|---|---|
| `capacity` | `size_t` | `100` |
| `overflow` | `overflow_policy` | `drop_oldest` |
| `mode` | `consumer_mode` | `single` |

## 4. API 参考

```cpp
explicit message_queue(config cfg = {});          // running_=true

// 生产端
bool push(MsgT msg);                              // 非阻塞
void push_blocking(MsgT msg);                     // 阻塞等空间

// 消费端
bool try_pop(MsgT& out);                          // 非阻塞
bool try_pop(MsgT& out, int timeout_ms);          // 带超时
MsgT pop();                                       // 阻塞

// broadcast 模式
uint64_t broadcast_register();
bool try_pop_for(MsgT& out, uint64_t consumer_id);

// 状态
size_t size() const;  bool empty() const;  bool full() const;
void clear();
void shutdown();
bool is_running() const;
```

| 函数 | 成功 | 失败/边界 |
|---|---|---|
| `push` | `true` | `running_==false` 返回 `false`；满时按 §3.1 策略（`block` 退化 reject） |
| `push_blocking` | 入队并 `cv_.notify_one` | `shutdown` 后直接返回（消息丢弃） |
| `try_pop(out)` | `true` 并移出队首 | 空返回 `false` |
| `try_pop(out, timeout_ms)` | `true` | 超时/停止且空返回 `false` |
| `pop()` | 返回队首 | 停止且空返回 `MsgT{}` |
| `broadcast_register` | 返回自增 consumer_id（从 1 起）并把偏移置 0 | — |
| `try_pop_for` | 按该消费者偏移取历史下一条并推进偏移 | 未知 id 或偏移到尾返回 `false` |

## 5. 行为详解

| 事项 | 事实 |
|---|---|
| `broadcast` 与普通队列 | `push` 时**同时**写入 `history_`（广播副本）和 `queue_`（供 single/compete 消费）；`history_` 无上限，长期广播会持续增长 |
| `block` 策略 | 只有 `push_blocking` 真正阻塞（`cv_not_full_` 等待）；`push` 拿到的是 reject 语义 |
| `clear()` | 清空 `queue_`（不动 `history_`/偏移），唤醒所有等空间者 |
| `shutdown()` | `running_=false`，唤醒 `cv_`/`cv_not_full_`；不加锁（atomic 标志） |
| 线程安全 | `size/empty/full/clear` 也走同一把 `mtx_`（mutable） |

## 6. 完整示例

```cpp
#include "message/core/message_queue.h"

int main() {
    message::core::message_queue<int>::config cfg;
    cfg.capacity = 2;
    cfg.overflow = message::core::overflow_policy::drop_oldest;
    message::core::message_queue<int> q(cfg);   // ① 构造

    q.push(1); q.push(2); q.push(3);            // ② 满时丢 1，队列 [2,3]

    int v = 0;
    while (q.try_pop(v)) {                      // ③ 非阻塞消费
        // v == 2, 3
    }
    q.push_blocking(4);                          // ④ 阻塞推入
    int got = q.pop();                           // 阻塞取出 4
    return got == 4 ? 0 : 1;
}
```

## 7. 常见问题

**`overflow_policy::block` 为什么 `push` 不阻塞？**
结论：`push` 是非阻塞接口，实现里 `block` 分支明确注释"退化为 reject"返回 `false`；需要阻塞语义必须调 `push_blocking`（依据：`message_queue.h` 的 `push` 满时 switch）。

**广播模式的 `history_` 会不会爆内存？**
结论：会持续增长——`push` 在 broadcast 模式下每条消息都 push 进 `history_`，实现没有淘汰机制；长跑程序应定期重建队列或控制消息量。
