# API 核心字典 — UDP 套接字

## [S1] 概述

`udp_socket` 提供 UDP 无连接数据报传输功能，支持绑定端口、发送/接收数据报、广播和多播。

## [S2] 类定义

```cpp
class udp_socket : public socket {
public:
    udp_socket();
    explicit udp_socket(handle_type existing_socket);
    ~udp_socket() override;

    // 禁止拷贝，允许移动
    udp_socket(const udp_socket&) = delete;
    udp_socket& operator=(const udp_socket&) = delete;
    udp_socket(udp_socket&& other) noexcept;
    udp_socket& operator=(udp_socket&& other) noexcept;
};
```

## [S3] 绑定操作

### bind

```cpp
socket_result bind(uint16_t port, const std::string& host = "0.0.0.0");
```

绑定到指定端口。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `port` | `uint16_t` | - | 监听端口 |
| `host` | `const std::string&` | `"0.0.0.0"` | 绑定地址 |

### get_bound_port

```cpp
uint16_t get_bound_port() const;
```

获取实际绑定的端口。

## [S4] 数据发送

### send_to

```cpp
socket_result send_to(const address& dest, const uint8_t* data, size_t length);
```

发送数据报到指定地址。

| 参数 | 类型 | 说明 |
|------|------|------|
| `dest` | `const address&` | 目标地址 |
| `data` | `const uint8_t*` | 数据指针 |
| `length` | `size_t` | 数据长度 |

### broadcast_send

```cpp
socket_result broadcast_send(uint16_t port, const uint8_t* data, size_t length);
```

广播数据到指定端口。

| 参数 | 类型 | 说明 |
|------|------|------|
| `port` | `uint16_t` | 广播端口 |
| `data` | `const uint8_t*` | 数据指针 |
| `length` | `size_t` | 数据长度 |

## [S5] 数据接收

### receive_from

```cpp
socket_result receive_from(address& sender, uint8_t* buffer, size_t buffer_size, size_t& bytes_received);
```

接收数据报。

| 参数 | 类型 | 说明 |
|------|------|------|
| `sender` | `address&` | 发送者地址（输出） |
| `buffer` | `uint8_t*` | 接收缓冲区 |
| `buffer_size` | `size_t` | 缓冲区大小 |
| `bytes_received` | `size_t&` | 实际接收字节数（输出） |

## [S6] 多播

### join_multicast_group

```cpp
socket_result join_multicast_group(const std::string& multicast_address);
```

加入多播组。

### leave_multicast_group

```cpp
socket_result leave_multicast_group(const std::string& multicast_address);
```

离开多播组。

### set_multicast_ttl

```cpp
socket_result set_multicast_ttl(uint8_t ttl);
```

设置多播 TTL。

## [S7] 使用示例

### 基础 UDP 通信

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
    
    if (send_result.success) {
        std::cout << "数据已发送" << std::endl;
    }
    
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

### 广播

```cpp
// 发送广播
network::udp_socket udp;
udp.bind(0);  // 绑定随机端口

const char* broadcast_msg = "Hello, Broadcast!";
udp.broadcast_send(9999, 
                   reinterpret_cast<const uint8_t*>(broadcast_msg), 
                   strlen(broadcast_msg));
```

### 多播

```cpp
// 加入多播组
network::udp_socket udp;
udp.bind(8888);

udp.join_multicast_group("239.0.0.1");
udp.set_multicast_ttl(16);

// 接收多播数据
network::address sender;
uint8_t buffer[1024];
size_t received;
udp.receive_from(sender, buffer, sizeof(buffer), received);

// 离开多播组
udp.leave_multicast_group("239.0.0.1");
```

## [S8] 注意事项

1. **无连接**：UDP 是无连接协议，每次发送都需指定目标地址
2. **数据报边界**：UDP 保留消息边界，每次 `receive_from` 返回一个完整数据报
3. **可靠性**：UDP 不保证送达、不保证顺序、不保证不重复
4. **MTU 限制**：单个数据报建议不超过 1472 字节（以太网 MTU 1500 - 20 IP头 - 8 UDP头）
5. **广播范围**：广播仅在同一子网内有效
6. **多播 TTL**：TTL 控制多播数据报的传播范围
