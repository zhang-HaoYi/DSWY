// http_connection_pool.h - HTTP 连接池
// 管理 HTTP 连接池，复用连接以减少握手开销
//
// 设计理念：
// - 线程安全，支持多线程并发获取/归还连接
// - 连接健康检查（自动重连失效连接）
// - 超时机制（防止连接泄漏）
// - 配合 AI::llm::llm_client 使用

#pragma once

// Windows 平台：必须先定义 WIN32_LEAN_AND_MEAN 避免 winsock 冲突
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif

#include <string>
#include <vector>
#include <memory>
#include <mutex>
#include <condition_variable>
#include <chrono>
#include <atomic>
#include <algorithm>
#include <stdexcept>
#include <unordered_map>
#include <httplib.h>

namespace AI {
namespace network {
namespace client {

// 连接池配置
struct connection_pool_config {
    std::string host = "localhost";
    int port = 11434;
    int max_connections = 4;
    int timeout = 30;           // 请求超时（秒）
    int connection_timeout = 5; // 连接超时（秒）
    bool enable_ssl = false;
    bool health_check = true;   // 启用健康检查
    int health_check_interval = 300; // 健康检查间隔（秒）
};

// HTTP 连接池
class http_connection_pool {
public:
    explicit http_connection_pool(const connection_pool_config& config = {})
        : config_(config)
        , total_created_(0)
        , total_destroyed_(0)
        , is_shutdown_(false) {}

    ~http_connection_pool() {
        shutdown();
    }

    // 禁用拷贝
    http_connection_pool(const http_connection_pool&) = delete;
    http_connection_pool& operator=(const http_connection_pool&) = delete;

    // 允许移动
    http_connection_pool(http_connection_pool&& other) noexcept
        : config_(other.config_)
        , pool_(std::move(other.pool_))
        , mutex_()
        , cv_()
        , total_created_(other.total_created_.load())
        , total_destroyed_(other.total_destroyed_.load())
        , is_shutdown_(other.is_shutdown_.load()) {}

    // 从池中获取一个连接（阻塞等待可用连接）
    std::shared_ptr<httplib::Client> acquire() {
        std::unique_lock<std::mutex> lock(mutex_);

        if (is_shutdown_) {
            throw std::runtime_error("连接池已关闭");
        }

        // 如果有空闲连接，直接返回
        if (!pool_.empty()) {
            auto client = pool_.back();
            pool_.pop_back();
            lock.unlock();

            // 健康检查：验证连接是否仍然有效
            if (config_.health_check && !is_valid(client)) {
                destroy_client(client);
                return create_client();
            }

            return client;
        }

        // 没有空闲连接，等待直到有连接可用
        while (pool_.empty() && !is_shutdown_) {
            cv_.wait_for(lock, std::chrono::seconds(config_.timeout));
            if (is_shutdown_) {
                throw std::runtime_error("连接池已关闭");
            }
        }

        if (pool_.empty()) {
            throw std::runtime_error("获取连接超时");
        }

        auto client = pool_.back();
        pool_.pop_back();
        return client;
    }

    // 归还连接到池中
    void release(std::shared_ptr<httplib::Client> client) {
        if (!client || is_shutdown_) return;

        // 检查连接是否有效
        if (config_.health_check && !is_valid(client)) {
            destroy_client(client);
            notify_available();
            return;
        }

        std::lock_guard<std::mutex> lock(mutex_);
        pool_.push_back(std::move(client));
        cv_.notify_one();
    }

    // 尝试获取连接（非阻塞）
    std::shared_ptr<httplib::Client> try_acquire() {
        std::lock_guard<std::mutex> lock(mutex_);

        if (is_shutdown_ || pool_.empty()) {
            return nullptr;
        }

        auto client = pool_.back();
        pool_.pop_back();

        // 健康检查
        if (config_.health_check && !is_valid(client)) {
            destroy_client(client);
            return nullptr;
        }

        return client;
    }

    // 获取池状态
    struct pool_status {
        int available;      // 可用连接数
        int max_size;       // 最大连接数
        uint64_t created;   // 总创建数
        uint64_t destroyed; // 总销毁数
        bool is_shutdown;   // 是否已关闭
    };

    pool_status get_status() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return {
            static_cast<int>(pool_.size()),
            config_.max_connections,
            total_created_.load(),
            total_destroyed_.load(),
            is_shutdown_.load()
        };
    }

    // 预热连接池（预先创建所有连接）
    void warm_up() {
        for (int i = 0; i < config_.max_connections; ++i) {
            auto client = create_client();
            if (client) {
                std::lock_guard<std::mutex> lock(mutex_);
                pool_.push_back(std::move(client));
            }
        }
    }

    // 清空连接池
    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& client : pool_) {
            destroy_client(client);
        }
        pool_.clear();
    }

    // 关闭连接池
    void shutdown() {
        is_shutdown_ = true;
        clear();
        cv_.notify_all();
    }

    // 获取配置
    const connection_pool_config& get_config() const { return config_; }

