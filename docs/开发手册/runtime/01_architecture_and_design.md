# 架构与设计哲学

## 概述

Runtime 模块是 My_lib 的运行时基础设施，将线程池、设备能力查询和内存池统一管理，提供一站式初始化和关闭能力。

## 架构层次

```
┌─────────────────────────────────────────────────────────────┐
│                    用户代码                                  │
├─────────────────────────────────────────────────────────────┤
│  runtime::Runtime                                           │
│  ├─ init() / shutdown()                                     │
│  ├─ thread_pool() → runtime::thread_pool                   │
│  ├─ memory() → runtime::memory::MemoryAllocator            │
│  └─ token(name) → runtime::memory::MemoryToken             │
├─────────────────────────────────────────────────────────────┤
│          │                              │                   │
│   runtime::thread_pool          runtime::device             │
│   ├─ 计算位图 compute_bitmap    ├─ cpu_topology             │
│   ├─ 三层定向投递               │   （LP→物理核/组/NUMA）    │
│   ├─ 亲和性绑定/退化            ├─ CpuProbe (cpu_info)      │
│   └─ 共享溢出队列（旧队列）     ├─ GpuProbe / GpuProbeService│
│                                 └─ PerformanceMonitor       │
├─────────────────────────────────────────────────────────────┤
│          │                                                  │
│   runtime::memory                                           │
│   ├─ MemoryAllocator                                        │
│   ├─ MemoryToken                                            │
│   ├─ BufferPool                                             │
│   ├─ Arena                                                  │
│   └─ TypedPool<T>                                           │
├─────────────────────────────────────────────────────────────┤
│  id 模块                  message 模块         debug 模块   │
│  (uid::UID)               (日志)               (断言)       │
└─────────────────────────────────────────────────────────────┘
```

依赖方向保持单向：`runtime`（线程池）可依赖 `runtime_device`；`runtime_device` 不反向依赖 `runtime`。因此 `thread_pool.hpp` 不包含 `cpu_topology.hpp`，默认核心线程数经 `default_core_threads()`（定义在 `.cpp`）间接取数。

## 设计原则

### 1. 单一职责

- **MemoryToken**：预算控制，不关心内存如何分配
- **MemoryAllocator**：全局池管理，不关心具体使用场景
- **BufferPool / Arena / TypedPool**：上层包装，提供特定语义
- **cpu_topology**：硬件拓扑的单一取数口，不关心谁会用它
- **thread_pool**：调度与执行，拓扑查询只经 `logical_thread_count()` / `query_topology()`

### 2. 向后兼容

原 `thread::thread_pool` 通过转发头文件保持兼容：

```cpp
// thread/pool.hpp（转发头文件）
#include "runtime/thread_pool.hpp"
namespace thread {
    using thread_pool = runtime::thread_pool;
    template<typename T>
    using task_token = runtime::task_token<T>;
}
```

线程池对外接口只增不改：`init` 前三个参数顺序与默认语义保留，仅在末尾追加 `enable_affinity`；`submit` / `submit_lightweight` / `task_token` / `get_pool` / `in_pool_task` 签名不变。

### 3. 按需使用

用户可以选择：
- 使用 `runtime::Runtime` 统一入口（推荐）
- 直接使用 `runtime::thread_pool`（线程池）
- 直接使用 `runtime::memory::MemoryAllocator`（内存池）

### 4. 默认可控、可退化

- 无参 `init()` 默认线程数与「主核心上限」同源（单源逻辑线程数），超限夹紧并 warn；
- 亲和性默认开启但有完整退化路径：拓扑无效 / 异构机 / `enable_affinity=false` / 任一核心线程绑定持久失败 → 整机回退到改造前的共享队列行为；
- 每任务日志默认关闭（`DSWY_THREAD_POOL_LOG=1` 可恢复，旧键 `MYLIB_THREAD_POOL_LOG` 兼容），避免日志成为吞吐噪声。

