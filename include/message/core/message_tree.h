#pragma once

/**
 * @file message_tree.h
 * @brief 层级路由 Trie 树 — 通配符 topic 匹配
 */

#include <string>
#include <functional>
#include <memory>
#include <vector>
#include <unordered_map>
#include <mutex>
#include <shared_mutex>
#include <cstdint>
#include "../../config.hpp"
#include "../message_compat.h"

namespace MES::core {

/**
 * @brief 层级 topic 路由树
 *
 * topic 格式：路径风格 /sensor/camera/image
 * 通配符：+ 匹配单级，* 匹配多级
 *
 * 线程安全：读多写少，使用 shared_mutex。
 */
class DSWY_API message_tree {
public:
    using callback_t = std::function<void(const std::string& topic,
                                          const std::string& data)>;

    message_tree() = default;

    /**
     * @brief 注册订阅
     * @param pattern 订阅模式（支持 + 和 * 通配符）
     * @param callback 消息回调
     * @return subscription_id（用于取消订阅）
     */
    uint64_t subscribe(const std::string& pattern, callback_t callback);

    /**
     * @brief 取消订阅
     * @param id subscribe 返回的 subscription_id
     */
    void unsubscribe(uint64_t id);

    /**
     * @brief 发布消息（路由到所有匹配的订阅者）
     * @param topic 完整 topic 路径
     * @param data 消息数据
     */
    void publish(const std::string& topic, const std::string& data);

    /**
     * @brief 查询匹配的订阅者数量
     */
    size_t match_count(const std::string& topic) const;

    /**
     * @brief 清空所有订阅
     */
    void clear();

    /**
     * @brief 获取订阅总数
     */
    size_t subscription_count() const;

private:
    /// Trie 节点
    struct trie_node {
        std::unordered_map<std::string, std::unique_ptr<trie_node>> children;
        std::vector<std::pair<uint64_t, callback_t>> callbacks;
    };

    mutable std::shared_mutex mtx_;
    std::unique_ptr<trie_node> root_{std::make_unique<trie_node>()};
    uint64_t next_id_ = 1;

    /// 按 '/' 分割路径
    static std::vector<std::string> split_path(const std::string& path);

    /// 递归插入模式到 Trie
    void insert_pattern(trie_node* node,
                        const std::vector<std::string>& parts,
                        size_t depth,
                        uint64_t id,
                        callback_t callback);

    /// 递归查找匹配的回调
    void find_matches(const trie_node* node,
                      const std::vector<std::string>& parts,
                      size_t depth,
                      std::vector<callback_t>& results) const;

    /// 递归统计匹配数
    size_t count_matches(const trie_node* node,
                         const std::vector<std::string>& parts,
                         size_t depth) const;

    /// 递归删除订阅
    bool remove_id(trie_node* node, uint64_t id);
};

} // namespace MES::core
