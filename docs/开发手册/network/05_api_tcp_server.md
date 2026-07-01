# API 核心字典 — TCP 服务器

## [S1] 概述

`tcp_server` 提供 TCP 服务器功能，支持监听端口、多客户端管理、数据广播。基于独立的接受线程和回调机制。

## [S2] 类定义

```cpp
class tcp_server {
public:
    tcp_server();
    ~tcp_server();

    // 禁止拷贝和移动
    tcp_server(const tcp_server&) = delete;
    tcp_server& operator=(const tcp_server&) = delete;
    tcp_server(tcp_server&&) = delete;
    tcp_server& operator=(tcp_server&&) = delete;
};
```

## [S3] 服务器控制

### listen

```cpp
socket_result listen(uint16_t port, const std::string& host = "0.0.0.0", int backlog = 128);
```

开始监听指定端口。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `port` | `uint16_t` | - | 监听端口 |
| `host` | `const std::string&` | `"0.0.0.0"` | 绑定地址 |
| `backlog` | `int` | `128` | 等待队列长度 |

### stop

```cpp
socket_result stop();
```

停止服务器。

### is_running

```cpp
bool is_running() const;
```

检查服务器是否正在运行。

### get_port / get_host

```cpp
uint16_t get_port() const;
const std::string& get_host() const;
```

获取监听端口和地址。

### get_active_connections

```cpp
size_t get_active_connections() const;
```

获取当前活跃连接数。

## [S4] 回调设置

### set_on_client_connected

```cpp
void set_on_client_connected(std::function<void(handle_type, const address&)> callback);
```

设置客户端连接回调。

| 参数 | 说明 |
|------|------|
| `handle_type` | 客户端套接字句柄 |
| `const address&` | 客户端地址 |

### set_on_client_disconnected

```cpp
void set_on_client_disconnected(std::function<void(handle_type)> callback);
```

设置客户端断开回调。

### set_on_data_received

```cpp
void set_on_data_received(std::function<void(handle_type, const uint8_t*, size_t)> callback);
```

设置数据接收回调。

| 参数 | 说明 |
|------|------|
| `handle_type` | 客户端套接字句柄 |
| `const uint8_t*` | 数据指针 |
| `size_t` | 数据长度 |

## [S5] 数据广播

### broadcast

```cpp
void broadcast(const uint8_t* data, size_t length);
```

向所有已连接的客户端广播数据。

## [S6] 使用示例

### 基础服务器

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
    
    // 设置客户端断开回调
    server.set_on_client_disconnected([](network::handle_type handle) {
        std::cout << "客户端断开: " << handle << std::endl;
    });
    
    // 设置数据接收回调
    server.set_on_data_received([&server](network::handle_type handle, 
                                           const uint8_t* data, 
                                           size_t length) {
        std::cout << "收到数据，长度: " << length << std::endl;
        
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
    
    // 阻塞等待（实际应用中可能使用事件循环）
    while (server.is_running()) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
}
```

### 多客户端聊天室

```cpp
#include "network/network.hpp"
#include <iostream>
#include <vector>
#include <mutex>

class ChatServer {
public:
    void start(uint16_t port) {
        server_.set_on_client_connected(
            [this](network::handle_type h, const network::address& a) {
                std::lock_guard<std::mutex> lock(clients_mutex_);
                clients_.push_back(h);
                std::cout << "新客户端: " << a.to_string() << std::endl;
            }
        );
        
        server_.set_on_client_disconnected(
            [this](network::handle_type h) {
                std::lock_guard<std::mutex> lock(clients_mutex_);
                clients_.remove(h);
                std::cout << "客户端断开: " << h << std::endl;
            }
        );
        
        server_.set_on_data_received(
            [this](network::handle_type h, const uint8_t* data, size_t len) {
                // 广播给所有客户端
                server_.broadcast(data, len);
            }
        );
        
        server_.listen(port);
    }
    
    void stop() {
        server_.stop();
    }

private:
    network::tcp_server server_;
    std::list<network::handle_type> clients_;
    std::mutex clients_mutex_;
};
```

## [S7] 注意事项

1. **初始化**：使用前必须创建 `network_init` 实例
2. **线程模型**：回调在独立的接受线程中执行，注意数据同步
3. **广播线程安全**：`broadcast()` 本身是线程安全的
4. **优雅关闭**：调用 `stop()` 后会等待所有客户端处理完成
5. **资源释放**：析构时自动停止服务器并关闭所有连接
6. **禁止移动**：服务器不支持移动语义，避免状态不一致