## 数据流

### 内存分配流程

```
用户代码
    │
    ▼
MemoryToken::allocate(size)
    │
    ├─ 检查预算：size > available() ? return nullptr
    │
    ▼
_aligned_malloc(size, alignment)
    │
    ▼
allocated_ += size
    │
    ▼
返回 void* 指针
```

### 任务提交流程（affinity 模式：三层定向投递）

```
用户代码
    │
    ▼
thread_pool::submit(func, args...)     // 包装 promise/future 为 std::function<void()>
    │
    ▼
in-flight 守卫 dispatch_active_++（seq_cst, RAII 配对）
    │
    ├─ stop_ 已置位（关闭中）──────────────► 丢弃，stats().dropped++
    │
    ▼
try_directed_dispatch()
    │
    ├─ 层① 目标物理核 core_load==0 且该核有空闲 worker（state==0）
    │        └─ CAS(0→node) 投递，core_load+1，持目标 worker 锁 notify
    │
    ├─ 层② 目标物理核 core_load==1 且该核另一 worker 空闲（SMT 兄弟）
    │        └─ 同上
    │
    └─ 两层均失败
             ▼
        enqueue_overflow()：落共享溢出 FIFO（mutex_）
             ├─ 按「无空闲核心线程」判据扩容临时线程
             └─ notify 一个空闲线程
    │
    ▼
worker 取任务（先取自己的槽，再取溢出队列，否则在自己的 cv 上等）
    │
    ├─ CAS(node→1) 取走槽任务（一次完成「取走 + 标记忙碌」）
    ▼
执行任务 → set_value()/set_exception() → 槽 state=0、core_load-1
    │
    ▼
用户通过 task_token::get() 获取结果
```

### 任务提交流程（退化模式：改造前的共享队列）

```
submit/submit_lightweight
    │
    ├─ 创建 promise/future、包装 std::function<void()>
    ▼
tasks_.emplace + cv_.notify_one()
    │
    ├─ 核心线程满载时按 max_threads 扩容临时线程
    ▼
所有核心/临时线程抢同一队列（全局 FIFO）
    │
    ▼
执行任务
```

## 线程池结构（2026-11-04 位图/亲和性改造后）

```
thread_pool
├─ 计算位图 bitmap_（公开只读）
│   ├─ valid / heterogeneous / logical_threads / physical_cores
│   ├─ lp_class[]          每 LP 类别（全局键 group*64+lp 升序；1=大核/可用）
│   └─ lp_order[]          物理核优先序（核按最小 LP 升序，第 r 轮取每核第 r 个 LP）
│                         16C32T → 0,2,…,30,1,3,…,31；核心线程 i 绑定 lp_order[i]
│
├─ 定向投递状态（仅 affinity_enabled 时建立）
│   ├─ dispatch_workers_[W]   每核心线程一个三态原子槽 + 私有 mutex/cv
│   │      state: 0=空闲 / 1=忙碌 / >1=槽内 node*（0/1 是哨兵，对齐堆指针恒 >1）
│   │      overflow_busy: 正在吃溢出任务（不占用 state）
│   ├─ dispatch_cores_[K]     每物理核一个 core_load（已投递未取 + 正在执行）
│   └─ CSR: worker→物理核 映射 + 每核 worker 列表（tier 扫描用）
│
├─ 共享队列（双重身份）
│   ├─ 旧路径：tasks_ + mutex_ + cv_（非 affinity 模式，逐字保留改造前行为）
│   └─ 溢出 FIFO：affinity 模式下三层都失败的任务落这里，临时线程也只吃这里
│
├─ 启动期绑定屏障（一次性，不进热路径）
│   ├─ 核心线程汇报 bind_done_ / bind_failed_（重试 3 次后仍失败 = 持久失败）
│   ├─ init 最多等 2s：任一持久失败或汇报不全 → 整机回退
│   └─ commit：keep=保留绑定 / fallback=已绑定线程复位为该组全核掩码
│
└─ 关闭链路 shut_down()
    stop_=true → 唤醒各定向 worker → 等 active_thread_count_ 归零 → join
    → 等 dispatch_active_ 归零 → 扫槽/清队列计 dropped → 清线程
    → 重置位图/计数 → 释放槽数组 → initialized_=false → affinity_enabled_=false
    （stop_ 保持 true 到下一次 init）
```

