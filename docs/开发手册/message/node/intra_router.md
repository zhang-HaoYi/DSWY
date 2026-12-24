# intra_router 模块手册

> 模块文件：`include/message/node/intra_router.h`（声明 + 全部实现内联在头文件中，无对应 `.cpp`）
> 职责：进程级共享路由单例——同进程所有节点的订阅式收发唯一分发点，内部复用 [core/message_tree.md](../core/message_tree.md)。
> 相关：[README.md](../README.md) · [node/intra_process_transport.md](./intra_process_transport.md) · [node/queue_transport.md](./queue_transport.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [API 参考](#3-api-参考)
4. [行为详解](#4-行为详解)
5. [完整示例](#5-完整示例)
6. [常见问题](#6-常见问题)

## 1. 模块定位

- 职责边界：只做 topic 路由分发；不排队、不做服务（service 是每 transport 私有，不进共享路由）。
- 设计要点：
  1. 进程级单例（`instance()` 内静态），所有 `node_handle` 创建的 sync/async 节点共享。
  2. 适配层：把 tree 的 `(topic, data)` 回调适配为订阅侧 `(data)`。
  3. 隔离口径（头注释）：订阅串不写通配符不越界；`+`/`*` 仅显式包含时生效。⚠️ 实际匹配行为以 [core/message_tree.md §5.1](../core/message_tree.md) 为准（前缀即命中）。

## 2. 引入方式与依赖

```cpp
#include "message/node/intra_router.h"
```

内部引入：`../core/message_tree.h`、`<functional>/<string>/<cstdint>`。header-only。

## 3. API 参考

```cpp
static intra_router& instance();
uint64_t subscribe(const std::string& pattern,
                   std::function<void(const std::string& data)> callback);
void unsubscribe(uint64_t id);
void publish(const std::string& topic, const std::string& data);
size_t match_count(const std::string& topic) const;
void clear();
```

| 函数 | 行为 |
|---|---|
| `instance()` | 函数内静态单例；拷贝构造/赋值已 delete |
| `subscribe` | 直通 `tree_.subscribe`（回调丢弃 topic 参数），返回 id |
| `publish` | 直通 `tree_.publish`（锁外执行回调） |
| `match_count` | 匹配某 topic 的订阅数 |
| `clear` | 清空全部订阅——⚠️ 仅供测试/进程退出，会把所有 transport 的订阅一并作废 |

## 4. 行为详解

| 事项 | 事实 |
|---|---|
| 生命周期 | 各 transport `shutdown()` 时自行 `unsubscribe` 自己的 id（防残留回调）；`clear()` 例外，直接拆全表 |
| 回调线程 | 谁 `publish` 谁执行回调（同步，在发布线程上） |
| 线程安全 | 复用 message_tree 的 `shared_mutex`；回调锁外执行 |

## 5. 完整示例

```cpp
#include "message/node/intra_router.h"
#include <iostream>

int main() {
    auto& r = message::node::intra_router::instance();   // ① 单例
    auto id = r.subscribe("a/+", [](const std::string& d) {
        std::cout << d << "\n";                          // ② 只拿 data
    });
    r.publish("a/b", "hello");                           // ③ 锁外回调
    std::cout << r.match_count("a/b") << "\n";
    r.unsubscribe(id);
}
```

预期输出：

```text
hello
1
```

## 6. 常见问题

**`clear()` 能不能用来重置单个节点？**
结论：不能。`clear()` 清掉进程内**所有**订阅（包括其他 transport 注册的），只适合测试或进程退出；单节点重置用各自 transport 的 `unsubscribe(id)`。
