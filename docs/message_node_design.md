# message::node 节点通信子模块设计文档

## 1. 概述

仿照 ROS 通信架构，基于 cpp-httplib 实现跨进程/线程的节点通信子模块，集成于 `message` 模块内部。

### 设计目标

- **跨线程通信**：同进程内通过回调 + 队列直连，零网络开销
- **跨进程通信**：通过 HTTP (httplib) 实现进程间消息传递
- **ROS 风格 API**：Node / Topic / Service / Master 四大核心概念
- **条件编译**：无 httplib 时仅编译基础 message，有 httplib 时编译 node 子模块

### 技术决策

| 项 | 决策 |
|---|---|
| 序列化 | nlohmann_json（与项目已有依赖一致） |
| 注册中心 | 需要，中心化 Master 节点 |
| 命名空间 | `message::node` |
| 构建方式 | message 模块内部条件编译（方案A） |
| 传输层 | intra_process（同进程直连）+ http_transport（跨进程 httplib） |
| C++ 标准 | C++20（与项目一致） |
| 平台 | Windows / Linux（与项目一致） |

## 2. 架构设计

```
┌──────────────────────────────────────────────────┐
│                  应用层 (用户代码)                  │
│  node->advertise / node->subscribe / node->call   │
└──────────────────┬───────────────────────────────┘
                   │
┌──────────────────▼───────────────────────────────┐
│              node_handle (节点句柄)                │
│  管理该节点的所有 publisher/subscriber/service    │
└──────────────────┬───────────────────────────────┘
                   │
┌──────────┬───────▼────────┬──────────────────────┐
│ Topic    │ Service        │ Master                │
│ 发布订阅  │ 请求响应        │ 节点注册发现           │
└──────────┴────────┬───────┴──────────────────────┘
                   │
┌──────────────────▼───────────────────────────────┐
│           transport (传输层抽象)                   │
│  ┌──────────────┐  ┌─────────────────────────┐   │
│  │ intra_process │  │ http_transport          │   │
│  │ 同进程直连     │  │ 跨进程 httplib::Client  │   │
│  │ (回调+队列)   │  │ + httplib::Server       │   │
│  └──────────────┘  └─────────────────────────┘   │
└──────────────────────────────────────────────────┘
```

## 3. ROS 概念映射

| ROS 概念 | 我们的实现 | 说明 |
|---------|-----------|------|
| **Node** | `node_handle` | 通信端点，管理 pub/sub/service |
| **Topic** | `publisher<T>` / `subscriber<T>` | 发布/订阅模式 |
| **Service** | `service_server<T>` / `service_client<T>` | 请求/响应 RPC |
| **Master** | `node_master` | 节点注册发现中心 |
| **Publisher** | `publisher_handle` | 向 topic 发送消息 |
| **Subscriber** | `subscriber_handle` | 从 topic 接收消息 |

## 4. 传输层双模式

### 4.1 同进程传输 (intra_process_transport)

线程间通过回调函数 + 无锁队列通信，零序列化开销：

- `publish()` 遍历回调列表，同步或异步投递到 `thread_pool`
- `call_service()` 直接调用 handler 函数
- 适用于同进程内的多线程场景

### 4.2 跨进程传输 (http_transport)

每个节点启动 `httplib::Server`，其他节点通过 `httplib::Client` 发送 HTTP 请求：

#### HTTP 路由

| 方法 | 路径 | 说明 |
|------|------|------|
| `POST` | `/msg/{topic}` | 发布消息到 topic |
| `POST` | `/svc/{name}` | 调用服务 |
| `POST` | `/svc/{name}/register` | 注册服务端 |
| `DELETE` | `/svc/{name}/unregister` | 注销服务端 |
| `GET` | `/health` | 健康检查 |

#### Master REST API

| 方法 | 路径 | 说明 |
|------|------|------|
| `POST` | `/node/register` | 节点注册 `{name, host, port}` |
| `DELETE` | `/node/unregister?name=xxx` | 节点注销 |
| `GET` | `/node/list` | 节点列表 |
| `POST` | `/topic/register` | 发布者注册 `{node, topic}` |
| `GET` | `/topic/list` | 主题列表 |
| `GET` | `/topic/nodes?topic=xxx` | 查询主题的订阅/发布节点 |
| `POST` | `/service/register` | 服务注册 `{node, service}` |
| `GET` | `/service/list` | 服务列表 |
| `GET` | `/service/nodes?service=xxx` | 查询服务的提供节点 |
| `GET` | `/resolve?topic=xxx&type=topic` | 解析地址 |

## 5. 文件结构

