# Inter-op / Intra-op 分离调度器设计

> 版本: 1.0
> 日期: 2026-07-22
> 状态: 设计完成

## [S1] 问题

当前AI网络模块直接使用物理线程池(`thread::thread_pool`)进行算子内(Intra-op)并行。所有线程平等竞争任务，无法区分层间调度(Inter-op)和算子内并行(Intra-op)。

随着网络深度增加（YOLOv8 23层），层间依赖关系使得Inter-op并行成为瓶颈。需要在不新建物理线程的前提下，通过软件层分离Inter-op和Intra-op，提升训练和推理吞吐。

**核心约束**：
- 仅限一个物理线程池
- 核心线程由物理线程池动态获取（临时线程不适用）
- 主体静态划分：绝大部分线程归属Intra-op，少量归属Inter-op
- Work-Stealing动态窃取
- Inter-op线程绝对不能阻塞等待Intra-op子任务

## [S2] 架构概览

```
┌──────────────────────────────────────────────────┐
│              AI Network Scheduler                 │
│         (软件线程池 - 包装物理线程池)              │
│                                                    │
│  ┌─────────────┐    ┌──────────────────────────┐  │
│  │  位图管理器  │    │    任务标签系统 (uid)      │  │
│  │ (Bitmap Mgr)│    │                          │  │
│  └──────┬──────┘    └──────────────────────────┘  │
│         │                                          │
│  ┌──────┴──────────────────────────────────────┐  │
│  │           Work-Stealing Deque 层级          │  │
│  │                                              │  │
│  │  ┌─────────────────────────────────────┐    │  │
│  │  │ Inter-op Queue (少量线程)            │    │  │
│  │  │ ← 层级调度节点（网络层拓扑排序）      │    │  │
│  │  └──────────────┬──────────────────────┘    │  │
│  │                 │ 降级窃取                    │  │
│  │  ┌──────────────┴──────────────────────┐    │  │
│  │  │ Intra-op Queues (绝大部分线程)       │    │  │
│  │  │ ← 算子内并行任务（GEMM切片等）       │    │  │
│  │  └─────────────────────────────────────┘    │  │
│  └──────────────────────────────────────────────┘  │
│                                                    │
│  ┌──────────────────────────────────────────────┐  │
│  │         物理线程池 (thread::thread_pool)      │  │
│  │    核心线程: N个 (动态获取)                    │  │
│  │    临时线程: 不适用                           │  │
│  └──────────────────────────────────────────────┘  │
└──────────────────────────────────────────────────┘
```

## [S3] 核心组件

### 3.1 任务结构体 (ai_task)

```cpp
// include/AI/network/core/task.h

#pragma once

#include <cstdint>
#include <functional>
#include <atomic>

namespace AI {
namespace network {
namespace core {

// 全局唯一ID生成器
class uid_generator {
public:
    static uint64_t next() {
        static std::atomic<uint64_t> counter_{0};
        return counter_.fetch_add(1, std::memory_order_relaxed);
    }
};

// 任务标签枚举
enum class task_tag : uint8_t {
    INTER_OP = 0,   // 算子间调度任务
    INTRA_OP = 1,   // 算子内并行任务
};

// AI任务结构体
// 底层线程池不知道Inter/Intra，它只看到std::function<void()>
// uid和tag仅由调度器层使用
struct ai_task {
    uint64_t uid;                    // 全局唯一ID
    task_tag tag;                    // 任务标签
    std::function<void()> func;      // 实际执行函数
    ai_task* parent = nullptr;       // 父任务（用于依赖追踪）

    ai_task(task_tag t, std::function<void()> f)
        : uid(uid_generator::next()), tag(t), func(std::move(f)) {}
};

} // namespace core
} // namespace network
} // namespace AI
```

**设计要点**：
- 底层线程池不需要知道Inter/Intra，任务结构体有极小的`tag`字段
- `uid`由原子计数器生成，全局唯一
- `parent`指针用于追踪任务依赖关系

### 3.2 Work-Stealing Deque

