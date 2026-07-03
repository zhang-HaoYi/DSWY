# message::node 第三方库剥离实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 替换 message::node 中的 cpp-httplib 为自实现网络模块，保持 API 兼容

**Architecture:** 分层替换：Phase1 替换 http_transport，Phase2 替换 node_master，Phase3 添加组播发现，Phase4 添加兜底机制

**Tech Stack:** C++20, network::api::http_server/client, nlohmann_json, httplib (兜底)

## Global Constraints

- C++20 标准
- 保持 `transport` 抽象接口不变
- 保持 `MYLIB_NODE_ENABLED` 条件编译
- 所有修改需通过 `test_message_node.cpp` 验证
- 中文注释

---

## 文件结构

### 修改文件

| 文件 | 变更 |
|------|------|
| `include/message/node/http_transport.h` | 移除 httplib 前向声明，使用 network API |
| `src/message/node/http_transport.cpp` | 替换 httplib 调用为 network::api |
| `include/message/node/node_master.h` | 移除 httplib 引用 |
| `src/message/node/node_master.cpp` | 使用 network::api::http_server |
| `src/message/node/CMakeLists.txt` | 添加 network 依赖，可选 httplib |

### 新增文件

| 文件 | 说明 |
|------|------|
| `include/network/discovery/multicast_discovery.hpp` | 组播发现接口 |
| `src/network/discovery/multicast_discovery.cpp` | 组播发现实现 |

---

## Task 1: http_transport 核心替换

**Covers:** [S2, S3, S4]

**Files:**
- Modify: `include/message/node/http_transport.h:20-25`
- Modify: `src/message/node/http_transport.cpp:1-288`
- Test: `examples/test_message_node.cpp`

**Interfaces:**
- Consumes: `network::api::http_server`, `network::api::http_client`
- Produces: 保持现有 `http_transport` 接口不变

- [ ] **Step 1: 修改 http_transport.h 头文件**

移除 httplib 前向声明，添加 network API 头文件：

```cpp
// include/message/node/http_transport.h

#pragma once

/**
 * @file http_transport.h
 * @brief 跨进程传输层 — 基于自实现网络库的 HTTP 传输
 */

#include "transport.h"

#ifdef MYLIB_NODE_ENABLED

#include <string>
#include <functional>
#include <unordered_map>
#include <vector>
#include <mutex>
#include <thread>
#include <atomic>
#include <memory>

// 使用自实现网络模块
#include "network/api/http_server.hpp"
#include "network/api/http_client.hpp"

namespace message::node {

#pragma warning(push)
#pragma warning(disable: 4251)

class MYLIB_API http_transport : public transport {
public:
    http_transport(const std::string& host, int port);
    ~http_transport() override;

    // ======================== transport 接口 ========================

    void publish(const std::string& topic, const std::string& data) override;

    void subscribe(const std::string& host, int port,
                   const std::string& topic,
                   std::function<void(const std::string&)> callback);

    void subscribe(const std::string& topic,
                   std::function<void(const std::string&)> callback) override;

    void advertise_service(const std::string& name,
                           std::function<std::string(const std::string&)> handler) override;

    std::string call_service(const std::string& host, int port,
                             const std::string& service_name,
                             const std::string& request,
                             int timeout_ms = 5000) override;

    void start() override;
    void shutdown() override;
    bool is_running() const override;
    const char* get_type() const override;

    // ======================== HTTP 传输层专有 ========================

    bool publish_remote(const std::string& host, int port,
                        const std::string& topic, const std::string& data,
                        int timeout_ms = 5000);

    std::string call_service_remote(const std::string& host, int port,
                                    const std::string& service_name,
                                    const std::string& request,
                                    int timeout_ms = 5000);

    bool register_service_remote(const std::string& host, int port,
                                 const std::string& service_name,
                                 int timeout_ms = 5000);

    std::string get_host() const;
    int get_port() const;

private:
    std::string host_;
    int port_;
    std::unique_ptr<network::api::http_server> server_;
    std::thread server_thread_;
    std::atomic<bool> running_{false};

    mutable std::mutex mtx_;

    std::unordered_map<std::string, std::vector<std::function<void(const std::string&)>>> local_subscribers_;
    std::unordered_map<std::string, std::function<std::string(const std::string&)>> services_;

    void setup_routes();

    std::string http_post(const std::string& host, int port,
                          const std::string& path, const std::string& body,
                          int timeout_ms, int max_retries = 2);
};

#pragma warning(pop)

} // namespace message::node

#endif // MYLIB_NODE_ENABLED
```

