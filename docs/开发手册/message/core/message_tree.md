# message_tree 模块手册

> 模块文件：`include/message/core/message_tree.h`（声明）+ `src/message/core/message_tree.cpp`（实现）
> 职责：层级 topic 路由 Trie——按 `/` 分段的路径匹配，支持 `+`（单级）与 `*`（多级）通配订阅。
> 相关：[README.md](../README.md) · [core/message_bus.md](./message_bus.md) · [node/intra_router.md](../node/intra_router.md)（进程级共享路由直接复用本类）

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：只做"订阅注册 + 发布路由"，不做队列/消费驱动（[core/message_queue.md](./message_queue.md)、[core/message_bus.md](./message_bus.md)）。
- 设计要点：
  1. Trie 每层一个 `unordered_map<段, 子节点>`，回调挂在模式终点节点。
  2. 读多写少：`publish/match_count/subscription_count` 用 `shared_lock`，`subscribe/unsubscribe/clear` 用 `unique_lock`。
  3. 回调在锁外执行（`publish` 先收集回调再逐个调用），避免回调里再订阅/发布造成死锁。

## 2. 引入方式与依赖

```cpp
#include "message/core/message_tree.h"
```

内部引入：`../../config.hpp`（`MYLIB_API`）与 `<string>/<functional>/<memory>/<vector>/<unordered_map>/<mutex>/<shared_mutex>/<cstdint>`。链接 `message` 基础库（实现于 `src/message/core/message_tree.cpp`）。

## 3. 类型定义

| 类型 | 定义 |
|---|---|
| `callback_t` | `std::function<void(const std::string& topic, const std::string& data)>` |
| `trie_node`（私有） | `children`（段→子节点）、`callbacks`（`(id, callback)` 列表） |

## 4. API 参考

```cpp
uint64_t subscribe(const std::string& pattern, callback_t callback);
void unsubscribe(uint64_t id);
void publish(const std::string& topic, const std::string& data);
size_t match_count(const std::string& topic) const;
void clear();
size_t subscription_count() const;
```

| 函数 | 参数 | 返回/行为 |
|---|---|---|
| `subscribe` | `pattern`（可含 `+`/`*`、前导/尾随 `/`） | 返回自增 `subscription_id`（从 1 起）；`split_path` 去空段后递归插入 Trie |
| `unsubscribe` | `id` | 全树递归删除该 id 的回调（可多次调用，第二次无效果） |
| `publish` | `topic`、`data` | 收集全部匹配回调后**锁外逐个调用**，回调拿到原始 `topic`（未归一化）与 `data` |
| `match_count` | `topic` | 匹配的回调总数（同一节点多个订阅分别计数） |
| `clear` | — | 重建根节点，清空全部订阅（id 全部失效） |
| `subscription_count` | — | 全树回调总数（递归统计） |

## 5. 行为详解

### 5.1 匹配规则（`find_matches`，与实现一致）

| 订阅 pattern | 发布 topic | 是否匹配 | 依据 |
|---|---|---|---|
| `a/b` | `a/b` | ✅ | 精确逐级匹配 |
| `a/b` | `a/b/c` | ✅ | ⚠️ 命中 `a/b` 节点即收集其回调，**子树剩余段被忽略**（"前缀即命中"） |
| `a/+` | `a/b` | ✅ | `+` 吃掉一级 `b`，到终点收集 |
| `a/+` | `a/b/c` | ✅ | 到 `+` 节点时 depth 未走完，但该节点的回调仍被收集（同上） |
| `a/*` | `a/b/c` | ✅ | `*` 节点的回调直接全收 |
| `a/b` | `a/x` | ❌ | 无精确段、无 `+`/`*` 子节点 |

> ⚠️ 核心语义：匹配收集发生在**命中的任意节点**上，不是必须耗尽 topic 的全部段。因此订阅 `a/b` 会收到 `a/b/c` 的消息；不想要子级消息时不能靠精确串阻断。这与"订阅串没写通配符就绝不越界"的注释描述不一致，以实现为准（已列入待确认清单）。

### 5.2 其他行为

| 事项 | 事实 |
|---|---|
| 路径分割 | `split_path` 按 `/` 用 `getline` 分段并**丢弃空段**：`/a//b/` ≡ `a/b` |
| `count_matches` | 与 `find_matches` 同口径：命中节点的 `callbacks.size()` 全计 + 递归精确/`+` + `*` 节点回调全计 |
| 回调执行 | 锁外；回调内抛异常会沿 `publish` 调用栈向上传播（实现未捕获） |
| `subscribe` 并发 | `unique_lock` 串行化；`next_id_` 非原子但只在锁内递增 |

## 6. 完整示例

```cpp
#include "message/core/message_tree.h"
#include <iostream>

int main() {
    message::core::message_tree tree;                 // ① 构造
    tree.subscribe("sensor/+", [](const std::string& t, const std::string& d) {
        std::cout << "level2: " << t << " " << d << "\n";   // ② 单级通配
    });
    tree.subscribe("sensor/camera/image", [](const std::string& t, const std::string&) {
        std::cout << "exact: " << t << "\n";          // ③ 精确订阅
    });
    tree.publish("sensor/camera/image", "frame");     // ④ 两个回调都命中
    std::cout << "matches=" << tree.match_count("sensor/camera/image") << "\n";
}
```

预期输出：

```text
level2: sensor/camera image
exact: sensor/camera/image
matches=2
```

## 7. 常见问题

**订阅 `a/b` 为什么会收到 `a/b/c` 的消息？**
结论：实现的 `find_matches` 在沿路径下降的**每个节点**都收集其回调，到 `a/b` 节点时即便 topic 还有剩余段 `c` 也已命中。要避免只能不给父级模式挂回调，或在回调里自行比较 `topic == pattern`。依据：`message_tree.cpp` 的 `find_matches`（收集在 depth 判断之前）。
