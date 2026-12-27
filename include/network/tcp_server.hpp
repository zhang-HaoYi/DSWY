/**
 * @file tcp_server.hpp
 * @brief TCP服务器类
 * 
 * 提供TCP服务器功能：
 * - 监听端口
 * - 接受连接
 * - 多客户端管理
 * - 数据广播
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#include "socket.hpp"
#include "platform.hpp"
#include "thread/pool.hpp"
#include <cstring>
#include <vector>
#include <functional>
#include <thread>
#include "../config.hpp"
// ==============================================================================
// 变量别名向后兼容区（DSWY_API / MYLIB_* 旧名统一由 network_compat.hpp 回写）
// ==============================================================================
#include "network_compat.hpp"

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）

namespace network {

/**
 * @brief TCP服务器类
 */
class DSWY_API tcp_server {
public:
    tcp_server();
    ~tcp_server();

    // 禁止拷贝和移动
    tcp_server(const tcp_server&) = delete;
    tcp_server& operator=(const tcp_server&) = delete;
    tcp_server(tcp_server&&) = delete;
    tcp_server& operator=(tcp_server&&) = delete;

    /**
     * @brief 开始监听
     * @param port 监听端口
     * @param host 绑定地址，默认为0.0.0.0
     * @param backlog 等待队列长度
     * @return 操作结果
     */
    platform_result<void> listen(uint16_t port, const std::string& host = "0.0.0.0", int backlog = 128);

    /**
     * @brief 停止服务器
     * @return 操作结果
     */
    platform_result<void> stop();

    bool is_running() const;
    uint16_t get_port() const;
    const std::string& get_host() const;

    // 回调设置
    void set_on_client_connected(std::function<void(handle_type, const address&)> callback);
    void set_on_client_disconnected(std::function<void(handle_type)> callback);
    void set_on_data_received(std::function<void(handle_type, const uint8_t*, size_t)> callback);

    /**
     * @brief 向所有客户端广播数据
     * @param data 数据指针
     * @param length 数据长度
     */
    void broadcast(const uint8_t* data, size_t length);

    size_t get_active_connections() const;

private:
    void accept_loop();                         ///< 接受连接循环
    void handle_client(handle_type client_socket, address client_addr); ///< 处理客户端

    socket base_socket_;                        ///< 基础套接字
    bool running_;                              ///< 运行标志
    uint16_t port_;                             ///< 监听端口
    std::string host_;                          ///< 绑定地址
    std::atomic<size_t> active_connections_;    ///< 活跃连接数
    std::thread accept_thread_;                 ///< 接受线程

    std::function<void(handle_type, const address&)> on_client_connected_;   ///< 客户端连接回调
    std::function<void(handle_type)> on_client_disconnected_;                ///< 客户端断开回调
    std::function<void(handle_type, const uint8_t*, size_t)> on_data_received_; ///< 数据接收回调
};

}