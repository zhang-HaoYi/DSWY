/**
 * @file network.cpp
 * @brief 网络模块核心实现
 * 
 * 提供网络子系统初始化和连接管理功能：
 * - 网络初始化/清理（跨平台）
 * - RAII 风格的连接生命周期管理
 * - 单例模式的初始化器
 */

#include "network/network.hpp"
#include "network/platform.hpp"
#include "message/print.hpp"
#include <thread>
#include <chrono>
#include <stdexcept>
#include <functional>

namespace network {

// 静态初始化标志
bool network_init::initialized_ = false;

/**
 * @brief 构造函数：初始化网络子系统
 * 
 * Windows 平台初始化 Winsock
 * Linux 平台无需特殊初始化
 */
network_init::network_init() : owns_init_(false) {
    if (!initialized_) {
        auto result = platform::detail::init_network();
        if (!result.ok()) {
            print(MES::_err, "<Network> Initialization failed: " + result.error_string());
            throw std::runtime_error("Network initialization failed: " + result.error_string());
        }
        initialized_ = true;
        owns_init_ = true;
        print(MES::_inf, "<Network> Network subsystem initialized");
    }
}

/**
 * @brief 析构函数：清理网络子系统
 * 
 * 只有执行了初始化的实例才进行清理，避免多余实例提前释放 WSAStartup
 */
network_init::~network_init() {
    if (owns_init_ && initialized_) {
        platform::detail::cleanup_network();
        initialized_ = false;
        print(MES::_inf, "<Network> Network subsystem cleanup completed");
    }
}

/**
 * @brief 检查网络是否已初始化
 * @return 已初始化返回 true
 */
bool network_init::is_initialized() {
    return initialized_;
}

/**
 * @brief 获取单例实例
 * @return 初始化器引用
 */
network_init& network_init::get_instance() {
    static network_init instance;
    return instance;
}

/**
 * @brief 初始化网络模块
 * @return 初始化成功返回 true
 */
bool init() {
    (void)network_init::get_instance();
    return network_init::is_initialized();
}

/**
 * @brief 构造函数：创建作用域连接
 * @param disconnect_func 断开连接的回调函数
 */
scoped_connection::scoped_connection(std::function<void()> disconnect_func)
    : disconnect_func_(std::move(disconnect_func)) {}

/**
 * @brief 析构函数：自动断开连接
 */
scoped_connection::~scoped_connection() {
    if (disconnect_func_) {
        disconnect_func_();
    }
}

}
