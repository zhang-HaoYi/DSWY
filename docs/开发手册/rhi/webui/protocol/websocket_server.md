# websocket_server

> 模块文件：`include/rhi/webui/protocol/websocket_server.h`（声明） / 无独立 `.cpp`
> 职责：定义 ws_frame、websocket_server 等接口。
> 交叉链接：[rhi 分支总览](../../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/webui/protocol/websocket_server.h` 的职责是：定义 ws_frame、websocket_server 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `ws_frame` | websocket_server.h * @brief WebSocket 服务器实现 * * 基于项目网络模块的 WebSocket 服务器，支持文本和二进制消息 | 具体后端或调用方按接口使用 |
| `websocket_server` | websocket_server.h * @brief WebSocket 服务器实现 * * 基于项目网络模块的 WebSocket 服务器，支持文本和二进制消息 | 具体后端或调用方按接口使用 |

设计要点：

- `ws_frame`：websocket_server.h * @brief WebSocket 服务器实现 * * 基于项目网络模块的 WebSocket 服务器，支持文本和二进制消息
- `websocket_server`：websocket_server.h * @brief WebSocket 服务器实现 * * 基于项目网络模块的 WebSocket 服务器，支持文本和二进制消息

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/webui/protocol/websocket_server.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `cstdint` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `functional` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `atomic` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `ws_opcode`

websocket_server.h * @brief WebSocket 服务器实现 * * 基于项目网络模块的 WebSocket 服务器，支持文本和二进制消息

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `continuation` | `0x0` | 未提供说明 |
| `text` | `0x1` | 未提供说明 |
| `binary` | `0x2` | 未提供说明 |
| `close` | `0x8` | 未提供说明 |
| `ping` | `0x9` | 未提供说明 |
| `pong` | `0xA` | 未提供说明 |

### `struct ws_frame`

websocket_server.h * @brief WebSocket 服务器实现 * * 基于项目网络模块的 WebSocket 服务器，支持文本和二进制消息

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `fin` | `bool` | `false` | 未提供说明 |
| `opcode` | `ws_opcode` | `ws_opcode::text` | 未提供说明 |
| `masked` | `bool` | `false` | 未提供说明 |
| `payload_length` | `uint64_t` | `0` | 未提供说明 |
| `masking_key` | `std::vector<uint8_t>` | `见定义` | 未提供说明 |
| `payload` | `std::vector<uint8_t>` | `见定义` | 未提供说明 |

### `class websocket_server`

websocket_server.h * @brief WebSocket 服务器实现 * * 基于项目网络模块的 WebSocket 服务器，支持文本和二进制消息

无公开字段。

## 4. API 参考

### `websocket_server`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `inline ~websocket_server()` | 无 | `析构` | 未提供说明 |
| `public: inline websocket_server(uint16_t port = 8081) : port_(port) {}` | port: uint16_t = 8081) : port_(port | `public: inline` | 未提供说明 |
| `stop()` | 无 | `构造` | 未提供说明 |
| `inline bool start() { running_ = true; return true; }` | 无 | `bool` | 未提供说明 |
| `inline bool is_running() const { return running_; }` | 无 | `bool` | 未提供说明 |
| `inline void set_message_handler(message_callback cb) { msg_cb_ = std::move(cb); }` | msg_cb_: message_callback cb) { = std::move(cb | `void` | 未提供说明 |
| `msg_cb_ = std::move(cb)` | cb: cb | `msg_cb_ =` | 未提供说明 |
| `inline void set_binary_handler(binary_callback cb) { bin_cb_ = std::move(cb); }` | bin_cb_: binary_callback cb) { = std::move(cb | `void` | 未提供说明 |
| `inline void set_connection_handler(connection_callback cb) { conn_cb_ = std::move(cb); }` | conn_cb_: connection_callback cb) { = std::move(cb | `void` | 未提供说明 |
| `inline void set_disconnection_handler(disconnection_callback cb) { disconn_cb_ = std::move(cb); }` | disconn_cb_: disconnection_callback cb) { = std::move(cb | `void` | 未提供说明 |
| `inline void send_text(uint32_t client_id, const std::string& msg) {}` | client_id: uint32_t, msg: const std::string& | `void` | 未提供说明 |
| `inline void send_binary(uint32_t client_id, const std::vector<uint8_t>& data) {}` | client_id: uint32_t, data: const std::vector<uint8_t>& | `void` | 未提供说明 |
| `inline void broadcast_text(const std::string& msg) {}` | msg: const std::string& | `void` | 未提供说明 |
| `inline void broadcast_binary(const std::vector<uint8_t>& data) {}` | data: const std::vector<uint8_t>& | `void` | 未提供说明 |
| `inline size_t get_client_count() const { return 0; }` | 无 | `size_t` | 未提供说明 |
| `inline std::vector<uint32_t> get_connected_clients() const { return {}; }` | 无 | `std::vector<uint32_t>` | 未提供说明 |
| `inline uint16_t get_port() const { return port_; }` | 无 | `uint16_t` | 未提供说明 |
| `private: inline bool perform_handshake(void* client_socket)` | client_socket: void* | `private: inline bool` | 未提供说明 |
| `inline ws_frame parse_frame(const uint8_t* data, size_t length, size_t& consumed)` | data: const uint8_t*, length: size_t, consumed: size_t& | `ws_frame` | 未提供说明 |
| `inline std::vector<uint8_t> build_frame(ws_opcode opcode, const std::vector<uint8_t>& payload)` | opcode: ws_opcode, payload: const std::vector<uint8_t>& | `std::vector<uint8_t>` | 未提供说明 |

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

