# API 核心字典 — HTTP 服务器

## [S1] 概述

`http_server` 提供轻量级 HTTP 服务器功能，支持路径路由（精确匹配、前缀匹配、正则匹配）、中间件、错误处理、优雅关闭。

## [S2] 配置结构

### http_server_config

```cpp
struct http_server_config {
    std::string host = "0.0.0.0";   ///< 绑定地址
    uint16_t port = 8080;           ///< 监听端口
    int backlog = 128;              ///< 等待队列长度
    uint32_t max_request_size = 10 * 1024 * 1024;  ///< 最大请求体大小（10MB）
    std::string server_name = "MyLib-HTTP/1.0";    ///< Server 名称
};
```

## [S3] 类型定义

### http_handler_fn

```cpp
using http_handler_fn = std::function<network::http::response(const network::http::request& req)>;
```

请求处理器类型。

### error_handler_fn

```cpp
using error_handler_fn = std::function<network::http::response(const network::http::request& req,
                                                               int status_code,
                                                               const std::string& message)>;
```

错误处理器类型。

### route_match_type

```cpp
enum class route_match_type : uint8_t {
    exact,      ///< 精确匹配
    prefix,     ///< 前缀匹配
    regex       ///< 正则匹配
};
```

路由匹配类型。

### route_entry

```cpp
struct route_entry {
    std::string pattern;                    ///< 匹配模式
    route_match_type match_type;            ///< 匹配类型
    network::http::method method;           ///< HTTP 方法
    http_handler_fn handler;                ///< 处理器
};
```

路由条目。

## [S4] 类定义

```cpp
class http_server {
public:
    explicit http_server(const http_server_config& config = {});
    ~http_server();

    http_server(const http_server&) = delete;
    http_server& operator=(const http_server&) = delete;
    http_server(http_server&&) = delete;
    http_server& operator=(http_server&&) = delete;
};
```

## [S5] 路由注册

### get

```cpp
void get(const std::string& path, http_handler_fn handler,
         route_match_type match_type = route_match_type::exact);
```

注册 GET 路由。

### post

```cpp
void post(const std::string& path, http_handler_fn handler,
          route_match_type match_type = route_match_type::exact);
```

注册 POST 路由。

### put

```cpp
void put(const std::string& path, http_handler_fn handler,
         route_match_type match_type = route_match_type::exact);
```

注册 PUT 路由。

### del

```cpp
void del(const std::string& path, http_handler_fn handler,
         route_match_type match_type = route_match_type::exact);
```

注册 DELETE 路由。

### route

```cpp
void route(const std::string& path, network::http::method method,
           http_handler_fn handler,
           route_match_type match_type = route_match_type::exact);
```

注册任意方法路由。

## [S6] 中间件

### use

```cpp
void use(http_handler_fn middleware);
```

注册中间件，所有路由前执行。

## [S7] 错误处理

### set_error_handler

```cpp
void set_error_handler(error_handler_fn handler);
```

设置自定义错误处理器。

## [S8] 服务器控制

### start

```cpp
bool start();
```

启动服务器（非阻塞）。

### stop

```cpp
void stop();
```

停止服务器（优雅关闭）。

### wait

```cpp
void wait();
```

等待服务器停止。

### is_running

```cpp
bool is_running() const;
```

检查服务器是否正在运行。

### active_connections

```cpp
size_t active_connections() const;
```

获取活跃连接数。

## [S9] 使用示例

### 基础服务器

```cpp
#include "network/http_api.hpp"
#include <iostream>

void http_server_example() {
    network::network_init init;

    network::api::http_server_config config;
    config.host = "0.0.0.0";
    config.port = 8080;

    network::api::http_server server(config);

    // 注册路由
    server.get("/hello", [](const network::http::request& req) {
        network::http::response resp;
        resp.status_code = 200;
        resp.body = "Hello, World!";
        return resp;
    });

    server.post("/echo", [](const network::http::request& req) {
        network::http::response resp;
        resp.status_code = 200;
        resp.body = req.body;
        return resp;
    });

    // 启动服务器
    if (server.start()) {
        std::cout << "服务器启动: http://0.0.0.0:8080" << std::endl;
        server.wait(); // 阻塞等待
    }
}
```

### 路由匹配

```cpp
// 精确匹配
server.get("/api/users", handler);

// 前缀匹配
server.get("/api/", handler, network::api::route_match_type::prefix);

// 正则匹配
server.get("/user/([0-9]+)", handler, network::api::route_match_type::regex);
```

### 中间件

```cpp
// 日志中间件
server.use([](const network::http::request& req) -> network::http::response {
    std::cout << req.method << " " << req.path << std::endl;
    
    // 返回空响应，继续处理后续路由
    network::http::response resp;
    resp.status_code = 200;
    return resp;
});

// 认证中间件
server.use([](const network::http::request& req) -> network::http::response {
    auto it = req.headers.find("Authorization");
    if (it == req.headers.end()) {
        network::http::response resp;
        resp.status_code = 401;
        resp.body = "Unauthorized";
        return resp;
    }
    
    network::http::response resp;
    resp.status_code = 200;
    return resp;
});
```

### 错误处理

