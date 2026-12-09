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
**编译需求**: `MYLIB_NODE_ENABLED` 宏 + `mylib_network`（自实现网络库）

跨进程/跨机器传输，基于自实现 HTTP 服务器/客户端。支持 httplib 兜底。

```cpp
class http_transport : public transport {
public:
    http_transport(const std::string& host, int port);  // port=0 自动分配
    ~http_transport() override;

    // transport 接口
    void publish(const std::string& topic, const std::string& data) override;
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

    // 远程操作
    bool publish_remote(const std::string& host, int port,
                        const std::string& topic, const std::string& data,
                        int timeout_ms = 5000);
    std::string call_service_remote(const std::string& host, int port,
                                    const std::string& service_name,
                                    const std::string& request,
                                    int timeout_ms = 5000);

    std::string get_host() const;
    int get_port() const;
};
```

**HTTP 路由**：

```
POST /msg/{topic}        — 发布消息到 topic
POST /svc/{name}         — 调用服务
POST /svc/{name}/register — 注册服务
GET  /health             — 健康检查
```

**架构**：

```
http_transport
    ├── network::api::http_server  (自实现)
    ├── network::api::http_client  (自实现)
    └── httplib (可选兜底)
```

### 2.3 queue_transport

**文件**: `include/message/node/queue_transport.h`
**依赖**: `message::core::message_bus`

进程内异步传输层，基于 message_bus 实现。与 intra_process_transport 的区别：

| 特性 | intra_process_transport | queue_transport |
|------|------------------------|-----------------|
| 模式 | 同步直调 | 异步队列 |
| 发布者阻塞 | 是（等待所有订阅者处理完） | 否（立即返回） |
| 消费驱动 | 无（直接回调） | spin_once() |
| 溢出控制 | 无 | 可配置策略 |

```cpp
class queue_transport : public transport {
public:
    struct config {
        size_t queue_capacity = 100;
        message::core::overflow_policy overflow =
            message::core::overflow_policy::drop_oldest;
    };

    explicit queue_transport(config cfg = {});

    // transport 接口
    void publish(const std::string& topic, const std::string& data) override;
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

    // 队列传输层专有
    void spin_once();  // 驱动消费
    message::core::message_bus& get_bus();
};
```

**使用方式**：

```cpp
// 通过 node_handle async 模式创建
auto node = node_handle::create("my_node", node_mode::async);

// 发布（异步，立即返回）
auto pub = node->advertise<json>("/topic");
pub.publish({{"key", "value"}});

// 消费驱动
node->spin_once();  // 处理一轮队列消息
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

### 节点模式

```cpp
enum class node_mode {
    sync,  ///< 同步模式（使用 intra_process_transport）
    async  ///< 异步模式（使用 queue_transport）
};
```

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

    // 处理一轮事件（async 模式下驱动队列消费）
    void spin_once();

    // 关闭所有句柄
    void shutdown();

    // --- 组播能力（T10，均在 MYLIB_NODE_ENABLED 能力门内，未定义时不可见）---

    // UDP 组播载荷通道（§4.4 分片/重组，与 http_transport 并存）；返回是否成功
    bool enable_udp_mcast(const std::string& group, uint16_t port);
    // 三参重载（T10）：显式指定出口/入组接口，127.0.0.1 限定本机回环；两参版保持内核选路
    bool enable_udp_mcast(const std::string& group, uint16_t port,
                          const std::string& iface_ip);
    // 取组播载荷 transport（供 advertise_typed/subscribe_typed 的 override 用），未启用返回 nullptr
    std::shared_ptr<transport> get_mcast_transport() const;
    // 三参重载（T10）：启用组播发现并指定接口（两参版已在 §8 出现，此处只补重载）
    void enable_multicast_discovery(const std::string& group, uint16_t port,
                                    const std::string& iface_ip);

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

### 异步模式用法（queue_transport）

```cpp
void async_example() {
    // 创建异步节点
    auto node = message::node::node_handle::create("async_node",
                                                    message::node::node_mode::async);

    // 发布（异步，立即返回）
    auto pub = node->advertise<std::string>("/data");
    pub.publish("msg1");

    // 需要手动驱动消费
    node->spin_once();  // 处理一轮队列消息

    node->shutdown();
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
    ~node_master();

    // 创建 Master
    static std::shared_ptr<node_master> create(int port = 11311);

    // 生命周期
    void spin();           // 阻塞运行
    void spin_async();     // 异步运行
    void shutdown();
    bool is_running() const;
    int get_port() const;

    // 查询接口
    std::vector<node_info> get_nodes() const;
    std::vector<topic_info> get_topics() const;
    std::vector<service_info> get_services() const;

    std::optional<node_info> find_topic_publisher(const std::string& topic) const;
    std::optional<node_info> find_service_provider(const std::string& service) const;
    std::optional<node_info> find_node(const std::string& name) const;
};
```

**REST API**：

```
POST   /node/register       — 节点注册 {name, host, port}
DELETE /node/unregister?name — 节点注销
GET    /node/list            — 节点列表
POST   /topic/register       — 主题注册
GET    /topic/list           — 主题列表
POST   /service/register     — 服务注册
GET    /service/list         — 服务列表
POST   /sub/register         — 订阅注册 {topic,node,host,port}（心跳 upsert）
GET    /sub/list?topic=      — 订阅者列表（TTL 15s 内有效，空 topic 返回全部）
DELETE /sub/unregister?topic&node — 取消订阅注册
GET    /resolve?target&type  — 地址解析
GET    /health               — 健康检查
```

**架构**：

```
node_master
    └── network::api::http_server  (自实现)
