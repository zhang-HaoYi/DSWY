# Network 网络模块 — 开发者手册

> 版本：v1.1.0 | 最后更新：2026-07-19

## 📖 文档导航

| # | 文档 | 内容概要 | 适用读者 |
|---|---|---|---|
| 1 | [架构与设计哲学](./01_architecture_and_design.md) | 模块分层架构、核心设计模式、数据流向图、构建系统 | 架构师、核心开发者 |
| 2 | [API 核心字典 — 类型系统](./02_api_core_types.md) | `protocol_type`、`address_family`、`socket_state`、`ipv4_address`、`socket_config` | 所有开发者 |
| 3 | [API 核心字典 — 平台抽象与套接字](./03_api_platform_and_socket.md) | `platform`、`socket` 基类、跨平台网络 API 封装 | 所有开发者 |
| 4 | [API 核心字典 — TCP 客户端](./04_api_tcp_client.md) | `tcp_client` 连接管理、数据收发、回调机制 | 所有开发者 |
| 5 | [API 核心字典 — TCP 服务器](./05_api_tcp_server.md) | `tcp_server` 多客户端管理、数据广播、连接回调 | 所有开发者 |
| 6 | [API 核心字典 — UDP 套接字](./06_api_udp_socket.md) | `udp_socket` 无连接传输、广播多播 | 所有开发者 |
| 7 | [API 核心字典 — HTTP 客户端](./07_api_http_client.md) | `http_client` 7 方法、异步、重定向、上传下载 | 所有开发者 |
| 8 | [API 核心字典 — HTTP 服务器](./08_api_http_server.md) | `http_server` 路由、中间件、错误处理、优雅关闭 | 所有开发者 |
| 9 | [API 核心字典 — HTTP 核心组件](./09_api_http_core.md) | `http_connection`、`http_parser`、`url_parser`、连接池 | 所有开发者 |
| 10 | [API 核心字典 — Multipart 编码](./10_api_multipart.md) | `multipart_encoder` 表单数据编码、文件上传 | 所有开发者 |
| 11 | [API 核心字典 — 鉴权与重定向](./11_api_auth_and_redirect.md) | `basic_auth`、`bearer_auth`、`redirect_handler` | 所有开发者 |
| 12 | [错误处理](./12_error_handling.md) | `network_exception`、`http_exception`、异常类型体系 | 所有开发者 |
| 13 | [高级指南](./13_advanced_guides.md) | 自定义服务器、连接池调优、高性能场景、平台差异 | 高级开发者 |
| 14 | [反模式与避坑指南](./14_anti_patterns.md) | 资源泄漏、线程安全、超时配置、协议使用 | 所有开发者 |

## 🏗️ 快速开始

```cpp
#include <network/network.hpp>
#include <network/core/http_connection.hpp>

int main() {
    // 1. RAII 方式初始化网络子系统
    network::network_init init;
    
    if (!network::network_init::is_initialized()) {
        return -1;
    }
    
    // 2. TCP 客户端示例（支持域名解析）
    network::tcp_client client;
    auto result = client.connect("example.com", 80);  // 自动 DNS 解析
    if (result.ok()) {
        const char* message = "Hello, Server!";
        client.send_data(
            reinterpret_cast<const uint8_t*>(message), 
            strlen(message)
        );
    }
    
    // 3. HTTPS 连接示例
    network::http::http_connection_config config;
    config.host = "example.com";
    config.port = 443;
    config.use_ssl = true;  // 启用 SSL/TLS
    
    network::http::http_connection conn(config);
    if (conn.connect()) {
        std::cout << "HTTPS 连接成功" << std::endl;
    }
    
    return 0;
}
```

## 📁 模块目录结构

