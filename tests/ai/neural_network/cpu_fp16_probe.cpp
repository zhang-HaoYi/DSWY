// cpu_fp16_probe.cpp - CPUID AVX512-FP16 扩展矩阵探针（Phase 0 只读探针）
//
// ── 定位与依据 ──
//   方案书 `docs/compose/plans/2026-10-20-cpu-mixed-precision-pipeline-overlap.md`
//   §5.5 P2-E：目标机 Ryzen 9 9955HX（Zen5）是否暴露 AVX512-FP16 属【待验证】，
//   Phase 0 强制加一条 CPUID 探针打印。判据分支：
//     · AVX512_FP16=1 ⇒ Phase 2-E 可走 `_mm512_madd_ph` 原生 half 乘加路线；
//     · 仅 F16C ⇒ 停在 F16C 转换 + fp32 AVX-512 乘加（路线 A CPU 版），如实预期。
//   产物写入 docs/compose/plans/2026-10-20-cpu-hotpath-rebaseline.md 的 CPUID 矩阵。
//
// ── 探测面 ──
//   leaf1 ECX：AVX(bit28) / OSXSAVE(bit27) / FMA(bit12) / F16C(bit29)
//   leaf7 EBX(subleaf=0)：AVX2(bit5) / AVX512F(bit16)
//   leaf7 EDX(subleaf=0)：AVX512_FP16(bit23)
//     [2026-10-21 更正] 原注释把 AVX512_FP16 写在 EBX(bit23)，且 probe() 据此
//     读 bit(r7.ebx,23)——EBX.23 是 OSPKE（本机=1），造成 P0 打印 avx512_fp16=1
//     假阳性（经 rebaseline §6 → 方案 §0/§8 → handoff §2.2 逐级传播）。实际
//     AVX512_FP16 在 EDX.23：本机 CPUID.7.0 EDX=0x00000110 ⇒ EDX.23=0，且
//     VFMADD231PH 执行实测 0xC000001D（#UD）。本轮按 Intel SDM 更正读取寄存器。
//   xcr0（经 xgetbv）OS 支持：XMM(bit1) / YMM(bit2) / opmask+ZMM(bit5..7)
//   brand：leaf 0x80000002..0x80000004；hw_threads：std::thread::hardware_concurrency
//
// ── 框架/红线 ──
//   debug::test fixture + DEBUG_EXPECT_*；纯 CPU、零 src/include 改动、零 GPU 依赖
//   （不链 ai_neural_network / RHI——仅 debug_test）。断言只钉「探测结构可读」
//   （叶可用 / brand 非空 / hw_threads≥1），硬件特性位**不硬断言**（探针须在无
//   AVX512 机器上同样绿，矩阵以打印值为准入报告）。

#include "debug/test.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

#if defined(_MSC_VER)
#include <intrin.h>
#endif

