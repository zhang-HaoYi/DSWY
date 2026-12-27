# 错误处理

## [S1] 概述

Network 模块提供完善的异常类型体系，包括网络异常和 HTTP 异常，用于统一的错误处理。

## [S2] 网络异常 `network_exception`

```cpp
class DSWY_API network_exception : public std::runtime_error {
public:
    network_exception(const std::string& message, int error_code = 0);

    int error_code() const;
    // what() 未在此重写，直接继承自 std::runtime_error
};
```

继承 `std::runtime_error`（include/network/network_error.hpp:19-21），`message` 在前、
`error_code` 在后且默认 0。`what()` 返回 `message`，无需自行重写。

> ⚠️ **/W3 编译观察项（C4275）**：`std::runtime_error` 非 dll-interface，作 `DSWY_API`
> 类的基类时 MSVC `/W3` 会报 C4275（非 dll-interface 基类导出）。`DSWY_STATIC` 静态库构建无此问题；
> 动态库构建若在意该告警，可 `/wd4275` 压制。MYLIB_API / MYLIB_STATIC 为兼容别名，由 include/config.hpp 与 include/network/network_compat.hpp 回写。

### 构造函数

| 参数 | 类型 | 说明 |
|------|------|------|
| `message` | `const std::string&` | 错误消息（`what()` 的返回内容） |
| `error_code` | `int` | 错误码（平台相关），默认 0 |

### 使用示例

```cpp
#include "network/network_error.hpp"
#include <iostream>

try {
    network::tcp_client client;
    auto result = client.connect("127.0.0.1", 8080);

    if (!result.success) {
        throw network::network_exception(result.error_message, result.error_code);
    }
} catch (const network::network_exception& e) {
    std::cerr << "网络错误 [" << e.error_code() << "]: " << e.what() << std::endl;
}
```

## [S3] HTTP 异常

### http_exception

```cpp
class http_exception : public network::network_exception {
public:
    http_exception(const std::string& message, int error_code = 0);
};
```

### 构造函数

| 参数 | 类型 | 说明 |
|------|------|------|
| `message` | `const std::string&` | 错误消息（内部会加 `"HTTP: "` 前缀） |
| `error_code` | `int` | 错误码，默认 0（子类各用 1-7） |

通过基类 `network::network_exception` 继承的 `int error_code() const` 与 `what()` 访问错误码与错误消息。

### 子类

| 异常类 | 构造参数 | error_code |
|--------|----------|------------|
| `http_connect_timeout` | `(const std::string& host, uint16_t port)` | 1 |
| `http_read_timeout` | `(uint32_t timeout_ms)` | 2 |
| `http_write_timeout` | `(uint32_t timeout_ms)` | 3 |
| `http_tls_error` | `(const std::string& detail)` | 4 |
| `http_redirect_limit_exceeded` | `(uint32_t limit, const std::string& last_url)` | 5 |
| `http_protocol_error` | `(const std::string& detail)` | 6 |
| `http_connection_failed` | `(const std::string& host, uint16_t port, const std::string& detail)` | 7 |

网关 `plugin_proxy.cpp` 按 `http_connect_timeout`/`http_read_timeout` 分类捕获，用于区分连接阶段与读取阶段的超时。

### 使用示例

```cpp
#include "network/core/http_exception.hpp"
#include <iostream>

network::network_init init;
network::api::http_client client("https://api.example.com");
network::http::response resp;   // 在 try 外声明，catch 块才能访问

try {
    resp = client.get("/nonexistent");

    if (resp.status_code >= 400) {
        throw network::http::http_exception("HTTP Error");
    }
} catch (const network::http::http_exception& e) {
    std::cerr << "HTTP 错误 [" << e.error_code() << "]: " << e.what() << std::endl;
    std::cerr << "响应体: " << resp.body << std::endl;
}
```

## [S4] 常见错误码

### Windows 错误码