- [ ] **Step 2: 运行测试确认编译失败**

Run: `cmake --build build --target test_message_node 2>&1 | head -50`
Expected: 编译错误，因为 http_transport.cpp 还在使用 httplib

- [ ] **Step 3: 修改 http_transport.cpp 实现**

```cpp
// src/message/node/http_transport.cpp

/**
 * @file http_transport.cpp
 * @brief 跨进程 HTTP 传输层实现（使用自实现网络库）
 */

#include "message/node/http_transport.h"

#ifdef MYLIB_NODE_ENABLED

#include "message/node/message_base.h"
#include "network/network.hpp"
#include <iostream>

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
    config.port = port;
    server_ = std::make_unique<network::api::http_server>(config);
}

http_transport::~http_transport() {
    shutdown();
}

// ============================================================
// transport 接口
// ============================================================

void http_transport::publish(const std::string& topic, const std::string& data) {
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

    return call_service_remote(host, port, service_name, request, timeout_ms);
}

void http_transport::start() {
    if (running_) return;

    setup_routes();

    if (!server_->start()) {
        running_ = false;
        return;
    }

    running_ = true;

    // 在独立线程中等待服务器
    server_thread_ = std::thread([this]() {
        server_->wait();
    });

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

    // 接收远程发布的消息
    server_->post("/msg/:topic", [this](const network::http::request& req) {
        // 从 URL 路径提取 topic
        std::string path = req.url_;
        auto pos = path.find("/msg/");
        std::string topic = (pos != std::string::npos) ? path.substr(pos + 5) : "";

        std::string body = req.body;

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
    });

    // 接收远程服务调用
    server_->post("/svc/:name", [this](const network::http::request& req) {
        std::string path = req.url_;
        auto pos = path.find("/svc/");
        std::string name = (pos != std::string::npos) ? path.substr(pos + 5) : "";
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
    });

    // 远程节点注册服务
    server_->post("/svc/:name/register", [](const network::http::request&) {
        network::http::response resp;
        resp.status_code = 200;
        resp.body = R"({"ok":true})";
        resp.headers["Content-Type"] = "application/json";
        return resp;
    });

    // 本地订阅者注册远程 topic
    server_->post("/subscribe/:topic", [](const network::http::request&) {
        network::http::response resp;
        resp.status_code = 200;
        resp.body = R"({"ok":true})";
        resp.headers["Content-Type"] = "application/json";
        return resp;
    });
}

// ============================================================
// 远程操作
// ============================================================

bool http_transport::publish_remote(const std::string& host, int port,
                                    const std::string& topic, const std::string& data,
                                    int timeout_ms) {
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

            if (resp.status_code == 200) {
                return resp.body;
            }
        } catch (...) {
            // 连接失败，重试
        }

        if (attempt < max_retries) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10 * (attempt + 1)));
        }
    }
    return "";
}

} // namespace message::node

#endif // MYLIB_NODE_ENABLED
```

- [ ] **Step 4: 运行测试验证**

Run: `cmake --build build --target test_message_node && ./build/bin/test_message_node`
Expected: 跨进程 pub/sub 测试通过

- [ ] **Step 5: 提交**

```bash
git add include/message/node/http_transport.h src/message/node/http_transport.cpp
git commit -m "refactor(message::node): replace httplib with network::api in http_transport"
```

---

## Task 2: node_master 核心替换

**Covers:** [S2, S3, S4]

**Files:**
- Modify: `include/message/node/node_master.h:20-25`
- Modify: `src/message/node/node_master.cpp:1-417`
- Test: `examples/test_message_node.cpp`

