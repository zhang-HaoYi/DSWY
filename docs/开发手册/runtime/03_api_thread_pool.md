# 线程池 API 字典

## 概述

线程池已从 `thread` 模块迁移到 `runtime` 模块。原 `thread::thread_pool` 通过转发头文件保持兼容。

## 新位置

```cpp
// 新位置
#include "runtime/thread_pool.hpp"

// 向后兼容（转发到新位置）
#include "thread/pool.hpp"
```

## 命名空间

```cpp
namespace runtime {
    class thread_pool;
    template<typename T> class task_token;
    thread_pool& get_pool();
}

// 向后兼容
namespace thread {
    using thread_pool = runtime::thread_pool;
    template<typename T> using task_token = runtime::task_token<T>;
    thread_pool& get_pool();
}
```

## thread_pool 类

### 单例访问

```cpp
static thread_pool& get_instance();
// 或
thread_pool& get_pool();  // 便捷函数
```

### 初始化

```cpp
void init(
    size_t core_threads = std::thread::hardware_concurrency(),
    bool allow_expand = true,
    size_t max_threads = 0  // 0 = core_threads * 2
);
```

### 任务提交

```cpp
// 完整功能：返回 task_token<T>
template<typename Func, typename... Args>
auto submit(Func&& func, Args&&... args)
    -> task_token<std::invoke_result_t<Func, Args...>>;

// 轻量级：void 任务，无 promise/future 开销
void submit_lightweight(std::function<void()> task);
```

### 生命周期

```cpp
bool is_initialized() const;
size_t core_threads() const;
void shut_down();
```

## task_token<T>

### 方法

```cpp
T get();           // 阻塞获取结果
void wait();       // 等待完成
uint64_t id();     // 获取任务 ID
```

### 注意事项

- 移动语义，不可拷贝
- `get()` 只能调用一次
- `wait()` 可以多次调用

## 使用示例

### 基本用法

```cpp
#include "runtime/thread_pool.hpp"

int main() {
    auto& pool = runtime::get_pool();
    pool.init(4);

    // 提交有返回值的任务
    auto token = pool.submit([](int a, int b) {
        return a + b;
    }, 10, 20);

    int result = token.get();  // 30

    // 提交无返回值的任务
    pool.submit_lightweight([]() {
        // 后台任务
    });

    pool.shut_down();
    return 0;
}
```

### 向后兼容

```cpp
#include "thread/pool.hpp"  // 转发头文件

int main() {
    auto& pool = thread::get_pool();
    pool.init(4);

    auto token = pool.submit([] { return 42; });
    int result = token.get();

    pool.shut_down();
    return 0;
}
```
