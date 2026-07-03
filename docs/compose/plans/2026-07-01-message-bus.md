# message_bus 进程内消息基础设施 实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在 core 层新增 message_tree + message_queue + message_bus，为进程内通信提供层级路由 + 异步缓冲。node 层新增 queue_transport 桥接。

**Architecture:** message_tree 用 Trie 树实现层级 topic 路由，message_queue 实现可配置的异步缓冲队列，message_bus 作为门面串联二者。queue_transport 实现 transport 接口桥接到 node 层。

**Tech Stack:** C++20, nlohmann_json, 现有 message::node 框架

## Global Constraints

- 全中文注释
- 蛇形命名法（snake_case）
- 线程安全
- 跨进程通讯测试必须通过
- 新增进程内消息测试
- CMake 3.20+

## 文件结构

| 文件 | 层 | 操作 | 职责 |
|------|-----|------|------|
| `include/message/core/message_tree.h` | core | 新建 | 层级路由 Trie 树头文件 |
| `include/message/core/message_queue.h` | core | 新建 | 异步缓冲队列（模板头文件） |
| `include/message/core/message_bus.h` | core | 新建 | 统一门面头文件 |
| `src/message/core/message_tree.cpp` | core | 新建 | tree 实现 |
| `src/message/core/message_bus.cpp` | core | 新建 | bus 实现 |
| `include/message/node/queue_transport.h` | node | 新建 | 队列传输层头文件 |
| `src/message/node/queue_transport.cpp` | node | 新建 | queue_transport 实现 |
| `src/message/CMakeLists.txt` | core | 修改 | 注册新源文件 |
| `src/message/node/CMakeLists.txt` | node | 修改 | 注册新源文件 |
| `examples/test_message_bus.cpp` | test | 新建 | 进程内消息测试 |

---

### Task 1: message_queue 模板头文件

**Covers:** [S4]

**Files:**
- Create: `include/message/core/message_queue.h`

**Interfaces:**
- Consumes: 无（独立组件）
- Produces: `message::core::message_queue<MsgT>` 模板类

- [ ] **Step 1: 创建目录**

```bash
mkdir -p include/message/core
```

- [ ] **Step 2: 编写 message_queue.h**

```cpp
#pragma once

/**
 * @file message_queue.h
 * @brief 异步缓冲队列 — 可配置消费者模型
 */

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <condition_variable>
#include <queue>
#include <vector>
#include <atomic>
#include <chrono>
#include "../../config.hpp"

namespace message::core {

/// 溢出策略
enum class overflow_policy {
    drop_oldest,  ///< 丢弃最旧消息腾出空间
    drop_newest,  ///< 丢弃新消息（push 返回 false）
    block,        ///< 阻塞等待空间可用
    reject        ///< 满时立即返回 false
};

/// 消费者模式
enum class consumer_mode {
    single,        ///< 单消费者，只有一个线程能 pop
    multi_compete, ///< 多消费者竞争，谁先 pop 到是谁的
    broadcast      ///< 每个注册的消费者都能收到完整副本
};

/**
 * @brief 异步缓冲队列模板类
 *
 * @tparam MsgT 消息类型，默认 std::string
 *
 * 线程安全：push/pop 可跨线程调用。
 */
template<typename MsgT = std::string>
class MYLIB_API message_queue {
public:
    struct config {
        size_t capacity = 100;                              ///< 队列容量
        overflow_policy overflow = overflow_policy::drop_oldest; ///< 溢出策略
        consumer_mode mode = consumer_mode::single;        ///< 消费者模式
    };

    explicit message_queue(config cfg = {})
        : cfg_(cfg)
        , running_(true)
    {}

    // ======================== 生产端 ========================

    /**
     * @brief 非阻塞推入
     * @return 成功返回 true，满时根据策略返回 false 或丢弃旧消息
     */
    bool push(MsgT msg) {
        std::lock_guard<std::mutex> lock(mtx_);
        if (!running_) return false;

        if (queue_.size() < cfg_.capacity) {
            queue_.push(std::move(msg));
            cv_.notify_one();
            return true;
        }

        // 满时策略处理
        switch (cfg_.overflow) {
            case overflow_policy::drop_oldest:
                queue_.pop();
                queue_.push(std::move(msg));
                return true;
            case overflow_policy::drop_newest:
                return false;
            case overflow_policy::reject:
                return false;
            case overflow_policy::block:
                // block 策略在非阻塞 push 中退化为 reject
                return false;
        }
        return false;
    }

    /**
     * @brief 阻塞推入，等待空间可用
     */
    void push_blocking(MsgT msg) {
        std::unique_lock<std::mutex> lock(mtx_);
        cv_not_full_.wait(lock, [this] {
            return queue_.size() < cfg_.capacity || !running_;
        });
        if (!running_) return;
        queue_.push(std::move(msg));
        cv_.notify_one();
    }

    // ======================== 消费端 (single / multi_compete) ========================

    /**
     * @brief 非阻塞弹出
     * @return 成功返回 true，空队列返回 false
     */
    bool try_pop(MsgT& out) {
        std::lock_guard<std::mutex> lock(mtx_);
        if (queue_.empty()) return false;
        out = std::move(queue_.front());
        queue_.pop();
        cv_not_full_.notify_one();
        return true;
    }

    /**
     * @brief 带超时的弹出
     * @return 成功返回 true，超时返回 false
     */
    bool try_pop(MsgT& out, int timeout_ms) {
        std::unique_lock<std::mutex> lock(mtx_);
        if (!cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                          [this] { return !queue_.empty() || !running_; })) {
            return false;
        }
        if (queue_.empty()) return false;
        out = std::move(queue_.front());
        queue_.pop();
        cv_not_full_.notify_one();
        return true;
    }

    /**
     * @brief 阻塞弹出，等待消息可用
     */
    MsgT pop() {
        std::unique_lock<std::mutex> lock(mtx_);
        cv_.wait(lock, [this] { return !queue_.empty() || !running_; });
        if (queue_.empty()) return MsgT{};
        MsgT val = std::move(queue_.front());
        queue_.pop();
        cv_not_full_.notify_one();
        return val;
    }

    // ======================== broadcast 模式 ========================

    /**
     * @brief 注册广播消费者，返回 consumer_id
     */
    uint64_t broadcast_register() {
        std::lock_guard<std::mutex> lock(mtx_);
        uint64_t id = next_consumer_id_++;
        consumer_offsets_[id] = 0;
        return id;
    }

    /**
     * @brief 按消费者偏移拉取（broadcast 模式）
     */
    bool try_pop_for(MsgT& out, uint64_t consumer_id) {
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = consumer_offsets_.find(consumer_id);
        if (it == consumer_offsets_.end()) return false;
        if (it->second >= history_.size()) return false;
        out = history_[it->second];
        it->second++;
        return true;
    }

    // ======================== 状态 ========================

    size_t size() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return queue_.size();
    }

    bool empty() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return queue_.empty();
    }

    bool full() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return queue_.size() >= cfg_.capacity;
    }

    void clear() {
        std::lock_guard<std::mutex> lock(mtx_);
        while (!queue_.empty()) queue_.pop();
        cv_not_full_.notify_all();
    }

    void shutdown() {
        running_ = false;
        cv_.notify_all();
        cv_not_full_.notify_all();
    }

    bool is_running() const { return running_; }

private:
    config cfg_;
    std::atomic<bool> running_;

    mutable std::mutex mtx_;
    std::condition_variable cv_;
    std::condition_variable cv_not_full_;

    std::queue<MsgT> queue_;

    // broadcast 模式支持
    std::vector<MsgT> history_;                              ///< 广播历史（用于 broadcast）
    std::unordered_map<uint64_t, size_t> consumer_offsets_;  ///< 消费者偏移
    uint64_t next_consumer_id_ = 1;
};

} // namespace message::core
```

