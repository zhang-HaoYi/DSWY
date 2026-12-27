/**
 * @file http_client.hpp
 * @brief HTTP 客户端类
 *
 * 提供完整的 HTTP 客户端功能：
 * - 支持 GET/POST/PUT/DELETE/HEAD/OPTIONS/PATCH
 * - 同步和异步请求
 * - 重定向捕获与跟随
 * - 文件上传（multipart/form-data）和下载
 * - 可插拔鉴权
 * - 连接池复用
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#include "network/core/http_request.hpp"
#include "network/core/http_response.hpp"
#include "network/core/http_connection.hpp"
#include "network/core/redirect_handler.hpp"
#include "network/core/auth_handler.hpp"
#include "network/core/multipart.hpp"
#include "network/core/http_exception.hpp"
#include <memory>
#include <functional>
#include <future>
#include <string>
#include "../../config.hpp"
// ==============================================================================
// 变量别名向后兼容区（DSWY_API / MYLIB_* 旧名统一由 network_compat.hpp 回写）
// ==============================================================================
#include "../network_compat.hpp"

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


namespace network::api {

/**
 * @brief HTTP 客户端配置
 */
struct DSWY_API http_client_config {
    std::string base_url;                       ///< 基础 URL（可选）
    uint32_t connect_timeout_ms = 10000;        ///< 连接超时（毫秒）
    uint32_t read_timeout_ms = 30000;           ///< 读取超时（毫秒）
    uint32_t write_timeout_ms = 10000;          ///< 写入超时（毫秒）
    uint32_t max_redirects = 5;                 ///< 最大重定向次数（0=不跟随）
    bool follow_redirects = true;               ///< 是否跟随重定向
    bool keep_alive = true;                     ///< 是否启用 Keep-Alive
    size_t connection_pool_size = 4;            ///< 连接池大小
    std::string user_agent = "MyLib-HTTP/1.0";  ///< User-Agent
};

/**
 * @brief 文件上传进度回调
 * @param bytes_sent 已发送字节数
 * @param total_bytes 总字节数
 */
using upload_progress_fn = std::function<void(size_t bytes_sent, size_t total_bytes)>;

/**
 * @brief 文件下载进度回调
 * @param bytes_received 已接收字节数
 * @param total_bytes 总字节数（-1 表示未知）
 */
using download_progress_fn = std::function<void(size_t bytes_received, int64_t total_bytes)>;

/**
 * @brief 下载结果
 */
struct DSWY_API download_result {
    bool success;               ///< 是否成功
    std::string file_path;      ///< 保存路径
    int64_t file_size;          ///< 文件大小
    int64_t elapsed_ms;         ///< 耗时（毫秒）
    network::http::response response; ///< HTTP 响应
};

/**
 * @brief HTTP 客户端
 */
class DSWY_API http_client {
public:
    /**
     * @brief 构造函数
     * @param config 客户端配置
     */
    explicit http_client(const http_client_config& config = {});

    ~http_client();
    http_client(const http_client&) = delete;
    http_client& operator=(const http_client&) = delete;
    http_client(http_client&&) noexcept;
    http_client& operator=(http_client&&) noexcept;

    // ==================== 基础请求方法 ====================

    /**
     * @brief 发送 GET 请求
     * @param url 请求 URL
     * @return HTTP 响应
     */
    network::http::response get(const std::string& url);

    /**
     * @brief 发送 POST 请求
     * @param url 请求 URL
     * @param body 请求体（可选）
     * @param content_type Content-Type（可选）
     * @return HTTP 响应
     */
    network::http::response post(const std::string& url,
                                 const std::string& body = "",
                                 const std::string& content_type = "");

    /**
     * @brief 发送 PUT 请求
     */
    network::http::response put(const std::string& url,
                                const std::string& body = "",
                                const std::string& content_type = "");

    /**
     * @brief 发送 DELETE 请求
     */
    network::http::response del(const std::string& url);

    /**
     * @brief 发送 HEAD 请求
     */
    network::http::response head(const std::string& url);

    /**
     * @brief 发送 OPTIONS 请求
     */
    network::http::response options(const std::string& url);