```

---

## 7.1 订阅式收发（仿 ROS 组播语义，2026-11-26 增强）

### 同进程（sync / async 节点）

- 新增进程级单例 `message::node::intra_router`（`include/message/node/intra_router.h`，内部为 `message_tree` Trie）。
- `intra_process_transport` 与 `queue_transport` 的订阅注册进共享路由：
  **节点 A `advertise` → 节点 B 同 topic `subscribe` 直接收到**（此前各 transport 独立、节点间不通）。
- 隔离（不串）保证：按 topic 精确匹配分发；`+`/`*` 通配符仅订阅串显式包含时生效；
  service 不进共享路由，保持每节点点对点。
- `queue_transport` 保持 per-node `spin_once` 消费语义（订阅双注册：本地 bus 队列 + 共享路由桥接）。

### 跨进程（HTTP 节点）

两步仿 ROS 流程：

1. **订阅注册**：`connect_master()` 后 `subscribe()` 自动向 Master `POST /sub/register`
   （worker 线程心跳重发，5s 周期，TTL 15s；`unsubscribe` / `shutdown` 自动清理）。
2. **发布扇出**：`publish()` = 本地分发（同步，原语义不变）+ 异步扇出线程按订阅表
   逐个 `POST /msg/{topic}` 推给远程订阅者（队列有界 1024，drop_oldest，热路径零阻塞）。

**降级**：未 `connect_master` 或 Master 不可达 → 订阅缓存清空 → 仅本地投递，不崩不卡。

### transport 接口变更（源码兼容）

```cpp
virtual uint64_t subscribe(const std::string& topic, cb) = 0;  // 原 void，返回订阅句柄
virtual void unsubscribe(uint64_t id);                          // 新增，默认空实现
virtual std::vector<std::string> get_subscribed_topics() const; // 新增，默认空
```

`subscriber` 据此实现真正反注册：析构 / `unsubscribe()` 移除回调（修 UAF），
`set_callback` 替换不叠加（修重复投递）。

### 新增 API（additive，旧签名零改动）

```cpp
// 命名空间隔离：本节点所有 topic/service 自动加前缀（默认空 = 零行为变化）
node->set_namespace("/robot1");   // /cmd → /robot1/cmd

// 定向组播：按节点名 1 发 N 收（经 Master GET /node?name= 解析，自动跳过自身）
int sent = node->publish_to({"node_b", "node_c"}, "/topic", {{"x", 1}});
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

## 8. multicast_discovery — 组播发现

**文件**: `include/network/core/multicast_discovery.hpp`  
**命名空间**: `network::discovery`

### 概述

UDP 组播发现模块，用于局域网内自动发现其他节点。每个节点定期广播自己的存在，同时监听其他节点的公告。

**订阅表公告（2026-11-26 增强）**：公告 JSON 附带 `subs: [topic...]` 字段
（来源 `set_topics_provider()` 回调，node_handle 接入 `transport->get_subscribed_topics()`），
`discovered_node` 新增 `subs` 成员。`node_handle::enable_multicast_discovery()` 同时把
该订阅表接为 `http_transport` 的 peer provider：**无 Master 模式下**，发布端按
"发现的节点中谁订阅了该 topic" 兜底扇出。

### API

```cpp
struct discovered_node {
    std::string name;
    std::string host;
    int port;
    int64_t last_seen_ms;
};

struct multicast_config {
    std::string multicast_group = "239.255.0.1";
    uint16_t multicast_port = 11312;
    int announcement_interval_ms = 1000;
    int discovery_timeout_ms = 3000;
    std::string interface_ip;  // 默认空 = 内核选路；T10 后可在构造时指定出口/入组接口
};

class multicast_discovery {
public:
    explicit multicast_discovery(const multicast_config& config = {});
    ~multicast_discovery();

    void start(const std::string& node_name,
               const std::string& node_host,
               int node_port);
    void stop();

    std::vector<discovered_node> get_discovered_nodes() const;

    void set_on_node_discovered(std::function<void(const discovered_node&)> callback);
    void set_on_node_lost(std::function<void(const std::string&)> callback);
};
```

**`interface_ip` 说明（T10）**：该字段可在构造 `multicast_config` 时指定，显式绑定组播出口与入组接口（发送侧设 `IP_MULTICAST_IF`、接收侧以其作 `imr_interface`）。默认空串保持通用库原有语义——不限定网卡、由内核按路由选路，跨机发现照旧可用；需要把发现链路限定在本机的调用方（如 Robot Control）显式填 `127.0.0.1`。`node_handle::enable_multicast_discovery(group, port, iface_ip)` 三参重载即把该字段接为入参（两参版保持内核选路，见 §6）。

### 在 node_handle 中使用

```cpp
auto node = node_handle::create("my_node", "0.0.0.0", 0);

// 启用组播发现
node->enable_multicast_discovery("239.255.0.1", 11312);

// 发现局域网内的其他节点
auto peers = node->discover_peers(3000);  // 等待 3 秒
for (const auto& peer : peers) {
    std::cout << "发现节点: " << peer.name
              << " @ " << peer.host << ":" << peer.port << std::endl;
}
```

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
| **HTTP** | 跨进程 pub/sub、service 调用 |
| **Master** | 节点注册发现 |
| **组播发现** | 局域网自动发现 |
| **跨进程完整流程** | Master + 2 nodes 完整交互 |
| **子进程测试** | 自动拉起子进程测试跨进程通信 |

运行方式：
```bash
# 运行所有测试
./build/examples/Debug/test_message_node.exe

# Slave 模式（被主机拉起）
./build/examples/Debug/test_message_node.exe --slave <host> <port>
```