    // 设置配置（仅在池为空时生效）
    void set_config(const connection_pool_config& config) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (pool_.empty()) {
            config_ = config;
        }
    }

private:
    // 创建新连接
    std::shared_ptr<httplib::Client> create_client() {
        auto client = std::make_shared<httplib::Client>(config_.host, config_.port);

        // 配置客户端
        client->set_connection_timeout(config_.connection_timeout, 0);
        client->set_read_timeout(config_.timeout, 0);
        client->set_write_timeout(config_.timeout, 0);

        // SSL配置
        if (config_.enable_ssl) {
            client->enable_server_certificate_verification(false);
        }

        total_created_++;
        return client;
    }

    // 销毁连接
    void destroy_client(std::shared_ptr<httplib::Client>& client) {
        if (client) {
            client->stop();
            client.reset();
            total_destroyed_++;
        }
    }

    // 验证连接是否有效（发送轻量级请求测试）
    bool is_valid(std::shared_ptr<httplib::Client>& client) {
        if (!client) return false;

        try {
            // 发送 HEAD 请求测试连接
            auto res = client->Head("/");
            return res != nullptr;
        } catch (...) {
            return false;
        }
    }

    // 通知有可用连接
    void notify_available() {
        std::lock_guard<std::mutex> lock(mutex_);
        cv_.notify_one();
    }

    connection_pool_config config_;
    std::vector<std::shared_ptr<httplib::Client>> pool_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::atomic<uint64_t> total_created_;
    std::atomic<uint64_t> total_destroyed_;
    std::atomic<bool> is_shutdown_;
};

// ========== 连接池管理器（单例） ==========

class connection_pool_manager {
public:
    static connection_pool_manager& instance() {
        static connection_pool_manager manager;
        return manager;
    }

    // 获取或创建指定后端的连接池
    std::shared_ptr<http_connection_pool> get_pool(const std::string& backend,
                                                    const std::string& host,
                                                    int port) {
        std::string key = backend + "@" + host + ":" + std::to_string(port);

        std::lock_guard<std::mutex> lock(mutex_);

        auto it = pools_.find(key);
        if (it != pools_.end()) {
            return it->second;
        }

        // 创建新的连接池
        connection_pool_config config;
        config.host = host;
        config.port = port;
        config.max_connections = 4;

        auto pool = std::make_shared<http_connection_pool>(config);
        pools_[key] = pool;
        return pool;
    }

    // 移除连接池
    void remove_pool(const std::string& backend, const std::string& host, int port) {
        std::string key = backend + "@" + host + ":" + std::to_string(port);

        std::lock_guard<std::mutex> lock(mutex_);

        auto it = pools_.find(key);
        if (it != pools_.end()) {
            it->second->shutdown();
            pools_.erase(it);
        }
    }

    // 关闭所有连接池
    void shutdown_all() {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& [key, pool] : pools_) {
            pool->shutdown();
        }
        pools_.clear();
    }

    // 获取所有池的状态
    std::vector<std::pair<std::string, http_connection_pool::pool_status>> get_all_status() {
        std::lock_guard<std::mutex> lock(mutex_);

        std::vector<std::pair<std::string, http_connection_pool::pool_status>> result;
        for (auto& [key, pool] : pools_) {
            result.push_back({key, pool->get_status()});
        }
        return result;
    }

private:
    connection_pool_manager() = default;
    ~connection_pool_manager() { shutdown_all(); }

    connection_pool_manager(const connection_pool_manager&) = delete;
    connection_pool_manager& operator=(const connection_pool_manager&) = delete;

    std::unordered_map<std::string, std::shared_ptr<http_connection_pool>> pools_;
    std::mutex mutex_;
};

// ========== 便捷函数 ==========

// 创建连接池
inline std::shared_ptr<http_connection_pool> create_connection_pool(
    const std::string& host,
    int port,
    int max_connections = 4) {

    connection_pool_config config;
    config.host = host;
    config.port = port;
    config.max_connections = max_connections;

    return std::make_shared<http_connection_pool>(config);
}

// 使用连接池执行HTTP请求的RAII包装器
class pooled_connection {
public:
    pooled_connection(std::shared_ptr<http_connection_pool> pool)
        : pool_(std::move(pool))
        , client_(pool_ ? pool_->acquire() : nullptr) {}

    ~pooled_connection() {
        if (pool_ && client_) {
            pool_->release(client_);
        }
    }

    httplib::Client* operator->() const { return client_.get(); }
    httplib::Client* get() const { return client_.get(); }
    bool valid() const { return client_ != nullptr; }

    // 禁止拷贝
    pooled_connection(const pooled_connection&) = delete;
    pooled_connection& operator=(const pooled_connection&) = delete;

    // 允许移动
    pooled_connection(pooled_connection&& other) noexcept
        : pool_(std::move(other.pool_))
        , client_(std::move(other.client_)) {}

private:
    std::shared_ptr<http_connection_pool> pool_;
    std::shared_ptr<httplib::Client> client_;
};

} // namespace client
} // namespace network
} // namespace AI