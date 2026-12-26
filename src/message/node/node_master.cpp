/**
 * @file node_master.cpp
 * @brief Master 注册中心实现（使用自实现网络库）
 */

#include <debug/debug_config.hpp>
#include "message/node/node_master.h"

#ifdef DSWY_NODE_ENABLED

#include "network/network.hpp"
#include <nlohmann/json.hpp>
#include <iostream>
#include <chrono>
#include <algorithm>

namespace message::node {

// ============================================================
// node_master::impl — 内部实现
// ============================================================

struct node_master::impl {
    /// 订阅者注册条目（仿 ROS：subscriber 向 Master 注册，publisher 查询后扇出）
    struct sub_info {
        std::string topic;
        std::string node_name;
        std::string node_host;
        int node_port = 0;
        int64_t last_seen_ms = 0;  ///< 心跳时间（TTL 过期自动剔除）
    };

    /// 订阅条目 TTL（毫秒）：发布侧每 5s 心跳重发，15s 无心跳视为离线
    static constexpr int64_t kSubTtlMs = 15000;

    int port;
    std::unique_ptr<network::api::http_server> server;
    std::atomic<bool> running{false};
    std::thread server_thread;
    mutable std::mutex mtx;

    std::vector<node_info> nodes;
    std::vector<topic_info> topics;
    std::vector<service_info> services;
    std::vector<sub_info> subs;

    static int64_t now_ms() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
    }

    explicit impl(int p) : port(p) {
        network::api::http_server_config config;
        config.port = static_cast<uint16_t>(port);
        server = std::make_unique<network::api::http_server>(config);
    }

