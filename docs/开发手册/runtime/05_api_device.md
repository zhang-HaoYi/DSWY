# 设备能力检测 API 字典

设备能力检测子模块（`runtime/device`，编译目标 `mylib_runtime_device`）用于跨平台获取 CPU / GPU 能力画像与性能监视参数。CPU 检测依赖 CPUID 与系统运行时特征，GPU 采用可插拔探测抽象（默认注册 nvidia-smi 后端，不依赖 RHI/图形 API；无 GPU 时优雅降级为空列表），性能监视基于 `std::chrono` 全平台可用；另有 CPU 拓扑查询（`cpu_topology.hpp`，Windows 实现、非 Windows 返回 invalid），是线程池逻辑线程数与亲和性绑定的单一取数口，以及系统内存可用量查询（`memory_info.hpp`，Windows 经 `GlobalMemoryStatusEx`）。公共 GPU/显存探测能力（`gpu_discovery.hpp`）把 nvidia-smi 定位、CSV 解析与 CIM 回退收敛到一处，并通过 `gpu_usage::probe_failed` 把「探测失败」与「确认无 GPU」分开上报。

## 统一入口

### 头文件

```cpp
#include "runtime/device/device.hpp"
```

### 命名空间

```cpp
namespace runtime::device
```

### 函数

```cpp
// 产出一份完整的设备信息（CPU + GPU 列表 + OS 概况）
device_info query_device();

// 获取缓存后的设备信息（首次调用时采集并缓存，线程安全）
const device_info& cached_device();
```

### 使用示例

```cpp
#include "runtime/device/device.hpp"

auto info = runtime::device::query_device();
// info.cpu.arch / info.cpu.features / info.gpus / info.os_name ...

const auto& cached = runtime::device::cached_device();  // 惰性缓存，不重复采集
```

---

## 通用类型（types.hpp）

### 头文件

```cpp
#include "runtime/device/types.hpp"
```

### 枚举

```cpp
// CPU 指令集架构
enum class cpu_arch {
    unknown = 0, x86_32, x86_64, arm_32, arm_64, riscv_64, wasm, other,
};

// CPU 支持的指令集特性位
enum class cpu_feature : uint32_t {
    sse, sse2, sse3, ssse3, sse4_1, sse4_2, fma, avx, avx2,
    avx512f, avx512vl, avx512bw, avx512dq, avx512_vnni,
    neon, neon_fp16, sve, sve2, dotprod, isa_fp16, bmi1, bmi2, popcnt,
};

// GPU 类别
enum class gpu_kind {
    unknown = 0, integrated, discrete, software, virtualized,
};

// GPU 可用计算/渲染后端（作为能力标志）
enum class gpu_backend : uint32_t {
    none = 0, vulkan, d3d11, d3d12, opengl, metal, opencl,
};
```

### 结构体

```cpp
struct cpu_info {
    cpu_arch arch = cpu_arch::unknown;   // 架构
    std::string vendor;                  // 厂商名（GenuineIntel / AuthenticAMD / ARM / ...）
    std::string brand;                   // 品牌字符串（CPU 型号描述）
    std::size_t hw_threads = 0;          // 硬件线程数（尽力而为）
    std::size_t physical_cores = 0;      // 物理核心数（尽力而为，未知为 0）
    double base_freq_ghz = 0.0;          // 基准频率 GHz（尽力而为，未知为 0）
    std::vector<cpu_feature> features;   // 支持的指令集特性

    bool supports(cpu_feature f) const;  // 是否支持指定特性
    std::string to_string() const;       // 语义化描述，便于日志/调试输出
};

struct gpu_info {
    std::string name;                    // 设备名称
    std::string vendor;                  // 厂商
    gpu_kind kind = gpu_kind::unknown;   // 类别
    gpu_backend backend = gpu_backend::none;  // 探测到的主后端（无探测时为 none）
    std::size_t vram_bytes = 0;          // 显存字节（未知为 0）
    bool has_compute = false;            // 是否具备通用计算能力
    bool available = false;              // 是否实际探测到（未探到为 false）
};

struct device_info {
    cpu_info cpu;                        // CPU 信息
    std::vector<gpu_info> gpus;          // GPU 列表（可能为空）
    std::string os_name;                 // 操作系统名称
    std::string os_version;              // 操作系统版本（尽力而为）

    std::string to_string() const;
};
```