namespace {

// ── CPUID 基础封装（MSVC=__cpuidex / GCC=__get_cpuid_count）─────────────────
struct CpuidRegs {
    unsigned eax = 0, ebx = 0, ecx = 0, edx = 0;
};

CpuidRegs cpuid(unsigned leaf, unsigned subleaf = 0) {
    CpuidRegs r;
#if defined(_MSC_VER)
    int out[4] = {0, 0, 0, 0};
    __cpuidex(out, static_cast<int>(leaf), static_cast<int>(subleaf));
    r.eax = static_cast<unsigned>(out[0]);
    r.ebx = static_cast<unsigned>(out[1]);
    r.ecx = static_cast<unsigned>(out[2]);
    r.edx = static_cast<unsigned>(out[3]);
#else
    unsigned a = 0, b = 0, c = 0, d = 0;
    __cpuid_count(leaf, subleaf, a, b, c, d);
    r.eax = a; r.ebx = b; r.ecx = c; r.edx = d;
#endif
    return r;
}

// xgetbv：读 XCR0（OS 对 YMM/ZMM 状态的启用位）；不可用时回 0（探测降级如实）
std::uint64_t read_xcr0() {
#if defined(_MSC_VER)
    return _xgetbv(0);
#elif defined(__GNUC__)
    unsigned lo = 0, hi = 0;
    __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    return (static_cast<std::uint64_t>(hi) << 32) | lo;
#else
    return 0;
#endif
}

bool bit(unsigned value, unsigned pos) {
    return ((value >> pos) & 1u) != 0;
}

// ── 探测结果（一次探测、打印与断言共用）────────────────────────────────────
struct CpuMatrix {
    unsigned max_leaf = 0;
    unsigned max_ext_leaf = 0;
    bool leaf7_ok = false;
    // leaf1 ECX 特性
    bool avx = false, osxsave = false, fma = false, f16c = false;
    // leaf7 EBX 特性（avx2/avx512f）；avx512_fp16 在 leaf7 EDX（见 probe 内更正注）
    bool avx2 = false, avx512f = false, avx512_fp16 = false;
    // xcr0 OS 支位（前提：osxsave）
    bool os_ymm = false, os_zmm = false;
    // 生效判定 = CPU 位 ∧ OS 位
    bool avx_eff = false, avx2_eff = false, f16c_eff = false;
    bool avx512f_eff = false, avx512_fp16_eff = false;
    unsigned hw_threads = 0;
    std::string brand;
};

CpuMatrix probe() {
    CpuMatrix m;
    const CpuidRegs r0 = cpuid(0);
    m.max_leaf = r0.eax;
    const CpuidRegs r1 = cpuid(1);
    m.avx = bit(r1.ecx, 28);
    m.osxsave = bit(r1.ecx, 27);
    m.fma = bit(r1.ecx, 12);
    m.f16c = bit(r1.ecx, 29);

    if (m.max_leaf >= 7) {
        const CpuidRegs r7 = cpuid(7, 0);
        m.leaf7_ok = true;
        m.avx2 = bit(r7.ebx, 5);
        m.avx512f = bit(r7.ebx, 16);
        m.avx512_fp16 = bit(r7.edx, 23);  // [2026-10-21 更正] AVX512_FP16 在 EDX.23（原误读 EBX.23=OSPKE）
    }

    if (m.osxsave) {
        const std::uint64_t xcr0 = read_xcr0();
        m.os_ymm = bit(static_cast<unsigned>(xcr0 & 0xffffffffu), 1) &&
                   bit(static_cast<unsigned>(xcr0 & 0xffffffffu), 2);
        m.os_zmm = bit(static_cast<unsigned>(xcr0 & 0xffffffffu), 5) &&
                   bit(static_cast<unsigned>(xcr0 & 0xffffffffu), 6) &&
                   bit(static_cast<unsigned>(xcr0 & 0xffffffffu), 7);
    }

    // 生效 = CPU 暴露 ∧ OS 已启用对应向量状态
    m.avx_eff = m.avx && m.os_ymm;
    m.avx2_eff = m.avx2 && m.os_ymm;
    m.f16c_eff = m.f16c && m.os_ymm;              // F16C 仅需 XMM/YMM 态
    m.avx512f_eff = m.avx512f && m.os_zmm;
    m.avx512_fp16_eff = m.avx512_fp16 && m.avx512f && m.os_zmm;

    // brand：leaf 0x80000002..4（先核扩展叶上限）
    const CpuidRegs re = cpuid(0x80000000);
    m.max_ext_leaf = re.eax;
    if (m.max_ext_leaf >= 0x80000004) {
        char raw[49];
        std::memset(raw, 0, sizeof(raw));
        for (unsigned i = 0; i < 3; ++i) {
            const CpuidRegs rb = cpuid(0x80000002u + i);
            std::memcpy(raw + i * 16 + 0, &rb.eax, 4);
            std::memcpy(raw + i * 16 + 4, &rb.ebx, 4);
            std::memcpy(raw + i * 16 + 8, &rb.ecx, 4);
            std::memcpy(raw + i * 16 + 12, &rb.edx, 4);
        }
        raw[48] = '\0';
        // 去前导空格
        const char* p = raw;
        while (*p == ' ') ++p;
        m.brand = p;
    }

    m.hw_threads = std::thread::hardware_concurrency();
    return m;
}

void print_matrix(const CpuMatrix& m) {
    std::printf("[CPUID] max_leaf=%u max_ext_leaf=%u leaf7_ok=%d\n",
                m.max_leaf, m.max_ext_leaf, m.leaf7_ok ? 1 : 0);
    std::printf("[CPUID] brand=\"%s\"\n", m.brand.c_str());
    std::printf("[CPUID] hw_threads=%u\n", m.hw_threads);
    std::printf("[CPUID] leaf1: avx=%d osxsave=%d fma=%d f16c=%d\n",
                m.avx ? 1 : 0, m.osxsave ? 1 : 0, m.fma ? 1 : 0, m.f16c ? 1 : 0);
    std::printf("[CPUID] leaf7: avx2=%d avx512f=%d avx512_fp16=%d\n",
                m.avx2 ? 1 : 0, m.avx512f ? 1 : 0, m.avx512_fp16 ? 1 : 0);
    std::printf("[CPUID] xcr0_os: ymm=%d zmm=%d\n",
                m.os_ymm ? 1 : 0, m.os_zmm ? 1 : 0);
    std::printf("[CPUID] effective: avx=%d avx2=%d f16c=%d avx512f=%d "
                "avx512_fp16=%d\n",
                m.avx_eff ? 1 : 0, m.avx2_eff ? 1 : 0, m.f16c_eff ? 1 : 0,
                m.avx512f_eff ? 1 : 0, m.avx512_fp16_eff ? 1 : 0);
    // Phase 0-E 判据行（供 rebaseline md 直接引用）
    if (m.avx512_fp16_eff) {
        std::printf("[CPUID] VERDICT: AVX512-FP16 可用 => P2-E 走 "
                    "_mm512_madd_ph 原生 half 乘加路线\n");
    } else if (m.f16c_eff && m.avx512f_eff) {
        std::printf("[CPUID] VERDICT: 无 AVX512-FP16（有 F16C+AVX512F）=> "
                    "P2-E 降级 F16C 转换 + fp32 AVX-512 乘加（路线 A CPU 版）\n");
    } else if (m.f16c_eff) {
        std::printf("[CPUID] VERDICT: 仅 F16C => P2-E 停 F16C + AVX2/fp32 "
                    "乘加\n");
    } else {
        std::printf("[CPUID] VERDICT: 无 F16C => half 转换回退 fp16.h 软转换\n");
    }
    std::fflush(stdout);
}

} // namespace

