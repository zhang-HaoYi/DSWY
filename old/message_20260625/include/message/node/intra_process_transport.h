#pragma once

/**
 * @file intra_process_transport.h
 * @brief 同进程传输层 — 回调直连，零网络开销
 */

#include "transport.h"
#include <string>
#include <functional>
#include <unordered_map>
#include <vector>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <condition_variable>
#include <queue>
#include <atomic>

namespace message::node {

#pragma warning(push)
#pragma warning(disable: 4251)

/**
 * @brief 同进程传输层实现
 * 
 * 适用于同进程内多线程间的通信：
 * - publish 时直接遍历回调列表同步/异步调用
 * - service call 直接调用注册的 handler
 * 
 * 零网络开销，零序列化（直接传递 string，调用方自行序列化/反序列化）
 */
class MYLIB_API intra_process_transport : public transport {
public:
    intra_process_transport() = default;
    ~intra_process_transport() override;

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

    // ======================== 内进程直调 ========================

    /// 查找服务 handler（供同进程内的 service_client 直接调用）
    std::function<std::string(const std::string&)> find_service(const std::string& name) const;

    /// 获取指定 topic 的订阅者数量
    size_t get_subscriber_count(const std::string& topic) const;

private:
    mutable std::shared_mutex mtx_;

    // topic → [callback 列表]
    std::unordered_map<std::string, std::vector<std::function<void(const std::string&)>>> subscribers_;

    // service_name → handler
    std::unordered_map<std::string, std::function<std::string(const std::string&)>> services_;

    std::atomic<bool> running_{false};
};

#pragma warning(pop)

} // namespace message::node
