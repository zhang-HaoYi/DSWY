# API 核心字典 — HTTP 核心组件

## [S1] 概述

HTTP 核心组件包括连接管理、SSL/TLS 支持、协议解析、URL 解析等基础模块，为 HTTP 客户端和服务器提供底层支持。

## [S2] HTTP 连接管理

### http_connection_config

```cpp
struct http_connection_config {
    std::string host;               ///< 主机名
    uint16_t port = 80;             ///< 端口号
    bool use_ssl = false;           ///< 是否使用 SSL/TLS
    uint32_t connect_timeout_ms = 10000;   ///< 连接超时
    uint32_t read_timeout_ms = 30000;      ///< 读取超时
    uint32_t write_timeout_ms = 10000;     ///< 写入超时
    bool keep_alive = true;         ///< 是否启用 Keep-Alive
};
```

### http_connection

```cpp
class http_connection {
public:
    explicit http_connection(const http_connection_config& config);
    ~http_connection();

    // 禁止拷贝，允许移动
    http_connection(const http_connection&) = delete;
    http_connection& operator=(const http_connection&) = delete;
    http_connection(http_connection&&) noexcept;
    http_connection& operator=(http_connection&&) noexcept;

    bool connect();
    void close();
    bool is_connected() const;

    response send(const request& req);
    response send_head(const request& req);
    response send_raw(const std::string& raw_data);
    void send_body_chunk(const uint8_t* data, size_t length);
    bool receive_data(uint8_t* buffer, size_t buffer_size, size_t& bytes_received);
    network::tcp_client& raw_client();
};
```

**SSL/TLS 支持**：当 `config.use_ssl = true` 时，`connect()` 自动执行：
1. TCP 连接到 `host:port`
2. 创建 OpenSSL SSL 对象
3. 设置 SNI（Server Name Indication）
4. 执行 TLS 握手
5. 后续 `send`/`receive` 自动通过 SSL 通道

### SSL 逐帧日志门控

`http_connection` 的 SSL 收发路径原有三条逐帧 `MES::_log` 日志（每次 send/recv 都写盘），
在高频收发场景会形成日志洪峰。`MES::_log` 属「过滤但落盘」级别，无法用全局
`MES::set_log_enable` 关闭（会误伤所有正常 log）。为此新增独立门控开关，默认关闭。

| 项 | 说明 |
|---|---|
| 命名空间 | `network::http::ssl_frame_log` |
| 接口 | `bool is_enabled()` / `void set_enabled(bool)` |
| 内部开关 | `inline bool g_enabled`（默认 `false`） |
| 懒求值宏 | `NETWORK_SSL_FRAME_LOG(expr)`，关闭态 `expr` 整段不求值 |
| 默认 | 关闭（不改变现有行为，消除逐帧写盘洪峰） |
| 受影响日志 | `<SSL> Send ...`、`... Waiting to receive ...`、`<SSL> Receive result=...` |
| 错误可观测性 | 接收失败（`received < 0`）保留一条 `_err` 精简错误日志，不在洪峰路径 |

开启方式（显式，推荐在需要排查 SSL 帧级问题时临时开启）：

```cpp
#include "network/core/http_connection.hpp"

network::http::ssl_frame_log::set_enabled(true);   // 开启逐帧日志
// ... 收发操作，三条 <SSL> 帧日志以 _log 写出 ...
network::http::ssl_frame_log::set_enabled(false);  // 排查完毕关闭
```

降噪收益：关闭态下 `std::to_string` 拼接与 `print` 调用都不发生（宏的 `if` 体内
才求值），SSL 高频 recv 不再每条写盘；错误分支仍保留一条 `_err`，失败可观测性不受影响。
单测见 `tests/network/test_ssl_frame_log.cpp`（默认关闭、get/set 往返、懒求值、两态输出）。

### http_connection_pool

```cpp
class http_connection_pool {
public:
    http_connection_pool(size_t pool_size = 4);
    ~http_connection_pool();

    // 获取连接
    std::shared_ptr<http_connection> get_connection(const std::string& host, uint16_t port);

    // 返回连接
    void return_connection(std::shared_ptr<http_connection> conn);

    // 清理空闲连接
    void cleanup();
};
```

## [S3] HTTP 协议解析器

### http_parser

```cpp
class http_parser {
public:
    // 解析请求（失败抛出 http_parse_error）
    static request parse_request(const std::string& raw);

    // 尝试从流式缓冲区解析一个完整的 HTTP 请求（数据不足返回 std::nullopt）
    static std::optional<request> try_parse_request(const std::string& buffer, size_t& consumed);

    // 解析响应
    static response parse_response(const std::string& raw);

    // 解析请求行
    static void parse_request_line(const std::string& line,
                                   method& out_method,
                                   std::string& out_url,
                                   version& out_version);

    // 解析状态行
    static void parse_status_line(const std::string& line,
                                  version& out_version,
                                  int& out_status_code,
                                  std::string& out_reason);

    // 解析头部键值对
    static headers_type parse_headers(const std::string& header_block);

    // 从 socket 读取并解析完整 HTTP 响应
    using read_fn = std::function<int(uint8_t* buf, size_t len)>;
    static response read_response(read_fn reader, uint32_t timeout_ms = 30000);
};
```

`http_parser` 是无状态静态类，所有方法均为 `static`，无需实例化。

### 解析异常

```cpp
class http_parse_error : public std::runtime_error {
public:
    explicit http_parse_error(const std::string& message);
};
```

### 解析结果