### 使用示例

```cpp
runtime::device::cpu_info ci = runtime::device::CpuProbe::query();
if (ci.supports(runtime::device::cpu_feature::avx2)) {
    // 启用 AVX2 优化路径
}
```

---

## CpuProbe（cpu_info.hpp）

### 头文件

```cpp
#include "runtime/device/cpu_info.hpp"
```

### 类定义

```cpp
class CpuProbe {
public:
    static cpu_info query();             // 采集原始 CPU 信息
    static bool supports(cpu_feature f); // 便捷：是否支持指定特性（内部缓存一次查询结果）
};
```

### 检测方式

- **x86 / x86_64**：通过 CPUID 指令探测（MSVC 用 `<intrin.h>`，GCC/Clang 用 `<cpuid.h>`），特性位涵盖 SSE~SSE4.2、AVX、AVX2、AVX-512（F/VL/BW/DQ/VNNI）等，并对 AVX-512 校验 OS XCR0 位。
- **ARM / AArch64**：编译器预定义宏（`__ARM_NEON`、`__ARM_FEATURE_SVE` 等）+ Linux `/proc/cpuinfo` 运行时特征位（NEON、FP16、SVE、DotProd 等）。
- **其它架构**：尽力而为，仅返回基础信息。
- **物理核心数 / 基准频率 / 硬件线程数**：尽量探测，未知时返回 0。
- **Linux `physical_cores` 解析修复**：旧实现用 `atol(line + 11)` 直接截取 `/proc/cpuinfo` 的 `physical id` / `core id`，遇 `':'` 即停，两者恒为 0，导致 `physical_cores` 恒为 1。现改为按处理器块解析两个字段、统计去重后的 `(physical id, core id)` 组合数（纯函数 `runtime::device::detail::parse_linux_cpuinfo_physical_cores`，可在 Windows 上单测）；字段缺失时返回 0（表示未知，不再是错误的 1）。只修计数，不做 Linux 拓扑。

### 使用示例

```cpp
#include "runtime/device/cpu_info.hpp"

namespace dv = runtime::device;
auto info = dv::CpuProbe::query();
// info.arch == dv::cpu_arch::x86_64
// info.brand 形如 "Intel(R) Core(TM) i7-13700K"
// info.features 含 dv::cpu_feature::avx2 等

bool has_avx512 = dv::CpuProbe::supports(dv::cpu_feature::avx512f);
```

---

## CPU 拓扑查询（cpu_topology.hpp）

### 头文件

```cpp
#include "runtime/device/cpu_topology.hpp"
```

### 说明

提供线程池所需的硬件拓扑「单一取数口」：逻辑处理器 → 物理核 / 处理器组 / NUMA 节点 / 效率等级，以及全机逻辑处理器总数。

- 依赖仅标准库 + Windows SDK，**不依赖 message / runtime 其它模块**（`runtime_device` 不得反向依赖 `runtime`），因此 `thread_pool.hpp` 不包含本头文件，只通过 `default_core_threads()` 间接取数。
- 查询结果**进程内缓存一次**（函数内 `static`），后续调用零开销；失败/非 Windows 不抛异常，返回 `valid=false` 的结构。

### 数据结构

```cpp
namespace runtime::device {

struct cpu_core_info {
    std::uint32_t core_id = 0;              // 物理核编号（核按最小 LP 升序，0 起连续，等于 cores 下标）
    std::uint16_t group = 0;                // 处理器组号（非 Windows 恒为 0）
    std::uint32_t numa_node = 0xFFFFFFFFu;  // 所属 NUMA 节点；未知为 0xFFFFFFFF
    std::uint8_t efficiency_class = 0;      // Windows EfficiencyClass（值越大性能越高）；未知为 0
    std::vector<std::uint32_t> lps;         // 组内逻辑处理器下标（升序，范围 [0,64)）
};

struct cpu_topology {
    bool valid = false;                     // 查询是否成功（非 Windows / 失败 = false）
    std::uint32_t logical_threads = 0;      // 全机逻辑处理器总数（跨组求和）
    std::uint32_t physical_cores = 0;       // 物理核数（= cores.size()）
    std::uint16_t processor_groups = 1;     // 处理器组数
    bool heterogeneous = false;             // 不同 efficiency_class 取值种类 > 1
    std::vector<cpu_core_info> cores;       // 按最小 LP（组内下标）升序
};

cpu_topology query_topology();              // 进程内缓存；失败/非 Windows 返回 valid=false，不抛异常
std::uint32_t logical_thread_count();       // 单源逻辑线程数，保证 > 0

}  // namespace runtime::device
```