```cpp
// include/AI/network/core/stealing_deque.h

#pragma once

#include <vector>
#include <optional>
#include <atomic>
#include <cstddef>

namespace AI {
namespace network {
namespace core {

// Work-Stealing双端队列
// 所有者线程：从头部推入/弹出（LIFO，缓存友好）
// 窃取者线程：从尾部弹出（FIFO，减少竞争）
template<typename T>
class stealing_deque {
public:
    explicit stealing_deque(size_t capacity = 1024)
        : buffer_(capacity), top_(0), bottom_(0) {}

    // 所有者线程：从头部推入
    void push_top(T item) {
        size_t t = top_.load(std::memory_order_relaxed);
        size_t b = bottom_.load(std::memory_order_acquire);

        if (t >= b + buffer_.size()) {
            // 队列满，扩展缓冲区
            grow();
            t = top_.load(std::memory_order_relaxed);
            b = bottom_.load(std::memory_order_acquire);
        }

        buffer_[t % buffer_.size()] = std::move(item);
        top_.store(t + 1, std::memory_order_release);
    }

    // 所有者线程：从头部弹出（LIFO）
    std::optional<T> pop_top() {
        size_t t = top_.load(std::memory_order_relaxed);
        if (t == 0) return std::nullopt;

        t--;
        top_.store(t, std::memory_order_relaxed);

        // 内存屏障确保bottom读取正确
        std::atomic_thread_fence(std::memory_order_seq_cst);

        size_t b = bottom_.load(std::memory_order_acquire);
        if (t >= b) {
            return std::move(buffer_[t % buffer_.size()]);
        }

        // 可能被窃取者抢走，回退
        top_.store(t + 1, std::memory_order_relaxed);
        return std::nullopt;
    }

    // 窃取者线程：从尾部弹出（FIFO）
    std::optional<T> steal_from_bottom() {
        size_t b = bottom_.load(std::memory_order_acquire);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        size_t t = top_.load(std::memory_order_acquire);

        if (b >= t) return std::nullopt;

        T item = std::move(buffer_[b % buffer_.size()]);

        if (bottom_.compare_exchange_strong(b, b + 1,
                std::memory_order_release, std::memory_order_relaxed)) {
            return item;
        }

        return std::nullopt;
    }

    bool empty() const {
        size_t t = top_.load(std::memory_order_acquire);
        size_t b = bottom_.load(std::memory_order_acquire);
        return b >= t;
    }

    size_t size() const {
        size_t t = top_.load(std::memory_order_acquire);
        size_t b = bottom_.load(std::memory_order_acquire);
        return (t > b) ? (t - b) : 0;
    }

private:
    void grow() {
        size_t old_size = buffer_.size();
        size_t new_size = old_size * 2;
        std::vector<T> new_buffer(new_size);

        size_t b = bottom_.load(std::memory_order_acquire);
        size_t t = top_.load(std::memory_order_acquire);

        for (size_t i = b; i < t; ++i) {
            new_buffer[i % new_size] = std::move(buffer_[i % old_size]);
        }

        buffer_ = std::move(new_buffer);
    }

    std::vector<T> buffer_;
    std::atomic<size_t> top_;      // 所有者线程操作
    std::atomic<size_t> bottom_;   // 所有者+窃取者操作
};

} // namespace core
} // namespace network
} // namespace AI
```

**设计要点**：
- 所有者线程从头部操作（LIFO），缓存友好
- 窃取者线程从尾部操作（FIFO），减少竞争
- 使用CAS保护底部，顶部仅所有者线程访问
- 支持动态扩展缓冲区

### 3.3 位图管理器 (Bitmap Manager)

```cpp
// include/AI/network/core/bitmap_manager.h

#pragma once

#include <vector>
#include <atomic>
#include <cstddef>

namespace AI {
namespace network {
namespace core {

// 线程角色枚举
enum class thread_role : uint8_t {
    IDLE = 0,   // 空闲
    INTER = 1,  // 执行Inter-op任务
    INTRA = 2,  // 执行Intra-op任务
};

// 位图管理器
// 负责管理线程角色分配，支持事件驱动的动态调整
class bitmap_manager {
public:
    // 初始化位图，根据核心线程数
    void init(size_t core_threads);

    // 事件驱动调整：线程完成任务时调用
    void on_task_completed(size_t thread_id, task_tag completed_tag);

    // 事件驱动调整：任务提交时调用
    void on_task_submitted(task_tag submitted_tag);

    // 查询线程角色
    thread_role get_role(size_t thread_id) const;

    // 获取当前Inter/Intra线程数
    size_t inter_count() const;
    size_t intra_count() const;

    // 获取核心线程数
    size_t core_threads() const { return core_threads_; }

    // 获取静态基础分配
    size_t base_inter_count() const { return base_inter_count_; }
    size_t base_intra_count() const { return base_intra_count_; }

private:
    // 静态基础分配（主体静态）
    // 绝大部分线程用于Intra-op，少量用于Inter-op
    size_t core_threads_ = 0;
    size_t base_inter_count_ = 0;   // 少量（如 core_threads * 20%）
    size_t base_intra_count_ = 0;   // 绝大部分（如 core_threads * 80%）

    // 动态调整状态
    std::atomic<size_t> dynamic_inter_count_{0};
    std::atomic<size_t> dynamic_intra_count_{0};

    // 线程角色位图
    std::vector<std::atomic<thread_role>> thread_roles_;

    // 负载追踪
    std::atomic<size_t> pending_inter_tasks_{0};
    std::atomic<size_t> pending_intra_tasks_{0};
};

} // namespace core
} // namespace network
} // namespace AI
```

