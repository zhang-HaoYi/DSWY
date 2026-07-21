# API 核心字典 — TCP 客户端

## [S1] 概述

`tcp_client` 提供 TCP 客户端功能，支持连接服务器、数据收发、回调机制。继承自 `socket` 基类。

## [S2] 类定义

```cpp
class tcp_client : public socket {
public:
    tcp_client();
    explicit tcp_client(handle_type existing_socket, const address& remote_address);
    ~tcp_client() override;

    // 禁止拷贝，允许移动
    tcp_client(const tcp_client&) = delete;
    tcp_client& operator=(const tcp_client&) = delete;
    tcp_client(tcp_client&& other) noexcept;
    tcp_client& operator=(tcp_client&& other) noexcept;
};
```

## [S3] 连接管理

### connect

```cpp
platform_result<void> connect(const std::string& host, uint16_t port);
platform_result<void> connect(const address& addr);
```

连接到远程服务器。

| 参数 | 类型 | 说明 |
|------|------|------|
| `host` | `const std::string&` | 主机地址（IP 或域名，如 `"example.com"` 或 `"192.168.1.1"`） |
| `port` | `uint16_t` | 端口号 |
| `addr` | `const address&` | 服务器地址结构 |

**DNS 解析**：当 `host` 参数为域名格式（包含 `.` 但非纯 IP 地址）时，自动调用 `getaddrinfo` 进行 DNS 解析。支持 IPv4 域名，遍历所有解析结果尝试连接。

**DNS 重试机制**（v1.8.9新增）：
- **3次递增重试**：DNS解析失败时自动重试，第1次等待500ms，第2次等待1000ms
- **最后一次清理DNS缓存**：第3次重试前执行`ipconfig /flushdns`（Windows平台）并等待2秒
- **依赖communication模块**：使用`comm::shell()`执行系统命令
- **日志输出**：重试尝试使用`MES::_war`级别，等待时间使用`MES::_log`级别

**返回值**：`platform_result<void>`，成功时 `ok()` 返回 true，失败时包含错误码和描述。

### disconnect

```cpp
socket_result disconnect();
```

断开连接。

### is_connected

```cpp
bool is_connected() const override;
```

检查是否已连接。

### get_remote_address

```cpp
const address& get_remote_address() const;
```

获取远程地址。

## [S4] 数据收发

### send_data

```cpp
socket_result send_data(const uint8_t* data, size_t length);
```

发送数据。

| 参数 | 类型 | 说明 |
|------|------|------|
| `data` | `const uint8_t*` | 数据指针 |
| `length` | `size_t` | 数据长度 |

### receive_data

```cpp
socket_result receive_data(uint8_t* buffer, size_t buffer_size, size_t& bytes_received) const;
```

接收数据。

| 参数 | 类型 | 说明 |
|------|------|------|
| `buffer` | `uint8_t*` | 接收缓冲区 |
| `buffer_size` | `size_t` | 缓冲区大小 |
| `bytes_received` | `size_t&` | 实际接收字节数（输出） |

### receive_all

```cpp
socket_result receive_all(uint8_t* buffer, size_t buffer_size, size_t& bytes_received, uint32_t timeout_ms = 3000) const;
```

接收指定大小的数据，支持超时。

| 参数 | 类型 | 说明 |
|------|------|------|
| `buffer` | `uint8_t*` | 接收缓冲区 |
| `buffer_size` | `size_t` | 缓冲区大小 |
| `bytes_received` | `size_t&` | 实际接收字节数（输出） |
| `timeout_ms` | `uint32_t` | 超时时间（毫秒），默认 3000 |

## [S5] 回调设置

### set_on_connected

```cpp
void set_on_connected(std::function<void()> callback);
```

设置连接成功回调。

### set_on_disconnected

```cpp
void set_on_disconnected(std::function<void()> callback);
```

设置断开连接回调。

## [S6] 使用示例

### 基础连接

```cpp
#include "network/network.hpp"
#include <iostream>

void tcp_client_example() {
    network::network_init init;
    
    network::tcp_client client;
    
    // 设置回调
    client.set_on_connected([]() {
        std::cout << "已连接到服务器" << std::endl;
    });
    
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
    
    if (!send_result.success) {
        std::cerr << "发送失败: " << send_result.error_message << std::endl;
    }
    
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

### 带超时的接收

```cpp
// 接收数据，超时 5 秒
uint8_t buffer[4096];
size_t received = 0;
auto result = client.receive_all(buffer, sizeof(buffer), received, 5000);

if (!result.success) {
    if (result.error_code == WSAETIMEDOUT) {  // Windows
        std::cout << "接收超时" << std::endl;
    }
}
```

### 移动语义

```cpp
// 创建客户端并移动
network::tcp_client client1;
client1.connect("127.0.0.1", 8080);

// 移动到 client2
network::tcp_client client2 = std::move(client1);

// client1 不再可用，client2 持有连接
client2.send_data(data, length);
```

## [S7] 注意事项

1. **初始化**：使用前必须创建 `network_init` 实例或调用 `init()`
2. **线程安全**：单个 `tcp_client` 实例不应多线程并发使用
3. **回调线程**：回调在调用线程中执行，非独立线程
4. **资源释放**：析构时自动关闭套接字，也可手动调用 `disconnect()`
5. **移动后状态**：移动后的对象处于有效但未连接状态
6. **DNS 解析**：域名解析使用系统 `getaddrinfo`，依赖系统 DNS 配置，可能有缓存延迟