    void setup_routes() {
        // ======================== 节点管理 ========================

        // POST /node/register — 节点注册
        server->post("/node/register", [this](const network::http::request& req) {
            try {
                auto body = nlohmann::json::parse(req.body);
                node_info info;
                info.name = body.value("name", "");
                info.host = body.value("host", "127.0.0.1");
                info.port = body.value("port", 0);

                std::lock_guard lock(mtx);
                // 检查是否已存在（更新）
                for (auto& n : nodes) {
                    if (n.name == info.name) {
                        n.host = info.host;
                        n.port = info.port;
                        network::http::response resp;
                        resp.status_code = 200;
                        resp.body = R"({"ok":true,"action":"updated"})";
                        resp.headers["Content-Type"] = "application/json";
                        return resp;
                    }
                }
                nodes.push_back(info);
                network::http::response resp;
                resp.status_code = 200;
                resp.body = R"({"ok":true,"action":"created"})";
                resp.headers["Content-Type"] = "application/json";
                return resp;
            } catch (...) {
                network::http::response resp;
                resp.status_code = 400;
                resp.body = R"({"error":"invalid json"})";
                resp.headers["Content-Type"] = "application/json";
                return resp;
            }
        });

        // DELETE /node/unregister?name=xxx — 节点注销
        server->del("/node/unregister", [this](const network::http::request& req) {
            // 从 URL 查询参数提取 name
            std::string url = req.url_;
            std::string name;
            auto pos = url.find("name=");
            if (pos != std::string::npos) {
                name = url.substr(pos + 5);
                auto amp = name.find('&');
                if (amp != std::string::npos) name = name.substr(0, amp);
            }

            if (name.empty()) {
                network::http::response resp;
                resp.status_code = 400;
                resp.body = R"({"error":"missing name"})";
                resp.headers["Content-Type"] = "application/json";
                return resp;
            }

            std::lock_guard lock(mtx);
            auto it = std::remove_if(nodes.begin(), nodes.end(),
                [&name](const node_info& n) { return n.name == name; });
            if (it != nodes.end()) {
                nodes.erase(it, nodes.end());
                // 同时移除该节点的 topic、service 和 subscription 注册
                auto tt = std::remove_if(topics.begin(), topics.end(),
                    [&name](const topic_info& t) { return t.node_name == name; });
                topics.erase(tt, topics.end());
                auto st = std::remove_if(services.begin(), services.end(),
                    [&name](const service_info& s) { return s.node_name == name; });
                services.erase(st, services.end());
                auto stt = std::remove_if(subs.begin(), subs.end(),
                    [&name](const sub_info& s) { return s.node_name == name; });
                subs.erase(stt, subs.end());
                network::http::response resp;
                resp.status_code = 200;
                resp.body = R"({"ok":true})";
                resp.headers["Content-Type"] = "application/json";
                return resp;
            } else {
                network::http::response resp;
                resp.status_code = 404;
                resp.body = R"({"error":"node not found"})";
                resp.headers["Content-Type"] = "application/json";
                return resp;
            }
        });

        // GET /node/list — 节点列表
        server->get("/node/list", [this](const network::http::request&) {
            std::lock_guard lock(mtx);
            nlohmann::json arr = nlohmann::json::array();
            for (auto& n : nodes) {
                arr.push_back({{"name", n.name}, {"host", n.host}, {"port", n.port}});
            }
            network::http::response resp;
            resp.status_code = 200;
            resp.body = arr.dump();
            resp.headers["Content-Type"] = "application/json";
            return resp;
        });

        // GET /node?name=xxx — 查询单个节点
        server->get("/node", [this](const network::http::request& req) {
            std::string url = req.url_;
            std::string name;
            auto pos = url.find("name=");
            if (pos != std::string::npos) {
                name = url.substr(pos + 5);
                auto amp = name.find('&');
                if (amp != std::string::npos) name = name.substr(0, amp);
            }

            std::lock_guard lock(mtx);
            for (auto& n : nodes) {
                if (n.name == name) {
                    nlohmann::json j = {{"name", n.name}, {"host", n.host}, {"port", n.port}};
                    network::http::response resp;
                    resp.status_code = 200;
                    resp.body = j.dump();
                    resp.headers["Content-Type"] = "application/json";
                    return resp;
                }
            }
            network::http::response resp;
            resp.status_code = 404;
            resp.body = R"({"error":"node not found"})";
            resp.headers["Content-Type"] = "application/json";
            return resp;
        });

        // ======================== 主题管理 ========================

        // POST /topic/register — 主题注册（发布者注册到某个 topic）
        server->post("/topic/register", [this](const network::http::request& req) {
            try {
                auto body = nlohmann::json::parse(req.body);
                topic_info info;
                info.topic = body.value("topic", "");
                info.node_name = body.value("node", "");
                info.node_host = body.value("host", "127.0.0.1");
                info.node_port = body.value("port", 0);

                if (info.topic.empty() || info.node_name.empty()) {
                    network::http::response resp;
                    resp.status_code = 400;
                    resp.body = R"({"error":"missing topic or node"})";
                    resp.headers["Content-Type"] = "application/json";
                    return resp;
                }

                std::lock_guard lock(mtx);
                topics.push_back(info);
                network::http::response resp;
                resp.status_code = 200;
                resp.body = R"({"ok":true})";
                resp.headers["Content-Type"] = "application/json";
                return resp;
            } catch (...) {
                network::http::response resp;
                resp.status_code = 400;
                resp.body = R"({"error":"invalid json"})";
                resp.headers["Content-Type"] = "application/json";
                return resp;
            }
        });

        // GET /topic/list — 主题列表
        server->get("/topic/list", [this](const network::http::request&) {
            std::lock_guard lock(mtx);
            nlohmann::json arr = nlohmann::json::array();
            for (auto& t : topics) {
                arr.push_back({
                    {"topic", t.topic},
                    {"node", t.node_name},
                    {"host", t.node_host},
                    {"port", t.node_port}
                });
            }
            network::http::response resp;
            resp.status_code = 200;
            resp.body = arr.dump();
            resp.headers["Content-Type"] = "application/json";
            return resp;
        });

        // GET /topic/nodes?topic=xxx — 查询主题的节点
        server->get("/topic/nodes", [this](const network::http::request& req) {
            std::string url = req.url_;
            std::string topic;
            auto pos = url.find("topic=");
            if (pos != std::string::npos) {
                topic = url.substr(pos + 6);
                auto amp = topic.find('&');
                if (amp != std::string::npos) topic = topic.substr(0, amp);
            }

            std::lock_guard lock(mtx);
            nlohmann::json arr = nlohmann::json::array();
            for (auto& t : topics) {
                if (topic.empty() || t.topic == topic) {
                    arr.push_back({
                        {"topic", t.topic},
                        {"node", t.node_name},
                        {"host", t.node_host},
                        {"port", t.node_port}
                    });
                }
            }
            network::http::response resp;
            resp.status_code = 200;
            resp.body = arr.dump();
            resp.headers["Content-Type"] = "application/json";
            return resp;
        });

        // ======================== 订阅者管理（仿 ROS subscriber 注册） ========================

        // POST /sub/register — 订阅注册（按 node+topic upsert + 刷新心跳）
        server->post("/sub/register", [this](const network::http::request& req) {
            try {
                auto body = nlohmann::json::parse(req.body);
                sub_info info;
                info.topic = body.value("topic", "");
                info.node_name = body.value("node", "");
                info.node_host = body.value("host", "127.0.0.1");
                info.node_port = body.value("port", 0);
                info.last_seen_ms = impl::now_ms();

                if (info.topic.empty() || info.node_name.empty()) {
                    network::http::response resp;
                    resp.status_code = 400;
                    resp.body = R"({"error":"missing topic or node"})";
                    resp.headers["Content-Type"] = "application/json";
                    return resp;
                }

                std::lock_guard lock(mtx);
                for (auto& s : subs) {
                    if (s.topic == info.topic && s.node_name == info.node_name) {
                        s.node_host = info.node_host;
                        s.node_port = info.node_port;
                        s.last_seen_ms = info.last_seen_ms;
                        network::http::response resp;
                        resp.status_code = 200;
                        resp.body = R"({"ok":true,"action":"updated"})";
                        resp.headers["Content-Type"] = "application/json";
                        return resp;
                    }
                }
                subs.push_back(info);
                network::http::response resp;
                resp.status_code = 200;
                resp.body = R"({"ok":true,"action":"created"})";
                resp.headers["Content-Type"] = "application/json";
                return resp;
            } catch (...) {
                network::http::response resp;
                resp.status_code = 400;
                resp.body = R"({"error":"invalid json"})";
                resp.headers["Content-Type"] = "application/json";
                return resp;
            }
        });

        // GET /sub/list?topic=xxx — 查询订阅者（TTL 内有效；空 topic 返回全部）
        server->get("/sub/list", [this](const network::http::request& req) {
            std::string url = req.url_;
            std::string topic;
            auto pos = url.find("topic=");
            if (pos != std::string::npos) {
                topic = url.substr(pos + 6);
                auto amp = topic.find('&');
                if (amp != std::string::npos) topic = topic.substr(0, amp);
            }

            std::lock_guard lock(mtx);
            int64_t now = impl::now_ms();
            nlohmann::json arr = nlohmann::json::array();
            for (auto& s : subs) {
                if (now - s.last_seen_ms > kSubTtlMs) continue;  // 心跳过期
                if (topic.empty() || s.topic == topic) {
                    arr.push_back({
                        {"topic", s.topic},
                        {"node", s.node_name},
                        {"host", s.node_host},
                        {"port", s.node_port}
                    });
                }
            }
            network::http::response resp;
            resp.status_code = 200;
            resp.body = arr.dump();
            resp.headers["Content-Type"] = "application/json";
            return resp;
        });

        // DELETE /sub/unregister?topic=xxx&node=yyy — 取消订阅注册
        server->del("/sub/unregister", [this](const network::http::request& req) {
            std::string url = req.url_;
            std::string topic, node;
            auto tpos = url.find("topic=");
            if (tpos != std::string::npos) {
                topic = url.substr(tpos + 6);
                auto amp = topic.find('&');
                if (amp != std::string::npos) topic = topic.substr(0, amp);
            }
            auto npos = url.find("node=");
            if (npos != std::string::npos) {
                node = url.substr(npos + 5);
                auto amp = node.find('&');
                if (amp != std::string::npos) node = node.substr(0, amp);
            }

            std::lock_guard lock(mtx);
            auto it = std::remove_if(subs.begin(), subs.end(),
                [&](const sub_info& s) {
                    return s.topic == topic && s.node_name == node;
                });
            bool removed = it != subs.end();
            subs.erase(it, subs.end());

            network::http::response resp;
            resp.status_code = removed ? 200 : 404;
            resp.body = removed ? R"({"ok":true})" : R"({"error":"not found"})";
            resp.headers["Content-Type"] = "application/json";
            return resp;
        });

        // ======================== 服务管理 ========================

        // POST /service/register — 服务注册
        server->post("/service/register", [this](const network::http::request& req) {
            try {
                auto body = nlohmann::json::parse(req.body);
                service_info info;
                info.service = body.value("service", "");
                info.node_name = body.value("node", "");
                info.node_host = body.value("host", "127.0.0.1");
                info.node_port = body.value("port", 0);

                if (info.service.empty() || info.node_name.empty()) {
                    network::http::response resp;
                    resp.status_code = 400;
                    resp.body = R"({"error":"missing service or node"})";
                    resp.headers["Content-Type"] = "application/json";
                    return resp;
                }

                std::lock_guard lock(mtx);
                services.push_back(info);
                network::http::response resp;
                resp.status_code = 200;
                resp.body = R"({"ok":true})";
                resp.headers["Content-Type"] = "application/json";
                return resp;
            } catch (...) {
                network::http::response resp;
                resp.status_code = 400;
                resp.body = R"({"error":"invalid json"})";
                resp.headers["Content-Type"] = "application/json";
                return resp;
            }
        });

        // GET /service/list — 服务列表
        server->get("/service/list", [this](const network::http::request&) {
            std::lock_guard lock(mtx);
            nlohmann::json arr = nlohmann::json::array();
            for (auto& s : services) {
                arr.push_back({
                    {"service", s.service},
                    {"node", s.node_name},
                    {"host", s.node_host},
                    {"port", s.node_port}
                });
            }
            network::http::response resp;
            resp.status_code = 200;
            resp.body = arr.dump();
            resp.headers["Content-Type"] = "application/json";
            return resp;
        });

        // GET /service/nodes?service=xxx — 查询服务的提供节点
        server->get("/service/nodes", [this](const network::http::request& req) {
            std::string url = req.url_;
            std::string service;
            auto pos = url.find("service=");
            if (pos != std::string::npos) {
                service = url.substr(pos + 8);
                auto amp = service.find('&');
                if (amp != std::string::npos) service = service.substr(0, amp);
            }

            std::lock_guard lock(mtx);
            nlohmann::json arr = nlohmann::json::array();
            for (auto& s : services) {
                if (service.empty() || s.service == service) {
                    arr.push_back({
                        {"service", s.service},
                        {"node", s.node_name},
                        {"host", s.node_host},
                        {"port", s.node_port}
                    });
                }
            }
            network::http::response resp;
            resp.status_code = 200;
            resp.body = arr.dump();
            resp.headers["Content-Type"] = "application/json";
            return resp;
        });

        // ======================== 地址解析 ========================

        // GET /resolve?target=xxx&type=topic|service|node — 综合解析
        server->get("/resolve", [this](const network::http::request& req) {
            std::string url = req.url_;
            std::string target, type;

            auto pos = url.find("target=");
            if (pos != std::string::npos) {
                target = url.substr(pos + 7);
                auto amp = target.find('&');
                if (amp != std::string::npos) target = target.substr(0, amp);
            }

            pos = url.find("type=");
            if (pos != std::string::npos) {
                type = url.substr(pos + 5);
                auto amp = type.find('&');
                if (amp != std::string::npos) type = type.substr(0, amp);
            }

            std::lock_guard lock(mtx);

            if (type == "node" || type.empty()) {
                for (auto& n : nodes) {
                    if (n.name == target) {
                        nlohmann::json j = {{"name", n.name}, {"host", n.host}, {"port", n.port}};
                        network::http::response resp;
                        resp.status_code = 200;
                        resp.body = j.dump();
                        resp.headers["Content-Type"] = "application/json";
                        return resp;
                    }
                }
            }

            if (type == "topic" || type.empty()) {
                for (auto& t : topics) {
                    if (t.topic == target) {
                        nlohmann::json j = {
                            {"topic", t.topic},
                            {"node", t.node_name},
                            {"host", t.node_host},
                            {"port", t.node_port}
                        };
                        network::http::response resp;
                        resp.status_code = 200;
                        resp.body = j.dump();
                        resp.headers["Content-Type"] = "application/json";
                        return resp;
                    }
                }
            }

            if (type == "service" || type.empty()) {
                for (auto& s : services) {
                    if (s.service == target) {
                        nlohmann::json j = {
                            {"service", s.service},
                            {"node", s.node_name},
                            {"host", s.node_host},
                            {"port", s.node_port}
                        };
                        network::http::response resp;
                        resp.status_code = 200;
                        resp.body = j.dump();
                        resp.headers["Content-Type"] = "application/json";
                        return resp;
                    }
                }
            }

            network::http::response resp;
            resp.status_code = 404;
            resp.body = R"({"error":"not found"})";
            resp.headers["Content-Type"] = "application/json";
            return resp;
        });

        // ======================== 健康检查 ========================

        server->get("/health", [](const network::http::request&) {
            network::http::response resp;
            resp.status_code = 200;
            resp.body = R"({"status":"ok","role":"master"})";
            resp.headers["Content-Type"] = "application/json";
            return resp;
        });
    }
};

