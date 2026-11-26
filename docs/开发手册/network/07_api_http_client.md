# API 核心字典 — HTTP 客户端

## [S1] 概述

`http_client` 提供完整的 HTTP 客户端功能，支持 GET/POST/PUT/DELETE/HEAD/OPTIONS/PATCH 七种方法，同步和异步请求，重定向跟踪，文件上传下载，可插拔鉴权。

## [S2] 配置结构

### http_client_config

```cpp
struct http_client_config {
    std::string base_url;                       ///< 基础 URL（可选）
    uint32_t connect_timeout_ms = 10000;        ///< 连接超时（毫秒）
    uint32_t read_timeout_ms = 30000;           ///< 读取超时（毫秒）
    uint32_t write_timeout_ms = 10000;          ///< 写入超时（毫秒）
    uint32_t max_redirects = 5;                 ///< 最大重定向次数（0=不跟随）
    bool follow_redirects = true;               ///< 是否跟随重定向
    bool keep_alive = true;                     ///< 是否启用 Keep-Alive
    size_t connection_pool_size = 4;            ///< 连接池大小
    std::string user_agent = "MyLib-HTTP/1.0";  ///< User-Agent
};
```

### 下载结果

```cpp
struct download_result {
    bool success;               ///< 是否成功
    std::string file_path;      ///< 保存路径
    int64_t file_size;          ///< 文件大小
    int64_t elapsed_ms;         ///< 耗时（毫秒）
    network::http::response response; ///< HTTP 响应
};
```

## [S3] 类定义

```cpp
class http_client {
public:
    explicit http_client(const http_client_config& config = {});
    ~http_client();

    http_client(const http_client&) = delete;
    http_client& operator=(const http_client&) = delete;
    http_client(http_client&&) noexcept;
    http_client& operator=(http_client&&) noexcept;
};
```

## [S4] 基础请求方法

### get

```cpp
network::http::response get(const std::string& url);
```

发送 GET 请求。

### post

```cpp
network::http::response post(const std::string& url,
                             const std::string& body = "",
                             const std::string& content_type = "");
```

发送 POST 请求。

### put

```cpp
network::http::response put(const std::string& url,
                            const std::string& body = "",
                            const std::string& content_type = "");
```

发送 PUT 请求。

### del

```cpp
network::http::response del(const std::string& url);
```

发送 DELETE 请求。

### head

```cpp
network::http::response head(const std::string& url);
```

发送 HEAD 请求。

### options

```cpp
network::http::response options(const std::string& url);
```

发送 OPTIONS 请求。

### patch

```cpp
network::http::response patch(const std::string& url,
                              const std::string& body = "",
                              const std::string& content_type = "");
```

发送 PATCH 请求。

### send

```cpp
network::http::response send(const network::http::request& req);
```

发送自定义请求。

## [S5] 异步请求方法

### get_async

```cpp
auto get_async(const std::string& url) -> std::future<network::http::response>;
```

异步 GET 请求，返回 `std::future`。

### post_async

```cpp
auto post_async(const std::string& url,
                const std::string& body = "",
                const std::string& content_type = "")
    -> std::future<network::http::response>;
```

### put_async / del_async / send_async

类似异步方法，返回 `std::future`。

## [S6] 文件上传

### upload (文件路径)

```cpp
network::http::response upload(const std::string& url,
                               const std::string& file_path,
                               const std::string& field_name = "file",
                               const std::string& file_name = "",
                               const network::http::query_params_type& extra_fields = {},
                               upload_progress_fn progress = nullptr);
```

上传本地文件。

### upload (内存数据)

```cpp
network::http::response upload(const std::string& url,
                               const std::string& file_name,
                               const uint8_t* data,
                               size_t length,
                               const std::string& field_name = "file",
                               const network::http::query_params_type& extra_fields = {},
                               upload_progress_fn progress = nullptr);
```

上传内存中的数据。

### 进度回调类型

```cpp
using upload_progress_fn = std::function<void(size_t bytes_sent, size_t total_bytes)>;
```

## [S7] 文件下载

### download

```cpp
download_result download(const std::string& url,
                         const std::string& save_path,
                         int64_t offset = 0,
                         download_progress_fn progress = nullptr);
```

下载文件到本地。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `url` | `const std::string&` | - | 下载 URL |
| `save_path` | `const std::string&` | - | 保存路径 |
| `offset` | `int64_t` | `0` | 断点续传偏移量 |
| `progress` | `download_progress_fn` | `nullptr` | 进度回调 |

### 进度回调类型

```cpp
using download_progress_fn = std::function<void(size_t bytes_received, int64_t total_bytes)>;
```

## [S8] 配置方法

### set_auth

```cpp
void set_auth(std::unique_ptr<network::http::auth_handler> auth);
```

设置鉴权处理器。

### set_default_header

```cpp
void set_default_header(const std::string& key, const std::string& value);
```

设置默认请求头。

### remove_default_header

```cpp
void remove_default_header(const std::string& key);
```

移除默认请求头。

### config / set_config

```cpp
const http_client_config& config() const;
void set_config(const http_client_config& config);
```

获取/更新配置。

## [S9] 使用示例

### 基础请求

