#include "message/node/queue_transport.h"
#include "message/node/intra_router.h"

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
    // 经进程级共享路由扇出（含本节点），回流进各节点自己的 bus 队列
    intra_router::instance().publish(topic, data);
}

uint64_t queue_transport::subscribe(const std::string& topic,
                                    std::function<void(const std::string&)> callback) {
    // ① 本节点 bus 注册（独立队列 + spin_once 消费）
    uint64_t bus_id = bus_->subscribe(topic, std::move(callback));

    // ② 共享路由桥接：其他节点 publish 的消息经此回流进本节点 bus
    uint64_t router_id = intra_router::instance().subscribe(
        topic, [this, topic](const std::string& data) {
            if (running_ && bus_) {
                bus_->publish(topic, data);
            }
        });

    std::lock_guard lock(sub_mtx_);
    sub_map_[bus_id] = router_id;
    sub_topics_[bus_id] = topic;
    return bus_id;
}

void queue_transport::unsubscribe(uint64_t id) {
    uint64_t router_id = 0;
    {
        std::lock_guard lock(sub_mtx_);
        auto it = sub_map_.find(id);
        if (it != sub_map_.end()) {
            router_id = it->second;
            sub_map_.erase(it);
        }
        sub_topics_.erase(id);
    }
    if (router_id != 0) {
        intra_router::instance().unsubscribe(router_id);
    }
    bus_->unsubscribe(id);
}

std::vector<std::string> queue_transport::get_subscribed_topics() const {
    std::lock_guard lock(sub_mtx_);
    std::vector<std::string> topics;
    topics.reserve(sub_topics_.size());
    for (const auto& [id, topic] : sub_topics_) {
        (void)id;
        topics.push_back(topic);
    }
    return topics;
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

    // 成对注销两侧订阅（先共享路由，防残留 this 桥接）
    std::unordered_map<uint64_t, uint64_t> subs;
    {
        std::lock_guard lock(sub_mtx_);
        subs.swap(sub_map_);
        sub_topics_.clear();
    }
    for (const auto& [bus_id, router_id] : subs) {
        (void)bus_id;
        intra_router::instance().unsubscribe(router_id);
    }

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
