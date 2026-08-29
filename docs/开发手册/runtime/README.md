# Runtime 模块 开发者手册

> 版本：v1.1.0 | 最后更新：2026-08-29 | 状态：维护中（新增 device / registry 子模块）

## 📖 文档导航

| # | 文档 | 内容概要 | 适用读者 |
|---|------|----------|----------|
| 1 | [架构与设计哲学](./01_architecture_and_design.md) | 三层架构、模块划分、数据流向 | 架构评审、新人入职 |
| 2 | [内存池 API 字典](./02_api_memory.md) | MemoryToken / MemoryAllocator / BufferPool / Arena / TypedPool | 所有开发者 |
| 3 | [线程池 API 字典](./03_api_thread_pool.md) | thread_pool 单例完整接口与初始化参数 | 所有开发者 |
| 4 | [集成指南](./04_integration_guide.md) | 模块依赖、CMake 配置、向后兼容 | 高级用户、模块集成 |
| 5 | [设备能力检测 API 字典](./05_api_device.md) | types / CpuProbe / GpuProbe / GpuProbeService / PerformanceMonitor / query_device | 所有开发者 |
| 6 | [通用注册表 API 字典](./06_api_registry.md) | RegistryValue / KeyValueRegistry / TypeRegistry / registry / thread_registry | 所有开发者 |

## 🏗️ 快速开始

```cpp
#include "runtime/runtime.hpp"

int main() {
    // 1. 一站式初始化
    runtime::Runtime::init({
        .core_threads = 8,
        .memory_budget = 1024 * 1024 * 1024,  // 1GB
        .tokens = {
            {"ai_network", 512 * 1024 * 1024}  // 512MB 预算
        }
    });

    // 2. 使用线程池
    auto& pool = runtime::thread::get_pool();
    auto future = pool.submit([] { return 42; });
    int result = future.get();

    // 3. 使用内存令牌
    auto& token = runtime::Runtime::token("ai_network");
    void* buffer = token.allocate(1024);
    // ... 使用 buffer ...
    token.deallocate(buffer, 1024);

    // 4. 关闭
    runtime::Runtime::shutdown();
    return 0;
}
```

## 📁 模块目录结构

```
include/runtime/
├── runtime.hpp              # 统一入口
├── runtime_config.hpp       # 配置结构
├── thread_pool.hpp          # 线程池（原 thread/pool.hpp）
├── task_token.hpp           # 任务令牌（原 thread/task_token.hpp）
├── memory/
│   ├── memory.hpp           # 内存子模块统一入口
│   ├── memory_allocator.hpp # 核心分配器
│   ├── memory_token.hpp     # 内存令牌
│   ├── buffer_pool.hpp      # 缓冲区池
│   ├── arena.hpp            # Arena 分配器
│   └── typed_pool.hpp       # 类型安全对象池
├── device/                  # 设备能力检测子模块
│   ├── types.hpp            # 枚举 + cpu_info / gpu_info / device_info
│   ├── cpu_info.hpp         # CpuProbe 类
│   ├── gpu_info.hpp         # GpuProbe / GpuProbeService
│   ├── performance_monitor.hpp # PerformanceMonitor 性能监视
│   └── device.hpp           # query_device() / cached_device()
└── registry/                # 通用注册表子模块
    ├── registry.hpp         # RegistryValue / KeyValueRegistry / registry() / thread_registry()
    └── type_registry.hpp    # TypeRegistry / type_registry_index()

src/runtime/
├── runtime.cpp              # Runtime 实现
├── thread_pool.cpp          # 线程池实现
├── memory/
│   ├── memory_allocator.cpp # 分配器实现
│   ├── memory_token.cpp     # 令牌实现
│   ├── buffer_pool.cpp      # 缓冲区池实现
│   └── arena.cpp            # Arena 实现
├── device/                  # 设备能力检测实现（编译目标 runtime_device）
│   ├── cpu_info.cpp         # CPU 指令集检测
│   ├── gpu_info.cpp         # GPU 可插拔探测服务
│   ├── performance_monitor.cpp # 性能监视实现
│   └── device.cpp           # 统一入口实现
└── registry/
    └── registry.cpp         # 占位 TU（主体 header-only）
```

## 🔧 构建配置

```cmake
# src/runtime/CMakeLists.txt
add_subdirectory(memory)
add_subdirectory(device)
add_subdirectory(registry)

set(MYLIB_RUNTIME_SOURCES
    runtime.cpp
    thread_pool.cpp
)

mylib_add_library(
    NAME runtime
    SOURCES ${MYLIB_RUNTIME_SOURCES}
    DEPENDS runtime_memory runtime_device runtime_registry message
)
```

## 🎯 能力矩阵

| 能力 | 状态 | 说明 |
|------|:----:|------|
| 线程池核心线程 | ✅ | 条件变量阻塞等待，零 CPU 空转 |
| 线程池临时扩展 | ✅ | 仅核心线程满载时创建 |
| 模板化任务提交 | ✅ | 支持任意函数 + 任意参数 |
| 异步结果获取 | ✅ | task_token<T> 封装 std::future |
| 轻量级提交 | ✅ | submit_lightweight() 无 promise/future 开销 |
| 内存预算控制 | ✅ | MemoryToken 分层预算管理 |
| 固定大小块池 | ✅ | BufferPool 适用于 AI 训练缓冲区 |
| 作用域分配 | ✅ | Arena 批量分配-批量释放 |
| 类型安全对象池 | ✅ | TypedPool<T> 自动扩展 |
| 向后兼容 | ✅ | thread::thread_pool 转发头文件 |
| CPU 架构/指令集检测 | ✅ | CpuProbe：x86 CPUID（SSE~AVX-512 + XCR0）/ ARM 编译宏 + /proc/cpuinfo |
| 设备信息统一入口 | ✅ | query_device() / cached_device()（线程安全惰性缓存） |
| GPU 可插拔探测 | ✅ | GpuProbe / GpuProbeService，默认无后端不探测、不依赖 RHI |
| 性能监视 | ✅ | PerformanceMonitor：帧时间/均值最值/帧率（std::chrono 全平台） |
| GPU 计时扩展点 | 🟡 | PerformanceMonitor::register_gpu_timer 预留，需上层接入后端 |
| 线程安全键值注册表 | ✅ | KeyValueRegistry：set_*/get<T>/has_key/remove/clear/size/keys/dump |
| 全局/线程局部注册表 | ✅ | registry(pattern) / thread_registry() |
| 类型/工厂注册表 | ✅ | TypeRegistry：register_type<T> / create_typed<T> + 全局 type_registry_index() |
| 统一 result 错误 | ✅ | device 注册表均以 mylib::result<T,E> 返回，ADL 中文错误描述 |
| 线程本地缓存 | ❌ | MemoryAllocator 可选特性，待实现 |
| 内存统计监控 | ❌ | 无运行时统计接口 |

## 📋 版本历史

| 版本 | 日期 | 主要变更 |
|------|------|----------|
| v1.1.0 | 2026-08-29 | 新增 device（设备能力检测）与 registry（通用注册表）两个子模块；CMake 集成与导出目标；安装规则更新 |
| v1.0.0 | 2026-07-26 | 初始发布：内存池 + 线程池统一架构 |
