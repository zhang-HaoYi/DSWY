/**
 * @file udp_socket.hpp
 * @brief UDP套接字类
 * 
 * 提供UDP通信功能：
 * - 无连接数据报传输
 * - 广播和多播支持
 * - 数据收发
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
 * @brief UDP套接字类
 */
class DSWY_API udp_socket : public socket {
public:
    udp_socket();
    explicit udp_socket(uint16_t port);
    ~udp_socket() override;

    // 禁止拷贝，允许移动
    udp_socket(const udp_socket&) = delete;
    udp_socket& operator=(const udp_socket&) = delete;
    udp_socket(udp_socket&& other) noexcept;
    udp_socket& operator=(udp_socket&& other) noexcept;

    /**
     * @brief 绑定端口
     * @param port 端口号
     * @param host 绑定地址
     * @return 操作结果
     */
    platform_result<void> bind(uint16_t port, const std::string& host = "0.0.0.0");

    /**
     * @brief 解除绑定
     * @return 操作结果
     */
    platform_result<void> unbind();

    /**
     * @brief 发送数据到指定地址
     * @param dest 目标地址
     * @param data 数据指针
     * @param length 数据长度
     * @return 操作结果
     */
    platform_result<void> send_to(const address& dest, const uint8_t* data, size_t length);

    /**
     * @brief 从指定地址接收数据
     * @param sender 发送方地址
     * @param buffer 接收缓冲区
     * @param buffer_size 缓冲区大小
     * @param bytes_received 实际接收字节数
     * @return 操作结果
     */
    platform_result<void> receive_from(address& sender, uint8_t* buffer, size_t buffer_size, size_t& bytes_received);

    platform_result<void> send_data(const uint8_t* data, size_t length);
    platform_result<void> receive_data(uint8_t* buffer, size_t buffer_size, size_t& bytes_received);

    bool is_bound() const;
    uint16_t get_bound_port() const;

    void set_on_data_received(std::function<void(const address&, const uint8_t*, size_t)> callback);
    void set_timeout(uint32_t timeout_ms);

private:
    bool bound_;            ///< 是否已绑定
    uint16_t bound_port_;   ///< 绑定的端口
    std::function<void(const address&, const uint8_t*, size_t)> on_data_received_; ///< 数据接收回调
};

}