# API 核心字典 — 平台抽象与套接字

## [S1] 概述

`platform` 和 `socket` 提供跨平台的套接字操作抽象，封装了 Windows Winsock 和 Linux POSIX Socket 的差异。

## [S2] 平台抽象层 `platform`

### 跨平台套接字类型

```cpp
#ifdef _WIN32
using socket_t = SOCKET;
constexpr socket_t INVALID_SOCK = INVALID_SOCKET;
#else
using socket_t = int;
constexpr socket_t INVALID_SOCK = -1;
#endif
```

### 核心函数

| 函数 | 说明 |
|------|------|
| `init()` | 初始化网络子系统（Windows: WSAStartup） |
| `cleanup()` | 清理网络子系统（Windows: WSACleanup） |
| `create_socket(family, type, protocol)` | 创建套接字 |
| `close(socket)` | 关闭套接字 |
| `bind(socket, address)` | 绑定地址 |
| `listen(socket, backlog)` | 开始监听 |
| `accept(socket, address)` | 接受连接 |
| `connect(socket, address)` | 连接远程 |
| `send(socket, data, length)` | 发送数据 |
| `recv(socket, buffer, length)` | 接收数据 |
| `sendto(socket, data, length, address)` | 发送数据报 |
| `recvfrom(socket, buffer, length, address)` | 接收数据报 |

### 使用示例

```cpp
#include "network/platform.hpp"

// 初始化
network::platform::init();

// 创建 TCP 套接字
auto sock = network::platform::create_socket(
    network::address_family::ipv4,
    network::protocol_type::tcp
);

// 使用套接字...
// 清理
network::platform::cleanup();
```

## [S3] 套接字基类 `socket`

```cpp
class socket {
public:
    socket();
    explicit socket(handle_type existing_socket);
    virtual ~socket();

    // 禁止拷贝
    socket(const socket&) = delete;
    socket& operator=(const socket&) = delete;

    // 允许移动
    socket(socket&& other) noexcept;
    socket& operator=(socket&& other) noexcept;

    // 基础操作
    virtual bool is_connected() const;
    handle_type get_handle() const;
    socket_state get_state() const;

protected:
    handle_type handle_;
    socket_state state_;
};
```

### 核心方法

| 方法 | 返回值 | 说明 |
|------|--------|------|
| `is_connected()` | `bool` | 检查是否已连接 |
| `get_handle()` | `handle_type` | 获取底层套接字句柄 |
| `get_state()` | `socket_state` | 获取当前状态 |

## [S4] 作用域连接管理 `scoped_connection`

```cpp
class scoped_connection {
public:
    explicit scoped_connection(std::function<void()> disconnect_func);
    ~scoped_connection();

    // 禁止拷贝
    scoped_connection(const scoped_connection&) = delete;
    scoped_connection& operator=(const scoped_connection&) = delete;

    // 允许移动
    scoped_connection(scoped_connection&&) = default;
    scoped_connection& operator=(scoped_connection&&) = default;
};
```

### 使用场景

用于 RAII 方式管理连接生命周期，析构时自动断开。

```cpp
{
    network::tcp_client client;
    client.connect("127.0.0.1", 8080);
    
    // 创建作用域连接管理
    network::scoped_connection conn([&client]() {
        client.disconnect();
    });
    
    // 使用连接...
}  // conn 析构，自动断开
```

## [S5] 跨平台差异处理

### Windows 特有

```cpp
// Windows 需要初始化/清理 Winsock
WSADATA wsa_data;
WSAStartup(MAKEWORD(2, 2), &wsa_data);
// ... 使用套接字 ...
WSACleanup();

// Windows 套接字错误码通过 WSAGetLastError() 获取
int err = WSAGetLastError();
```

### Linux 特有

```cpp
// Linux 无需初始化，直接使用 POSIX Socket
// 错误码通过 errno 获取
int err = errno;

// Linux 支持信号忽略
signal(SIGPIPE, SIG_IGN);
```

### 平台封装

platform 层自动处理这些差异：

```cpp
// 创建套接字
auto sock = network::platform::create_socket(
    network::address_family::ipv4,
    network::protocol_type::tcp
);
// 自动处理 Windows/Linux 差异
```

## [S6] 错误处理

### 错误码转换

| 平台 | 错误码获取方式 |
|------|----------------|
| Windows | `WSAGetLastError()` |
| Linux | `errno` |

### 常见错误

| 错误 | Windows | Linux | 说明 |
|------|---------|-------|------|
| 连接被拒 | `WSAECONNREFUSED` | `ECONNREFUSED` | 目标端口未监听 |
| 地址已使用 | `WSAEADDRINUSE` | `EADDRINUSE` | 端口被占用 |
| 连接超时 | `WSAETIMEDOUT` | `ETIMEDOUT` | 连接超时 |
| 网络不可达 | `WSAENETUNREACH` | `ENETUNREACH` | 网络不可达 |

## [S7] 使用示例

### 基础套接字操作

```cpp
#include "network/platform.hpp"
#include "network/types.hpp"

void basic_socket_operations() {
    // 初始化
    network::platform::init();
    
    // 创建 TCP 套接字
    auto sock = network::platform::create_socket(
        network::address_family::ipv4,
        network::protocol_type::tcp
    );
    
    // 绑定地址
    network::ipv4_address bind_addr("0.0.0.0", 8080);
    auto result = network::platform::bind(sock, bind_addr);
    
    if (result.success) {
        // 开始监听
        network::platform::listen(sock, 128);
        
        // 接受连接
        network::ipv4_address client_addr;
        auto client_sock = network::platform::accept(sock, client_addr);
        
        // 使用客户端套接字...
        
        // 关闭
        network::platform::close(client_sock);
    }
    
    network::platform::close(sock);
    network::platform::cleanup();
}
```