### 与改造前的差异

| 维度 | 改造前 | 改造后（affinity 模式） |
|------|--------|--------------------------|
| 任务分发 | 单 `tasks_` 队列 + 单 `mutex_` + `cv_`，所有 worker 抢同一队列 | 每个核心线程一个深度 1 的三态原子槽（CAS 定向投递），tier 内 round-robin；失败落共享溢出 FIFO |
| 物理核感知 | 无 | 每物理核 `core_load`；层① 物理核空闲 → 层② SMT 兄弟空闲 → 层③ 溢出 |
| 亲和性 | 无（全仓无 `SetThreadAffinityMask`/`sched_setaffinity`） | 核心线程 `i` 绑定 `lp_order[i]`（Windows `SetThreadGroupAffinity` 单 LP 掩码） |
| 线程数来源 | `std::thread::hardware_concurrency()`，无硬件上限校验 | `logical_thread_count()`（`GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)`）；超限夹紧 + warn |
| max_threads | 0 → 入参 core*2 | 0 → **夹紧后** core*2（`allow_expand` 决定） |
| 每任务日志 | 每任务一条 print（吞吐主要噪声源） | 默认关闭，`DSWY_THREAD_POOL_LOG=1/true` 恢复（旧键兼容） |
| 退化路径 | 不存在（只有一条路） | 拓扑无效 / 异构 / `enable_affinity=false` / 任一绑定持久失败 → 逐字走改造前共享队列 |
| 唤醒 | 全局 `cv_.notify_one()` | 提交成功后持目标 worker 私有锁 notify（防丢唤醒）；溢出路径唤醒空闲线程 |

降级/回退时 `bitmap().valid=false`、`affinity_enabled()=false`，行为与改造前等价（全局 FIFO）。

## 依赖关系

```
runtime 模块（单一 CMake 目标）
├── id (uid::UID)           ← 令牌唯一标识
├── message (日志)          ← 诊断输出
├── debug (断言)            ← 边界检查
└── runtime_device          ← 逻辑线程数 / CPU 拓扑（单向依赖，device 不反向依赖 runtime）
```

## 线程安全

- **thread_pool**：
  - 定向投递路径用每 worker 三态原子槽 + 每物理核原子 `core_load` + 每 worker 私有 mutex/cv；提交方只做有限次 CAS，无循环等待、无 sleep。
  - 旧路径用 `mutex_` + `cv_` 保护 `tasks_`。
  - `initialized_` 为 `std::atomic<bool>`（init release 发布、提交方 acquire 读），关闭窗口内并发读写不是数据竞争。
  - 关闭期用 `dispatch_active_`（in-flight 守卫）+ `stop_` 保证提交方不触碰已释放的槽数组。
- **cpu_topology**：`query_topology()` 进程内缓存，首次查询后只读；并发首次调用由函数内 `static` 的初始化保证线程安全。
- **MemoryToken**：单线程使用，无线程安全保证（用户需自行同步）
- **MemoryAllocator**：使用静态状态，非线程安全（用户需自行同步）

## 未来演进

1. **线程本地缓存**：MemoryAllocator 可选的 thread_local cache
2. **内存统计**：运行时内存使用统计接口
3. **内存池监控**：令牌使用情况实时监控
4. **非 Windows 拓扑与亲和性**：Linux（`thread_siblings_list`）/ macOS（`hw.physicalcpu`）实现 + `sched_setaffinity`
5. **异构机大小核调度**：按 `efficiency_class` 筛选大核（当前整机退化）