- [ ] **Step 3: 验证编译**

```bash
cd build && cmake .. && cmake --build . --target mylib_message 2>&1 | head -20
```

预期：编译通过（头文件模板，无链接错误）

---

### Task 2: message_tree 层级路由

**Covers:** [S3]

**Files:**
- Create: `include/message/core/message_tree.h`
- Create: `src/message/core/message_tree.cpp`

**Interfaces:**
- Consumes: 无（独立组件）
- Produces: `message::core::message_tree` 类

- [ ] **Step 1: 编写 message_tree.h**

```cpp
#pragma once

/**
 * @file message_tree.h
 * @brief 层级路由 Trie 树 — 通配符 topic 匹配
 */

#include <string>
#include <functional>
#include <memory>
#include <vector>
#include <unordered_map>
#include <mutex>
#include <shared_mutex>
#include <cstdint>
#include "../../config.hpp"

namespace message::core {

/**
 * @brief 层级 topic 路由树
 *
 * topic 格式：路径风格 /sensor/camera/image
 * 通配符：+ 匹配单级，* 匹配多级
 *
 * 线程安全：读多写少，使用 shared_mutex。
 */
class MYLIB_API message_tree {
public:
    using callback_t = std::function<void(const std::string& topic,
                                          const std::string& data)>;

    message_tree() = default;

    /**
     * @brief 注册订阅
     * @param pattern 订阅模式（支持 + 和 * 通配符）
     * @param callback 消息回调
     * @return subscription_id（用于取消订阅）
     */
    uint64_t subscribe(const std::string& pattern, callback_t callback);

    /**
     * @brief 取消订阅
     * @param id subscribe 返回的 subscription_id
     */
    void unsubscribe(uint64_t id);

    /**
     * @brief 发布消息（路由到所有匹配的订阅者）
     * @param topic 完整 topic 路径
     * @param data 消息数据
     */
    void publish(const std::string& topic, const std::string& data);

    /**
     * @brief 查询匹配的订阅者数量
     */
    size_t match_count(const std::string& topic) const;

    /**
     * @brief 清空所有订阅
     */
    void clear();

    /**
     * @brief 获取订阅总数
     */
    size_t subscription_count() const;

private:
    /// Trie 节点
    struct trie_node {
        std::unordered_map<std::string, std::unique_ptr<trie_node>> children;
        std::vector<std::pair<uint64_t, callback_t>> callbacks;
    };

    mutable std::shared_mutex mtx_;
    std::unique_ptr<trie_node> root_{std::make_unique<trie_node>()};
    uint64_t next_id_ = 1;

    /// 按 '/' 分割路径
    static std::vector<std::string> split_path(const std::string& path);

    /// 递归插入模式到 Trie
    void insert_pattern(trie_node* node,
                        const std::vector<std::string>& parts,
                        size_t depth,
                        uint64_t id,
                        callback_t callback);

    /// 递归查找匹配的回调
    void find_matches(const trie_node* node,
                      const std::vector<std::string>& parts,
                      size_t depth,
                      std::vector<callback_t>& results) const;

    /// 递归统计匹配数
    size_t count_matches(const trie_node* node,
                         const std::vector<std::string>& parts,
                         size_t depth) const;

    /// 递归删除订阅
    bool remove_id(trie_node* node, uint64_t id);
};

} // namespace message::core
```

- [ ] **Step 2: 编写 message_tree.cpp**

