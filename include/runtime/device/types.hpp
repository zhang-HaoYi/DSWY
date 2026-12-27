// types.hpp - 设备能力检测通用类型定义
//
// 提供跨平台的设备信息描述结构：CPU 架构/特性位、GPU 概况、整机信息。
// 仅依赖 C++17 标准库与 dswy::result，可在任意平台编译。

#pragma once

#include "../../config.hpp"
#include "dswy/result.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace runtime::device {

// ==============================================================================
// 枚举定义
// ==============================================================================

// CPU 指令集架构
enum class cpu_arch {
    unknown = 0,   // 未知
    x86_32,        // 32 位 x86
    x86_64,        // 64 位 x86
    arm_32,        // 32 位 ARM
    arm_64,        // 64 位 ARM (AArch64)
    riscv_64,      // 64 位 RISC-V
    wasm,          // WebAssembly
    other,         // 其它
};

// CPU 支持的指令集特性位
enum class cpu_feature : uint32_t {
    sse        = 0,   // Intel SSE
    sse2       = 1,   // Intel SSE2
    sse3       = 2,   // Intel SSE3
    ssse3      = 3,   // Intel SSSE3
    sse4_1     = 4,   // Intel SSE4.1
    sse4_2     = 5,   // Intel SSE4.2
    fma        = 6,   // FMA3
    avx        = 7,   // Intel AVX
    avx2       = 8,   // Intel AVX2
    avx512f    = 9,   // AVX-512 Foundation
    avx512vl   = 10,  // AVX-512 Vector Length
    avx512bw   = 11,  // AVX-512 Byte/Word
    avx512dq   = 12,  // AVX-512 Double/Quad
    avx512_vnni= 13,  // AVX-512 VNNI
    neon       = 14,  // ARM NEON (SIMD)
    neon_fp16  = 15,  // ARM NEON FP16
    sve        = 16,  // ARM SVE
    sve2       = 17,  // ARM SVE2
    dotprod    = 18,  // ARM Dot Product (SDOT/UDOT)
    isa_fp16   = 19,  // 独立 FP16 指令(16-bit half)
    bmi1       = 20,  // BMI1
    bmi2       = 21,  // BMI2
    popcnt     = 22,  // POPCNT
};

// GPU 类别
enum class gpu_kind {
    unknown    = 0,
    integrated,   // 核显
    discrete,     // 独显
    software,     // 软件渲染
    virtualized,  // 虚拟 GPU（virtual 是 C++ 保留字，此处使用 virtualized）
};

// GPU 可用的计算/渲染后端（作为能力标志）
enum class gpu_backend : uint32_t {
    none     = 0,
    vulkan,     // Vulkan
    d3d11,      // Direct3D 11
    d3d12,      // Direct3D 12
    opengl,     // OpenGL
    metal,      // Metal
    opencl,     // OpenCL
};

// ==============================================================================
// CPU 信息
// ==============================================================================

struct cpu_info {
    cpu_arch arch = cpu_arch::unknown;   // 架构
    std::string vendor;                  // 厂商名 (GenuineIntel / AuthenticAMD / ARM / ...)
    std::string brand;                   // 品牌字符串（CPU 型号描述）
    std::size_t hw_threads = 0;          // 硬件线程数（尽力而为）
    std::size_t physical_cores = 0;      // 物理核心数（尽力而为，未知时为 0）
    double base_freq_ghz = 0.0;          // 基准频率 GHz（尽力而为，未知时为 0）
    std::vector<cpu_feature> features;   // 支持的指令集特性

    // 是否支持指定特性
    bool supports(cpu_feature f) const {
        for (auto cf : features) {
            if (cf == f) return true;
        }
        return false;
    }

    // 语义化描述，便于日志/调试输出
    DSWY_API std::string to_string() const;
};

// ==============================================================================
// GPU 信息
// ==============================================================================

struct gpu_info {
    std::string name;                    // 设备名称
    std::string vendor;                  // 厂商
    gpu_kind kind = gpu_kind::unknown;   // 类别
    gpu_backend backend = gpu_backend::none;  // 探测到的主后端（无探测时为 none）
    std::size_t vram_bytes = 0;          // 显存字节（未知为 0）
    bool has_compute = false;            // 是否具备通用计算能力
    bool available = false;              // 是否实际探测到（未探到为 false）
};

// ==============================================================================
// 静态清单（additive，数据来自 hwinfo 封装层已证实可信字段）
// ==============================================================================

struct DiskInventory {
    bool valid_ = false;                 // 该条记录是否取到可信字段
    std::string vendor_;
    std::string model_;                  // 型号
    std::string serial_number_;
    std::int64_t size_bytes_ = 0;        // 容量（字节）
    std::int64_t free_bytes_ = 0;        // 剩余（字节）
};

