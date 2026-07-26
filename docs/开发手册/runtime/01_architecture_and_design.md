# 架构与设计哲学

## 概述

Runtime 模块是 My_lib 的运行时基础设施，将线程池和内存池统一管理，提供一站式初始化和关闭能力。

## 架构层次

```
┌─────────────────────────────────────────────────────────────┐
│                    用户代码                                  │
├─────────────────────────────────────────────────────────────┤
│  runtime::Runtime                                           │
│  ├─ init() / shutdown()                                     │
│  ├─ thread_pool() → runtime::thread::ThreadPool            │
│  ├─ memory() → runtime::memory::MemoryAllocator            │
│  └─ token(name) → runtime::memory::MemoryToken             │
├─────────────────────────────────────────────────────────────┤
│          │                              │                   │
│   runtime::thread               runtime::memory            │
│   ├─ ThreadPool                 ├─ MemoryAllocator         │
│   ├─ TaskToken<T>               ├─ MemoryToken             │
│   └─ (现有实现不变)             ├─ BufferPool              │
│                                  ├─ Arena                   │
│                                  ├─ TypedPool<T>            │
│                                  └─ (新增模块)              │
├─────────────────────────────────────────────────────────────┤
│  id 模块                  message 模块         debug 模块   │
│  (uid::UID)               (日志)               (断言)       │
└─────────────────────────────────────────────────────────────┘
```

## 设计原则

### 1. 单一职责

- **MemoryToken**：预算控制，不关心内存如何分配
- **MemoryAllocator**：全局池管理，不关心具体使用场景
- **BufferPool / Arena / TypedPool**：上层包装，提供特定语义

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

### 3. 按需使用

用户可以选择：
- 使用 `runtime::Runtime` 统一入口（推荐）
- 直接使用 `runtime::thread::ThreadPool`（线程池）
- 直接使用 `runtime::memory::MemoryAllocator`（内存池）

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

### 任务提交流程

```
用户代码
    │
    ▼
ThreadPool::submit(func, args...)
    │
    ├─ 创建 promise/future
    ├─ 捕获参数到 tuple
    ├─ 包装为 std::function<void()>
    │
    ▼
加入任务队列
    │
    ├─ notify_one() 唤醒工作线程
    │
    ▼
工作线程执行任务
    │
    ├─ set_value() 设置结果
    │
    ▼
用户通过 task_token::get() 获取结果
```

## 依赖关系

```
runtime 模块（单一 CMake 目标）
├── id (uid::UID)           ← 令牌唯一标识
├── message (日志)          ← 诊断输出
└── debug (断言)            ← 边界检查
```

## 线程安全

- **ThreadPool**：使用 mutex + condition_variable 保护任务队列
- **MemoryToken**：单线程使用，无线程安全保证（用户需自行同步）
- **MemoryAllocator**：使用静态状态，非线程安全（用户需自行同步）

## 未来演进

1. **线程本地缓存**：MemoryAllocator 可选的 thread_local cache
2. **内存统计**：运行时内存使用统计接口
3. **内存池监控**：令牌使用情况实时监控
