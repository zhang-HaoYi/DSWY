# 反模式与避坑指南

## [S1] 概述

本文档列出 Network 模块使用中的常见错误和反模式，帮助开发者避免典型问题。

## [S2] 资源泄漏

### 反模式 1：忘记初始化

```cpp
// 错误：未初始化网络子系统
void bad_example() {
    network::tcp_client client;
    client.connect("127.0.0.1", 8080);  // Windows 上会失败
}
```

```cpp
// 正确：使用 RAII 初始化
void good_example() {
    network::network_init init;
    
    network::tcp_client client;
    client.connect("127.0.0.1", 8080);
}
```

### 反模式 2：手动管理套接字

```cpp
// 错误：手动管理，异常时可能泄漏
void bad_example() {
    auto sock = network::platform::create_socket(...);
    
    // 如果这里抛出异常，sock 不会被关闭
    do_something_that_may_throw();
    
    network::platform::close(sock);
}
```

```cpp
// 正确：使用 RAII 封装
void good_example() {
    network::tcp_client client;
    client.connect("127.0.0.1", 8080);
    
    // 析构时自动关闭
}
```

### 反模式 3：移动后使用

```cpp
// 错误：移动后使用源对象
void bad_example() {
    network::tcp_client client1;
    client1.connect("127.0.0.1", 8080);
    
    network::tcp_client client2 = std::move(client1);
    
    // 错误：client1 已被移动，状态未定义
    client1.send_data(data, length);
}
```

```cpp
// 正确：移动后不使用源对象
void good_example() {
    network::tcp_client client1;
    client1.connect("127.0.0.1", 8080);
    
    network::tcp_client client2 = std::move(client1);
    
    // 正确：使用 client2
    client2.send_data(data, length);
}
```

## [S3] 线程安全

### 反模式 4：多线程并发使用同一客户端

```cpp
// 错误：多线程并发使用同一客户端
void bad_example() {
    network::network_init init;
    network::tcp_client client;
    client.connect("127.0.0.1", 8080);
    
    std::thread t1([&client]() {
        client.send_data(data1, len1);  // 竞态条件
    });
    
    std::thread t2([&client]() {
        client.send_data(data2, len2);  // 竞态条件
    });
    
    t1.join();
    t2.join();
}
```

```cpp
// 正确：每个线程使用独立客户端
void good_example() {
    network::network_init init;
    
    std::thread t1([]() {
        network::tcp_client client1;
        client1.connect("127.0.0.1", 8080);
        client1.send_data(data1, len1);
    });
    
    std::thread t2([]() {
        network::tcp_client client2;
        client2.connect("127.0.0.1", 8080);
        client2.send_data(data2, len2);
    });
    
    t1.join();
    t2.join();
}
```

### 反模式 5：回调中不加锁

```cpp
// 错误：回调中访问共享数据不加锁
std::vector<std::string> messages;

server.set_on_data_received([&](network::handle_type h, const uint8_t* data, size_t len) {
    // 竞态条件：多个客户端可能同时触发回调
    messages.push_back(std::string(reinterpret_cast<const char*>(data), len));
});
```

```cpp
// 正确：使用互斥锁保护共享数据
std::vector<std::string> messages;
std::mutex messages_mutex;

server.set_on_data_received([&](network::handle_type h, const uint8_t* data, size_t len) {
    std::lock_guard<std::mutex> lock(messages_mutex);
    messages.push_back(std::string(reinterpret_cast<const char*>(data), len));
});
```

## [S4] 超时配置

### 反模式 6：不设置超时

```cpp
// 错误：不设置超时，可能导致永久阻塞
void bad_example() {
    network::tcp_client client;
    client.connect("127.0.0.1", 8080);
    
    // 如果服务器无响应，将永久阻塞
    uint8_t buffer[1024];
    size_t received;
    client.receive_data(buffer, sizeof(buffer), received);
}
```

```cpp
// 正确：设置合理的超时
void good_example() {
    network::tcp_client client;
    client.connect("127.0.0.1", 8080);
    
    // 设置接收超时
    uint8_t buffer[1024];
    size_t received;
    auto result = client.receive_all(buffer, sizeof(buffer), received, 5000);  // 5秒超时
    
    if (!result.success) {
        // 处理超时错误
    }
}
```

### 反模式 7：超时设置过短

```cpp
// 错误：超时设置过短
network::api::http_client_config config;
config.connect_timeout_ms = 100;   // 100ms 太短
config.read_timeout_ms = 100;      // 100ms 太短
```

```cpp
// 正确：根据场景设置合理超时
network::api::http_client_config config;
config.connect_timeout_ms = 5000;   // 5秒连接超时
config.read_timeout_ms = 30000;     // 30秒读取超时
```

## [S5] 错误处理

### 反模式 8：忽略错误返回值

```cpp
// 错误：忽略错误返回值
void bad_example() {
    network::tcp_client client;
    client.connect("127.0.0.1", 8080);  // 不检查返回值
    
    const char* msg = "Hello";
    client.send_data(reinterpret_cast<const uint8_t*>(msg), strlen(msg));  // 不检查返回值
}
```

```cpp
// 正确：检查所有操作的返回值
void good_example() {
    network::tcp_client client;
    auto connect_result = client.connect("127.0.0.1", 8080);
    
    if (!connect_result.success) {
        std::cerr << "连接失败: " << connect_result.error_message << std::endl;
        return;
    }
    
    const char* msg = "Hello";
    auto send_result = client.send_data(
        reinterpret_cast<const uint8_t*>(msg), 
        strlen(msg)
    );
    
    if (!send_result.success) {
        std::cerr << "发送失败: " << send_result.error_message << std::endl;
    }
}
```