// ============================================================
// 公有接口
// ============================================================

node_master::node_master()
    : impl_(std::make_unique<impl>(11311))
{}

node_master::~node_master() {
    shutdown();
}

std::shared_ptr<node_master> node_master::create(int port) {
    auto m = std::shared_ptr<node_master>(new node_master());
    m->impl_->port = port;
    m->impl_->setup_routes();
    return m;
}

void node_master::spin() {
    if (impl_->running) return;
    impl_->running = true;

    std::cout << "[Master] 启动在端口 " << impl_->port << std::endl;

    impl_->server->start();
    impl_->server->wait();
    impl_->running = false;
}

void node_master::spin_async() {
    if (impl_->running) return;
    impl_->running = true;

    impl_->server->start();

    // 更新实际端口（port=0 时自动分配）
    impl_->port = impl_->server->config().port;

    impl_->server_thread = std::thread([this]() {
        std::cout << "[Master] 启动在端口 " << impl_->port << std::endl;
        impl_->server->wait();
        impl_->running = false;
    });

    // 等待服务器启动
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
}

void node_master::shutdown() {
    if (!impl_->running) return;
    impl_->running = false;
    impl_->server->stop();
    if (impl_->server_thread.joinable()) {
        impl_->server_thread.join();
    }
}

bool node_master::is_running() const {
    return impl_->running;
}

