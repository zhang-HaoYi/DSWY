/**
 * client_pool.cpp — 多后端并发客户端池实现
 *
 * 线程安全: 后端注册/移除受 m_mutex 保护
 * 竞速: 使用 runtime::thread_pool + std::promise 实现先到先用
 * 全部查询: 使用 runtime::thread_pool 并行分派
 */

#include "AI/client/client_pool.h"
#include "AI/client/factory.h"
#include <algorithm>
#include <chrono>
#include <future>
#include <fstream>

namespace AI {
namespace llm {

// ========== 后端管理 ==========

void llm_client_pool::add_backend(std::string_view name, std::shared_ptr<llm_client> client)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_cache) {
        client->set_cache(m_cache);
    }
    m_clients[std::string(name)] = std::move(client);
}

void llm_client_pool::remove_backend(std::string_view name)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_clients.erase(std::string(name));
}

std::shared_ptr<llm_client> llm_client_pool::get_backend(std::string_view name)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_clients.find(std::string(name));
    if (it != m_clients.end()) return it->second;
    return nullptr;
}

std::vector<std::string> llm_client_pool::list_backends() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<std::string> result;
    for (const auto& [name, _] : m_clients) {
        result.push_back(name);
    }
    return result;
}

bool llm_client_pool::has_backend(std::string_view name) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_clients.find(std::string(name)) != m_clients.end();
}

// ========== 按名路由 ==========

llm_response llm_client_pool::chat(
    std::string_view backend_name,
    const std::vector<llm_message>& messages,
    const llm_options& options)
{
    auto client = get_backend(backend_name);
    if (!client) {
        throw std::runtime_error(
            std::string("llm_client_pool: backend '") +
            std::string(backend_name) + "' not found");
    }
    return client->chat(messages, options);
}

void llm_client_pool::chat_stream(
    std::string_view backend_name,
    const std::vector<llm_message>& messages,
    std::function<bool(const llm_stream_chunk&)> callback,
    const llm_options& options)
{
    auto client = get_backend(backend_name);
    if (!client) {
        throw std::runtime_error(
            std::string("llm_client_pool: backend '") +
            std::string(backend_name) + "' not found");
    }
    client->chat_stream(messages, std::move(callback), options);
}

// ========== 全部查询 ==========

std::vector<std::pair<std::string, llm_response>> llm_client_pool::chat_all(
    const std::vector<llm_message>& messages,
    const llm_options& options)
{
    // 获取所有后端的快照 (避免在并发时修改)
    std::unordered_map<std::string, std::shared_ptr<llm_client>> clients_snapshot;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        clients_snapshot = m_clients;
    }

    // 线程池未初始化时回退到串行执行
    if (!runtime::get_pool().is_initialized()) {
        std::vector<std::pair<std::string, llm_response>> results;
        for (auto& [name, client] : clients_snapshot) {
            try {
                auto resp = client->chat(messages, options);
                results.push_back({name, resp});
            } catch (const std::exception& e) {
                llm_response err_resp;
                err_resp.error = e.what();
                err_resp.done = true;
                results.push_back({name, err_resp});
            }
        }
        return results;
    }

    // 通过线程池并行分派
    std::vector<runtime::task_token<std::pair<std::string, llm_response>>> tokens;
    for (auto& [name, client] : clients_snapshot) {
        tokens.push_back(runtime::get_pool().submit(
            [name, client, &messages, &options]() -> std::pair<std::string, llm_response> {
                try {
                    auto resp = client->chat(messages, options);
                    return std::make_pair(name, resp);
                } catch (const std::exception& e) {
                    llm_response err_resp;
                    err_resp.error = e.what();
                    err_resp.done = true;
                    return std::make_pair(name, err_resp);
                }
            }));
    }

    // 收集结果
    std::vector<std::pair<std::string, llm_response>> results;
    for (auto& t : tokens) {
        try {
            results.push_back(t.get());
        } catch (const std::exception&) {
            results.push_back({"error", llm_response{}});
        }
    }

    return results;
}

// ========== 全部流式 ==========

void llm_client_pool::chat_all_stream(
    const std::vector<llm_message>& messages,
    stream_handler handler,
    const llm_options& options)
{
    // 获取快照
    std::unordered_map<std::string, std::shared_ptr<llm_client>> clients_snapshot;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        clients_snapshot = m_clients;
    }

    // 线程池未初始化时回退到串行执行
    if (!runtime::get_pool().is_initialized()) {
        for (auto& [name, client] : clients_snapshot) {
            try {
                client->chat_stream(messages,
                    [&name, &handler](const llm_stream_chunk& chunk) -> bool {
                        handler(name, chunk);
                        return true;
                    },
                    options);
            } catch (const std::exception& e) {
                llm_stream_chunk err_chunk;
                err_chunk.error = e.what();
                err_chunk.done = true;
                handler(name, err_chunk);
            }
        }
        return;
    }

    // 通过线程池并行分派 (fire-and-forget)
    for (auto& [name, client] : clients_snapshot) {
        runtime::get_pool().submit_lightweight(
            [name, client, &messages, &handler, &options]() {
                try {
                    client->chat_stream(messages,
                        [&name, &handler](const llm_stream_chunk& chunk) -> bool {
                            handler(name, chunk);
                            return true;
                        },
                        options);
                } catch (const std::exception& e) {
                    llm_stream_chunk err_chunk;
                    err_chunk.error = e.what();
                    err_chunk.done = true;
                    handler(name, err_chunk);
                }
            });
    }
}

