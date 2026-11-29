#pragma once

/**
 * @file subscriber.h
 * @brief 订阅者 — 从 Topic 接收消息
 */

#include "message_base.h"
#include "transport.h"
#include <string>
#include <functional>
#include <memory>
#include <atomic>

namespace message::node {

/**
 * @brief 订阅者模板类
 * 
 * 订阅指定 Topic，当有消息到达时触发回调。
 * 消息经 JSON 反序列化后传递给用户回调。
 * 
 * @tparam MsgT 消息类型，默认 nlohmann::json
 * 
 * @code
 * auto sub = node->subscribe<nlohmann::json>("/camera/image",
 *     [](const nlohmann::json& msg) {
 *         // 处理消息
 *     });
 * @endcode
 */
template<typename MsgT = nlohmann::json>
class subscriber {
public:
    using Callback = std::function<void(const MsgT&)>;

    subscriber() = default;

    subscriber(std::string topic, std::shared_ptr<transport> transport)
        : topic_(std::move(topic))
        , transport_(std::move(transport))
        , subscribed_(false)
    {}

    ~subscriber() {
        unsubscribe();
    }

    // 禁止拷贝，允许移动
    subscriber(const subscriber&) = delete;
    subscriber& operator=(const subscriber&) = delete;

    subscriber(subscriber&& other) noexcept
        : topic_(std::move(other.topic_))
        , transport_(std::move(other.transport_))
        , callback_(std::move(other.callback_))
        , subscribed_(other.subscribed_.load())
        , sub_id_(other.sub_id_)
    {
        other.subscribed_ = false;
        other.sub_id_ = 0;  // 所有权转移，防止双重注销
    }

    subscriber& operator=(subscriber&& other) noexcept {
        if (this != &other) {
            unsubscribe();
            topic_ = std::move(other.topic_);
            transport_ = std::move(other.transport_);
            callback_ = std::move(other.callback_);
            subscribed_ = other.subscribed_.load();
            sub_id_ = other.sub_id_;
            other.subscribed_ = false;
            other.sub_id_ = 0;
        }
        return *this;
    }

    /**
     * @brief 设置消息回调
     *
     * 替换语义：若已订阅，先反注册旧回调再用新回调重新订阅，
     * 避免同一消息被旧/新两个回调重复投递。
     */
    void set_callback(Callback cb) {
        callback_ = std::move(cb);
        if (subscribed_ && callback_) {
            unsubscribe();
            do_subscribe();
        }
    }

    /// 开始订阅
    void subscribe() {
        if (subscribed_) return;
        do_subscribe();
    }

    /// 取消订阅（真正从 transport 反注册，杜绝残留捕获 this 的回调）
    void unsubscribe() {
        if (sub_id_ != 0 && transport_) {
            transport_->unsubscribe(sub_id_);
            sub_id_ = 0;
        }
        subscribed_ = false;
    }

    /// 获取主题名
    std::string get_topic() const { return topic_; }

    /// 是否已订阅
    bool is_subscribed() const { return subscribed_; }

    /// 是否有效
    bool valid() const { return transport_ != nullptr && !topic_.empty(); }

    operator bool() const { return valid(); }

private:
    std::string topic_;
    std::shared_ptr<transport> transport_;
    Callback callback_;
    std::atomic<bool> subscribed_{false};
    uint64_t sub_id_{0};  ///< transport 层订阅句柄

    void do_subscribe() {
        if (!transport_ || !callback_) return;

        sub_id_ = transport_->subscribe(topic_,
            [this](const std::string& data) {
                if (!subscribed_) return;
                try {
                    auto base = message_base::deserialize(data);
                    MsgT msg = base.payload.get<MsgT>();
                    if (callback_) {
                        callback_(msg);
                    }
                } catch (...) {
                    // 反序列化失败或类型不匹配，静默忽略
                }
            });

        subscribed_ = true;
    }
};

} // namespace message::node
