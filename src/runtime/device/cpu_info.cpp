// cpu_info.cpp - CPU 能力检测实现
//
// 平台分支：
//   x86 / x86_64 (MSVC / GCC / Clang) —— CPUID 指令
//   ARM / AArch64                        —— 编译器预定义宏 + Linux 运行时特征位
//   其它架构                              —— 返回基础信息

#include "runtime/device/cpu_info.hpp"

#include <thread>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <algorithm>
#include <unordered_set>
#include <cstdint>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#if defined(__APPLE__) || defined(__MACH__)
#include <sys/sysctl.h>
#endif

// ------------------------------------------------------------------------------
// x86 平台：CPUID 相关
// ------------------------------------------------------------------------------
#if defined(_M_X64) || defined(__x86_64__) || defined(_M_IX86) || defined(__i386__)
#define MYLIB_DEVICE_X86 1
#ifdef _MSC_VER
#include <intrin.h>
#include <immintrin.h>
#else
#include <cpuid.h>
#endif
#endif

// ------------------------------------------------------------------------------
// ARM 平台：NEON / SVE / DotProd 特征宏
// ------------------------------------------------------------------------------
#if defined(__aarch64__) || defined(_M_ARM64) || defined(__arm__) || defined(_M_ARM) || defined(__ARM_NEON) || defined(__ARM_NEON__)
#define MYLIB_DEVICE_ARM 1
#endif

