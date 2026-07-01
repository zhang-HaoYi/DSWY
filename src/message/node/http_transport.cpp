/**
 * @file http_transport.cpp
 * @brief 跨进程 HTTP 传输层实现（使用自实现网络库）
 */

#include "message/node/http_transport.h"

#ifdef MYLIB_NODE_ENABLED

#include "message/node/message_base.h"
#include "network/network.hpp"
#include <iostream>

#ifdef MYLIB_HAS_HTTPLIB
#include <httplib.h>
#endif

#pragma warning(disable: 4251)

namespace message::node {

// ============================================================
// 构造/析构
// ============================================================

http_transport::http_transport(const std::string& host, int port)
    : host_(host)
    , port_(port)
{
    network::api::http_server_config config;
    config.host = host;
    config.port = static_cast<uint16_t>(port);
    server_ = std::make_unique<network::api::http_server>(config);
}

http_transport::~http_transport() {
    shutdown();
}

// ============================================================
// transport 接口
// ============================================================

void http_transport::publish(const std::string& topic, const std::string& data) {
    // 分发给本节点的本地订阅者
    std::string key = normalize_name(topic);
    std::vector<std::function<void(const std::string&)>> callbacks;
    {
        std::lock_guard lock(mtx_);
        auto it = local_subscribers_.find(key);
        if (it != local_subscribers_.end()) {
            callbacks = it->second;
        }
    }
    for (auto& cb : callbacks) {
        if (cb) cb(data);
    }
}

void http_transport::subscribe(const std::string& topic,
                               std::function<void(const std::string&)> callback) {
    std::lock_guard lock(mtx_);
    local_subscribers_[normalize_name(topic)].push_back(std::move(callback));
}

void http_transport::subscribe(const std::string& host, int port,
                               const std::string& topic,
                               std::function<void(const std::string&)> callback) {
    subscribe(topic, std::move(callback));
    // TODO: 向远程节点注册订阅关系（通过 Master 或直接 HTTP）
    (void)host;
    (void)port;
}

void http_transport::advertise_service(const std::string& name,
                                       std::function<std::string(const std::string&)> handler) {
    std::lock_guard lock(mtx_);
    services_[normalize_name(name)] = std::move(handler);
}

std::string http_transport::call_service(const std::string& host, int port,
                                         const std::string& service_name,
                                         const std::string& request,
                                         int timeout_ms) {
    // 如果 host:port 是本节点，走本地查找
    if ((host == host_ || host == "127.0.0.1" || host == "localhost") && port == port_) {
        std::function<std::string(const std::string&)> handler;
        {
            std::lock_guard lock(mtx_);
            auto it = services_.find(normalize_name(service_name));
            if (it == services_.end()) return "";
            handler = it->second;
        }
        return handler(request);
    }

    // 跨进程 HTTP 调用
    return call_service_remote(host, port, service_name, request, timeout_ms);
}

void http_transport::start() {
    if (running_) return;

    setup_routes();

    if (!server_->start()) {
        running_ = false;
        return;
    }

    // 获取实际端口（port=0 时自动分配）
    port_ = server_->config().port;

    running_ = true;

    // 在独立线程中等待服务器
    server_thread_ = std::thread([this]() {
        server_->wait();
    });

    // 等待服务器启动就绪
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
}

void http_transport::shutdown() {
    if (!running_) return;
    running_ = false;

    if (server_) {
        server_->stop();
    }

    if (server_thread_.joinable()) {
        server_thread_.join();
    }
}

bool http_transport::is_running() const {
    return running_;
}

const char* http_transport::get_type() const {
    return "http";
}

std::string http_transport::get_host() const {
    return host_;
}

int http_transport::get_port() const {
    return port_;
}

int http_transport::get_actual_port() const {
    return port_;
}

// ============================================================
// 路由注册
// ============================================================

void http_transport::setup_routes() {
    // 健康检查
    server_->get("/health", [](const network::http::request&) {
        network::http::response resp;
        resp.status_code = 200;
        resp.body = R"({"status":"ok"})";
        resp.headers["Content-Type"] = "application/json";
        return resp;
    });

    // 接收远程发布的消息 → 分发给本地订阅者
    server_->post("/msg/", [this](const network::http::request& req) {
        // 从 URL 路径提取 topic
        std::string path = req.url_;
        auto pos = path.find("/msg/");
        std::string topic = (pos != std::string::npos) ? path.substr(pos + 5) : "";

        std::string body = req.body;

        // 复制回调列表（避免持锁时回调）
        std::vector<std::function<void(const std::string&)>> callbacks;
        {
            std::lock_guard lock(mtx_);
            auto it = local_subscribers_.find(topic);
            if (it != local_subscribers_.end()) {
                callbacks = it->second;
            }
        }
        for (auto& cb : callbacks) {
            if (cb) cb(body);
        }

        network::http::response resp;
        resp.status_code = 200;
        resp.body = R"({"ok":true})";
        resp.headers["Content-Type"] = "application/json";
        return resp;
    }, network::api::route_match_type::prefix);

    // 接收远程服务调用 → 调用本地 handler
    server_->post("/svc/", [this](const network::http::request& req) {
        std::string path = req.url_;
        auto pos = path.find("/svc/");
        std::string name = (pos != std::string::npos) ? path.substr(pos + 5) : "";
        // 如果是 /svc/xxx/register，去掉 /register 后缀
        auto reg_pos = name.find("/register");
        if (reg_pos != std::string::npos) {
            name = name.substr(0, reg_pos);
        }
        std::string body = req.body;

        std::function<std::string(const std::string&)> handler;
        {
            std::lock_guard lock(mtx_);
            auto it = services_.find(name);
            if (it == services_.end()) {
                network::http::response resp;
                resp.status_code = 404;
                resp.body = R"({"error":"service not found"})";
                resp.headers["Content-Type"] = "application/json";
                return resp;
            }
            handler = it->second;
        }
        std::string response = handler(body);

        network::http::response resp;
        resp.status_code = 200;
        resp.body = response;
        resp.headers["Content-Type"] = "application/json";
        return resp;
    }, network::api::route_match_type::prefix);

    // 本地订阅者注册远程 topic
    server_->post("/subscribe/", [](const network::http::request&) {
        network::http::response resp;
        resp.status_code = 200;
        resp.body = R"({"ok":true})";
        resp.headers["Content-Type"] = "application/json";
        return resp;
    }, network::api::route_match_type::prefix);
}

// ============================================================
// 远程操作
// ============================================================

bool http_transport::publish_remote(const std::string& host, int port,
                                    const std::string& topic, const std::string& data,
                                    int timeout_ms) {
    // 去除 topic 开头的 '/' 避免路径双斜杠
    std::string clean_topic = topic;
    while (!clean_topic.empty() && clean_topic.front() == '/') {
        clean_topic.erase(clean_topic.begin());
    }
    std::string path = "/msg/" + clean_topic;
    std::string response = http_post(host, port, path, data, timeout_ms);
    return !response.empty();
}

std::string http_transport::call_service_remote(const std::string& host, int port,
                                                const std::string& service_name,
                                                const std::string& request,
                                                int timeout_ms) {
    std::string clean_name = service_name;
    while (!clean_name.empty() && clean_name.front() == '/') {
        clean_name.erase(clean_name.begin());
    }
    std::string path = "/svc/" + clean_name;
    return http_post(host, port, path, request, timeout_ms);
}

bool http_transport::register_service_remote(const std::string& host, int port,
                                             const std::string& service_name,
                                             int timeout_ms) {
    std::string clean_name = service_name;
    while (!clean_name.empty() && clean_name.front() == '/') {
        clean_name.erase(clean_name.begin());
    }
    std::string path = "/svc/" + clean_name + "/register";
    std::string response = http_post(host, port, path, "{}", timeout_ms);
    return !response.empty();
}

// ============================================================
// HTTP 客户端工具
// ============================================================

std::string http_transport::http_post(const std::string& host, int port,
                                      const std::string& path, const std::string& body,
                                      int timeout_ms, int max_retries) {
    for (int attempt = 0; attempt <= max_retries; ++attempt) {
        try {
            network::api::http_client_config config;
            config.base_url = "http://" + host + ":" + std::to_string(port);
            config.connect_timeout_ms = timeout_ms;
            config.read_timeout_ms = timeout_ms;

            network::api::http_client client(config);
            auto resp = client.post(path, body, "application/json");

            std::cout << "[HTTP_POST] " << path << " -> " << resp.status_code << std::endl;

            if (resp.status_code == 200) {
                return resp.body;
            }
        } catch (const std::exception& e) {
            std::cout << "[HTTP_POST] Exception: " << e.what() << std::endl;
        } catch (...) {
            std::cout << "[HTTP_POST] Unknown exception" << std::endl;
        }

        if (attempt < max_retries) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10 * (attempt + 1)));
        }
    }
    return "";
}

} // namespace message::node

#endif // MYLIB_NODE_ENABLED