int node_master::get_port() const {
    return impl_->port;
}

// ======================== 查询接口 ========================

std::vector<node_master::node_info> node_master::get_nodes() const {
    std::lock_guard lock(impl_->mtx);
    return impl_->nodes;
}

std::vector<node_master::topic_info> node_master::get_topics() const {
    std::lock_guard lock(impl_->mtx);
    return impl_->topics;
}

std::vector<node_master::service_info> node_master::get_services() const {
    std::lock_guard lock(impl_->mtx);
    return impl_->services;
}

std::optional<node_master::node_info>
node_master::find_topic_publisher(const std::string& topic) const {
    std::lock_guard lock(impl_->mtx);
    for (auto& t : impl_->topics) {
        if (t.topic == topic) {
            return node_info{t.node_name, t.node_host, t.node_port};
        }
    }
    return std::nullopt;
}

std::optional<node_master::node_info>
node_master::find_service_provider(const std::string& service) const {
    std::lock_guard lock(impl_->mtx);
    for (auto& s : impl_->services) {
        if (s.service == service) {
            return node_info{s.node_name, s.node_host, s.node_port};
        }
    }
    return std::nullopt;
}

std::optional<node_master::node_info>
node_master::find_node(const std::string& name) const {
    std::lock_guard lock(impl_->mtx);
    for (auto& n : impl_->nodes) {
        if (n.name == name) {
            return n;
        }
    }
    return std::nullopt;
}

} // namespace message::node

#endif // DSWY_NODE_ENABLED
