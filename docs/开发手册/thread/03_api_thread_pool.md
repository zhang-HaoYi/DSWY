> **已迁移至 [`runtime/03_api_thread_pool.md`](../runtime/03_api_thread_pool.md)，本页为历史版本。**
>
> 线程池已迁到 `runtime` 模块，本页描述的是迁移前（`thread/pool.hpp` + `pool.cpp`）的旧接口，
> 与现行实现不一致（无 `submit_lightweight`、`init` 参数/默认值不同、无计算位图与亲和性）。
> 新代码请以 `runtime/03_api_thread_pool.md` 与 `include/runtime/thread_pool.hpp` 为准；本页仅存档供追溯。

# 03 — API 核心字典：线程池

> `pool.hpp` / `pool.cpp` — 单例线程池完整接口

## 命名空间

```
thread  — 线程池模块顶层命名空间
├── thread_pool   — 线程池类（单例）
└── get_pool()    — 全局入口函数
```

---

## 自由函数

### `get_pool()` — 获取线程池实例

```cpp
thread_pool& get_pool();
```

返回全局单例线程池的引用。等价于 `thread_pool::get_instance()`。

| 返回值 | 说明 |
|--------|------|
| `thread_pool&` | 全局线程池实例引用 |

```cpp
using namespace thread;
auto& pool = get_pool();  // 获取全局线程池
```

---

## `thread_pool` — 线程池

> 单例模式线程池，提供核心线程常驻 + 临时线程弹性扩展的异步任务调度能力。

```cpp
class thread_pool {
public:
    // ── 生命周期 ──
    static thread_pool& get_instance();         // 获取单例实例
    void init(int core_threads = ...,
              bool allow_expand = true,
              int max_threads = 0);             // 初始化线程池
    bool is_initialized();                      // 查询初始化状态
    void shut_down();                           // 优雅关闭
    ~thread_pool();                             // 析构（调用 shut_down）

    // ── 任务提交 ──
    template <typename Func, typename... Args>
    auto submit(Func&& func, Args&&... args)
        -> task_token<decltype(func(args...))>; // 提交任务

private:
    thread_pool();                              // 私有构造（单例）
    void worker_loop(bool is_core);             // 工作线程主循环

    // ── 成员变量 ──
    bool initialized_;                          // 初始化标志
    bool allow_expand_;                         // 是否允许临时线程扩展
    int core_threads_;                          // 核心线程数
    int max_threads_;                           // 最大线程数（核心+临时）
    std::atomic<int> temp_thread_count_;        // 当前临时线程数
    std::atomic<int> busy_threads_;             // 当前忙碌线程数
    std::queue<std::function<void()>> tasks_;   // 任务队列（类型擦除）
    std::mutex mutex_;                          // 任务队列互斥锁
    std::condition_variable cv_;                // 核心线程条件变量
    std::atomic<bool> stop_;                    // 关闭标志
    std::vector<std::thread> core_workers_;     // 核心工作线程句柄
    std::atomic<uint64_t> next_task_id_;        // 任务 ID 生成器
};
```

---

### 方法说明

| 方法 | 签名 | 说明 |
|------|------|------|
| `get_instance()` | `static thread_pool& get_instance()` | 获取全局单例实例（Meyer's Singleton）。 |
| `init()` | `void init(int core_threads, bool allow_expand, int max_threads)` | 初始化线程池，创建核心工作线程。重复调用会抛出异常。 |
| `is_initialized()` | `bool is_initialized()` | 返回线程池是否已初始化。 |
| `shut_down()` | `void shut_down()` | 优雅关闭：设置停止标志 → 唤醒所有线程 → 等待核心线程退出 → 等待临时线程退出 → 清空任务队列。 |
| `submit()` | `template<...> auto submit(Func&&, Args&&...)` | 提交任务到队列，返回 `task_token<ReturnType>`。自动类型擦除 + 异步结果封装。 |

### `init()` 参数详解

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `core_threads` | `int` | `std::thread::hardware_concurrency()` | 核心工作线程数。常驻线程，通过条件变量阻塞等待。 |
| `allow_expand` | `bool` | `true` | 是否允许临时线程扩展。为 `false` 时线程数固定为 `core_threads`。 |
| `max_threads` | `int` | `0` | 最大线程数上限。`0` 表示自动计算（`core_threads * 2`）。仅在 `allow_expand = true` 时生效。 |

> ⚠️ **注意**：`core_threads` 为 0 时自动取 `std::thread::hardware_concurrency()` 的返回值。如果硬件并发数也为 0（无法检测），则默认为 1。

