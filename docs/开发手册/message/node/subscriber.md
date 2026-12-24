# subscriber 模块手册

> 模块文件：`include/message/node/subscriber.h`（声明 + 全部实现内联在头文件中，无对应 `.cpp`）
> 职责：JSON 订阅者模板——在指定 topic 上注册回调，收到 `message_base` 文档后反序列化为 `MsgT` 交给用户回调。
> 相关：[README.md](../README.md) · [node/message_base.md](./message_base.md) · [node/publisher.md](./publisher.md) · [node/typed_endpoint.md](./typed_endpoint.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：只做 JSON 轨订阅；二进制订阅用 [node/typed_endpoint.md](./typed_endpoint.md) 的 `typed_subscriber`。
- 设计要点：
  1. 可移动、不可拷贝；移动时转移 `sub_id_` 并清零源对象，防止双重注销。
  2. `set_callback` 是**替换语义**：已订阅时先反注册旧回调再用新回调重新订阅，避免双投递。
  3. 反序列化失败静默忽略（吞异常）。

## 2. 引入方式与依赖

```cpp
#include "message/node/subscriber.h"
```

内部引入：`message_base.h`、`transport.h`、`<string>/<functional>/<memory>/<atomic>`。header-only 模板。

## 3. 类型定义

### `template<typename MsgT = nlohmann::json> class subscriber`

| 成员 | 说明 |
|---|---|
| `using Callback = std::function<void(const MsgT&)>` | 用户回调 |
| `subscribed_` | `std::atomic<bool>`，订阅状态 |
| `sub_id_` | transport 层订阅句柄（0=未注册） |

## 4. API 参考

```cpp
subscriber() = default;
subscriber(std::string topic, std::shared_ptr<transport> transport);
~subscriber();                                  // 调 unsubscribe()
subscriber(subscriber&&) noexcept;              // 移动构造
subscriber& operator=(subscriber&&) noexcept;   // 移动赋值

void set_callback(Callback cb);
void subscribe();
void unsubscribe();
std::string get_topic() const;
bool is_subscribed() const;
bool valid() const;
operator bool() const;
```

| 函数 | 行为（与实现一致） |
|---|---|
| `set_callback` | 存回调；若已订阅则 `unsubscribe()` + `do_subscribe()` 重注册 |
| `subscribe` | 已订阅/无 transport/无回调则直接返回；否则 `transport_->subscribe(topic, lambda)` 拿 `sub_id_`，`subscribed_=true` |
| `unsubscribe` | `sub_id_ != 0` 时 `transport_->unsubscribe(sub_id_)` 并清零；`subscribed_=false`。幂等 |
| 回调 lambda | 捕获 `this`：先查 `subscribed_`，再 `message_base::deserialize(data)` → `payload.get<MsgT>()` → 用户回调；**任何异常都吞掉** |

## 5. 行为详解

| 事项 | 事实 |
|---|---|
| ⚠️ lambda 捕获 `this` | 回调体捕获订阅者对象指针；对象析构/移动后 transport 若未注销（依赖 `unsubscribe` 正常工作）会有悬垂风险。`~subscriber`/移动赋值都会先 `unsubscribe`，跨线程场景需保证析构时 transport 不再并发派发 |
| 类型不匹配 | `payload.get<MsgT>()` 抛异常被吞，消息静默丢弃 |
| `transport_->subscribe` 返回 0 | `sub_id_` 为 0 但 `subscribed_` 仍置 true（⚠️ 与 `typed_subscriber` 的校验口径不同） |
| 移动语义 | 移动后源对象 `sub_id_=0`、`subscribed_=false`，避免双重注销 |

## 6. 完整示例

```cpp
#include "message/node/node_handle.h"
#include <iostream>

int main() {
    auto node = message::node::node_handle::create("listener");
    auto sub = node->subscribe<nlohmann::json>("/camera/image",   // ① 创建即订阅
        [](const nlohmann::json& msg) {
            std::cout << "frame=" << msg.value("frame", -1) << "\n";
        });
    if (sub.is_subscribed()) {                                    // ② 状态检查
        // ...
    }
    sub.set_callback([](const nlohmann::json&) {});               // ③ 替换回调（重订阅）
    sub.unsubscribe();                                            // ④ 精确反注册
}
```

## 7. 常见问题

**同一条消息为什么被回调两次？**
结论：`set_callback` 在已订阅状态下会先反注册旧回调再重订阅（替换语义），正常不会双投递；若自己又手动 `subscribe()` 了一次且 transport 不去重，就会两条注册。`subscribe()` 自身有 `subscribed_` 防重入，正确做法是不要绕过它直接调 `transport_->subscribe`。
