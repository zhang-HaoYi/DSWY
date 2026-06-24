# Node 通信子系统 API

## 概述

Node 子系统提供进程内/进程间的消息通信框架，包括发布-订阅模式和 RPC 服务模式。核心概念：

| 概念 | 类比 | 说明 |
|------|------|------|
| **节点 (node)** | 进程中的组件实例 | 每个节点有唯一名称，一个进程可包含多个节点 |
| **主题 (topic)** | 消息通道 | 发布者向主题发布消息，订阅者从主题接收 |
| **消息 (message)** | 数据类型 | 任何可序列化的 C++ 类型 |
| **服务 (service)** | RPC 端点 | `request → handler → response` 同步调用 |
| **传输 (transport)** | 通信渠道 | 进程内（共享内存）或 HTTP（跨机器） |

---

## 1. message_base — 消息基类

**文件**: `include/message/node/message_base.h`  
**命名空间**: `message::node`

### 职责

在类型安全的用户 API 和字节流传输层之间提供类型擦除桥接：

```
用户侧 T 类型 ──→ message_base ──→ 序列化字节流 ──→ transport
```

### 核心接口

```cpp
class message_base {
public:
    virtual ~message_base() = default;

    // 序列化 — 将消息转为字节流
    virtual std::vector<std::byte> serialize() const = 0;

    // 反序列化 — 从字节流重建消息
    [[nodiscard]] static std::unique_ptr<message_base>
        deserialize(std::string_view type_name,
                    std::span<const std::byte> data);

    // 类型信息
    virtual std::string_view type_name() const noexcept = 0;

    // 克隆
    virtual std::unique_ptr<message_base> clone() const = 0;
};

// 类型化包装器 — CRTP 模板消除重复代码
template <typename T>
class typed_message : public message_base {
public:
    explicit typed_message(const T& value) : value_(value) {}

    std::vector<std::byte> serialize() const override {
        return detail::serialize_to_bytes(value_);  // 使用 nlohmann_json
    }

    std::string_view type_name() const noexcept override {
        return typeid(T).name();  // 或编译期哈希
    }

    std::unique_ptr<message_base> clone() const override {
        return std::make_unique<typed_message<T>>(value_);
    }

    const T& value() const { return value_; }
    T&       value()       { return value_; }

private:
    T value_;
};
```

### 消息序列化

默认使用 `nlohmann_json` 序列化，支持所有可 JSON 序列化的类型：

```cpp
// 内置类型
message::println("{}", typed_message<int>(42).serialize());   // → [52, ...]

// 用户 POD 结构体
struct Point { float x, y; };
// 需要 NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE 或 to_json/from_json
```

---

## 2. transport — 传输层抽象

**文件**: `include/message/node/transport.h`  
**命名空间**: `message::node`

### 抽象接口

```cpp
class transport {
public:
    virtual ~transport() = default;

    // 连接管理
    virtual bool connect(std::string_view endpoint) = 0;
    virtual void disconnect() = 0;
    virtual bool is_connected() const = 0;

    // 发送
    virtual void send(std::string_view topic,
                      std::span<const std::byte> data) = 0;

    // 接收（非阻塞轮询）
    virtual std::optional<std::vector<std::byte>>
        try_receive(std::string_view topic) = 0;

    // 接收（阻塞等待，可设置超时）
    virtual std::optional<std::vector<std::byte>>
        wait_receive(std::string_view topic,
                     std::chrono::milliseconds timeout) = 0;

    // 工厂
    static std::shared_ptr<transport>
        create(std::string_view type,  // "intra_process" | "http"
               std::string_view endpoint);
};
```

### 2.1 intra_process_transport

**文件**: `include/message/node/intra_process_transport.h`

进程内传输使用共享内存 + 条件变量，延迟在微秒级，适用于同进程多节点通信。

```cpp
class intra_process_transport : public transport {
public:
    bool connect(std::string_view endpoint) override;
    void disconnect() override;

    void send(std::string_view topic,
              std::span<const std::byte> data) override;

    std::optional<std::vector<std::byte>>
        try_receive(std::string_view topic) override;

    std::optional<std::vector<std::byte>>
        wait_receive(std::string_view topic,
                     std::chrono::milliseconds timeout) override;

private:
    // 使用 named_mutex + named_condition_variable + shared_memory
    // 或简单的 std::map<std::string, std::queue<bytes>> + 条件变量
    std::shared_ptr<detail::intra_process_channel> channel_;
};
```

