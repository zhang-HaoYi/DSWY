# node_master 模块手册

> 模块文件：`include/message/node/node_master.h`（声明）+ `src/message/node/node_master.cpp`（实现，Pimpl，整文件包在 `#ifdef DSWY_NODE_ENABLED`）
> 职责：Master 注册中心——节点/主题/服务/订阅的注册发现 REST API（仿 ROS Master），订阅条目带 15 s 心跳 TTL。
> 相关：[README.md](../README.md) · [node/http_transport.md](./http_transport.md)（订阅注册/扇出消费方）· [node/node_handle.md](./node_handle.md)（`connect_master`）

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：只做"注册表 + REST 查询"，不转发消息（扇出在各节点的 `http_transport` 里完成）。
- 设计要点：
  1. 四张表：`nodes`、`topics`、`services`、`subs`（订阅者，仿 ROS subscriber 注册，`last_seen_ms` 心跳）。
  2. 订阅 TTL 15 s（`kSubTtlMs`）：发布侧约 5 s 心跳重发，过期条目查询时自动过滤。
  3. 全部路由在 `impl::setup_routes()` 注册，查询接口线程安全（`mtx`）。

## 2. 引入方式与依赖

```cpp
#include "message/node/node_master.h"   // 需 DSWY_NODE_ENABLED
```

内部引入：`network/api/http_server.hpp`（**必须在 windows.h 之前**）、`message_base.h`、`<string>/<vector>/<unordered_map>/<mutex>/<memory>/<atomic>/<thread>/<functional>`、`../../config.hpp`。实现另引 `network/network.hpp`、`nlohmann/json.hpp`、`<iostream>/<chrono>/<algorithm>`。链接 `dswy_message_node`。

条件变量口径：本文件正文区统一 #include <debug/debug_config.hpp> 并使用 DSWY_NODE_ENABLED（及需要的 DSWY_HAS_HTTPLIB）；旧名 MYLIB_NODE_ENABLED / MYLIB_HAS_HTTPLIB 由统合头双向兼容，CMake 侧统合入口为 cmake/DSWYDebugConfig.cmake，目标规范名为 dswy_message_node（mylib_message_node 为兼容别名）。

## 3. 类型定义

| 结构 | 字段 | 说明 |
|---|---|---|
| `node_info` | `name`、`host`、`port` | 节点端点 |
| `topic_info` | `topic`、`node_name`、`node_host`、`node_port` | 主题注册（发布者） |
| `service_info` | `service`、`node_name`、`node_host`、`node_port` | 服务注册 |
| `impl::sub_info`（私有） | 上面四字段 + `last_seen_ms` | 订阅注册（心跳） |

## 4. API 参考

### 4.1 C++ 接口

```cpp
static std::shared_ptr<node_master> create(int port = 11311);
void spin();            // 阻塞运行 HTTP 服务
void spin_async();      // 后台线程运行
void shutdown();
bool is_running() const;
int get_port() const;

std::vector<node_info> get_nodes() const;
std::vector<topic_info> get_topics() const;
std::vector<service_info> get_services() const;
std::optional<node_info> find_topic_publisher(const std::string& topic) const;
std::optional<node_info> find_service_provider(const std::string& service) const;
std::optional<node_info> find_node(const std::string& name) const;
```

### 4.2 REST API（`setup_routes`，与实现一致）

| 路由 | 成功 | 失败 |
|---|---|---|
| `POST /node/register` | 200 `{"ok":true,"action":"created"/"updated"}`（同名更新 host/port） | 400 `{"error":"invalid json"}` |
| `DELETE /node/unregister?name=x` | 200 `{"ok":true}`（**连带删除**该节点的 topic/service/subs） | 400 缺 name / 404 `node not found` |
| `GET /node/list` | 200 节点数组 | — |
| `GET /node?name=x` | 200 单节点对象 | 404 `node not found` |
| `POST /topic/register` | 200 `{"ok":true}` | 400 缺 topic/node 或非法 JSON |
| `GET /topic/list` / `GET /topic/nodes?topic=x` | 200 数组（topic 为空返回全部） | — |
| `POST /sub/register` | 200 `created/updated`（按 node+topic upsert 并刷心跳） | 400 缺字段/非法 JSON |
| `GET /sub/list?topic=x` | 200 数组，**TTL 过期条目自动跳过** | — |
| `DELETE /sub/unregister?topic=x&node=y` | 200 `{"ok":true}` | 404 `not found` |
| `POST /service/register` | 200 `{"ok":true}` | 400 缺字段/非法 JSON |
| `GET /service/list` / `GET /service/nodes?service=x` | 200 数组 | — |
| `GET /resolve?target=x&type=node\|topic\|service\|空` | 200 命中对象（type 空时按 node→topic→service 顺序找首个） | 404 `not found` |
| `GET /health` | 200 `{"status":"ok","role":"master"}` | — |

查询参数从 URL 用 `find("x=")` 截取到 `&` 或末尾（⚠️ 不做 URL 解码）。

## 5. 行为详解

| 事项 | 事实 |
|---|---|
| TTL | `kSubTtlMs = 15000`；只有 `GET /sub/list` 过滤过期条目，`subs` 表本身不主动清（`/sub/unregister` 或节点注销才删） |
| `create(port)` 与实际监听 | ⚠️ `impl` 构造时用 11311 建好 `http_server`，`create(port)` 只改 `impl_->port` 记录值、不重建 server；自定义端口是否真正生效取决于 `network::api::http_server` 的配置读取时机（超出本手册取证范围，列入待确认清单）。`spin_async` 启动后会用 `server->config().port` 回写 `get_port()` |
| `spin()` | `server->start()` + `wait()` 阻塞；退出后 `running=false` |
| `shutdown` | `running=false` → `server->stop()` → join 后台线程；未启动时直接返回 |
| 并发 | 四张表在 `mtx` 保护下读写；查询接口返回快照/optional |
| `find_*` | 只找**首个**匹配（同名多注册取先注册者） |

## 6. 完整示例

```cpp
#include "message/node/node_master.h"
#include <iostream>

int main() {
    auto master = MES::node::node_master::create(11311);   // ① 创建
    master->spin_async();                                       // ② 后台运行
    if (master->is_running()) {
        std::cout << "master on " << master->get_port() << "\n";
    }
    // ③ 查询接口（等价 REST：GET /node/list）
    for (const auto& n : master->get_nodes()) {
        std::cout << n.name << " " << n.host << ":" << n.port << "\n";
    }
    master->shutdown();
}
```

## 7. 常见问题

**节点没 `DELETE /sub/unregister` 会不会永远占着订阅表？**
结论：不会无限期——订阅条目 15 s 无心跳后在 `GET /sub/list` 中被过滤（发布侧扇出即失效），但表内记录仍占内存，直到节点注销（`DELETE /node/unregister` 连带清理）或显式 `/sub/unregister`。
