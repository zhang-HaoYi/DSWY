# Runtime 模块 开发者手册

> 版本：v1.3.0 | 最后更新：2026-11-28 | 状态：维护中（线程池计算位图 / 物理核优先定向投递 / 亲和性绑定；新增 CPU 拓扑查询；**T5 新增周期定时采样 periodic_timer**）

## 📖 文档导航

| # | 文档 | 内容概要 | 适用读者 |
|---|------|----------|----------|
| 1 | [架构与设计哲学](./01_architecture_and_design.md) | 三层架构、模块划分、数据流向 | 架构评审、新人入职 |
| 2 | [内存池 API 字典](./02_api_memory.md) | MemoryToken / MemoryAllocator / BufferPool / Arena / TypedPool | 所有开发者 |
| 3 | [线程池 API 字典](./03_api_thread_pool.md) | thread_pool 单例完整接口：init 新签名、compute_bitmap、三层定向投递、退化条件表、关闭语义、日志开关 | 所有开发者 |
| 4 | [集成指南](./04_integration_guide.md) | 模块依赖、CMake 配置、向后兼容 | 高级用户、模块集成 |
| 5 | [设备能力检测 API 字典](./05_api_device.md) | types / CpuProbe / cpu_topology / GpuProbe / GpuProbeService / PerformanceMonitor / query_device | 所有开发者 |
| 6 | [通用注册表 API 字典](./06_api_registry.md) | RegistryValue / KeyValueRegistry / TypeRegistry / registry / thread_registry | 所有开发者 |
| 7 | [周期定时采样 API 字典](./07_api_periodic_timer.md) | periodic_timer：独立线程固定节拍、绝对时刻不累积漂移、skipped/late/jitter 统计、stop 幂等 | 所有开发者 |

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
    auto& pool = runtime::get_pool();   // 兼容旧写法：thread::get_pool()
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
├── periodic_timer.hpp       # 周期定时采样（T5 反哺）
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
│   ├── cpu_topology.hpp     # cpu_core_info / cpu_topology / query_topology() / logical_thread_count()
│   ├── gpu_info.hpp         # GpuProbe / GpuProbeService
│   ├── nvidia_smi_probe.hpp # NvidiaSmiProbe（nvidia-smi 子进程 GPU 探测后端）
│   ├── memory_info.hpp      # memory_usage / query_memory_usage()（系统内存可用量）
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
│   ├── cpu_info.cpp         # CPU 指令集检测 + Linux 物理核数解析
│   ├── cpu_topology.cpp     # Windows 拓扑（GetLogicalProcessorInformationEx）+ 单源逻辑线程数
│   ├── gpu_info.cpp         # GPU 可插拔探测服务（默认注册 nvidia-smi）
│   ├── nvidia_smi_probe.cpp # nvidia-smi 子进程探测实现（ProcessPipe + CSV 解析）
│   ├── memory_info.cpp      # GlobalMemoryStatusEx 内存可用量实现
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
| 线程池临时扩展 | ✅ | 仅无空闲核心线程时创建；临时线程不绑核，只消费溢出/共享队列，空闲自杀 |
| 模板化任务提交 | ✅ | 支持任意函数 + 任意参数 |
| 异步结果获取 | ✅ | task_token<T> 封装 std::future |
| 轻量级提交 | ✅ | submit_lightweight() 无 promise/future 开销 |
| 计算位图（物理核优先） | ✅ | compute_bitmap：lp_order 物理核优先序 + lp_class；16C32T 即 0,2,…,30,1,3,…,31 |
| 核心线程亲和性绑定 | ✅ | 核心线程 i 绑定 lp_order[i]（Windows SetThreadGroupAffinity 单 LP）；任一持久失败整机回退 |
| 三层定向投递 | ✅ | 物理核空闲 → SMT 兄弟空闲 → 共享溢出 FIFO；提交不阻塞、不拒绝（关闭期除外） |
| 每任务日志开关 | ✅ | MYLIB_THREAD_POOL_LOG=1/true 恢复；默认关闭，初始化/关闭/异常日志保留 |
| CPU 拓扑查询 | ✅ | cpu_topology：LP→物理核 / 处理器组 / NUMA / EfficiencyClass，进程内缓存 + 单源逻辑线程数 |
| 非 Windows 拓扑与绑定 | 🟡 | 接口保留、valid=false 走旧路径；Linux/macOS 实现为 TODO |
| 内存预算控制 | ✅ | MemoryToken 分层预算管理 |
| 固定大小块池 | ✅ | BufferPool 适用于 AI 训练缓冲区 |
| 作用域分配 | ✅ | Arena 批量分配-批量释放 |
| 类型安全对象池 | ✅ | TypedPool<T> 自动扩展 |
| 向后兼容 | ✅ | thread::thread_pool 转发头文件 |
| CPU 架构/指令集检测 | ✅ | CpuProbe：x86 CPUID（SSE~AVX-512 + XCR0）/ ARM 编译宏 + /proc/cpuinfo |
| 设备信息统一入口 | ✅ | query_device() / cached_device()（线程安全惰性缓存） |
| GPU 可插拔探测 | ✅ | GpuProbe / GpuProbeService，默认注册 nvidia-smi 后端（ProcessPipe 免链接图形 API，无 GPU 优雅降级） |
| 系统内存可用量查询 | ✅ | memory_info.hpp：Windows GlobalMemoryStatusEx，其它平台 valid=false |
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
| v1.2.0 | 2026-11-04 | 线程池：新增计算位图 `compute_bitmap`（物理核优先 `lp_order`）、核心线程单 LP 亲和性绑定（Windows）、三层定向投递 + 共享溢出 FIFO、退化路径（拓扑无效/异构/关闭亲和性/任一绑定持久失败）；`init` 追加 `enable_affinity` 参数、无参默认值改为单源 `logical_thread_count()` 并夹紧 + warn、`max_threads=0` 改为按夹紧后 core 推导；每任务日志默认关闭（`MYLIB_THREAD_POOL_LOG`）；device：新增 `cpu_topology`（`query_topology()` / `logical_thread_count()`）并修复 Linux `physical_cores` 恒 1 的解析 bug |
| v1.1.0 | 2026-08-29 | 新增 device（设备能力检测）与 registry（通用注册表）两个子模块；CMake 集成与导出目标；安装规则更新 |
| v1.0.0 | 2026-07-26 | 初始发布：内存池 + 线程池统一架构 |
