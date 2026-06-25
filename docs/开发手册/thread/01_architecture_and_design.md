# 01 — 架构与设计哲学

> 源文件：`pool.hpp` / `pool.cpp` / `task_token.hpp` — 单例线程池，核心线程常驻 + 临时线程弹性扩展

## 整体架构

线程池模块采用 **三层架构** 设计，从上到下依次为：

```
┌─────────────────────────────────────────────────────────┐
│                    接口层 (Interface)                      │
│  thread_pool::submit()     任务提交（模板化，类型擦除）      │
│  get_pool()                全局入口（获取单例）              │
├─────────────────────────────────────────────────────────┤
│                    调度层 (Scheduler)                      │
│  thread_pool               单例调度器                      │
│  ├─ 核心线程 (N个)          条件变量阻塞，零 CPU 空转        │
│  ├─ 临时线程 (0~M个)        负载高峰扩展，空闲自动回收       │
│  └─ 任务队列 (FIFO)        std::queue<void()> 类型擦除    │
├─────────────────────────────────────────────────────────┤
│                    结果层 (Result)                         │
│  task_token<T>             异步结果句柄                     │
│  ├─ get() / wait()         阻塞获取 / 等待完成              │
│  └─ id()                   任务唯一标识                     │
└─────────────────────────────────────────────────────────┘
```

## 核心设计模式

### 1. 单例模式 (Singleton)

线程池采用 Meyer's Singleton（函数内 `static` 局部变量），保证：

- 线程安全的延迟初始化（C++11 保证）
- 全局唯一实例，避免多线程池竞争资源
- 程序退出时自动析构

```cpp
// pool.cpp
thread_pool& thread_pool::get_instance() {
    static thread_pool instance;  // C++11 保证线程安全
    return instance;
}

// pool.hpp — 全局入口
thread_pool& get_pool() {
    return thread_pool::get_instance();
}
```

使用方式：

```cpp
auto& pool = thread::get_pool();
pool.init(4, true, 8);  // 一次初始化，全局复用
```

### 2. 类型擦除 (Type Erasure)

任务队列统一存储 `std::function<void()>`，将任意签名的可调用对象擦除为无参无返回值的统一类型：

```
  submit([](int a, int b) { return a + b; }, 10, 20)
       │
       ▼  Lambda 捕获 + std::bind
  std::function<void()>
       │
       ▼  推入队列
  tasks_.push(std::move(wrapped_task))
       │
       ▼  工作线程取出执行
  wrapped_task()  →  调用原始 Lambda
```

实现核心：

```cpp
// pool.hpp — submit 模板方法
template <typename Func, typename... Args>
auto submit(Func&& func, Args&&... args) -> task_token<decltype(func(args...))> {
    using ReturnType = decltype(func(args...));

    // 1. 创建 promise（用于传递返回值）
    auto promise_ptr = std::make_shared<std::promise<ReturnType>>();

    // 2. 创建 future（从 promise 获取）
    std::future<ReturnType> future = promise_ptr->get_future();

    // 3. 生成任务 ID
    uint64_t task_id = next_task_id_.fetch_add(1);

    // 4. 类型擦除：将任意签名的函数 + 参数包装为 void()
    auto task = [promise_ptr, func = std::forward<Func>(func),
                 args_tuple = std::make_tuple(std::forward<Args>(args)...)]() mutable {
        try {
            // 编译期分派：void 返回值 vs 非 void 返回值
            if constexpr (std::is_void_v<ReturnType>) {
                std::apply(func, args_tuple);
                promise_ptr->set_value();
            } else {
                promise_ptr->set_value(std::apply(func, args_tuple));
            }
        } catch (...) {
            promise_ptr->set_exception(std::current_exception());
        }
    };

    // 5. 推入队列 + 通知工作线程
    {
        std::lock_guard<std::mutex> lock(mutex_);
        tasks_.push(std::move(task));
    }
    cv_.notify_one();

    // 6. 返回任务令牌
    return task_token<ReturnType>(task_id, std::move(future));
}
```