```cpp
#include "message/core/message_tree.h"
#include <sstream>

namespace message::core {

std::vector<std::string> message_tree::split_path(const std::string& path) {
    std::vector<std::string> parts;
    std::istringstream iss(path);
    std::string part;
    while (std::getline(iss, part, '/')) {
        if (!part.empty()) {
            parts.push_back(part);
        }
    }
    return parts;
}

void message_tree::insert_pattern(trie_node* node,
                                   const std::vector<std::string>& parts,
                                   size_t depth,
                                   uint64_t id,
                                   callback_t callback) {
    if (depth == parts.size()) {
        node->callbacks.emplace_back(id, std::move(callback));
        return;
    }

    const std::string& key = parts[depth];
    if (node->children.find(key) == node->children.end()) {
        node->children[key] = std::make_unique<trie_node>();
    }
    insert_pattern(node->children[key].get(), parts, depth + 1, id, std::move(callback));
}

void message_tree::find_matches(const trie_node* node,
                                 const std::vector<std::string>& parts,
                                 size_t depth,
                                 std::vector<callback_t>& results) const {
    if (!node) return;

    // 收集当前节点的所有回调
    for (const auto& [id, cb] : node->callbacks) {
        results.push_back(cb);
    }

    if (depth == parts.size()) return;

    // 精确匹配
    auto it = node->children.find(parts[depth]);
    if (it != node->children.end()) {
        find_matches(it->second.get(), parts, depth + 1, results);
    }

    // + 通配符：匹配单级
    auto plus_it = node->children.find("+");
    if (plus_it != node->children.end()) {
        find_matches(plus_it->second.get(), parts, depth + 1, results);
    }

    // * 通配符：匹配多级（当前层级及所有后续层级）
    auto star_it = node->children.find("*");
    if (star_it != node->children.end()) {
        // * 匹配从当前到末尾的所有层级
        for (size_t d = depth; d <= parts.size(); ++d) {
            find_matches(star_it->second.get(), parts, d, results);
        }
    }
}

size_t message_tree::count_matches(const trie_node* node,
                                    const std::vector<std::string>& parts,
                                    size_t depth) const {
    if (!node) return 0;

    size_t count = node->callbacks.size();

    if (depth == parts.size()) return count;

    auto it = node->children.find(parts[depth]);
    if (it != node->children.end()) {
        count += count_matches(it->second.get(), parts, depth + 1);
    }

    auto plus_it = node->children.find("+");
    if (plus_it != node->children.end()) {
        count += count_matches(plus_it->second.get(), parts, depth + 1);
    }

    auto star_it = node->children.find("*");
    if (star_it != node->children.end()) {
        for (size_t d = depth; d <= parts.size(); ++d) {
            count += count_matches(star_it->second.get(), parts, d);
        }
    }

    return count;
}

bool message_tree::remove_id(trie_node* node, uint64_t id) {
    if (!node) return false;

    bool removed = false;
    for (auto it = node->callbacks.begin(); it != node->callbacks.end(); ) {
        if (it->first == id) {
            it = node->callbacks.erase(it);
            removed = true;
        } else {
            ++it;
        }
    }

    for (auto& [key, child] : node->children) {
        if (remove_id(child.get(), id)) {
            removed = true;
        }
    }

    return removed;
}

uint64_t message_tree::subscribe(const std::string& pattern, callback_t callback) {
    std::unique_lock lock(mtx_);
    uint64_t id = next_id_++;
    auto parts = split_path(pattern);
    insert_pattern(root_.get(), parts, 0, id, std::move(callback));
    return id;
}

void message_tree::unsubscribe(uint64_t id) {
    std::unique_lock lock(mtx_);
    remove_id(root_.get(), id);
}

void message_tree::publish(const std::string& topic, const std::string& data) {
    std::vector<callback_t> callbacks;
    {
        std::shared_lock lock(mtx_);
        auto parts = split_path(topic);
        find_matches(root_.get(), parts, 0, callbacks);
    }
    // 在锁外执行回调，避免死锁
    for (const auto& cb : callbacks) {
        cb(topic, data);
    }
}

size_t message_tree::match_count(const std::string& topic) const {
    std::shared_lock lock(mtx_);
    auto parts = split_path(topic);
    return count_matches(root_.get(), parts, 0);
}

void message_tree::clear() {
    std::unique_lock lock(mtx_);
    root_ = std::make_unique<trie_node>();
}

size_t message_tree::subscription_count() const {
    std::shared_lock lock(mtx_);
    // 简化实现：遍历统计
    std::function<size_t(const trie_node*)> count = [&](const trie_node* node) -> size_t {
        size_t c = node->callbacks.size();
        for (const auto& [key, child] : node->children) {
            c += count(child.get());
        }
        return c;
    };
    return count(root_.get());
}

} // namespace message::core
```

- [ ] **Step 3: 创建 src/message/core 目录**

```bash
mkdir -p src/message/core
```

- [ ] **Step 4: 修改 CMakeLists.txt 注册源文件**

在 `src/message/CMakeLists.txt` 中添加：

```cmake
mylib_add_library(
    NAME message
    SOURCES
        console.cpp
        format_engine.cpp
        notification.cpp
        print.cpp
        core/message_tree.cpp
        core/message_bus.cpp
)
```

- [ ] **Step 5: 验证编译**

```bash
cd build && cmake .. && cmake --build . --target mylib_message 2>&1 | tail -10
```

预期：编译通过

---

### Task 3: message_bus 统一门面

**Covers:** [S5]

**Files:**
- Create: `include/message/core/message_bus.h`
- Create: `src/message/core/message_bus.cpp`

**Interfaces:**
- Consumes: message_tree, message_queue
- Produces: `message::core::message_bus` 类

- [ ] **Step 1: 编写 message_bus.h**

