#pragma once

/**
 * @file publisher.h
 * @brief 发布者 — 向 Topic 发送消息
 */

#include "message_base.h"
#include "transport.h"
#include <string>
#include <memory>

namespace message::node {

/**
 * @brief 发布者模板类
 * 
 * 向指定 Topic 发布类型化消息。消息经 JSON 序列化后通过传输层发送。
 * 
 * @tparam MsgT 消息类型，默认 nlohmann::json
 * 
 * @code
 * auto pub = node->advertise<nlohmann::json>("/camera/image", 10);
 * pub.publish({{"frame", 42}});
 * @endcode
 */
template<typename MsgT = nlohmann::json>
class publisher {
public:
    publisher() = default;

    publisher(std::string topic, std::shared_ptr<transport> transport, size_t queue_size = 10)
        : topic_(std::move(topic))
        , transport_(std::move(transport))
        , queue_size_(queue_size)
    {}

    /// 发布消息
    void publish(const MsgT& msg) {
        if (!transport_) return;

        message_base base;
        base.topic = topic_;
        base.type = type_name();
        base.payload = msg;

        transport_->publish(topic_, base.serialize());
    }

    /// 获取主题名
    std::string get_topic() const { return topic_; }

    /// 获取消息类型名
    static const char* type_name() { return "json"; }

    /// 获取队列大小
    size_t get_queue_size() const { return queue_size_; }

    /// 是否有效
    bool valid() const { return transport_ != nullptr && !topic_.empty(); }

    operator bool() const { return valid(); }

private:
    std::string topic_;
    std::shared_ptr<transport> transport_;
    size_t queue_size_ = 10;
};

} // namespace message::node
