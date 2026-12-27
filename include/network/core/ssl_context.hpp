/**
 * @file ssl_context.hpp
 * @brief SSL/TLS 上下文管理
 *
 * 基于 OpenSSL 的 SSL 上下文封装，提供跨平台的 TLS 支持
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#include "network/platform.hpp"
#include <string>
#include <memory>
#include "../../config.hpp"
// ==============================================================================
// 变量别名向后兼容区（DSWY_API / MYLIB_* 旧名统一由 network_compat.hpp 回写）
// ==============================================================================
#include "../network_compat.hpp"

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）

// OpenSSL 前向声明
struct ssl_st;
struct ssl_ctx_st;
struct ssl_method_st;

namespace network {

/**
 * @brief SSL 上下文配置
 */
struct DSWY_API ssl_config {
    bool verify_peer = false;           ///< 是否验证对端证书
    bool verify_host = false;           ///< 是否验证主机名
    std::string ca_cert_path;           ///< CA 证书路径（可选）
    std::string client_cert_path;       ///< 客户端证书路径（可选）
    std::string client_key_path;        ///< 客户端私钥路径（可选）
};

/**
 * @brief SSL 上下文管理类
 *
 * RAII 方式管理 SSL_CTX，线程安全地创建 SSL 连接
 */
class DSWY_API ssl_context {
public:
    /**
     * @brief 获取单例实例
     * @return SSL 上下文引用
     */
    static ssl_context& instance();

    /**
     * @brief 初始化 SSL 库（程序启动时调用一次）
     * @return 是否成功
     */
    bool initialize();

    /**
     * @brief 清理 SSL 库（程序退出时调用）
     */
    void cleanup();

    /**
     * @brief 创建新的 SSL 对象
     * @return SSL 对象指针，失败返回 nullptr
     */
    void* create_ssl();

    /**
     * @brief 设置 SSL 对象的文件描述符
     * @param ssl SSL 对象
     * @param fd 套接字文件描述符
     * @return 是否成功
     */
    bool set_fd(void* ssl, int fd);

    /**
     * @brief 执行 SSL 握手
     * @param ssl SSL 对象
     * @return 是否成功
     */
    bool handshake(void* ssl);

    /**
     * @brief 通过 SSL 发送数据
     * @param ssl SSL 对象
     * @param data 数据指针
     * @param length 数据长度
     * @return 实际发送的字节数，失败返回 -1
     */
    int send(void* ssl, const void* data, size_t length);

    /**
     * @brief 通过 SSL 接收数据
     * @param ssl SSL 对象
     * @param buffer 接收缓冲区
     * @param buffer_size 缓冲区大小
     * @return 实际接收的字节数，失败返回 -1
     */
    int receive(void* ssl, void* buffer, size_t buffer_size);

    /**
     * @brief 关闭 SSL 连接
     * @param ssl SSL 对象
     */
    void shutdown(void* ssl);

    /**
     * @brief 释放 SSL 对象
     * @param ssl SSL 对象
     */
    void destroy_ssl(void* ssl);

    /**
     * @brief 获取最后的 SSL 错误信息
     * @return 错误信息字符串
     */
    std::string get_last_error();

    /**
     * @brief 检查 SSL 库是否已初始化
     * @return 是否已初始化
     */
    bool is_initialized() const;

private:
    ssl_context();
    ~ssl_context();
    ssl_context(const ssl_context&) = delete;
    ssl_context& operator=(const ssl_context&) = delete;

    bool initialized_ = false;
    ssl_ctx_st* ctx_ = nullptr;
};

} // namespace network