# Runtime 模块 开发者手册

> 版本：v1.3.2 | 最后更新：2026-12-27 | 状态：维护中（线程池计算位图 / 物理核优先定向投递 / 亲和性绑定；CPU 拓扑查询；周期定时采样 periodic_timer；device 侧新增 DXGI 进程内显存枚举、hwinfo 可信静态清单与 additive 环境拦截诊断；基础组件收尾：dswy::result / dswy::debug 命名空间迁移、DSWY_API 补齐、腐化测试摘除）

## 📖 文档导航

| # | 文档 | 内容概要 | 适用读者 |
|---|------|----------|----------|
| 1 | [架构与设计哲学](./01_architecture_and_design.md) | 三层架构、模块划分、数据流向 | 架构评审、新人入职 |
| 2 | [内存池 API 字典](./02_api_memory.md) | MemoryToken / MemoryAllocator / BufferPool / Arena / TypedPool | 所有开发者 |
| 3 | [线程池 API 字典](./03_api_thread_pool.md) | thread_pool 单例完整接口：init 新签名、compute_bitmap、三层定向投递、退化条件表、关闭语义、日志开关 | 所有开发者 |
| 4 | [集成指南](./04_integration_guide.md) | 模块依赖、CMake 配置、向后兼容 | 高级用户、模块集成 |
| 5 | [设备能力检测 API 字典](./05_api_device.md) | types / CpuProbe / cpu_topology / GpuProbe / DXGI GpuProbe / gpu_discovery / hwinfo 静态清单 / PerformanceMonitor / query_device | 所有开发者 |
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
│   ├── gpu_info.hpp         # GpuProbe / GpuProbeService（DXGI 优先短路）
│   ├── dxgi_gpu_probe.hpp   # DxgiGpuProbe / DxgiStaticInventory（进程内 DXGI 枚举）
│   ├── gpu_discovery.hpp    # query_gpu_usage / gpu_usage（含 additive 诊断字段）
│   ├── nvidia_smi_probe.hpp # NvidiaSmiProbe（nvidia-smi 子进程 GPU 探测后端）
│   ├── hwinfo_snapshot.hpp  # lfreist-hwinfo 可信字段封装（仅 Windows）
│   ├── memory_info.hpp      # memory_usage / query_memory_usage()（系统内存可用量）
│   ├── performance_monitor.hpp # PerformanceMonitor 性能监视
│   └── device.hpp           # query_device() / cached_device() / StaticInventory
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
│   ├── gpu_info.cpp         # GPU 可插拔探测服务（DXGI 优先 + nvidia-smi 兼容）
│   ├── dxgi_gpu_probe.cpp   # 进程内 DXGI 枚举、虚拟适配器过滤与 LUID 去重
│   ├── gpu_discovery.cpp    # DXGI 主腿 + nvidia-smi 条件腿 + additive 诊断
│   ├── nvidia_smi_probe.cpp # nvidia-smi 子进程探测实现（ProcessPipe + CSV 解析）
│   ├── hwinfo_snapshot.cpp  # hwinfo 可信字段采集与 WMI/COM 异常降级
│   ├── memory_info.cpp      # GlobalMemoryStatusEx 内存可用量实现
│   ├── performance_monitor.cpp # 性能监视实现
│   └── device.cpp           # 统一入口实现 + 静态清单映射
└── registry/
    └── registry.cpp         # 占位 TU（主体 header-only）
```

## 🔧 构建配置

```cmake
# src/runtime/CMakeLists.txt（三段结构：声明区 -> 别名兼容区 -> 正文合规区）
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

set(DSWY_RUNTIME_SOURCES
    runtime.cpp
    thread_pool.cpp
    periodic_timer.cpp
)

add_subdirectory(memory)
add_subdirectory(device)
add_subdirectory(registry)

dswy_add_library(
    NAME runtime
    SOURCES ${DSWY_RUNTIME_SOURCES}
    DEPENDS runtime_memory runtime_device runtime_registry message
)