### 字段说明

| 字段 | 说明 |
|------|------|
| `valid` | Windows 下查询成功且 `logical_threads > 0`、`physical_cores > 0` 时为 true；非 Windows / API 失败为 false（此时 `cores` 为空，`logical_threads` 仍尽力给出） |
| `logical_threads` | 全机逻辑处理器总数（Windows 为 `GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)` 的跨组求和） |
| `physical_cores` | 物理核数，恒等于 `cores.size()`；16C32T 为 16 |
| `processor_groups` | Windows 处理器组数（`GetActiveProcessorGroupCount`）；非 Windows 恒为 1 |
| `heterogeneous` | `cores[].efficiency_class` 的取值种类 > 1 时为 true（大小核判据）；本机全 0 → false |
| `cores` | 物理核列表，按「最小 LP（组内下标）」升序；16C32T 的 `lps` 形如 `[0,1],[2,3],…,[30,31]` |

`cpu_core_info` 各字段：

| 字段 | 类型 | 说明 |
|------|------|------|
| `core_id` | `uint32_t` | 物理核编号，按最小 LP 升序，0 起连续，等于 `cores` 下标 |
| `group` | `uint16_t` | 处理器组号 |
| `numa_node` | `uint32_t` | 所属 NUMA 节点；未知填 `0xFFFFFFFF` |
| `efficiency_class` | `uint8_t` | Windows `EfficiencyClass`，值越大性能越高；未知/本机为 0 |
| `lps` | `vector<uint32_t>` | 该核在所属组内的 LP 下标（升序，`[0,64)`） |

> `lp` 是**组内下标**，不是全局编号。跨组比较/去重时必须用全局键 `group * 64 + lp`（Windows 处理器组恒 64 LP）。

### 数据来源

| 平台 | 数据来源 |
|------|----------|
| Windows 物理核 | `GetLogicalProcessorInformationEx(RelationProcessorCore)`：每条记录含 `EfficiencyClass` 与组亲和掩码 |
| Windows NUMA | `GetLogicalProcessorInformationEx(RelationNumaNode)`：节点号 + 组亲和掩码 → 映射到每个 LP |
| Windows 逻辑线程 | `GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)`（跨组求和） |
| Windows 处理器组 | `GetActiveProcessorGroupCount()` |
| Linux / macOS | `logical_threads` 回退 `std::thread::hardware_concurrency()`（为 0 时兜底 1）；拓扑 `valid=false`、`cores` 为空，实现留 TODO |

### `logical_thread_count()` 的单源语义

全仓逻辑线程总数只从这里取：

- Windows：`GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)`，包含 >64 LP 的多处理器组，比 `std::thread::hardware_concurrency()` 更准；
- 其它平台 / API 失败：`std::thread::hardware_concurrency()`，为 0 时兜底 1；
- 保证返回值 > 0，可直接作为线程池无参 `init()` 的默认核心线程数与主核心上限。

线程池侧 `runtime::default_core_threads()` 只是对本函数的转发，不另算一份。

### 异构判定

`heterogeneous = (efficiency_class 的取值种类 > 1)`：

- 只要出现两种及以上 `EfficiencyClass` 即判为异构（大小核），线程池整体退化、不绑核；
- 单一取值（含全 0）按均质机处理；
- Win11 24H2+ 部分平台可能统一返回同一值，导致异构漏判——此时按均质机处理，行为安全但不区分大小核；
- 本机（AMD Ryzen 9 9955HX）实测全部为 0，`heterogeneous=false`。

### 处理器组与 NUMA

