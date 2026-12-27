/**
 * @file tcp_client.hpp
 * @brief TCP客户端类
 * 
 * 提供TCP客户端功能：
 * - 连接服务器
 * - 数据收发
 * - 连接管理
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#include "socket.hpp"
#include "platform.hpp"
#include <cstring>
#include "../config.hpp"
// ==============================================================================
// 变量别名向后兼容区（DSWY_API / MYLIB_* 旧名统一由 network_compat.hpp 回写）
// ==============================================================================
#include "network_compat.hpp"

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）

namespace network {

/**
 * @brief TCP客户端类
 */
class DSWY_API tcp_client : public socket {
public:
    tcp_client();
    explicit tcp_client(const socket_config& config);
    explicit tcp_client(handle_type existing_socket, const address& remote_address);
    ~tcp_client() override;

    // 禁止拷贝，允许移动
    tcp_client(const tcp_client&) = delete;
    tcp_client& operator=(const tcp_client&) = delete;
    tcp_client(tcp_client&& other) noexcept;
    tcp_client& operator=(tcp_client&& other) noexcept;

    /**
     * @brief 连接服务器
     * @param host 主机地址
     * @param port 端口号
     * @return 操作结果
     */
    platform_result<void> connect(const std::string& host, uint16_t port);

    /**
     * @brief 连接服务器
     * @param addr 服务器地址
     * @return 操作结果
     */
    platform_result<void> connect(const address& addr);

    /**
     * @brief 断开连接
     * @return 操作结果
     */
    platform_result<void> disconnect();

    /**
     * @brief 发送数据
     * @param data 数据指针
     * @param length 数据长度
     * @return 操作结果
     */
    platform_result<void> send_data(const uint8_t* data, size_t length);

    /**
     * @brief 接收数据
     * @param buffer 接收缓冲区
     * @param buffer_size 缓冲区大小
     * @param bytes_received 实际接收字节数
     * @return 操作结果
     */
    platform_result<void> receive_data(uint8_t* buffer, size_t buffer_size, size_t& bytes_received) const;

    /**
     * @brief 接收指定大小的数据
     * @param buffer 接收缓冲区
     * @param buffer_size 缓冲区大小
     * @param bytes_received 实际接收字节数
     * @param timeout_ms 超时时间
     * @return 操作结果
     */
    platform_result<void> receive_all(uint8_t* buffer, size_t buffer_size, size_t& bytes_received, uint32_t timeout_ms = 3000) const;

    bool is_connected() const override;
    const address& get_remote_address() const;

    // 回调设置
    void set_on_connected(std::function<void()> callback);
    void set_on_disconnected(std::function<void()> callback);

private:
    address remote_address_;            ///< 远程地址
    std::function<void()> on_connected_;    ///< 连接成功回调
    std::function<void()> on_disconnected_; ///< 断开连接回调
};

}