// fp16.h - IEEE 754 binary16 半精度转换工具（AI / CV 模块共享单源）
//
// 单源约定（ρ² 单源同款教训，core/ciou_geometry.h:7-10）：
// 本头承载全仓唯一的 float↔half CPU 侧转换实现，AI 模块（fp16/fp32 混合精度，
// 方案 docs/compose/plans/2026-10-11-fp16-fp32-mixed-precision.md §8.3）与
// CV 模块（光流链 rg16f 化的 CPU 边界配对转换）共用同一份——
// **禁止在任何其他位置复制第二份实现**。
//
// 出处：数学逐 token 抽自 src/CV/gpu/gpu_backend.cpp 原 R2 半精度转换工具
// （float_to_half_bits / half_bits_to_float，含 denormal/inf/NaN 处理与
// R2 修复轮历史——denormal 分支移位数修正），搬运过程零重写。
//
// P0 修复轮（2026-10-11，由本仓新层①门禁 test_fp16_convert 查获）：
// 正常分支（e>0）尾数进位 man 1023→1024 时原用 `|` 拼接，e 为奇数会丢失
// 跨入指数位的进位（结果小一半）——改 `+`（详见函数内注释）。除该
// 此前错误的进位边界外，其余全部输入位级行为不变；CV 光流链经单源
// 自动获得同一修复（仅影响「2^k 正下方、RNE 应进位到 2^k」的既有错值场景）。
//
// 精度说明（沿用 CV 侧原注释）：半精度尾数 10 bit；RNE（round-to-nearest-even）
// 舍入。光流值域 ±128px 远离 half 溢出边界（65504）；±0.5 亚像素修正的量化
// 步长约 0.0005px（2^-11），位移误差 < 0.01px，质量可接受。
//
// 舍入模式：RNE——与 GLSL packHalf2x16 / HLSL f32tof16 内建的转换语义同构，
// CPU 打包结果可与 GPU 侧 packed 存储逐位对拍（方案 §9.2① 层门禁）。
//
// 全部 inline：header-only，任意 TU include 即用，无链接依赖。

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

// ── P2-D（2026-10-21）：可选 F16C 快速路径 ──
// 转换语义仍以本头标量 RNE 实现为**单源权威**；F16C 仅是同一语义的向量化
// 加速候选，且必须经 test_fp16_f16c 与标量实现**位级对拍**（含 NaN/inf/
// denormal/舍入边界样本，见方案 §9.2① 与 R8）。MSVC 上以 /arch:AVX2 门控
// （F16C 随 AVX2 启用，CPUID leaf1 ECX bit29 另校验）；未启用时一律走标量。
#if defined(_MSC_VER) && defined(__AVX2__)
#include <immintrin.h>
#define MYLIB_FP16_HAS_F16C 1
#else
#define MYLIB_FP16_HAS_F16C 0
#endif

// ── P2-D 补全（2026-10-21 实现轮）：cvtps_ph 舍入立即数兜底 ──
// _mm256_cvtps_ph/_mm256_cvtph_ps 的 RNE 舍入常量 _MM_F_ROUND_TO_NEAREST_INT
// 在部分 MSVC/immintrin 组合下未定义（本机 VS2026 /arch:AVX2 即报 C2065），
// 致 F16C 路径无法编译。其硬件语义恒为 0x00（vcvtps2ph imm8[1:0]=00 = round
// to nearest even，且不依赖 MXCSR 当前方向，比 _MM_F_ROUND_CUR_DIRECTION 更稳），
// 与本头标量 RNE 单源一致 ⇒ 缺失时兜底定义为 0x00。
#if MYLIB_FP16_HAS_F16C && !defined(_MM_F_ROUND_TO_NEAREST_INT)
#define _MM_F_ROUND_TO_NEAREST_INT 0x00
#endif

