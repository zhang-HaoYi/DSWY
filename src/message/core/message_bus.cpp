#include "message/core/message_bus.h"

namespace message::core {

message_bus::message_bus()
    : message_bus(config{})
{}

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
