# Network 网络模块

## 模块概述

Network 模块提供跨平台的网络通信功能，支持 Windows 和 Linux 系统。模块采用面向对象设计，封装了底层套接字操作，提供简洁易用的 API。

### 主要功能

- **跨平台支持**：统一封装 Windows 和 Linux 的网络 API
- **TCP 客户端**：完整的 TCP 客户端实现，支持连接管理、数据收发、回调机制
- **TCP 服务器**：支持多客户端管理、数据广播、连接回调
- **UDP 通信**：支持无连接数据报传输、广播和多播
- **HTTP 客户端**：支持 GET/POST/PUT/DELETE/HEAD/OPTIONS/PATCH，异步调用、重定向、文件上传下载
- **HTTP 服务器**：路径路由（精确/前缀/正则）、中间件、错误处理、优雅关闭
- **异步回调**：基于回调机制的事件处理
- **RAII 管理**：自动管理资源生命周期
- **异常处理**：完善的网络异常类型体系

---

## 核心类/函数

### 核心类

| 类名 | 说明 |
|------|------|
| `network_init` | 网络初始化类，RAII 方式管理网络子系统的初始化和清理 |
| `scoped_connection` | 作用域连接管理，RAII 方式管理连接的生命周期 |
| `socket` | 套接字基类，提供基础套接字操作 |
| `tcp_client` | TCP 客户端类，支持连接、收发、回调 |
| `tcp_server` | TCP 服务器类，支持监听、多客户端管理、广播 |
| `udp_socket` | UDP 套接字类，支持无连接数据报传输 |
| `http_client` | HTTP 客户端，支持 7 种方法、异步、重定向、文件上传下载 |
| `http_server` | HTTP 服务器，支持路由、中间件、错误处理 |
| `http_connection` | HTTP 连接封装，支持 Keep-Alive |
| `http_connection_pool` | HTTP 连接池，线程安全 |
| `http_parser` | HTTP 协议解析器 |
| `multipart_encoder` | Multipart/form-data 编码器 |
| `redirect_handler` | 重定向链路跟踪 |
| `basic_auth` / `bearer_auth` | 鉴权处理器 |

### 核心函数

| 函数 | 说明 |
|------|------|
| `init()` | 初始化网络子系统 |
| `get_instance()` | 获取单例实例 |

---

## 文件结构

| 文件 | 说明 |
|------|------|
| `network.hpp` | 模块主入口，提供初始化和作用域连接管理 |
| `network_compat.hpp` | DSWY_* 规范宏与 MYLIB_* 向后兼容层（三段结构） |
| `types.hpp` | 基础类型定义（协议类型、地址族、套接字状态、配置） |
| `platform.hpp` | 平台抽象层，封装跨平台网络 API |
| `platform_error.hpp` | 平台层领域错误枚举 `platform_error`、`platform_result<T>` 与 `to_dswy_error`（旧名 `to_mylib_error` 内联转发） |
| `socket.hpp` | 套接字基类，提供基础套接字操作 |
| `tcp_client.hpp` | TCP 客户端实现 |
| `tcp_server.hpp` | TCP 服务器实现，支持多客户端管理 |
| `udp_socket.hpp` | UDP 套接字实现 |
| `network_error.hpp` | 网络异常类型定义 |
| `http_api.hpp` | HTTP API 统一入口 |
| `core/http_types.hpp` | HTTP 方法、状态码、MIME 类型 |
| `core/url_parser.hpp` | URL 解析与编码 |
| `core/http_request.hpp` | HTTP 请求模型 |
| `core/http_response.hpp` | HTTP 响应模型 |
| `core/http_parser.hpp` | HTTP 协议解析器 |
| `core/multipart.hpp` | Multipart/form-data 编码 |
| `core/redirect_handler.hpp` | 重定向链路跟踪 |
| `core/auth_handler.hpp` | 鉴权处理器 |
| `core/http_exception.hpp` | HTTP 异常类型 |
| `core/http_connection.hpp` | HTTP 连接封装与连接池 |
| `core/http_sse_stream.hpp` | SSE 流式 POST 扩展 |
| `core/ssl_context.hpp` | SSL/TLS 上下文管理 |
| `core/multicast_discovery.hpp` | UDP 组播发现 |
| `api/http_client.hpp` | HTTP 客户端（7 方法、异步、上传下载） |
| `api/http_server.hpp` | HTTP 服务器（路由、中间件、错误处理） |

