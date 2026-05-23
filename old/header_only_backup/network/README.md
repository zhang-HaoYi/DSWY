# Network 网络模块

## 概述

`network` 模块是 mylib 项目中的跨平台网络通信组件，提供 TCP/UDP Socket 封装，支持 IPv4 地址解析和网络错误处理。模块采用 Header-only 设计，便于集成和使用。

## 特性

- **跨平台支持**：Windows (Winsock2) 和 Unix/Linux (POSIX Sockets)
- **Header-only**：无需编译，直接包含头文件即可使用
- **线程池集成**：支持异步操作，使用项目内置线程池
- **RAII 设计**：自动资源管理，socket 自动关闭
- **错误处理**：统一的网络错误类型和错误码

## 目录结构

```
include/network/
├── types.h              # 类型定义（地址、配置、结果）
├── types_impl.h         # 类型方法实现
├── platform.h           # 平台抽象层
├── platform_impl.h      # 平台实现（Socket API 封装）
├── socket.h            # 基础 Socket 类
├── socket_impl.h       # Socket 方法实现
├── tcp_client.h        # TCP 客户端
├── tcp_server.h        # TCP 服务器
├── udp_socket.h        # UDP Socket
├── network_error.h     # 网络错误类型
├── network.h           # 模块入口和网络初始化
└── network_init_impl.h # 初始化实现
```

## 核心类型

### 地址类型

```cpp
// IPv4 地址
network::ipv4_address addr("192.168.1.100:8080");
network::ipv4_address addr2(192, 168, 1, 100, 8080);

// 特殊地址
auto loopback = network::ipv4_address::loopback(8080);  // 127.0.0.1:8080
auto any = network::ipv4_address::any(8080);             // 0.0.0.0:8080
```

### Socket 配置

```cpp
network::socket_config config;
config.non_blocking = true;      // 非阻塞模式
config.timeout_ms = 5000;       // 超时时间（毫秒）
config.reuse_address = true;    // 地址复用
config.keep_alive = true;       // 保活连接
```

## 使用示例

### TCP 客户端

```cpp
#include "include/network/network.h"

network::tcp_client client;
auto result = client.connect("127.0.0.1", 8080);
if (result.success) {
    const char* msg = "Hello Server!";
    client.send_data(reinterpret_cast<const uint8_t*>(msg), strlen(msg));

    uint8_t buffer[1024];
    size_t bytes_read = 0;
    auto recv_result = client.receive(buffer, sizeof(buffer), bytes_read);

    client.disconnect();
}
```

### TCP 服务器

```cpp
#include "include/network/network.h"

network::tcp_server server;

// 设置客户端连接回调
server.set_on_client_connected([](network::handle_type client_socket,
                                   const network::address& addr) {
    print(MES::_inf, "Client connected: " + addr.to_string());
});

// 设置数据接收回调
server.set_on_data_received([](network::handle_type client_socket,
                               const uint8_t* data, size_t len) {
    print(MES::_inf, "Received: " + std::string(reinterpret_cast<const char*>(data), len));
});

// 开始监听
server.listen(8080, "0.0.0.0", 10);

// 停止服务器
server.stop();
```

### UDP Socket

```cpp
#include "include/network/network.h"

network::udp_socket sock;
sock.bind(8080, "0.0.0.0");

// 发送数据
const char* msg = "Hello UDP!";
sock.send_to(network::ipv4_address::loopback(8080),
             reinterpret_cast<const uint8_t*>(msg), strlen(msg));

// 接收数据
network::address sender;
uint8_t buffer[1024];
size_t bytes_read = 0;
sock.receive_from(sender, buffer, sizeof(buffer), bytes_read);
```

## API 参考

### IPv4 地址类 (ipv4_address)

| 方法 | 说明 |
|------|------|
| `ipv4_address(a,b,c,d,port)` | 构造函数（4个字节 + 端口） |
| `ipv4_address(ip_string)` | 从字符串解析（如 "192.168.1.1:8080"） |
| `to_string()` | 转换为字符串 |
| `to_uint32()` | 获取 32 位整数形式 |
| `loopback(port)` | 创建环回地址 127.0.0.1:port |
| `any(port)` | 创建任意地址 0.0.0.0:port |

### Socket 配置 (socket_config)

| 成员 | 类型 | 说明 |
|------|------|------|
| `non_blocking` | bool | 非阻塞模式 |
| `timeout_ms` | uint32_t | 发送/接收超时（毫秒） |
| `reuse_address` | bool | 地址复用 |
| `reuse_port` | bool | 端口复用 |
| `keep_alive` | bool | 保活连接 |
| `send_buffer_size` | int | 发送缓冲区大小 |
| `recv_buffer_size` | int | 接收缓冲区大小 |

### TCP 客户端 (tcp_client)

| 方法 | 说明 |
|------|------|
| `connect(addr)` | 连接到服务器 |
| `connect(host, port)` | 通过主机名和端口连接 |
| `disconnect()` | 断开连接 |
| `send_data(data, len)` | 发送数据 |
| `receive(buffer, size, bytes_read)` | 接收数据 |
| `set_on_connected(callback)` | 设置连接成功回调 |
| `set_on_disconnected(callback)` | 设置断开连接回调 |
| `set_on_data_received(callback)` | 设置数据接收回调 |

### TCP 服务器 (tcp_server)

| 方法 | 说明 |
|------|------|
| `listen(port, host, backlog)` | 开始监听 |
| `stop()` | 停止服务器 |
| `set_on_client_connected(callback)` | 设置客户端连接回调 |
| `set_on_data_received(callback)` | 设置数据接收回调 |
| `broadcast(data, len)` | 广播数据到所有客户端 |

### UDP Socket (udp_socket)

| 方法 | 说明 |
|------|------|
| `bind(port, host)` | 绑定地址 |
| `send_to(addr, data, len)` | 发送数据到指定地址 |
| `receive_from(addr, buffer, size, bytes_read)` | 接收数据 |
| `set_on_data_received(callback)` | 设置数据接收回调 |
| `set_timeout(ms)` | 设置超时时间 |

## 错误处理

网络操作返回 `socket_result` 类型：

```cpp
struct socket_result {
    bool success;           // 是否成功
    int error_code;        // 错误码
    std::string error_message;  // 错误信息
};
```

常见错误码：
- `0`: 成功
- `WSAECONNREFUSED` (10061): 连接被拒绝
- `WSAETIMEDOUT` (10060): 连接超时
- `WSAEADDRNOTAVAIL` (10049): 地址不可用

## 平台要求

- **Windows**: Winsock2 (ws2_32.lib)
- **Linux/macOS**: POSIX Sockets (libsocket)

## 注意事项

1. **初始化**：使用网络模块前，`network_init::get_instance().is_initialized()` 应返回 `true`
2. **字节序**：模块内部自动处理主机字节序和网络字节序的转换
3. **线程安全**：Socket 本身不是线程安全的，多线程使用时请自行加锁
4. **资源管理**：使用 RAII 模式，确保 socket 在析构时正确关闭

## 测试

运行测试：

```bash
./mylib.exe -t 13 --batch
```

测试项：
- 地址创建和解析
- Socket 配置
- TCP 服务器监听
- TCP 客户端-服务器通信
- UDP 绑定
- 异步操作（线程池）
- 错误处理

## 更新日志

### v1.0 (2026-04-22)
- 初始版本
- 支持 TCP 客户端/服务器
- 支持 UDP Socket
- IPv4 地址解析
- 跨平台支持（Windows/POSIX）
