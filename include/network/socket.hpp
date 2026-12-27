/**
 * @file socket.hpp
 * @brief 套接字基类
 * 
 * 提供套接字的基础功能：
 * - 创建和关闭
 * - 配置选项
 * - 数据收发
 * - 回调机制
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#include "types.hpp"
#include "platform.hpp"
#include "message/print.hpp"
#include <memory>
#include <functional>
#include "../config.hpp"
// ==============================================================================
// 变量别名向后兼容区（DSWY_API / MYLIB_* 旧名统一由 network_compat.hpp 回写）
// ==============================================================================
#include "network_compat.hpp"

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）

namespace network {

/**
 * @brief 套接字基类
 * 
 * 封装平台相关的套接字操作，提供统一的接口
 */
class DSWY_API socket {
public:
    /**
     * @brief 构造函数
     * @param protocol 协议类型
     * @param config 套接字配置
     */
    socket(protocol_type protocol, const socket_config& config = socket_config());
    virtual ~socket();

    // 禁止拷贝
    socket(const socket&) = delete;
    socket& operator=(const socket&) = delete;
    // 允许移动
    socket(socket&& other) noexcept;
    socket& operator=(socket&& other) noexcept;

    /**
     * @brief 打开套接字
     * @return 操作结果
     */
    virtual platform_result<void> open();

    /**
     * @brief 关闭套接字
     * @return 操作结果
     */
    virtual platform_result<void> close();

    /**
     * @brief 获取套接字状态
     * @return 当前状态
     */
    virtual socket_state get_state() const;

    /**
     * @brief 发送数据
     * @param data 数据指针
     * @param length 数据长度
     * @return 发送的字节数，-1表示错误
     */
    virtual int send(const uint8_t* data, size_t length) const;

    /**
     * @brief 接收数据
     * @param buffer 接收缓冲区
     * @param buffer_size 缓冲区大小
     * @return 接收的字节数，-1表示错误
     */
    virtual int receive(uint8_t* buffer, size_t buffer_size) const;

    /**
     * @brief 绑定地址
     * @param addr 地址
     * @return 操作结果
     */
    virtual platform_result<void> bind(const address& addr);

    /**
     * @brief 设置配置
     * @param config 新配置
     * @return 操作结果
     */
    virtual platform_result<void> set_config(const socket_config& config);

    // 属性访问
    handle_type get_handle() const;
    protocol_type get_protocol() const;
    const socket_config& get_config() const;
    bool is_open() const;
    virtual bool is_connected() const;

    // 回调设置
    void set_on_error(std::function<void(const std::string&)> callback);
    void set_on_close(std::function<void()> callback);

    // 状态设置（用于服务器等组合类）
    void set_state(socket_state state);

protected:
    virtual void handle_error(const std::string& context);
    virtual void handle_close();

    void set_owns_handle(bool owns);
    void set_non_blocking(bool non_blocking);

    handle_type handle_;            ///< 套接字句柄
    protocol_type protocol_;        ///< 协议类型
    socket_config config_;          ///< 配置
    socket_state state_;            ///< 当前状态
    std::function<void(const std::string&)> on_error_; ///< 错误回调
    std::function<void()> on_close_; ///< 关闭回调
    bool owns_handle_;              ///< 是否拥有句柄
};

// 辅助函数
DSWY_API platform_result<void> send_data(const socket& sock, const uint8_t* data, size_t length);
DSWY_API platform_result<void> receive_data(const socket& sock, uint8_t* buffer, size_t buffer_size, size_t& bytes_received);
DSWY_API platform_result<void> send_to(const socket& sock, const address& dest, const uint8_t* data, size_t length);
DSWY_API platform_result<void> receive_from(const socket& sock, address& sender, uint8_t* buffer, size_t buffer_size, size_t& bytes_received);

}