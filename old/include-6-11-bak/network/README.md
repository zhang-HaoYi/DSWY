# Network 网络模块

## 模块概述

Network 模块提供跨平台的网络通信功能，支持 Windows 和 Linux 系统。模块采用面向对象设计，封装了底层套接字操作，提供简洁易用的 API。

### 主要功能

- **跨平台支持**：统一封装 Windows 和 Linux 的网络 API
- **TCP 客户端**：完整的 TCP 客户端实现，支持连接管理、数据收发、回调机制
- **TCP 服务器**：支持多客户端管理、数据广播、连接回调
- **UDP 通信**：支持无连接数据报传输、广播和多播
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
| `types.hpp` | 基础类型定义（协议类型、地址族、套接字状态、配置） |
| `platform.hpp` | 平台抽象层，封装跨平台网络 API |
| `socket.hpp` | 套接字基类，提供基础套接字操作 |
| `tcp_client.hpp` | TCP 客户端实现 |
| `tcp_server.hpp` | TCP 服务器实现，支持多客户端管理 |
| `udp_socket.hpp` | UDP 套接字实现 |
| `network_error.hpp` | 网络异常类型定义 |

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

## 注意事项

1. **初始化**：使用网络模块前必须调用 `network::init()` 或创建 `network::network_init` 实例
2. **平台差异**：Windows 需要链接 `ws2_32.lib`，Linux 无额外依赖
3. **线程安全**：`tcp_server` 的回调在独立线程中执行，注意数据同步
4. **资源释放**：使用 RAII 模式，套接字会在析构时自动关闭
