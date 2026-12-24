# publisher 模块手册

> 模块文件：`include/message/node/publisher.h`（声明 + 全部实现内联在头文件中，无对应 `.cpp`）
> 职责：JSON 发布者模板——把类型化消息装进 `message_base` 序列化后经传输层发布到指定 topic。
> 相关：[README.md](../README.md) · [node/message_base.md](./message_base.md) · [node/subscriber.md](./subscriber.md) · [node/node_handle.md](./node_handle.md)（`advertise<T>` 创建）

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：只发 JSON 轨消息（`payload` 是 `nlohmann::json`）；二进制/类型化双轨用 [node/typed_endpoint.md](./typed_endpoint.md)。
- 设计要点：无状态轻对象（topic + transport 指针 + queue_size），可拷贝、可 `operator bool` 判有效。

## 2. 引入方式与依赖

```cpp
#include "message/node/publisher.h"
```

内部引入：`message_base.h`、`transport.h`、`<string>/<memory>`。header-only 模板。

## 3. 类型定义

### `template<typename MsgT = nlohmann::json> class publisher`

| 成员 | 说明 |
|---|---|
| `static const char* type_name()` | 恒返回 `"json"`（写入 `message_base.type`） |
| `topic_` / `transport_` / `queue_size_` | 主题名、传输层、队列大小（默认 10） |

## 4. API 参考

```cpp
publisher() = default;
publisher(std::string topic, std::shared_ptr<transport> transport, size_t queue_size = 10);

void publish(const MsgT& msg);
std::string get_topic() const;
static const char* type_name();
size_t get_queue_size() const;
bool valid() const;
operator bool() const;
```

`publish(msg)` 流程（与实现一致）：
1. `transport_` 为空直接 return。
2. 组装 `message_base{topic_, "json", payload=msg}`。
3. `transport_->publish(topic_, base.serialize())`。

| 函数 | 成功 | 失败 |
|---|---|---|
| `publish` | 消息进入传输层 | transport 为空时**静默丢弃** |
| `valid()` | transport 非空且 topic 非空 | 否则 false |

> ⚠️ `queue_size_` 只是记录值，**当前实现不参与任何队列控制**（各 transport 自带容量配置）。

## 5. 行为详解

| 事项 | 事实 |
|---|---|
| `MsgT` 要求 | 需能赋给 `nlohmann::json`（JSON 可表示）；`std::string` 会成为 JSON 字符串 |
| 默认构造 | `valid()` 为 false，`publish` 无效 |
| 拷贝语义 | 可拷贝；多个副本发布同一 topic 无副作用 |

## 6. 完整示例

```cpp
#include "message/node/node_handle.h"

int main() {
    auto node = message::node::node_handle::create("cam");   // ① 节点
    auto pub = node->advertise<nlohmann::json>("/camera/image", 10);  // ② 创建
    if (pub) {                                                // ③ 有效性检查
        pub.publish({{"frame", 42}});
    }
}
```

## 7. 常见问题

**`advertise` 传的 `queue_size` 有什么用？**
结论：只作为 `get_queue_size()` 的记录值返回；实际控制积压上限的是各传输层（如 `message_queue` 的 `capacity`、http 扇出队列 1024）。依据：`publisher::publish` 实现不读 `queue_size_`。