```cpp
#pragma once

/**
 * @file message_bus.h
 * @brief 进程内消息总线 — 串联 tree（路由）+ queue（缓冲）
 */

#include "message_tree.h"
#include "message_queue.h"
#include <string>
#include <functional>
#include <memory>
#include <unordered_map>
#include <mutex>
#include <cstdint>
#include "../../config.hpp"

namespace message::core {

/**
 * @brief 进程内消息总线
 *
 * publish → tree 路由 → 匹配的 subscriber 各自入队 → spin_once 驱动消费
 */
class MYLIB_API message_bus {
public:
    struct config {
        size_t queue_capacity = 100;                                        ///< 每个订阅者的队列容量
        overflow_policy overflow = overflow_policy::drop_oldest;            ///< 溢出策略
        message_queue<std::string>::consumer_mode mode =
            message_queue<std::string>::consumer_mode::single;              ///< 消费者模式
    };

    explicit message_bus(config cfg = {});
    ~message_bus();

    // ======================== 发布/订阅 ========================

    /**
     * @brief 发布消息（tree 路由 → 匹配的 subscriber 各自入队）
     */
    void publish(const std::string& topic, const std::string& data);

    /**
     * @brief 订阅（tree 注册 pattern + 创建独立 queue）
     * @return subscription_id
     */
    uint64_t subscribe(const std::string& pattern,
                       std::function<void(const std::string& data)> callback);

    /**
     * @brief 取消订阅
     */
    void unsubscribe(uint64_t id);

    /**
     * @brief 获取指定 topic 的 queue（拉取模式）
     */
    std::shared_ptr<message_queue<std::string>> get_queue(const std::string& topic);

    // ======================== 消费驱动 ========================

    /**
     * @brief 驱动消费：处理一轮所有就绪消息
     */
    void spin_once();

    // ======================== 状态 ========================

    size_t subscriber_count(const std::string& topic) const;
    size_t pending_count(const std::string& topic) const;

    /**
     * @brief 关闭总线
     */
    void shutdown();

private:
    config cfg_;
    message_tree tree_;

    mutable std::mutex mtx_;
    std::unordered_map<uint64_t, std::shared_ptr<message_queue<std::string>>> queues_;
    std::unordered_map<uint64_t, std::function<void(const std::string&)>> callbacks_;
    std::unordered_map<std::string, std::shared_ptr<message_queue<std::string>>> topic_queues_;
};

} // namespace message::core
```

- [ ] **Step 2: 编写 message_bus.cpp**

```cpp
#include "message/core/message_bus.h"

namespace message::core {

message_bus::message_bus(config cfg)
    : cfg_(cfg)
{}

message_bus::~message_bus() {
    shutdown();
}

void message_bus::publish(const std::string& topic, const std::string& data) {
    // tree 路由，找到所有匹配的订阅者，将数据推入各自的 queue
    tree_.publish(topic, data);
}

uint64_t message_bus::subscribe(const std::string& pattern,
                                 std::function<void(const std::string&)> callback) {
    // 创建独立 queue
    message_queue<std::string>::config q_cfg;
    q_cfg.capacity = cfg_.queue_capacity;
    q_cfg.overflow = cfg_.overflow;
    q_cfg.mode = cfg_.mode;

    auto queue = std::make_shared<message_queue<std::string>>(q_cfg);

    // 注册到 tree，tree 匹配时会调用回调将数据推入 queue
    uint64_t id = tree_.subscribe(pattern,
        [this, queue](const std::string& topic, const std::string& data) {
            queue->push(data);
        });

    {
        std::lock_guard lock(mtx_);
        queues_[id] = queue;
        callbacks_[id] = std::move(callback);
        // 按 pattern 分组 queue（用于 get_queue）
        topic_queues_[pattern] = queue;
    }

    return id;
}

void message_bus::unsubscribe(uint64_t id) {
    tree_.unsubscribe(id);
    std::lock_guard lock(mtx_);
    queues_.erase(id);
    callbacks_.erase(id);
}

std::shared_ptr<message_queue<std::string>> message_bus::get_queue(const std::string& topic) {
    std::lock_guard lock(mtx_);
    auto it = topic_queues_.find(topic);
    if (it != topic_queues_.end()) return it->second;

    // 创建新的 queue 并注册到 tree
    message_queue<std::string>::config q_cfg;
    q_cfg.capacity = cfg_.queue_capacity;
    q_cfg.overflow = cfg_.overflow;
    q_cfg.mode = cfg_.mode;

    auto queue = std::make_shared<message_queue<std::string>>(q_cfg);
    topic_queues_[topic] = queue;

    // 注册一个空回调到 tree，使 publish 时数据入队
    uint64_t id = tree_.subscribe(topic,
        [queue](const std::string&, const std::string& data) {
            queue->push(data);
        });
    queues_[id] = queue;

    return queue;
}

void message_bus::spin_once() {
    std::unordered_map<uint64_t, std::shared_ptr<message_queue<std::string>>> local_queues;
    std::unordered_map<uint64_t, std::function<void(const std::string&)>> local_callbacks;
    {
        std::lock_guard lock(mtx_);
        local_queues = queues_;
        local_callbacks = callbacks_;
    }

    for (auto& [id, queue] : local_queues) {
        std::string msg;
        if (queue->try_pop(msg)) {
            auto cb_it = local_callbacks.find(id);
            if (cb_it != local_callbacks.end() && cb_it->second) {
                cb_it->second(msg);
            }
        }
    }
}

size_t message_bus::subscriber_count(const std::string& topic) const {
    return tree_.match_count(topic);
}

size_t message_bus::pending_count(const std::string& topic) const {
    std::lock_guard lock(mtx_);
    auto it = topic_queues_.find(topic);
    if (it != topic_queues_.end()) {
        return it->second->size();
    }
    return 0;
}

void message_bus::shutdown() {
    std::lock_guard lock(mtx_);
    for (auto& [id, queue] : queues_) {
        queue->shutdown();
    }
}

} // namespace message::core
```

- [ ] **Step 3: 验证编译**

```bash
cd build && cmake .. && cmake --build . --target mylib_message 2>&1 | tail -10
```

预期：编译通过

---

### Task 4: queue_transport 桥接 node 层

**Covers:** [S6]

**Files:**
- Create: `include/message/node/queue_transport.h`
- Create: `src/message/node/queue_transport.cpp`

