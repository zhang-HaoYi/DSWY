# 设备能力检测 API 字典

设备能力检测子模块（`runtime/device`，编译目标 `mylib_runtime_device`）用于跨平台获取 CPU / GPU 能力画像与性能监视参数。CPU 检测依赖 CPUID 与系统运行时特征，GPU 采用可插拔探测抽象（默认无后端不探测，不依赖 RHI），性能监视基于 `std::chrono` 全平台可用。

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

## GpuProbe / GpuProbeService（gpu_info.hpp）

### 头文件

```cpp
#include "runtime/device/gpu_info.hpp"
```

### 说明

runtime 层不引入重型 RHI/图形 API 依赖，因此 GPU 探测采用**可插拔**抽象。默认无任何探测后端，`query_all()` 返回空列表（`available=false`）。上层（如 RHI 模块）可实现并注册一个 `GpuProbe`，复用统一数据结构与查询入口，避免 runtime 与具体图形后端耦合。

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
| `query_all()` | 查询所有已注册后端探测到的 GPU 列表（合并去重） |
| `registered_backends()` | 查询当前已注册的探测后端名称 |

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

// 统一查询
auto gpus = runtime::device::GpuProbeService::query_all();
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