# 变量别名向后兼容区（dswy_add_library 已自动创建 mylib_runtime ALIAS dswy_runtime）
set(MYLIB_RUNTIME_SOURCES "${DSWY_RUNTIME_SOURCES}")
```

## 🔗 调试与诊断变量统合（DSWY_*）

按 DSWY 专项基础组件一期整改，本模块调试/诊断变量统一收敛至 debug 层统合入口，CMake 与 C++ 均采用「声明区 -> 变量别名向后兼容区 -> 正文要求合规区」三段结构：

| 层级 | 统合入口 | 职责 |
|------|----------|------|
| C++ 宏与环境变量键 | `include/debug/debug_config.hpp` | 声明 `DSWY_*` 规范名与缺省值；派生 `MYLIB_*` / `DEBUG_BUILD_TESTING` 兼容别名；`dswy::debug::env_on` / `env_canonical`（`include/debug/env.hpp`）优先取 `DSWY_` 键并回退 `MYLIB_` 键；真值判定统一按 `env_on` 真值表（1/on/enable/true/yes） |
| CMake 变量 | `cmake/DSWYDebugConfig.cmake` | 以 `DSWY_*` 为规范名主入口，未显式给定 `DSWY_*` 时回退同名 `MYLIB_*` 旧入口，别名区回写 `MYLIB_*`；各模块 CMakeLists 顶部按目录深度 include：`src/runtime` 用 `../../cmake/DSWYDebugConfig.cmake`，`src/runtime/<子分支>` 用 `../../../cmake/DSWYDebugConfig.cmake`，`tests/runtime` 用 `../../cmake/DSWYDebugConfig.cmake` |

CMake 源列表与目标别名对照：

| 规范名 | 兼容别名 | 落点 |
|--------|----------|------|
| `DSWY_RUNTIME_SOURCES` | `MYLIB_RUNTIME_SOURCES` | `src/runtime/CMakeLists.txt` |
| `DSWY_DEVICE_SOURCES` / `DSWY_DEVICE_DXGI_LINK` | `MYLIB_DEVICE_SOURCES` / `MYLIB_DEVICE_DXGI_LINK` | `src/runtime/device/CMakeLists.txt` |
| `DSWY_MEMORY_SOURCES` | `MYLIB_MEMORY_SOURCES` | `src/runtime/memory/CMakeLists.txt` |
| `DSWY_REGISTRY_SOURCES` | `MYLIB_REGISTRY_SOURCES` | `src/runtime/registry/CMakeLists.txt` |
| `dswy_runtime` / `dswy_runtime_device` / `dswy_runtime_memory` / `dswy_runtime_registry` | — | 真实构建目标 |

诊断环境变量键（正文仅用 `DSWY_*`，旧键由 `include/debug/env.hpp` 自动回退）：

| 规范键 | 兼容旧键 | 用途 |
|--------|----------|------|
| `DSWY_THREAD_POOL_LOG` | `MYLIB_THREAD_POOL_LOG` | 每任务执行日志开关（`1`/`true` 开启，默认关闭） |
| `DSWY_POOL_FORCE_TOPOLOGY` | `MYLIB_POOL_FORCE_TOPOLOGY` | 退化路径测试注入（`invalid`/`heterogeneous`） |
| `DSWY_POOL_FORCE_BIND_FAIL` | `MYLIB_POOL_FORCE_BIND_FAIL` | 绑定失败测试注入（`all`/`first`，兼容旧值 `1`） |
| `DSWY_BENCH_PROBE` | `MYLIB_BENCH_PROBE` | 线程池基准每任务探针开关（`0`/`false` 关闭） |
| `DSWY_BENCH_GIT_HEAD` | `MYLIB_BENCH_GIT_HEAD` | 基准输出 HEAD 覆盖 |
| `DSWY_T4_DUMP_INVENTORY` | `MYLIB_T4_DUMP_INVENTORY` | `test_device` 真机静态清单读数打印 |

架构条件宏与测试聚合：

- `src/runtime/device/cpu_info.cpp` 不再散落 `#define MYLIB_DEVICE_X86` / `#define MYLIB_DEVICE_ARM`，改由 `include/debug/debug_config.hpp` 统一声明 `DSWY_DEVICE_X86` / `DSWY_DEVICE_ARM`（按编译器预定义宏自动探测并派生旧名别名）。
- `tests/runtime/CMakeLists.txt` 提供 `test_runtime` 聚合目标（STANDARDS §4.6），覆盖本目录 19 个 `test_*` 目标（含 thread 相关单测），不含 `bench_thread_pool` 基准；原单测目标 `test_runtime` 已改名 `test_runtime_entry`（CTest 同名，源文件仍为 `tests/runtime/test_runtime.cpp`）；无断言纯打印的 `test_thread.cpp` / `test_thread_pool.cpp` 已按 STANDARDS §4.2 摘除。
- 测试输出统一落 `build/tests/<Release|Debug>/runtime/`（`tests/runtime/CMakeLists.txt` 设 `CMAKE_RUNTIME_OUTPUT_DIRECTORY`）。
- 回归方式：Release 配置下构建 `test_runtime` 聚合目标，再以 CTest 正则筛选本目录 19 个用例执行。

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
| 每任务日志开关 | ✅ | DSWY_THREAD_POOL_LOG=1/true 恢复（旧键 MYLIB_THREAD_POOL_LOG 兼容）；默认关闭，初始化/关闭/异常日志保留 |
| CPU 拓扑查询 | ✅ | cpu_topology：LP→物理核 / 处理器组 / NUMA / EfficiencyClass，进程内缓存 + 单源逻辑线程数 |
| 非 Windows 拓扑与绑定 | 🟡 | 接口保留、valid=false 走旧路径；Linux/macOS 实现为 TODO |
| 内存预算控制 | ✅ | MemoryToken 分层预算管理 |
| 固定大小块池 | ✅ | BufferPool 适用于 AI 训练缓冲区 |
| 作用域分配 | ✅ | Arena 批量分配-批量释放 |
| 类型安全对象池 | ✅ | TypedPool<T> 自动扩展 |
| 向后兼容 | ✅ | thread::thread_pool 转发头文件 |
| CPU 架构/指令集检测 | ✅ | CpuProbe：x86 CPUID（SSE~AVX-512 + XCR0）/ ARM 编译宏 + /proc/cpuinfo；os_version 取 RtlGetVersion 真实版本，base_freq_ghz 取 CPUID leaf 0x16 或注册表 ~MHz 兜底，ARM 填 brand |
| 设备信息统一入口 | ✅ | query_device() / cached_device()（线程安全惰性缓存）；additive 重载 query_device(const HwinfoSnapshot&) |
| GPU 可插拔探测 | ✅ | GpuProbe / GpuProbeService，默认注册 DXGI 后端并优先短路，nvidia-smi 后端保留可注册性兼容既有调用方 |
| GPU 显存与多卡枚举（DXGI） | ✅ | dxgi_gpu_probe.hpp/.cpp：进程内 CreateDXGIFactory1 枚举，64 位 DedicatedVideoMemory 无 32 位截断，滤软件/远程/D3DKMT 虚拟适配器并按 LUID 去重；填 vendor/kind/backend=d3d12 |
| GPU/显存统一探测与诊断 | ✅ | gpu_discovery.hpp：DXGI 主腿（静态总量/卡数/是否 NVIDIA）+ nvidia-smi 条件腿（利用率/已用显存）；probe_failed 语义不变，additive 诊断字段与告警日志暴露疑似环境拦截与 NVIDIA 驱动上下文 |
| hwinfo 可信字段封装 | ✅ | hwinfo_snapshot.hpp/.cpp：仅 Windows 接入 lfreist-hwinfo，取 CPU/内存条/主板/磁盘/网络/OS/电池/GPU 名厂商驱动可信字段；WMI/COM 异常降级，非 Windows 全无效；不可信字段无暴露口 |
| 静态清单（磁盘/网络/主板/电池） | ✅ | device_info::inventory_：主板/磁盘/网络与电池占位；电池数据不准确（data_accurate_ 恒 false）；网络 IPv6 本机为空属已知限制 |
| 系统内存可用量查询 | ✅ | memory_info.hpp：Windows GlobalMemoryStatusEx，其它平台 valid=false |
| 性能监视 | ✅ | PerformanceMonitor：帧时间/均值最值/帧率（std::chrono 全平台） |
| GPU 计时扩展点 | 🟡 | PerformanceMonitor::register_gpu_timer 预留，需上层接入后端 |
| 线程安全键值注册表 | ✅ | KeyValueRegistry：set_*/get<T>/has_key/remove/clear/size/keys/dump |
| 全局/线程局部注册表 | ✅ | registry(pattern) / thread_registry() |
| 类型/工厂注册表 | ✅ | TypeRegistry：register_type<T> / create_typed<T> + 全局 type_registry_index() |
| 统一 result 错误 | ✅ | device 注册表均以 dswy::result<T,E> 返回，ADL 中文错误描述 |
| 线程本地缓存 | ❌ | MemoryAllocator 可选特性，待实现 |
| 内存统计监控 | ❌ | 无运行时统计接口 |

