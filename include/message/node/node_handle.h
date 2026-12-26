#pragma once

/**
 * @file node_handle.h
 * @brief 节点句柄 — ROS 风格核心入口
 */

#include <debug/debug_config.hpp>

#ifdef DSWY_NODE_ENABLED
// 网络模块必须在 windows.h 之前引入
#include "network/core/multicast_discovery.hpp"
#endif

#include "message_base.h"
#include "transport.h"
#include "publisher.h"
#include "subscriber.h"
#include "typed_payload.h"
#include "typed_endpoint.h"
#include "service_server.h"
#include "service_client.h"
#include <string>
#include <memory>
#include <vector>
#include <functional>

namespace message::node {

/// 节点模式
enum class node_mode {
    sync,  ///< 同步模式（使用 intra_process_transport）
    async  ///< 异步模式（使用 queue_transport）
};

#pragma warning(push)
#pragma warning(disable: 4251)

/**
 * @brief 节点句柄
 * 
 * 仿照 ROS 的 NodeHandle，是用户与通信系统交互的核心入口。
 * 管理该节点的所有 publisher、subscriber、service。
 * 
 * 两种创建模式：
 * - create(name)          — 同进程模式，不启动 HTTP 服务器
 * - create(name, host, port) — 跨进程模式，启动 HTTP 服务器
 * 
 * @code
 * // 同进程
 * auto node = node_handle::create("my_node");
 * auto pub = node->advertise<nlohmann::json>("/topic", 10);
 * 
 * // 跨进程
 * auto node = node_handle::create("my_node", "0.0.0.0", 8080);
 * node->connect_master("127.0.0.1", 11311);
 * @endcode
 */
class DSWY_API node_handle {
public:
    ~node_handle();

    // ======================== 工厂方法 ========================

    /**
     * @brief 创建同进程节点（不启动 HTTP 服务器）
     * @param name 节点名
     */
    static std::shared_ptr<node_handle> create(const std::string& name);

    /**
     * @brief 创建节点（指定模式）
     * @param name 节点名
     * @param mode 节点模式
     */
    static std::shared_ptr<node_handle> create(const std::string& name,
                                               node_mode mode);

    /**
     * @brief 创建跨进程节点（启动 HTTP 服务器）
     * @param name 节点名
     * @param host 监听地址（"0.0.0.0" 或 "127.0.0.1"）
     * @param port 监听端口（0 = 自动分配）
     */
    static std::shared_ptr<node_handle> create(
        const std::string& name, const std::string& host, int port);

    // ======================== Topic 操作 ========================

    /**
     * @brief 创建发布者
     * @tparam MsgT 消息类型
     * @param topic 主题名
     * @param queue_size 队列大小
     * @return 发布者对象
     */
    template<typename MsgT = nlohmann::json>
    publisher<MsgT> advertise(const std::string& topic, size_t queue_size = 10) {
        return publisher<MsgT>(qualify(topic), get_transport(), queue_size);
    }

    /**
     * @brief 创建并激活订阅者
     * @tparam MsgT 消息类型
     * @param topic 主题名
     * @param callback 消息回调
     * @return 订阅者对象
     */
    template<typename MsgT = nlohmann::json>
    subscriber<MsgT> subscribe(const std::string& topic,
                               std::function<void(const MsgT&)> callback) {
        subscriber<MsgT> sub(qualify(topic), get_transport());
        sub.set_callback(std::move(callback));
        sub.subscribe();
        return sub;
    }

    // ======================== 模板类型化载荷（C4 双轨，additive） ========================

    /**
     * @brief 创建类型化发布者（按 payload_traits<T> 自动选 JSON / 二进制轨）
     *
     * JSON 轨（json / string）与 `advertise<T>` 同路径，零回归；
     * 二进制轨（POD / 自定义特化）走 transport 的二进制通道（§4.4 分片）。
     *
     * @tparam MsgT 载荷类型
     * @param topic 主题名
     * @param transport_override 可选：指定 transport（如 udp_mcast_transport）；
     *        缺省 = 本节点 transport
     */
    template<typename MsgT>
    typed_publisher<MsgT> advertise_typed(
        const std::string& topic,
        std::shared_ptr<transport> transport_override = nullptr) {
        return typed_publisher<MsgT>(qualify(topic),
                                     transport_override ? std::move(transport_override)
                                                        : get_transport());
    }

    /**
     * @brief 创建并激活类型化订阅者
     * @tparam MsgT 载荷类型
     * @param topic 主题名
     * @param callback 消息回调
     * @param transport_override 可选：指定 transport（如 udp_mcast_transport）
     */
    template<typename MsgT>
    typed_subscriber<MsgT> subscribe_typed(
        const std::string& topic,
        std::function<void(const MsgT&)> callback,
        std::shared_ptr<transport> transport_override = nullptr) {
        typed_subscriber<MsgT> sub(qualify(topic),
                                   transport_override ? std::move(transport_override)
                                                      : get_transport());
        sub.set_callback(std::move(callback));
        sub.subscribe();
        return sub;
    }

    // ======================== 命名空间（隔离增强，additive） ========================

    /**
     * @brief 设置命名空间
     *
     * 设置后本节点所有 topic / service 名自动加前缀（如 ns="/robot1"，
     * topic "/cmd" → "/robot1/cmd"），多机器人场景下物理隔离、杜绝串扰。
     * 空字符串 = 取消命名空间。默认空（零行为变化）。
     */
    void set_namespace(const std::string& ns);

    /// 获取当前命名空间
    std::string get_namespace() const;