### 3. 双模线程模型 (Dual-Mode Threading)

线程池维护两种线程，各自有明确的生命周期和职责：

```
                    线程池
                    ┌─────────────────────┐
                    │                     │
         ┌──────────┼──────────┐          │
         │  核心线程 (Core)     │          │
         │  ┌──────┐┌──────┐  │          │
         │  │Worker││Worker│  │  ...N个   │  常驻，条件变量阻塞
         │  └──────┘└──────┘  │          │
         │                     │          │
         │  临时线程 (Temp)     │          │
         │  ┌──────┐┌──────┐  │          │
         │  │Worker││Worker│  │  0~M个   │  按需创建，空闲即退
         │  └──────┘└──────┘  │          │
         │                     │          │
         │  任务队列            │          │
         │  [T1][T2][T3]...   │          │  FIFO 顺序
         └─────────────────────┘          │
```

**核心线程**：
- 初始化时创建，数量固定（`core_threads_`）
- 通过 `condition_variable` 阻塞等待任务
- `stop_` 为 `true` **且** 队列为空时才退出
- 零 CPU 空转

**临时线程**：
- 任务队列非空 **且** 所有核心线程都在忙时创建
- 检测到队列为空立即退出
- 数量上限：`max_threads_`（默认 `core_threads_ * 2`）
- 使用 `detach()` 分离，析构时通过 `yield()` 自旋等待

### 4. 异步结果句柄 (task_token)

`task_token<T>` 是对 `std::future<T>` 的轻量封装，提供语义更清晰的 API：

```cpp
template <typename T>
class task_token {
public:
    task_token(uint64_t id, std::future<T>&& future)
        : id_(id), future_(std::move(future)) {}

    // 阻塞获取结果（只能调用一次）
    T get() { return future_.get(); }

    // 等待任务完成
    void wait() { future_.wait(); }

    // 获取任务 ID
    uint64_t id() const { return id_; }

    // 禁止拷贝，允许移动
    task_token(const task_token&) = delete;
    task_token& operator=(const task_token&) = delete;
    task_token(task_token&&) = default;
    task_token& operator=(task_token&&) = default;

private:
    uint64_t id_;
    std::future<T> future_;
};
```

设计约束：
- **仅移动语义**：防止 `future` 被多次 `get()` 导致异常
- **编译期类型安全**：`submit()` 返回 `task_token<ReturnType>`，`void` 返回值自动分派
- **零开销抽象**：不引入额外线程或调度开销

## 数据流向

### 任务提交与执行

```
调用方                     线程池                      工作线程
  │                         │                           │
  │  submit(func, args...)  │                           │
  ├────────────────────────►│                           │
  │                         │  创建 promise/future      │
  │                         │  类型擦除为 void()         │
  │                         │  lock + push + notify     │
  │                         ├──────────────────────────►│
  │  return task_token      │                           │
  │◄────────────────────────│                           │
  │                         │                    取出任务
  │                         │                    执行 func(args...)
  │                         │                    set_value/set_exception
  │  token.get()            │                           │
  ├────────────────────────►│                           │
  │  阻塞等待...             │                           │
  │  返回结果/异常           │                           │
  │◄────────────────────────│                           │
```

### 优雅关闭

```
调用方              线程池                   核心线程           临时线程
  │                  │                       │                  │
  │  shut_down()     │                       │                  │
  ├─────────────────►│  stop_ = true         │                  │
  │                  │  notify_all()         │                  │
  │                  ├──────────────────────►│  唤醒             │
  │                  │                       │  检查 stop_ && 队列空
  │                  │                       │  退出循环         │
  │                  │                       │  join()          │
  │                  │                       ├─────────────────►│
  │                  │                       │                  │  检查队列空
  │                  │  while(temp > 0)      │                  │  退出线程
  │                  │    yield()            │                  │
  │                  │◄─────────────────────────────────────────│
  │                  │  clear tasks queue    │                  │
  │  返回            │                       │                  │
  │◄─────────────────│                       │                  │
```

