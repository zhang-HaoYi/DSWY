# 线程池模块 开发者手册

> 版本：v1.1.0 | 最后更新：2026-07-20 | 状态：性能优化完成

## 📖 文档导航

| # | 文档 | 内容概要 | 适用读者 |
|---|------|----------|----------|
| 1 | [架构与设计哲学](./01_architecture_and_design.md) | 三层架构、设计模式、线程调度模型、数据流向 | 架构评审、新人入职 |
| 2 | [核心类型 API 字典](./02_api_core_types.md) | `task_token<T>` 完整接口 | 所有开发者 |
| 3 | [线程池 API 字典](./03_api_thread_pool.md) | `thread_pool` 单例完整接口与初始化参数 | 所有开发者 |
| 4 | [高级指南](./04_advanced_guides.md) | 批量调度、与其他模块集成、性能调优 | 高级用户、性能优化 |
| 5 | [反模式与避坑指南](./05_anti_patterns.md) | 6 大常见错误与正确做法 | 所有开发者 |

## 🏗️ 快速开始

```cpp
#include "thread/thread.hpp"
#include "message/print.hpp"

int main() {
    using namespace thread;

    // 1. 初始化线程池（4 核心线程，允许扩展，最多 8 线程）
    auto& pool = get_pool();
    pool.init(4, true, 8);

    // 2. 提交计算任务
    auto token = pool.submit([](int a, int b) {
        return a + b;
    }, 10, 20);

    // 3. 获取结果
    int result = token.get();  // 阻塞等待，result == 30

    // 4. 提交 void 任务
    auto void_token = pool.submit([]() {
        print(MES::INFO, "任务在后台执行");
    });
    void_token.wait();  // 等待完成

    // 5. 关闭线程池（等待所有任务完成后释放）
    pool.shut_down();

    return 0;
}
```

## 📁 模块目录结构

```
include/thread/
├── thread.hpp        # 模块统一入口（聚合头文件）
├── pool.hpp          # 线程池类定义
├── task_token.hpp    # 任务令牌模板类
└── README.md         # 模块 README

src/thread/
├── pool.cpp          # 线程池实现
└── CMakeLists.txt    # 构建配置

examples/
└── test_thread.cpp   # 单元测试（4 组）
```

| 文件 | 功能 |
|------|------|
| `thread.hpp` | 聚合入口，`#include` 此文件即可使用全部接口 |
| `pool.hpp` | `thread_pool` 类声明、`get_pool()` 自由函数 |
| `task_token.hpp` | `task_token<T>` 模板类，封装 `std::future` |
| `pool.cpp` | 线程池完整实现：初始化、调度、关闭 |
| `test_thread.cpp` | 4 组测试：计算任务 / Lambda / void / 批量提交 |

## 🔧 构建配置

```cmake
# src/thread/CMakeLists.txt
mylib_add_library(
    NAME thread
    SOURCES pool.cpp
    DEPENDS message
)
```

## 🎯 能力矩阵

| 能力 | 状态 | 说明 |
|------|:----:|------|
| 核心线程常驻 | ✅ | 条件变量阻塞等待，零 CPU 空转 |
| 核心线程状态跟踪 | ✅ | 实时跟踪忙碌/空闲状态，智能调度 |
| 临时线程智能扩展 | ✅ | 仅核心线程满载时创建，减少资源浪费 |
| 模板化任务提交 | ✅ | 支持任意函数 + 任意参数 |
| 异步结果获取 | ✅ | `task_token<T>` 封装 `std::future` |
| void 返回值 | ✅ | `if constexpr` 编译期分派 |
| 优雅关闭 | ✅ | 等待所有任务完成后释放 |
| 线程退出同步 | ✅ | 条件变量确保线程完全退出 |
| 任务优先级 | ❌ | 当前仅 FIFO 顺序 |
| 任务取消 | ❌ | 无 cancel 机制 |
| 链式任务 | ❌ | 不支持 A→B→C 依赖链 |
| 任务超时 | ❌ | 无超时控制 |
| 动态线程数调整 | ❌ | 运行时不可修改 core_threads |
| 统计信息查询 | ❌ | 内部有 busy_threads_，未公开 API |

## 📋 版本历史

| 版本 | 日期 | 主要变更 |
|------|------|----------|
| v1.1.0 | 2026-07-20 | 核心线程状态跟踪 + 智能临时线程调度 + 内存安全修复 |
| v1.0.0 | 2026-06-17 | 开发者手册体系建立（5 篇文档） |
| v0.9.0 | 2026-06-15 | 模块初始实现：单例线程池 + task_token + 4 组测试 |