namespace AI::neural_network::core {

// ─────────────────────────────────────────────────────────────────────────────
// 标量转换
// ─────────────────────────────────────────────────────────────────────────────

// float → IEEE 754 binary16（uint16 位型，RNE 舍入，含 denormal/inf/nan）
inline uint16_t float_to_half_bits(float value) {
    uint32_t x;
    std::memcpy(&x, &value, sizeof(x));
    const uint32_t sign = (x >> 16) & 0x8000u;
    const uint32_t exp32 = (x >> 23) & 0xFFu;
    const uint32_t man32 = x & 0x7FFFFFu;
    uint32_t h;
    if (exp32 == 0xFFu) {
        // inf → 0x7C00；nan → quiet nan 0x7E00（光流值域不会触达，防御性保留）
        h = 0x7C00u | ((man32 != 0u) ? 0x0200u : 0u);
    } else {
        const int32_t e = static_cast<int32_t>(exp32) - 127 + 15;
        if (e >= 31) {
            h = 0x7C00u; // 溢出 → inf
        } else if (e > 0) {
            // 规格数：RNE（舍入位 + 偶数规则），进位溢出到指数截断后为 inf，可接受
            // 【P0 修复·既有潜伏缺陷】原实现尾数进位用 `|`：man 由 1023 进位到
            // 1024（=2^10，跨入指数位）且 e 为奇数（bit10 已置位）时，进位被 OR
            // 吞掉 ⇒ 结果比正确值小一半（如 (2-2^-23) 应进位到 2.0 却得 1.0）。
            // 改 `+`：man<1024 时与 `|` 逐位等价（位域不相交），man==1024 时正确
            // 进位；e=30 进位到 inf（0x7C00）语义不变。由 test_fp16_convert 层①
            // 门禁（denormal/RNE/round-trip 三组）查获并钉死。
            uint32_t man = man32 >> 13;
            const uint32_t rest = man32 & 0x1FFFu;
            if (rest > 0x1000u || (rest == 0x1000u && (man & 1u) != 0u)) ++man;
            h = (static_cast<uint32_t>(e) << 10) + man;
        } else if (e >= -10) {
            // 半精度 denormal（R2 修复轮）：值 = full × 2^(E-23)（full = 隐含 1
            // 补回的 24bit 尾数，E = e-15），目标 man10 = 值 / 2^-24
            // = full >> (14 - e)，RNE 舍入；
            // 本分支域 e ∈ [-10, 0] 保证 shift = 14-e ∈ [14, 24] < 32，无移位 UB；
            // 下溢（e < -10，值 < 2^-25）在 else 分支返回 ±0；
            // 进位边界：e=0（值域 [2^-15, 2^-14)）时商最大 1023，RNE 进位得
            // 1024 = 0x0400——恰为最小规格化数位型（指数 1、尾数 0），自然连续
            // 无需特判，不会溢回 0x0000（dm 以 uint32 参与进位后才截断位型）
            const int32_t shift_signed = 14 - e;
            if (shift_signed <= 0 || shift_signed >= 32) {
                h = 0u; // 防御：本分支域不可达，保守返回 ±0
            } else {
                const uint32_t shift = static_cast<uint32_t>(shift_signed);
                const uint32_t full = man32 | 0x800000u;
                const uint32_t man = full >> shift;
                const uint32_t rest = full & ((1u << shift) - 1u);
                const uint32_t half = 1u << (shift - 1u);
                uint32_t dm = man;
                if (rest > half || (rest == half && (man & 1u) != 0u)) ++dm;
                h = dm; // dm ≤ 1024：进位到 0x0400 即最小规格化数，位型正确
            }
        } else {
            h = 0u; // 下溢 → ±0
        }
    }
    return static_cast<uint16_t>(sign | h);
}

// IEEE 754 binary16（uint16 位型）→ float（含 denormal 规格化/inf/nan）
inline float half_bits_to_float(uint16_t h) {
    const uint32_t sign = (static_cast<uint32_t>(h) & 0x8000u) << 16;
    const uint32_t exp = (static_cast<uint32_t>(h) >> 10) & 0x1Fu;
    const uint32_t man = static_cast<uint32_t>(h) & 0x03FFu;
    uint32_t bits;
    if (exp == 0u) {
        if (man == 0u) {
            bits = sign; // ±0
        } else {
            // denormal 规格化：左移至隐含 1（bit10）浮出，指数 = e + 114
            int32_t e = -1;
            uint32_t m = man;
            while ((m & 0x0400u) == 0u) { m <<= 1; --e; }
            bits = sign | (static_cast<uint32_t>(e + 114) << 23) |
                   ((m & 0x03FFu) << 13);
        }
    } else if (exp == 31u) {
        bits = sign | 0x7F800000u | (man << 13); // inf/nan
    } else {
        bits = sign | ((exp - 15u + 127u) << 23) | (man << 13);
    }
    float out;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

// ─────────────────────────────────────────────────────────────────────────────
// packed 打包/解包（2×half ↔ uint32）
//
// 布局与方案 §8.1 一致：元素 i → word i/2、半字分量 i&1——
// 低位半字 = 偶数元素、高位半字 = 奇数元素（GLSL packHalf2x16 /
// HLSL f32tof16(a)|(f32tof16(b)<<16) 同构）。
// 奇数长度末字高半字半空（补 +0），全部手工索引、无对齐假设
// （不依赖指针强转，规避奇数长度下的未对齐访问）。
// ─────────────────────────────────────────────────────────────────────────────

// 字级打包：两个 float → 一个 uint32（even → 低 16 位，odd → 高 16 位）
inline uint32_t pack_half2x16(float even_val, float odd_val) {
    return static_cast<uint32_t>(float_to_half_bits(even_val)) |
           (static_cast<uint32_t>(float_to_half_bits(odd_val)) << 16);
}

// 字级解包：一个 uint32 → 两个 float（低 16 位 → even，高 16 位 → odd）
inline void unpack_half2x16(uint32_t word, float& even_out, float& odd_out) {
    even_out = half_bits_to_float(static_cast<uint16_t>(word & 0xFFFFu));
    odd_out  = half_bits_to_float(static_cast<uint16_t>((word >> 16) & 0xFFFFu));
}

// 数组级打包：count 个 float → (count+1)/2 个 uint32。
// 奇数长度时末字高半字补 +0（半空字）；dst 至少预留 (count+1)/2 个 word。
inline void pack_half2x16(const float* src, size_t count, uint32_t* dst) {
    const size_t words = (count + 1) / 2;
    for (size_t w = 0; w < words; ++w) {
        const size_t i = w * 2;
        const float even_val = src[i];
        // 奇数长度末尾：i+1 越界 → 高半字补 +0.0（half 位型 0x0000）
        const float odd_val = (i + 1 < count) ? src[i + 1] : 0.0f;
        dst[w] = pack_half2x16(even_val, odd_val);
    }
}

// 数组级解包：count 个元素（(count+1)/2 个 word）→ count 个 float。
// 仅读 count 覆盖到的半字、仅写 dst[0..count)，奇偶索引安全无越界。
inline void unpack_half2x16(const uint32_t* src, size_t count, float* dst) {
    for (size_t i = 0; i < count; ++i) {
        const uint32_t word = src[i / 2];
        const uint32_t shift = (i % 2) * 16u; // 偶→低半字，奇→高半字
        dst[i] = half_bits_to_float(
            static_cast<uint16_t>((word >> shift) & 0xFFFFu));
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// P2-D（2026-10-21）：F16C 数组级 pack/unpack（可选加速，语义=上方标量单源）
//
// 契约：本组函数与标量 pack_half2x16 / unpack_half2x16 **位级一致**
// （含 RNE 舍入、denormal、inf/NaN——`_MM_F_ROUND_TO_NEAREST_INT` 即 RNE，
// 由 MXCSR 决定且编译器不得假设其被改写）。不一致即弃用 F16C（R8：
// 正确性优先），对拍由 tests/ai/neural_network/test_fp16_f16c.cpp 钉死。
// 布局与标量版同：偶→低半字、奇→高半字；奇数长度末字高半字补 +0。
// MYLIB_FP16_HAS_F16C==0（非 MSVC 或未开 /arch:AVX2）⇒ 退回标量实现，
// 调用点无需分支。
// ─────────────────────────────────────────────────────────────────────────────

#if MYLIB_FP16_HAS_F16C
inline void pack_half2x16_f16c(const float* src, size_t count, uint32_t* dst) {
    size_t i = 0;
    const size_t vec_end = count & ~size_t{7};   // 8 元素/轮（8×f32 → 8×u16 → 2×u32）
    for (; i < vec_end; i += 8) {
        const __m256 v = _mm256_loadu_ps(src + i);
        const __m128i h = _mm256_cvtps_ph(v, _MM_F_ROUND_TO_NEAREST_INT);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i / 2), h);
    }
    for (; i + 1 < count; i += 2) {              // 余量逐对标量（与字级版同式）
        dst[i / 2] = pack_half2x16(src[i], src[i + 1]);
    }
    if (i < count) {                              // 奇数末元素：高半字补 +0
        dst[i / 2] = pack_half2x16(src[i], 0.0f);
    }
}

inline void unpack_half2x16_f16c(const uint32_t* src, size_t count, float* dst) {
    size_t i = 0;
    const size_t vec_end = count & ~size_t{7};
    for (; i < vec_end; i += 8) {
        const __m128i w = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i / 2));
        const __m256 v = _mm256_cvtph_ps(w);
        _mm256_storeu_ps(dst + i, v);
    }
    for (; i < count; ++i) {
        const uint32_t word = src[i / 2];
        const uint32_t shift = (i % 2) * 16u;
        dst[i] = half_bits_to_float(
            static_cast<uint16_t>((word >> shift) & 0xFFFFu));
    }
}
#endif // MYLIB_FP16_HAS_F16C

// 统一入口：有 F16C 走 F16C，否则标量。语义恒等于标量单源（对拍保证）。
inline void pack_half2x16_fast(const float* src, size_t count, uint32_t* dst) {
#if MYLIB_FP16_HAS_F16C
    pack_half2x16_f16c(src, count, dst);
#else
    pack_half2x16(src, count, dst);
#endif
}

inline void unpack_half2x16_fast(const uint32_t* src, size_t count, float* dst) {
#if MYLIB_FP16_HAS_F16C
    unpack_half2x16_f16c(src, count, dst);
#else
    unpack_half2x16(src, count, dst);
#endif
}

} // namespace AI::neural_network::core