---

## 使用示例

### 初始化网络模块

```cpp
#include "network/network.hpp"

int main() {
    // RAII 方式初始化网络子系统
    network::network_init init;
    
    if (!network::network_init::is_initialized()) {
        return -1;
    }
    
    // 网络操作...
    
    return 0;
}
```

### TCP 客户端

```cpp
#include "network/network.hpp"
#include <iostream>

void tcp_client_example() {
    network::network_init init;
    
    network::tcp_client client;
    
    // 设置连接成功回调
    client.set_on_connected([]() {
        std::cout << "已连接到服务器" << std::endl;
    });
    
    // 设置断开连接回调
    client.set_on_disconnected([]() {
        std::cout << "连接已断开" << std::endl;
    });
    
    // 连接服务器
    auto result = client.connect("127.0.0.1", 8080);
    if (!result.success) {
        std::cerr << "连接失败: " << result.error_message << std::endl;
        return;
    }
    
    // 发送数据
    const char* message = "Hello, Server!";
    auto send_result = client.send_data(
        reinterpret_cast<const uint8_t*>(message), 
        strlen(message)
    );
    
    // 接收数据
    uint8_t buffer[1024];
    size_t bytes_received = 0;
    auto recv_result = client.receive_data(buffer, sizeof(buffer), bytes_received);
    
    if (recv_result.success && bytes_received > 0) {
        std::cout << "收到响应: " 
                  << std::string(reinterpret_cast<char*>(buffer), bytes_received) 
                  << std::endl;
    }
    
    // 断开连接
    client.disconnect();
}
```

### TCP 服务器

```cpp
#include "network/network.hpp"
#include <iostream>

void tcp_server_example() {
    network::network_init init;
    
    network::tcp_server server;
    
    // 设置客户端连接回调
    server.set_on_client_connected([](network::handle_type handle, const network::address& addr) {
        std::cout << "客户端连接: " << addr.to_string() << std::endl;
    });
    
    // 设置数据接收回调
    server.set_on_data_received([&server](network::handle_type handle, 
                                           const uint8_t* data, 
                                           size_t length) {
        std::cout << "收到数据长度: " << length << std::endl;
        
        // 回显数据给客户端
        server.broadcast(data, length);
    });
    
    // 开始监听
    auto result = server.listen(8080, "0.0.0.0");
    if (!result.success) {
        std::cerr << "监听失败: " << result.error_message << std::endl;
        return;
    }
    
    std::cout << "服务器启动，监听端口: " << server.get_port() << std::endl;
}
```

### UDP 通信

```cpp
#include "network/network.hpp"
#include <iostream>

void udp_example() {
    network::network_init init;
    
    // 创建 UDP 套接字并绑定端口
    network::udp_socket udp;
    auto bind_result = udp.bind(8888);
    
    if (!bind_result.success) {
        std::cerr << "绑定失败: " << bind_result.error_message << std::endl;
        return;
    }
    
    std::cout << "UDP 套接字已绑定端口: " << udp.get_bound_port() << std::endl;
    
    // 发送数据到指定地址
    network::address dest("127.0.0.1", 9999);
    const char* message = "Hello, UDP!";
    auto send_result = udp.send_to(dest, 
                                    reinterpret_cast<const uint8_t*>(message), 
                                    strlen(message));
    
    // 接收数据
    network::address sender;
    uint8_t buffer[1024];
    size_t bytes_received = 0;
    
    auto recv_result = udp.receive_from(sender, buffer, sizeof(buffer), bytes_received);
    
    if (recv_result.success && bytes_received > 0) {
        std::cout << "收到来自 " << sender.to_string() 
                  << " 的数据: " 
                  << std::string(reinterpret_cast<char*>(buffer), bytes_received) 
                  << std::endl;
    }
}
```

### HTTP 客户端

