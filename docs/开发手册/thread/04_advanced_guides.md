# 04 — 高级指南

> 线程池模块的进阶用法、模块集成、性能调优与扩展方向

## 1. 与其他模块的集成

### 1.1 CV_frame 图像哈希并行计算

线程池在图像哈希模块中用于加速批量哈希计算和相似搜索：

```cpp
#include "thread/thread.hpp"
#include "CV_frame/image_hash/hash_algorithms.h"

using namespace thread;

void parallel_hash_compute(const std::vector<cv::Mat>& images,
                           std::vector<uint64_t>& results) {
    auto& pool = get_pool();
    pool.init(4, true, 8);

    results.resize(images.size());
    std::vector<task_token<void>> tokens;

    for (size_t i = 0; i < images.size(); ++i) {
        auto token = pool.submit([&images, &results, i]() {
            results[i] = hash::compute_phash(images[i]);
        });
        tokens.push_back(std::move(token));
    }

    // 等待所有任务完成
    for (auto& t : tokens) {
        t.wait();
    }

    pool.shut_down();
}
```

### 1.2 RHI 渲染后端异步资源加载

在 RHI 模块中，线程池可用于异步加载纹理和着色器：

```cpp
#include "thread/thread.hpp"

using namespace thread;

void async_load_textures(const std::vector<std::string>& paths) {
    auto& pool = get_pool();
    pool.init(2);

    for (const auto& path : paths) {
        pool.submit([path]() {
            // 在后台线程加载纹理数据
            auto data = load_texture_from_disk(path);
            // 上传到 GPU 需要在主线程执行（此处仅加载到 CPU 内存）
            cache_texture(path, std::move(data));
        });
    }

    pool.shut_down();
}
```

### 1.3 AI 客户端并发请求

在 AI client 模块中，线程池可用于并发发送多个 API 请求：

```cpp
#include "thread/thread.hpp"

using namespace thread;

void concurrent_requests(const std::vector<std::string>& prompts) {
    auto& pool = get_pool();
    pool.init(4);

    std::vector<task_token<std::string>> tokens;

    for (const auto& prompt : prompts) {
        auto token = pool.submit([prompt]() -> std::string {
            // 发送 HTTP 请求并返回响应
            return send_api_request(prompt);
        });
        tokens.push_back(std::move(token));
    }

    // 收集所有结果
    for (auto& t : tokens) {
        std::string response = t.get();
        process_response(response);
    }

    pool.shut_down();
}
```

## 2. 任务组合模式

### 2.1 串行流水线（手动链式）

由于当前线程池不支持原生链式任务，可通过手动组合实现：

```cpp
auto& pool = get_pool();
pool.init(4);

// 阶段 1：数据加载
auto load_token = pool.submit([]() -> Data {
    return load_data();
});

// 阶段 2：手动在结果上启动下一阶段
// （在另一个线程中等待并启动）
pool.submit([&pool, &load_token]() {
    Data data = load_token.get();  // 等待阶段 1

    auto process_token = pool.submit([data = std::move(data)]() -> Result {
        return process(data);
    });

    Result result = process_token.get();  // 等待阶段 2
    save(result);
});
```

> ⚠️ 这是临时方案。未来版本将原生支持 `then()` 链式调用。

### 2.2 并行 Fork-Join

将一个大任务拆分为多个子任务并行执行，最后合并结果：

```cpp
auto& pool = get_pool();
pool.init(8, true, 16);

// Fork：提交 N 个子任务
std::vector<task_token<int>> partial_results;
for (int i = 0; i < N; ++i) {
    auto token = pool.submit([i]() -> int {
        return compute_partial(i);
    });
    partial_results.push_back(std::move(token));
}

// Join：等待所有子任务并合并
int total = 0;
for (auto& t : partial_results) {
    total += t.get();
}
```

### 2.3 生产者-消费者模式

利用线程池实现生产者-消费者：

```cpp
#include <queue>
#include <mutex>
#include <condition_variable>

std::queue<int> buffer;
std::mutex buffer_mutex;
std::condition_variable buffer_cv;
bool done = false;

auto& pool = get_pool();
pool.init(4);

// 生产者
pool.submit([&]() {
    for (int i = 0; i < 100; ++i) {
        {
            std::lock_guard<std::mutex> lock(buffer_mutex);
            buffer.push(i);
        }
        buffer_cv.notify_one();
    }
    {
        std::lock_guard<std::mutex> lock(buffer_mutex);
        done = true;
    }
    buffer_cv.notify_all();
});

// 消费者（多个）
for (int c = 0; c < 3; ++c) {
    pool.submit([&]() {
        while (true) {
            int item;
            {
                std::unique_lock<std::mutex> lock(buffer_mutex);
                buffer_cv.wait(lock, [&] {
                    return !buffer.empty() || done;
                });
                if (buffer.empty() && done) break;
                item = buffer.front();
                buffer.pop();
            }
            process(item);
        }
    });
}

pool.shut_down();
```

