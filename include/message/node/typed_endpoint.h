#pragma once

/**
 * @file typed_endpoint.h
 * @brief 模板类型化发布者/订阅者 — C4 双轨载荷的收发端（§4.4）
 *
 * 定位：把 `typed_payload.h` 的 traits 与 `transport` 的两条通道接起来。
 *
 * 选路规则（编译期定死，同一 topic 只绑定一种载荷类型）：
 *   · `payload_traits<T>::is_json == true`（json / string）
 *       → publish 走 `transport::publish`（既有 message_base JSON 路径，零回归）
 *   · `is_json == false`（POD / 自定义特化）
 *       → publish 走 `transport::publish_binary`（超 MTU 由 transport 分片）
 *
 * 前置校验：二进制轨要求 `transport::supports_binary()`，否则 `valid()` 为 false
 * 且不会静默丢数据 —— 调用方可通过 `typed_publisher::error()` 取原因。
 *
 * 与既有 `publisher<T>` / `subscriber<T>` 的关系：**完全并存**。
 * 后者的 JSON 语义与行为一个字节都不改（既有 13 个头/5 个 cpp 的回归基线）。
 */

#include "transport.h"
#include "typed_payload.h"

#include <atomic>
#include <string>
#include <utility>
#include <vector>

namespace message::node {

/**
 * @brief 类型化发布者（JSON / 二进制双轨自动选路）
 *
 * @code
 * auto pub = node->advertise_typed<odom_msg>("/robot_control/odom");
 * pub.publish(msg);   // odom_msg 是 POD → 自动走二进制轨
 *
 * auto jpub = node->advertise_typed<nlohmann::json>("/robot_control/battery");
 * jpub.publish({{"percent", 86}});   // JSON 轨，与 advertise<json> 完全一致
 * @endcode
 */
template<typename MsgT>
class typed_publisher {
public:
    typed_publisher() = default;

    typed_publisher(std::string topic, std::shared_ptr<transport> transport)
        : topic_(std::move(topic))
        , transport_(std::move(transport))
    {
        // 二进制轨要求 transport 支持（JSON 轨无此要求）
        if constexpr (is_binary_payload_v<MsgT>) {
            if (transport_ && !transport_->supports_binary()) {
                error_ = "transport 不支持二进制载荷通道（§4.4 二进制轨不可用）";
            }
        }
    }

    /// 发布一条消息
    void publish(const MsgT& msg) {
        if (!valid()) return;
        if constexpr (payload_traits<MsgT>::is_json) {
            // JSON 轨：与原 publisher<T> 完全同路径（message_base 序列化）
            transport_->publish(topic_, make_json_text(msg));
        } else {
            std::vector<std::uint8_t> blob = payload_traits<MsgT>::to_bytes(msg);
            transport_->publish_binary(topic_, blob);
        }
    }

    std::string get_topic() const { return topic_; }
    bool valid() const { return transport_ != nullptr && !topic_.empty() && error_.empty(); }
    operator bool() const { return valid(); }
    const std::string& error() const { return error_; }

    /// 轨道（便于示例侧打日志取证：json / binary）
    static constexpr const char* track_name() {
        return payload_traits<MsgT>::is_json ? "json" : "binary";
    }

private:
    /// JSON 轨的载荷文本：与 message_base::serialize 的文档结构一致
    std::string make_json_text(const MsgT& msg) const {
        nlohmann::json payload;
        if constexpr (std::is_same_v<MsgT, nlohmann::json>) {
            payload = msg;
        } else if constexpr (std::is_same_v<MsgT, std::string>) {
            payload = std::string(msg);
        }
        nlohmann::json doc;
        doc["topic"] = topic_;
        doc["type"] = "json";
        doc["payload"] = payload;
        return doc.dump();
    }

    std::string topic_;
    std::shared_ptr<transport> transport_;
    std::string error_;
};

/**
 * @brief 类型化订阅者
 *
 * @code
 * auto sub = node->subscribe_typed<odom_msg>("/robot_control/odom",
 *     [](const odom_msg& m) { ... });
 * @endcode
 */
template<typename MsgT>
class typed_subscriber {
public:
    using callback_type = std::function<void(const MsgT&)>;

    typed_subscriber() = default;

    typed_subscriber(std::string topic, std::shared_ptr<transport> transport)
        : topic_(std::move(topic))
        , transport_(std::move(transport))
        , state_(std::make_shared<shared_state>())
    {}

    ~typed_subscriber() { unsubscribe(); }