struct NetworkInventory {
    bool valid_ = false;
    std::string interface_index_;        // 接口序号
    std::string description_;            // 接口描述
    std::string mac_;                    // MAC 地址
    std::string ip4_;                    // IPv4 地址
    std::string ip6_;                    // IPv6 地址
};

struct MainboardInventory {
    bool valid_ = false;
    std::string vendor_;                 // 厂商
    std::string model_;                  // 型号（hwinfo 的 name 字段）
};

// 电池信息：Windows 下 hwinfo 为桩实现，数据不准确，仅供占位展示。
// data_accurate_ 恒为 false；调用方不得据此做容量或续航判断。
struct BatteryInventoryInaccurate {
    bool valid_ = false;
    bool data_accurate_ = false;         // 恒为 false：数据不准确
    std::string model_;                  // 数据不准确
    std::string vendor_;                 // 数据不准确（桩值）
    std::string serial_number_;          // 数据不准确（桩值）
    std::string technology_;             // 数据不准确（桩值）
    std::uint32_t energy_full_ = 0;      // 数据不准确（桩值恒 1）
    bool charging_ = false;              // 数据不准确（桩值恒 false）
};

struct StaticInventory {
    bool valid_ = false;                 // 至少一个分区取到可信字段
    MainboardInventory mainboard_;
    std::vector<DiskInventory> disks_;
    std::vector<NetworkInventory> networks_;
    std::vector<BatteryInventoryInaccurate> batteries_;  // 数据不准确，仅占位

    bool any_valid() const noexcept {
        if (mainboard_.valid_) return true;
        for (const auto& d : disks_) if (d.valid_) return true;
        for (const auto& n : networks_) if (n.valid_) return true;
        for (const auto& b : batteries_) if (b.valid_) return true;
        return false;
    }
};

// ==============================================================================
// 整机设备信息（CPU + GPU 列表 + 操作系统概况 + 静态清单）
// ==============================================================================

struct device_info {
    cpu_info cpu;                        // CPU 信息
    std::vector<gpu_info> gpus;          // GPU 列表（可能为空）
    std::string os_name;                 // 操作系统名称
    std::string os_version;              // 操作系统版本（尽力而为）

    // additive：新增字段置于末尾，既有四字段的顺序、类型与语义不变
    StaticInventory inventory_;          // 静态清单；非 Windows / 采集失败时全部无效

    DSWY_API std::string to_string() const;
};

// ==============================================================================
// 空位字段填充的纯函数缝（additive，仅标准库，可脱离真机独立单测）
// ==============================================================================

namespace detail {

// 把运行时 API 取得的 OS 版本三元组格式化为 major.minor.build；
// build 为 0 时退化为 major.minor，三元组全 0 返回空串。
// 输入必须来自运行时 API，禁止由编译期宏拼装。
inline std::string format_os_version(unsigned major, unsigned minor, unsigned build) {
    if (major == 0 && minor == 0 && build == 0) return std::string();
    std::string out = std::to_string(major) + "." + std::to_string(minor);
    if (build != 0) out += "." + std::to_string(build);
    return out;
}

// 可信 CPU 时钟 MHz 转 GHz。非正数与越界值一律返回 0（表示未知）。
// 下界 100 MHz 排除 CPUID 不支持 leaf 0x16 时的寄存器残留，
// 上界 10000 MHz（10 GHz）覆盖已知标称基频并挡住垃圾值。
inline double trusted_clock_to_ghz(std::int64_t clock_mhz) {
    if (clock_mhz < 100 || clock_mhz > 10000) return 0.0;
    return static_cast<double>(clock_mhz) / 1000.0;
}

// 从可信来源的 CPU 型号串规整 brand：连续空白压成单个空格并去首尾空白。
// 空串或纯空白返回空串，由调用方回退到 vendor。
inline std::string arm_brand_from_model_name(const std::string& model_name) {
    std::string out;
    out.reserve(model_name.size());
    bool pending_space = false;
    for (char c : model_name) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!out.empty()) pending_space = true;
        } else {
            if (pending_space) {
                out.push_back(' ');
                pending_space = false;
            }
            out.push_back(c);
        }
    }
    return out;
}

// 纯函数缝：把可信来源型号写入 ARM brand，x86 分支不受影响。
// 型号串由调用方注入（Windows 注册表 / Linux cpuinfo），单测无需真机 ARM。
inline void fill_arm_brand(cpu_info& info, const std::string& model_name) {
    if (info.arch != cpu_arch::arm_32 && info.arch != cpu_arch::arm_64) return;
    std::string brand = arm_brand_from_model_name(model_name);
    if (!brand.empty()) info.brand = std::move(brand);
}

}  // namespace detail

}  // namespace runtime::device