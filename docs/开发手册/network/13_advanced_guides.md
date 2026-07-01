# 高级指南

## [S1] 概述

本文档介绍 Network 模块的高级使用场景，包括自定义服务器、连接池调优、高性能场景和平台差异处理。

## [S2] 自定义协议服务器

基于 `tcp_server` 实现自定义应用层协议：

```cpp
#include "network/network.hpp"
#include <iostream>
#include <map>
#include <functional>

class CustomProtocolServer {
public:
    using Handler = std::function<std::string(const std::string&)>;

    void register_handler(const std::string& command, Handler handler) {
        handlers_[command] = std::move(handler);
    }

    void start(uint16_t port) {
        server_.set_on_client_connected(
            [this](network::handle_type h, const network::address& a) {
                std::cout << "客户端连接: " << a.to_string() << std::endl;
            }
        );

        server_.set_on_data_received(
            [this](network::handle_type h, const uint8_t* data, size_t len) {
                std::string request(reinterpret_cast<const char*>(data), len);
                std::string response = process_request(request);
                
                auto resp_data = reinterpret_cast<const uint8_t*>(response.data());
                server_.broadcast(resp_data, response.size());
            }
        );

        server_.listen(port);
    }

    void stop() {
        server_.stop();
    }

private:
    std::string process_request(const std::string& request) {
        // 简单协议: "COMMAND:ARGS"
        auto pos = request.find(':');
        std::string command = (pos != std::string::npos) ? 
            request.substr(0, pos) : request;
        std::string args = (pos != std::string::npos) ? 
            request.substr(pos + 1) : "";

        auto it = handlers_.find(command);
        if (it != handlers_.end()) {
            return it->second(args);
        }
        
        return "ERROR:Unknown command";
    }

    network::tcp_server server_;
    std::map<std::string, Handler> handlers_;
};

// 使用示例
void custom_protocol_example() {
    network::network_init init;
    
    CustomProtocolServer server;
    
    server.register_handler("ECHO", [](const std::string& args) {
        return "ECHO:" + args;
    });
    
    server.register_handler("TIME", [](const std::string& args) {
        auto now = std::chrono::system_clock::now();
        auto time = std::chrono::system_clock::to_time_t(now);
        return "TIME:" + std::string(std::ctime(&time));
    });
    
    server.start(9000);
    
    // 服务器运行中...
    
    server.stop();
}
```

## [S3] 连接池调优

### HTTP 连接池配置

```cpp
#include "network/http_api.hpp"

void connection_pool_tuning() {
    network::network_init init;
    
    network::api::http_client_config config;
    config.base_url = "https://api.example.com";
    
    // 根据场景调整连接池大小
    // 高并发场景：增大连接池
    config.connection_pool_size = 16;
    
    // 低延迟场景：减少连接池，复用连接
    config.connection_pool_size = 2;
    
    // Keep-Alive 配置
    config.keep_alive = true;
    config.connect_timeout_ms = 5000;
    config.read_timeout_ms = 10000;
    
    network::api::http_client client(config);
    
    // 使用客户端...
}
```

### 连接池监控

```cpp
// 监控连接池状态
class ConnectionPoolMonitor {
public:
    void on_connection_acquired() {
        ++active_connections_;
    }
    
    void on_connection_released() {
        --active_connections_;
    }
    
    size_t get_active_connections() const {
        return active_connections_;
    }

private:
    std::atomic<size_t> active_connections_{0};
};
```

## [S4] 高性能场景

### 异步并发请求

```cpp
#include "network/http_api.hpp"
#include <vector>
#include <future>

void high_concurrency_requests() {
    network::network_init init;
    
    network::api::http_client_config config;
    config.base_url = "https://api.example.com";
    config.connection_pool_size = 8;
    
    network::api::http_client client(config);
    
    // 并发发送多个请求
    std::vector<std::future<network::http::response>> futures;
    
    for (int i = 0; i < 100; ++i) {
        futures.push_back(client.get_async("/api/data?id=" + std::to_string(i)));
    }
    
    // 收集结果
    for (auto& future : futures) {
        auto resp = future.get();
        // 处理响应...
    }
}
```

### 批量数据处理

