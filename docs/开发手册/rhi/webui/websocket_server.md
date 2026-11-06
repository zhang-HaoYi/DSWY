# websocket_server

> 模块文件：`include/rhi/webui/websocket_server.h`（声明） / 无独立 `.cpp`
> 职责：定义 WebSocketFrame、WebSocketServer 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/webui/websocket_server.h` 的职责是：定义 WebSocketFrame、WebSocketServer 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `WebSocketFrame` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `WebSocketServer` | 类型定义与接口 | 具体后端或调用方按接口使用 |

设计要点：


## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/webui/websocket_server.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../../network/tcp_server.hpp` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `functional` | 由源码声明引入 |
| `#include` | `map` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `thread` | 由源码声明引入 |
| `#include` | `atomic` | 由源码声明引入 |
| `#include` | `mutex` | 由源码声明引入 |
| `#include` | `cstdint` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `OpCode`

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `Continuation` | `0x0` | 未提供说明 |
| `Text` | `0x1` | 未提供说明 |
| `Binary` | `0x2` | 未提供说明 |
| `Close` | `0x8` | 未提供说明 |
| `Ping` | `0x9` | 未提供说明 |
| `Pong` | `0xA` | 未提供说明 |

### `struct WebSocketFrame`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `fin` | `bool` | `见定义` | 未提供说明 |
| `opcode` | `uint8_t` | `见定义` | 未提供说明 |
| `mask` | `bool` | `见定义` | 未提供说明 |
| `payload_length` | `uint64_t` | `见定义` | 未提供说明 |
| `masking_key` | `std::vector<uint8_t>` | `见定义` | 未提供说明 |
| `payload` | `std::vector<uint8_t>` | `见定义` | 未提供说明 |

### `class WebSocketServer`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `port_` | `uint16_t` | `见定义` | 未提供说明 |
| `running_` | `std::atomic<bool>` | `见定义` | 未提供说明 |
| `server_` | `std::unique_ptr<network::tcp_server>` | `见定义` | 未提供说明 |
| `clients_` | `std::map<int, std::unique_ptr<network::tcp_client>>` | `见定义` | 未提供说明 |
| `clients_mutex_` | `mutable std::mutex` | `见定义` | 未提供说明 |
| `next_client_id_` | `std::atomic<int>` | `见定义` | 未提供说明 |
| `message_callback_` | `MessageCallback` | `见定义` | 未提供说明 |
| `binary_callback_` | `BinaryCallback` | `见定义` | 未提供说明 |
| `connection_callback_` | `ConnectionCallback` | `见定义` | 未提供说明 |
| `disconnection_callback_` | `DisconnectionCallback` | `见定义` | 未提供说明 |

## 4. API 参考

