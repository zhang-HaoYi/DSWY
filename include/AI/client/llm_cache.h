#pragma once

/**
 * llm_cache.h — 线程安全的 LLM 响应缓存
 *
 * 设计:
 *  - LRU 淘汰: std::list + std::unordered_map
 *  - TTL 过期: 每 item 独立 TTL, 惰性清理
 *  - 磁盘持久化: JSON 序列化, 自动定时保存
 *  - 统计: 命中/未命中/淘汰数
 *
 * 缓存键: SHA256(model + messages_json + options_json)
 * TTL 默认: chat → 30 分钟, embedding → 24 小时
 */

#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <mutex>
#include <list>
#include <unordered_map>
#include <chrono>
#include <optional>
#include <nlohmann/json.hpp>
#include "types.h"
#include "client_error.h"

namespace AI {
namespace llm {

class llm_cache : public std::enable_shared_from_this<llm_cache> {
public:
    explicit llm_cache(size_t max_entries = 1024,
                       std::chrono::seconds default_ttl = std::chrono::minutes(30));
    ~llm_cache();

    llm_cache(const llm_cache&) = delete;
    llm_cache& operator=(const llm_cache&) = delete;

    // —— 缓存键 ——

    // 从请求参数生成唯一键: hash(model + serialized_messages + serialized_options)
    static std::string make_key(const std::string& model,
                                const std::vector<llm_message>& messages,
                                const llm_options& options);

    // 从纯字符串输入生成键 (embedding 使用)
    static std::string make_key(const std::string& model,
                                const std::vector<std::string>& input);

    // —— CRUD ——

    // 查找缓存项, 返回 true 表示命中
    bool get(const std::string& key, llm_response& out);

    // 存入缓存
    void put(const std::string& key, const llm_response& response,
             std::optional<std::chrono::seconds> ttl = std::nullopt);

    // 移除指定键
    void remove(const std::string& key);

    // 清空全部缓存
    void clear();

    // 按模型名失效 (模型更新后调用)
    void invalidate(std::string_view model);

    // —— 磁盘持久化 ——

    // 从磁盘文件加载缓存，返回 client_result<void>
    client_result<void> load_from_disk(const std::string& path);

    // 保存缓存到磁盘文件，返回 client_result<void>
    client_result<void> save_to_disk(const std::string& path);

    // 设置自动保存 (启动后台线程定时保存)
    // interval: 保存间隔, path: 保存路径
    void set_auto_persist(const std::string& path,
                          std::chrono::minutes interval = std::chrono::minutes(5));

    // —— 统计 ——

    struct stats {
        size_t hits = 0;          // 命中次数
        size_t misses = 0;        // 未命中次数
        size_t evictions = 0;     // 淘汰条目数
        size_t entries = 0;       // 当前条目数
        size_t expired = 0;       // 过期条目数
    };

    stats get_stats() const;

    // 重置统计
    void reset_stats();

private:
    // 缓存条目
    struct entry {
        llm_response response;
        std::chrono::steady_clock::time_point created;
        std::chrono::seconds ttl;
        size_t access_count = 0;
        std::string model_name;   // 用于按模型失效
    };

    mutable std::mutex m_mutex;

    // LRU + map
    std::unordered_map<std::string, entry> m_map;
    std::list<std::string> m_lru_list;       // front = 最近使用

    size_t m_max_entries;
    std::chrono::seconds m_default_ttl;

    // 统计
    stats m_stats;

    // 持久化
    std::string m_persist_path;
    bool m_auto_persist_running = false;
    std::unique_ptr<std::jthread> m_persist_thread;

    // —— 内部方法 ——

    // 淘汰最久未使用的项
    void evict_one();

    // 检查并移除过期项
    void clean_expired();

    // 更新 LRU 顺序 (将 key 移到 front)
    void touch_lru(const std::string& key);
};

} // namespace llm
} // namespace AI
