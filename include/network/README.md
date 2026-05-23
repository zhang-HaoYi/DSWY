# Network 网络模块

## 模块概述

Network 模块提供跨平台的网络通信功能，支持 Windows 和 Linux 系统。模块采用面向对象设计，封装了底层套接字操作，提供简洁易用的 API。

### 核心特性

- **跨平台支持**：统一封装 Windows 和 Linux 的网络 API
- **TCP 通信**：完整的 TCP 客户端和服务器实现
- **UDP 通信**：支持无连接数据报传输
- **异步回调**：基于回调机制的事件处理
- **RAII 管理**：自动管理资源生命周期
- **异常处理**：完善的网络异常类型体系

---

## 文件结构

| 文件 | 说明 |
|------|------|
| `network.hpp` | 模块主入口，提供初始化和作用域连接管理 |
| `types.hpp` | 基础类型定义（协议类型、地址族、套接字状态、配置） |
| `platform.hpp` | 平台抽象层，封装跨平台网络 API |
| `socket.hpp` | 套接字基类，提供基础套接字操作 |
| `tcp_client.hpp` | TCP 客户端实现 |
| `tcp_server.hpp` | TCP 服务器实现，支持多客户端管理 |
| `udp_socket.hpp` | UDP 套接字实现 |
| `network_error.hpp` | 网络异常类型定义 |

---

## 快速开始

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

---

## 使用示例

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
#include <unordered_map>

void tcp_server_example() {
    network::network_init init;
    
    network::tcp_server server;
    
    // 设置客户端连接回调
    server.set_on_client_connected([](network::handle_type handle, const network::address& addr) {
        std::cout << "客户端连接: " << addr.to_string() << std::endl;
    });
    
    // 设置客户端断开回调
    server.set_on_client_disconnected([](network::handle_type handle) {
        std::cout << "客户端断开: " << handle << std::endl;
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
    std::cout << "活跃连接数: " << server.get_active_connections() << std::endl;
    
    // 运行中...
    // server.stop(); // 停止服务器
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
    
    // 设置数据接收回调
    udp.set_on_data_received([](const network::address& sender, 
                                 const uint8_t* data, 
                                 size_t length) {
        std::cout << "收到来自 " << sender.to_string() 
                  << " 的数据，长度: " << length << std::endl;
    });
    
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
    
    // 解除绑定
    udp.unbind();
}
```

### 套接字配置

```cpp
#include "network/network.hpp"

void socket_config_example() {
    network::network_init init;
    
    // 创建自定义配置
    network::socket_config config;
    config.non_blocking = true;      // 非阻塞模式
    config.reuse_address = true;     // 地址重用
    config.reuse_port = true;        // 端口重用
    config.keep_alive = true;        // 启用保活
    config.send_buffer_size = 65536; // 发送缓冲区大小
    config.recv_buffer_size = 65536; // 接收缓冲区大小
    config.timeout_ms = 5000;        // 超时时间 5 秒
    
    // 使用配置创建套接字
    network::tcp_client client(network::protocol_type::tcp, config);
}
```

### 异常处理

```cpp
#include "network/network.hpp"
#include <iostream>

void exception_example() {
    network::network_init init;
    
    network::tcp_client client;
    
    try {
        client.connect("invalid.host.example", 8080);
    } 
    catch (const network::connection_refused_exception& e) {
        std::cerr << "连接被拒绝: " << e.what() << std::endl;
    }
    catch (const network::connection_timeout_exception& e) {
        std::cerr << "连接超时: " << e.what() << std::endl;
    }
    catch (const network::socket_exception& e) {
        std::cerr << "套接字错误: " << e.what() 
                  << ", 错误码: " << e.error_code() << std::endl;
    }
    catch (const network::network_exception& e) {
        std::cerr << "网络错误: " << e.what() << std::endl;
    }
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

## API 参考

### 类型定义 (types.hpp)

```cpp
// 协议类型
enum class protocol_type : uint8_t {
    tcp,    // TCP 协议
    udp     // UDP 协议
};

// 地址族
enum class address_family : uint8_t {
    ipv4,       // IPv4
    ipv6,       // IPv6
    unspecified // 未指定
};

// 套接字状态
enum class socket_state : uint8_t {
    closed,     // 已关闭
    opening,    // 正在打开
    opened,     // 已打开
    listening,  // 正在监听
    connected,  // 已连接
    error       // 错误
};

// 套接字配置
struct socket_config {
    bool non_blocking = false;      // 非阻塞模式
    bool reuse_address = true;      // 地址重用
    bool reuse_port = false;        // 端口重用
    bool keep_alive = false;        // 保活机制
    uint32_t send_buffer_size = 0;  // 发送缓冲区大小
    uint32_t recv_buffer_size = 0;  // 接收缓冲区大小
    uint32_t timeout_ms = 0;        // 超时时间
};
```

### 异常类型 (network_error.hpp)

| 异常类型 | 说明 |
|----------|------|
| `network_exception` | 网络异常基类 |
| `socket_exception` | 套接字异常 |
| `connection_refused_exception` | 连接被拒绝 |
| `connection_timeout_exception` | 连接超时 |
| `connection_reset_exception` | 连接重置 |
| `would_block_exception` | 操作将阻塞 |
| `invalid_socket_exception` | 无效套接字 |

---

## 注意事项

1. **初始化**：使用网络模块前必须调用 `network::init()` 或创建 `network::network_init` 实例
2. **平台差异**：Windows 需要链接 `ws2_32.lib`，Linux 无额外依赖
3. **线程安全**：`tcp_server` 的回调在独立线程中执行，注意数据同步
4. **资源释放**：使用 RAII 模式，套接字会在析构时自动关闭