**设计要点**：
- 静态基础分配：绝大部分线程用于Intra-op，少量用于Inter-op
- 事件驱动调整：根据任务完成情况动态调整
- 位图使用原子操作，支持无锁并发访问

### 3.4 软件线程池 (AI Scheduler)

```cpp
// include/AI/network/core/scheduler.h

#pragma once

#include "task.h"
#include "bitmap_manager.h"
#include "stealing_deque.h"
#include "thread/pool.hpp"

#include <vector>
#include <functional>
#include <mutex>
#include <condition_variable>
#include <atomic>

namespace AI {
namespace network {
namespace core {

// 任务令牌（用于获取任务结果）
template<typename T>
class ai_task_token {
public:
    ai_task_token(uint64_t id, std::future<T> future)
        : id_(id), future_(std::move(future)) {}

    T get() { return future_.get(); }
    void wait() { future_.wait(); }
    uint64_t id() const { return id_; }

    ai_task_token(ai_task_token&&) = default;
    ai_task_token& operator=(ai_task_token&&) = default;
    ai_task_token(const ai_task_token&) = delete;
    ai_task_token& operator=(const ai_task_token&) = delete;

private:
    uint64_t id_;
    std::future<T> future_;
};

// AI调度器
// 包装物理线程池，管理Inter-op/Intra-op任务分配
class ai_scheduler {
public:
    // 获取单例实例
    static ai_scheduler& get_instance();

    // 初始化调度器
    // core_threads: 0=自动从物理线程池获取
    void init(size_t core_threads = 0);

    // 检查是否已初始化
    bool is_initialized() const { return initialized_; }

    // 提交Inter-op任务（网络层级别的调度节点）
    template<typename F, typename... Args>
    auto submit_inter(F&& func, Args&&... args)
        -> ai_task_token<std::invoke_result_t<F, Args...>>;

    // 提交Intra-op任务（算子内并行片段）
    template<typename F, typename... Args>
    auto submit_intra(F&& func, Args&&... args)
        -> ai_task_token<std::invoke_result_t<F, Args...>>;

    // 等待所有任务完成
    void wait_all();

    // 获取位图管理器
    bitmap_manager& bitmap() { return bitmap_; }

    // 获取核心线程数
    size_t core_threads() const { return core_threads_; }

private:
    ai_scheduler() = default;
    ~ai_scheduler();

    // 禁止拷贝和移动
    ai_scheduler(const ai_scheduler&) = delete;
    ai_scheduler& operator=(const ai_scheduler&) = delete;
    ai_scheduler(ai_scheduler&&) = delete;
    ai_scheduler& operator=(ai_scheduler&&) = delete;

    // 调度循环（每个核心线程一个）
    void scheduler_loop(size_t thread_id);

    // 尝试窃取任务
    ai_task* try_steal(size_t thread_id);

    // 内部提交任务
    template<typename ReturnType>
    uint64_t submit_task_internal(task_tag tag,
        std::shared_ptr<std::packaged_task<ReturnType()>> task);

    bool initialized_ = false;
    size_t core_threads_ = 0;

    // 位图管理器
    bitmap_manager bitmap_;

    // 层级Deque
    stealing_deque<ai_task*> inter_deque_;                    // 共享Inter-op队列
    std::vector<stealing_deque<ai_task*>> intra_deques_;     // 每线程一个

    // 任务存储（防止内存泄漏）
    std::vector<std::unique_ptr<ai_task>> task_store_;
    std::mutex store_mutex_;

    // 同步
    std::mutex mutex_;
    std::condition_variable cv_;
    std::atomic<size_t> active_tasks_{0};
    bool stop_ = false;

    // 调度线程
    std::vector<std::thread> scheduler_threads_;
};

} // namespace core
} // namespace network
} // namespace AI
```

