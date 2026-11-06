# http_server

> 模块文件：`include/rhi/webui/protocol/http_server.h`（声明） / `src/rhi/webui/http_server.cpp`
> 职责：定义 http_request、http_response、http_server 等接口。
> 交叉链接：[rhi 分支总览](../../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/webui/protocol/http_server.h` 的职责是：定义 http_request、http_response、http_server 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `http_request` | http_server.h * @brief HTTP 服务器实现 * * 基于项目 network::tcp_server 的 HTTP 服务器 | 具体后端或调用方按接口使用 |
| `http_response` | http_server.h * @brief HTTP 服务器实现 * * 基于项目 network::tcp_server 的 HTTP 服务器 | 具体后端或调用方按接口使用 |
| `http_server` | http_server.h * @brief HTTP 服务器实现 * * 基于项目 network::tcp_server 的 HTTP 服务器 | 具体后端或调用方按接口使用 |

设计要点：

- `http_request`：http_server.h * @brief HTTP 服务器实现 * * 基于项目 network::tcp_server 的 HTTP 服务器
- `http_response`：http_server.h * @brief HTTP 服务器实现 * * 基于项目 network::tcp_server 的 HTTP 服务器
- `http_server`：http_server.h * @brief HTTP 服务器实现 * * 基于项目 network::tcp_server 的 HTTP 服务器

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/webui/protocol/http_server.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../../../network/network.hpp` | 由源码声明引入 |
| `#include` | `cstdint` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `map` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `functional` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `thread` | 由源码声明引入 |

实现文件：

- `src/rhi/webui/http_server.cpp`

链接目标：`mylib_rhi`。

## 3. 类型定义

### `struct http_request`

http_server.h * @brief HTTP 服务器实现 * * 基于项目 network::tcp_server 的 HTTP 服务器

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `method` | `std::string` | `见定义` | 未提供说明 |
| `path` | `std::string` | `见定义` | 未提供说明 |
| `version` | `std::string` | `见定义` | 未提供说明 |
| `headers` | `std::map<std::string, std::string>` | `见定义` | 未提供说明 |
| `body` | `std::string` | `见定义` | 未提供说明 |

### `struct http_response`

http_server.h * @brief HTTP 服务器实现 * * 基于项目 network::tcp_server 的 HTTP 服务器

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `status_code` | `int` | `200` | 未提供说明 |
| `status_text` | `std::string` | `"OK"` | 未提供说明 |
| `headers` | `std::map<std::string, std::string>` | `见定义` | 未提供说明 |
| `body` | `std::vector<uint8_t>` | `见定义` | 未提供说明 |

### `class http_server`

http_server.h * @brief HTTP 服务器实现 * * 基于项目 network::tcp_server 的 HTTP 服务器

无公开字段。

## 4. API 参考

### `http_response`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `static http_response ok(const std::string& content_type = "text/plain")` | content_type: const std::string& = "text/plain" | `http_response` | 未提供说明 |
| `static http_response not_found()` | 无 | `http_response` | 未提供说明 |
| `static http_response internal_error() { http_response resp; resp.status_code = 500; resp.status_text = "Internal Server Error"; resp.headers["Content-Type"] = "text/plain"; return resp; }` | 无 | `http_response` | 未提供说明 |

### `http_server`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~http_server()` | 无 | `析构` | 未提供说明 |
| `bool start()` | 无 | `bool` | 未提供说明 |
| `void stop()` | 无 | `void` | 未提供说明 |
| `bool is_running() const` | 无 | `bool` | 未提供说明 |
| `void set_request_handler(request_handler handler)` | handler: request_handler | `void` | 未提供说明 |
| `void set_static_directory(const std::string& dir)` | dir: const std::string& | `void` | 未提供说明 |
| `uint16_t get_port() const` | 无 | `uint16_t` | 未提供说明 |
| `public: http_server(uint16_t port = 8080)` | port: uint16_t = 8080 | `public:` | 未提供说明 |
| `private: void handle_client(network::handle_type client_socket, const network::address& addr)` | client_socket: network::handle_type, addr: const network::address& | `private: void` | 未提供说明 |
| `http_request parse_request(const std::string& raw_request)` | raw_request: const std::string& | `http_request` | 未提供说明 |
| `std::string build_response(const http_response& response)` | response: const http_response& | `std::string` | 未提供说明 |
| `std::string get_content_type(const std::string& file_path)` | file_path: const std::string& | `std::string` | 未提供说明 |
| `http_response serve_static_file(const std::string& file_path)` | file_path: const std::string& | `http_response` | 未提供说明 |

## 5. 行为详解

实现路径：

- `src/rhi/webui/http_server.cpp`

实现函数清单：

| 函数 | 返回 | 实现文件 |
|---|---|---|
| `bool http_server::start()` | `bool` | `src/rhi/webui/http_server.cpp` |
| `void http_server::stop()` | `void` | `src/rhi/webui/http_server.cpp` |
| `bool http_server::is_running()` | `bool` | `src/rhi/webui/http_server.cpp` |
| `void http_server::set_request_handler(request_handler handler)` | `void` | `src/rhi/webui/http_server.cpp` |
| `void http_server::set_static_directory(const std::string& dir)` | `void` | `src/rhi/webui/http_server.cpp` |
| `void http_server::handle_client(network::handle_type client_socket, const network::address& addr)` | `void` | `src/rhi/webui/http_server.cpp` |
| `network::tcp_client client(client_socket, addr)` | `network::tcp_client` | `src/rhi/webui/http_server.cpp` |
| `http_request http_server::parse_request(const std::string& raw_request)` | `http_request` | `src/rhi/webui/http_server.cpp` |
| `std::string http_server::build_response(const http_response& response)` | `std::string` | `src/rhi/webui/http_server.cpp` |
| `std::string http_server::get_content_type(const std::string& file_path)` | `std::string` | `src/rhi/webui/http_server.cpp` |
| `http_response http_server::serve_static_file(const std::string& file_path)` | `http_response` | `src/rhi/webui/http_server.cpp` |
| `std::ifstream file(full_path, std::ios::binary)` | `std::ifstream` | `src/rhi/webui/http_server.cpp` |

实现中的返回值约定：

| 失败点 | 典型返回 | 备注 |
|---|---|---|
| 参数或资源创建失败 | `false`、`nullptr` 或空对象 | 具体分支以实现文件为准 |
| 后端调用失败 | 对应错误返回值 | 后端相关分支保留在实现文件 |
| 同步等待失败 | `false` | 需要调用方检查返回值 |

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

