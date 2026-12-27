/**
 * @file types.hpp
 * @brief 网络类型定义
 * 
 * 定义网络模块使用的基础类型：
 * - 协议类型（TCP/UDP）
 * - 地址族（IPv4/IPv6）
 * - 套接字状态
 * - IP地址结构
 * - 套接字配置
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#include <cstdint>
#include <string>
#include "../config.hpp"
// ==============================================================================
// 变量别名向后兼容区（DSWY_API / MYLIB_* 旧名统一由 network_compat.hpp 回写）
// ==============================================================================
#include "network_compat.hpp"

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）

namespace network {

/**
 * @brief 协议类型枚举
 */
enum class protocol_type : uint8_t {
    tcp,    ///< TCP协议
    udp     ///< UDP协议
};

/**
 * @brief 地址族枚举
 */
enum class address_family : uint8_t {
    ipv4,       ///< IPv4地址
    ipv6,       ///< IPv6地址
    unspecified ///< 未指定
};

/**
 * @brief 套接字状态枚举
 */
enum class socket_state : uint8_t {
    closed,     ///< 已关闭
    opening,    ///< 正在打开
    opened,     ///< 已打开
    listening,  ///< 正在监听
    connected,  ///< 已连接
    error       ///< 错误状态
};

/**
 * @brief IPv4地址结构
 * 
 * 包含4字节IP地址和端口号
 */
struct DSWY_API ipv4_address {
    uint8_t octet[4];   ///< 4个八位字节
    uint16_t port;      ///< 端口号

    ipv4_address();
    ipv4_address(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint16_t port);
    ipv4_address(const std::string& ip_string, uint16_t default_port);
    explicit ipv4_address(const std::string& ip_string);
    explicit ipv4_address(uint32_t ip, uint16_t port);

    std::string to_string() const;  ///< 转换为字符串
    uint32_t to_uint32() const;     ///< 转换为32位整数
    bool is_valid() const;          ///< 检查是否有效

    static ipv4_address any(uint16_t port);         ///< 任意地址
    static ipv4_address loopback(uint16_t port);    ///< 本地回环地址
    static ipv4_address broadcast(uint16_t port);   ///< 广播地址
};

/**
 * @brief IPv6地址结构
 */
struct DSWY_API ipv6_address {
    uint8_t zone_id;    ///< 区域ID
    uint16_t port;      ///< 端口号

    ipv6_address();
    ipv6_address(uint16_t zone, uint16_t port);

    std::string to_string() const;
    bool is_valid() const;

    static ipv6_address any(uint16_t port);
    static ipv6_address loopback(uint16_t port);
};

/// 默认使用IPv4地址
using address = ipv4_address;

/**
 * @brief 套接字配置结构
 */
struct DSWY_API socket_config {
    bool non_blocking = false;      ///< 非阻塞模式
    bool reuse_address = true;      ///< 地址重用
    bool reuse_port = false;        ///< 端口重用
    bool keep_alive = false;        ///< 保活机制
    uint32_t send_buffer_size = 0;  ///< 发送缓冲区大小
    uint32_t recv_buffer_size = 0;  ///< 接收缓冲区大小
    uint32_t timeout_ms = 0;        ///< 超时时间（毫秒），大于 0 时同时作为收发默认超时
    uint32_t recv_timeout_ms = 0;   ///< 接收超时（毫秒），0 表示回落到 timeout_ms
    uint32_t send_timeout_ms = 0;   ///< 发送超时（毫秒），0 表示回落到 timeout_ms
};

}