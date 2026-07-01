# API 核心字典 — 鉴权与重定向

## [S1] 概述

鉴权处理器和重定向处理器为 HTTP 客户端提供认证和重定向跟踪功能。

## [S2] 鉴权处理器

### auth_handler 基类

```cpp
class auth_handler {
public:
    virtual ~auth_handler() = default;
    
    // 应用鉴权到请求
    virtual void apply(network::http::request& req) = 0;
};
```

### basic_auth

```cpp
class basic_auth : public auth_handler {
public:
    basic_auth(const std::string& username, const std::string& password);
    ~basic_auth() override;

    void apply(network::http::request& req) override;
};
```

HTTP Basic 认证，将用户名:密码进行 Base64 编码后放入 `Authorization` 头。

**使用示例**：

```cpp
#include "network/core/auth_handler.hpp"

// Basic 认证
auto auth = std::make_unique<network::http::basic_auth>("user", "password");
auth->apply(request);
// 请求头添加: Authorization: Basic dXNlcjpwYXNzd29yZA==
```

### bearer_auth

```cpp
class bearer_auth : public auth_handler {
public:
    bearer_auth(const std::string& token);
    ~bearer_auth() override;

    void apply(network::http::request& req) override;
};
```

Bearer Token 认证，将 token 放入 `Authorization` 头。

**使用示例**：

```cpp
// Bearer Token 认证
auto auth = std::make_unique<network::http::bearer_auth>("my-jwt-token");
auth->apply(request);
// 请求头添加: Authorization: Bearer my-jwt-token
```

### 自定义鉴权

继承 `auth_handler` 实现自定义鉴权：

```cpp
class api_key_auth : public network::http::auth_handler {
public:
    api_key_auth(const std::string& key_name, const std::string& key_value)
        : key_name_(key_name), key_value_(key_value) {}

    void apply(network::http::request& req) override {
        req.headers[key_name_] = key_value_;
    }

private:
    std::string key_name_;
    std::string key_value_;
};

// 使用
auto auth = std::make_unique<api_key_auth>("X-API-Key", "my-secret-key");
```

## [S3] 重定向处理器

### redirect_handler

```cpp
class redirect_handler {
public:
    redirect_handler(uint32_t max_redirects = 5);
    ~redirect_handler();

    // 禁止拷贝
    redirect_handler(const redirect_handler&) = delete;
    redirect_handler& operator=(const redirect_handler&) = delete;

    // 重置
    void reset();

    // 检查是否应该跟随重定向
    bool should_follow(const network::http::response& resp) const;

    // 获取重定向目标 URL
    std::string get_redirect_url(const network::http::request& req,
                                  const network::http::response& resp) const;

    // 检查重定向次数
    bool is_limit_reached() const;

    // 获取当前重定向次数
    uint32_t get_redirect_count() const;
};
```

### 重定向状态码

| 状态码 | 说明 | 是否可缓存 |
|--------|------|------------|
| 301 | 永久重定向 | 是 |
| 302 | 临时重定向 | 否 |
| 303 | 查看其他 | 否 |
| 307 | 临时重定向（保持方法） | 否 |
| 308 | 永久重定向（保持方法） | 是 |

## [S4] 使用示例

### HTTP 客户端鉴权

```cpp
#include "network/http_api.hpp"

void auth_example() {
    network::network_init init;

    network::api::http_client_config config;
    config.base_url = "https://api.example.com";

    network::api::http_client client(config);

    // 设置 Basic 鉴权
    client.set_auth(std::make_unique<network::http::basic_auth>("user", "pass"));

    auto resp = client.get("/protected");
    
    // 切换为 Bearer Token
    client.set_auth(std::make_unique<network::http::bearer_auth>("token123"));
    
    auto resp2 = client.get("/protected");
}
```

### 重定向处理

```cpp
#include "network/core/redirect_handler.hpp"

void redirect_example() {
    network::http::redirect_handler handler(5);  // 最多 5 次重定向
    
    network::http::request req;
    req.method = network::http::method::get;
    req.path = "/old-url";
    
    // 模拟收到 301 重定向响应
    network::http::response resp;
    resp.status_code = 301;
    resp.headers["Location"] = "/new-url";
    
    if (handler.should_follow(resp)) {
        std::string new_url = handler.get_redirect_url(req, resp);
        std::cout << "重定向到: " << new_url << std::endl;
        
        // 重置请求并发送新请求
        req.path = new_url;
        // ... 发送新请求 ...
    }
}
```

### 完整重定向流程

```cpp
#include "network/http_api.hpp"

void follow_redirects() {
    network::network_init init;
    
    network::api::http_client_config config;
    config.follow_redirects = true;
    config.max_redirects = 10;
    
    network::api::http_client client(config);
    
    // 自动处理重定向
    auto resp = client.get("http://example.com/old-page");
    // 客户端会自动跟随 301/302 重定向
    std::cout << "最终响应: " << resp.status_code << std::endl;
}
```

## [S5] 注意事项

1. **凭证安全**：Basic 认证密码以 Base64 编码（非加密），建议配合 HTTPS 使用
2. **Token 过期**：Bearer Token 可能过期，需要刷新机制
3. **重定向循环**：重定向处理器会检测循环重定向
4. **方法保持**：307/308 重定向保持原请求方法，301/302 可能降级为 GET
5. **敏感信息**：重定向时注意 `Authorization` 头的安全
