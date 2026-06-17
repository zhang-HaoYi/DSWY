/**
 * @file transport.cpp
 * @brief intra_process_transport 实现
 */

#include "message/node/intra_process_transport.h"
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
    std::unique_lock lock(mtx_);
    subscribers_.clear();
    services_.clear();
}

bool intra_process_transport::is_running() const {
    return running_;
}

const char* intra_process_transport::get_type() const {
    return "intra_process";
}

void intra_process_transport::publish(const std::string& topic, const std::string& data) {
    if (!running_) return;

    std::shared_lock lock(mtx_);
    auto it = subscribers_.find(topic);
    if (it == subscribers_.end()) return;

    // 复制回调列表（避免在持锁时回调）
    auto callbacks = it->second;
    lock.unlock();

    for (auto& cb : callbacks) {
        if (cb) {
            cb(data);
        }
    }
}

void intra_process_transport::subscribe(const std::string& topic,
                                        std::function<void(const std::string&)> callback) {
    std::unique_lock lock(mtx_);
    subscribers_[topic].push_back(std::move(callback));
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
    std::shared_lock lock(mtx_);
    auto it = subscribers_.find(topic);
    if (it == subscribers_.end()) return 0;
    return it->second.size();
}

} // namespace message::node