## [S4] 核心调度流程

```
scheduler_loop(thread_id):
    while (true):
        task = nullptr

        // 1. 先检查自己的本地队列
        if (role == INTRA):
            task = intra_deques_[thread_id].pop_top()
        else if (role == INTER):
            task = inter_deque_.pop_top()

        // 2. 本地队列空 → 尝试窃取
        if (!task):
            task = try_steal(thread_id)

        // 3. 窃取也空 → 降级
        if (!task):
            // Intra线程空：尝试从Inter Deque窃取
            if (role == INTRA):
                task = inter_deque_.steal_from_bottom()
                if (task):
                    bitmap_.on_task_completed(IDLE→INTER)
            // Inter线程空：尝试从其他Intra Deque窃取
            else if (role == INTER):
                for each other_deque:
                    task = other_deque.steal_from_bottom()
                    if (task):
                        break
                if (!task):
                    bitmap_.on_task_completed(IDLE→INTRA)

        // 4. 实在没有任务 → 等待条件变量
        if (!task):
            cv_.wait()
            continue

        // 5. 执行任务（关键：绝对不能阻塞等待子任务）
        task->func()

        // 6. 执行完毕 → 事件驱动更新位图
        bitmap_.on_task_completed(thread_id, task->tag)
```

## [S5] 避免嵌套死锁的关键约束

**规则：Inter-op线程在执行过程中绝不阻塞等待Intra-op子任务完成。**

实现方式：

1. **提交即返回**：Inter-op提交Intra-op任务后立即返回，不阻塞等待
2. **完成回调**：Intra-op任务完成后通过回调通知Inter-op（将结果写入共享内存）
3. **拓扑排序**：网络层的Inter-op调度基于DAG拓扑排序，确保依赖关系正确
4. **降级执行**：如果Inter-op线程发现所有Intra-op线程都在忙Inter-op任务，自己降级执行Intra-op任务

**死锁场景分析**：

```
场景：Inter-op线程阻塞等待Intra-op子任务
线程0: Inter-op任务A → 提交Intra-op任务B → 等待B完成
线程1: Inter-op任务C → 提交Intra-op任务D → 等待D完成
线程2: 空闲，但没有Intra-op任务可执行

问题：所有Inter-op线程都在等待，Intra-op任务无人执行

解决方案：
线程0: Inter-op任务A → 提交Intra-op任务B → 立即返回
线程1: Inter-op任务C → 提交Intra-op任务D → 立即返回
线程2: 从Inter-op队列窃取 → 执行任务B → 完成后通知线程0
线程0: 收到B完成通知 → 继续执行后续逻辑
```

## [S6] 数据流

```
网络前向传播:
  Inter-op Deque:
    [Conv1提交] → [Conv2提交] → [C2f提交] → ... → [Detect提交]

  当Conv1就绪时:
    Inter-op调度线程取出Conv1节点
    → 提交Conv1的Intra-op任务到对应线程的Intra-deque
    → 立即返回，取下一个Inter-op节点

  Intra-op执行:
    线程0: Conv1通道 [0, out_ch/4) 的GEMM
    线程1: Conv1通道 [out_ch/4, out_ch/2) 的GEMM
    ...
    线程N: Conv1通道 [..., out_ch) 的GEMM

  Conv1所有Intra-op任务完成:
    → 标记Conv1完成
    → 检查Conv2的前置依赖是否全部满足
    → 满足 → 将Conv2节点推入Inter-op Deque
```

## [S7] 与现有代码的集成点

| 组件 | 变更 |
|------|------|
| `thread/pool.hpp` | 不变，作为底层物理线程池 |
| `conv_layer.cpp` | `forward_to`/`backward`中的`pool.submit()`改为`scheduler.submit_intra()` |
| `c2f_layer.h`/`sppf_layer.h` | 子层forward调用改为scheduler接口 |
| `yolov8_network.h` | `forward_features()`改为提交Inter-op调度节点 |
| `parallel.h` | 保留现有`parallel_for`等工具函数不变 |