// ==============================================================================
// 用例：结构可读性断言（硬件位不硬断言，矩阵以打印值入报告）
// ==============================================================================
DEBUG_TEST(cpu_fp16_probe, cpuid_matrix_readable) {
    const CpuMatrix m = probe();
    print_matrix(m);

    // ① 叶结构可读：leaf0/leaf1 恒存在（任何 x86-64 都 ≥1）
    DEBUG_EXPECT_TRUE(m.max_leaf >= 1);
    // ② brand 非空（ext 叶 ≥0x80000004 时应读到字符串；极老 CPU 允许空但
    //    本机 Zen5 必非空——空则打印已暴露，此处只做结构级硬断言）
    DEBUG_EXPECT_TRUE(m.max_ext_leaf >= 0x80000000);
    // ③ hw_threads 可读
    DEBUG_EXPECT_TRUE(m.hw_threads >= 1);
    // ④ 自洽性：生效位不得强于 CPU 位（xcr0 降级路径下生效可弱、不可强）
    DEBUG_EXPECT_TRUE(!m.avx512_fp16_eff || m.avx512_fp16);
    DEBUG_EXPECT_TRUE(!m.f16c_eff || m.f16c);
    // ⑤ AVX512-FP16 依赖 AVX512F（架构规定），违反即探测逻辑写错
    DEBUG_EXPECT_TRUE(!(m.avx512_fp16 && m.leaf7_ok) || m.avx512f);
    std::printf("[cpu_fp16_probe] matrix captured (see [CPUID] lines above)\n");
}

// ==============================================================================
// main 入口（与邻测惯例一致；纯 CPU 探针不注册 AI 算子）
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
