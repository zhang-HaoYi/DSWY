/**
 * @file network.hpp
 * @brief 网络模块主入口
 * 
 * 提供网络模块的统一入口和初始化功能
 */

#pragma once

#include "types.hpp"
#include "platform.hpp"
#include "socket.hpp"
#include "tcp_client.hpp"
#include "tcp_server.hpp"
#include "udp_socket.hpp"
#include "network_error.hpp"
#include "config.hpp"
#include "http_api.hpp"
#include <functional>

namespace network {

/**
 * @brief 网络初始化类
 * 
 * RAII方式管理网络子系统的初始化和清理
 */
class MYLIB_API network_init {
public:
    network_init();
    ~network_init();

    static bool is_initialized();
    static network_init& get_instance();

private:
    static bool initialized_;
    bool owns_init_ = false;
};

/**
 * @brief 作用域连接管理
 * 
 * RAII方式管理连接的生命周期
 */
class MYLIB_API scoped_connection {
public:
    scoped_connection(std::function<void()> disconnect_func);
    ~scoped_connection();

    scoped_connection(const scoped_connection&) = delete;
    scoped_connection& operator=(const scoped_connection&) = delete;
    scoped_connection(scoped_connection&&) = default;
    scoped_connection& operator=(scoped_connection&&) = default;

private:
    std::function<void()> disconnect_func_;
};

/**
 * @brief 初始化网络子系统
 * @return 是否成功
 */
MYLIB_API bool init();

}