## [S8] 文件结构

```
include/AI/network/core/
  ├── scheduler.h           // ai_scheduler主类
  ├── task.h                // ai_task结构体 + uid生成
  ├── bitmap_manager.h      // 位图管理器
  ├── stealing_deque.h      // Work-Stealing Deque
  └── parallel.h            // (保留现有)

src/ai_network/core/
  ├── scheduler.cpp         // 调度器实现
  ├── bitmap_manager.cpp    // 位图管理器实现
  └── stealing_deque.cpp    // Deque实现（或header-only）
```

## [S9] API设计

### 9.1 调度器初始化

```cpp
// 初始化调度器（自动获取物理线程池核心线程数）
auto& scheduler = AI::network::core::ai_scheduler::get_instance();
scheduler.init();  // 自动从thread::get_pool()获取核心线程数

// 或指定线程数
scheduler.init(8);  // 使用8个核心线程
```

### 9.2 提交Inter-op任务

```cpp
// 提交网络层级别的调度节点
auto token = scheduler.submit_inter([&, li]() {
    // 执行第li层的前向传播调度
    auto& layer = layers_[li];
    switch (layer.type) {
        case layer_type::CONV: {
            auto conv = std::static_pointer_cast<conv2d_layer>(layer.layer_ptr);
            // 提交Intra-op任务（不阻塞）
            auto intra_token = scheduler.submit_intra([&, conv]() {
                conv->forward_to(input, batch_size, output, col_buffer, intra_threads);
            });
            // 立即返回，不等待intra_token完成
            break;
        }
        // ...其他层类型
    }
});
```

### 9.3 提交Intra-op任务

```cpp
// 提交算子内并行任务
auto token = scheduler.submit_intra([&, ch_start, ch_count]() {
    // 执行GEMM切片
    core::gemm(ch_count, spatial, in_channels,
               weights.data() + ch_start * in_channels, in_channels,
               input_ptr, spatial,
               output_ptr + ch_start * spatial, spatial,
               1.0f, 0.0f, "前向传播");
});
```

### 9.4 等待所有任务完成

```cpp
// 等待所有任务完成
scheduler.wait_all();
```

### 9.5 查询调度器状态

```cpp
// 获取核心线程数
size_t threads = scheduler.core_threads();

// 获取位图管理器
auto& bitmap = scheduler.bitmap();

// 查询线程角色
thread_role role = bitmap.get_role(thread_id);

// 查询当前Inter/Intra线程数
size_t inter_count = bitmap.inter_count();
size_t intra_count = bitmap.intra_count();
```

## [S10] 性能考虑

### 10.1 内存布局
- 每个线程的Intra-op Deque独立，减少缓存竞争
- Inter-op Deque共享，但使用CAS保护底部，减少锁竞争

### 10.2 任务粒度
- Inter-op任务：网络层级别，粒度较粗
- Intra-op任务：算子内并行片段（如GEMM切片），粒度较细

### 10.3 负载均衡
- Work-Stealing机制自动平衡负载
- 事件驱动的位图调整响应负载变化

### 10.4 缓存友好
- 所有者线程使用LIFO操作，提高缓存命中率
- 窃取者线程使用FIFO操作，减少竞争

## [S11] 测试策略

### 11.1 单元测试
- `stealing_deque`的基本操作测试
- `bitmap_manager`的初始化和动态调整测试
- `ai_scheduler`的任务提交和完成测试

### 11.2 集成测试
- 与`conv_layer`集成测试
- 与`yolov8_network`集成测试
- 多线程并发测试

### 11.3 性能测试
- 与现有单线程调度的性能对比
- 不同网络结构的吞吐量测试
- 负载均衡效果测试

## [S12] 实现计划

### 阶段1：核心组件
1. 实现`uid_generator`
2. 实现`ai_task`结构体
3. 实现`stealing_deque`
4. 实现`bitmap_manager`

### 阶段2：调度器
1. 实现`ai_scheduler`核心调度逻辑
2. 实现任务提交和完成回调
3. 实现Work-Stealing和降级窃取

### 阶段3：集成
1. 修改`conv_layer`使用新调度器
2. 修改`yolov8_network`使用新调度器
3. 集成测试和性能测试

### 阶段4：优化
1. 性能调优
2. 负载均衡优化
3. 缓存优化