**Interfaces:**
- Consumes: message_bus, transport 接口
- Produces: `message::node::queue_transport` 类

- [ ] **Step 1: 编写 queue_transport.h**

```cpp
#pragma once

/**
 * @file queue_transport.h
 * @brief 队列传输层 — 基于 message_bus 的进程内异步传输
 */

#include "transport.h"
#include "../core/message_bus.h"

#include <string>
#include <functional>
#include <memory>
#include <unordered_map>
#include <mutex>

namespace message::node {

/**
 * @brief 队列传输层实现
 *
 * 内部使用 message_bus 实现进程内异步消息传递。
 * publish 时消息入队，spin_once 驱动消费。
 *
 * 与 intra_process_transport 的区别：
 * - intra_process_transport: 同步直调，发布者阻塞到所有订阅者处理完
 * - queue_transport: 异步队列，发布者立即返回，消费由 spin_once 驱动
 */
class MYLIB_API queue_transport : public transport {
public:
    struct config {
        size_t queue_capacity = 100;
        message::core::overflow_policy overflow =
            message::core::overflow_policy::drop_oldest;
    };

    explicit queue_transport(config cfg = {});
    ~queue_transport() override;

    // ======================== transport 接口 ========================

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

    // ======================== 队列传输层专有 ========================

    /**
     * @brief 驱动消费：处理一轮队列消息
     */
    void spin_once();

    /**
     * @brief 获取内部 message_bus（供高级用法）
     */
    message::core::message_bus& get_bus();

    /**
     * @brief 获取指定 topic 的队列（拉取模式）
     */
    std::shared_ptr<message::core::message_queue<std::string>> get_queue(
        const std::string& topic);

    /**
     * @brief 获取指定 topic 的订阅者数量
     */
    size_t get_subscriber_count(const std::string& topic) const;

private:
    std::unique_ptr<message::core::message_bus> bus_;
    std::atomic<bool> running_{false};

    mutable std::mutex svc_mtx_;
    std::unordered_map<std::string,
        std::function<std::string(const std::string&)>> services_;
};

} // namespace message::node
```

- [ ] **Step 2: 编写 queue_transport.cpp**

```cpp
#include "message/node/queue_transport.h"

namespace message::node {

queue_transport::queue_transport(config cfg)
    : bus_(std::make_unique<message::core::message_bus>(
        message::core::message_bus::config{
            cfg.queue_capacity,
            cfg.overflow,
            message::core::consumer_mode::single
        }))
{}

queue_transport::~queue_transport() {
    shutdown();
}

void queue_transport::publish(const std::string& topic, const std::string& data) {
    if (!running_) return;
    bus_->publish(topic, data);
}

void queue_transport::subscribe(const std::string& topic,
                                 std::function<void(const std::string&)> callback) {
    bus_->subscribe(topic, std::move(callback));
}

void queue_transport::advertise_service(const std::string& name,
                                         std::function<std::string(const std::string&)> handler) {
    std::lock_guard lock(svc_mtx_);
    services_[name] = std::move(handler);
}

std::string queue_transport::call_service(const std::string& host, int port,
                                            const std::string& service_name,
                                            const std::string& request,
                                            int timeout_ms) {
    // 同进程内直接调用 handler
    std::lock_guard lock(svc_mtx_);
    auto it = services_.find(service_name);
    if (it != services_.end()) {
        return it->second(request);
    }
    return "";
}

void queue_transport::start() {
    running_ = true;
}

void queue_transport::shutdown() {
    running_ = false;
    bus_->shutdown();
}

bool queue_transport::is_running() const {
    return running_;
}

const char* queue_transport::get_type() const {
    return "queue_transport";
}

void queue_transport::spin_once() {
    bus_->spin_once();
}

message::core::message_bus& queue_transport::get_bus() {
    return *bus_;
}

std::shared_ptr<message::core::message_queue<std::string>> queue_transport::get_queue(
    const std::string& topic) {
    return bus_->get_queue(topic);
}

size_t queue_transport::get_subscriber_count(const std::string& topic) const {
    return bus_->subscriber_count(topic);
}

} // namespace message::node
```

- [ ] **Step 3: 修改 node CMakeLists.txt**

在 `src/message/node/CMakeLists.txt` 的 `add_library` 中添加 `queue_transport.cpp`：

```cmake
add_library(mylib_message_node STATIC
    transport.cpp
    http_transport.cpp
    queue_transport.cpp
    node_handle.cpp
    node_master.cpp
)
```

- [ ] **Step 4: 验证编译**

```bash
cd build && cmake .. && cmake --build . --target mylib_message_node 2>&1 | tail -10
```

预期：编译通过

---

### Task 5: node_handle async 模式集成

**Covers:** [S6]

**Files:**
- Modify: `include/message/node/node_handle.h` — 添加 node_mode 枚举和 async 工厂方法
- Modify: `src/message/node/node_handle.cpp` — 实现 async 模式

**Interfaces:**
- Consumes: queue_transport
- Produces: `node_handle::create(name, node_mode)` 工厂方法

- [ ] **Step 1: 修改 node_handle.h**

在 `node_handle.h` 中添加：

```cpp
/// 节点模式
enum class node_mode {
    sync,  ///< 同步模式（使用 intra_process_transport）
    async  ///< 异步模式（使用 queue_transport）
};
```

在 `node_handle` 类中添加新的工厂方法：

```cpp
/**
 * @brief 创建节点（指定模式）
 * @param name 节点名
 * @param mode 节点模式
 */
static std::shared_ptr<node_handle> create(const std::string& name,
                                           node_mode mode);
```

添加 `spin_once` 方法声明（已有则跳过）：

```cpp
/// 处理一轮事件（async 模式下驱动队列消费）
void spin_once();
```

- [ ] **Step 2: 修改 node_handle.cpp 实现 async 模式**

