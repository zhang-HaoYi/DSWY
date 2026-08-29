// types.hpp - 设备能力检测通用类型定义
//
// 提供跨平台的设备信息描述结构：CPU 架构/特性位、GPU 概况、整机信息。
// 仅依赖 C++17 标准库与 mylib::result，可在任意平台编译。

#pragma once

#include "mylib/result.hpp"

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
    std::string to_string() const;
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
// 整机设备信息（CPU + GPU 列表 + 操作系统概况）
// ==============================================================================

struct device_info {
    cpu_info cpu;                        // CPU 信息
    std::vector<gpu_info> gpus;          // GPU 列表（可能为空）
    std::string os_name;                 // 操作系统名称
    std::string os_version;              // 操作系统版本（尽力而为）

    std::string to_string() const;
};

}  // namespace runtime::device