# [S1] 概述

message 模块现有能力：日志输出、格式化、控制台管理、节点通信（pub/sub + RPC）。

**缺失：** 进程内消息缺乏异步缓冲和层级组织。当前 `intra_process_transport` 是同步直调，发布者阻塞到所有订阅者处理完。

**目标：** 在 core 层新增 message_bus（message_tree + message_queue），为进程内通信提供层级路由 + 异步缓冲的通用基础设施。node 层新增 queue_transport 桥接。

# [S2] 分层架构

```
┌──────────────────────────────────────────────┐
│  node 层 (message::node)                     │
│  node_handle / publisher / subscriber        │
│  现有: intra_process_transport (同步)         │
│  新增: queue_transport (异步)                 │
├──────────────────────────────────────────────┤
│  core 层新增 (message::core)                  │
│  message_bus → message_tree + message_queue   │
│  层级路由 + 异步缓冲                           │
├──────────────────────────────────────────────┤
│  core 层现有 (message::core)                  │
│  ansi / console / print / log_archive        │
└──────────────────────────────────────────────┘
```

message_bus 定位为纯进程内基础设施。跨进程通信仍走 node 层的 transport 接口（http_transport 等）。

# [S3] message_tree 设计

## 职责

层级 topic 路由。topic 格式为路径风格 `/sensor/camera/image`，支持通配符匹配。

## 通配符

| 符号 | 匹配 | 示例 |
|------|------|------|
| `+` | 单级 | `/sensor/+/image` 匹配 `/sensor/camera/image` |
| `*` | 多级 | `/sensor/*` 匹配 `/sensor/` 下任意深度 |

## API

```cpp
namespace message::core {

class message_tree {
public:
    using callback_t = std::function<void(const std::string& topic,
                                          const std::string& data)>;

    // 注册订阅，返回 subscription_id
    uint64_t subscribe(const std::string& pattern, callback_t callback);

    // 取消订阅
    void unsubscribe(uint64_t id);

    // 发布（路由到所有匹配的订阅者）
    void publish(const std::string& topic, const std::string& data);

    // 查询匹配的订阅者数量
    size_t match_count(const std::string& topic) const;

    // 清空所有订阅
    void clear();
};

} // namespace message::core
```

## 内部实现

Trie 树（前缀树），每个节点存储该层级的订阅者列表。publish 时沿路径遍历，收集匹配回调。

线程安全：内部使用 `std::shared_mutex`，读多写少场景下并发友好。

# [S4] message_queue 设计

## 职责

可配置的异步消息缓冲队列。支持单消费者、多消费者竞争、广播三种消费模式。

## 溢出策略

| 策略 | 行为 |
|------|------|
| `drop_oldest` | 丢弃最旧消息腾出空间 |
| `drop_newest` | 丢弃新消息（push 返回 false） |
| `block` | 阻塞等待空间可用 |
| `reject` | 满时立即返回 false |

## 消费者模式

| 模式 | 行为 |
|------|------|
| `single` | 单消费者，只有一个线程能 pop |
| `multi_compete` | 多消费者竞争，谁先 pop 到是谁的 |
| `broadcast` | 每个注册的消费者都能收到完整副本 |

## API

```cpp
namespace message::core {

template<typename MsgT = std::string>
class message_queue {
public:
    enum class overflow_policy { drop_oldest, drop_newest, block, reject };
    enum class consumer_mode { single, multi_compete, broadcast };

    struct config {
        size_t capacity = 100;
        overflow_policy overflow = overflow_policy::drop_oldest;
        consumer_mode mode = consumer_mode::single;
    };

    explicit message_queue(config cfg = {});

    // === 生产端 ===

    bool push(MsgT msg);                       // 非阻塞
    void push_blocking(MsgT msg);              // 阻塞等待空间

    // === 消费端 (single / multi_compete) ===

    bool try_pop(MsgT& out);                   // 非阻塞
    bool try_pop(MsgT& out, int timeout_ms);   // 带超时
    MsgT pop();                                // 阻塞等待

    // === broadcast 模式 ===

    void broadcast_register();                 // 注册消费者
    bool try_pop_for(MsgT& out, uint64_t consumer_id); // 按消费者偏移拉取

    // === 状态 ===

    size_t size() const;
    bool empty() const;
    bool full() const;
    void clear();
};

} // namespace message::core
```

## 线程安全

内部使用 `std::mutex` + `std::condition_variable`。push/pop 可跨线程调用。

# [S5] message_bus 设计

## 职责

统一门面，串联 message_tree（路由）和 message_queue（缓冲）。面向用户的进程内消息总线。

## 消息流向