### `WebSocketServer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `WebSocketServer(uint16_t port = 8080)` | port: uint16_t = 8080 | `构造` | 未提供说明 |
| `~WebSocketServer()` | 无 | `析构` | 未提供说明 |
| `bool start()` | 无 | `bool` | 未提供说明 |
| `void stop()` | 无 | `void` | 未提供说明 |
| `bool is_running() const` | 无 | `bool` | 未提供说明 |
| `void send_text(int client_id, const std::string& message)` | client_id: int, message: const std::string& | `void` | 未提供说明 |
| `void send_binary(int client_id, const std::vector<uint8_t>& data)` | client_id: int, data: const std::vector<uint8_t>& | `void` | 未提供说明 |
| `void broadcast_text(const std::string& message)` | message: const std::string& | `void` | 未提供说明 |
| `void broadcast_binary(const std::vector<uint8_t>& data)` | data: const std::vector<uint8_t>& | `void` | 未提供说明 |
| `void set_message_callback(MessageCallback callback)` | callback: MessageCallback | `void` | 未提供说明 |
| `void set_binary_callback(BinaryCallback callback)` | callback: BinaryCallback | `void` | 未提供说明 |
| `void set_connection_callback(ConnectionCallback callback)` | callback: ConnectionCallback | `void` | 未提供说明 |
| `void set_disconnection_callback(DisconnectionCallback callback)` | callback: DisconnectionCallback | `void` | 未提供说明 |
| `std::vector<int> get_connected_clients() const` | 无 | `std::vector<int>` | 未提供说明 |
| `size_t get_client_count() const` | 无 | `size_t` | 未提供说明 |
| `bool perform_handshake(network::tcp_client* client)` | client: network::tcp_client* | `bool` | 未提供说明 |
| `WebSocketFrame parse_frame(const uint8_t* data, size_t length, size_t& bytes_consumed)` | data: const uint8_t*, length: size_t, bytes_consumed: size_t& | `WebSocketFrame` | 未提供说明 |
| `std::vector<uint8_t> build_frame(OpCode opcode, const std::vector<uint8_t>& payload, bool mask = false)` | opcode: OpCode, payload: const std::vector<uint8_t>&, mask: bool = false | `std::vector<uint8_t>` | 未提供说明 |
| `std::string compute_accept_key(const std::string& client_key)` | client_key: const std::string& | `std::string` | 未提供说明 |
| `private: void handle_client(int client_id, network::tcp_client* client)` | client_id: int, client: network::tcp_client* | `private: void` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `WebSocketServer::WebSocketServer(uint16_t port) : port_(port) , running_(false) , next_client_id_(1)` | uint16_t port) : port_(port) , running_(false) , next_client_id_(1: uint16_t port) : port_(port) , running_(false) , next_client_id_(1 | `构造` | 未提供说明 |
| `WebSocketServer::~WebSocketServer()` | 无 | `WebSocketServer::~` | 未提供说明 |
| `bool WebSocketServer::start()` | 无 | `bool` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(clients_mutex_)` | clients_mutex_: clients_mutex_ | `std::lock_guard<std::mutex>` | 未提供说明 |
| `void WebSocketServer::stop()` | 无 | `void` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(clients_mutex_)` | clients_mutex_: clients_mutex_ | `std::lock_guard<std::mutex>` | 未提供说明 |
| `bool WebSocketServer::is_running()` | 无 | `bool` | 未提供说明 |
| `void WebSocketServer::handle_client(int client_id, network::tcp_client* client)` | client_id: int, client: network::tcp_client* | `void` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(clients_mutex_)` | clients_mutex_: clients_mutex_ | `std::lock_guard<std::mutex>` | 未提供说明 |
| `std::vector<uint8_t> buffer(4096)` | 4096: 4096 | `std::vector<uint8_t>` | 未提供说明 |
| `std::string message(frame.payload.begin(), frame.payload.end())` | frame.payload.begin(): frame.payload.begin(), frame.payload.end(): frame.payload.end() | `std::string` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(clients_mutex_)` | clients_mutex_: clients_mutex_ | `std::lock_guard<std::mutex>` | 未提供说明 |
| `bool WebSocketServer::perform_handshake(network::tcp_client* client)` | client: network::tcp_client* | `bool` | 未提供说明 |
| `std::vector<uint8_t> buffer(2048)` | 2048: 2048 | `std::vector<uint8_t>` | 未提供说明 |
| `std::string request(reinterpret_cast<char*>(buffer.data()), bytes_received)` | reinterpret_cast<char*>(buffer.data()): reinterpret_cast<char*>(buffer.data()), bytes_received: bytes_received | `std::string` | 未提供说明 |
| `WebSocketFrame WebSocketServer::parse_frame(const uint8_t* data, size_t length, size_t& bytes_consumed)` | data: const uint8_t*, length: size_t, bytes_consumed: size_t& | `WebSocketFrame` | 未提供说明 |
| `std::vector<uint8_t> WebSocketServer::build_frame(OpCode opcode, const std::vector<uint8_t>& payload, [[maybe_unused]] bool mask)` | opcode: OpCode, payload: const std::vector<uint8_t>&, mask: [[maybe_unused]] bool | `std::vector<uint8_t>` | 未提供说明 |
| `std::string WebSocketServer::compute_accept_key(const std::string& client_key)` | client_key: const std::string& | `std::string` | 未提供说明 |
| `std::vector<uint8_t> message(combined.begin(), combined.end())` | combined.begin(): combined.begin(), combined.end(): combined.end() | `std::vector<uint8_t>` | 未提供说明 |
| `void WebSocketServer::send_text(int client_id, const std::string& message)` | client_id: int, message: const std::string& | `void` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(clients_mutex_)` | clients_mutex_: clients_mutex_ | `std::lock_guard<std::mutex>` | 未提供说明 |
| `std::vector<uint8_t> payload(message.begin(), message.end())` | message.begin(): message.begin(), message.end(): message.end() | `std::vector<uint8_t>` | 未提供说明 |
| `void WebSocketServer::send_binary(int client_id, const std::vector<uint8_t>& data)` | client_id: int, data: const std::vector<uint8_t>& | `void` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(clients_mutex_)` | clients_mutex_: clients_mutex_ | `std::lock_guard<std::mutex>` | 未提供说明 |
| `void WebSocketServer::broadcast_text(const std::string& message)` | message: const std::string& | `void` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(clients_mutex_)` | clients_mutex_: clients_mutex_ | `std::lock_guard<std::mutex>` | 未提供说明 |
| `std::vector<uint8_t> payload(message.begin(), message.end())` | message.begin(): message.begin(), message.end(): message.end() | `std::vector<uint8_t>` | 未提供说明 |
| `void WebSocketServer::broadcast_binary(const std::vector<uint8_t>& data)` | data: const std::vector<uint8_t>& | `void` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(clients_mutex_)` | clients_mutex_: clients_mutex_ | `std::lock_guard<std::mutex>` | 未提供说明 |
| `void WebSocketServer::set_message_callback(MessageCallback callback)` | callback: MessageCallback | `void` | 未提供说明 |
| `void WebSocketServer::set_binary_callback(BinaryCallback callback)` | callback: BinaryCallback | `void` | 未提供说明 |
| `void WebSocketServer::set_connection_callback(ConnectionCallback callback)` | callback: ConnectionCallback | `void` | 未提供说明 |
| `void WebSocketServer::set_disconnection_callback(DisconnectionCallback callback)` | callback: DisconnectionCallback | `void` | 未提供说明 |
| `std::vector<int> WebSocketServer::get_connected_clients()` | 无 | `std::vector<int>` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(clients_mutex_)` | clients_mutex_: clients_mutex_ | `std::lock_guard<std::mutex>` | 未提供说明 |
| `size_t WebSocketServer::get_client_count()` | 无 | `size_t` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(clients_mutex_)` | clients_mutex_: clients_mutex_ | `std::lock_guard<std::mutex>` | 未提供说明 |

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

