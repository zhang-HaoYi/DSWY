# http_server

> 模块文件：`include/rhi/webui/http_server.h`（声明） / 无独立 `.cpp`
> 职责：定义 HttpRequest、HttpResponse、HttpServer 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/webui/http_server.h` 的职责是：定义 HttpRequest、HttpResponse、HttpServer 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `HttpRequest` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `HttpResponse` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `HttpServer` | 类型定义与接口 | 具体后端或调用方按接口使用 |

设计要点：


## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/webui/http_server.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../../network/tcp_server.hpp` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `../../file/file.hpp` | 由源码声明引入 |
| `#include` | `functional` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `map` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `thread` | 由源码声明引入 |
| `#include` | `atomic` | 由源码声明引入 |
| `#include` | `mutex` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `struct HttpRequest`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `method` | `std::string` | `见定义` | 未提供说明 |
| `path` | `std::string` | `见定义` | 未提供说明 |
| `version` | `std::string` | `见定义` | 未提供说明 |
| `headers` | `std::map<std::string, std::string>` | `见定义` | 未提供说明 |
| `body` | `std::string` | `见定义` | 未提供说明 |

### `struct HttpResponse`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `status_code` | `int` | `见定义` | 未提供说明 |
| `status_text` | `std::string` | `见定义` | 未提供说明 |
| `headers` | `std::map<std::string, std::string>` | `见定义` | 未提供说明 |
| `body` | `std::vector<uint8_t>` | `见定义` | 未提供说明 |

### `class HttpServer`

无公开字段。

## 4. API 参考

