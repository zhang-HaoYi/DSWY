# 05 — 反模式与避坑指南

> 线程池模块的 6 大常见错误与正确做法

## 反模式 1：未初始化即使用

### ❌ 错误做法

```cpp
#include "thread/thread.hpp"

int main() {
    auto& pool = thread::get_pool();
    // 忘记调用 init()

    auto token = pool.submit([]() { return 42; });
    // 未定义行为：任务队列未创建，线程未启动
}
```

### ✅ 正确做法

```cpp
#include "thread/thread.hpp"

int main() {
    auto& pool = thread::get_pool();
    pool.init(4, true, 8);  // 先初始化

    auto token = pool.submit([]() { return 42; });
    int result = token.get();

    pool.shut_down();
    return 0;
}
```

### 原因分析

`init()` 负责创建核心工作线程和设置调度参数。跳过 `init()` 会导致：
- 任务被推入空队列但无工作线程消费
- `submit()` 内部的 `cv_.notify_one()` 无效
- 结果永远无法获取（`get()` 永久阻塞）

---

## 反模式 2：重复初始化

### ❌ 错误做法

```cpp
auto& pool = thread::get_pool();
pool.init(4);
pool.init(8);  // 抛出异常：线程池已初始化
```

### ✅ 正确做法

```cpp
auto& pool = thread::get_pool();
pool.init(4);

// 如果需要更改线程数，应先关闭再重新初始化
pool.shut_down();
pool.init(8);
```

### 原因分析

`init()` 检查 `initialized_` 标志，已初始化时直接抛出异常。这是为了防止：
- 多次创建工作线程导致资源泄漏
- 调度参数混乱（`core_threads_` / `max_threads_` 被覆盖）
- 工作线程状态不一致

---

## 反模式 3：move token 后继续使用

### ❌ 错误做法

```cpp
auto token = pool.submit([]() -> int {
    return 42;
});

auto moved_token = std::move(token);

int result = token.get();  // 未定义行为：token 已被 move
```

### ✅ 正确做法

```cpp
auto token = pool.submit([]() -> int {
    return 42;
});

// 方式 1：直接使用
int result = token.get();

// 方式 2：移动后使用新变量
auto moved_token = std::move(token);
int result = moved_token.get();
```

### 原因分析

`task_token` 仅支持移动语义。`std::move(token)` 后，原 `token` 的内部 `std::future` 处于无效状态，调用 `get()` 会抛出 `std::future_error`。

---

## 反模式 4：在 token 上重复 get()

### ❌ 错误做法

```cpp
auto token = pool.submit([]() -> int {
    return 42;
});

int r1 = token.get();  // ✅ 第一次调用
int r2 = token.get();  // ❌ 抛出 std::future_error
```

### ✅ 正确做法

```cpp
auto token = pool.submit([]() -> int {
    return 42;
});

int result = token.get();  // 只调用一次

// 如果需要多次读取，保存结果到变量
// int cached = result;  // 直接使用 cached
```

### 原因分析

`std::future::get()` 的语义是"获取并消耗结果"。第二次调用时结果已被消费，`future` 进入无效状态。这是 C++ 标准库的固有行为，`task_token` 未做额外封装。

---

## 反模式 5：shut_down 前不等待任务完成

### ❌ 错误做法

```cpp
auto& pool = get_pool();
pool.init(4);

pool.submit([]() {
    // 耗时操作
    std::this_thread::sleep_for(std::chrono::seconds(10));
    save_to_database(critical_data);
});

pool.shut_down();  // 任务可能还没完成就开始关闭
// shut_down 会等待，但关键数据可能丢失
```

### ✅ 正确做法

```cpp
auto& pool = get_pool();
pool.init(4);

auto token = pool.submit([]() {
    std::this_thread::sleep_for(std::chrono::seconds(10));
    save_to_database(critical_data);
});

token.wait();       // 确保任务完成
pool.shut_down();   // 再关闭
```

### 原因分析

虽然 `shut_down()` 内部会等待核心线程退出，但：
- 临时线程（`detach()` 模式）可能仍在执行
- 关闭流程中会清空任务队列，未执行的任务会被丢弃
- 对于关键任务，应主动等待完成后再关闭

---

## 反模式 6：并发访问非线程安全成员

### ❌ 错误做法

```cpp
auto& pool = get_pool();
pool.init(4);

// 在主线程检查状态
if (!pool.is_initialized()) {
    // ...
}

// 同时另一个线程调用 shut_down
std::thread shutdown_thread([&pool]() {
    pool.shut_down();
});

// is_initialized() 和 shut_down() 不是原子操作的组合
```

### ✅ 正确做法

```cpp
auto& pool = get_pool();
pool.init(4);

// 在明确的生命周期阶段使用
// 1. 初始化阶段（单线程）
pool.init(4);

// 2. 运行阶段（可多线程提交任务）
auto t1 = pool.submit([]() { /* ... */ });
auto t2 = pool.submit([]() { /* ... */ });

// 3. 关闭阶段（单线程）
t1.wait();
t2.wait();
pool.shut_down();
```

### 原因分析

`thread_pool` 的线程安全设计遵循以下原则：
- **任务队列操作**（push/pop）：通过 `mutex_` 保护
- **线程调度**（notify/wait）：通过 `cv_` 保护
- **状态标志**（stop_）：通过 `atomic<bool>` 保护
- **生命周期操作**（init/shut_down）：**不保证并发安全**，调用者需保证不并发调用

---

## 总结清单

| # | 反模式 | 风险等级 | 后果 |
|---|--------|:--------:|------|
| 1 | 未初始化即使用 | 🔴 高 | 任务丢失、永久阻塞 |
| 2 | 重复初始化 | 🔴 高 | 异常抛出、资源泄漏 |
| 3 | move 后使用原 token | 🟡 中 | 异常抛出 |
| 4 | 重复 get() | 🟡 中 | 异常抛出 |
| 5 | 不等待关键任务 | 🟡 中 | 数据丢失 |
| 6 | 并发生命周期操作 | 🔴 高 | 竞态条件、未定义行为 |

## 最佳实践速查

1. **始终先 `init()` 再 `submit()`**
2. **对关键任务 `token.wait()` 后再 `shut_down()`**
3. **`get()` 只调用一次，结果存入局部变量**
4. **`std::move(token)` 后使用新变量，不再使用原变量**
5. **`init()` / `shut_down()` 在单线程上下文中调用**
6. **异常处理：用 `try/catch` 包裹 `token.get()`**
