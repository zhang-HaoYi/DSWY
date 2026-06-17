/**
 * @file node_master.cpp
 * @brief Master 注册中心实现
 */

#include "message/node/node_master.h"

#ifdef MYLIB_NODE_ENABLED

#include <httplib.h>
#include <nlohmann/json.hpp>
#include <iostream>

namespace message::node {

// ============================================================
// node_master::impl — 内部实现
// ============================================================

struct node_master::impl {
    int port;
    httplib::Server server;
    std::atomic<bool> running{false};
    std::thread server_thread;
    mutable std::mutex mtx;

    std::vector<node_info> nodes;
    std::vector<topic_info> topics;
    std::vector<service_info> services;

    explicit impl(int p) : port(p) {}

    void setup_routes() {
        // ======================== 节点管理 ========================

        // POST /node/register — 节点注册
        server.Post("/node/register", [this](const httplib::Request& req, httplib::Response& res) {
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
                        res.set_content(R"({"ok":true,"action":"updated"})", "application/json");
                        return;
                    }
                }
                nodes.push_back(info);
                res.set_content(R"({"ok":true,"action":"created"})", "application/json");
            } catch (...) {
                res.status = 400;
                res.set_content(R"({"error":"invalid json"})", "application/json");
            }
        });

        // DELETE /node/unregister?name=xxx — 节点注销
        server.Delete("/node/unregister", [this](const httplib::Request& req, httplib::Response& res) {
            std::string name = req.get_param_value("name");
            if (name.empty()) {
                res.status = 400;
                res.set_content(R"({"error":"missing name"})", "application/json");
                return;
            }

            std::lock_guard lock(mtx);
            auto it = std::remove_if(nodes.begin(), nodes.end(),
                [&name](const node_info& n) { return n.name == name; });
            if (it != nodes.end()) {
                nodes.erase(it, nodes.end());
                // 同时移除该节点的 topic 和 service 注册
                auto tt = std::remove_if(topics.begin(), topics.end(),
                    [&name](const topic_info& t) { return t.node_name == name; });
                topics.erase(tt, topics.end());
                auto st = std::remove_if(services.begin(), services.end(),
                    [&name](const service_info& s) { return s.node_name == name; });
                services.erase(st, services.end());
                res.set_content(R"({"ok":true})", "application/json");
            } else {
                res.status = 404;
                res.set_content(R"({"error":"node not found"})", "application/json");
            }
        });

        // GET /node/list — 节点列表
        server.Get("/node/list", [this](const httplib::Request&, httplib::Response& res) {
            std::lock_guard lock(mtx);
            nlohmann::json arr = nlohmann::json::array();
            for (auto& n : nodes) {
                arr.push_back({{"name", n.name}, {"host", n.host}, {"port", n.port}});
            }
            res.set_content(arr.dump(), "application/json");
        });

        // GET /node?name=xxx — 查询单个节点
        server.Get("/node", [this](const httplib::Request& req, httplib::Response& res) {
            std::string name = req.get_param_value("name");
            std::lock_guard lock(mtx);
            for (auto& n : nodes) {
                if (n.name == name) {
                    nlohmann::json j = {{"name", n.name}, {"host", n.host}, {"port", n.port}};
                    res.set_content(j.dump(), "application/json");
                    return;
                }
            }
            res.status = 404;
            res.set_content(R"({"error":"node not found"})", "application/json");
        });

        // ======================== 主题管理 ========================

        // POST /topic/register — 主题注册（发布者注册到某个 topic）
        server.Post("/topic/register", [this](const httplib::Request& req, httplib::Response& res) {
            try {
                auto body = nlohmann::json::parse(req.body);
                topic_info info;
                info.topic = body.value("topic", "");
                info.node_name = body.value("node", "");
                info.node_host = body.value("host", "127.0.0.1");
                info.node_port = body.value("port", 0);

                if (info.topic.empty() || info.node_name.empty()) {
                    res.status = 400;
                    res.set_content(R"({"error":"missing topic or node"})", "application/json");
                    return;
                }

                std::lock_guard lock(mtx);
                topics.push_back(info);
                res.set_content(R"({"ok":true})", "application/json");
            } catch (...) {
                res.status = 400;
                res.set_content(R"({"error":"invalid json"})", "application/json");
            }
        });

        // GET /topic/list — 主题列表
        server.Get("/topic/list", [this](const httplib::Request&, httplib::Response& res) {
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
            res.set_content(arr.dump(), "application/json");
        });

        // GET /topic/nodes?topic=xxx — 查询主题的节点
        server.Get("/topic/nodes", [this](const httplib::Request& req, httplib::Response& res) {
            std::string topic = req.get_param_value("topic");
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
            res.set_content(arr.dump(), "application/json");
        });

        // ======================== 服务管理 ========================

        // POST /service/register — 服务注册
        server.Post("/service/register", [this](const httplib::Request& req, httplib::Response& res) {
            try {
                auto body = nlohmann::json::parse(req.body);
                service_info info;
                info.service = body.value("service", "");
                info.node_name = body.value("node", "");
                info.node_host = body.value("host", "127.0.0.1");
                info.node_port = body.value("port", 0);

                if (info.service.empty() || info.node_name.empty()) {
                    res.status = 400;
                    res.set_content(R"({"error":"missing service or node"})", "application/json");
                    return;
                }

                std::lock_guard lock(mtx);
                services.push_back(info);
                res.set_content(R"({"ok":true})", "application/json");
            } catch (...) {
                res.status = 400;
                res.set_content(R"({"error":"invalid json"})", "application/json");
            }
        });

        // GET /service/list — 服务列表
        server.Get("/service/list", [this](const httplib::Request&, httplib::Response& res) {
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
            res.set_content(arr.dump(), "application/json");
        });

        // GET /service/nodes?service=xxx — 查询服务的提供节点
        server.Get("/service/nodes", [this](const httplib::Request& req, httplib::Response& res) {
            std::string service = req.get_param_value("service");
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
            res.set_content(arr.dump(), "application/json");
        });

        // ======================== 地址解析 ========================

        // GET /resolve?target=xxx&type=topic|service|node — 综合解析
        server.Get("/resolve", [this](const httplib::Request& req, httplib::Response& res) {
            std::string target = req.get_param_value("target");
            std::string type = req.get_param_value("type");

            std::lock_guard lock(mtx);

            if (type == "node" || type.empty()) {
                for (auto& n : nodes) {
                    if (n.name == target) {
                        nlohmann::json j = {{"name", n.name}, {"host", n.host}, {"port", n.port}};
                        res.set_content(j.dump(), "application/json");
                        return;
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
                        res.set_content(j.dump(), "application/json");
                        return;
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
                        res.set_content(j.dump(), "application/json");
                        return;
                    }
                }
            }

            res.status = 404;
            res.set_content(R"({"error":"not found"})", "application/json");
        });

        // ======================== 健康检查 ========================

        server.Get("/health", [](const httplib::Request&, httplib::Response& res) {
            res.set_content(R"({"status":"ok","role":"master"})", "application/json");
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

    // 阻塞监听
    impl_->server.listen("0.0.0.0", impl_->port);
    impl_->running = false;
}

void node_master::spin_async() {
    if (impl_->running) return;
    impl_->running = true;

    // 绑定端口（port 0 = 自动分配）
    if (impl_->port == 0) {
        impl_->port = impl_->server.bind_to_any_port("0.0.0.0");
    } else {
        impl_->server.bind_to_port("0.0.0.0", impl_->port);
    }

    impl_->server_thread = std::thread([this]() {
        std::cout << "[Master] 启动在端口 " << impl_->port << std::endl;
        impl_->server.listen_after_bind();
        impl_->running = false;
    });

    // 等待服务器启动
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
}

void node_master::shutdown() {
    if (!impl_->running) return;
    impl_->running = false;
    impl_->server.stop();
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

#endif // MYLIB_NODE_ENABLED
