# 架构与设计哲学

## [S1] 模块定位

Network 模块是 My_lib 库的网络通信基础设施，提供跨平台的套接字通信能力。作为 Message Node 模块的底层依赖，它封装了 Windows/Linux 的原生网络 API，提供统一的 C++ 接口。

### 设计目标

- **跨平台透明**：一套代码同时支持 Windows 和 Linux
- **资源安全**：RAII 模式管理套接字生命周期
- **协议完备**：TCP、UDP、HTTP 全覆盖
- **可扩展性**：支持自定义协议和扩展

## [S2] 分层架构

```
┌─────────────────────────────────────────────────────────────┐
│                    应用层 (Application)                       │
│  ┌─────────────┐  ┌─────────────┐  ┌─────────────────────┐  │
│  │ HTTP Client │  │ HTTP Server │  │ 自定义协议客户端/服务端│  │
│  └─────────────┘  └─────────────┘  └─────────────────────┘  │
├─────────────────────────────────────────────────────────────┤
│                    协议层 (Protocol)                          │
│  ┌──────────────────────────────────────────────────────┐   │
│  │ HTTP 核心：请求/响应模型、解析器、连接管理、鉴权/重定向 │   │
│  └──────────────────────────────────────────────────────┘   │
├─────────────────────────────────────────────────────────────┤
│                    传输层 (Transport)                         │
│  ┌─────────────┐  ┌─────────────┐  ┌─────────────────────┐  │
│  │  TCP Client │  │  TCP Server │  │     UDP Socket       │  │
│  └─────────────┘  └─────────────┘  └─────────────────────┘  │
├─────────────────────────────────────────────────────────────┤
│                    抽象层 (Abstraction)                       │
│  ┌──────────────────────────────────────────────────────┐   │
│  │    socket 基类    │    platform 平台抽象层            │   │
│  └──────────────────────────────────────────────────────┘   │
├─────────────────────────────────────────────────────────────┤
│                    平台层 (Platform)                          │
│  ┌───────────────────────────┐  ┌────────────────────────┐  │
│  │  Windows (Winsock 2)      │  │  Linux (POSIX Socket)  │  │
│  └───────────────────────────┘  └────────────────────────┘  │
└─────────────────────────────────────────────────────────────┘
```

## [S3] 核心设计模式

### 3.1 RAII 资源管理

套接字、连接等系统资源通过 RAII 模式管理，确保异常安全和自动清理。

```cpp
// network_init 使用 RAII 管理 Winsock 初始化
class network_init {
public:
    network_init();   // 调用 WSAStartup
    ~network_init();  // 调用 WSACleanup
};

// tcp_client 禁止拷贝，支持移动
tcp_client(const tcp_client&) = delete;
tcp_client(tcp_client&&) noexcept;
```

### 3.2 回调驱动事件

服务器端采用回调模式处理连接、断开、数据接收事件。

```cpp
tcp_server server;
server.set_on_client_connected([](handle_type h, const address& a) { /* ... */ });
server.set_on_data_received([](handle_type h, const uint8_t* data, size_t len) { /* ... */ });
```

### 3.3 异步执行模型

HTTP 客户端支持同步和异步两种模式，异步通过 `std::future` 返回结果。

```cpp
// 同步
auto resp = client.get("/api/data");

// 异步
auto future = client.get_async("/api/data");
auto resp = future.get();
```

### 3.4 可插拔鉴权

鉴权处理器采用策略模式，支持 Basic、Bearer 和自定义鉴权。

```cpp
client.set_auth(std::make_unique<basic_auth>("user", "pass"));
client.set_auth(std::make_unique<bearer_auth>("token"));
client.set_auth(std::make_unique<custom_auth>(/* ... */));
```

## [S4] 数据流向

### 4.1 TCP 客户端请求流程

```
应用层调用 connect()
        │
        ▼
platform::create_socket()
        │
        ▼
platform::connect()
        │
        ▼
   连接成功回调
        │
        ▼
  send_data() / receive_data()
        │
        ▼
     disconnect()
        │
        ▼
   platform::close()
```

### 4.2 HTTP 请求流程

```
http_client::get()
        │
        ▼
  build_request()
        │
        ▼
  execute() ──→ 重定向处理
        │         │
        │         ▼
        │    redirect_handler
        │         │
        ▼         ▼
http_connection_pool
        │
        ▼
   TCP 连接发送
        │
        ▼
  解析 HTTP 响应
        │
        ▼
    返回 response
```

## [S5] 依赖关系

### 内部依赖

| 依赖模块 | 用途 |
|---------|------|
| `thread/pool.hpp` | TCP 服务器多客户端处理 |
| `message/print.hpp` | 日志输出 |

### 外部依赖

| 依赖 | 用途 |
|------|------|
| Winsock 2 (Windows) | TCP/UDP 套接字 |
| POSIX Socket (Linux) | TCP/UDP 套接字 |

### 系统库

- Windows: `ws2_32.lib`, `iphlpapi.lib`
- Linux: 无额外依赖

## [S6] 构建系统

```cmake
# src/network/CMakeLists.txt（三段结构：声明区 -> 兼容区 -> 合规区）
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

dswy_add_library(
    NAME network
    SOURCES ${DSWY_NETWORK_SOURCES}
    DEPENDS message runtime communication
)

# 兼容区：dswy_add_library 内部建立 mylib_network（dswy_network 的 ALIAS），
# 并在此回写 MYLIB_* 旧入口
set(MYLIB_NETWORK_SSL_ENABLED "${DSWY_SSL_ENABLED}")
set(MYLIB_SSL_ENABLED "${DSWY_SSL_ENABLED}")

# 合规区：真实目标名即 dswy_network，SSL 条件使用规范变量 DSWY_SSL_ENABLED
set(_DSWY_NETWORK_REAL_TARGET dswy_network)
if(DSWY_SSL_ENABLED)
    target_link_libraries(${_DSWY_NETWORK_REAL_TARGET}
        PUBLIC OpenSSL::SSL OpenSSL::Crypto)
    target_compile_definitions(${_DSWY_NETWORK_REAL_TARGET}
        PUBLIC DSWY_SSL_ENABLED=1 MYLIB_SSL_ENABLED)
endif()
if(WIN32)
    target_link_libraries(${_DSWY_NETWORK_REAL_TARGET} PUBLIC ws2_32)
endif()
```

实际构建目标为 dswy_network，mylib_network 为其 ALIAS；SSL 条件与调试变量由 cmake/DSWYDebugConfig.cmake 统一调控。测试总编译目标 test_network 聚合 tests/network 下全部 5 个单测，输出至 build/tests/<Release|Debug>/network/<目标名>.exe。