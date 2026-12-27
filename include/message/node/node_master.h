#pragma once

/**
 * @file node_master.h
 * @brief Master 注册中心 — 节点/主题/服务注册发现
 */

#include <debug/debug_config.hpp>

#ifdef DSWY_NODE_ENABLED

// 网络模块必须在 windows.h 之前引入
#include "network/api/http_server.hpp"

#include "message_base.h"

#include <string>
#include <vector>
#include <unordered_map>
#include <mutex>
#include <memory>
#include <atomic>
#include <thread>
#include <functional>
#include "../../config.hpp"
#include "../message_compat.h"

namespace MES::node {

#pragma warning(push)
#pragma warning(disable: 4251)

/**
 * @brief Master 注册中心
 * 
 * 中心化的节点注册发现服务，类似 ROS Master。
 * 提供 RESTful API 用于节点注册、主题查询、服务查询。
 * 
 * REST API：
 * - POST /node/register       — 节点注册
 * - DELETE /node/unregister    — 节点注销
 * - GET  /node/list           — 节点列表
 * - POST /topic/register      — 主题注册（发布者）
 * - GET  /topic/list          — 主题列表
 * - GET  /topic/nodes         — 查询主题的节点
 * - POST /service/register    — 服务注册
 * - GET  /service/list        — 服务列表
 * - GET  /service/nodes       — 查询服务的节点
 * - GET  /resolve             — 地址解析
 * 
 * @code
 * auto master = node_master::create(11311);
 * master->spin(); // 阻塞运行
 * @endcode
 */
class DSWY_API node_master {
public:
    struct node_info {
        std::string name;
        std::string host;
        int port;
    };

    struct topic_info {
        std::string topic;
        std::string node_name;
        std::string node_host;
        int node_port;
    };

    struct service_info {
        std::string service;
        std::string node_name;
        std::string node_host;
        int node_port;
    };

    ~node_master();

    /**
     * @brief 创建 Master
     * @param port 监听端口（默认 11311，与 ROS 一致）
     */
    static std::shared_ptr<node_master> create(int port = 11311);

    /// 阻塞运行 HTTP 服务
    void spin();

    /// 启动到后台线程
    void spin_async();

    /// 关闭
    void shutdown();

    /// 是否运行中
    bool is_running() const;

    /// 获取监听端口
    int get_port() const;

    // ======================== 查询接口 ========================

    std::vector<node_info> get_nodes() const;
    std::vector<topic_info> get_topics() const;
    std::vector<service_info> get_services() const;

    /// 查找指定主题的发布节点
    std::optional<node_info> find_topic_publisher(const std::string& topic) const;

    /// 查找指定服务的提供节点
    std::optional<node_info> find_service_provider(const std::string& service) const;

    /// 通过名称查找节点
    std::optional<node_info> find_node(const std::string& name) const;

private:
    node_master();
    struct impl;
    std::unique_ptr<impl> impl_;
};

#pragma warning(pop)

} // namespace MES::node

#endif // DSWY_NODE_ENABLED