```
include/message/node/
├── message_base.h              # 消息基类 (JSON 序列化)
├── transport.h                 # 传输层抽象接口
├── intra_process_transport.h   # 同进程：回调+队列
├── http_transport.h            # 跨进程：httplib
├── publisher.h                 # 发布者（模板）
├── subscriber.h                # 订阅者（模板）
├── service_server.h            # 服务端（模板）
├── service_client.h            # 服务客户端（模板）
├── node_handle.h               # 节点句柄（核心入口）
├── node_master.h               # Master 注册中心
└── network_module.h            # 统一 include 入口

src/message/node/
├── transport.cpp               # transport 工厂 + intra_process 实现
├── http_transport.cpp          # httplib HTTP 传输实现
├── node_handle.cpp             # 节点句柄核心逻辑
├── node_master.cpp             # Master REST API
└── CMakeLists.txt              # 条件编译配置

examples/
└── test_message_node.cpp       # 单元测试 + 功能演示
```

## 6. 核心 API

### 6.1 消息基类

```cpp
namespace message::node {

struct message_base {
    std::string topic;          // 主题名
    std::string type;           // 类型标识
    nlohmann::json payload;     // 负载数据

    std::string serialize() const;
    static message_base deserialize(const std::string& raw);
};

} // namespace message::node
```

### 6.2 传输层抽象

```cpp
namespace message::node {

class transport {
public:
    virtual ~transport() = default;

    // Topic 操作
    virtual void publish(const std::string& topic, const std::string& data) = 0;
    virtual void subscribe(const std::string& topic,
                           std::function<void(const std::string&)> callback) = 0;

    // Service 操作
    virtual void advertise_service(const std::string& name,
                                   std::function<std::string(const std::string&)> handler) = 0;
    virtual std::string call_service(const std::string& host, int port,
                                     const std::string& service_name,
                                     const std::string& request,
                                     int timeout_ms = 5000) = 0;

    // 生命周期
    virtual void start() = 0;
    virtual void shutdown() = 0;
};

} // namespace message::node
```

### 6.3 发布者 / 订阅者

```cpp
template<typename MsgT = nlohmann::json>
class publisher {
    std::string topic_;
    std::shared_ptr<transport> transport_;
    size_t queue_size_;
public:
    publisher(std::string topic, std::shared_ptr<transport> t, size_t qs);
    void publish(const MsgT& msg);
    std::string get_topic() const;
};

template<typename MsgT = nlohmann::json>
class subscriber {
    std::string topic_;
    std::shared_ptr<transport> transport_;
    std::function<void(const MsgT&)> callback_;
public:
    subscriber(std::string topic, std::shared_ptr<transport> t);
    void set_callback(std::function<void(const MsgT&)> cb);
    void subscribe();
    void unsubscribe();
};
```

### 6.4 服务端 / 服务客户端

```cpp
template<typename ReqT = nlohmann::json, typename RespT = nlohmann::json>
class service_server {
    std::string name_;
    std::shared_ptr<transport> transport_;
    std::function<RespT(const ReqT&)> handler_;
public:
    service_server(std::string name, std::shared_ptr<transport> t);
    void set_handler(std::function<RespT(const ReqT&)> h);
    void advertise();
};

template<typename ReqT = nlohmann::json, typename RespT = nlohmann::json>
class service_client {
    std::string name_;
    std::string target_host_;
    int target_port_;
    std::shared_ptr<transport> transport_;
public:
    service_client(std::string name, std::string host, int port, std::shared_ptr<transport> t);
    std::optional<RespT> call(const ReqT& req, int timeout_ms = 5000);
    bool is_available() const;
};
```

### 6.5 节点句柄

```cpp
class node_handle {
    std::string name_;
    std::string host_;
    int port_;
    std::shared_ptr<transport> transport_;
    std::string master_host_;
    int master_port_ = -1;

public:
    // 工厂方法
    static std::shared_ptr<node_handle> create(const std::string& name);
    static std::shared_ptr<node_handle> create(
        const std::string& name, const std::string& host, int port);

    // 发布/订阅
    template<typename MsgT = nlohmann::json>
    publisher<MsgT> advertise(const std::string& topic, size_t queue_size = 10);

    template<typename MsgT = nlohmann::json>
    subscriber<MsgT> subscribe(const std::string& topic,
                               std::function<void(const MsgT&)> callback);

    // 服务
    template<typename ReqT = nlohmann::json, typename RespT = nlohmann::json>
    service_server<ReqT, RespT> advertise_service(
        const std::string& service_name,
        std::function<RespT(const ReqT&)> handler);

    template<typename ReqT = nlohmann::json, typename RespT = nlohmann::json>
    service_client<ReqT, RespT> create_service_client(
        const std::string& service_name,
        const std::string& target_host, int target_port);

    // Master 连接
    void connect_master(const std::string& host, int port);

    // 生命周期
    void spin();       // 阻塞事件循环
    void spin_once();  // 处理一轮事件
    void shutdown();

    // 查询
    std::string get_name() const;
    std::string get_host() const;
    int get_port() const;
};

} // namespace message::node
```

### 6.6 Master 注册中心