在 `node_handle.cpp` 中添加 `create(name, mode)` 的实现：

```cpp
std::shared_ptr<node_handle> node_handle::create(const std::string& name,
                                                  node_mode mode) {
    auto p = std::make_unique<impl>();
    p->name = name;

    if (mode == node_mode::async) {
        auto qt = std::make_shared<queue_transport>();
        qt->start();
        p->transport = qt;
        p->queue_transport_ptr = qt;
    } else {
        auto ipt = std::make_shared<intra_process_transport>();
        ipt->start();
        p->transport = ipt;
    }

    return std::shared_ptr<node_handle>(new node_handle(std::move(p)));
}
```

在 `impl` 结构中添加：

```cpp
std::shared_ptr<queue_transport> queue_transport_ptr;
```

实现 `spin_once`：

```cpp
void node_handle::spin_once() {
    if (impl_ && impl_->queue_transport_ptr) {
        impl_->queue_transport_ptr->spin_once();
    }
}
```

- [ ] **Step 3: 验证编译**

```bash
cd build && cmake .. && cmake --build . --target mylib_message_node 2>&1 | tail -10
```

预期：编译通过

---

### Task 6: 进程内消息测试

**Covers:** [S7, S8]

**Files:**
- Create: `examples/test_message_bus.cpp`

**Interfaces:**
- Consumes: message_tree, message_queue, message_bus, queue_transport, node_handle

- [ ] **Step 1: 编写 test_message_bus.cpp**