- Windows 每个处理器组最多 64 LP；`lps` 与位图 `lp` 一律使用组内下标；
- `processor_groups > 1` 时 worker 只在自己组内绑定，跨组负载均衡不做优化；
- NUMA 节点仅记录（`numa_node`），本期不做 NUMA 感知调度；NUMA 映射使用 `RelationNumaNode`（旧式）而非 `RelationNumaNodeEx`，>64 LP / 多 NUMA 节点机上映射可能不完整（本机单节点不受影响）。

### 非 Windows TODO

```cpp
// TODO(Linux)：解析 /sys/devices/system/cpu/cpuN/topology/thread_siblings_list
// TODO(macOS)：sysctlbyname("hw.physicalcpu") 取物理核数
```

非 Windows 分支保留同名接口但返回 `valid=false`、不绑定、线程池走改造前共享队列；本期不实现。

### 使用示例

```cpp
#include "runtime/device/cpu_topology.hpp"

const auto topo = runtime::device::query_topology();
if (topo.valid) {
    // topo.logical_threads / topo.physical_cores / topo.processor_groups
    // topo.cores[i].lps / .numa_node / .efficiency_class
}

const std::uint32_t threads = runtime::device::logical_thread_count();  // 恒 > 0
```

---

## GpuProbe / GpuProbeService（gpu_info.hpp）

### 头文件

```cpp
#include "runtime/device/gpu_info.hpp"
```

### 说明

runtime 层不引入重型 RHI/图形 API 依赖，因此 GPU 探测采用**可插拔**抽象。默认注册 nvidia-smi 探测后端（`NvidiaSmiProbe`，`nvidia_smi_probe.hpp`），通过 `comm::ProcessPipe` 子进程调用系统 `nvidia-smi`，解析 CSV 输出填充 `gpu_info.vram_bytes`（显存 MiB × 1024 × 1024 换算为字节）；不链接 CUDA/NVML 开发库或任何图形 API。当测试机无 NVIDIA GPU、无驱动或 `nvidia-smi` 不在 PATH 时，该后端返回空列表（优雅降级，`available=false`），上层不应视作失败。上层（如 RHI 模块）也可实现并注册自己的 `GpuProbe`，复用统一数据结构与查询入口，避免 runtime 与具体图形后端耦合。

**与 rhi 显存监视器的职责边界（两者共存，不是替换）**：本模块的 `GpuProbe` 面向灵枢资源闸门/非图形场景，提供静态容量（`gpu_info.vram_bytes`）+ 设备清单 + 系统 RAM 可用量（`memory_info.hpp`），**没有 `used_bytes`/`usage_pct` 字段**；rhi 的 `dx12_vram_monitor` / `gl_vram_monitor` / `vk_vram_monitor` 保留上下文绑定（LUID 对齐）的实时水位监控，供 buffer pool 溢出控制使用。`nvidia-smi` 输出不含 LUID，用其替换 rhi 监视器会复现 2026-11-01 绑错适配器事故，故两条链路各守其职。

### 类定义

```cpp
// GPU 探测抽象接口（扩展点）
class GpuProbe {
public:
    virtual ~GpuProbe() = default;
    virtual std::vector<gpu_info> query() const = 0;        // 探测所支持 GPU 的能力列表
    virtual std::string backend_name() const = 0;           // 探测后端名称（如 "d3d12"、"vulkan"、...）
};

// GPU 能力探测的服务入口（管理 probe 注册与统一查询）
class GpuProbeService {
public:
    static mylib::result<void> register_probe(std::string backend_name, GpuProbe* probe);
    static bool unregister_probe(const std::string& backend_name);
    static std::vector<gpu_info> query_all();
    static std::vector<std::string> registered_backends();
};
```

### 方法说明

| 方法 | 说明 |
|------|------|
| `register_probe(name, probe)` | 注册后端探测器；重复注册同名后端返回 `already_exists`（错误 `mylib::result<void>`） |
| `unregister_probe(name)` | 注销指定后端探测器，返回是否注销成功 |
| `query_all()` | 查询所有已注册后端探测到的 GPU 列表；默认含 `nvidia_smi`，无 GPU 时返回空列表属正常降级 |
| `registered_backends()` | 查询当前已注册的探测后端名称（默认含 `nvidia_smi`） |

### 使用示例