### `submit()` 返回值推导

| 场景 | 返回类型 |
|------|----------|
| `pool.submit([]() { return 42; })` | `task_token<int>` |
| `pool.submit([](int a, int b) { return a + b; }, 1, 2)` | `task_token<int>` |
| `pool.submit([]() {})` | `task_token<void>` |
| `pool.submit([]() { return 3.14; })` | `task_token<double>` |

---

### 使用示例

#### 1. 基本初始化与关闭

```cpp
#include "thread/thread.hpp"

using namespace thread;

int main() {
    auto& pool = get_pool();

    // 初始化：4 核心线程，允许扩展，最多 8 线程
    pool.init(4, true, 8);

    // ... 提交任务 ...

    // 优雅关闭
    pool.shut_down();
    return 0;
}
```

#### 2. 提交有返回值的任务

```cpp
auto& pool = get_pool();
pool.init(2);

// 提交 Lambda 任务
auto token = pool.submit([](int a, int b) -> int {
    return a * b;
}, 6, 7);

int result = token.get();  // result == 42
```

#### 3. 提交 void 任务

```cpp
auto token = pool.submit([]() {
    // 执行后台 I/O 操作
    std::ofstream ofs("log.txt");
    ofs << "Hello from thread pool";
});

token.wait();  // 等待完成
```

#### 4. 提交成员函数

```cpp
struct Calculator {
    int multiply(int a, int b) { return a * b; }
};

Calculator calc;
auto token = pool.submit(&Calculator::multiply, &calc, 3, 4);
int result = token.get();  // result == 12
```

#### 5. 批量提交

```cpp
auto& pool = get_pool();
pool.init(4, true, 8);

std::vector<std::future<int>> futures;

for (int i = 0; i < 100; ++i) {
    auto token = pool.submit([i]() -> int {
        return i * i;
    });
    // 注意：token 是仅移动的，需要就地使用或存入容器
    futures.push_back(std::move(
        std::async(std::launch::deferred, [t = std::move(token)]() mutable {
            return t.get();
        })
    ));
}
```

#### 6. 固定线程数（禁止扩展）

```cpp
// 严格的 2 线程池，不会创建临时线程
pool.init(2, false);
```

#### 7. 析构自动关闭

```cpp
{
    thread_pool pool;
    pool.init(4);

    auto token = pool.submit([]() {
        print(MES::INFO, "任务执行中");
    });

    token.wait();
}  // 析构时自动调用 shut_down()
```

---

## 构造与析构行为

### 构造函数

```cpp
thread_pool() {
    initialized_ = false;
    allow_expand_ = false;
    core_threads_ = 0;
    max_threads_ = 0;
    temp_thread_count_ = 0;
    busy_threads_ = 0;
    stop_ = false;
    next_task_id_ = 0;
}
```

仅初始化成员变量，不创建线程。必须调用 `init()` 后才能使用。

### 析构函数

```cpp
~thread_pool() {
    if (initialized_) {
        shut_down();
    }
}
```

如果已初始化但未手动关闭，析构函数会自动调用 `shut_down()`。

---

## 线程调度模型详解

### 核心线程工作循环

```
核心线程启动
    │
    ▼
┌─► 等待条件变量 (cv_.wait)
│   │
│   ├── stop_ == true 且 tasks_ 为空 → 退出循环
│   │
│   ├── 被唤醒 → 尝试获取任务
│   │       │
│   │       ├── tasks_ 为空 → 继续等待
│   │       │
│   │       └── 有任务 → 取出并执行
│   │               │
│   │               ├── 异常捕获 → promise.set_exception
│   │               │
│   │               └── 正常完成 → promise.set_value
│   │
│   └── 继续循环 ──────────────────────────────┘
```

### 临时线程创建与退出

```
submit() 被调用
    │
    ├── 所有核心线程都在忙 且 temp_thread_count_ < max
    │       │
    │       ├── 创建新线程 (temp_thread_count_++)
    │       ├── 分离线程 (detach)
    │       └── 线程执行 worker_loop(false)
    │               │
    │               └── 循环中检测队列为空 → 退出线程 (temp_thread_count_--)
    │
    └── 否则 → 通知核心线程 (cv_.notify_one())
```

### 关闭流程

```
shut_down()
    │
    ├── stop_ = true
    │
    ├── notify_all()  // 唤醒所有阻塞的核心线程
    │
    ├── join 核心线程  // 等待它们完成当前任务并退出
    │
    ├── while (temp_thread_count_ > 0) yield()
    │   // 等待临时线程自行退出
    │
    └── 清空 tasks_ 队列
```
