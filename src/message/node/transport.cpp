/**
 * @file transport.cpp
 * @brief intra_process_transport 实现
 */

#include "message/node/intra_process_transport.h"
#include "message/node/intra_router.h"
#include "message/node/message_base.h"

namespace message::node {

// ============================================================
// intra_process_transport
// ============================================================

intra_process_transport::~intra_process_transport() {
    shutdown();
}

void intra_process_transport::start() {
    running_ = true;
}

void intra_process_transport::shutdown() {
    running_ = false;

    // 反注册本 transport 的全部订阅（防残留捕获 this 的回调）
    std::unordered_map<uint64_t, std::string> own;
    {
        std::unique_lock lock(mtx_);
        own.swap(own_subs_);
        services_.clear();
    }
    for (const auto& [id, pattern] : own) {
        (void)pattern;
        intra_router::instance().unsubscribe(id);
    }
}

bool intra_process_transport::is_running() const {
    return running_;
}

const char* intra_process_transport::get_type() const {
    return "intra_process";
}

void intra_process_transport::publish(const std::string& topic, const std::string& data) {
    if (!running_) return;

    // 经进程级共享路由分发（跨节点、按 topic 精确匹配）
    intra_router::instance().publish(topic, data);
}

uint64_t intra_process_transport::subscribe(const std::string& topic,
                                            std::function<void(const std::string&)> callback) {
    uint64_t id = intra_router::instance().subscribe(topic, std::move(callback));
    std::unique_lock lock(mtx_);
    own_subs_[id] = topic;
    return id;
}

void intra_process_transport::unsubscribe(uint64_t id) {
    {
        std::unique_lock lock(mtx_);
        own_subs_.erase(id);
    }
    intra_router::instance().unsubscribe(id);
}

std::vector<std::string> intra_process_transport::get_subscribed_topics() const {
    std::shared_lock lock(mtx_);
    std::vector<std::string> topics;
    topics.reserve(own_subs_.size());
    for (const auto& [id, pattern] : own_subs_) {
        (void)id;
        topics.push_back(pattern);
    }
    return topics;
}

void intra_process_transport::advertise_service(const std::string& name,
                                                std::function<std::string(const std::string&)> handler) {
    std::unique_lock lock(mtx_);
    services_[name] = std::move(handler);
}

std::string intra_process_transport::call_service(const std::string& host, int port,
                                                   const std::string& service_name,
                                                   const std::string& request,
                                                   int timeout_ms) {
    (void)host;
    (void)port;
    (void)timeout_ms;

    std::shared_lock lock(mtx_);
    auto it = services_.find(service_name);
    if (it == services_.end()) {
        return "";
    }
    auto handler = it->second;
    lock.unlock();

    return handler(request);
}

std::function<std::string(const std::string&)>
intra_process_transport::find_service(const std::string& name) const {
    std::shared_lock lock(mtx_);
    auto it = services_.find(name);
    if (it == services_.end()) return nullptr;
    return it->second;
}

size_t intra_process_transport::get_subscriber_count(const std::string& topic) const {
    // 统计本 transport 自己的订阅（跨节点共享路由不影响本节点视角）
    std::shared_lock lock(mtx_);
    size_t count = 0;
    for (const auto& [id, pattern] : own_subs_) {
        (void)id;
        if (pattern == topic) ++count;
    }
    return count;
}

} // namespace message::node