```cpp
#include "runtime/device/gpu_info.hpp"

// 上层实现一个探测后端
class MyDx12Probe : public runtime::device::GpuProbe {
public:
    std::vector<runtime::device::gpu_info> query() const override {
        // 调用 DXGI 枚举适配器，填充 gpu_info 列表...
        return {};
    }
    std::string backend_name() const override { return "d3d12"; }
};

// 注册
static MyDx12Probe probe;
runtime::device::GpuProbeService::register_probe("d3d12", &probe);

// 统一查询（默认后端已含 nvidia_smi，无需手动注册）
auto gpus = runtime::device::GpuProbeService::query_all();
```

### 默认 nvidia-smi 后端

默认注册的 `NvidiaSmiProbe`（`nvidia_smi_probe.hpp`）以子进程方式执行：

```
nvidia-smi --query-gpu=name,vendor,memory.total,memory.used,memory.free --format=csv,noheader,nounits
```

逐行解析 CSV：第一列为设备名，第二列为厂商，`memory.total`（MiB）换算为字节后填入 `gpu_info.vram_bytes`。子进程最长等待 3 秒，超时或启动失败即放弃。无 NVIDIA GPU / 无驱动 / `nvidia-smi` 不在 PATH 时返回空列表（优雅降级），调用方不得据此判定失败。

---

## 公共 GPU/显存探测（gpu_discovery.hpp）

### 头文件

```cpp
#include "runtime/device/gpu_discovery.hpp"
```

### 说明

面向资源闸门等非图形场景的 GPU/显存统一取数口：默认链路先定位 nvidia-smi（显式候选目录 → DriverStore 递归搜索 → PATH 兜底）执行 CSV 查询，解析不到设备时回退 CIM Win32_VideoController；定位、nvidia-smi 执行、CIM 执行三段均可通过 `gpu_discovery_io` 注入桩。入口不抛异常，命令腿的失败改由结果结构上报，不再静默归零。

与 `gpu_info.hpp` 的 `GpuProbe` 分工：`GpuProbe` 是可插拔后端注册表（能力画像、设备清单），本节的 `query_gpu_usage` 是「容量 + 利用率 + 失败信号」的单一取数口，供资源闸门判定用；两者共存，不是替换。

### 数据结构

```cpp
struct gpu_usage {
    float utilization_pct = 0.0f;  // 多卡平均利用率
    float vram_used_mib = 0.0f;    // 已用显存合计
    float vram_total_mib = 0.0f;   // 总显存合计
    int device_count = 0;          // 探测到的 GPU 数量
    bool probe_failed = false;     // 探测失败（腿报错），与「确认无 GPU」区分
    std::string probe_error;       // 失败原因，多腿用中文分号连接
};
```

### probe_failed 语义（判定分流的单一依据）

| 情形 | probe_failed | device_count | 上层动作 |
|---|---|---|---|
| nvidia-smi 腿给出设备行 | false | 大于 0 | 按显存判定 |
| 命令非零退出 / 执行器抛异常 / 空输出 / 有输出解析不出设备 | true | 0 | 视作探测失败（fail-closed），不得当作无 GPU |
| 未定位到 nvidia-smi（无 NVIDIA 驱动）且 CIM 正常返回 0 个适配器 | false | 0 | 确认无 GPU，可走 CPU 回退 |

判定规则：`probe_failed = (device_count == 0) 且至少一条腿报错`。`probe_error` 在 `probe_failed` 为 true 时必非空；已探到设备时也可能带部分腿的失败说明，判定一律以 `probe_failed` 为准。

### 命令执行接缝与退出码口径

| 接缝 | 默认实现 | 失败口径 |
|---|---|---|
| `default_gpu_command_runner` | `comm::shell(command, true)` | 非零退出码或空输出上抛 `std::runtime_error`（nvidia-smi 只要有设备必有 CSV 行，空输出即异常） |
| CIM 腿默认执行器（实现在 src/runtime/device/gpu_discovery.cpp 内部） | `comm::shell(command)` | 只把非零退出码判失败；CIM 查询带适配器过滤器，0 行输出是合法的无 GPU 答案 |
| `locate_smi` | `default_smi_locator()` | 未定位返回空串，属正常状态，不记失败 |

`comm::shell` 的退出码口径（本轮加固，见 include/communication/shell.hpp）：非零退出码一律上抛，不再把失败命令记成「执行成功」；日志改在取到退出码之后打印，并带退出码与输出预览。可选参数 `fail_on_empty_output` 打开时，退出码为 0 但标准输出为空也按失败处理。