    // ======================== 定向组播（additive，仿 ROS 节点能力） ========================

    /**
     * @brief 向指定节点集合定向发布（1 发 N 收）
     *
     * 节点名经 Master `GET /node?name=` 解析为端点后逐个点对点投递，
     * 自动跳过自身。无 Master 或非跨进程节点返回 0。
     *
     * @param node_names 目标节点名列表
     * @param topic 主题名
     * @return 成功投递的节点数
     */
    template<typename MsgT = nlohmann::json>
    int publish_to(const std::vector<std::string>& node_names,
                   const std::string& topic, const MsgT& msg) {
        message_base base;
        base.topic = qualify(topic);
        base.type = "json";
        base.payload = msg;
        return publish_to_raw(node_names, base.topic, base.serialize());
    }

    // ======================== Service 操作 ========================

    /**
     * @brief 注册服务端
     * @tparam ReqT 请求类型
     * @tparam RespT 响应类型
     * @param service_name 服务名
     * @param handler 处理函数
     * @return 服务端对象
     */
    template<typename ReqT = nlohmann::json, typename RespT = nlohmann::json>
    service_server<ReqT, RespT> advertise_service(
        const std::string& service_name,
        std::function<RespT(const ReqT&)> handler) {
        service_server<ReqT, RespT> svc(qualify(service_name), get_transport());
        svc.set_handler(std::move(handler));
        svc.advertise();
        return svc;
    }

    /**
     * @brief 创建服务客户端
     * @tparam ReqT 请求类型
     * @tparam RespT 响应类型
     * @param service_name 服务名
     * @param target_host 目标主机
     * @param target_port 目标端口
     * @return 服务客户端对象
     */
    template<typename ReqT = nlohmann::json, typename RespT = nlohmann::json>
    service_client<ReqT, RespT> create_service_client(
        const std::string& service_name,
        const std::string& target_host, int target_port) {
        return service_client<ReqT, RespT>(qualify(service_name), target_host, target_port, get_transport());
    }

    // ======================== Master ========================

    /// 连接到 Master 注册中心
    void connect_master(const std::string& host, int port);

    // ======================== 生命周期 ========================

    /// 阻塞事件循环（仅跨进程模式有效）
    void spin();

    /// 处理一轮事件（async 模式下驱动队列消费）
    void spin_once();

    /// 关闭节点
    void shutdown();

    // ======================== 查询 ========================

    std::string get_name() const;
    std::string get_host() const;
    int get_port() const;
    bool is_remote() const;

#ifdef DSWY_NODE_ENABLED
    // ======================== 发现功能 ========================

    /**
     * @brief 启用组播发现
     * @param group 组播地址（默认 239.255.0.1）
     * @param port 组播端口（默认 11312）
     */
    void enable_multicast_discovery(const std::string& group = "239.255.0.1",
                                     uint16_t port = 11312);

    /**
     * @brief 启用组播发现并指定出口/入组接口
     *
     * 重载而非改签名：既有调用点保持原语义（不限定网卡，走内核选路）。
     * @param iface_ip 接口地址（点分十进制）；传 127.0.0.1 可把发现链路
     *                 限定在本机，跨机发现随之不可用
     */
    void enable_multicast_discovery(const std::string& group, uint16_t port,
                                    const std::string& iface_ip);

    /**
     * @brief 发现局域网内的其他节点
     * @param timeout_ms 发现超时（毫秒）
     * @return 发现的节点列表
     */
    std::vector<network::discovery::discovered_node> discover_peers(int timeout_ms = 3000);

    // ======================== 组播载荷传输（additive，§4.4）========================

    /**
     * @brief 启用 UDP 组播载荷传输（大数据/二进制走组播分片，不经 HTTP 扇出）
     *
     * 与既有 http_transport **并存不替代**：小状态 JSON 仍走 http（Master 注册 /
     * 发现公告 subs 兜底），>MTU 二进制走本 transport 的 §4.4 分片重组。
     *
     * 启用后：
     *   · `get_mcast_transport()` 返回该 transport（供 advertise_typed /
     *     subscribe_typed 的 transport_override 参数使用）；
     *   · 组播发现公告的 subs 表 = 主 transport 订阅 ∪ 组播订阅。
     *
     * @return 是否成功（网络子系统未初始化 / socket 绑定失败 → false）
     */
    bool enable_udp_mcast(const std::string& group, uint16_t port);

    /**
     * @brief 启用 UDP 组播载荷传输并指定出口/入组接口
     *
     * 重载而非改签名：既有调用点保持原语义（不限定网卡，走内核选路）。
     * @param iface_ip 接口地址（点分十进制）；传 127.0.0.1 可把载荷链路
     *                 限定在本机，跨机收流随之不可用
     */
    bool enable_udp_mcast(const std::string& group, uint16_t port,
                          const std::string& iface_ip);

    /// 组播载荷 transport（未启用返回 nullptr）
    std::shared_ptr<transport> get_mcast_transport() const;
#endif

private:
    struct impl;
    std::unique_ptr<impl> impl_;
    explicit node_handle(std::unique_ptr<impl> p);

    /// Pimpl 访问器（供模板方法使用）
    std::shared_ptr<transport> get_transport();

    /// 命名空间前缀拼接（ns 为空时原样返回）
    std::string qualify(const std::string& name) const;

    /// 定向组播非模板实现（序列化后经 http transport 投递）
    int publish_to_raw(const std::vector<std::string>& node_names,
                       const std::string& topic, const std::string& data);
};

#pragma warning(pop)

} // namespace message::node