```cpp
class node_master {
    int port_;
    httplib::Server server_;
    std::mutex mtx_;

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

    std::vector<node_info> nodes_;
    std::vector<topic_info> topics_;
    std::vector<service_info> services_;

public:
    static std::shared_ptr<node_master> create(int port = 11311);
    void spin();      // 阻塞运行 HTTP 服务
    void shutdown();

    // 查询
    std::vector<node_info> get_nodes() const;
    std::vector<topic_info> get_topics() const;
    std::vector<service_info> get_services() const;
    std::optional<node_info> find_topic_publisher(const std::string& topic) const;
    std::vector<node_info> find_topic_subscribers(const std::string& topic) const;
};

} // namespace message::node
```

## 7. 使用示例

### 7.1 同进程线程间通信

```cpp
#include "message/node/network_module.h"

auto node = message::node::node_handle::create("sensor_node");

// 发布者
auto pub = node->advertise<nlohmann::json>("/camera/image", 10);

// 订阅者
auto sub = node->subscribe<nlohmann::json>("/camera/image",
    [](const nlohmann::json& msg) {
        std::cout << "收到: " << msg.dump() << std::endl;
    });

// 在另一线程发布
std::thread([&]() {
    pub.publish({{"frame", 42}});
}).detach();

node->spin();
```

### 7.2 跨进程通信

```cpp
// Master
auto master = message::node::node_master::create(11311);
std::thread([&]() { master->spin(); }).detach();

// 节点 A — 启动 HTTP 服务
auto node_a = message::node::node_handle::create("camera", "0.0.0.0", 8081);
node_a->connect_master("127.0.0.1", 11311);
auto pub = node_a->advertise<nlohmann::json>("/camera/image");

// 节点 B — 连接到节点 A
auto node_b = message::node::node_handle::create("detector", "0.0.0.0", 8082);
node_b->connect_master("127.0.0.1", 11311);
auto sub = node_b->subscribe<nlohmann::json>("/camera/image",
    [](const nlohmann::json& msg) { /* HTTP 接收 */ });
```

### 7.3 服务调用

```cpp
// 服务端
auto server_node = message::node::node_handle::create("server", "0.0.0.0", 8081);
auto svc = server_node->advertise_service<nlohmann::json, nlohmann::json>(
    "/get_detection", [](const nlohmann::json& req) -> nlohmann::json {
        return {{"detections", {{"class", "cat"}, {"conf", 0.95}}}};
    });

// 服务客户端
auto client_node = message::node::node_handle::create("client");
auto client = client_node->create_service_client<nlohmann::json, nlohmann::json>(
    "/get_detection", "127.0.0.1", 8081);
auto result = client.call({{"image_id", 1}});
if (result) {
    std::cout << result->dump() << std::endl;
}
```

## 8. CMake 构建配置

### 8.1 src/message/node/CMakeLists.txt

```cmake
find_package(httplib QUIET)
find_package(nlohmann_json 3.11.2 QUIET)

if(httplib_FOUND AND nlohmann_json_FOUND)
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
        httplib::httplib
        nlohmann_json::nlohmann_json
    )
    target_compile_definitions(mylib_message_node PUBLIC
        MYLIB_NODE_ENABLED
    )
    if(MSVC)
        target_compile_definitions(mylib_message_node PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
else()
    message(STATUS "[message::node] httplib or nlohmann_json not found, skipping")
endif()
```

### 8.2 src/message/CMakeLists.txt 修改

```cmake
add_subdirectory(node)
```

## 9. 实施阶段

| Phase | 内容 | 文件 |
|-------|------|------|
| **1** | message_base + transport 接口 + intra_process_transport | `message_base.h`, `transport.h`, `intra_process_transport.h`, `transport.cpp` |
| **2** | http_transport (httplib 封装) | `http_transport.h`, `http_transport.cpp` |
| **3** | publisher + subscriber | `publisher.h`, `subscriber.h` |
| **4** | service_server + service_client | `service_server.h`, `service_client.h` |
| **5** | node_handle 核心 | `node_handle.h`, `node_handle.cpp` |
| **6** | node_master 注册中心 | `node_master.h`, `node_master.cpp` |
| **7** | CMake 集成 + 统一入口 | `network_module.h`, `CMakeLists.txt` |
| **8** | 单元测试 + 功能演示 | `test_message_node.cpp` |

## 10. 测试计划

1. **intra_process 基本流程** — 同进程 pub/sub 直连，验证回调触发
2. **intra_process 服务** — 同进程 service 调用，验证请求/响应
3. **http_transport 基本流程** — 两个进程间 pub/sub
4. **http_transport 服务** — 两个进程间 service 调用
5. **Master 注册发现** — 节点注册 → Master 查询 → 发现对方节点地址
6. **Master 主题路由** — Node A 发布，Node B 通过 Master 查询后订阅
7. **混合模式** — 同进程订阅 + 跨进程发布同时工作
8. **生命周期** — spin/shutdown 优雅关闭，无资源泄漏