```cpp
/**
 * @file test_message_bus.cpp
 * @brief 进程内消息基础设施测试
 *
 * 测试覆盖：
 * 1. message_queue 基本 push/pop
 * 2. message_queue 溢出策略
 * 3. message_queue 多消费者竞争
 * 4. message_queue broadcast 模式
 * 5. message_tree 单级路由
 * 6. message_tree 通配符匹配
 * 7. message_tree 取消订阅
 * 8. message_bus 发布订阅
 * 9. message_bus spin_once 异步消费
 * 10. queue_transport 集成
 * 11. node_handle async 模式
 * 12. 线程安全并发测试
 */

#include "message/core/message_tree.h"
#include "message/core/message_queue.h"
#include "message/core/message_bus.h"
#include "message/node/queue_transport.h"
#include "message/node/node_handle.h"

#include <iostream>
#include <cassert>
#include <thread>
#include <atomic>
#include <chrono>
#include <vector>
#include <string>

using namespace message::core;
using namespace message::node;

static int g_passed = 0;
static int g_failed = 0;

#define TEST(name) \
    std::cout << "[TEST] " << name << " ... "; \
    try

#define PASS() \
    std::cout << "PASS" << std::endl; \
    g_passed++

#define FAIL(msg) \
    std::cout << "FAIL: " << msg << std::endl; \
    g_failed++

#define ASSERT_EQ(a, b) \
    if ((a) != (b)) { \
        throw std::runtime_error("ASSERT_EQ failed at line " + std::to_string(__LINE__)); \
    }

#define ASSERT_TRUE(expr) \
    if (!(expr)) { \
        throw std::runtime_error("ASSERT_TRUE failed at line " + std::to_string(__LINE__)); \
    }

// ============================================================
// Test 1: message_queue 基本 push/pop
// ============================================================

void test_queue_basic() {
    TEST("message_queue 基本 push/pop") {
        message_queue<int> q({10, overflow_policy::drop_oldest, consumer_mode::single});

        ASSERT_TRUE(q.empty());
        ASSERT_EQ(q.size(), 0u);

        q.push(1);
        q.push(2);
        q.push(3);

        ASSERT_EQ(q.size(), 3u);
        ASSERT_TRUE(!q.empty());

        int val;
        ASSERT_TRUE(q.try_pop(val));
        ASSERT_EQ(val, 1);

        ASSERT_TRUE(q.try_pop(val));
        ASSERT_EQ(val, 2);

        ASSERT_TRUE(q.try_pop(val));
        ASSERT_EQ(val, 3);

        ASSERT_TRUE(q.empty());
        ASSERT_TRUE(!q.try_pop(val));

        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// Test 2: message_queue 溢出策略
// ============================================================

void test_queue_overflow_drop_oldest() {
    TEST("message_queue 溢出策略 drop_oldest") {
        message_queue<int> q({3, overflow_policy::drop_oldest, consumer_mode::single});

        q.push(1);
        q.push(2);
        q.push(3);
        ASSERT_TRUE(q.full());

        // 第 4 个消息应该丢弃最旧的（1）
        ASSERT_TRUE(q.push(4));
        ASSERT_EQ(q.size(), 3u);

        int val;
        q.try_pop(val);
        ASSERT_EQ(val, 2);  // 1 被丢弃了

        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

void test_queue_overflow_reject() {
    TEST("message_queue 溢出策略 reject") {
        message_queue<int> q({2, overflow_policy::reject, consumer_mode::single});

        q.push(1);
        q.push(2);
        ASSERT_TRUE(q.full());

        // 满时应该返回 false
        ASSERT_TRUE(!q.push(3));
        ASSERT_EQ(q.size(), 2u);

        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// Test 3: message_queue 多消费者竞争
// ============================================================

void test_queue_multi_compete() {
    TEST("message_queue 多消费者竞争") {
        message_queue<int> q({100, overflow_policy::drop_oldest, consumer_mode::multi_compete});

        for (int i = 0; i < 10; ++i) {
            q.push(i);
        }

        std::atomic<int> total_popped{0};
        std::vector<std::thread> threads;

        for (int t = 0; t < 3; ++t) {
            threads.emplace_back([&q, &total_popped]() {
                int val;
                while (q.try_pop(val)) {
                    total_popped++;
                }
            });
        }

        for (auto& th : threads) th.join();

        ASSERT_EQ(total_popped.load(), 10);
        ASSERT_TRUE(q.empty());

        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// Test 4: message_queue broadcast 模式
// ============================================================

void test_queue_broadcast() {
    TEST("message_queue broadcast 模式") {
        message_queue<int> q({100, overflow_policy::drop_oldest, consumer_mode::broadcast});

        uint64_t consumer_a = q.broadcast_register();
        uint64_t consumer_b = q.broadcast_register();

        q.push(10);
        q.push(20);

        int val;
        // 消费者 A 从头读
        ASSERT_TRUE(q.try_pop_for(val, consumer_a));
        ASSERT_EQ(val, 10);
        ASSERT_TRUE(q.try_pop_for(val, consumer_a));
        ASSERT_EQ(val, 20);

        // 消费者 B 也从头读（独立偏移）
        ASSERT_TRUE(q.try_pop_for(val, consumer_b));
        ASSERT_EQ(val, 10);
        ASSERT_TRUE(q.try_pop_for(val, consumer_b));
        ASSERT_EQ(val, 20);

        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// Test 5: message_tree 单级路由
// ============================================================

void test_tree_single_level() {
    TEST("message_tree 单级路由") {
        message_tree tree;

        std::atomic<int> count{0};
        std::string last_data;

        tree.subscribe("/camera/image", [&](const std::string& topic, const std::string& data) {
            count++;
            last_data = data;
        });

        tree.publish("/camera/image", "frame1");
        ASSERT_EQ(count.load(), 1);
        ASSERT_EQ(last_data, std::string("frame1"));

        // 不匹配的 topic
        tree.publish("/lidar/points", "pts1");
        ASSERT_EQ(count.load(), 1);

        ASSERT_EQ(tree.match_count("/camera/image"), 1u);
        ASSERT_EQ(tree.subscription_count(), 1u);

        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// Test 6: message_tree 通配符匹配
// ============================================================

void test_tree_wildcard() {
    TEST("message_tree 通配符匹配 (+ 和 *)") {
        message_tree tree;

        std::atomic<int> count_all{0};
        std::atomic<int> count_sensor{0};

        // * 匹配 /sensor/ 下所有
        tree.subscribe("/sensor/*", [&](const std::string&, const std::string&) {
            count_all++;
        });

        // + 匹配 /sensor/ 下一级
        tree.subscribe("/sensor/+/image", [&](const std::string&, const std::string&) {
            count_sensor++;
        });

        tree.publish("/sensor/camera/image", "img1");
        ASSERT_EQ(count_all.load(), 1);   // * 匹配
        ASSERT_EQ(count_sensor.load(), 1); // + 匹配

        tree.publish("/sensor/lidar/points", "pts1");
        ASSERT_EQ(count_all.load(), 2);   // * 匹配
        ASSERT_EQ(count_sensor.load(), 1); // + 不匹配（不是 image）

        tree.publish("/sensor/camera/depth", "d1");
        ASSERT_EQ(count_all.load(), 3);   // * 匹配
        ASSERT_EQ(count_sensor.load(), 1); // + 不匹配（不是 image）

        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// Test 7: message_tree 取消订阅
// ============================================================

void test_tree_unsubscribe() {
    TEST("message_tree 取消订阅") {
        message_tree tree;

        std::atomic<int> count{0};

        uint64_t id = tree.subscribe("/test", [&](const std::string&, const std::string&) {
            count++;
        });

        tree.publish("/test", "msg1");
        ASSERT_EQ(count.load(), 1);

        tree.unsubscribe(id);

        tree.publish("/test", "msg2");
        ASSERT_EQ(count.load(), 1);  // 不再收到

        ASSERT_EQ(tree.subscription_count(), 0u);

        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// Test 8: message_bus 发布订阅
// ============================================================

void test_bus_pubsub() {
    TEST("message_bus 发布订阅") {
        message_bus bus({10, overflow_policy::drop_oldest,
                        message_queue<std::string>::consumer_mode::single});

        std::atomic<int> received{0};
        std::string last_data;

        bus.subscribe("/camera/image", [&](const std::string& data) {
            received++;
            last_data = data;
        });

        bus.publish("/camera/image", "frame1");
        bus.publish("/camera/image", "frame2");

        // 需要 spin_once 驱动消费
        bus.spin_once();
        ASSERT_EQ(received.load(), 1);
        ASSERT_EQ(last_data, std::string("frame1"));

        bus.spin_once();
        ASSERT_EQ(received.load(), 2);
        ASSERT_EQ(last_data, std::string("frame2"));

        bus.shutdown();
        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// Test 9: message_bus spin_once 异步消费
// ============================================================

void test_bus_spin_once() {
    TEST("message_bus spin_once 异步消费") {
        message_bus bus({100, overflow_policy::drop_oldest,
                        message_queue<std::string>::consumer_mode::single});

        std::atomic<int> count{0};

        bus.subscribe("/data", [&](const std::string&) {
            count++;
        });

        // 发布 5 条消息
        for (int i = 0; i < 5; ++i) {
            bus.publish("/data", "msg_" + std::to_string(i));
        }

        // 一次 spin_once 只消费一条
        bus.spin_once();
        ASSERT_EQ(count.load(), 1);

        // 继续消费直到空
        while (bus.pending_count("/data") > 0) {
            bus.spin_once();
        }
        ASSERT_EQ(count.load(), 5);

        bus.shutdown();
        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// Test 10: queue_transport 集成
// ============================================================

void test_queue_transport() {
    TEST("queue_transport 集成") {
        queue_transport qt;
        qt.start();

        std::atomic<int> received{0};
        std::string last_data;

        qt.subscribe("/test", [&](const std::string& data) {
            received++;
            last_data = data;
        });

        qt.publish("/test", "hello");
        qt.publish("/test", "world");

        // 异步消费
        qt.spin_once();
        ASSERT_EQ(received.load(), 1);
        ASSERT_EQ(last_data, std::string("hello"));

        qt.spin_once();
        ASSERT_EQ(received.load(), 2);
        ASSERT_EQ(last_data, std::string("world"));

        // service 调用（同步）
        qt.advertise_service("/add", [](const std::string& req) -> std::string {
            return "ok";
        });
        std::string resp = qt.call_service("", 0, "/add", "{}");
        ASSERT_EQ(resp, std::string("ok"));

        qt.shutdown();
        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// Test 11: node_handle async 模式
// ============================================================

void test_node_handle_async() {
    TEST("node_handle async 模式") {
        auto node = node_handle::create("async_node", node_mode::async);

        std::atomic<int> received{0};

        auto sub = node->subscribe("/topic", [&](const std::string& data) {
            received++;
        });

        node->publish("/topic", "msg1");
        node->publish("/topic", "msg2");

        // 需要 spin_once 驱动消费
        node->spin_once();
        ASSERT_EQ(received.load(), 1);

        node->spin_once();
        ASSERT_EQ(received.load(), 2);

        node->shutdown();
        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// Test 12: 线程安全并发测试
// ============================================================

void test_concurrent_safety() {
    TEST("线程安全：多线程并发 publish/pop") {
        message_queue<int> q({1000, overflow_policy::drop_oldest, consumer_mode::multi_compete});

        const int producer_count = 4;
        const int msgs_per_producer = 1000;
        const int total = producer_count * msgs_per_producer;

        std::atomic<int> produced{0};
        std::atomic<int> consumed{0};

        std::vector<std::thread> producers;
        for (int p = 0; p < producer_count; ++p) {
            producers.emplace_back([&q, &produced, p, msgs_per_producer]() {
                for (int i = 0; i < msgs_per_producer; ++i) {
                    q.push(p * msgs_per_producer + i);
                    produced++;
                }
            });
        }

        std::vector<std::thread> consumers;
        for (int c = 0; c < 2; ++c) {
            consumers.emplace_back([&q, &consumed, total]() {
                int val;
                while (consumed.load() < total) {
                    if (q.try_pop(val)) {
                        consumed++;
                    }
                }
            });
        }

        for (auto& t : producers) t.join();
        // 等待消费者处理完
        for (auto& t : consumers) t.join();

        ASSERT_EQ(consumed.load(), total);

        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// main
// ============================================================

int main() {
    std::cout << "========================================" << std::endl;
    std::cout << "  进程内消息基础设施测试" << std::endl;
    std::cout << "========================================" << std::endl;

    // message_queue 测试
    test_queue_basic();
    test_queue_overflow_drop_oldest();
    test_queue_overflow_reject();
    test_queue_multi_compete();
    test_queue_broadcast();

    // message_tree 测试
    test_tree_single_level();
    test_tree_wildcard();
    test_tree_unsubscribe();

    // message_bus 测试
    test_bus_pubsub();
    test_bus_spin_once();

    // 集成测试
    test_queue_transport();
    test_node_handle_async();
    test_concurrent_safety();

    std::cout << "========================================" << std::endl;
    std::cout << "  结果: " << g_passed << " 通过, " << g_failed << " 失败" << std::endl;
    std::cout << "========================================" << std::endl;

    return g_failed > 0 ? 1 : 0;
}
```

