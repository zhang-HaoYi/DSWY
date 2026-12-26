#pragma once

/**
 * @file http_transport.h
 * @brief 跨进程传输层 — 基于自实现网络库的 HTTP 传输
 */

#include <debug/debug_config.hpp>

#ifdef DSWY_NODE_ENABLED

// 网络模块必须在 windows.h 之前引入（winsock2.h 要求）
#include "network/api/http_server.hpp"
#include "network/api/http_client.hpp"

#include "transport.h"

#include <string>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <deque>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <atomic>
#include <memory>
#include <cstdint>

namespace message::node {

#pragma warning(push)
#pragma warning(disable: 4251)

/**
 * @brief HTTP 传输层实现
 *
 * 每个节点启动一个 network::api::http_server 监听端口，
 * 通过 network::api::http_client 向其他节点发送请求。
 *
 * 订阅式收发（仿 ROS）：
 * - 本地订阅注册进 local_subscribers_（带 subscription_id）
 * - connect_master 后：订阅向 Master `POST /sub/register` 心跳注册
 * - publish = 本地分发（同步，原语义）+ 异步扇出线程按 Master 订阅表
 *   逐个 `POST /msg/{topic}` 推给远程订阅者
 * - Master 不可达 → 订阅缓存清空 → 优雅降级为仅本地投递
 *
 * HTTP 路由：
 * - POST /msg/{topic}        — 接收远程发布的消息
 * - POST /svc/{name}         — 调用服务
 * - POST /svc/{name}/register — 注册服务
 * - GET  /health              — 健康检查
 */
class DSWY_API http_transport : public transport {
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

    uint64_t subscribe(const std::string& topic,
                       std::function<void(const std::string&)> callback) override;

    void unsubscribe(uint64_t id) override;

    std::vector<std::string> get_subscribed_topics() const override;

    /// transport 接口重载（兼容旧签名：host/port 已由 Master 订阅注册接管）
    void subscribe(const std::string& host, int port,
                   const std::string& topic,
                   std::function<void(const std::string&)> callback);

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

    /// 向指定远程节点发布消息（点对点单播）
    bool publish_remote(const std::string& host, int port,
                        const std::string& topic, const std::string& data,
                        int timeout_ms = 5000);

    /**
     * @brief 按节点名定向组播（1 发 N 收，仿 ROS 节点能力）
     * @param node_names 目标节点名列表（经 Master `GET /node?name=` 解析）
     * @return 成功投递的节点数（无 Master / 非 http transport 返回 0）
     */
    int publish_to(const std::vector<std::string>& node_names,
                   const std::string& topic, const std::string& data,
                   int timeout_ms = 3000);

    /**
     * @brief 绑定 Master（由 node_handle::connect_master 调用）
     *
     * 绑定后：本节点订阅向 Master 注册，publish 经订阅表扇出到远程订阅者。
     */
    void set_master(const std::string& host, int port, const std::string& node_name);

    /**
     * @brief 设置 peer 提供者（无 Master 模式兜底）
     *
     * 返回局域网内订阅了该 topic 的节点端点 {host, port}，
     * 由 node_handle 从组播发现的订阅表（公告 subs 字段）解析。
     */
    void set_peer_provider(
        std::function<std::vector<std::pair<std::string, int>>(const std::string& topic)> provider);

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

    /// 发送 HTTP GET 请求（带重试）
    std::string http_get(const std::string& host, int port,
                         const std::string& path,
                         int timeout_ms = 5000, int max_retries = 2);

    /// 发送 HTTP DELETE 请求（带重试）
    std::string http_del(const std::string& host, int port,
                         const std::string& path,
                         int timeout_ms = 5000, int max_retries = 2);

private:
    /// 本地订阅条目（带 id，支持精确反注册）
    struct local_sub {
        uint64_t id;
        std::function<void(const std::string&)> cb;
    };

    /// 异步扇出消息项
    struct fanout_item {
        std::string topic;
        std::string data;
    };

    std::string host_;
    int port_;
    std::unique_ptr<network::api::http_server> server_;
    std::thread server_thread_;
    std::atomic<bool> running_{false};

    mutable std::mutex mtx_;

    // 本节点的本地订阅（同进程内直调 + 远程 /msg/ 分发）
    std::unordered_map<std::string, std::vector<local_sub>> local_subscribers_;
    /// id → topic（反注册索引）
    std::unordered_map<uint64_t, std::string> sub_id_to_topic_;
    std::atomic<uint64_t> next_sub_id_{1};

    // 本节点注册的服务 handler
    std::unordered_map<std::string, std::function<std::string(const std::string&)>> services_;

    // ======================== Master / 扇出 ========================
    std::string master_host_;
    int master_port_ = -1;
    std::string node_name_;
    std::atomic<bool> need_register_{false};   ///< 订阅注册（含心跳）触发位

    std::thread fanout_thread_;
    std::atomic<bool> fanout_running_{false};
    std::mutex fanout_mtx_;
    std::condition_variable fanout_cv_;
    std::deque<fanout_item> fanout_queue_;     ///< 有界（drop_oldest）

    mutable std::mutex cache_mtx_;
    struct remote_sub {
        std::string host;
        int port;
    };
    std::unordered_map<std::string, std::vector<remote_sub>> sub_cache_;  ///< topic → 远程订阅者
    bool cache_valid_ = false;

    std::mutex peer_mtx_;
    std::function<std::vector<std::pair<std::string, int>>(const std::string&)> peer_provider_;

    /// 启动 HTTP 服务器，注册路由
    void setup_routes();

    /// 异步扇出/心跳工作线程主体
    void fanout_loop();

    /// 向 Master 注册本节点全部订阅（心跳重发）
    void register_my_subs();

    /// 拉取 Master 订阅表刷新缓存（失败清缓存 = 降级仅本地）
    void refresh_sub_cache();

    /// 投递一条消息到远程订阅者（查缓存，peer provider 兜底）
    void fanout_deliver(const fanout_item& item);
};

#pragma warning(pop)

} // namespace message::node

#endif // DSWY_NODE_ENABLED
