/**
 * @file http_connection.hpp
 * @brief HTTP 连接管理
 *
 * 基于 tcp_client 的 HTTP 连接封装，支持 Keep-Alive 和连接池
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#include "network/tcp_client.hpp"
#include "http_request.hpp"
#include "http_response.hpp"
#include "http_parser.hpp"
#include <memory>
#include <vector>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <functional>
#include "../../config.hpp"
// ==============================================================================
// 变量别名向后兼容区（DSWY_API / MYLIB_* 旧名统一由 network_compat.hpp 回写）
// ==============================================================================
#include "../network_compat.hpp"

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


namespace network::http {

// SSL 逐帧日志门控（默认关闭，见开发手册 09_api_http_core.md）
// 参考 rhi/debug/rhi_debug_config.h 的 get/set 风格：开关是 inline 全局量，
// 关闭态调用点的 std::to_string 拼接整段不求值、不产生输出。
namespace ssl_frame_log {

inline bool g_enabled = false;

inline bool is_enabled() {
    return g_enabled;
}

inline void set_enabled(bool enable) {
    g_enabled = enable;
}

} // namespace ssl_frame_log

/**
 * @brief HTTP 连接配置
 */
struct DSWY_API http_connection_config {
    std::string host;               ///< 主机名
    uint16_t port = 80;             ///< 端口号
    bool use_ssl = false;           ///< 是否使用 SSL
    uint32_t connect_timeout_ms = 10000;   ///< 连接超时
    uint32_t read_timeout_ms = 30000;      ///< 读取超时
    uint32_t write_timeout_ms = 10000;     ///< 写入超时
    bool keep_alive = true;         ///< 是否启用 Keep-Alive
};

/**
 * @brief HTTP 连接封装
 */
class DSWY_API http_connection {
public:
    explicit http_connection(const http_connection_config& config);
    ~http_connection();

    http_connection(const http_connection&) = delete;
    http_connection& operator=(const http_connection&) = delete;
    http_connection(http_connection&&) noexcept;
    http_connection& operator=(http_connection&&) noexcept;

    /**
     * @brief 建立连接
     * @return 是否成功
     */
    bool connect();

    /**
     * @brief 关闭连接
     */
    void close();

    /**
     * @brief 发送请求并接收响应
     * @param req HTTP 请求
     * @return HTTP 响应
     */
    response send(const request& req);

    /**
     * @brief 发送请求（不含请求体）
     * @param req HTTP 请求
     * @return HTTP 响应（响应体未读取）
     */
    response send_head(const request& req);

    /**
     * @brief 发送原始数据并接收响应
     * @param raw_data 原始 HTTP 请求数据
     * @return HTTP 响应
     */
    response send_raw(const std::string& raw_data);

    /**
     * @brief 检查连接是否活跃
     */
    bool is_connected() const;

    /**
     * @brief 获取连接配置
     */
    const http_connection_config& config() const;

    /**
     * @brief 发送请求体数据块
     * @param data 数据指针
     * @param length 数据长度
     */
    void send_body_chunk(const uint8_t* data, size_t length);

    /**
     * @brief 接收数据（SSL 感知）
     * @param buffer 接收缓冲区
     * @param buffer_size 缓冲区大小
     * @param bytes_received 实际接收字节数
     * @return 是否成功
     */
    bool receive_data(uint8_t* buffer, size_t buffer_size, size_t& bytes_received);

    /**
     * @brief 获取底层 TCP 客户端（用于流式操作）
     */
    network::tcp_client& raw_client();

private:
    /**
     * @brief 发送 HTTP 请求头
     */
    void send_request_head(const request& req);

    /**
     * @brief 通过 SSL 发送数据
     */
    bool send_ssl_data(const uint8_t* data, size_t length);

    /**
     * @brief 通过 SSL 接收数据
     */
    bool receive_ssl_data(uint8_t* buffer, size_t buffer_size, size_t& bytes_received);

    http_connection_config config_;
    std::unique_ptr<network::tcp_client> client_;
    void* ssl_ = nullptr;  ///< SSL 对象（仅在 use_ssl=true 时使用）
};

/**
 * @brief HTTP 连接池
 */
class DSWY_API http_connection_pool {
public:
    explicit http_connection_pool(const http_connection_config& config, size_t max_size = 4);
    ~http_connection_pool();

    http_connection_pool(const http_connection_pool&) = delete;
    http_connection_pool& operator=(const http_connection_pool&) = delete;

    /**
     * @brief 从池中获取连接（阻塞等待）
     * @return 连接对象
     */
    std::shared_ptr<http_connection> acquire();

    /**
     * @brief 尝试获取连接（非阻塞）
     * @return 连接对象，无可用连接时返回 nullptr
     */
    std::shared_ptr<http_connection> try_acquire();

    /**
     * @brief 归还连接到池中
     * @param conn 连接对象
     */
    void release(std::shared_ptr<http_connection> conn);

    /**
     * @brief 关闭连接池
     */
    void shutdown();

    /**
     * @brief 获取池状态
     */
    struct pool_status {
        size_t available;
        size_t max_size;
        size_t in_use;
        bool is_shutdown;
    };

    pool_status status() const;

private:
    http_connection_config config_;
    size_t max_size_;
    std::vector<std::shared_ptr<http_connection>> pool_;
    std::vector<std::shared_ptr<http_connection>> in_use_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::atomic<bool> is_shutdown_{ false };
};

} // namespace network::http

// SSL 逐帧日志懒求值宏：expr 仅在开关开启时求值。
// 关闭态 (expr) 整段不进 if 体，std::to_string 拼接与 print 均不发生。
#define NETWORK_SSL_FRAME_LOG(expr)                                       \
    do {                                                                  \
        if (::network::http::ssl_frame_log::is_enabled()) {               \
            ::print(MES::_log, (expr));                                   \
        }                                                                 \
    } while (0)