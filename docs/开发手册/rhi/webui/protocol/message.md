# message

> 模块文件：`include/rhi/webui/protocol/message.h`（声明） / 无独立 `.cpp`
> 职责：定义 message_header、message 等接口。
> 交叉链接：[rhi 分支总览](../../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/webui/protocol/message.h` 的职责是：定义 message_header、message 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `message_header` | "RHIW" | 具体后端或调用方按接口使用 |
| `message` | "RHIW" | 具体后端或调用方按接口使用 |

设计要点：

- `message_header`："RHIW"
- `message`："RHIW"

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/webui/protocol/message.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../core/webui_types.h` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `cstdint` | 由源码声明引入 |
| `#include` | `cstring` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `message_type`

"RHIW"

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `json_command` | `0x01` | 未提供说明 |
| `binary_data` | `0x02` | 未提供说明 |
| `json_response` | `0x03` | 未提供说明 |
| `error_response` | `0x04` | 未提供说明 |

### `struct message_header`

"RHIW"

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `magic` | `uint32_t` | `见定义` | 未提供说明 |
| `type` | `message_type` | `见定义` | 未提供说明 |
| `payload_size` | `uint32_t` | `见定义` | 未提供说明 |
| `request_id` | `uint64_t` | `见定义` | 未提供说明 |

### `struct message`

"RHIW"

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `header` | `message_header` | `见定义` | 未提供说明 |
| `payload` | `std::vector<uint8_t>` | `见定义` | 未提供说明 |

## 4. API 参考

### `message`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bool is_valid() const` | 无 | `bool` | 未提供说明 |
| `static message create_json_command(uint64_t req_id, const std::vector<uint8_t>& json_data)` | req_id: uint64_t, json_data: const std::vector<uint8_t>& | `message` | 未提供说明 |
| `static message create_json_command(uint64_t req_id, const std::vector<uint8_t>& json_data) { message msg; msg.header.magic = MESSAGE_MAGIC; msg.header.type = message_type::json_command; msg.header.payload_size = static_cast<uint32_t>(json_data.size()); msg.header.request_id = req_id; msg.payload = json_data; return msg; }` | req_id: uint64_t, payload_size: const std::vector<uint8_t>& json_data) { message msg; msg.header.magic = MESSAGE_MAGIC; msg.header.type = message_type::json_command; msg.header. = static_cast<uint32_t>(json_data.size() | `message` | 未提供说明 |
| `static message create_binary_data(uint64_t req_id, uint32_t resource_id, const void* data, size_t size) { message msg; msg.header.magic = MESSAGE_MAGIC; msg.header.type = message_type::binary_data; msg.header.payload_size = static_cast<uint32_t>(4 + size); msg.header.request_id = req_id; msg.payload.resize(4 + size); std::memcpy(msg.payload.data(), &resource_id, 4); std::memcpy(msg.payload.data() + 4, data, size); return msg; }` | req_id: uint64_t, resource_id: uint32_t, data: const void*, request_id: size_t size) { message msg; msg.header.magic = MESSAGE_MAGIC; msg.header.type = message_type::binary_data; msg.header.payload_size = static_cast<uint32_t>(4 + size); msg.header. = req_id; msg.payload.resize(4 + size); std::memcpy(msg.payload.data(), resource_id: &, 4); std::memcpy(msg.payload.data() + 4: 4); std::memcpy(msg.payload.data() + 4, data: data, size: size | `message` | 未提供说明 |
| `msg.payload.resize(4 + size)` | size: 4 + | `msg.payload.` | 未提供说明 |
| `std::memcpy(msg.payload.data(), &resource_id, 4)` | msg.payload.data(): msg.payload.data(), resource_id: &, 4: 4 | `构造` | 未提供说明 |
| `std::memcpy(msg.payload.data() + 4, data, size)` | msg.payload.data() + 4: msg.payload.data() + 4, data: data, size: size | `构造` | 未提供说明 |
| `static message create_response(uint64_t req_id, bool success, const std::vector<uint8_t>& json_data = {}) { message msg; msg.header.magic = MESSAGE_MAGIC; msg.header.type = success ? message_type::json_response : message_type::error_response; msg.header.payload_size = static_cast<uint32_t>(json_data.size()); msg.header.request_id = req_id; msg.payload = json_data; return msg; }` | req_id: uint64_t, success: bool, payload_size: const std::vector<uint8_t>& json_data = {}) { message msg; msg.header.magic = MESSAGE_MAGIC; msg.header.type = success ? message_type::json_response : message_type::error_response; msg.header. = static_cast<uint32_t>(json_data.size() | `message` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bool validate_header(const message_header& h)` | h: const message_header& | `bool` | 消息协议定义 |
| `std::vector<uint8_t> serialize_message(const message& msg)` | msg: const message& | `std::vector<uint8_t>` | 消息协议定义 |
| `std::vector<uint8_t> result(sizeof(message_header) + msg.payload.size())` | sizeof(message_header) + msg.payload.size(): sizeof(message_header) + msg.payload.size() | `std::vector<uint8_t>` | 消息协议定义 |
| `message deserialize_message(const uint8_t* data, size_t size)` | data: const uint8_t*, size: size_t | `message` | 消息协议定义 |

## 5. 行为详解

该模块没有独立实现文件。内联方法的行为以头文件定义为准，后端行为由各后端实现决定。

边界与并发约定：

| 项目 | 约定 |
|---|---|
| 线程 | 源码未声明跨线程安全；调用方按模块自己的生命周期使用 |
| 资源 | 指针或句柄的生命周期由创建方管理 |

## 6. 常见问题

**为什么返回值需要逐项检查？**  
源码没有统一异常通道，失败分支通过 `false`、`nullptr` 或空对象返回。

**头文件中的默认参数是否可以省略？**  
签名中带有默认值的参数可以省略，省略后的行为等同于在调用处显式传入该默认值。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。