### `HttpResponse`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `static HttpResponse ok(const std::vector<uint8_t>& data, const std::string& content_type = "application/octet-stream")` | data: const std::vector<uint8_t>&, content_type: const std::string& = "application/octet-stream" | `HttpResponse` | 未提供说明 |
| `static HttpResponse not_found()` | 无 | `HttpResponse` | 未提供说明 |
| `static HttpResponse ok(const std::vector<uint8_t>& data, const std::string& content_type = "application/octet-stream") { HttpResponse response; response.status_code = 200; response.status_text = "OK"; response.headers["Content-Type"] = content_type; response.headers["Content-Length"] = std::to_string(data.size()); response.headers["Connection"] = "close"; response.headers["Access-Control-Allow-Origin"] = "*"; response.body = data; return response; }` | data: const std::vector<uint8_t>&, headers: const std::string& content_type = "application/octet-stream") { HttpResponse response; response.status_code = 200; response.status_text = "OK"; response.headers["Content-Type"] = content_type; response.headers["Content-Length"] = std::to_string(data.size() | `HttpResponse` | 未提供说明 |
| `response.headers["Content-Length"] = std::to_string(data.size())` | data.size(): data.size() | `response.headers["Content-Length"] =` | 未提供说明 |
| `static HttpResponse not_found() { HttpResponse response; response.status_code = 404; response.status_text = "Not Found"; response.headers["Content-Type"] = "text/plain"; response.headers["Connection"] = "close"; std::string body = "404 Not Found"; response.body.assign(body.begin(), body.end()); return response; }` | body: ) { HttpResponse response; response.status_code = 404; response.status_text = "Not Found"; response.headers["Content-Type"] = "text/plain"; response.headers["Connection"] = "close"; std::string = "404 Not Found"; response.body.assign(body.begin(), body.end(): body.end() | `HttpResponse` | 未提供说明 |
| `response.body.assign(body.begin(), body.end())` | body.begin(): body.begin(), body.end(): body.end() | `response.body.` | 未提供说明 |
| `static HttpResponse internal_error() { HttpResponse response; response.status_code = 500; response.status_text = "Internal Server Error"; response.headers["Content-Type"] = "text/plain"; response.headers["Connection"] = "close"; std::string body = "500 Internal Server Error"; response.body.assign(body.begin(), body.end()); return response; }` | body: ) { HttpResponse response; response.status_code = 500; response.status_text = "Internal Server Error"; response.headers["Content-Type"] = "text/plain"; response.headers["Connection"] = "close"; std::string = "500 Internal Server Error"; response.body.assign(body.begin(), body.end(): body.end() | `HttpResponse` | 未提供说明 |

### `HttpServer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `HttpServer(uint16_t port = 8080)` | port: uint16_t = 8080 | `构造` | 未提供说明 |
| `~HttpServer()` | 无 | `析构` | 未提供说明 |
| `bool start()` | 无 | `bool` | 未提供说明 |
| `void stop()` | 无 | `void` | 未提供说明 |
| `bool is_running() const` | 无 | `bool` | 未提供说明 |
| `void set_static_directory(const std::string& directory)` | directory: const std::string& | `void` | 未提供说明 |
| `void set_request_callback(const std::string& path, RequestCallback callback)` | path: const std::string&, callback: RequestCallback | `void` | 未提供说明 |
| `void set_default_callback(RequestCallback callback)` | callback: RequestCallback | `void` | 未提供说明 |
| `uint16_t get_port() const` | 无 | `uint16_t` | 未提供说明 |
| `private: void handle_client(network::tcp_client* client)` | client: network::tcp_client* | `private: void` | 未提供说明 |
| `HttpRequest parse_request(const std::string& raw_request)` | raw_request: const std::string& | `HttpRequest` | 未提供说明 |
| `std::string build_response(const HttpResponse& response)` | response: const HttpResponse& | `std::string` | 未提供说明 |
| `std::string get_content_type(const std::string& file_path)` | file_path: const std::string& | `std::string` | 未提供说明 |
| `HttpResponse serve_static_file(const std::string& file_path)` | file_path: const std::string& | `HttpResponse` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `HttpServer::HttpServer(uint16_t port) : port_(port) , running_(false)` | false: uint16_t port) : port_(port) , running_( | `构造` | 未提供说明 |
| `HttpServer::~HttpServer()` | 无 | `HttpServer::~` | 未提供说明 |
| `bool HttpServer::start()` | 无 | `bool` | 未提供说明 |
| `void HttpServer::stop()` | 无 | `void` | 未提供说明 |
| `bool HttpServer::is_running()` | 无 | `bool` | 未提供说明 |
| `void HttpServer::set_static_directory(const std::string& directory)` | directory: const std::string& | `void` | 未提供说明 |
| `void HttpServer::set_request_callback(const std::string& path, RequestCallback callback)` | path: const std::string&, callback: RequestCallback | `void` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(callback_mutex_)` | callback_mutex_: callback_mutex_ | `std::lock_guard<std::mutex>` | 未提供说明 |
| `void HttpServer::set_default_callback(RequestCallback callback)` | callback: RequestCallback | `void` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(callback_mutex_)` | callback_mutex_: callback_mutex_ | `std::lock_guard<std::mutex>` | 未提供说明 |
| `void HttpServer::handle_client(network::tcp_client* client)` | client: network::tcp_client* | `void` | 未提供说明 |
| `std::vector<uint8_t> buffer(8192)` | 8192: 8192 | `std::vector<uint8_t>` | 未提供说明 |
| `std::string raw_request(reinterpret_cast<char*>(buffer.data()), bytes_received)` | reinterpret_cast<char*>(buffer.data()): reinterpret_cast<char*>(buffer.data()), bytes_received: bytes_received | `std::string` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(callback_mutex_)` | callback_mutex_: callback_mutex_ | `std::lock_guard<std::mutex>` | 未提供说明 |
| `HttpRequest HttpServer::parse_request(const std::string& raw_request)` | raw_request: const std::string& | `HttpRequest` | 未提供说明 |
| `std::string HttpServer::build_response(const HttpResponse& response)` | response: const HttpResponse& | `std::string` | 未提供说明 |
| `std::string HttpServer::get_content_type(const std::string& file_path)` | file_path: const std::string& | `std::string` | 未提供说明 |
| `HttpResponse HttpServer::serve_static_file(const std::string& file_path)` | file_path: const std::string& | `HttpResponse` | 未提供说明 |
| `std::ifstream file(full_path, std::ios::binary)` | full_path: full_path, binary: std::ios:: | `std::ifstream` | 未提供说明 |
| `std::vector<uint8_t> content(file_size)` | file_size: file_size | `std::vector<uint8_t>` | 未提供说明 |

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

