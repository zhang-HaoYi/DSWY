# MyLib - C++ 线程库

一个轻量级、高效的C++线程池实现，支持固定大小和动态扩展两种模式。

## 特性

- **单例模式**：全局唯一线程池实例，方便使用
- **两种运行模式**：
  - 固定大小线程池：核心线程数固定，不创建临时线程
  - 动态扩展线程池：核心线程常驻，负载高时自动创建临时线程
- **任务令牌机制**：使用 `task_token<T>` 包装 `std::future<T>`，提供更简洁的API
- **异常安全**：任务异常会被捕获并可通过 `task_token::get()` 重新抛出
- **线程安全**：所有公共方法都经过线程安全设计
- **资源自动管理**：临时线程自动销毁，无需手动管理

## 文件结构

```
mylib/include/thread/
├── pool.h              # 线程池主类
├── task_token.h        # 任务令牌模板类
└── test_and_example.h  # 使用示例和测试
```

## 快速开始

### 1. 包含头文件

```cpp
#include "thread/pool.h"
#include "thread/task_token.h"
```

### 2. 初始化线程池

**固定大小模式**（4个核心线程，不扩展）：
```cpp
auto& pool = thread::thread_pool::get_instance();
pool.init(4, false);  // 核心线程数=4, 不允许扩展
```

**动态扩展模式**（2个核心线程，最大6个线程）：
```cpp
auto& pool = thread::thread_pool::get_instance();
pool.init(2, true, 6);  // 核心线程数=2, 允许扩展, 最大线程数=6
```

> **注意**：默认核心线程数为 CPU 核心数。如果未指定最大线程数且允许扩展，默认为 `核心线程数 * 2`。

### 3. 提交任务

```cpp
// 无返回值任务
auto token1 = pool.submit([]() {
    std::cout << "Hello from thread " << std::this_thread::get_id() << std::endl;
});

// 有返回值任务
auto token2 = pool.submit([](int a, int b) {
    return a + b;
}, 3, 4);

// 获取结果（阻塞直到完成）
int result = token2.get();
std::cout << "Result: " << result << std::endl;

// 或者只等待完成，不获取结果
token1.wait();
```

### 4. 关闭线程池

```cpp
pool.shut_down();  // 优雅关闭，等待所有任务完成
```

## API 参考

### `thread_pool`

#### 静态方法

- `static thread_pool& get_instance()`：获取单例实例

#### 初始化与销毁

- `void init(size_t core_threads = std::thread::hardware_concurrency(), bool allow_expand = false, size_t max_threads = 0)`：初始化线程池
  - `core_threads`：核心线程数（默认：CPU核心数）
  - `allow_expand`：是否允许动态扩展（默认：false）
  - `max_threads`：最大线程数（仅当 `allow_expand=true` 时有效，默认：`core_threads * 2`）

- `void shut_down()`：关闭线程池，等待所有任务完成
- `~thread_pool()`：析构函数会自动调用 `shut_down()`

#### 任务提交

- `template<typename Func, typename... Args> task_token<std::invoke_result_t<Func, Args...>> submit(Func&& func, Args&&... args)`：提交任务
  - 返回 `task_token<ReturnType>`，用于获取结果或等待完成
  - 如果线程池未初始化，会抛出 `std::runtime_error`

#### 查询方法

- `bool is_initialized() const`：检查线程池是否已初始化

### `task_token<T>`

#### 构造函数

- `task_token(uint64_t id, std::future<T> future)`：内部使用，用户无需直接构造

#### 操作方法

- `T get()`：获取任务结果（阻塞直到任务完成），如果任务抛出异常，会重新抛出
- `void wait()`：等待任务完成，不获取结果
- `uint64_t id() const`：获取任务ID

#### 移动操作

- 支持移动构造和移动赋值
- 禁止拷贝构造和拷贝赋值

## 使用示例

完整示例请参考 `test_and_example.h` 文件。

```cpp
#include "thread/pool.h"
#include "thread/task_token.h"
#include <chrono>
#include <vector>

int main() {
    auto& pool = thread::thread_pool::get_instance();

    // 初始化：动态扩展模式，2个核心线程，最大6个
    pool.init(2, true, 6);

    std::vector<task_token<int>> tokens;
    for (int i = 0; i < 10; ++i) {
        tokens.push_back(pool.submit([i]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            return i * i;
        }));
    }

    // 收集结果
    for (auto& token : tokens) {
        std::cout << "Result: " << token.get() << std::endl;
    }

    pool.shut_down();
    return 0;
}
```

## 实现原理

### 线程池结构

- **核心线程**（`core_workers_`）：常驻线程，一直运行直到收到停止信号
- **临时线程**（`temp_thread_count_`）：动态创建的线程，任务队列为空时自动退出
- **任务队列**（`tasks_`）：`std::queue<std::function<void()>>`，存储待执行任务
- **同步机制**：`std::mutex` + `std::condition_variable` 保护队列和线程同步

### 工作流程

1. **任务提交**：
   - 创建 `std::promise` 和 `std::future` 用于结果传递
   - 封装用户函数为 `std::function<void()>`，内部会设置promise值或异常
   - 将任务加入队列，通知一个等待的线程

2. **动态扩展**（仅当 `allow_expand=true`）：
   - 检查队列非空且当前线程数未达上限
   - 创建临时线程（detach模式），执行完后自动减少计数

3. **工作线程循环**：
   - 等待任务或停止信号
   - 取出任务并执行
   - 临时线程在队列为空时自动退出

4. **优雅关闭**：
   - 设置 `stop_` 标志
   - 通知所有线程
   - 等待核心线程join
   - 等待临时线程计数器归零

## 编译要求

- C++17 或更高版本（支持 `std::invoke_result_t`、`if constexpr` 等）
- 支持标准线程库（`<thread>`, `<mutex>`, `<future>` 等）

## 注意事项

1. **线程池是单例的**：`get_instance()` 始终返回同一个实例，多次调用 `init()` 会抛出异常
2. **任务异常处理**：任务抛出的异常会被捕获并存储在 `std::promise` 中，调用 `task_token::get()` 时会重新抛出
3. **临时线程生命周期**：临时线程是detach的，生命周期由系统管理，无需手动join
4. **关闭后不可重用**：调用 `shut_down()` 后，线程池不可再次初始化，需要重新创建实例（单例模式限制）
5. **性能考虑**：任务队列使用 `std::queue`，插入和取出都是O(1)；使用 `std::function` 可能有一定开销，适合中等粒度的任务

## 许可证

本项目为开源学习项目，可自由使用和修改。

## 作者

iFlow CLI / 心流 CLI