```cpp
#include "network/http_api.hpp"
#include <iostream>

void http_client_example() {
    network::network_init init;

    // 创建客户端
    network::api::http_client_config config;
    config.base_url = "http://httpbin.org";
    config.follow_redirects = true;
    config.max_redirects = 5;

    network::api::http_client client(config);

    // GET 请求
    auto resp = client.get("/get");
    std::cout << "GET 响应: " << resp.status_code << std::endl;

    // POST JSON
    auto post_resp = client.post("/post", R"({"name":"test"})", "application/json");
    std::cout << "POST 响应: " << post_resp.status_code << std::endl;

    // 异步请求
    auto future = client.get_async("/get");
    auto async_resp = future.get();
    std::cout << "异步响应: " << async_resp.status_code << std::endl;

    // 文件上传
    auto upload_resp = client.upload("/upload", "/path/to/file.txt");
    std::cout << "上传响应: " << upload_resp.status_code << std::endl;

    // 文件下载
    auto dl_result = client.download("/file.zip", "./download.zip");
    std::cout << "下载大小: " << dl_result.file_size << " 字节" << std::endl;
}
```

### HTTP 服务器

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

### HTTP 鉴权

```cpp
#include "network/http_api.hpp"

void auth_example() {
    network::network_init init;

    network::api::http_client_config config;
    config.base_url = "http://api.example.com";

    network::api::http_client client(config);

    // Basic 鉴权
    client.set_auth(std::make_unique<network::http::basic_auth>("user", "pass"));

    // Bearer Token 鉴权
    client.set_auth(std::make_unique<network::http::bearer_auth>("my-token"));

    auto resp = client.get("/protected");
}
```

---

## 依赖关系

### 内部依赖

```
network.hpp
├── types.hpp          (基础类型定义)
├── platform.hpp       (平台抽象层)
├── socket.hpp         (套接字基类)
│   ├── types.hpp
│   ├── platform.hpp
│   └── message/print.hpp
├── tcp_client.hpp     (TCP 客户端)
│   ├── socket.hpp
│   └── platform.hpp
├── tcp_server.hpp     (TCP 服务器)
│   ├── socket.hpp
│   ├── platform.hpp
│   └── thread/pool.hpp
├── udp_socket.hpp     (UDP 套接字)
│   ├── socket.hpp
│   └── platform.hpp
├── network_error.hpp  (异常定义)
│   ├── types.hpp
│   └── config.hpp
└── config.hpp         (库配置)
```

### 外部依赖

| 依赖 | 说明 |
|------|------|
| `thread/pool.hpp` | 线程池模块（TCP 服务器使用） |
| `message/print.hpp` | 日志输出模块 |

### 系统依赖

**Windows:**
- `ws2_32.lib` (Winsock 库)

**Linux:**
- POSIX socket API

---

## 构建与测试

| 项 | 声明 |
|---|---|
| 库目标 | dswy_network |
| 导出宏 | DSWY_API（MYLIB_API 为向后兼容别名，定义于 include/config.hpp） |
| 静态/导出条件 | DSWY_STATIC / DSWY_EXPORTS（MYLIB_STATIC / MYLIB_EXPORTS 兼容别名） |
| HTTPS 条件宏 | DSWY_SSL_ENABLED（MYLIB_SSL_ENABLED 兼容别名，OpenSSL 找到即定义） |
| 调试与条件变量 | DSWY_* 由 cmake/DSWYDebugConfig.cmake 与 include/debug/debug_config.hpp 统一调控 |
| 测试总编译目标 | test_network（聚合 tests/network 下全部测试产物） |
| 单测目标 | test_network_entry、test_network_api、test_http_server_stream、test_ssl_frame_log、test_network_timeout_split |
| 测试输出 | build/tests/<Release|Debug>/network/<目标名>.exe |

---

## 注意事项

1. **初始化**：使用网络模块前必须调用 `network::init()` 或创建 `network::network_init` 实例
2. **平台差异**：Windows 需要链接 `ws2_32.lib`，Linux 无额外依赖
3. **线程安全**：`tcp_server` 的回调在独立线程中执行，注意数据同步
4. **资源释放**：使用 RAII 模式，套接字会在析构时自动关闭