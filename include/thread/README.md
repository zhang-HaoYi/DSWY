# Thread 模块

高性能线程池模块，提供任务调度、异步执行和任务管理能力。

## 模块概述

thread 模块提供了一套完整的线程管理解决方案：

- **线程池**：核心线程常驻，支持临时线程动态扩展
- **任务令牌**：封装任务结果，支持异步获取返回值
- **统一入口**：简洁的头文件组织，方便集成

## 文件结构

```
thread/
├── thread.hpp       # 模块主入口，包含所有组件
├── pool.hpp         # 线程池实现（单例模式）
└── task_token.hpp   # 任务令牌，封装 std::future
```

### 文件说明

| 文件 | 功能 |
|------|------|
| `thread.hpp` | 模块主入口，统一包含所有组件 |
| `pool.hpp` | 线程池核心实现，支持核心线程/临时线程 |
| `task_token.hpp` | 任务令牌，用于获取异步任务结果 |

## 快速开始

### 1. 创建线程池

```cpp
#include <thread/thread.hpp>

// 获取线程池单例并初始化
auto& pool = thread::get_pool();
pool.init(
    4,              // 核心线程数
    true,           // 允许动态扩展
    8               // 最大线程数（0 表示自动计算）
);
```

### 2. 提交任务

```cpp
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
```

### 3. 等待任务完成

```cpp
// 阻塞等待任务完成
token1.wait();

// 获取任务ID
uint64_t id = token2.id();
```

### 4. 关闭线程池

```cpp
// 优雅关闭，等待所有任务完成
pool.shut_down();
```

## 完整示例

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

## 核心特性

### 线程池 (thread_pool)

| 特性 | 说明 |
|------|------|
| 单例模式 | 全局唯一实例，通过 `get_pool()` 获取 |
| 核心线程 | 常驻线程，数量固定 |
| 临时线程 | 负载高峰时自动创建，任务完成后销毁 |
| 任务队列 | FIFO 顺序执行 |
| 优雅关闭 | 等待所有任务完成后再退出 |

### 任务令牌 (task_token)

| 方法 | 说明 |
|------|------|
| `get()` | 阻塞获取任务返回值 |
| `wait()` | 阻塞等待任务完成 |
| `id()` | 获取任务唯一标识 |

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

## 注意事项

1. **初始化顺序**：使用前必须调用 `init()` 方法初始化线程池
2. **线程安全**：线程池本身是线程安全的，可在多线程环境中使用
3. **资源释放**：程序结束前调用 `shut_down()` 确保资源正确释放
4. **任务异常**：任务中抛出的异常会通过 `task_token::get()` 重新抛出