namespace runtime::device {

namespace {

// 尽力而为地获取物理核心数（跨平台），失败返回 0
std::size_t detect_physical_cores() {
#if defined(_WIN32)
    DWORD len = 0;
    GetLogicalProcessorInformation(nullptr, &len);
    if (len == 0) return 0;
    std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> buf(len / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
    if (!GetLogicalProcessorInformation(buf.data(), &len)) return 0;
    std::size_t cores = 0;
    for (const auto& slpi : buf) {
        if (slpi.Relationship == RelationProcessorCore) ++cores;
    }
    return cores;
#elif defined(__linux__) || defined(__gnu_linux__)
    // 解析 /proc/cpuinfo，统计唯一的 physical id + core id 组合
    static const char* k_cpuinfo = "/proc/cpuinfo";
    FILE* f = std::fopen(k_cpuinfo, "r");
    if (!f) return 0;
    char line[256];
    long phys_id = -1, core_id = -1;
    std::unordered_set<long long> seen;
    while (std::fgets(line, sizeof(line), f)) {
        if (std::strncmp(line, "physical id", 11) == 0) {
            phys_id = std::atol(line + 11);
        } else if (std::strncmp(line, "core id", 7) == 0) {
            core_id = std::atol(line + 7);
        } else if (line[0] == '\n') {
            if (phys_id >= 0 && core_id >= 0) {
                seen.insert((((long long)phys_id) << 32) | (core_id & 0xffffffffLL));
            }
            phys_id = core_id = -1;
        }
    }
    std::fclose(f);
    return seen.empty() ? 0 : seen.size();
#elif defined(__APPLE__) || defined(__MACH__)
    int count = 0;
    size_t sz = sizeof(count);
    if (sysctlbyname("hw.physicalcpu", &count, &sz, nullptr, 0) == 0 && count > 0)
        return (std::size_t)count;
    return 0;
#else
    return 0;
#endif
}

// 语义化描述一个 cpu_feature
const char* feature_name(cpu_feature f) {
    switch (f) {
        case cpu_feature::sse:         return "SSE";
        case cpu_feature::sse2:        return "SSE2";
        case cpu_feature::sse3:        return "SSE3";
        case cpu_feature::ssse3:       return "SSSE3";
        case cpu_feature::sse4_1:      return "SSE4.1";
        case cpu_feature::sse4_2:      return "SSE4.2";
        case cpu_feature::fma:         return "FMA";
        case cpu_feature::avx:         return "AVX";
        case cpu_feature::avx2:        return "AVX2";
        case cpu_feature::avx512f:     return "AVX-512F";
        case cpu_feature::avx512vl:    return "AVX-512VL";
        case cpu_feature::avx512bw:    return "AVX-512BW";
        case cpu_feature::avx512dq:    return "AVX-512DQ";
        case cpu_feature::avx512_vnni: return "AVX-512VNNI";
        case cpu_feature::neon:        return "NEON";
        case cpu_feature::neon_fp16:   return "NEON-FP16";
        case cpu_feature::sve:         return "SVE";
        case cpu_feature::sve2:        return "SVE2";
        case cpu_feature::dotprod:     return "DOTPROD";
        case cpu_feature::isa_fp16:    return "FP16";
        case cpu_feature::bmi1:        return "BMI1";
        case cpu_feature::bmi2:        return "BMI2";
        case cpu_feature::popcnt:      return "POPCNT";
    }
    return "UNKNOWN";
}

// 判定当前架构
cpu_arch detect_arch() {
#if defined(__x86_64__) || defined(_M_X64)
    return cpu_arch::x86_64;
#elif defined(__i386__) || defined(_M_IX86)
    return cpu_arch::x86_32;
#elif defined(__aarch64__) || defined(_M_ARM64)
    return cpu_arch::arm_64;
#elif defined(__arm__) || defined(_M_ARM)
    return cpu_arch::arm_32;
#elif defined(__riscv) && __riscv_xlen == 64
    return cpu_arch::riscv_64;
#elif defined(__EMSCRIPTEN__)
    return cpu_arch::wasm;
#else
    return cpu_arch::other;
#endif
}

}  // namespace

// ==============================================================================
// CpuProbe 实现
// ==============================================================================

cpu_info CpuProbe::query() {
    cpu_info info;
    info.arch = detect_arch();
    info.hw_threads = std::thread::hardware_concurrency();
    info.physical_cores = detect_physical_cores();

#if defined(MYLIB_DEVICE_X86)
    detect_x86(info);
#elif defined(MYLIB_DEVICE_ARM)
    detect_arm(info);
#endif

    return info;
}

bool CpuProbe::supports(cpu_feature f) {
    static const cpu_info cached = query();
    return cached.supports(f);
}

// ------------------------------------------------------------------------------
// x86 / x86_64 —— CPUID
// ------------------------------------------------------------------------------
#ifdef MYLIB_DEVICE_X86

namespace {
// 封装 CPUID 调用：MSVC / GCC / Clang 三者签名不同，统一为 (leaf, subleaf, out[4])
void cpuid(int leaf, int subleaf, int out[4]) {
#ifdef _MSC_VER
    int regs[4] = {0};
    __cpuidex(regs, leaf, subleaf);
    out[0] = regs[0]; out[1] = regs[1]; out[2] = regs[2]; out[3] = regs[3];
#else
    __cpuid_count(leaf, subleaf, out[0], out[1], out[2], out[3]);
#endif
}

void cpuid_max_leaf(int out[4]) {
#ifdef _MSC_VER
    int regs[4] = {0};
    __cpuid(regs, 0);
    out[0] = regs[0]; out[1] = regs[1]; out[2] = regs[2]; out[3] = regs[3];
#else
    __cpuid(0, out[0], out[1], out[2], out[3]);
#endif
}

// 读取 XCR0（需要 OSXSAVE），用于判断操作系统是否保存 AVX/AVX512 状态
std::uint64_t read_xcr0() {
#ifdef _MSC_VER
    return _xgetbv(0);
#elif defined(__GNUC__) || defined(__clang__)
    std::uint32_t eax, edx;
    __asm__ __volatile__("xgetbv" : "=a"(eax), "=d"(edx) : "c"(0));
    return ((std::uint64_t)edx << 32) | eax;
#else
    return 0;
#endif
}

// 读取某 leaf 的 EDX 位（SSE/SSE2 等）
void detect_leaf1(cpu_info& info, int (&regs)[4]) {
    if (regs[3] & (1u << 25)) info.features.push_back(cpu_feature::sse);
    if (regs[3] & (1u << 26)) info.features.push_back(cpu_feature::sse2);
    // ECX
    const std::uint32_t ecx = (std::uint32_t)regs[2];
    if (ecx & (1u << 0))  info.features.push_back(cpu_feature::sse3);
    if (ecx & (1u << 9))  info.features.push_back(cpu_feature::ssse3);
    if (ecx & (1u << 19)) info.features.push_back(cpu_feature::sse4_1);
    if (ecx & (1u << 20)) info.features.push_back(cpu_feature::sse4_2);
    if (ecx & (1u << 23)) info.features.push_back(cpu_feature::popcnt);
    if (ecx & (1u << 12)) info.features.push_back(cpu_feature::fma);
    info.features.push_back(cpu_feature::avx);  // 占位，稍后按 OS 支持回退
    // 记录是否 OS 支持 AVX/AVX512
    const bool osxsave = (ecx & (1u << 27)) != 0;
    const bool cpu_avx = (ecx & (1u << 28)) != 0;

    if (cpu_avx && osxsave) {
        const std::uint64_t xcr0 = read_xcr0();
        const bool os_ymm = (xcr0 & 0x6u) == 0x6u;       // YMM → AVX 可用
        const bool os_zmm = (xcr0 & 0xe6u) == 0xe6u;     // opmask+ZMM → AVX512 可用
        if (!os_ymm) {
            // 操作系统未启用 AVX，去掉 AVX 及其依赖（FMA 也依赖 YMM）
            info.features.erase(std::remove(info.features.begin(), info.features.end(), cpu_feature::avx),
                                info.features.end());
            info.features.erase(std::remove(info.features.begin(), info.features.end(), cpu_feature::fma),
                                info.features.end());
        } else {
            // 记录 AVX512 是否可用（后续 leaf7 按此过滤）
            // 这里通过局部位标志传递给 leaf7 判断（AVX512 需 os_zmm）
        }
        (void)os_zmm;
    } else if (!cpu_avx || !osxsave) {
        info.features.erase(std::remove(info.features.begin(), info.features.end(), cpu_feature::avx),
                            info.features.end());
        info.features.erase(std::remove(info.features.begin(), info.features.end(), cpu_feature::fma),
                            info.features.end());
    }
}
}  // namespace

void CpuProbe::detect_x86(cpu_info& info) {
    static const int vendor_tags[4] = {0};
    (void)vendor_tags;

    int base[4] = {0};
    cpuid_max_leaf(base);
    const int max_base = base[0];

    // 厂商字符串（leaf 0）
    char vendor[13] = {0};
    std::memcpy(vendor, &base[1], 4);   // EBX
    std::memcpy(vendor + 4, &base[3], 4); // EDX
    std::memcpy(vendor + 8, &base[2], 4); // ECX
    info.vendor.assign(vendor, 12);

    // leaf 1
    if (max_base >= 1) {
        int regs[4] = {0};
        cpuid(1, 0, regs);
        detect_leaf1(info, regs);
    }
    // OS 是否支持 AVX512（计算一次，供 leaf7 过滤）
    bool cpu_has_avx512_os = false;
    {
        int regs[4] = {0};
        if (max_base >= 1) { cpuid(1, 0, regs); }
        const std::uint32_t ecx = (std::uint32_t)regs[2];
        const bool osxsave = (ecx & (1u << 27)) != 0;
        if (osxsave) {
            const std::uint64_t xcr0 = read_xcr0();
            cpu_has_avx512_os = (xcr0 & 0xe6u) == 0xe6u;
        }
    }

    // leaf 7 / subleaf 0（BMI、AVX2、AVX-512）
    if (max_base >= 7) {
        int r[4] = {0};
        cpuid(7, 0, r);
        const std::uint32_t ebx = (std::uint32_t)r[1];
        const std::uint32_t ecx = (std::uint32_t)r[2];
        if (ebx & (1u << 3))  info.features.push_back(cpu_feature::bmi1);
        if (ebx & (1u << 8))  info.features.push_back(cpu_feature::bmi2);
        if (ebx & (1u << 5))  {
            // AVX2 需要 OS 支持 YMM
            if (info.supports(cpu_feature::avx)) info.features.push_back(cpu_feature::avx2);
        }
        // AVX-512 统一要求 CPU 位 + OS 位
        const bool cpu512f    = (ebx & (1u << 16)) != 0;
        const bool cpu512dq   = (ebx & (1u << 17)) != 0;
        const bool cpu512bw   = (ebx & (1u << 30)) != 0;
        const bool cpu512vl   = (ebx & (1u << 31)) != 0;
        const bool cpu512vnni = (ecx & (1u << 11)) != 0;
        if (cpu512f    && cpu_has_avx512_os) info.features.push_back(cpu_feature::avx512f);
        if (cpu512dq   && cpu_has_avx512_os) info.features.push_back(cpu_feature::avx512dq);
        if (cpu512bw   && cpu_has_avx512_os) info.features.push_back(cpu_feature::avx512bw);
        if (cpu512vl   && cpu_has_avx512_os) info.features.push_back(cpu_feature::avx512vl);
        if (cpu512vnni && cpu_has_avx512_os) info.features.push_back(cpu_feature::avx512_vnni);
    }

    // 品牌字符串（0x80000002..0x80000004）
    int ext[4] = {0};
    cpuid(0x80000000, 0, ext);
    const int max_ext = ext[0];
    if (max_ext >= 0x80000004) {
        char brand[49] = {0};
        for (int leaf = 0x80000002; leaf <= 0x80000004; ++leaf) {
            int r0[4] = {0};
            cpuid(leaf, 0, r0);
            std::memcpy(brand + (leaf - 0x80000002) * 16, r0, 16);
        }
        std::string tmp = brand;
        // 去除首尾空白
        std::size_t b = tmp.find_first_not_of(" \t");
        if (b != std::string::npos) tmp = tmp.substr(b);
        std::size_t e = tmp.find_last_not_of(" \t");
        if (e != std::string::npos) tmp = tmp.substr(0, e + 1);
        info.brand = tmp;
    }
}
#endif  // MYLIB_DEVICE_X86

// ------------------------------------------------------------------------------
// ARM / AArch64
// ------------------------------------------------------------------------------
#ifdef MYLIB_DEVICE_ARM

void CpuProbe::detect_arm(cpu_info& info) {
    std::vector<cpu_feature> feats;

    // 编译时特征（尽力而为，作为基础）
#if defined(__ARM_NEON) || defined(__ARM_NEON__) || defined(__aarch64__)
    feats.push_back(cpu_feature::neon);
#endif
#if defined(__ARM_FEATURE_FP16_VECTOR_ARITHMETIC) || defined(__ARM_NEON_FP16)
    feats.push_back(cpu_feature::neon_fp16);
#endif
#if defined(__ARM_FEATURE_DOTPROD)
    feats.push_back(cpu_feature::dotprod);
#endif
#if defined(__ARM_FEATURE_SVE)
    feats.push_back(cpu_feature::sve);
#endif
#if defined(__ARM_FEATURE_SVE2)
    feats.push_back(cpu_feature::sve2);
#endif

    // Linux 运行时特征位（/proc/cpuinfo 的 Features 行）
#if defined(__linux__) || defined(__gnu_linux__)
    {
        static const char* k_cpuinfo = "/proc/cpuinfo";
        std::FILE* f = std::fopen(k_cpuinfo, "r");
        if (f) {
            char line[512];
            while (std::fgets(line, sizeof(line), f)) {
                if (std::strncmp(line, "Features", 8) != 0) continue;
                auto add = [&](const char* tok, cpu_feature f_) {
                    if (std::strstr(line, tok)) {
                        for (auto& ex : feats) if (ex == f_) return;
                        feats.push_back(f_);
                    }
                };
                add("asimd",  cpu_feature::neon);
                add("sve",    cpu_feature::sve);
                add("sve2",   cpu_feature::sve2);
                add("asimddp",cpu_feature::dotprod);
                add("asimdhp",cpu_feature::isa_fp16);
                break;
            }
            std::fclose(f);
        }
    }
#endif

    info.vendor = "ARM";
#ifdef __APPLE__
    info.vendor = "Apple";
#endif
    info.features = std::move(feats);
}
#endif  // MYLIB_DEVICE_ARM

// cpu_info 语义化描述
std::string cpu_info::to_string() const {
    std::string out = "CPU: ";
    if (!brand.empty()) {
        out += brand;
    } else {
        out += (vendor.empty() ? "Unknown" : vendor);
    }
    out += " [" + std::to_string(hw_threads) + " 线程";
    if (physical_cores > 0) out += ", " + std::to_string(physical_cores) + " 物理核";
    if (base_freq_ghz > 0.0) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), ", %.2f GHz", base_freq_ghz);
        out += buf;
    }
    out += "]\n  特性:";
    if (features.empty()) {
        out += " (未检出)";
    } else {
        for (auto f : features) {
            out += " ";
            out += feature_name(f);
        }
    }
    return out;
}

}  // namespace runtime::device