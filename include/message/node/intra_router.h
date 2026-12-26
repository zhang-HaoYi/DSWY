#pragma once

#include "../../config.hpp"

/**
 * @file intra_router.h
 * @brief 进程级共享路由 — 同进程节点间订阅式收发的唯一分发点
 *
 * 仿 ROS 同进程节点语义：所有 node_handle 创建的 sync/async 节点
 * 共享本单例，publish 按 topic 路由到所有匹配的订阅者（可跨节点）。
 *
 * 隔离（不串信息）保证：
 * - 按 topic 精确匹配分发，订阅串未写通配符时绝不越界
 * - `+`（单级）/ `*`（多级）仅当订阅 pattern 显式包含时生效（继承 message_tree 语义）
 * - 每个 transport 在 shutdown 时反注册自有订阅，生命周期干净
 */

#include "../core/message_tree.h"
#include <functional>
#include <string>
#include <cstdint>

namespace message::node {

/**
 * @brief 进程级共享路由（单例）
 *
 * 内部复用 message::core::message_tree（Trie 层级路由，线程安全）。
 * tree 回调签名为 (topic, data)，此处适配为订阅者侧的 (data)。
 */
class DSWY_API intra_router {
public:
    /// 获取进程级单例
    static intra_router& instance() {
        static intra_router router;
        return router;
    }

    intra_router(const intra_router&) = delete;
    intra_router& operator=(const intra_router&) = delete;

    /**
     * @brief 注册订阅（进程内全局可见）
     * @param pattern 订阅模式（支持 + / * 通配符，可含前导 '/'）
     * @param callback 消息回调（仅收到 data）
     * @return subscription_id（用于 unsubscribe）
     */
    uint64_t subscribe(const std::string& pattern,
                       std::function<void(const std::string& data)> callback) {
        return tree_.subscribe(pattern,
            [cb = std::move(callback)](const std::string&, const std::string& data) {
                if (cb) cb(data);
            });
    }

    /// 注销订阅
    void unsubscribe(uint64_t id) {
        tree_.unsubscribe(id);
    }

    /// 发布消息（路由到所有匹配订阅者，锁外执行回调）
    void publish(const std::string& topic, const std::string& data) {
        tree_.publish(topic, data);
    }

    /// 查询匹配某 topic 的订阅数
    size_t match_count(const std::string& topic) const {
        return tree_.match_count(topic);
    }

    /// 清空全部订阅（仅供测试/进程退出）
    void clear() {
        tree_.clear();
    }

private:
    intra_router() = default;
    message::core::message_tree tree_;
};

} // namespace message::node
