// cpu_info.hpp - CPU 能力检测接口
//
// 跨平台 CPU 架构 / 指令集特性位检测：
//   - x86 / x86_64：通过 CPUID 指令探测（MSVC 用 <intrin.h>，GCC/Clang 用 <cpuid.h>）
//   - ARM / AArch64：编译器预定义宏 + 运行时特征位（Linux /proc/cpuinfo、getauxval；macOS/iOS 用 cdefs 宏）
//   - 其它架构：尽力而为，返回基础信息
// 全部通过标准库实现，无第三方依赖。

#pragma once

#include "../../config.hpp"

#include "runtime/device/types.hpp"

namespace runtime::device {

// CPU 能力探测
class DSWY_API CpuProbe {
public:
    // 采集原始 CPU 信息
    static cpu_info query();

    // 便捷：是否支持指定特性（内部缓存一次查询结果）
    static bool supports(cpu_feature f);

private:
    // x86 通过 CPUID 指令填充特性位，仅 x86 平台编译
    static void detect_x86(cpu_info& info);
    // ARM/AArch64 通过编译器宏 + 运行时特征填充特性位
    static void detect_arm(cpu_info& info);
};

}  // namespace runtime::device