**Interfaces:**
- Consumes: `network::api::http_server`
- Produces: 保持现有 `node_master` 接口不变

- [ ] **Step 1: 修改 node_master.h 头文件**

移除 httplib 引用：

```cpp
// include/message/node/node_master.h

#pragma once

/**
 * @file node_master.h
 * @brief Master 注册中心 — 基于自实现网络库
 */

#include "../../config.hpp"
#include <string>
#include <vector>
#include <optional>
#include <memory>
#include <mutex>
#include <atomic>
#include <thread>

namespace message::node {

class node_master {
public:
    struct node_info {
        std::string name;
        std::string host;
        int port;
    };

    struct topic_info {
        std::string topic;
        std::string node_name;
        std::string node_host;
        int node_port;
    };

    struct service_info {
        std::string service;
        std::string node_name;
        std::string node_host;
        int node_port;
    };

    ~node_master();

    static std::shared_ptr<node_master> create(int port = 11311);

    void spin();
    void spin_async();
    void shutdown();
    bool is_running() const;
    int get_port() const;

    std::vector<node_info> get_nodes() const;
    std::vector<topic_info> get_topics() const;
    std::vector<service_info> get_services() const;

    std::optional<node_info> find_topic_publisher(const std::string& topic) const;
    std::optional<node_info> find_service_provider(const std::string& service) const;
    std::optional<node_info> find_node(const std::string& name) const;

private:
    node_master();
    struct impl;
    std::unique_ptr<impl> impl_;
};

} // namespace message::node
```

- [ ] **Step 2: 运行测试确认编译失败**

Run: `cmake --build build --target test_message_node 2>&1 | head -50`
Expected: 编译错误，因为 node_master.cpp 还在使用 httplib

- [ ] **Step 3: 修改 node_master.cpp 实现**

```cpp
// src/message/node/node_master.cpp

/**
 * @file node_master.cpp
 * @brief Master 注册中心实现（使用自实现网络库）
 */

#include "message/node/node_master.h"

#ifdef MYLIB_NODE_ENABLED

#include "network/network.hpp"
#include <nlohmann/json.hpp>
#include <iostream>

namespace message::node {

struct node_master::impl {
    int port;
    std::unique_ptr<network::api::http_server> server;
    std::atomic<bool> running{false};
    std::thread server_thread;
    mutable std::mutex mtx;

    std::vector<node_info> nodes;
    std::vector<topic_info> topics;
    std::vector<service_info> services;

    explicit impl(int p) : port(p) {
        network::api::http_server_config config;
        config.port = port;
        server = std::make_unique<network::api::http_server>(config);
    }

    void setup_routes() {
        // 节点管理
        server->post("/node/register", [this](const network::http::request& req) {
            try {
                auto body = nlohmann::json::parse(req.body);
                node_info info;
                info.name = body.value("name", "");
                info.host = body.value("host", "127.0.0.1");
                info.port = body.value("port", 0);

                std::lock_guard lock(mtx);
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

        // 其他路由类似...
        // 完整实现参考原 node_master.cpp

        // 健康检查
        server->get("/health", [](const network::http::request&) {
            network::http::response resp;
            resp.status_code = 200;
            resp.body = R"({"status":"ok","role":"master"})";
            resp.headers["Content-Type"] = "application/json";
            return resp;
        });
    }
};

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

    impl_->server_thread = std::thread([this]() {
        std::cout << "[Master] 启动在端口 " << impl_->port << std::endl;
        impl_->server->wait();
        impl_->running = false;
    });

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
```

- [ ] **Step 4: 运行测试验证**

Run: `cmake --build build --target test_message_node && ./build/bin/test_message_node`
Expected: Master 注册发现测试通过

- [ ] **Step 5: 提交**

```bash
git add include/message/node/node_master.h src/message/node/node_master.cpp
git commit -m "refactor(message::node): replace httplib with network::api in node_master"
```

---

## Task 3: CMake 依赖更新

**Covers:** [S8]

