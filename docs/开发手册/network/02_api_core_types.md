# API 核心字典 — 类型系统

## [S1] 概述

`network::types` 定义了网络模块使用的基础类型，包括协议类型、地址族、套接字状态、地址结构和配置选项。

## [S2] 协议类型 `protocol_type`

```cpp
enum class protocol_type : uint8_t {
    tcp,    ///< TCP协议
    udp     ///< UDP协议
};
```

| 值 | 说明 |
|----|------|
| `tcp` | 面向连接的可靠传输协议 |
| `udp` | 无连接的数据报协议 |

## [S3] 地址族 `address_family`

```cpp
enum class address_family : uint8_t {
    ipv4,       ///< IPv4地址
    ipv6,       ///< IPv6地址
    unspecified ///< 未指定
};
```

| 值 | 说明 |
|----|------|
| `ipv4` | 32 位地址，格式 `x.x.x.x` |
| `ipv6` | 128 位地址，格式 `x:x:x:x:x:x:x:x` |
| `unspecified` | 未指定，由系统选择 |

## [S4] 套接字状态 `socket_state`

```cpp
enum class socket_state : uint8_t {
    closed,     ///< 已关闭
    opening,    ///< 正在打开
    opened,     ///< 已打开
    listening,  ///< 正在监听
    connected,  ///< 已连接
    error       ///< 错误状态
};
```

状态转换图：

```
closed → opening → opened → connected
                  ↓
              listening
                  ↓
                error
```

## [S5] IPv4 地址 `ipv4_address`

```cpp
struct ipv4_address {
    uint8_t octet[4];   ///< 4个八位字节
    uint16_t port;      ///< 端口号
};
```

### 构造函数

```cpp
ipv4_address();
ipv4_address(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint16_t port);
ipv4_address(const std::string& ip_string, uint16_t default_port);
explicit ipv4_address(const std::string& ip_string);
explicit ipv4_address(uint32_t ip, uint16_t port);
```

### 成员函数

| 函数 | 返回值 | 说明 |
|------|--------|------|
| `to_string()` | `std::string` | 转换为字符串，格式 `"x.x.x.x:port"` |
| `to_uint32()` | `uint32_t` | 转换为 32 位整数 |
| `is_valid()` | `bool` | 检查是否有效 |

### 静态工厂方法

```cpp
static ipv4_address any(uint16_t port);         // 0.0.0.0:port
static ipv4_address loopback(uint16_t port);     // 127.0.0.1:port
static ipv4_address broadcast(uint16_t port);    // 255.255.255.255:port
```

### 使用示例

```cpp
// 从字符串构造
network::ipv4_address addr("192.168.1.100", 8080);

// 从字节构造
network::ipv4_address addr2(192, 168, 1, 100, 8080);

// 静态方法
auto any_addr = network::ipv4_address::any(8080);
auto loop_addr = network::ipv4_address::loopback(8080);

std::cout << addr.to_string();  // "192.168.1.100:8080"
```

## [S6] IPv6 地址 `ipv6_address`

```cpp
struct ipv6_address {
    uint8_t zone_id;    ///< 区域ID
    uint16_t port;      ///< 端口号
};
```

### 构造函数

```cpp
ipv6_address();
ipv6_address(uint16_t zone, uint16_t port);
```

### 静态工厂方法

```cpp
static ipv6_address any(uint16_t port);
static ipv6_address loopback(uint16_t port);
```

## [S7] 地址别名 `address`

```cpp
/// 默认使用IPv4地址
using address = ipv4_address;
```

项目中统一使用 `network::address` 类型，默认为 IPv4 地址。

## [S8] 套接字配置 `socket_config`

```cpp
struct socket_config {
    bool non_blocking = false;      ///< 非阻塞模式
    bool reuse_address = true;      ///< 地址重用
    bool reuse_port = false;        ///< 端口重用
    bool keep_alive = false;        ///< 保活机制
    uint32_t send_buffer_size = 0;  ///< 发送缓冲区大小（0=系统默认）
    uint32_t recv_buffer_size = 0;  ///< 接收缓冲区大小（0=系统默认）
    uint32_t timeout_ms = 0;        ///< 超时时间（毫秒，0=无超时）
};
```

### 配置说明

| 字段 | 默认值 | 说明 |
|------|--------|------|
| `non_blocking` | `false` | 启用非阻塞 I/O |
| `reuse_address` | `true` | 允许地址重用（避免 `TIME_WAIT`） |
| `reuse_port` | `false` | 允许多个套接字绑定同一端口 |
| `keep_alive` | `false` | 启用 TCP 保活探测 |
| `send_buffer_size` | `0` | 发送缓冲区，0 使用系统默认值 |
| `recv_buffer_size` | `0` | 接收缓冲区，0 使用系统默认值 |
| `timeout_ms` | `0` | 收发超时，0 表示不超时 |

### 使用示例

```cpp
network::socket_config config;
config.non_blocking = false;
config.reuse_address = true;
config.keep_alive = true;
config.timeout_ms = 5000;  // 5秒超时
```

## [S9] 操作结果 `socket_result`

```cpp
struct socket_result {
    bool success;               ///< 是否成功
    int error_code;             ///< 错误码（平台相关）
    std::string error_message;  ///< 错误消息
};
```

所有套接字操作返回此结构，用于错误处理。

```cpp
auto result = client.connect("127.0.0.1", 8080);
if (!result.success) {
    std::cerr << "连接失败: " << result.error_message << std::endl;
}
```