```cpp
server.set_error_handler([](const network::http::request& req,
                             int status_code,
                             const std::string& message) {
    network::http::response resp;
    resp.status_code = status_code;
    resp.body = "Error: " + message;
    resp.headers["Content-Type"] = "text/plain";
    return resp;
});
```

### RESTful API 示例

```cpp
// 获取用户列表
server.get("/api/users", [](const network::http::request& req) {
    network::http::response resp;
    resp.status_code = 200;
    resp.body = R"([{"id":1,"name":"Alice"},{"id":2,"name":"Bob"}])";
    resp.headers["Content-Type"] = "application/json";
    return resp;
});

// 创建用户
server.post("/api/users", [](const network::http::request& req) {
    network::http::response resp;
    resp.status_code = 201;
    resp.body = R"({"id":3,"name":"Charlie"})";
    resp.headers["Content-Type"] = "application/json";
    return resp;
});

// 删除用户
server.del("/api/users/1", [](const network::http::request& req) {
    network::http::response resp;
    resp.status_code = 204;
    return resp;
});
```

## [S10] 注意事项

1. **初始化**：使用前必须创建 `network_init` 实例
2. **路由顺序**：路由按注册顺序匹配，先匹配先执行
3. **中间件顺序**：中间件按注册顺序执行
4. **线程安全**：路由注册应在服务器启动前完成
5. **优雅关闭**：`stop()` 会等待正在处理的请求完成
6. **请求大小限制**：默认最大请求体 10MB，可配置

7. **`method::get` 注册项匹配任意 HTTP 方法（重要）**：`find_handler` 的方法判定是
   `if (entry.method != method::get && entry.method != req.method_) continue;`
   —— 即 **用 `get()`（或 `route(..., method::get, ...)`）注册的条目，对 GET/POST/PUT/DELETE/PATCH/HEAD/… 全部方法都命中**，不会因方法不符而跳过。
   后果与写法：
   - 需要「同路径不同方法」或「方法不符返 405」的接口，**必须用 `get()` 注册，再在 handler 内自行判断 `req.method_`**，需要时返回 405 并带 `Allow` 头（例：`resp.status_code = 405; resp.headers["Allow"] = "GET, HEAD";`）。
   - 反之，用 `post()`/`put()`/`del()` 注册的条目只匹配该具体方法：非该方法的请求**不会**命中的该 handler，而是继续向后匹配（通常落到 404 兜底），**不会自动产生 405**。
   - 示例（方法自判 + 405）：

     ```cpp
     server.get("/api/me", [](const network::http::request& req) {
         if (req.method_ != network::http::method::get &&
             req.method_ != network::http::method::head) {
             network::http::response resp;
             resp.status_code = 405;
             resp.headers["Allow"] = "GET, HEAD";
             resp.body = R"({"ok":false,"error":"method_not_allowed"})";
             return resp;
         }
         network::http::response resp;
         resp.status_code = 200;
         return resp;
     });
     ```

8. **`route_match_type::prefix` 是裸前缀匹配，不带段边界（重要）**：前缀判定是
   `matched = (path.find(entry.pattern) == 0);`
   —— 纯字符串前缀，**不要求 pattern 后紧跟 `/` 或字符串结束**。故用 `/admin` 注册 prefix 路由会同时吞掉
   `/administrator`、`/adminx`、`/admin-extra` 等。
   后果与写法：
   - 需要「段边界」语义时，**必须在 handler 内自行判断**（如 `path == "/admin" || path.compare(0, 7, "/admin/") == 0`），或把 pattern 写成带尾斜杠的 `/admin/` 并单独为 `/admin` 注册一条精确路由。
   - 注册顺序仍然是「先注册先匹配」，裸前缀会把后续更具体的前缀路由遮蔽（`/a/` 先于 `/a/b/` 注册时，`/a/b/x` 落到 `/a/` 的 handler）。
   - 同理，`/` 作为 prefix 会匹配**所有**路径（用于兜底 404 时要确保它最后注册）。

9. **HEAD 请求不剥离响应体，Content-Length 恒按 body 尺寸写（重要）**：库的 `send_response`
   （src/network/api/http_server.cpp:245-269）没有 HEAD 分支——无论请求方法是什么，
   都无条件执行 `headers["Content-Length"] = std::to_string(resp.body.size())`（:257）并
   恒写 `oss << "\r\n" << resp.body`（:264）。
   后果：对 HEAD 请求返回了「有 Content-Length 却带响应体」的报文，严格 HTTP 客户端（如 Node http）
   会报 `HPE_INVALID_CONSTANT` 解析错误。
   规避：在 handler 内自判请求方法并清空 body：

   ```cpp
   server.get("/api/me", [](const network::http::request& req) {
       network::http::response resp;
       resp.status_code = 200;
       resp.body = R"({"ok":true})";
       if (req.method_ == network::http::method::head) {
           resp.body.clear();   // 库不代剥，需 handler 自行清空
       }
       return resp;
   });
   ```

   口径说明（以 :257 实际行为为准）：清空 body 后 `Content-Length` 自动变成 `0`，
   与实际发送的空 body 自洽，客户端可接受；但 handler **无法**预先写入原始资源的
   Content-Length——:257 会无条件覆盖 handler 设置的 `Content-Length` 头。若必须
   回报原尺寸，需在库侧为 `send_response` 增加 HEAD 分支（当前版本不支持）。
