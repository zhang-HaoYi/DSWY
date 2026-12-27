/**
 * @file multicast_discovery.hpp
 * @brief UDP 组播发现模块 — 局域网自动发现节点
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#include "network/udp_socket.hpp"
#include <string>
#include <functional>
#include <vector>
#include <thread>
#include <atomic>
#include <mutex>
#include "../../config.hpp"
// ==============================================================================
// 变量别名向后兼容区（DSWY_API / MYLIB_* 旧名统一由 network_compat.hpp 回写）
// ==============================================================================
#include "../network_compat.hpp"

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）

namespace network::discovery {

/**
 * @brief 发现的节点信息
 */
struct DSWY_API discovered_node {
    std::string name;
    std::string host;
    int port;
    int64_t last_seen_ms;  // 最后发现时间
    std::vector<std::string> subs;  ///< 该节点公告的订阅 topic 表（组播收发兜底）
};

/**
 * @brief 组播发现配置
 */
struct DSWY_API multicast_config {
    std::string multicast_group = "239.255.0.1";  // 组播地址
    uint16_t multicast_port = 11312;              // 组播端口
    int announcement_interval_ms = 1000;          // 公告间隔
    int discovery_timeout_ms = 3000;              // 发现超时
    /**
     * @brief 组播出口/入组接口地址（空 = 内核按路由选路，与历史行为一致）
     *
     * 默认空串，保持通用库原有语义：不限定网卡，跨机发现照旧可用。
     * 需要把发现链路限定在本机的调用方（如 Robot Control）显式填 127.0.0.1。
     * 填值后发送侧设 IP_MULTICAST_IF、接收侧以其作 imr_interface。
     */
    std::string interface_ip;
};

/**
 * @brief UDP 组播发现类
 *
 * 使用 UDP 组播在局域网内自动发现其他节点。
 * 每个节点定期广播自己的存在，同时监听其他节点的公告。
 */
class DSWY_API multicast_discovery {
public:
    explicit multicast_discovery(const multicast_config& config = {});
    ~multicast_discovery();

    multicast_discovery(const multicast_discovery&) = delete;
    multicast_discovery& operator=(const multicast_discovery&) = delete;

    /**
     * @brief 开始发现
     * @param node_name 本节点名称
     * @param node_host 本节点主机
     * @param node_port 本节点端口
     */
    void start(const std::string& node_name,
               const std::string& node_host,
               int node_port);

    /**
     * @brief 停止发现
     */
    void stop();

    /**
     * @brief 获取已发现的节点
     */
    std::vector<discovered_node> get_discovered_nodes() const;

    /**
     * @brief 设置节点发现回调
     */
    void set_on_node_discovered(std::function<void(const discovered_node&)> callback);

    /**
     * @brief 设置节点丢失回调
     */
    void set_on_node_lost(std::function<void(const std::string&)> callback);

    /**
     * @brief 设置本节点订阅表提供者
     *
     * 公告线程每次广播时调用该回调获取当前订阅 topic 列表，
     * 附带进公告 JSON 的 subs 字段，供对端做无 Master 模式的组播收发。
     */
    void set_topics_provider(std::function<std::vector<std::string>()> provider);

private:
    void announcement_loop();
    void listening_loop();
    void parse_announcement(const std::string& data);

    multicast_config config_;
    std::unique_ptr<udp_socket> socket_;
    std::thread announcement_thread_;
    std::thread listening_thread_;
    std::atomic<bool> running_{false};

    std::string node_name_;
    std::string node_host_;
    int node_port_;

    mutable std::mutex nodes_mutex_;
    std::vector<discovered_node> discovered_nodes_;

    std::function<void(const discovered_node&)> on_node_discovered_;
    std::function<void(const std::string&)> on_node_lost_;
    std::function<std::vector<std::string>()> topics_provider_;  ///< 订阅表提供者
    mutable std::mutex topics_provider_mutex_;
};

} // namespace network::discovery