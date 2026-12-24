# intra_process_transport 模块手册

> 模块文件：`include/message/node/intra_process_transport.h`（声明）+ `src/message/node/transport.cpp`（实现，⚠️ 文件名与内容错位）
> 职责：同进程传输层——publish 经 [node/intra_router.md](./intra_router.md) 共享路由扇出，service 点对点直调，零网络零序列化。
> 相关：[README.md](../README.md) · [node/transport.md](./transport.md)（基类）· [node/queue_transport.md](./queue_transport.md)（异步对照）

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：同步直调——发布者阻塞到所有订阅者回调处理完；异步队列语义由 [node/queue_transport.md](./queue_transport.md) 提供。
- 设计要点：
  1. 订阅注册进进程级 `intra_router`（可跨节点），本类只记 `own_subs_`（id→pattern）用于 shutdown 反注册。
  2. 服务表 `services_` 是**每 transport 私有**（不进共享路由），保持点对点。
  3. `shutdown` 全量反注册，杜绝残留捕获 `this` 的回调（UAF 防御）。

## 2. 引入方式与依赖

```cpp
#include "message/node/intra_process_transport.h"
```

内部引入：`transport.h` 与 `<string>/<functional>/<unordered_map>/<vector>/<mutex>/<shared_mutex>/<thread>/<condition_variable>/<queue>/<atomic>`。实现文件 `src/message/node/transport.cpp` 另引入 `intra_router.h`、`message_base.h`。链接 `mylib_message_node`。

## 3. 类型定义

### `class MYLIB_API intra_process_transport : public transport`

私有成员：`own_subs_`（`id → pattern`）、`services_`（`name → handler`）、`running_`（atomic）。MSVC 下 `#pragma warning(disable: 4251)` 抑制 STL 成员导出告警。

## 4. API 参考

```cpp
intra_process_transport() = default;
~intra_process_transport() override;              // 调 shutdown()

// transport 接口
void publish(const std::string& topic, const std::string& data) override;
uint64_t subscribe(const std::string& topic,
                   std::function<void(const std::string&)> callback) override;
void unsubscribe(uint64_t id) override;
std::vector<std::string> get_subscribed_topics() const override;
void advertise_service(const std::string& name,
                       std::function<std::string(const std::string&)> handler) override;
std::string call_service(const std::string& host, int port,
                         const std::string& service_name,
                         const std::string& request, int timeout_ms = 5000) override;
void start() override;
void shutdown() override;
bool is_running() const override;
const char* get_type() const override;            // "intra_process"

// 专有
std::function<std::string(const std::string&)> find_service(const std::string& name) const;
size_t get_subscriber_count(const std::string& topic) const;
```

| 函数 | 成功 | 失败/边界（与实现一致） |
|---|---|---|
| `publish` | 经 `intra_router` 同步分发给全部匹配订阅 | `running_==false` 时直接 return（丢弃） |
| `subscribe` | router 记 id、本类记 `own_subs_[id]` | — |
| `call_service` | 直接调本 transport 注册的 handler | 未注册返回 `""`；⚠️ `host`/`port`/`timeout_ms` 全部忽略 |
| `find_service` | 返回 handler 副本 | 未注册返回 `nullptr` |
| `get_subscriber_count` | 本 transport 在该 topic 的**精确同串**订阅数（`pattern == topic` 逐字符比较，不做通配/归一化） | — |
| `shutdown` | `running_=false`；swap 出 `own_subs_` 逐个 router 反注册；清空 `services_` | 幂等 |

## 5. 行为详解

| 事项 | 事实 |
|---|---|
| 同步语义 | `publish` 在发布线程上直接执行订阅回调（router 锁外），回调耗时即发布耗时 |
| 服务查找 | `call_service` 只查**本实例** `services_`，不查其他节点；同进程跨节点调服务需直连对方 `find_service` |
| `start()` | 仅置 `running_=true`，无线程 |
| 锁 | `mtx_`（shared_mutex）保护 `own_subs_`/`services_`；`find_service` 拷出 handler 后在锁外执行 |
| 析构 | `~intra_process_transport` 调 `shutdown()` |

## 6. 完整示例

```cpp
#include "message/node/intra_process_transport.h"
#include <iostream>

int main() {
    message::node::intra_process_transport t;
    t.start();                                            // ① 启动
    t.advertise_service("add", [](const std::string& r) { // ② 注册服务
        return "sum";
    });
    auto id = t.subscribe("evt", [](const std::string& d) {
        std::cout << "sync cb: " << d << "\n";            // ③ publish 线程上同步执行
    });
    t.publish("evt", "1");
    std::cout << t.call_service("", 0, "add", "1") << "\n"; // ④ 未注册名返回 ""，这里命中 "add"
    t.unsubscribe(id);
    t.shutdown();
}
```

预期输出：

```text
sync cb: 1
sum
```

## 7. 常见问题

**`call_service` 传了 host/port 为什么没走网络？**
结论：`intra_process_transport::call_service` 的 `host/port/timeout_ms` 被显式 `(void)` 忽略，只查本实例服务表；跨进程 RPC 要用 [node/http_transport.md](./http_transport.md)。
