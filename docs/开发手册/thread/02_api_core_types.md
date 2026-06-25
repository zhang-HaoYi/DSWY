# 02 — API 核心字典：结果类型与工具

> `task_token.hpp` / `thread.hpp` — 任务令牌模板与模块类型别名

## 命名空间

```
thread  — 线程池模块顶层命名空间
```

---

## `task_token<T>` — 异步结果句柄

> 封装 `std::future<T>`，提供语义更清晰的异步结果获取接口。仅支持移动语义。

```cpp
template <typename T>
class task_token {
public:
    task_token(uint64_t id, std::future<T>&& future);
    ~task_token() = default;

    // ── 结果获取 ──
    T get();                    // 阻塞获取结果（只能调用一次）
    void wait();                // 等待任务完成（不获取结果）

    // ── 元信息 ──
    uint64_t id() const;        // 获取任务唯一 ID

    // ── 移动语义 ──
    task_token(task_token&&) = default;
    task_token& operator=(task_token&&) = default;

    // ── 禁止拷贝 ──
    task_token(const task_token&) = delete;
    task_token& operator=(const task_token&) = delete;
};
```

### 方法说明

| 方法 | 签名 | 说明 |
|------|------|------|
| `get()` | `T get()` | 阻塞等待任务完成并返回结果。仅可调用一次（与 `std::future` 语义一致）。对于 `T = void` 的特化，仅阻塞等待不返回值。 |
| `wait()` | `void wait()` | 阻塞等待任务完成，不获取结果。适用于只关心完成时机、不关心返回值的场景。 |
| `id()` | `uint64_t id() const` | 返回任务的唯一标识符（由线程池分配的递增 ID）。可用于日志追踪和调试。 |

### 使用示例

#### 1. 获取计算结果

```cpp
#include "thread/thread.hpp"

using namespace thread;

auto& pool = get_pool();
pool.init(2);

// 提交有返回值的任务
auto token = pool.submit([](int n) -> int {
    int sum = 0;
    for (int i = 1; i <= n; ++i) sum += i;
    return sum;
}, 100);

// 阻塞获取结果
int result = token.get();  // result == 5050
```

#### 2. 仅等待完成

```cpp
// 提交 void 任务
auto token = pool.submit([]() {
    std::this_thread::sleep_for(std::chrono::seconds(2));
    print(MES::INFO, "任务完成");
});

// 等待完成（不关心返回值）
token.wait();
print(MES::INFO, "可以继续执行后续逻辑");
```

#### 3. 利用任务 ID 追踪

```cpp
auto token = pool.submit([]() { return 42; });
uint64_t id = token.id();
print(MES::INFO, "任务 {} 已提交", id);

int result = token.get();
print(MES::INFO, "任务 {} 完成，结果: {}", id, result);
```

#### 4. 移动传递 token

```cpp
auto token = pool.submit([]() { return 3.14; };

// 移动到另一个作用域
auto promise_task = std::move(token);

// 在需要的地方获取结果
double pi = promise_task.get();
```

---

## 类型别名

> 定义于 `thread.hpp`，为模块内部统一类型风格。

```cpp
namespace thread {
    using task_id_t = uint64_t;   // 任务 ID 类型
}
```

---

## 模板特化说明

### `task_token<void>` 特化

当 `submit()` 的返回类型为 `void` 时，`task_token<void>` 的 `get()` 方法不返回值：

```cpp
// 提交 void 任务
auto token = pool.submit([]() {
    print(MES::INFO, "执行后台操作");
});

token.get();  // 仅等待完成，不返回值
```

内部实现通过 `if constexpr (std::is_void_v<ReturnType>)` 在编译期分派：

```cpp
if constexpr (std::is_void_v<ReturnType>) {
    std::apply(func, args_tuple);
    promise_ptr->set_value();
} else {
    promise_ptr->set_value(std::apply(func, args_tuple));
}
```

### `task_token` 的 `get()` 调用约束

| 约束 | 说明 |
|------|------|
| 只能调用一次 | 与 `std::future` 语义一致，第二次调用会抛出 `std::future_error` |
| 只能在移动后的 token 上调用 | 原 token 移动后状态未定义 |
| 异常传播 | 如果任务抛出异常，`get()` 会重新抛出该异常 |

---

## 编译依赖

| 头文件 | 依赖 | 说明 |
|--------|------|------|
| `task_token.hpp` | `<future>`, `<cstdint>`, `<utility>` | C++17 标准库 |
| `thread.hpp` | `pool.hpp`, `task_token.hpp` | 聚合入口 |
