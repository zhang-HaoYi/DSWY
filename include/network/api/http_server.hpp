/**
 * @file http_server.hpp
 * @brief HTTP 服务器类
 *
 * 提供轻量级 HTTP 服务器功能：
 * - 绑定地址和端口，启动/停止服务
 * - 路径路由（精确匹配、前缀匹配）
 * - 请求处理器注册
 * - 错误处理（404、500）
 * - 流式响应（chunked / SSE，附加 API）
 * - 优雅关闭
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#include "network/core/http_request.hpp"
#include "network/core/http_response.hpp"
#include "network/core/http_parser.hpp"
#include "network/tcp_server.hpp"
#include <string>
#include <vector>
#include <map>
#include <functional>
#include <memory>
#include <mutex>
#include <atomic>
#include <regex>
#include <thread>
#include <unordered_set>
#include <optional>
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
 * @brief HTTP 请求处理器类型
 * @param req 原始 HTTP 请求
 * @return HTTP 响应
 */
using http_handler_fn = std::function<network::http::response(const network::http::request& req)>;

/**
 * @brief 错误处理器类型
 * @param req 原始 HTTP 请求
 * @param status_code 错误状态码
 * @param message 错误消息
 * @return HTTP 响应
 */
using error_handler_fn = std::function<network::http::response(const network::http::request& req,
                                                                int status_code,
                                                                const std::string& message)>;

/**
 * @brief 流式分块写出器
 *
 * 由服务器在调用流式处理器时构造；每次 write 生成一个 HTTP chunked 分帧。
 * 处理器返回后服务器自动写出结束分帧（0\r\n\r\n）。
 */
class DSWY_API stream_writer {
public:
    stream_writer(const stream_writer&) = delete;
    stream_writer& operator=(const stream_writer&) = delete;

    /**
     * @brief 写出一个 chunked 分帧
     * @return 是否写出成功
     */
    bool write(const char* data, size_t length);

    /**
     * @brief 写出一个字符串分帧
     */
    bool write(const std::string& chunk);

    /**
     * @brief 写出是否已失败（断开或底层发送失败）
     */
    bool fail() const;

    /**
     * @brief 写出 chunked 结束分帧（幂等，重复调用不会重复写出）
     */
    bool finish();

    /**
     * @brief 是否已写出结束分帧
     */
    bool is_finished() const;

private:
    friend class http_server;
    explicit stream_writer(network::handle_type client);

    network::handle_type client_;
    bool failed_ = false;
    bool finished_ = false;
};

/**
 * @brief 流式处理器类型
 * @param req 原始 HTTP 请求
 * @param writer 分块写出器
 */
using stream_handler_fn = std::function<void(const network::http::request& req,
                                              stream_writer& writer)>;

/**
 * @brief 流式响应配置
 */
struct DSWY_API stream_response {
    int status_code = 200;
    std::string reason_phrase;
    std::string content_type = "text/event-stream";
    network::http::headers_type headers;
    stream_handler_fn handler;
};

/**
 * @brief 路由匹配类型
 */
enum class route_match_type : uint8_t {
    exact,      ///< 精确匹配
    prefix,     ///< 前缀匹配
    regex       ///< 正则匹配
};

/**
 * @brief 路由条目
 */
struct DSWY_API route_entry {
    std::string pattern;                    ///< 匹配模式
    route_match_type match_type;            ///< 匹配类型
    network::http::method method;           ///< HTTP 方法（get 表示任意方法）
    http_handler_fn handler;                ///< 处理器
};

/**
 * @brief 流式路由条目
 */
struct DSWY_API route_stream_entry {
    std::string pattern;
    route_match_type match_type;
    network::http::method method;
    stream_response response;
};

/**
 * @brief HTTP 服务器配置
 */
struct DSWY_API http_server_config {
    std::string host = "0.0.0.0";   ///< 绑定地址
    uint16_t port = 8080;           ///< 监听端口
    int backlog = 128;              ///< 等待队列长度
    uint32_t max_request_size = 10 * 1024 * 1024;  ///< 最大请求体大小（10MB）
    std::string server_name = "MyLib-HTTP/1.0";    ///< Server 名称
};

/**
 * @brief 轻量级 HTTP 服务器
 */
class DSWY_API http_server {
public:
    /**
     * @brief 构造函数
     * @param config 服务器配置
     */
    explicit http_server(const http_server_config& config = {});

    ~http_server();

    http_server(const http_server&) = delete;
    http_server& operator=(const http_server&) = delete;
    http_server(http_server&&) = delete;
    http_server& operator=(http_server&&) = delete;

    // ==================== 路由注册 ====================

    /**
     * @brief 注册 GET 路由
     * @param path 路径模式
     * @param handler 处理器
     * @param match_type 匹配类型
     */
    void get(const std::string& path, http_handler_fn handler,
             route_match_type match_type = route_match_type::exact);