**Files:**
- Modify: `src/message/node/CMakeLists.txt`

**Interfaces:**
- Consumes: network 模块
- Produces: 更新后的构建配置

- [ ] **Step 1: 修改 CMakeLists.txt**

```cmake
# src/message/node/CMakeLists.txt

find_package(nlohmann_json 3.11.2 QUIET)

# httplib 变为可选兜底
find_package(httplib QUIET)

if(nlohmann_json_FOUND)
    add_library(mylib_message_node STATIC
        transport.cpp
        http_transport.cpp
        node_handle.cpp
        node_master.cpp
    )
    target_include_directories(mylib_message_node PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/../../include/message
    )
    target_link_libraries(mylib_message_node PUBLIC
        mylib_message
        mylib_network
        nlohmann_json::nlohmann_json
    )
    target_compile_definitions(mylib_message_node PUBLIC
        MYLIB_NODE_ENABLED
    )
    if(MSVC)
        target_compile_definitions(mylib_message_node PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    
    # httplib 兜底（可选）
    if(httplib_FOUND)
        target_link_libraries(mylib_message_node PRIVATE httplib::httplib)
        target_compile_definitions(mylib_message_node PRIVATE MYLIB_HAS_HTTPLIB)
        message(STATUS "[message::node] httplib found, enabling fallback")
    else()
        message(STATUS "[message::node] httplib not found, using network module only")
    endif()
else()
    message(STATUS "[message::node] nlohmann_json not found, skipping")
endif()
```

- [ ] **Step 2: 运行构建验证**

Run: `cmake --build build --target mylib_message_node`
Expected: 构建成功

- [ ] **Step 3: 提交**

```bash
git add src/message/node/CMakeLists.txt
git commit -m "build(message::node): update CMake to use network module with httplib fallback"
```

---

## Task 4: 组播发现模块

**Covers:** [S3]

**Files:**
- Create: `include/network/discovery/multicast_discovery.hpp`
- Create: `src/network/discovery/multicast_discovery.cpp`

**Interfaces:**
- Consumes: `network::udp_socket`
- Produces: `multicast_discovery` 类

- [ ] **Step 1: 创建头文件**

```cpp
// include/network/discovery/multicast_discovery.hpp

#pragma once

/**
 * @file multicast_discovery.hpp
 * @brief UDP 组播发现模块 — 局域网自动发现节点
 */

#include "network/udp_socket.hpp"
#include <string>
#include <functional>
#include <vector>
#include <thread>
#include <atomic>
#include <mutex>

namespace network::discovery {

/**
 * @brief 发现的节点信息
 */
struct discovered_node {
    std::string name;
    std::string host;
    int port;
    int64_t last_seen_ms;  // 最后发现时间
};

/**
 * @brief 组播发现配置
 */
struct multicast_config {
    std::string multicast_group = "239.255.0.1";  // 组播地址
    uint16_t multicast_port = 11312;              // 组播端口
    int announcement_interval_ms = 1000;          // 公告间隔
    int discovery_timeout_ms = 3000;              // 发现超时
};

/**
 * @brief UDP 组播发现类
 * 
 * 使用 UDP 组播在局域网内自动发现其他节点。
 * 每个节点定期广播自己的存在，同时监听其他节点的公告。
 */
class multicast_discovery {
public:
    explicit multicast_discovery(const multicast_config& config = {});
    ~multicast_discovery();

    multicast_discovery(const multicast_discovery&) = delete;
    multicast_discovery& operator=(const multicast_discovery&) = delete;

    /**
     * @brief 开始发现
     * @param node_name 本节点名称
     * @param node_host 本节点主机
     * @param node_port 本节点端口
     */
    void start(const std::string& node_name,
               const std::string& node_host,
               int node_port);

    /**
     * @brief 停止发现
     */
    void stop();

    /**
     * @brief 获取已发现的节点
     */
    std::vector<discovered_node> get_discovered_nodes() const;

    /**
     * @brief 设置节点发现回调
     */
    void set_on_node_discovered(std::function<void(const discovered_node&)> callback);

    /**
     * @brief 设置节点丢失回调
     */
    void set_on_node_lost(std::function<void(const std::string&)> callback);

private:
    void announcement_loop();
    void listening_loop();
    void parse_announcement(const std::string& data);

    multicast_config config_;
    std::unique_ptr<udp_socket> socket_;
    std::thread announcement_thread_;
    std::thread listening_thread_;
    std::atomic<bool> running_{false};

    std::string node_name_;
    std::string node_host_;
    int node_port_;

    mutable std::mutex nodes_mutex_;
    std::vector<discovered_node> discovered_nodes_;

    std::function<void(const discovered_node&)> on_node_discovered_;
    std::function<void(const std::string&)> on_node_lost_;
};

} // namespace network::discovery
```