```
include/network/
├── network.hpp              # 模块主入口（初始化 + 作用域连接管理）
├── types.hpp                # 基础类型定义
├── platform.hpp             # 平台抽象层
├── platform_error.hpp       # 平台层领域错误枚举 platform_error 与 to_dswy_error 映射
├── socket.hpp               # 套接字基类
├── tcp_client.hpp           # TCP 客户端（支持 DNS 解析）
├── tcp_server.hpp           # TCP 服务器
├── udp_socket.hpp           # UDP 套接字
├── network_error.hpp        # 网络异常
├── network_compat.hpp       # DSWY_* 规范宏与 MYLIB_* 兼容层
├── config.hpp               # 库配置（位于 include/config.hpp）
├── http_api.hpp             # HTTP API 统一入口
├── core/
│   ├── http_types.hpp       # HTTP 方法、状态码、MIME
│   ├── url_parser.hpp       # URL 解析与编码
│   ├── http_request.hpp     # HTTP 请求模型
│   ├── http_response.hpp    # HTTP 响应模型
│   ├── http_parser.hpp      # HTTP 协议解析器
│   ├── http_connection.hpp  # HTTP 连接（SSL/TLS 支持）与连接池
│   ├── ssl_context.hpp      # SSL/TLS 上下文管理（OpenSSL）
│   ├── multipart.hpp        # Multipart/form-data 编码
│   ├── redirect_handler.hpp # 重定向链路跟踪
│   ├── auth_handler.hpp     # 鉴权处理器
│   └── http_exception.hpp   # HTTP 异常类型
└── api/
    ├── http_client.hpp      # HTTP 客户端（7 方法、异步、上传下载）
    └── http_server.hpp      # HTTP 服务器（路由、中间件、错误处理）

src/network/
├── network.cpp
├── types.cpp
├── platform.cpp
├── socket.cpp
├── tcp_client.cpp           # DNS 解析（getaddrinfo）
├── tcp_server.cpp
├── udp_socket.cpp
├── network_error.cpp
├── core/
│   ├── http_types.cpp
│   ├── url_parser.cpp
│   ├── http_request.cpp
│   ├── http_response.cpp
│   ├── http_parser.cpp
│   ├── http_connection.cpp  # SSL/TLS 连接实现
│   ├── ssl_context.cpp      # OpenSSL 集成
│   ├── multipart.cpp
│   ├── redirect_handler.cpp
│   ├── auth_handler.cpp
│   └── http_exception.cpp
└── api/
    ├── http_client.cpp
    └── http_server.cpp
```

## 🔧 构建配置

```cmake
# src/network/CMakeLists.txt（规范名 DSWY_*，旧名 MYLIB_* 在兼容区回写）
# dswy_add_library 创建真实目标 dswy_network，并在其别名区建立 mylib_network（ALIAS）；
# 正文直接使用 dswy_network 设属性与链接，SSL 条件使用 DSWY_SSL_ENABLED。
dswy_add_library(
    NAME network
    SOURCES ${DSWY_NETWORK_SOURCES}
    DEPENDS message runtime communication
)
set(_DSWY_NETWORK_REAL_TARGET dswy_network)

if(DSWY_SSL_ENABLED)
    target_link_libraries(${_DSWY_NETWORK_REAL_TARGET} PUBLIC OpenSSL::SSL OpenSSL::Crypto)
    target_compile_definitions(${_DSWY_NETWORK_REAL_TARGET}
        PUBLIC DSWY_SSL_ENABLED=1 MYLIB_SSL_ENABLED)
endif()

if(WIN32)
    target_link_libraries(${_DSWY_NETWORK_REAL_TARGET} PUBLIC ws2_32)
endif()
```

| CMake 目标 / 宏 | 说明 |
|---|---|
| dswy_network | 真实构建目标名（mylib_network 为其 ALIAS） |
| DSWY_API | 导出宏（MYLIB_API 为兼容别名） |
| DSWY_SSL_ENABLED | HTTPS/OpenSSL 条件变量与条件宏（MYLIB_SSL_ENABLED 兼容别名） |
| DSWY_STATIC / DSWY_EXPORTS | 导出条件宏（MYLIB_STATIC / MYLIB_EXPORTS 兼容别名） |
| test_network | 模块级总编译目标，聚合 tests/network 下全部测试产物 |

### 测试清单

| 目标 | 源文件 | 说明 |
|---|---|---|
| test_network_entry | tests/network/test_network_entry.cpp | 基础与压力测试 |
| test_network_api | tests/network/test_network_api.cpp | HTTP API 与集成测试 |
| test_http_server_stream | tests/network/test_http_server_stream.cpp | 流式响应回归 |
| test_ssl_frame_log | tests/network/test_ssl_frame_log.cpp | SSL 逐帧日志门控 |
| test_network_timeout_split | tests/network/test_network_timeout_split.cpp | 超时分离回归 |

所有测试输出至 build/tests/<Release|Debug>/network/<目标名>.exe，并注册 CTest。

## 📋 版本历史

| 版本 | 日期 | 主要变更 |
|---|---|---|
| v1.1.0 | 2026-07-19 | SSL/TLS 支持（HTTPS）、TCP DNS 解析、HTTP 下载修复 |
| v1.0.0 | 2026-07-01 | 初始版本：TCP/UDP 客户端服务器、HTTP 客户端服务器、完整异常体系 |