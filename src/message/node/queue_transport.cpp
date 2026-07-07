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

std::string queue_transport::call_service([[maybe_unused]] const std::string& host,
                                            [[maybe_unused]] int port,
                                            const std::string& service_name,
                                            const std::string& request,
                                            [[maybe_unused]] int timeout_ms) {
    // 同进程内直接调用 handler，host/port/timeout_ms 在当前实现中无需使用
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