**实现策略**：
- 使用进程内 `std::mutex` + `std::condition_variable` 实现
- 消息队列按 topic 分桶存储
- `wait_receive` 通过条件变量阻塞等待新消息
- 进程内无序列化开销（直接传递 `std::shared_ptr<message_base>`）

```
publisher::publish(msg)
    ↓
transport::send(topic, bytes)
    ↓
channel_[topic].push(data)
    ↓
条件变量 notify_one()
    ↓
subscriber::wait_receive 唤醒
```

### 2.2 http_transport

**文件**: `include/message/node/http_transport.h`  
**编译需求**: `MESSAGE_ENABLE_HTTP` 宏 + libcurl / cpp-httplib

跨进程/跨机器传输，使用 HTTP POST + Server-Sent Events 或 WebSocket。

```cpp
class http_transport : public transport {
public:
    bool connect(std::string_view endpoint) override;  // endpoint = "http://host:port"
    void disconnect() override;

    void send(std::string_view topic,
              std::span<const std::byte> data) override;

    std::optional<std::vector<std::byte>>
        try_receive(std::string_view topic) override;

    std::optional<std::vector<std::byte>>
        wait_receive(std::string_view topic,
                     std::chrono::milliseconds timeout) override;

    // HTTP 特有配置
    void set_auth_token(std::string_view token);
    void set_connect_timeout(std::chrono::milliseconds ms);
    void set_max_retries(int count);

private:
    std::string base_url_;
    // HTTP 客户端 (POST)
    // HTTP 服务端 (GET /subscribe/{topic}) 使用 SSE 推送
};
```

**通信协议**：

```
发布： POST /topic/{topic_name}
       Content-Type: application/octet-stream
       Body: <序列化字节流>
       响应: 200 OK

订阅： GET /subscribe/{topic_name}
       Accept: text/event-stream
       响应: SSE 流，每条消息 data: <base64 编码字节流>
```

---

## 3. publisher — 发布者

**文件**: `include/message/node/publisher.h`

### API

```cpp
template <typename T>
class publisher {
public:
    // 发布消息 — 序列化后通过 transport 发送
    void publish(const T& message);

    // 发布移动语义
    void publish(T&& message);

    // 获取主题
    std::string_view topic() const;

private:
    std::string topic_;
    std::shared_ptr<transport> transport_;
};
```

### 内部流程

```cpp
template <typename T>
void publisher<T>::publish(const T& msg) {
    // 1. 序列化
    auto bytes = typed_message<T>(msg).serialize();

    // 2. 通过传输层发送
    transport_->send(topic_, bytes);
}
```

### 跨传输透明使用

```cpp
// 进程内发布者 — 零拷贝优化
auto pub = node.advertise<int>("local/topic");
pub->publish(42);  // 直接函数调用

// HTTP 发布者 — 自动序列化+POST
auto pub_http = node_http.advertise<int>("remote/topic");
pub_http->publish(42);  // HTTP POST
```

---

## 4. subscriber — 订阅者

**文件**: `include/message/node/subscriber.h`

### API

```cpp
template <typename T>
class subscriber {
public:
    // 回调类型
    using callback_type = std::function<void(const T&)>;

    // 构造时绑定回调
    subscriber(std::string_view topic,
               callback_type callback,
               std::shared_ptr<transport> transport);

    // 启动接收循环（在单独线程或通过 poll 驱动）
    void start();
    void stop();
    void set_callback(callback_type cb);

    // 接收的消息数量
    std::uint64_t message_count() const;

private:
    std::string topic_;
    callback_type callback_;
    std::shared_ptr<transport> transport_;
    std::atomic<bool> running_{false};
    std::thread worker_;
    std::uint64_t count_ = 0;
};
```

### 接收线程模型

```cpp
void subscriber<T>::start() {
    running_ = true;
    worker_ = std::thread([this] {
        while (running_) {
            // 阻塞等待消息（带超时以检查 running_ 标志）
            auto data = transport_->wait_receive(topic_, std::chrono::milliseconds(100));
            if (data) {
                // 反序列化
                auto msg = typed_message<T>::from_bytes(*data);
                // 回调
                callback_(msg.value());
                count_++;
            }
        }
    });
}
```

### 回调线程安全

- 同一 subscriber 的回调在单线程中顺序执行
- 多个 subscriber 可能在不同线程中并发调用
- 回调中如果操作共享数据需外部同步

---

## 5. service_server / service_client — RPC

### service_server

**文件**: `include/message/node/service_server.h`

