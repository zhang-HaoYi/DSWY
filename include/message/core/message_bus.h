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
#include "../message_compat.h"

namespace MES::core {

/**
 * @brief 进程内消息总线
 *
 * publish → tree 路由 → 匹配的 subscriber 各自入队 → spin_once 驱动消费
 */
class DSWY_API message_bus {
public:
    struct config {
        size_t queue_capacity = 100;                                        ///< 每个订阅者的队列容量
        overflow_policy overflow = overflow_policy::drop_oldest;            ///< 溢出策略
        consumer_mode mode = consumer_mode::single;                         ///< 消费者模式
    };

    message_bus();
    explicit message_bus(config cfg);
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

} // namespace MES::core