    typed_subscriber(const typed_subscriber&) = delete;
    typed_subscriber& operator=(const typed_subscriber&) = delete;

    typed_subscriber(typed_subscriber&& other) noexcept
        : topic_(std::move(other.topic_))
        , transport_(std::move(other.transport_))
        , state_(std::move(other.state_))
        , subscribed_(other.subscribed_.load())
        , sub_id_(other.sub_id_)
        , error_(std::move(other.error_))
    {
        other.subscribed_ = false;
        other.sub_id_ = 0;
    }

    typed_subscriber& operator=(typed_subscriber&& other) noexcept {
        if (this != &other) {
            unsubscribe();
            topic_ = std::move(other.topic_);
            transport_ = std::move(other.transport_);
            state_ = std::move(other.state_);
            subscribed_ = other.subscribed_.load();
            sub_id_ = other.sub_id_;
            error_ = std::move(other.error_);
            other.subscribed_ = false;
            other.sub_id_ = 0;
        }
        return *this;
    }

    void set_callback(callback_type cb) {
        if (!state_) state_ = std::make_shared<shared_state>();
        state_->cb = std::move(cb);
        if (subscribed_) {
            unsubscribe();
            subscribe();
        }
    }

    void subscribe() {
        if (subscribed_ || !transport_ || !state_ || !state_->cb) return;
        if (!state_->alive.load()) state_->alive.store(true);

        if constexpr (payload_traits<MsgT>::is_json) {
            // JSON 轨：走既有文本通道，按 message_base 反序列化（零回归）
            // 注意：lambda 捕获 shared_ptr 而非 this —— 订阅者对象可能在返回时
            // 被移动/析构，捕获 this 会立刻变成悬垂指针（实测会崩）。
            auto st = state_;
            sub_id_ = transport_->subscribe(topic_, [st](const std::string& data) {
                if (!st->alive.load() || !st->cb) return;
                try {
                    nlohmann::json payload = message_base_doc::payload_of(data);
                    MsgT msg = payload.get<MsgT>();
                    if (st->cb) st->cb(msg);
                } catch (...) {
                    // 反序列化失败静默忽略（与既有 subscriber<T> 同口径）
                }
            });
            if (sub_id_ == 0) error_ = "transport::subscribe 返回 0（未注册）";
        } else {
            if (!transport_->supports_binary()) {
                error_ = "transport 不支持二进制载荷通道（§4.4 二进制轨不可用）";
                return;
            }
            auto st = state_;
            sub_id_ = transport_->subscribe_binary(
                topic_, [st](std::vector<std::uint8_t> blob) {
                    if (!st->alive.load() || !st->cb) return;
                    MsgT msg{};
                    if (payload_traits<MsgT>::from_bytes(blob, msg)) {
                        if (st->cb) st->cb(msg);
                    }
                });
            if (sub_id_ == 0) error_ = "transport::subscribe_binary 返回 0（未注册）";
        }
        subscribed_ = (sub_id_ != 0);
    }

    void unsubscribe() {
        // 先置 alive=false：即便反注册后仍有迟到的回调，也不会踩已失效的回调体
        if (state_) state_->alive.store(false);
        if (sub_id_ != 0 && transport_) {
            transport_->unsubscribe(sub_id_);
            sub_id_ = 0;
        }
        subscribed_ = false;
    }

    std::string get_topic() const { return topic_; }
    bool is_subscribed() const { return subscribed_; }
    bool valid() const { return transport_ != nullptr && !topic_.empty(); }
    operator bool() const { return valid(); }
    const std::string& error() const { return error_; }
    uint64_t subscription_id() const { return sub_id_; }

    static constexpr const char* track_name() {
        return payload_traits<MsgT>::is_json ? "json" : "binary";
    }

private:
    /// 与移动语义解耦的共享状态（回调体 + 存活标志）
    struct shared_state {
        std::atomic<bool> alive{true};
        callback_type cb;
    };

    /// 只取 message_base JSON 文档的 payload 字段（不改 message_base 的接口）
    struct message_base_doc {
        static nlohmann::json payload_of(const std::string& raw) {
            auto doc = nlohmann::json::parse(raw);
            return doc.value("payload", nlohmann::json{});
        }
    };

    std::string topic_;
    std::shared_ptr<transport> transport_;
    std::shared_ptr<shared_state> state_;
    std::atomic<bool> subscribed_{false};
    uint64_t sub_id_ = 0;
    std::string error_;
};

} // namespace message::node
