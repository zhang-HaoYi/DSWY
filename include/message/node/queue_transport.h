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