| 错误码 | 常量 | 说明 |
|--------|------|------|
| 10004 | `WSAEINTR` | 被中断的系统调用 |
| 10013 | `WSAEACCES` | 权限被拒绝 |
| 10014 | `WSAEFAULT` | 错误的地址 |
| 10022 | `WSAEINVAL` | 无效参数 |
| 10024 | `WSAEMFILE` | 打开的文件过多 |
| 10035 | `WSAEWOULDBLOCK` | 操作将阻塞 |
| 10036 | `WSAEINPROGRESS` | 操作正在进行 |
| 10037 | `WSAEALREADY` | 操作已在进行 |
| 10038 | `WSENOTSOCK` | 不是套接字 |
| 10039 | `WSAEDESTADDRREQ` | 需要目标地址 |
| 10040 | `WSAEMSGSIZE` | 消息过长 |
| 10041 | `WSAEPROTOTYPE` | 协议错误 |
| 10042 | `WSAENOPROTOOPT` | 协议不支持 |
| 10043 | `WSAEPROTONOSUPPORT` | 协议不支持 |
| 10047 | `WSAEAFNOSUPPORT` | 地址族不支持 |
| 10048 | `WSAEADDRINUSE` | 地址已使用 |
| 10049 | `WSAEADDRNOTAVAIL` | 地址不可用 |
| 10050 | `WSAENETDOWN` | 网络已关闭 |
| 10051 | `WSAENETUNREACH` | 网络不可达 |
| 10052 | `WSAENETRESET` | 网络已重置 |
| 10053 | `WSAECONNABORTED` | 连接被中止 |
| 10054 | `WSAECONNRESET` | 连接被重置 |
| 10055 | `WSAENOBUFS` | 没有缓冲区空间 |
| 10056 | `WSAEISCONN` | 已连接 |
| 10057 | `WSAENOTCONN` | 未连接 |
| 10060 | `WSAETIMEDOUT` | 连接超时 |
| 10061 | `WSAECONNREFUSED` | 连接被拒绝 |
| 10064 | `WSAEHOSTDOWN` | 主机已关闭 |
| 10065 | `WSAEHOSTUNREACH` | 主机不可达 |

### Linux 错误码

| 错误码 | 常量 | 说明 |
|--------|------|------|
| 1 | `EPERM` | 操作不允许 |
| 2 | `ENOENT` | 文件不存在 |
| 3 | `ESRCH` | 进程不存在 |
| 4 | `EINTR` | 系统调用被中断 |
| 5 | `EIO` | I/O 错误 |
| 9 | `EBADF` | 错误的文件描述符 |
| 11 | `EAGAIN` | 资源暂时不可用 |
| 13 | `EACCES` | 权限被拒绝 |
| 14 | `EFAULT` | 错误的地址 |
| 22 | `EINVAL` | 无效参数 |
| 24 | `EMFILE` | 打开的文件过多 |
| 32 | `EPIPE` | 管道已断开 |
| 35 | `EDEADLK` | 资源死锁 |
| 36 | `ENAMETOOLONG` | 文件名过长 |
| 38 | `ENOSYS` | 功能未实现 |
| 40 | `ENOTSOCK` | 不是套接字 |
| 41 | `EDESTADDRREQ` | 需要目标地址 |
| 42 | `EMSGSIZE` | 消息过长 |
| 43 | `EPROTOTYPE` | 协议类型错误 |
| 44 | `ENOPROTOOPT` | 协议不支持 |
| 47 | `EAFNOSUPPORT` | 地址族不支持 |
| 48 | `EADDRINUSE` | 地址已使用 |
| 49 | `EADDRNOTAVAIL` | 地址不可用 |
| 50 | `ENETDOWN` | 网络已关闭 |
| 51 | `ENETUNREACH` | 网络不可达 |
| 52 | `ENETRESET` | 网络已重置 |
| 53 | `ECONNABORTED` | 连接被中止 |
| 54 | `ECONNRESET` | 连接被重置 |
| 55 | `ENOBUFS` | 没有缓冲区空间 |
| 56 | `EISCONN` | 已连接 |
| 57 | `ENOTCONN` | 未连接 |
| 60 | `ETIMEDOUT` | 连接超时 |
| 61 | `ECONNREFUSED` | 连接被拒绝 |
| 64 | `EHOSTDOWN` | 主机已关闭 |
| 65 | `EHOSTUNREACH` | 主机不可达 |

