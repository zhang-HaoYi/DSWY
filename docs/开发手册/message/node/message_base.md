# message_base 模块手册

> 模块文件：`include/message/node/message_base.h`（声明 + 全部实现内联在头文件中，无对应 `.cpp`）
> 职责：通信消息基类——topic/type/payload 的 JSON 封装，以及 topic 名归一化工具 `normalize_name`。
> 相关：[README.md](../README.md) · [node/transport.md](./transport.md)（传输层收发的是 `serialize()` 的字符串）· [node/publisher.md](./publisher.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：只做"结构体 ↔ JSON 字符串"，不含传输、不含类型转换（类型转换在 [node/typed_payload.md](./typed_payload.md)）。
- 设计要点：
  1. 负载容器是 `nlohmann::json`，任意 JSON 值均可携带。
  2. topic/service 两套信封：普通消息 `{topic,type,payload}`，服务请求 `{service,type,request}`、响应 `{response,ok}`。

## 2. 引入方式与依赖

```cpp
#include "message/node/message_base.h"
```

内部引入：`<string>`、`<nlohmann/json.hpp>`、`../../config.hpp`。header-only；需链接/包含 nlohmann_json。

## 3. 类型定义

### 3.1 `inline std::string normalize_name(const std::string& name)`

去掉开头连续 `/`（`"/a"`、`"//a"` → `"a"`）；内部 `while` 循环，空串返回空串。这是全模块 topic/服务名的统一归一化口径。

### 3.2 `struct message::node::message_base`

| 字段 | 类型 | 说明 |
|---|---|---|
| `topic` | `std::string` | 主题/服务名（如 `/camera/image`） |
| `type` | `std::string` | 消息类型标识（如 `"json"`） |
| `payload` | `nlohmann::json` | 负载 |

## 4. API 参考

全部为内联成员，无失败返回值（除反序列化抛异常）：

| 签名 | JSON 文档结构 |
|---|---|
| `std::string serialize() const` | `{"topic":…,"type":…,"payload":…}` |
| `static message_base deserialize(const std::string& raw)` | 读 `topic`（缺省 `""`）、`type`（缺省 `"json"`）、`payload`（缺省 `{}`） |
| `std::string serialize_request() const` | `{"service":topic,"type":…,"request":payload}` |
| `static message_base deserialize_request(const std::string& raw)` | 读 `service`→`topic`、`type`、`request`→`payload` |
| `std::string serialize_response() const` | `{"response":payload,"ok":true}` |
| `static message_base deserialize_response(const std::string& raw)` | 读 `response`→`payload`（`topic`/`type` 不填） |

## 5. 行为详解

| 事项 | 事实 |
|---|---|
| ⚠️ 异常 | `deserialize*` 用 `nlohmann::json::parse(raw)`：非法 JSON **抛解析异常**；`doc.value(...)` 对类型不匹配也可能抛。库内调用方（subscriber/service）已 try/catch，直接调用需自行捕获 |
| 缺字段 | `value(key, default)` 语义：缺 `topic`→`""`，缺 `type`→`"json"`，缺 `payload`→`{}` |
| `deserialize_response` | 只回填 `payload`，`topic`/`type` 保持默认空/`""`（⚠️ `type` 此时是空串而非 `"json"`） |
| 归一化边界 | `normalize_name` 只去**开头**的 `/`，中间/结尾的 `/` 保留 |

## 6. 完整示例

```cpp
#include "message/node/message_base.h"
#include <iostream>

int main() {
    message::node::message_base msg;
    msg.topic = "/robot/odom";
    msg.type  = "json";
    msg.payload = {{"x", 1.5}};                 // ① 填充负载

    std::string wire = msg.serialize();          // ② 序列化
    try {
        auto back = message::node::message_base::deserialize(wire);  // ③ 反序列化
        std::cout << back.topic << " " << back.payload.dump() << "\n";
    } catch (const std::exception& e) {
        std::cout << "parse error: " << e.what() << "\n";   // 非法 JSON 走这里
    }
    std::cout << message::node::normalize_name("//a/b") << "\n";  // "a/b"
}
```

预期输出：

```text
/robot/odom {"x":1.5}
a/b
```

## 7. 常见问题

**`normalize_name` 和 `fragment_topic_key` 一样吗？**
结论：等价——都去掉全部前导 `/`。`fragment_codec.h` 里另有内联 `fragment_topic_key`（统计表键），两者口径一致，见 [node/fragment_codec.md §3](./fragment_codec.md)。