### 使用示例

```cpp
#include "runtime/device/gpu_discovery.hpp"

const runtime::device::gpu_usage gpu = runtime::device::query_gpu_usage();
if (gpu.probe_failed) {
    // 探测失败：带原因 fail-closed，不要并入「无 GPU」口径
    std::cerr << "GPU 探测失败：" << gpu.probe_error << std::endl;
} else if (gpu.device_count > 0) {
    // gpu.vram_total_mib / gpu.vram_used_mib / gpu.utilization_pct
} else {
    // 确认无 GPU：可走 CPU 回退
}
```

### 验收测试

tests/runtime/test_gpu_discovery.cpp：定位与解析（DriverStore 假 nvidia-smi、CIM 回退、真机 CSV）、失败信号（执行器抛异常、空输出、解析不出、CIM 异常、干净空探测不算失败）、`comm::shell` 非零退出码上抛与空输出开关。

---

## 系统内存可用量查询（memory_info.hpp）

### 头文件

```cpp
#include "runtime/device/memory_info.hpp"
```

### 说明

提供整机物理内存容量与当前可用量的单一取数口。Windows 下由 `GlobalMemoryStatusEx` 实现，失败时返回 `valid=false` 且字节数为 0 的快照；其它平台保留接口但 `valid=false`。不抛异常、不崩溃。

### 数据结构与函数

```cpp
struct memory_usage {
    std::uint64_t total_bytes = 0;      // 物理内存总量（字节）
    std::uint64_t available_bytes = 0;  // 当前可用物理内存（字节）
    bool valid = false;                 // 查询是否成功（失败/不支持为 false）
};

memory_usage query_memory_usage();
```

### 使用示例

```cpp
#include "runtime/device/memory_info.hpp"

auto usage = runtime::device::query_memory_usage();
if (usage.valid) {
    // usage.total_bytes / usage.available_bytes，单位均为字节
}
```

---

## PerformanceMonitor（performance_monitor.hpp）

### 头文件

```cpp
#include "runtime/device/performance_monitor.hpp"
```

### 说明

提供统一的 CPU 侧性能采样能力（帧时间、帧率、均值/最值、CPU 占用估算），基于 `std::chrono` 实现，全平台可用。GPU 侧计时作为预留扩展点，通过注册 `gpu_timer` 回调在后续版本接入具体后端。本类线程安全，可在任意线程调用。

### 类定义

```cpp
class PerformanceMonitor {
public:
    using clock = std::chrono::steady_clock;

    PerformanceMonitor();
    explicit PerformanceMonitor(std::size_t window_size);

    void begin_frame();                       // 记录一帧/采样周期开始
    void end_frame();                         // 记录一帧/采样周期结束，纳入统计
    void add_sample(double milliseconds_ms);  // 手动提交一个耗时样本（毫秒）

    double average_ms() const;                // 当前平均耗时（毫秒）
    double min_ms() const;                    // 最小耗时（毫秒）
    double max_ms() const;                    // 最大耗时（毫秒）
    double fps() const;                       // 平均帧率（基于近一次 end_frame 窗口估算）
    std::size_t sample_count() const;         // 自复位以来的采样次数

    void reset();                             // 重置全部统计数据

    std::size_t window_size() const;          // 滑动窗口样本数（0 = 累计平均）
    void set_window_size(std::size_t window_size);

    // —— 预留扩展点：GPU 计时 ——
    using GpuTimerFn = double (*)();          // GPU 耗时采样回调签名（毫秒）
    bool register_gpu_timer(const char* timer_name, GpuTimerFn fn); // 注册 GPU 计时回调
    double last_gpu_ms() const;               // 最近一次采样 GPU 耗时（毫秒），无回调返回 -1
};
```

### 使用示例

```cpp
#include "runtime/device/performance_monitor.hpp"

runtime::device::PerformanceMonitor mon(60);  // 60 帧滑动窗口

while (running) {
    mon.begin_frame();
    render();       // 渲染一帧
    mon.end_frame();  // 自动计时并纳入统计

    double fps = mon.fps();
    double avg = mon.average_ms();
}
```