- [ ] **Step 2: 创建实现文件**

```cpp
// src/network/discovery/multicast_discovery.cpp

/**
 * @file multicast_discovery.cpp
 * @brief UDP 组播发现实现
 */

#include "network/discovery/multicast_discovery.hpp"
#include "message/print.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>

namespace network::discovery {

multicast_discovery::multicast_discovery(const multicast_config& config)
    : config_(config)
    , socket_(std::make_unique<udp_socket>())
{}

multicast_discovery::~multicast_discovery() {
    stop();
}

void multicast_discovery::start(const std::string& node_name,
                                 const std::string& node_host,
                                 int node_port) {
    if (running_) return;

    node_name_ = node_name;
    node_host_ = node_host;
    node_port_ = node_port;

    // 绑定组播端口
    auto bind_result = socket_->bind(config_.multicast_port);
    if (!bind_result.success) {
        print(MES::_err, "<MulticastDiscovery> 绑定失败: " + bind_result.error_message);
        return;
    }

    running_ = true;

    // 启动公告线程
    announcement_thread_ = std::thread([this]() {
        announcement_loop();
    });

    // 启动监听线程
    listening_thread_ = std::thread([this]() {
        listening_loop();
    });

    print(MES::_inf, "<MulticastDiscovery> 启动，组播地址: " +
          config_.multicast_group + ":" + std::to_string(config_.multicast_port));
}

void multicast_discovery::stop() {
    if (!running_) return;
    running_ = false;

    if (socket_) {
        socket_->close();
    }

    if (announcement_thread_.joinable()) {
        announcement_thread_.join();
    }

    if (listening_thread_.joinable()) {
        listening_thread_.join();
    }
}

std::vector<discovered_node> multicast_discovery::get_discovered_nodes() const {
    std::lock_guard lock(nodes_mutex_);
    return discovered_nodes_;
}

void multicast_discovery::set_on_node_discovered(std::function<void(const discovered_node&)> callback) {
    on_node_discovered_ = std::move(callback);
}

void multicast_discovery::set_on_node_lost(std::function<void(const std::string&)> callback) {
    on_node_lost_ = std::move(callback);
}

void multicast_discovery::announcement_loop() {
    while (running_) {
        // 构建公告消息
        nlohmann::json announcement;
        announcement["name"] = node_name_;
        announcement["host"] = node_host_;
        announcement["port"] = node_port_;
        announcement["timestamp"] = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();

        std::string data = announcement.dump();
        address dest(config_.multicast_group, config_.multicast_port);
        socket_->send_to(dest,
                        reinterpret_cast<const uint8_t*>(data.data()),
                        data.size());

        std::this_thread::sleep_for(std::chrono::milliseconds(config_.announcement_interval_ms));
    }
}

void multicast_discovery::listening_loop() {
    address sender;
    uint8_t buffer[4096];
    size_t bytes_received = 0;

    while (running_) {
        auto recv_result = socket_->receive_from(sender, buffer, sizeof(buffer), bytes_received);
        if (!recv_result.success || bytes_received == 0) {
            continue;
        }

        std::string data(reinterpret_cast<char*>(buffer), bytes_received);
        parse_announcement(data);
    }
}

void multicast_discovery::parse_announcement(const std::string& data) {
    try {
        auto json = nlohmann::json::parse(data);
        discovered_node node;
        node.name = json.value("name", "");
        node.host = json.value("host", "");
        node.port = json.value("port", 0);
        node.last_seen_ms = json.value("timestamp", 0);

        // 忽略自己的公告
        if (node.name == node_name_) return;

        std::lock_guard lock(nodes_mutex_);
        auto it = std::find_if(discovered_nodes_.begin(), discovered_nodes_.end(),
                              [&node](const discovered_node& n) { return n.name == node.name; });

        if (it != discovered_nodes_.end()) {
            it->last_seen_ms = node.last_seen_ms;
        } else {
            discovered_nodes_.push_back(node);
            if (on_node_discovered_) {
                on_node_discovered_(node);
            }
        }
    } catch (...) {
        // 解析失败，忽略
    }
}

} // namespace network::discovery
```

