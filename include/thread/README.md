# Thread 线程池模块

## 模块概述

thread 模块提供高性能线程池实现，支持任务调度、异步执行和任务管理能力。采用单例模式设计，支持核心线程常驻和临时线程智能扩展。

### 主要功能

- **高性能线程池**：核心线程常驻，支持临时线程智能扩展
- **核心线程状态跟踪**：实时跟踪核心线程忙碌/空闲状态
- **智能任务分配**：仅核心线程满载时才创建临时线程
- **任务令牌**：封装任务结果，支持异步获取返回值
- **动态扩展**：负载高峰时自动创建临时线程，任务完成后销毁
- **任务队列**：FIFO 顺序执行，支持任意参数和返回值
- **优雅关闭**：等待所有任务完成后再退出
- **线程安全**：所有成员变量访问均有同步机制保护

---

## 核心类/函数

### 核心类

| 类名 | 说明 |
|------|------|
| `thread_pool` | 线程池类（单例模式），支持核心线程和临时线程扩展 |
| `task_token<T>` | 任务令牌模板类，封装 `std::future`，提供任务 ID 管理和结果获取功能 |

### 核心函数

| 函数 | 说明 |
|------|------|
| `get_pool()` | 获取线程池实例的便捷函数 |
| `get_instance()` | 获取单例实例 |

---

## 文件结构

```
thread/
├── thread.hpp       # 模块主入口，包含所有组件
├── pool.hpp         # 线程池实现（单例模式）
└── task_token.hpp   # 任务令牌，封装 std::future
```

| 文件 | 功能 |
|------|------|
| `thread.hpp` | 模块主入口，统一包含所有组件 |
| `pool.hpp` | 线程池核心实现，支持核心线程/临时线程 |
| `task_token.hpp` | 任务令牌，用于获取异步任务结果 |

---

## 使用示例

### 1. 初始化线程池

```cpp
#include <thread/thread.hpp>

int main() {
    // 获取线程池单例并初始化
    auto& pool = thread::get_pool();
    pool.init(
        4,              // 核心线程数
        true,           // 允许动态扩展
        8               // 最大线程数（0 表示自动计算）
    );
    
    // 线程池操作...
    
    // 关闭线程池
    pool.shut_down();
    return 0;
}
```

### 2. 提交任务

```cpp
#include <thread/thread.hpp>
#include <iostream>

void submit_tasks() {
    auto& pool = thread::get_pool();
    pool.init(4, true, 8);
    
    // 提交无返回值任务
    auto token1 = pool.submit([]() {
        std::cout << "Hello from thread pool!" << std::endl;
    });
    
    // 提交带参数任务
    auto token2 = pool.submit([](int a, int b) {
        return a + b;
    }, 10, 20);
    
    // 获取结果
    int result = token2.get();  // result = 30
    std::cout << "结果: " << result << std::endl;
    
    pool.shut_down();
}
```

### 3. 等待任务完成

```cpp
#include <thread/thread.hpp>

void wait_for_tasks() {
    auto& pool = thread::get_pool();
    pool.init(4);
    
    auto token = pool.submit([]() {
        // 长时间任务
        std::this_thread::sleep_for(std::chrono::seconds(2));
        return 42;
    });
    
    // 阻塞等待任务完成
    token.wait();
    
    // 获取任务ID
    uint64_t id = token.id();
    std::cout << "任务 " << id << " 已完成" << std::endl;
    
    pool.shut_down();
}
```

### 4. 完整示例

```cpp
#include <thread/thread.hpp>
#include <iostream>
#include <vector>

int main() {
    // 初始化线程池
    auto& pool = thread::get_pool();
    pool.init(4, true, 8);
    
    // 提交多个任务
    std::vector<thread::task_token<int>> tokens;
    for (int i = 0; i < 10; ++i) {
        tokens.push_back(pool.submit([i]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            return i * i;
        }));
    }
    
    // 获取所有结果
    for (auto& token : tokens) {
        std::cout << "Task " << token.id() 
                  << " result: " << token.get() << std::endl;
    }
    
    // 关闭线程池
    pool.shut_down();
    return 0;
}
```

---

## 依赖关系

### 外部依赖

- C++17 标准库
  - `<thread>` - 线程支持
  - `<mutex>` - 互斥锁
  - `<condition_variable>` - 条件变量
  - `<future>` - 异步结果
  - `<atomic>` - 原子操作
  - `<queue>` - 任务队列
  - `<tuple>` - 参数打包

### 内部依赖

```
thread.hpp
    └── pool.hpp
            ├── task_token.hpp
            │       └── config/config.hpp
            └── message/print.hpp
```

---

## 注意事项

1. **初始化顺序**：使用前必须调用 `init()` 方法初始化线程池
2. **线程安全**：线程池本身是线程安全的，可在多线程环境中使用
3. **资源释放**：程序结束前调用 `shut_down()` 确保资源正确释放
4. **任务异常**：任务中抛出的异常会通过 `task_token::get()` 重新抛出
5. **智能扩展**：临时线程仅在核心线程满载时创建，减少资源浪费
6. **性能优化**：核心线程状态跟踪避免核心线程空闲时创建临时线程

## 性能测试

测试环境：4核心线程，最大8线程

| 测试场景 | 任务数 | 执行时间 | 临时线程创建 |
|---------|-------|---------|-------------|
| 高并发短任务（10ms） | 20 | 84ms | 否（核心线程足够） |
| 长任务触发临时线程 | 8 | 201ms | 是（核心线程满载） |
| 任务数=核心线程数 | 4 | 60ms | 否（核心线程足够） |