## 📋 版本历史

| 版本 | 日期 | 主要变更 |
|------|------|----------|
| v1.3.2 | 2026-12-27 | 基础组件收尾：runtime 源码与测试的 `result` 改走 `dswy/result.hpp`、`dswy::result` / `dswy::error_code`，环境变量读取改走 `dswy::debug::env_on` / `env_canonical`；`device/types.hpp` 的 `cpu_info::to_string` / `device_info::to_string`、`hwinfo_snapshot.hpp` 的 `collect_hwinfo_snapshot`、`periodic_timer.hpp` 的 `periodic_timer_stats` 补齐 `DSWY_API`；模块 CMakeLists 改用 `dswy_add_library` / `dswy_add_simple_test` / `dswy_add_executable`；摘除腐化测试 `test_thread.cpp` / `test_thread_pool.cpp`，聚合目标覆盖 19 个测试 |
| v1.3.1 | 2026-12-26 | 调试与诊断变量统合到 `include/debug/debug_config.hpp` 与 `cmake/DSWYDebugConfig.cmake`；CMake 源列表、DXGI 条件与设备架构宏统一 `DSWY_*` 规范名并保留 `MYLIB_*` 兼容别名；环境变量读取改走 `dswy::debug::env_on` / `env_canonical`；新增 `test_runtime` 聚合目标，单测 `test_runtime` 更名 `test_runtime_entry` |
| v1.2.0 | 2026-11-04 | 线程池：新增计算位图 `compute_bitmap`（物理核优先 `lp_order`）、核心线程单 LP 亲和性绑定（Windows）、三层定向投递 + 共享溢出 FIFO、退化路径（拓扑无效/异构/关闭亲和性/任一绑定持久失败）；`init` 追加 `enable_affinity` 参数、无参默认值改为单源 `logical_thread_count()` 并夹紧 + warn、`max_threads=0` 改为按夹紧后 core 推导；每任务日志默认关闭（`MYLIB_THREAD_POOL_LOG`）；device：新增 `cpu_topology`（`query_topology()` / `logical_thread_count()`）并修复 Linux `physical_cores` 恒 1 的解析 bug |
| v1.1.0 | 2026-08-29 | 新增 device（设备能力检测）与 registry（通用注册表）两个子模块；CMake 集成与导出目标；安装规则更新 |
| v1.0.0 | 2026-07-26 | 初始发布：内存池 + 线程池统一架构 |