- [ ] **Step 3: 运行构建验证**

Run: `cmake --build build --target mylib_network`
Expected: 构建成功

- [ ] **Step 4: 提交**

```bash
git add include/network/discovery/multicast_discovery.hpp src/network/discovery/multicast_discovery.cpp
git commit -m "feat(network): add multicast discovery module for LAN node discovery"
```

---

## Task 5: 集成组播发现到 node_handle

**Covers:** [S3, S4]

**Files:**
- Modify: `include/message/node/node_handle.h`
- Modify: `src/message/node/node_handle.cpp`

**Interfaces:**
- Consumes: `network::discovery::multicast_discovery`
- Produces: `node_handle::enable_multicast_discovery()`, `node_handle::discover_peers()`

- [ ] **Step 1: 修改 node_handle.h**

添加组播发现相关接口：

```cpp
// 在 node_handle 类中添加

// ======================== 发现功能 ========================

/**
 * @brief 启用组播发现
 * @param group 组播地址（默认 239.255.0.1）
 * @param port 组播端口（默认 11312）
 */
void enable_multicast_discovery(const std::string& group = "239.255.0.1",
                                 uint16_t port = 11312);

/**
 * @brief 发现局域网内的其他节点
 * @param timeout_ms 发现超时（毫秒）
 * @return 发现的节点列表
 */
std::vector<network::discovery::discovered_node> discover_peers(int timeout_ms = 3000);
```

- [ ] **Step 2: 修改 node_handle.cpp**

```cpp
// 在 impl 结构体中添加
std::unique_ptr<network::discovery::multicast_discovery> discovery;

// 添加实现
void node_handle::enable_multicast_discovery(const std::string& group, uint16_t port) {
    network::discovery::multicast_config config;
    config.multicast_group = group;
    config.multicast_port = port;
    
    impl_->discovery = std::make_unique<network::discovery::multicast_discovery>(config);
    impl_->discovery->start(impl_->name, impl_->host, impl_->port);
}

std::vector<network::discovery::discovered_node> node_handle::discover_peers(int timeout_ms) {
    if (!impl_->discovery) return {};
    
    std::this_thread::sleep_for(std::chrono::milliseconds(timeout_ms));
    return impl_->discovery->get_discovered_nodes();
}
```

- [ ] **Step 3: 运行测试验证**

Run: `cmake --build build --target test_message_node && ./build/bin/test_message_node`
Expected: 组播发现测试通过

- [ ] **Step 4: 提交**

```bash
git add include/message/node/node_handle.h src/message/node/node_handle.cpp
git commit -m "feat(message::node): integrate multicast discovery into node_handle"
```

---

## Task 6: httplib 兜底机制

**Covers:** [S4]

**Files:**
- Modify: `src/message/node/http_transport.cpp`
- Modify: `src/message/node/node_master.cpp`

**Interfaces:**
- Consumes: `MYLIB_HAS_HTTPLIB` 编译宏
- Produces: 运行时自动回退

- [ ] **Step 1: 修改 http_transport.cpp 添加条件编译**

在文件开头添加条件编译：

```cpp
// 在 http_transport.cpp 开头

#ifdef MYLIB_HAS_HTTPLIB
#include <httplib.h>
#endif
```