```cpp
void batch_data_processing() {
    network::network_init init;
    
    network::api::http_client client("https://api.example.com");
    
    // 分批处理数据
    const size_t batch_size = 1000;
    std::vector<std::string> data = load_data();
    
    for (size_t i = 0; i < data.size(); i += batch_size) {
        auto batch_end = std::min(i + batch_size, data.size());
        
        // 构建批量请求
        std::string json_batch = "[";
        for (size_t j = i; j < batch_end; ++j) {
            if (j > i) json_batch += ",";
            json_batch += data[j];
        }
        json_batch += "]";
        
        auto resp = client.post("/api/batch", json_batch, "application/json");
        
        if (resp.status_code != 200) {
            // 处理错误，可能需要重试
        }
    }
}
```

### 内存优化

```cpp
void memory_optimized_streaming() {
    network::network_init init;
    
    network::api::http_client client("https://api.example.com");
    
    // 流式处理大响应
    // 注意：当前实现可能不支持真正的流式处理
    // 需要根据实际 API 调整
    
    auto resp = client.get("/api/large-data");
    
    // 处理响应体...
}
```

## [S5] 平台差异处理

### Windows 特有

```cpp
#ifdef _WIN32
// Windows 初始化
WSADATA wsa_data;
int result = WSAStartup(MAKEWORD(2, 2), &wsa_data);
if (result != 0) {
    throw std::runtime_error("WSAStartup failed");
}

// 使用套接字...

// 清理
WSACleanup();
#endif
```

### Linux 特有

```cpp
#ifndef _WIN32
// Linux 忽略 SIGPIPE 信号
signal(SIGPIPE, SIG_IGN);

// 使用 POSIX Socket API...
#endif
```

### 跨平台封装

```cpp
// 使用 platform 层自动处理差异
#include "network/platform.hpp"

void cross_platform_socket() {
    // 自动处理 Windows/Linux 差异
    auto sock = network::platform::create_socket(
        network::address_family::ipv4,
        network::protocol_type::tcp
    );
    
    // 使用套接字...
    
    network::platform::close(sock);
}
```

## [S6] 超时配置

### 连接超时

```cpp
network::api::http_client_config config;
config.connect_timeout_ms = 5000;  // 5秒连接超时
```

### 读写超时

```cpp
config.read_timeout_ms = 30000;   // 30秒读取超时
config.write_timeout_ms = 10000;  // 10秒写入超时
```

### TCP 套接字超时

```cpp
network::socket_config config;
config.timeout_ms = 5000;  // 5秒收发超时
```

## [S7] 错误恢复策略

### 自动重试

```cpp
#include <functional>

template<typename Func>
auto retry_with_backoff(Func&& func, int max_retries = 3, int initial_delay_ms = 1000) {
    int delay_ms = initial_delay_ms;
    
    for (int i = 0; i < max_retries; ++i) {
        try {
            return func();
        } catch (const network::network_exception& e) {
            if (i == max_retries - 1) {
                throw;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
            delay_ms *= 2;  // 指数退避
        }
    }
    
    throw std::runtime_error("Max retries exceeded");
}

// 使用
auto resp = retry_with_backoff([&]() {
    return client.get("/api/data");
});
```

### 断路器模式

```cpp
class CircuitBreaker {
public:
    enum class State { Closed, Open, HalfOpen };

    bool allow_request() {
        if (state_ == State::Open) {
            if (std::chrono::steady_clock::now() > next_attempt_) {
                state_ = State::HalfOpen;
                return true;
            }
            return false;
        }
        return true;
    }

    void record_success() {
        failure_count_ = 0;
        state_ = State::Closed;
    }

    void record_failure() {
        ++failure_count_;
        if (failure_count_ >= failure_threshold_) {
            state_ = State::Open;
            next_attempt_ = std::chrono::steady_clock::now() + 
                std::chrono::seconds(recovery_timeout_s_);
        }
    }

private:
    State state_ = State::Closed;
    int failure_count_ = 0;
    int failure_threshold_ = 5;
    int recovery_timeout_s_ = 30;
    std::chrono::steady_clock::time_point next_attempt_;
};
```

## [S8] 注意事项

1. **线程安全**：单个客户端实例不应多线程并发使用
2. **资源管理**：注意连接池大小，避免资源耗尽
3. **超时设置**：根据网络环境调整超时时间
4. **错误恢复**：实现合理的重试和回退策略
5. **性能监控**：监控连接池状态和请求延迟
