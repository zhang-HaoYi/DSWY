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
 * 适用于同进程内多节点/多线程间的通信：
 * - 订阅注册进进程级共享路由 intra_router（跨节点按 topic 分发）
 * - publish 统一经共享路由扇出到所有匹配订阅者
 * - service call 直接调用本 transport 注册的 handler（服务保持点对点、不进共享路由）
 * 
 * 零网络开销，零序列化（直接传递 string，调用方自行序列化/反序列化）
 */
class MYLIB_API intra_process_transport : public transport {
public:
    intra_process_transport() = default;
    ~intra_process_transport() override;

    // ======================== transport 接口 ========================

    void publish(const std::string& topic, const std::string& data) override;

    uint64_t subscribe(const std::string& topic,
                       std::function<void(const std::string&)> callback) override;

    void unsubscribe(uint64_t id) override;

    std::vector<std::string> get_subscribed_topics() const override;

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

    /// 获取本 transport 在指定 topic 上的订阅者数量
    size_t get_subscriber_count(const std::string& topic) const;

private:
    mutable std::shared_mutex mtx_;

    // 本 transport 的订阅（id → pattern），shutdown 时反注册防 UAF
    std::unordered_map<uint64_t, std::string> own_subs_;

    // service_name → handler（每节点独立，不进共享路由）
    std::unordered_map<std::string, std::function<std::string(const std::string&)>> services_;

    std::atomic<bool> running_{false};
};

#pragma warning(pop)

} // namespace message::node