## 线程安全分析

| 共享资源 | 保护机制 | 说明 |
|----------|----------|------|
| `tasks_`（任务队列） | `std::mutex mutex_` | push/pop 均在锁保护下 |
| `cv_`（条件变量） | `std::condition_variable` | 核心线程阻塞/唤醒 |
| `temp_thread_count_` | `std::atomic<int>` | 临时线程计数，fetch_add/fetch_sub 无锁 |
| `busy_threads_` | `std::atomic<int>` | 忙碌线程计数，仅用于未来扩展 |
| `next_task_id_` | `std::atomic<uint64_t>` | 任务 ID 生成器，fetch_add 原子递增 |
| `stop_` | `std::atomic<bool>` | 关闭标志，所有线程可见 |
| `initialized_` | 普通 `bool` | 仅在 `init()` 和 `shut_down()` 中修改，调用者需保证不并发调用 |

## 构建系统

```cmake
# src/thread/CMakeLists.txt
mylib_add_library(
    NAME thread
    SOURCES pool.cpp
    DEPENDS message
)
```

### 编译产物

| 目标 | 类型 | 产物 |
|------|------|------|
| `mylib_thread` | STATIC | `mylib_thread.lib` / `mylib_thread.a` |

### 依赖项

| 依赖 | 类型 | 用途 |
|------|------|------|
| `mylib_message` | 项目内 | 日志输出 `print(MES::...)` |
| C++17 标准库 | 标准 | `thread`, `mutex`, `condition_variable`, `future`, `atomic`, `queue`, `tuple` |

> **零外部依赖**：线程池模块不依赖任何第三方库。

## 命名空间

```
thread                          — 顶层命名空间
├── thread_pool                 — 线程池类（单例）
├── task_token<T>               — 任务令牌模板
├── get_pool()                  — 全局入口函数
└── type aliases                — 类型别名（thread.hpp）
```

## 设计决策与权衡

### 1. 为什么选择单例而非多实例？

| 维度 | 单例（当前） | 多实例 |
|------|:-----------:|:------:|
| 全局访问 | ✅ `get_pool()` 一步到位 | ❌ 需传递引用/指针 |
| 资源管理 | ✅ 自动析构 | ❌ 需手动生命周期管理 |
| 多池隔离 | ❌ 全局唯一 | ✅ 可创建专用池 |
| 测试友好 | ⚠️ 需重置状态 | ✅ 每次测试新实例 |

**决策理由**：项目中线程池作为全局基础设施使用，单一入口点简化调用方代码。若未来需要多池隔离（如 I/O 池 + 计算池），可考虑引入 `pool_manager`。

### 2. 为什么临时线程使用 detach()？

临时线程使用 `detach()` 而非 `join()` 的原因：

- `shut_down()` 时需要等待所有线程退出，但临时线程数量不确定
- 通过 `temp_thread_count_` 原子计数器 + `yield()` 自旋等待，避免维护线程句柄的复杂性
- 临时线程退出条件明确（队列为空），不会有悬垂风险

**潜在风险**：如果程序在 `shut_down()` 之前异常退出，临时线程可能仍在运行。但由于 `detach()` 线程在进程退出时会被终止，实际影响有限。

### 3. 为什么不用优先级队列？

当前使用 `std::queue`（FIFO）而非 `std::priority_queue`：

- 简单可靠，满足大多数场景
- 避免优先级反转和饥饿问题
- 优先级调度可作为未来扩展（预留接口）

### 4. 为什么任务 ID 用 uint64_t？

- `uint64_t` 在 1GHz 递增频率下可用 ~584 年
- 原子递增无锁，性能接近裸指针操作
- 唯一性保证：同一进程内不会重复