### 反模式 9：异常处理不完整

```cpp
// 错误：只捕获特定异常
void bad_example() {
    try {
        network::api::http_client client("https://api.example.com");
        auto resp = client.get("/data");
    } catch (const network::http::http_exception& e) {
        // 只处理 HTTP 异常，忽略其他异常
    }
}
```

```cpp
// 正确：完整异常处理
void good_example() {
    try {
        network::api::http_client client("https://api.example.com");
        auto resp = client.get("/data");
    } catch (const network::http::http_exception& e) {
        std::cerr << "HTTP 错误: " << e.status_code() << " - " << e.what() << std::endl;
    } catch (const network::network_exception& e) {
        std::cerr << "网络错误: " << e.error_code() << " - " << e.what() << std::endl;
    } catch (const std::exception& e) {
        std::cerr << "未知错误: " << e.what() << std::endl;
    }
}
```

## [S6] 协议使用

### 反模式 10：UDP 用于需要可靠传输的场景

```cpp
// 错误：UDP 不保证送达
void bad_example() {
    network::udp_socket udp;
    udp.bind(0);
    
    // 发送关键数据，但 UDP 不保证送达
    udp.send_to(dest, critical_data, len);
}
```

```cpp
// 正确：关键数据使用 TCP
void good_example() {
    network::tcp_client client;
    client.connect("127.0.0.1", 8080);
    
    // TCP 保证送达
    client.send_data(critical_data, len);
}
```

### 反模式 11：HTTP 1.0 不使用 Keep-Alive

```cpp
// 错误：频繁创建/关闭连接
void bad_example() {
    for (int i = 0; i < 100; ++i) {
        network::api::http_client client("https://api.example.com");
        client.get("/api/data");  // 每次都创建新连接
    }
}
```

```cpp
// 正确：复用连接
void good_example() {
    network::api::http_client_config config;
    config.keep_alive = true;
    
    network::api::http_client client(config);
    
    for (int i = 0; i < 100; ++i) {
        client.get("/api/data");  // 复用连接
    }
}
```

## [S7] 内存管理

### 反模式 12：大文件一次性加载

```cpp
// 错误：大文件一次性加载到内存
void bad_example() {
    std::ifstream file("large_file.bin", std::ios::binary);
    std::string content((std::istreambuf_iterator<char>(file)),
                        std::istreambuf_iterator<char>());
    
    network::api::http_client client("https://api.example.com");
    client.post("/upload", content);  // 内存占用过大
}
```

```cpp
// 正确：分块上传
void good_example() {
    network::api::http_client client("https://api.example.com");
    client.upload("/upload", "large_file.bin");  // 使用文件上传接口
}
```

### 反模式 13：缓冲区过小

```cpp
// 错误：缓冲区过小
void bad_example() {
    uint8_t buffer[64];  // 缓冲区太小
    size_t received;
    client.receive_data(buffer, sizeof(buffer), received);
}
```

```cpp
// 正确：使用足够大的缓冲区
void good_example() {
    uint8_t buffer[8192];  // 合理大小的缓冲区
    size_t received;
    client.receive_data(buffer, sizeof(buffer), received);
}
```

## [S8] 性能问题

### 反模式 14：同步阻塞

```cpp
// 错误：同步阻塞影响响应性
void bad_example() {
    for (const auto& url : urls) {
        auto resp = client.get(url);  // 阻塞等待每个请求
        process_response(resp);
    }
}
```

```cpp
// 正确：使用异步请求
void good_example() {
    std::vector<std::future<network::http::response>> futures;
    
    for (const auto& url : urls) {
        futures.push_back(client.get_async(url));  // 异步请求
    }
    
    for (auto& future : futures) {
        auto resp = future.get();
        process_response(resp);
    }
}
```

### 反模式 15：频繁创建/销毁客户端

```cpp
// 错误：频繁创建/销毁客户端
void bad_example() {
    for (int i = 0; i < 1000; ++i) {
        network::api::http_client client("https://api.example.com");
        client.get("/api/data");  // 频繁创建/销毁
    }
}
```

```cpp
// 正确：复用客户端
void good_example() {
    network::api::http_client client("https://api.example.com");
    
    for (int i = 0; i < 1000; ++i) {
        client.get("/api/data");  // 复用客户端
    }
}
```

## [S9] 检查清单

### 使用前检查

- [ ] 是否调用了 `network_init` 初始化？
- [ ] 是否设置了合理的超时时间？
- [ ] 是否检查了所有操作的返回值？

### 线程安全检查

- [ ] 是否有多线程并发使用同一客户端？
- [ ] 回调中访问共享数据是否加锁？
- [ ] 是否使用了合适的同步机制？

### 性能检查

- [ ] 是否启用了 Keep-Alive 连接复用？
- [ ] 是否使用了异步请求提高并发？
- [ ] 是否避免了频繁创建/销毁客户端？

### 错误处理检查

- [ ] 是否捕获了所有可能的异常？
- [ ] 是否实现了重试机制？
- [ ] 是否记录了错误日志？

## [S10] 总结

遵循以下原则可以避免大部分问题：

1. **RAII 优先**：使用 RAII 管理所有资源
2. **检查返回值**：所有操作都要检查返回值
3. **合理超时**：设置合理的超时时间
4. **线程安全**：多线程时注意数据同步
5. **错误恢复**：实现重试和回退机制
6. **性能优化**：使用连接池和异步请求