## [S5] HTTP 状态码

### 信息响应 (1xx)

| 状态码 | 说明 |
|--------|------|
| 100 | Continue |
| 101 | Switching Protocols |

### 成功响应 (2xx)

| 状态码 | 说明 |
|--------|------|
| 200 | OK |
| 201 | Created |
| 202 | Accepted |
| 204 | No Content |

### 重定向 (3xx)

| 状态码 | 说明 |
|--------|------|
| 301 | Moved Permanently |
| 302 | Found |
| 303 | See Other |
| 304 | Not Modified |
| 307 | Temporary Redirect |
| 308 | Permanent Redirect |

### 客户端错误 (4xx)

| 状态码 | 说明 |
|--------|------|
| 400 | Bad Request |
| 401 | Unauthorized |
| 403 | Forbidden |
| 404 | Not Found |
| 405 | Method Not Allowed |
| 408 | Request Timeout |
| 409 | Conflict |
| 413 | Payload Too Large |
| 429 | Too Many Requests |

### 服务器错误 (5xx)

| 状态码 | 说明 |
|--------|------|
| 500 | Internal Server Error |
| 502 | Bad Gateway |
| 503 | Service Unavailable |
| 504 | Gateway Timeout |

## [S6] 错误处理最佳实践

### 统一错误处理

```cpp
#include "network/network_error.hpp"
#include "network/core/http_exception.hpp"
#include <iostream>

void safe_network_operation() {
    try {
        network::network_init init;
        
        network::api::http_client client("https://api.example.com");
        auto resp = client.get("/data");
        
        if (resp.status_code != 200) {
            throw network::http::http_exception("Request failed");
        }
        
        // 处理响应...
        
    } catch (const network::http::http_exception& e) {
        std::cerr << "HTTP 错误: " << e.error_code() << " - " << e.what() << std::endl;
    } catch (const network::network_exception& e) {
        std::cerr << "网络错误: " << e.error_code() << " - " << e.what() << std::endl;
    } catch (const std::exception& e) {
        std::cerr << "未知错误: " << e.what() << std::endl;
    }
}
```

### 错误恢复

```cpp
#include <chrono>
#include <thread>

void retry_operation() {
    int max_retries = 3;
    int retry_delay_ms = 1000;
    
    for (int i = 0; i < max_retries; ++i) {
        try {
            network::api::http_client client("https://api.example.com");
            auto resp = client.get("/data");
            
            if (resp.status_code == 200) {
                // 成功
                return;
            }
            
            if (resp.status_code == 429) {
                // 速率限制，等待后重试
                std::this_thread::sleep_for(std::chrono::milliseconds(retry_delay_ms));
                retry_delay_ms *= 2;  // 指数退避
                continue;
            }
            
            // 其他错误，不重试
            throw network::http::http_exception("Request failed");
            
        } catch (const network::network_exception& e) {
            if (i == max_retries - 1) {
                throw;  // 最后一次重试失败，抛出异常
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(retry_delay_ms));
        }
    }
}
```

## [S7] 注意事项

1. **异常安全**：所有网络操作都可能抛出异常，使用 try-catch 包裹
2. **错误码检查**：平台错误码在 Windows 和 Linux 之间不同
3. **HTTP 状态码**：4xx/5xx 状态码通常表示错误
4. **重试策略**：对于临时性错误（如超时、速率限制）可实现重试机制
5. **日志记录**：记录错误详情有助于调试和监控