```
publish("/sensor/camera", data)
    │
    ▼
message_tree ─── 匹配 pattern ──→ ["/sensor/*", "/sensor/+/image", ...]
    │
    ▼
每个匹配的 subscriber → 有独立 queue → callback 被异步调用
    │
    ▼
spin_once() 驱动消费，或由 consumer thread 自动消费
```

## API

```cpp
namespace message::core {

class message_bus {
public:
    struct config {
        size_t queue_capacity = 100;
        overflow_policy overflow = overflow_policy::drop_oldest;
        message_queue<std::string>::consumer_mode mode =
            message_queue<std::string>::consumer_mode::single;
    };

    explicit message_bus(config cfg = {});

    // 发布消息（tree 路由 → 匹配的 subscriber 各自入队）
    void publish(const std::string& topic, const std::string& data);

    // 订阅（tree 注册 pattern + 创建独立 queue）
    uint64_t subscribe(const std::string& pattern,
                       std::function<void(const std::string& data)> callback);

    // 取消订阅
    void unsubscribe(uint64_t id);

    // 拉取模式：获取指定 topic 的 queue（不注册回调，直接拉取）
    std::shared_ptr<message_queue<std::string>> get_queue(const std::string& topic);

    // 驱动消费：处理一轮所有就绪消息
    void spin_once();

    // 状态查询
    size_t subscriber_count(const std::string& topic) const;
    size_t pending_count(const std::string& topic) const;
};

} // namespace message::core
```

# [S6] node 层集成

## 新增 queue_transport

实现 `transport` 接口，内部使用 `message_bus`。为 node 层提供进程内异步传输能力。

```cpp
namespace message::node {

class queue_transport : public transport {
public:
    struct config {
        size_t queue_capacity = 100;
        message::core::overflow_policy overflow =
            message::core::overflow_policy::drop_oldest;
    };

    explicit queue_transport(config cfg = {});

    // transport 接口
    void publish(const std::string& topic, const std::string& data) override;
    void subscribe(const std::string& topic,
                   std::function<void(const std::string&)> callback) override;
    void advertise_service(const std::string& name,
                           std::function<std::string(const std::string&)> handler) override;
    std::string call_service(const std::string& host, int port,
                             const std::string& service_name,
                             const std::string& request,
                             int timeout_ms = 5000) override;
    void start() override;
    void shutdown() override;
    bool is_running() const override;
    const char* get_type() const override;

    // 新增：驱动消费
    void spin_once();

private:
    std::unique_ptr<message::core::message_bus> bus_;
};

} // namespace message::node
```

## node_handle 扩展

```cpp
enum class node_mode { sync, async };

// 现有接口保持不变
static std::shared_ptr<node_handle> create(const std::string& name);

// 新增：指定模式
static std::shared_ptr<node_handle> create(const std::string& name,
                                           node_mode mode);

// async 模式下需要手动驱动消费
void spin_once();
```

## 同步 vs 异步 publish 流程

```
同步模式（现有 intra_process_transport）：
publish → 直调所有 callback → 阻塞 → 返回

异步模式（新增 queue_transport）：
publish → 入队 → 立即返回
         │
         ▼
    spin_once() 时逐个消费 → 调用 callback
```

## service 调用

RPC 语义不适合异步队列，`call_service` 保持同步，不受 queue_transport 影响。

# [S7] 文件结构

| 文件 | 层 | 功能 |
|------|-----|------|
| `include/message/core/message_tree.h` | core | 层级路由 Trie 树 |
| `include/message/core/message_queue.h` | core | 异步缓冲队列（模板） |
| `include/message/core/message_bus.h` | core | 统一门面 |
| `src/message/core/message_tree.cpp` | core | tree 实现 |
| `src/message/core/message_bus.cpp` | core | bus 实现 |
| `include/message/node/queue_transport.h` | node | 队列传输层 |
| `src/message/node/queue_transport.cpp` | node | queue_transport 实现 |

# [S8] 测试计划

| 测试 | 覆盖 |
|------|------|
| tree 单级路由 | publish 匹配 pattern，回调被调用 |
| tree 通配符匹配 | `+` 和 `*` 正确匹配 |
| tree 取消订阅 | unsubscribe 后不再收到消息 |
| queue push/pop | 基本生产消费 |
| queue 溢出策略 | drop_oldest/drop_newest/block/reject |
| queue 多消费者竞争 | 多线程竞争 pop |
| queue broadcast | 多消费者各收完整副本 |
| bus 发布订阅 | publish → subscribe callback |
| bus spin_once | 异步消费驱动 |
| queue_transport 集成 | node_handle async 模式 |
| 线程安全 | 多线程并发 publish/pop |