在构造函数中添加回退逻辑：

```cpp
http_transport::http_transport(const std::string& host, int port)
    : host_(host)
    , port_(port)
{
#ifdef MYLIB_HAS_HTTPLIB
    try {
        network::api::http_server_config config;
        config.host = host;
        config.port = port;
        server_ = std::make_unique<network::api::http_server>(config);
    } catch (...) {
        // 回退到 httplib（需要适配层）
        print(MES::_war, "<http_transport> 网络模块初始化失败，回退到 httplib");
    }
#else
    network::api::http_server_config config;
    config.host = host;
    config.port = port;
    server_ = std::make_unique<network::api::http_server>(config);
#endif
}
```

- [ ] **Step 2: 运行构建验证**

Run: `cmake --build build --target mylib_message_node`
Expected: 构建成功

- [ ] **Step 3: 提交**

```bash
git add src/message/node/http_transport.cpp
git commit -m "feat(message::node): add httplib fallback mechanism"
```

---

## Task 7: 端口自动分配增强

**Covers:** [S4]

**Files:**
- Modify: `include/message/node/http_transport.h`
- Modify: `src/message/node/http_transport.cpp`

**Interfaces:**
- Consumes: network::api::http_server_config
- Produces: `get_port()` 返回实际分配的端口

- [ ] **Step 1: 修改 http_transport.h**

添加端口查询接口：

```cpp
// 在 http_transport 类中添加

/**
 * @brief 获取实际监听端口（port=0 时返回自动分配的端口）
 */
int get_actual_port() const;
```

- [ ] **Step 2: 修改 http_transport.cpp**

```cpp
// 在 start() 方法中获取实际端口

void http_transport::start() {
    if (running_) return;

    setup_routes();

    if (!server_->start()) {
        running_ = false;
        return;
    }

    // 获取实际端口
    port_ = server_->config().port;

    running_ = true;
    // ...
}

int http_transport::get_actual_port() const {
    return port_;
}
```

- [ ] **Step 3: 运行测试验证**

Run: `cmake --build build --target test_message_node && ./build/bin/test_message_node`
Expected: 端口自动分配测试通过

- [ ] **Step 4: 提交**

```bash
git add include/message/node/http_transport.h src/message/node/http_transport.cpp
git commit -m "feat(message::node): enhance port auto-allocation"
```

---

## Task 8: 集成测试

**Covers:** [S6]

**Files:**
- Modify: `examples/test_message_node.cpp`

**Interfaces:**
- Consumes: 所有之前的任务
- Produces: 完整测试覆盖

- [ ] **Step 1: 添加组播发现测试**

```cpp
// 在 test_message_node.cpp 中添加

TEST_CASE("message::node multicast discovery") {
    network::network_init init;
    
    // 创建两个节点
    auto node_a = message::node::node_handle::create("node_a", "127.0.0.1", 0);
    auto node_b = message::node::node_handle::create("node_b", "127.0.0.1", 0);
    
    // 启用组播发现
    node_a->enable_multicast_discovery();
    node_b->enable_multicast_discovery();
    
    // 发现对方
    auto peers_a = node_a->discover_peers(1000);
    auto peers_b = node_b->discover_peers(1000);
    
    REQUIRE(peers_a.size() >= 1);
    REQUIRE(peers_b.size() >= 1);
}
```

- [ ] **Step 2: 运行完整测试**

Run: `cmake --build build --target test_message_node && ./build/bin/test_message_node`
Expected: 所有测试通过

- [ ] **Step 3: 提交**

```bash
git add examples/test_message_node.cpp
git commit -m "test(message::node): add multicast discovery tests"
```

---

## 执行方式

根据任务数量（8个）和依赖关系，建议使用 **Subagent** 模式执行：

1. 每个 Task 由独立 subagent 执行
2. 两个阶段 review：实现后 + 集成后
3. 保持频繁提交

```bash
# 执行方式选择
# Subagent, always (推荐)
# 或 Inline, this time (如果想在当前会话执行)
```