## 3. 性能调优

### 3.1 核心线程数选择指南

| 场景 | 推荐 core_threads | 说明 |
|------|-------------------|------|
| CPU 密集计算 | `std::thread::hardware_concurrency()` | 等于物理核心数，避免过度上下文切换 |
| I/O 密集操作 | `硬件核心数 * 2 ~ * 4` | I/O 等待时可让出 CPU 给其他线程 |
| 混合负载 | `硬件核心数` | 让操作系统调度器处理 I/O 切换 |
| 轻量后台任务 | `2 ~ 4` | 足够处理日常异步任务 |

### 3.2 临时线程扩展策略

```
请求到达
    │
    ├── 所有核心线程忙碌？
    │       │
    │       ├── 是 → temp_thread_count_ < max_threads_？
    │       │         │
    │       │         ├── 是 → 创建临时线程
    │       │         │
    │       │         └── 否 → 等待核心线程释放
    │       │
    │       └── 否 → 唤醒一个核心线程
    │
    └── 临时线程空闲时自动退出
```

**调优建议**：
- 如果任务执行时间差异大，适当增大 `max_threads` 允许更多临时线程
- 如果内存受限，限制 `max_threads` 避免线程过多（每个线程约 1MB 栈空间）
- 临时线程退出较快（检测到队列空即退出），无需过于保守

### 3.3 任务粒度控制

| 粒度 | 说明 | 建议 |
|------|------|------|
| 过细 | 每个任务 < 1μs | ❌ 线程切换开销 > 任务本身 |
| 适中 | 每个任务 1μs ~ 100ms | ✅ 最佳区间 |
| 过粗 | 每个任务 > 1s | ⚠️ 并行度不足，负载不均 |

**建议**：单个任务执行时间应 > 10μs（线程唤醒 + 调度延迟），且 < 任务总数 / 核心数 × 10ms（确保负载均衡）。

## 4. 错误处理与恢复

### 4.1 异常传播机制

任务中的异常通过 `promise.set_exception()` 传播到 `task_token::get()`：

```cpp
auto token = pool.submit([]() -> int {
    throw std::runtime_error("计算失败");
    return 0;
});

try {
    int result = token.get();  // 重新抛出异常
} catch (const std::exception& e) {
    print(MES::ERROR, "任务异常: {}", e.what());
}
```

### 4.2 任务重试模式

```cpp
template <typename Func, typename... Args>
auto submit_with_retry(thread_pool& pool, int max_retries, Func&& func, Args&&... args)
    -> task_token<decltype(func(args...))>
{
    using ReturnType = decltype(func(args...));

    // 包装重试逻辑
    auto retry_func = [max_retries, f = std::forward<Func>(func),
                       a = std::make_tuple(std::forward<Args>(args)...)]() mutable -> ReturnType {
        for (int attempt = 0; attempt <= max_retries; ++attempt) {
            try {
                if constexpr (std::is_void_v<ReturnType>) {
                    std::apply(f, a);
                    return;
                } else {
                    return std::apply(f, a);
                }
            } catch (...) {
                if (attempt == max_retries) throw;
                std::this_thread::sleep_for(std::chrono::milliseconds(100 * (attempt + 1)));
            }
        }
    };

    return pool.submit(std::move(retry_func));
}
```

## 5. 扩展方向

### 5.1 计划中的功能

| 功能 | 优先级 | 说明 |
|------|:------:|------|
| 任务优先级队列 | P1 | 支持高/中/低优先级调度 |
| 链式任务 (`then()`) | P1 | `pool.submit([](){...}).then([](int r){...})` |
| 任务取消 | P2 | `token.cancel()` + 取消令牌 |
| 任务超时 | P2 | `token.get_for(chrono::seconds(5))` |
| 动态线程数调整 | P3 | `pool.resize(new_core_count)` |
| 定时任务 | P3 | `pool.schedulesteady(duration, func)` |
| 并行算法 | P3 | `pool.parallel_for(begin, end, func)` |

### 5.2 架构演进路径

```
当前: 单例 + FIFO + 核心/临时双模
  │
  ├── v1.1: 优先级队列 + 链式任务
  │
  ├── v1.2: 任务取消 + 超时 + 动态调参
  │
  └── v2.0: 多池管理 + 工作窃取 + 负载均衡
```

### 5.3 与 C++20 Coroutines 的集成

未来可考虑与 C++20 协程集成，实现更优雅的异步编程模型：

```cpp
// 概念性代码（未实现）
task<int> async_compute(thread_pool& pool) {
    co_await pool.schedule();
    int a = co_await pool.submit([](){ return heavy_computation(); });
    int b = co_await pool.submit([a](){ return another_computation(a); });
    co_return a + b;
}
```