```cpp
template <typename Request, typename Response>
class service_server {
public:
    // 请求处理器
    using handler_type = std::function<Response(const Request&)>;

    service_server(std::string_view service_name,
                   handler_type handler,
                   std::shared_ptr<transport> transport);

    void start();
    void stop();

    // 统计
    std::uint64_t request_count() const;
    std::uint64_t failure_count() const;

private:
    std::string service_name_;
    handler_type handler_;
    std::shared_ptr<transport> transport_;
    // 内部：接收请求 → 调用 handler → 发送响应
};
```

### service_client

**文件**: `include/message/node/service_client.h`

```cpp
template <typename Request, typename Response>
class service_client {
public:
    service_client(std::string_view service_name,
                   std::shared_ptr<transport> transport);

    // 同步调用（阻塞等待响应）
    Response call(const Request& req,
                  std::chrono::milliseconds timeout = std::chrono::seconds(5));

    // 异步调用（返回 future）
    std::future<Response> async_call(const Request& req);

    // 调用 + 回调
    void call_with_callback(const Request& req,
                            std::function<void(const Response&)> callback);

private:
    std::string service_name_;
    std::shared_ptr<transport> transport_;
    std::atomic<uint64_t> next_request_id_{0};
    // 等待响应的 request_id → promise 映射
    std::mutex pending_mutex_;
    std::map<uint64_t, std::promise<Response>> pending_;
};
```

### RPC 流程

```
client                            server
  │                                 │
  ├─call(req)──────────────────────►│
  │   request_id = next_id++        │
  │   promise = make_promise()      │
  │                                 ├─handler(req) → resp
  │◄───────────────────────resp─────│
  │   match request_id              │
  │   promise.set_value(resp)       │
  │                                 │
  └─resp returned to user           │
```

### 使用示例

```cpp
// 服务端
struct AddRequest { int a, b; };
struct AddResponse { int sum; };
// 需要 NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(AddRequest, a, b)
// 需要 NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(AddResponse, sum)

node.advertise_service<AddRequest, AddResponse>("calc/add",
    [](const AddRequest& req) -> AddResponse {
        return { req.a + req.b };
    });

// 客户端
auto client = node.service_client<AddRequest, AddResponse>("calc/add");
AddResponse resp = client.call({10, 20});
message::println("10 + 20 = {}", resp.sum);  // 10 + 20 = 30
```

---

## 6. node_handle — 用户入口

**文件**: `include/message/node/node_handle.h`

### API

```cpp
class node_handle {
public:
    // 构造 — 向 master 注册节点
    explicit node_handle(std::string_view node_name);

    // 禁止拷贝，允许移动
    node_handle(const node_handle&) = delete;
    node_handle& operator=(const node_handle&) = delete;
    node_handle(node_handle&&) noexcept;
    node_handle& operator=(node_handle&&) noexcept;

    ~node_handle();

    // --- 发布-订阅 API ---

    // 发布者：发布 T 类型消息到 topic
    template <typename T>
    std::shared_ptr<publisher<T>> advertise(std::string_view topic);

    // 订阅者：订阅 topic 的 T 类型消息
    template <typename T>
    std::shared_ptr<subscriber<T>> subscribe(
        std::string_view topic,
        typename subscriber<T>::callback_type callback);

    // --- RPC API ---

    // RPC 服务端：提供服务
    template <typename Req, typename Resp>
    std::shared_ptr<service_server<Req, Resp>> advertise_service(
        std::string_view service_name,
        typename service_server<Req, Resp>::handler_type handler);

    // RPC 客户端：调用服务
    template <typename Req, typename Resp>
    service_client<Req, Resp> service_client(
        std::string_view service_name);

    // --- 控制 ---

    // 获取节点名
    std::string_view name() const;

    // 传输层配置
    void set_transport(std::shared_ptr<transport> transport);

    // 关闭所有句柄
    void shutdown();

private:
    std::string name_;
    std::shared_ptr<transport> transport_;  // 默认 intra_process
};
```

### 简化用法（默认传输）

```cpp
void example() {
    message::node::node_handle node("example");

    // 发布-订阅
    auto pub  = node.advertise<std::string>("chat");
    auto sub  = node.subscribe<std::string>("chat",
        [](const std::string& msg) {
            message::println("收到: {}", msg);
        });

    pub->publish("你好");

    // RPC
    using namespace std::chrono_literals;
    auto server = node.advertise_service<int, int>("square",
        [](int x) { return x * x; });

    auto client = node.service_client<int, int>("square");
    int result = client.call(5);  // 结果: 25
}
```