```cpp
#include "network/http_api.hpp"
#include <iostream>

void http_client_example() {
    network::network_init init;

    // 创建客户端
    network::api::http_client_config config;
    config.base_url = "http://httpbin.org";
    config.follow_redirects = true;
    config.max_redirects = 5;

    network::api::http_client client(config);

    // GET 请求
    auto resp = client.get("/get");
    std::cout << "GET 响应: " << resp.status_code << std::endl;
    std::cout << "响应体: " << resp.body << std::endl;

    // POST JSON
    auto post_resp = client.post("/post", R"({"name":"test"})", "application/json");
    std::cout << "POST 响应: " << post_resp.status_code << std::endl;

    // 异步请求
    auto future = client.get_async("/get");
    auto async_resp = future.get();
    std::cout << "异步响应: " << async_resp.status_code << std::endl;
}
```

### 文件上传下载

```cpp
// 文件上传
auto upload_resp = client.upload("/upload", "/path/to/file.txt");
std::cout << "上传响应: " << upload_resp.status_code << std::endl;

// 带进度的上传
auto upload_resp2 = client.upload(
    "/upload", 
    "/path/to/large_file.zip",
    "file",
    "",
    {},
    [](size_t sent, size_t total) {
        std::cout << "\r上传进度: " << (sent * 100 / total) << "%" << std::flush;
    }
);

// 文件下载
auto dl_result = client.download("/file.zip", "./download.zip");
std::cout << "下载完成: " << dl_result.file_size << " 字节" << std::endl;

// 断点续传
auto dl_result2 = client.download("/file.zip", "./download.zip", dl_result.file_size);
```

### 鉴权

```cpp
// Basic 鉴权
client.set_auth(std::make_unique<network::http::basic_auth>("user", "pass"));

// Bearer Token 鉴权
client.set_auth(std::make_unique<network::http::bearer_auth>("my-token"));

auto resp = client.get("/protected");
```

### 自定义请求头

```cpp
client.set_default_header("X-Custom-Header", "value");
client.set_default_header("Accept-Language", "zh-CN");

auto resp = client.get("/api/data");

client.remove_default_header("X-Custom-Header");
```

## [S10] 响应体读取限制（chunked 不支持，重要）

`http_client::execute`（`src/network/api/http_client.cpp:531-544`）读取响应体的逻辑是：

```cpp
auto cl = resp.content_length();
if (cl > 0) {
    // 只按 Content-Length 补读剩余字节
}
// cl <= 0（无 Content-Length / chunked）→ 不继续读，body 就是首个 4096 字节缓冲里解析出来的那部分
```

由此产生三条实际限制：

1. **只按 `Content-Length` 读 body**：响应头没有 `Content-Length` 时，`execute` **不再继续读取**连接，`resp.body` 仅为首次 `receive_data`（缓冲 `uint8_t buffer[4096]`）里已经到达的部分。
2. **不处理 `Transfer-Encoding: chunked`**：`http_parser::parse_response`（字符串重载）不做 de-chunk，chunked 分帧字节会原样留在 `resp.body` 里（大小行、`\r\n`、终止块 `0\r\n\r\n` 都在），`resp.body` 长度 ≠ 真实载荷长度。`resp.is_chunked()` 只反映响应头，**不代表 body 已被解码**。
3. **单次缓冲上限 4096 字节**：即便服务端发了 `Content-Length`，如果它大于已收到的部分，会按 `Content-Length` 继续补读（这条路径是完整的）；但**没有 `Content-Length` 的响应（含 chunked）最多只拿到首个 4096 缓冲**，超过部分直接丢失且无任何异常/返回值提示。

### 对使用者的影响

- 请求返回 chunked 响应（不少框架/反代/流式接口默认 chunked）时，**`resp.body` 是分帧原始字节或截断内容，且不会被报告为错误** —— 属静默数据损坏，比抛异常更危险。
- 大响应（> 4096B）在 chunked 下必然截断。

### 规避方式

- **优先让服务端返回 `Content-Length`**（关闭 chunked / 显式设置长度），这是唯一稳妥路径。
- 无法控制服务端时：自行检查 `resp.is_chunked()`，按 chunked 分帧格式手工 de-chunk；并注意 body 可能已被 4096 缓冲截断，**不能假定拿到完整数据**——应显式判定不完整并失败，而不是把半包当成功回写。
- 参考实现：网关 `examples/网关/网关主程序/plugin_proxy.cpp::dechunk_body` 即按此规避（完整分帧可正确解出；解不出即返回失败，由上层回 `502 plugin_chunked_incomplete`，不做静默半包）。

> 注：`include/network/core/http_parser.hpp:5` 文件头声称「支持 Content-Length 和 chunked 传输」，但该能力仅存在于**流式重载** `read_response`（内部走 `read_chunked_body`）；`http_client` 走的是字符串重载 `parse_response`，**不做 de-chunk**。该文件头注释属过度声称，以本节描述的实际行为为准。

## [S11] 注意事项

1. **初始化**：使用前必须创建 `network_init` 实例
2. **线程安全**：单个 `http_client` 实例不应多线程并发使用
3. **重定向**：默认跟随重定向，可通过配置关闭
4. **连接池**：默认启用连接池复用，提高性能
5. **超时设置**：根据网络环境调整超时时间
6. **异常处理**：网络错误会抛出 `http_exception`
7. **chunked 响应**：不支持自动解码，且可能被 4096 缓冲截断，详见 [S10]