```cpp
// 请求解析结果（见 http_request.hpp）
struct request {
    method method_ = method::get;                 ///< HTTP 方法
    std::string url_;                             ///< 请求 URL
    version version_ = version::http_1_1;         ///< HTTP 版本
    headers_type headers;                         ///< 请求头
    query_params_type query_params;               ///< 查询参数
    std::string body;                             ///< 请求体（文本）
    std::vector<uint8_t> body_binary;             ///< 请求体（二进制）
    body_type body_type_ = body_type::none;       ///< 请求体类型
    std::string host;                             ///< 目标主机（Host 头）
};

// 响应解析结果（见 http_response.hpp）
struct response {
    version version_ = version::http_1_1;         ///< HTTP 版本
    int status_code = 0;                          ///< 状态码
    std::string reason_phrase;                    ///< 原因短语
    headers_type headers;                         ///< 响应头
    std::string body;                             ///< 响应体文本
    std::vector<uint8_t> body_binary;             ///< 响应体二进制
};
```

## [S4] URL 解析

### url_parser

```cpp
class url_parser {
public:
    url_parser();
    ~url_parser();

    // 解析 URL
    bool parse(const std::string& url);

    // 获取各部分
    std::string get_scheme() const;
    std::string get_host() const;
    uint16_t get_port() const;
    std::string get_path() const;
    std::string get_query() const;
    std::string get_fragment() const;

    // 获取查询参数
    http::query_params_type get_query_params() const;
};
```

### URL 编码/解码

```cpp
// URL 编码
std::string url_encode(const std::string& str);

// URL 解码
std::string url_decode(const std::string& str);
```

### 使用示例

```cpp
#include "network/core/url_parser.hpp"
#include <iostream>

void url_example() {
    network::http::url_parser parser;
    
    if (parser.parse("https://example.com:8443/path?key=value#section")) {
        std::cout << "Scheme: " << parser.get_scheme() << std::endl;  // https
        std::cout << "Host: " << parser.get_host() << std::endl;      // example.com
        std::cout << "Port: " << parser.get_port() << std::endl;      // 8443
        std::cout << "Path: " << parser.get_path() << std::endl;      // /path
        std::cout << "Query: " << parser.get_query() << std::endl;    // key=value
        
        auto params = parser.get_query_params();
        std::cout << "key: " << params["key"] << std::endl;           // value
    }
}

// URL 编码/解码
std::string encoded = network::http::url_encode("hello world");  // hello%20world
std::string decoded = network::http::url_decode("hello%20world"); // hello world
```

## [S5] HTTP 类型定义

### http::method

```cpp
enum class method : uint8_t {
    get,
    post,
    put,
    del,
    head,
    options,
    patch
};
```

### http::headers_type

```cpp
using headers_type = std::map<std::string, std::string>;
```

### http::query_params_type

```cpp
using query_params_type = std::map<std::string, std::string>;
```

### http::status_code

```cpp
// 常用状态码
constexpr int OK = 200;
constexpr int CREATED = 201;
constexpr int NO_CONTENT = 204;
constexpr int MOVED_PERMANENTLY = 301;
constexpr int FOUND = 302;
constexpr int NOT_MODIFIED = 304;
constexpr int BAD_REQUEST = 400;
constexpr int UNAUTHORIZED = 401;
constexpr int FORBIDDEN = 403;
constexpr int NOT_FOUND = 404;
constexpr int INTERNAL_SERVER_ERROR = 500;
```

## [S6] 使用示例

### 连接池

```cpp
#include "network/core/http_connection.hpp"

// 创建连接池
network::http::http_connection_pool pool(8);

// 获取连接
auto conn = pool.get_connection("example.com", 443);

// 使用连接发送请求...

// 返回连接到池
pool.return_connection(conn);
```

### 解析 HTTP 请求

```cpp
#include "network/core/http_parser.hpp"
#include "network/core/http_types.hpp"
#include <iostream>

std::string raw_request = 
    "GET /api/users?page=1 HTTP/1.1\r\n"
    "Host: example.com\r\n"
    "Accept: application/json\r\n"
    "\r\n";

// http_parser 为无状态静态类，直接调用静态方法（失败抛出 http_parse_error）
network::http::request req = network::http::http_parser::parse_request(raw_request);

std::cout << "Method: " << network::http::method_to_string(req.method_) << std::endl;
std::cout << "URL: " << req.url_ << std::endl;
std::cout << "Host: " << req.headers.at("Host") << std::endl;
```

## [S7] 注意事项

1. **连接池管理**：连接池会自动管理空闲连接，无需手动清理
2. **Keep-Alive**：默认启用 Keep-Alive，提高连接复用效率
3. **URL 编码**：特殊字符需要 URL 编码，如空格、中文等
4. **解析并发边界**：`http_parser` 是无状态静态类（include/network/core/http_parser.hpp 全部为
   `static` 方法，无实例状态），静态方法本身**可多线程并发调用**（各自传入独立的字符串参数即互不干扰）。
   需要串行保护的是**流式解析的共享缓冲区**：多线程共享同一份流式数据时，`try_parse_request` 的
   `buffer`（累积的原始数据）与 `consumed`（出参，本请求消耗字节数）若被并发读写会产生数据竞争——
   同一条连接的累积缓冲区只允许所属线程读写，跨连接各自持有独立 buffer 则天然无竞争。
5. **内存管理**：连接池使用 `shared_ptr` 管理连接生命周期
6. **SSL 依赖**：HTTPS 功能需要 OpenSSL 库，CMake 自动检测并链接
7. **SSL 初始化**：SSL 上下文为全局单例，首次使用时自动初始化
