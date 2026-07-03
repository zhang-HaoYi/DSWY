#pragma once

/**
 * @file http_transport.h
 * @brief 跨进程传输层 — 基于自实现网络库的 HTTP 传输
 */

#ifdef MYLIB_NODE_ENABLED

// 网络模块必须在 windows.h 之前引入（winsock2.h 要求）
#include "network/api/http_server.hpp"
#include "network/api/http_client.hpp"

#include "transport.h"

#include <string>
#include <functional>
#include <unordered_map>
#include <vector>
#include <mutex>
#include <thread>
#include <atomic>
#include <memory>

namespace message::node {

#pragma warning(push)
#pragma warning(disable: 4251)

/**
 * @brief HTTP 传输层实现
 *
 * 每个节点启动一个 network::api::http_server 监听端口，
 * 通过 network::api::http_client 向其他节点发送请求。
 *
 * HTTP 路由：
 * - POST /msg/{topic}        — 发布消息
 * - POST /svc/{name}         — 调用服务
 * - POST /svc/{name}/register — 注册服务
 * - GET  /health              — 健康检查
 */
class MYLIB_API http_transport : public transport {
public:
    /**
     * @brief 构造 HTTP 传输层
     * @param host 监听地址（如 "0.0.0.0" 或 "127.0.0.1"）
     * @param port 监听端口（0 = 自动分配）
     */
    http_transport(const std::string& host, int port);
    ~http_transport() override;

    // ======================== transport 接口 ========================

    void publish(const std::string& topic, const std::string& data) override;

    void subscribe(const std::string& host, int port,
                   const std::string& topic,
                   std::function<void(const std::string&)> callback);

    /// transport 接口重载（同进程内使用，查找本节点订阅）
    void subscribe(const std::string& topic,
                   std::function<void(const std::string&)> callback) override;

    void advertise_service(const std::string& name,
                           std::function<std::string(const std::string&)> handler) override;

    std::string call_service(const std::string& host, int port,
                             const std::string& service_name,
                             const std::string& request,
                             int timeout_ms = 5000) override;

    void start() override;
    void shutdown() override;
    bool is_running() const override;
    const char* get_type() const override;

    // ======================== HTTP 传输层专有 ========================

    /// 向指定远程节点发布消息
    bool publish_remote(const std::string& host, int port,
                        const std::string& topic, const std::string& data,
                        int timeout_ms = 5000);

    /// 向指定远程节点调用服务
    std::string call_service_remote(const std::string& host, int port,
                                    const std::string& service_name,
                                    const std::string& request,
                                    int timeout_ms = 5000);

    /// 在远程节点上注册服务
    bool register_service_remote(const std::string& host, int port,
                                 const std::string& service_name,
                                 int timeout_ms = 5000);

    std::string get_host() const;
    int get_port() const;

    /**
     * @brief 获取实际监听端口（port=0 时返回自动分配的端口）
     */
    int get_actual_port() const;

    /// 发送 HTTP POST 请求（带重试）
    std::string http_post(const std::string& host, int port,
                          const std::string& path, const std::string& body,
                          int timeout_ms = 5000, int max_retries = 2);

private:
    std::string host_;
    int port_;
    std::unique_ptr<network::api::http_server> server_;
    std::thread server_thread_;
    std::atomic<bool> running_{false};

    mutable std::mutex mtx_;

    // 本节点的本地订阅（同进程内直调）
    std::unordered_map<std::string, std::vector<std::function<void(const std::string&)>>> local_subscribers_;

    // 本节点注册的服务 handler
    std::unordered_map<std::string, std::function<std::string(const std::string&)>> services_;

    /// 启动 HTTP 服务器，注册路由
    void setup_routes();
};

#pragma warning(pop)

} // namespace message::node

#endif // MYLIB_NODE_ENABLED