### 跨进程用法（HTTP 传输）

```cpp
void process_A() {
    message::node::node_handle node("proc_A");
    node.set_transport(
        message::node::transport::create("http", "http://localhost:8080"));

    auto pub = node.advertise<std::string>("cross/topic");
    pub->publish("from A to B");
}

void process_B() {
    message::node::node_handle node("proc_B");
    node.set_transport(
        message::node::transport::create("http", "http://localhost:8080"));

    node.subscribe<std::string>("cross/topic",
        [](const std::string& msg) {
            message::println("收到跨进程消息: {}", msg);
        });

    std::this_thread::sleep_for(std::chrono::seconds(1));
}
```

---

## 7. node_master — 全局路由

**文件**: `include/message/node/node_master.h`

### API

```cpp
class node_master {
public:
    // 单例访问
    static node_master& instance();

    // 初始化/关闭
    void init();
    void shutdown();
    bool is_running() const;

    // --- 节点注册 ---
    void register_node(std::string_view name);
    void unregister_node(std::string_view name);
    bool has_node(std::string_view name) const;
    std::vector<std::string> list_nodes() const;

    // --- 主题注册 ---
    void register_publisher(std::string_view topic,
                            std::shared_ptr<transport> transport);
    void register_subscriber(std::string_view topic,
                             std::shared_ptr<transport> transport);
    void unregister_publisher(std::string_view topic);
    void unregister_subscriber(std::string_view topic);

    // --- 路由 ---
    // 发布消息到主题的所有订阅者
    void route(std::string_view topic, std::span<const std::byte> data);

    // --- 服务注册 ---
    template <typename Req, typename Resp>
    void register_service(std::string_view service_name,
                          std::shared_ptr<service_server<Req, Resp>> server);

    // --- 诊断 ---
    struct stats {
        int node_count;
        int topic_count;
        int publisher_count;
        int subscriber_count;
        int service_count;
        uint64_t messages_routed;
    };
    stats get_stats() const;

private:
    node_master() = default;
    ~node_master();
    node_master(const node_master&) = delete;
    node_master& operator=(const node_master&) = delete;

    // 内部数据结构
    struct topic_entry {
        std::vector<std::weak_ptr<transport>> publishers;
        std::vector<std::weak_ptr<transport>> subscribers;
    };

    std::map<std::string, topic_entry, std::less<>> topics_;
    std::map<std::string, std::weak_ptr<service_server_base>,
             std::less<>> services_;
    std::set<std::string> nodes_;
    std::atomic<uint64_t> messages_routed_{0};
    mutable std::shared_mutex mutex_;
};
```

### 注册表内部结构

```
node_master
  │
  ├── nodes_: {"node_A", "node_B", ...}
  │
  ├── topics_: [                          ← map<topic, topic_entry>
  │     "sensor/temp" → {
  │         publishers:  [transport_A],
  │         subscribers: [transport_B, transport_C]
  │     },
  │     "control/cmd" → {
  │         publishers:  [transport_A],
  │         subscribers: [transport_D]
  │     },
  │   ]
  │
  └── services_: [
        "calc/add"  → service_server_ptr,
        "robot/move" → service_server_ptr,
      ]
```

---

## 8. network_module — 网络整合器

**文件**: `include/message/node/network_module.h`

提供高级启动器，一键创建 HTTP 服务端/WebSocket 端点：

```cpp
class network_module {
public:
    // 启动 HTTP 桥接服务
    // 暴露 REST API 供外部系统发布/订阅
    void start_http_bridge(std::string_view host, int port);

    // 停止桥接
    void stop();

    // 设置全局配置
    void set_config(const nlohmann::json& config);
};
```

用于将 Node 子系统暴露为 HTTP API，使非 C++ 系统也能参与通信。

---

## 9. 测试策略

`test_message_node.cpp` 覆盖以下场景：

| 测试组 | 内容 |
|--------|------|
| **基本通信** | 单进程内发布-订阅，验证消息送达 |
| **多节点** | 多个 node_handle 在同一进程内交互 |
| **RPC** | 服务端/客户端 request-response 匹配 |
| **传输隔离** | 不同 topic 不互相干扰 |
| **RAII** | node_handle 析构正确取消注册 |
| **并发** | 多发布者/多订阅者线程安全 |
| **边界** | 空消息、大消息、无订阅者发布 |
| **HTTP (可选)** | 跨进程传输基本功能 |

运行方式：
```bash
ctest -R message_node
# 或
./build/examples/Debug/test_message_node.exe
```