- [ ] **Step 2: 添加 CMake 测试目标**

在 `examples/CMakeLists.txt`（或适当的测试 CMakeLists）中添加：

```cmake
add_executable(test_message_bus test_message_bus.cpp)
target_link_libraries(test_message_bus PRIVATE mylib_message_node)
```

- [ ] **Step 3: 编译并运行测试**

```bash
cd build && cmake .. && cmake --build . --target test_message_bus
./test_message_bus
```

预期：全部 12 个测试通过

---

### Task 7: 跨进程通讯测试验证

**Covers:** [S8]

**Files:**
- 无新增文件（验证现有测试通过）

- [ ] **Step 1: 编译并运行现有 node 测试**

```bash
cd build && cmake .. && cmake --build . --target test_message_node
./test_message_node
```

预期：现有 12 个测试全部通过（message_base、intra_process、http_transport、node_master、跨进程、组播发现等）

- [ ] **Step 2: 验证 queue_transport 不影响现有功能**

确认 `intra_process_transport` 和 `http_transport` 的测试仍然通过。

---

### Task 8: 文档更新

**Covers:** [S7]

**Files:**
- Modify: `include/message/README.md` — 添加 message_bus 相关章节
- Modify: `docs/开发手册/message/05_api_node_subsystem.md` — 添加 queue_transport 说明

- [ ] **Step 1: 更新 README.md**

在 README.md 的"核心类/函数"表格中添加：

| 类名 | 说明 |
|------|------|
| `message_tree` | 层级路由 Trie 树，支持 + 和 * 通配符 |
| `message_queue` | 异步缓冲队列，支持单消费者/多消费者竞争/广播 |
| `message_bus` | 进程内消息总线，串联 tree + queue |
| `queue_transport` | 队列传输层，node 层异步模式 |

在"文件结构"表格中添加新文件条目。

在"使用示例"中添加 message_bus 使用示例。

- [ ] **Step 2: 更新 node 子系统文档**

在 `05_api_node_subsystem.md` 中添加 queue_transport 和 async 模式的说明。

- [ ] **Step 3: 提交**

```bash
git add -A
git commit -m "feat(message): 新增 message_bus 进程内消息基础设施

- message_tree: 层级路由 Trie 树，支持 + 和 * 通配符
- message_queue: 异步缓冲队列，可配置溢出策略和消费者模式
- message_bus: 统一门面，串联 tree + queue
- queue_transport: node 层异步传输实现
- node_handle: 新增 async 模式和 spin_once
- 12 项进程内消息测试全部通过
- 跨进程通讯测试保持通过"
```
