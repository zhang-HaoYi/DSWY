#pragma once

/**
 * client_pool.h — 多后端并发客户端池
 *
 * 支持同时管理多个 LLM 后端实例, 提供:
 *  - 按名路由: 精确指定后端
 *  - 全部查询: 同时发给所有后端, 收集全部响应
 *  - 竞速: 同时发给所有后端, 取最先完成的响应
 *  - 共享缓存: 所有后端使用同一缓存实例, 跨后端去重
 */

#include <string>
#include <vector>
#include <memory>
#include <unordered_map>
#include <mutex>
#include <future>
#include <functional>
#include <nlohmann/json.hpp>
#include "client_base.h"
#include "llm_cache.h"
#include "factory.h"
#include "runtime/thread_pool.hpp"

namespace AI {
namespace llm {

class llm_client_pool {
public:
    llm_client_pool() = default;
    ~llm_client_pool() = default;

    // 禁止拷贝
    llm_client_pool(const llm_client_pool&) = delete;
    llm_client_pool& operator=(const llm_client_pool&) = delete;

    // —— 后端管理 ——

    // 注册一个命名后端实例
    void add_backend(std::string_view name, std::shared_ptr<llm_client> client);

    // 移除一个后端
    void remove_backend(std::string_view name);

    // 获取后端实例
    std::shared_ptr<llm_client> get_backend(std::string_view name);

    // 列出所有已注册后端名称
    std::vector<std::string> list_backends() const;

    // 检查后端是否存在
    bool has_backend(std::string_view name) const;

    // —— 按名路由 ——

    // 指定后端聊天
    llm_response chat(std::string_view backend_name,
                      const std::vector<llm_message>& messages,
                      const llm_options& options = {});

    // 指定后端流式聊天
    void chat_stream(std::string_view backend_name,
                     const std::vector<llm_message>& messages,
                     std::function<bool(const llm_stream_chunk&)> callback,
                     const llm_options& options = {});

    // —— 全部查询 ——

    // 广播给所有后端, 收集所有响应
    std::vector<std::pair<std::string, llm_response>> chat_all(
        const std::vector<llm_message>& messages,
        const llm_options& options = {});

    // 广播给所有后端, 收集所有流式响应
    // 每个后端的流通过独立的 callback 传递
    using stream_handler = std::function<void(std::string_view backend_name,
                                               const llm_stream_chunk&)>;

    void chat_all_stream(const std::vector<llm_message>& messages,
                         stream_handler handler,
                         const llm_options& options = {});

    // —— 竞速模式 ——

    // 同时发给所有后端, 返回最先完成的响应
    llm_response chat_race(const std::vector<llm_message>& messages,
                           const llm_options& options = {},
                           std::chrono::milliseconds timeout = std::chrono::seconds(30));

    // —— 缓存 ——

    // 所有后端共享同一缓存实例
    void set_cache(std::shared_ptr<llm_cache> cache);
    std::shared_ptr<llm_cache> get_cache() const;

    // —— 批量创建 ——

    // 从配置列表创建池
    static std::unique_ptr<llm_client_pool> create_from_configs(
        const std::vector<llm_config>& configs);

    // 从配置文件创建池 (读取 backend 数组)
    static std::unique_ptr<llm_client_pool> create_from_json(const std::string& json_path);

    // —— 统计 ——

    size_t backend_count() const;
    llm_cache::stats cache_stats() const;

private:
    std::unordered_map<std::string, std::shared_ptr<llm_client>> m_clients;
    mutable std::mutex m_mutex;
    std::shared_ptr<llm_cache> m_cache;
};

} // namespace llm
} // namespace AI