    /**
     * @brief 注册 POST 路由
     */
    void post(const std::string& path, http_handler_fn handler,
              route_match_type match_type = route_match_type::exact);

    /**
     * @brief 注册 PUT 路由
     */
    void put(const std::string& path, http_handler_fn handler,
             route_match_type match_type = route_match_type::exact);

    /**
     * @brief 注册 DELETE 路由
     */
    void del(const std::string& path, http_handler_fn handler,
             route_match_type match_type = route_match_type::exact);

    /**
     * @brief 注册任意方法路由
     */
    void route(const std::string& path, network::http::method method,
               http_handler_fn handler,
               route_match_type match_type = route_match_type::exact);

    /**
     * @brief 注册流式 GET 路由（附加 API，不影响普通路由）
     */
    void stream_get(const std::string& path, stream_response response,
                    route_match_type match_type = route_match_type::exact);

    /**
     * @brief 注册流式任意方法路由（附加 API）
     */
    void stream_route(const std::string& path, network::http::method method,
                      stream_response response,
                      route_match_type match_type = route_match_type::exact);

    /**
     * @brief 注册中间件（所有路由前执行）
     */
    void use(http_handler_fn middleware);

    // ==================== 错误处理 ====================

    /**
     * @brief 设置自定义错误处理器
     */
    void set_error_handler(error_handler_fn handler);

    // ==================== 服务器控制 ====================

    /**
     * @brief 启动服务器（非阻塞）
     * @return 是否成功
     */
    bool start();

    /**
     * @brief 停止服务器（优雅关闭）
     */
    void stop();

    /**
     * @brief 等待服务器停止
     */
    void wait();

    /**
     * @brief 检查服务器是否正在运行
     */
    bool is_running() const;

    /**
     * @brief 获取配置
     */
    const http_server_config& config() const;

    /**
     * @brief 获取活跃连接数
     */
    size_t active_connections() const;

private:
    /**
     * @brief 处理原始 TCP 数据
     */
    void handle_raw_data(network::handle_type client, const uint8_t* data, size_t length);

    /**
     * @brief 客户端断开时清理其缓冲区
     */
    void handle_client_disconnected(network::handle_type client);

    /**
     * @brief 解析并处理 HTTP 请求
     */
    network::http::response handle_request(const network::http::request& req);

    /**
     * @brief 路由匹配（仅用 path 部分，剥离 query string）
     */
    http_handler_fn find_handler(const network::http::request& req) const;

    /**
     * @brief 流式路由匹配
     */
    std::optional<stream_response> find_stream_handler(const network::http::request& req) const;

    /**
     * @brief 启动流式响应（在专用线程写出）
     */
    bool handle_stream(network::handle_type client, const network::http::request& req,
                       bool keep_alive);

    /**
     * @brief 构建 404 响应
     */
    network::http::response make_404(const network::http::request& req) const;

    /**
     * @brief 构建 500 响应
     */
    network::http::response make_500(const network::http::request& req, const std::string& error) const;

    /**
     * @brief 构建标准响应
     */
    network::http::response make_response(int status_code,
                                          const std::string& body,
                                          const std::string& content_type = "text/plain") const;

    /**
     * @brief 判断请求是否希望保持连接（Keep-Alive）
     *
     * HTTP/1.1 默认 keep-alive，除非显式 Connection: close；
     * HTTP/1.0 默认 close，除非显式 Connection: keep-alive。
     */
    static bool should_keep_alive(const network::http::request& req);

    /**
     * @brief 序列化响应并通过 socket 发送
     * @param keep_alive 是否在响应头中声明 keep-alive
     */
    void send_response(network::handle_type client,
                       const network::http::response& resp,
                       bool keep_alive) const;

    http_server_config config_;
    std::unique_ptr<network::tcp_server> tcp_server_;
    std::vector<route_entry> routes_;
    std::vector<route_stream_entry> stream_routes_;
    std::vector<http_handler_fn> middlewares_;
    error_handler_fn error_handler_;
    std::atomic<bool> running_{ false };
    mutable std::mutex route_mutex_;

    // 每个客户端的接收缓冲区，用于流式解析 HTTP 请求
    std::map<network::handle_type, std::string> client_buffers_;
    std::mutex buffers_mutex_;

    // 流式写出状态（shared_ptr 让写出线程不持有 this，stop() 超时后可安全 detach）
    std::shared_ptr<std::unordered_set<network::handle_type>> streaming_clients_;
    std::shared_ptr<std::mutex> stream_clients_mutex_;
    struct stream_task {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done;
    };
    std::vector<stream_task> stream_tasks_;
    std::mutex stream_tasks_mutex_;
};

}