// ========== 竞速模式 ==========

llm_response llm_client_pool::chat_race(
    const std::vector<llm_message>& messages,
    const llm_options& options,
    std::chrono::milliseconds timeout)
{
    // 获取快照
    std::unordered_map<std::string, std::shared_ptr<llm_client>> clients_snapshot;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        clients_snapshot = m_clients;
    }

    if (clients_snapshot.empty()) {
        throw std::runtime_error("llm_client_pool::chat_race: no backends registered");
    }

    // 线程池未初始化时回退到串行执行 (尝试第一个后端)
    if (!runtime::get_pool().is_initialized()) {
        llm_response result;
        result.error = "race timeout";
        for (auto& [name, client] : clients_snapshot) {
            try {
                auto resp = client->chat(messages, options);
                resp.id = "race_winner:" + name;
                return resp;
            } catch (const std::exception&) {
                continue;
            }
        }
        return result;
    }

    // 使用 promise + future 实现竞速, 任务通过线程池调度
    auto promise = std::make_shared<std::promise<std::pair<std::string, llm_response>>>();
    auto future = promise->get_future();
    std::atomic<bool> done{false};

    // 提交所有后端任务到线程池
    std::vector<runtime::task_token<void>> tokens;
    for (auto& [name, client] : clients_snapshot) {
        tokens.push_back(runtime::get_pool().submit(
            [name, client, &messages, &options, &promise, &done]() -> void {
                try {
                    auto resp = client->chat(messages, options);
                    // 第一个完成的后端 set_value
                    if (!done.exchange(true)) {
                        promise->set_value({name, resp});
                    }
                } catch (const std::exception&) {
                    // 跳过单个后端的错误, 等待其他后端
                }
            }));
    }

    // 等待第一个完成或超时
    llm_response result;
    result.error = "race timeout";
    if (future.wait_for(timeout) == std::future_status::ready) {
        auto [name, resp] = future.get();
        result = resp;
        result.id = "race_winner:" + name;
    }

    // 标记竞速结束, 等待所有任务完成 (防止引用悬垂)
    done = true;
    for (auto& t : tokens) {
        t.wait();
    }

    return result;
}

// ========== 缓存 ==========

void llm_client_pool::set_cache(std::shared_ptr<llm_cache> cache)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_cache = cache;
    for (auto& [name, client] : m_clients) {
        client->set_cache(cache);
    }
}

std::shared_ptr<llm_cache> llm_client_pool::get_cache() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_cache;
}

// ========== 批量创建 ==========

std::unique_ptr<llm_client_pool> llm_client_pool::create_from_configs(
    const std::vector<llm_config>& configs)
{
    auto pool = std::make_unique<llm_client_pool>();
    for (const auto& config : configs) {
        auto client = create_llm_client(config);
        if (client) {
            pool->add_backend(config.backend_type, client);
        }
    }
    return pool;
}

std::unique_ptr<llm_client_pool> llm_client_pool::create_from_json(const std::string& json_path)
{
    auto pool = std::make_unique<llm_client_pool>();

    try {
        std::ifstream file(json_path);
        if (!file.is_open()) return pool;

        auto root = nlohmann::json::parse(file);

        // 支持 "backends" 数组
        if (root.contains("backends") && root["backends"].is_array()) {
            for (const auto& item : root["backends"]) {
                auto config = llm_config::from_json(item);
                auto client = create_llm_client(config);
                if (client) {
                    pool->add_backend(config.backend_type, client);
                }
            }
        }
        // 支持 "backends" 对象 (按名称索引)
        else if (root.contains("backends") && root["backends"].is_object()) {
            for (auto& [name, item] : root["backends"].items()) {
                auto config = llm_config::from_json(item, name);
                auto client = create_llm_client(config);
                if (client) {
                    pool->add_backend(name, client);
                }
            }
        }
    } catch (const std::exception&) {
        // 静默处理 JSON 解析错误
    }

    return pool;
}

// ========== 统计 ==========

size_t llm_client_pool::backend_count() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_clients.size();
}

llm_cache::stats llm_client_pool::cache_stats() const
{
    if (m_cache) return m_cache->get_stats();
    return {};
}

} // namespace llm
} // namespace AI
