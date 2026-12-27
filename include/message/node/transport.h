#pragma once

/**
 * @file transport.h
 * @brief 传输层抽象接口
 */

#include <cstdint>
#include <string>
#include <vector>
#include <functional>
#include <memory>
#include "../../config.hpp"
#include "../message_compat.h"

namespace MES::node {

/**
 * @brief 传输层抽象基类
 * 
 * 定义跨节点通信的统一接口。
 * 实现包括 intra_process_transport（同进程）、queue_transport（同进程异步）
 * 和 http_transport（跨进程）。
 */
class DSWY_API transport {
public:
    virtual ~transport() = default;

    // ======================== Topic 操作 ========================

    /// 发布消息到指定 topic（由订阅者端路由分发）
    virtual void publish(const std::string& topic, const std::string& data) = 0;

    /**
     * @brief 订阅指定 topic，收到消息时调用 callback
     * @return subscription_id（用于 unsubscribe 精确反注册）
     */
    virtual uint64_t subscribe(const std::string& topic,
                               std::function<void(const std::string&)> callback) = 0;

    /**
     * @brief 按 subscription_id 反注册（默认空实现，向后兼容）
     *
     * 必须真正移除回调，避免残留捕获订阅者 this 的 lambda（UAF）。
     */
    virtual void unsubscribe(uint64_t id) { (void)id; }

    /**
     * @brief 获取本 transport 已注册的订阅 topic 列表
     *
     * 供组播发现附带订阅表（无 Master 模式扇出）使用。
     */
    virtual std::vector<std::string> get_subscribed_topics() const { return {}; }

    // ======================== 二进制载荷通道（additive，§4.4）========================

    /**
     * @brief 发布二进制载荷（默认空实现 = 该 transport 不支持，静默忽略）
     *
     * 二进制轨（§4.4）：结构化且 > 1 KB 或含数组/栅格（点云/深度图/地图/costmap）
     * 的载荷走本通道；超 MTU 由实现的传输层分片（udp_mcast_transport）。
     * 默认空实现保证既有 intra_process / queue / http 三实现零改动即可编译。
     */
    virtual void publish_binary(const std::string& topic,
                                const std::vector<std::uint8_t>& blob) {
        (void)topic;
        (void)blob;
    }

    /**
     * @brief 订阅二进制载荷（默认返回 0 = 不支持）
     * @return subscription_id（用于 unsubscribe 精确反注册）；0 = 未注册
     */
    virtual uint64_t subscribe_binary(
        const std::string& topic,
        std::function<void(std::vector<std::uint8_t>)> callback) {
        (void)topic;
        (void)callback;
        return 0;
    }

    /// 该 transport 是否支持二进制载荷通道（模板 typed 接口据此前置校验）
    virtual bool supports_binary() const { return false; }

    // ======================== Service 操作 ========================

    /// 注册服务端：收到请求时调用 handler 并返回响应
    virtual void advertise_service(const std::string& name,
                                   std::function<std::string(const std::string&)> handler) = 0;

    /// 调用远程服务，返回响应字符串（失败返回空字符串）
    virtual std::string call_service(const std::string& host, int port,
                                     const std::string& service_name,
                                     const std::string& request,
                                     int timeout_ms = 5000) = 0;

    // ======================== 生命周期 ========================

    /// 启动传输层（如启动 HTTP 服务器）
    virtual void start() = 0;

    /// 关闭传输层
    virtual void shutdown() = 0;

    /// 传输层是否已启动
    virtual bool is_running() const = 0;

    /// 获取传输层类型名
    virtual const char* get_type() const = 0;
};

} // namespace MES::node
