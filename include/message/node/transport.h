#pragma once

/**
 * @file transport.h
 * @brief 传输层抽象接口
 */

#include <string>
#include <functional>
#include <memory>
#include "../../config.hpp"

namespace message::node {

/**
 * @brief 传输层抽象基类
 * 
 * 定义跨节点通信的统一接口。
 * 实现包括 intra_process_transport（同进程）和 http_transport（跨进程）。
 */
class MYLIB_API transport {
public:
    virtual ~transport() = default;

    // ======================== Topic 操作 ========================

    /// 发布消息到指定 topic（由订阅者端路由分发）
    virtual void publish(const std::string& topic, const std::string& data) = 0;

    /// 订阅指定 topic，收到消息时调用 callback
    virtual void subscribe(const std::string& topic,
                           std::function<void(const std::string&)> callback) = 0;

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

} // namespace message::node
