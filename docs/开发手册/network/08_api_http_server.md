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
