# http_transport 模块手册

> 模块文件：`include/message/node/http_transport.h`（声明）+ `src/message/node/http_transport.cpp`（实现，整文件包在 `#ifdef DSWY_NODE_ENABLED`）
> 职责：跨进程 HTTP 传输——每节点一个 HTTP 服务器，publish 本地同步分发 + 异步扇出到远程订阅者，服务走 `/svc/` 路由。
> 相关：[README.md](../README.md) · [node/transport.md](./transport.md)（基类）· [node/node_master.md](./node_master.md)（订阅注册）· [node/node_handle.md](./node_handle.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：与 [node/udp_mcast_transport.md](./udp_mcast_transport.md) **并存不替代**——小状态 JSON 走本类（Master 注册/发现公告 subs 兜底），大数据/二进制走组播。
- 设计要点：
  1. 订阅式收发仿 ROS：本地订阅注册 `local_subscribers_`（带 id）；`connect_master` 后向 Master `POST /sub/register` 心跳注册；publish = 本地同步分发 + 异步扇出线程按订阅表逐个 `POST /msg/{topic}`。
  2. Master 不可达 → 订阅缓存清空 → 优雅降级为仅本地投递。
  3. 扇出队列有界 1024（drop_oldest），publish 热路径零阻塞。

## 2. 引入方式与依赖

```cpp
#include "message/node/http_transport.h"   // 需 DSWY_NODE_ENABLED
```

内部引入：`network/api/http_server.hpp`、`network/api/http_client.hpp`（**必须在 windows.h 之前**）、`transport.h` 与 `<string>/<functional>/<unordered_map>/<unordered_set>/<vector>/<deque>/<mutex>/<condition_variable>/<thread>/<atomic>/<memory>/<cstdint>`。实现另引 `network/network.hpp`、`nlohmann/json.hpp`；`httplib` 可选（`DSWY_HAS_HTTPLIB`）。链接 `dswy_message_node`。

条件变量口径：本文件正文区统一 #include <debug/debug_config.hpp> 并使用 DSWY_NODE_ENABLED（及需要的 DSWY_HAS_HTTPLIB）；旧名 MYLIB_NODE_ENABLED / MYLIB_HAS_HTTPLIB 由统合头双向兼容，CMake 侧统合入口为 cmake/DSWYDebugConfig.cmake，目标规范名为 dswy_message_node（mylib_message_node 为兼容别名）。

## 3. 类型定义

私有结构：

| 结构 | 字段 | 说明 |
|---|---|---|
| `local_sub` | `id`、`cb` | 本地订阅条目（支持精确反注册） |
| `fanout_item` | `topic`、`data` | 异步扇出队列项 |
| `remote_sub` | `host`、`port` | 订阅缓存中的远程端点 |

内部常量：扇出队列 1024、扇出 tick 200 ms、Master 同步最小间隔 1000 ms、空闲刷新 5000 ms / 忙时 2000 ms、控制面超时 800 ms、投递超时 1000 ms。

## 4. API 参考

```cpp
http_transport(const std::string& host, int port);   // port=0 自动分配
~http_transport() override;                          // 调 shutdown()

// transport 接口
void publish(const std::string& topic, const std::string& data) override;
uint64_t subscribe(const std::string& topic,
                   std::function<void(const std::string&)> callback) override;
void unsubscribe(uint64_t id) override;
std::vector<std::string> get_subscribed_topics() const override;
void subscribe(const std::string& host, int port, const std::string& topic,
               std::function<void(const std::string&)> callback);   // 兼容旧签名
void advertise_service(const std::string& name,
                       std::function<std::string(const std::string&)> handler) override;
std::string call_service(const std::string& host, int port,
                         const std::string& service_name,
                         const std::string& request, int timeout_ms = 5000) override;
void start() override;
void shutdown() override;
bool is_running() const override;
const char* get_type() const override;               // "http"

// 专有
bool publish_remote(const std::string& host, int port, const std::string& topic,
                    const std::string& data, int timeout_ms = 5000);
int publish_to(const std::vector<std::string>& node_names, const std::string& topic,
               const std::string& data, int timeout_ms = 3000);
void set_master(const std::string& host, int port, const std::string& node_name);
void set_peer_provider(std::function<std::vector<std::pair<std::string, int>>(
                          const std::string& topic)> provider);
std::string call_service_remote(const std::string& host, int port,
                                const std::string& service_name,
                                const std::string& request, int timeout_ms = 5000);
bool register_service_remote(const std::string& host, int port,
                             const std::string& service_name, int timeout_ms = 5000);
std::string get_host() const;
int get_port() const;
int get_actual_port() const;
std::string http_post(const std::string& host, int port, const std::string& path,
                      const std::string& body, int timeout_ms = 5000, int max_retries = 2);
std::string http_get(const std::string& host, int port, const std::string& path,
                     int timeout_ms = 5000, int max_retries = 2);
std::string http_del(const std::string& host, int port, const std::string& path,
                     int timeout_ms = 5000, int max_retries = 2);
```

HTTP 路由（`setup_routes`，前缀匹配）：

| 路由 | 行为 |
|---|---|
| `GET /health` | 200 `{"status":"ok"}` |
| `POST /msg/{topic}` | 从 URL 提取 topic（normalize 后）分发给本地订阅者；200 `{"ok":true}` |
| `POST /svc/{name}` | 查 `services_`，未注册 404 `{"error":"service not found"}`；命中 200 + handler 输出 |
| `POST /svc/{name}/register` | 同上（剥掉 `/register` 后缀当服务名解析） |
| `POST /subscribe/` | 兼容保留，恒 200 `{"ok":true}` |

关键函数行为（与实现一致）：

| 函数 | 流程/返回 |
|---|---|
| `publish` | ① 本地同步分发（复制回调列表后锁外调）；② fanout 线程在跑且（有 Master 或有 peer_provider）→ 入扇出队列（满 1024 丢最旧） |
| `subscribe` | 分配自增 id → `local_subscribers_[topic]` 追加 → `need_register_=true`（worker 内限速注册） |
| `unsubscribe` | 按 id 删除并更新索引；`need_register_=true`（worker 下轮向 Master 清残留，TTL 兜底） |
| `call_service` | 目标是本节点（host 相同或 `127.0.0.1/localhost` 且 port 相同）→ 本地查表直调，未注册返回 `""`；否则 `call_service_remote` |
| `start` | `setup_routes` → `server_->start()`（失败 `running_=false` 返回）→ 取实际端口 → 起 server 等待线程 + 扇出线程 → sleep 200 ms 等就绪 |
| `shutdown` | 先停扇出线程 → 向 Master `DELETE /sub/unregister` 逐个注销（尽力而为）→ `server_->stop()` → join |
| `publish_to` | 无 Master 返回 0；逐个 `GET /node?name=` 解析端点（解析失败/空 host/`port<=0` 跳过）→ 跳过自身 → `publish_remote`，返回成功投递数 |
| `register_my_subs` | ① 全部当前订阅 `POST /sub/register`（心跳）；② `GET /sub/list?topic=` 全量拉表，把本节点已注销的 topic `DELETE /sub/unregister` 清残留 |
| `refresh_sub_cache` | `GET /sub/list?topic=` 成功则重建缓存（排除自身）；失败**清缓存**=降级仅本地 |
| `fanout_loop` | 每 200 ms 醒：批量取 ≤256 条；Master 开启时按节流（首次/需注册/缓存失效立即，空闲 5 s、忙 2 s、最小间隔 1 s）执行 `register_my_subs` + `refresh_sub_cache`；逐条 `fanout_deliver`（查缓存，无缓存走 peer_provider 兜底；逐个 `POST /msg/` 重试 1 次、超时 1000 ms） |
| `http_post/get/del` | 带重试（默认 2 次，退避 10*(attempt+1) ms）；**仅 200 视为成功**，其他/异常最终返回 `""` |

## 5. 行为详解

| 事项 | 事实 |
|---|---|
| 订阅注册时机 | `subscribe` 只置 `need_register_`，实际注册在扇出线程节流窗口内（≥1 s 间隔）；新订阅者最长延迟约 1 s 生效 |
| Master TTL | Master 侧订阅条目 15 s 无心跳自动过期（`kSubTtlMs`），本侧心跳周期约 5 s |
| 失败信号 | `http_*` 失败返回 `""`；`publish_remote`/`register_service_remote` 以"响应非空"为成功 |
| 旧签名 `subscribe(host,port,…)` | ⚠️ host/port 参数被忽略（远程注册由 Master 接管），等价本地 `subscribe` |
| 回调执行线程 | 本地 publish 分发在发布线程；远程 `/msg/` 分发在 HTTP 服务器线程 |
| `publish` 的本地/远程重复 | 本地订阅者只收一次（扇出投递跳过自身 host:port） |

## 6. 完整示例

```cpp
#include "message/node/http_transport.h"
#include <iostream>

int main() {
    MES::node::http_transport t("0.0.0.0", 0);   // ① 0 = 自动分配端口
    t.start();
    t.set_master("127.0.0.1", 11311, "nodeA");       // ② 绑 Master（订阅注册/扇出生效）
    t.subscribe("/cmd", [](const std::string& d) {
        std::cout << d << "\n";
    });
    t.publish("/cmd", "hello");                       // ③ 本地同步 + 异步扇出
    std::cout << t.get_actual_port() << "\n";         // ④ 实际监听端口
    t.shutdown();
}
```

## 7. 常见问题

**Master 挂了还能收消息吗？**
结论：能，但只有本地投递。`refresh_sub_cache` 拉表失败会清空订阅缓存（`cache_valid_=false`），扇出无目标；若配置过 `set_peer_provider`（组播发现兜底）则按发现公告的 subs 表扇出。依据：`fanout_deliver` 的两级兜底（§4）。