    /**
     * @brief 发送 PATCH 请求
     */
    network::http::response patch(const std::string& url,
                                  const std::string& body = "",
                                  const std::string& content_type = "");

    /**
     * @brief 发送自定义请求
     * @param req HTTP 请求对象
     * @return HTTP 响应
     */
    network::http::response send(const network::http::request& req);

    // ==================== 异步请求方法 ====================

    /**
     * @brief 异步 GET 请求
     * @param url 请求 URL
     * @return 任务令牌（可获取结果）
     */
    auto get_async(const std::string& url)
        -> std::future<network::http::response>;

    /**
     * @brief 异步 POST 请求
     */
    auto post_async(const std::string& url,
                    const std::string& body = "",
                    const std::string& content_type = "")
        -> std::future<network::http::response>;

    /**
     * @brief 异步 PUT 请求
     */
    auto put_async(const std::string& url,
                   const std::string& body = "",
                   const std::string& content_type = "")
        -> std::future<network::http::response>;

    /**
     * @brief 异步 DELETE 请求
     */
    auto del_async(const std::string& url)
        -> std::future<network::http::response>;

    /**
     * @brief 异步发送自定义请求
     */
    auto send_async(const network::http::request& req)
        -> std::future<network::http::response>;

    // ==================== 文件上传 ====================

    /**
     * @brief 上传文件（multipart/form-data）
     * @param url 上传 URL
     * @param file_path 本地文件路径
     * @param field_name 表单字段名
     * @param file_name 文件名（为空则使用本地文件名）
     * @param extra_fields 额外表单字段
     * @param progress 进度回调（可选）
     * @return HTTP 响应
     */
    network::http::response upload(const std::string& url,
                                   const std::string& file_path,
                                   const std::string& field_name = "file",
                                   const std::string& file_name = "",
                                   const network::http::query_params_type& extra_fields = {},
                                   upload_progress_fn progress = nullptr);

    /**
     * @brief 上传内存数据（multipart/form-data）
     */
    network::http::response upload(const std::string& url,
                                   const std::string& file_name,
                                   const uint8_t* data,
                                   size_t length,
                                   const std::string& field_name = "file",
                                   const network::http::query_params_type& extra_fields = {},
                                   upload_progress_fn progress = nullptr);

    // ==================== 文件下载 ====================

    /**
     * @brief 下载文件到本地
     * @param url 下载 URL
     * @param save_path 保存路径
     * @param offset 断点续传偏移量（0 表示从头下载）
     * @param progress 进度回调（可选）
     * @return 下载结果
     */
    download_result download(const std::string& url,
                             const std::string& save_path,
                             int64_t offset = 0,
                             download_progress_fn progress = nullptr);

    // ==================== 配置方法 ====================

    /**
     * @brief 设置鉴权处理器
     */
    void set_auth(std::unique_ptr<network::http::auth_handler> auth);

    /**
     * @brief 设置默认请求头
     */
    void set_default_header(const std::string& key, const std::string& value);

    /**
     * @brief 移除默认请求头
     */
    void remove_default_header(const std::string& key);

    /**
     * @brief 获取当前配置
     */
    const http_client_config& config() const;

    /**
     * @brief 更新配置
     */
    void set_config(const http_client_config& config);

private:
    /**
     * @brief 构建完整 URL（合并 base_url 和相对路径）
     */
    std::string build_full_url(const std::string& url) const;

    /**
     * @brief 构建带默认头的请求
     */
    network::http::request build_request(network::http::method m,
                                         const std::string& url,
                                         const std::string& body = "",
                                         const std::string& content_type = "") const;

    /**
     * @brief 执行请求（含重定向处理）
     */
    network::http::response execute(network::http::request req);

    http_client_config config_;
    network::http::headers_type default_headers_;
    std::unique_ptr<network::http::auth_handler> auth_;
    std::unique_ptr<network::http::http_connection_pool> pool_;

    // 归还连接：keep_alive 关闭时先 close 再 release（is_connected=false 不回池），
    // 防止复用已被服务端关闭的死连接导致 "Failed to send body chunk: connection aborted"
    void release_conn(std::shared_ptr<network::http::http_connection> conn);
};

}