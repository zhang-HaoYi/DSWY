# node_handle 模块手册

> 模块文件：`include/message/node/node_handle.h`（声明）+ `src/message/node/node_handle.cpp`（实现，Pimpl）
> 职责：ROS 风格节点句柄核心入口——管理节点的 publisher/subscriber/service，支持同进程（sync/async）与跨进程（HTTP + Master）两种形态，含命名空间、定向组播、发现与 UDP 组播载荷扩展。
> 相关：[README.md](../README.md) · [node/transport.md](./transport.md) · [node/node_master.md](./node_master.md) · [node/typed_endpoint.md](./typed_endpoint.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：用户与通信系统交互的唯一入口；不直接暴露 transport 细节（`get_transport` 是私有 Pimpl 访问器）。
- 设计要点：
  1. 三种创建形态：同进程 sync（`intra_process_transport`）、同进程 async（`queue_transport`）、跨进程（`http_transport`，需 `DSWY_NODE_ENABLED`）。
  2. 所有 topic/service 名经 `qualify()` 加命名空间前缀后再交给 transport。
  3. 发现/组播载荷是 additive 扩展：`enable_multicast_discovery`、`enable_udp_mcast`。

## 2. 引入方式与依赖

```cpp
#include "message/node/node_handle.h"
```

内部引入：`message_base.h`、`transport.h`、`publisher.h`、`subscriber.h`、`typed_payload.h`、`typed_endpoint.h`、`service_server.h`、`service_client.h`；`DSWY_NODE_ENABLED` 时先引 `network/core/multicast_discovery.hpp`（**必须在 windows.h 之前**）。实现另引 `intra_process_transport.h`、`queue_transport.h`，条件引 `http_transport.h`、`udp_mcast_transport.h`。链接 `dswy_message_node`。

条件变量口径：本文件正文区统一 #include <debug/debug_config.hpp> 并使用 DSWY_NODE_ENABLED（及需要的 DSWY_HAS_HTTPLIB）；旧名 MYLIB_NODE_ENABLED / MYLIB_HAS_HTTPLIB 由统合头双向兼容，CMake 侧统合入口为 cmake/DSWYDebugConfig.cmake，目标规范名为 dswy_message_node（mylib_message_node 为兼容别名）。

## 3. 类型定义

| 类型 | 取值/说明 |
|---|---|
| `enum class node_mode` | `sync`（intra_process）、`async`（queue_transport） |
| `class DSWY_API node_handle` | Pimpl（`struct impl`）：name/host/port/remote/ns/transport/queue_transport_ptr/master/mcast/discovery |

## 4. API 参考

### 4.1 工厂

```cpp
static std::shared_ptr<node_handle> create(const std::string& name);
static std::shared_ptr<node_handle> create(const std::string& name, node_mode mode);
static std::shared_ptr<node_handle> create(const std::string& name,
                                           const std::string& host, int port);
```

| 形态 | transport | 备注 |
|---|---|---|
| `create(name)` | `intra_process_transport`（构造即 `start()`） | 同进程 |
| `create(name, sync)` | 同上 | — |
| `create(name, async)` | `queue_transport`（`start()`） | 回调由 `spin_once` 驱动 |
| `create(name, host, port)` | `http_transport`（`start()`） | port=0 自动分配并回写 `get_port()`；⚠️ `DSWY_NODE_ENABLED` 未定义时**退化为同进程模式**（host/port 忽略） |

### 4.2 Topic

```cpp
template<typename MsgT = nlohmann::json>
publisher<MsgT> advertise(const std::string& topic, size_t queue_size = 10);

template<typename MsgT = nlohmann::json>
subscriber<MsgT> subscribe(const std::string& topic,
                           std::function<void(const MsgT&)> callback);
```

`subscribe` 创建后立即 `set_callback` + `subscribe()`（返回即已激活）。

### 4.3 类型化双轨（additive）

```cpp
template<typename MsgT>
typed_publisher<MsgT> advertise_typed(const std::string& topic,
                                      std::shared_ptr<transport> transport_override = nullptr);

template<typename MsgT>
typed_subscriber<MsgT> subscribe_typed(const std::string& topic,
                                       std::function<void(const MsgT&)> callback,
                                       std::shared_ptr<transport> transport_override = nullptr);
```

`transport_override` 用于指定 `udp_mcast_transport` 等；缺省用本节点 transport。

### 4.4 命名空间（additive）

```cpp
void set_namespace(const std::string& ns);
std::string get_namespace() const;
```

`qualify(name)`：ns 为空原样返回；否则 ns 去尾 `/`、name 去前导 `/`，拼 `ns + "/" + key`（如 ns=`/robot1`、`/cmd` → `/robot1/cmd`）。

### 4.5 定向组播（additive）

```cpp
template<typename MsgT = nlohmann::json>
int publish_to(const std::vector<std::string>& node_names,
               const std::string& topic, const MsgT& msg);
```

节点名经 Master `GET /node?name=` 解析端点后逐个 `publish_remote`，跳过自身；无 Master/非 http transport 返回 0；返回成功投递数。

### 4.6 Service / Master / 生命周期

```cpp
template<typename ReqT = nlohmann::json, typename RespT = nlohmann::json>
service_server<ReqT, RespT> advertise_service(const std::string& service_name,
                                              std::function<RespT(const ReqT&)> handler);
template<typename ReqT = nlohmann::json, typename RespT = nlohmann::json>
service_client<ReqT, RespT> create_service_client(const std::string& service_name,
                                                  const std::string& target_host, int target_port);
void connect_master(const std::string& host, int port);
void spin();              // 阻塞（仅跨进程模式）
void spin_once();         // async 模式驱动队列消费
void shutdown();
std::string get_name() const;  std::string get_host() const;
int get_port() const;     bool is_remote() const;
```

`connect_master` 流程（与实现一致）：记录 master 地址 → 若是 http transport：`set_master(host, port, name)`（订阅注册/扇出生效）+ `POST /node/register` 注册本节点。

### 4.7 发现与组播载荷（`DSWY_NODE_ENABLED`）

```cpp
void enable_multicast_discovery(const std::string& group = "239.255.0.1", uint16_t port = 11312);
void enable_multicast_discovery(const std::string& group, uint16_t port, const std::string& iface_ip);
std::vector<network::discovery::discovered_node> discover_peers(int timeout_ms = 3000);
bool enable_udp_mcast(const std::string& group, uint16_t port);
bool enable_udp_mcast(const std::string& group, uint16_t port, const std::string& iface_ip);
std::shared_ptr<transport> get_mcast_transport() const;
```

| 函数 | 行为 |
|---|---|
| `enable_multicast_discovery` | 建 `multicast_discovery`（公告附带本节点订阅表）→ `start(name, host, port)`；http 传输层装 `set_peer_provider`（按发现公告的 subs 兜底扇出）。带 `iface_ip` 的重载把发现链路限定到该接口 |
| `discover_peers` | 未启用返回 `{}`；否则 sleep `timeout_ms` 后返回发现列表 |
| `enable_udp_mcast` | 替换旧 mcast（先 shutdown）→ 新建 `udp_mcast_transport` + `start()`；`is_running()` 仍 false 则 reset 并返回 false；成功后把组播订阅并入发现公告的 subs 表。带 `iface_ip` 的重载在 `start()` **前** `set_multicast_interface` |

## 5. 行为详解

| 事项 | 事实 |
|---|---|
| 析构顺序 | `~impl`：先 `mcast->shutdown()`（接收线程先退）→ `transport->shutdown()`；discovery 后析构，provider 不会踩空 |
| `spin()` | intra 模式空操作；http 模式循环 `sleep 100ms` 等 `is_running()` 变 false |
| `spin_once()` | 只对 async（queue_transport）有效；intra/http 直接返回 |
| `shutdown()` | 只 `transport->shutdown()`；mcast 在析构时停 |
| `publish_to` 前置 | 需先 `connect_master`（解析依赖 Master）且 transport 是 http |

## 6. 完整示例

```cpp
#include "message/node/node_handle.h"
#include <iostream>

int main() {
    // ① 同进程 sync 节点 + 命名空间
    auto node = MES::node::node_handle::create("demo");
    node->set_namespace("/robot1");

    // ② 订阅与发布（名称自动加前缀 → /robot1/cmd）
    auto sub = node->subscribe("/cmd", [](const nlohmann::json& m) {
        std::cout << m.dump() << "\n";
    });
    auto pub = node->advertise("/cmd", 10);
    pub.publish({{"v", 1}});

    // ③ 服务
    auto svc = node->advertise_service("/add",
        [](const nlohmann::json& req) { return nlohmann::json{{"ok", true}}; });
    (void)svc;
    node->shutdown();
}
```

## 7. 常见问题

**`create(name, host, port)` 没有跨进程能力？**
结论：检查是否链接 `dswy_message_node`（定义 `DSWY_NODE_ENABLED`）；该宏缺失时工厂方法会走 `#else` 分支退化为同进程模式，host/port 被 `(void)` 忽略（见 §4.1 表）。
