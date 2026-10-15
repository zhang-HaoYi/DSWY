// test_fp16_convert.cpp - fp16/fp32 混合精度 P0 基础设施单测
//
// 覆盖（方案 docs/compose/plans/2026-10-11-fp16-fp32-mixed-precision.md
// §8.3 转换工具 + §10 P0 测试门层①）：
//   1 round-trip：float→half→float 可表示值位级恒等 + 已知位型金标；
//   2 round-trip 误差界：规格区相对误差 ≤ 2^-11（half 半 ulp 推导包络）；
//   3 denormal 边界：e ∈ [-10, 0] 逐边界（首/中/末 man32）+ 下溢 e<-10 → ±0；
//   4 RNE 进位：rest==0x1000 偶/奇两分支 + rest>0x1000/rest<0x1000 +
//      denormal 进位到 0x0400（恰为最小规格化数位型）；
//   5 inf/NaN：float→half 溢出/静默 NaN + half→float inf/NaN/±0 位型；
//   6 packed 打包/解包：字级金标 + 数组级奇偶索引映射 + 奇数长度末字半空
//      （高半字补 0）+ 解包零越界写（哨兵不被踩）；
//   7 size_bytes dtype 分支：dtype=fp32 与旧公式 element_count*sizeof(float)
//      逐位相等（P0 判据），fp16 = element_count*2，share_buffer 传播 dtype；
//   8 precision_scope RAII：激活/析构复位/不激活 no-op + 拷贝赋值删除（编译期）。
//
// 框架：debug::test fixture + DEBUG_EXPECT_*；纯 CPU 快测（不碰数据集，
// compute_context 单例仅默认构造，不初始化 GPU）。
// 单源：转换实现来自 AI/neural_network/core/fp16.h（AI/CV 共享，禁双份）。

#include "debug/test.hpp"
#include "AI/neural_network/core/fp16.h"
#include "AI/neural_network/gpu/gpu_tensor.h"
#include "AI/neural_network/compute/compute_context.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <type_traits>
#include <vector>

using namespace AI::neural_network;

class fp16_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

namespace {

// 位级工具：按位构造/读取 f32（金标对拍用，规避十进制字面量舍入）
uint32_t f32_bits(float v) {
    uint32_t x;
    std::memcpy(&x, &v, sizeof(x));
    return x;
}

float make_f32(uint32_t sign, uint32_t exp32, uint32_t man32) {
    const uint32_t x = ((sign & 0x1u) << 31) | ((exp32 & 0xFFu) << 23) |
                       (man32 & 0x7FFFFFu);
    float v;
    std::memcpy(&v, &x, sizeof(v));
    return v;
}

// core 命名空间别名（测试侧调用与共享头一致）
namespace core = AI::neural_network::core;

} // namespace

// ═════════════════════════════════════════════════════════════════════════════
// 组 1：round-trip 可表示值位级恒等 + 双向已知位型金标
// ═════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(fp16_fixture, round_trip_exact_and_golden) {
    // ① half 可精确表示的 f32 值：float→half→float 位级恒等（含 ±0 与 denormal）
    const float exacts[] = {
        0.0f, -0.0f, 1.0f, -1.0f, 2.0f, -2.0f, 0.5f, 0.25f, 3.0f, 4.0f,
        1024.0f, 0.0009765625f /* 2^-10 */, 65504.0f, -65504.0f,
        6.103515625e-5f  /* 2^-14 = half 最小规格化 */,
        5.9604644775390625e-8f /* 2^-24 = half 最小 denormal */,
    };
    for (float v : exacts) {
        const float rt = core::half_bits_to_float(core::float_to_half_bits(v));
        DEBUG_EXPECT_EQ(f32_bits(rt), f32_bits(v));
    }

    // ② float→half 已知位型金标（手算）
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(1.0f)),   0x3C00u);
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(-1.0f)),  0xBC00u);
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(2.0f)),   0x4000u);
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(-2.0f)),  0xC000u);
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(0.5f)),   0x3800u);
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(3.0f)),   0x4200u);
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(0.0f)),   0x0000u);
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(-0.0f)),  0x8000u);
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(65504.0f)), 0x7BFFu);
    // 溢出中点：65504 与 inf 之间中点 = 65520 → RNE 偶（inf 视作偶）→ inf；
    // 中点下方 65519 → 65504；中点上方 65521 → inf
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(65519.0f)), 0x7BFFu);
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(65520.0f)), 0x7C00u);
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(65521.0f)), 0x7C00u);

    // ③ half→float 已知位型金标（位级对拍，规避十进制字面量）
    DEBUG_EXPECT_EQ(f32_bits(core::half_bits_to_float(0x0000)), f32_bits(0.0f));
    DEBUG_EXPECT_EQ(f32_bits(core::half_bits_to_float(0x8000)), f32_bits(-0.0f));
    DEBUG_EXPECT_EQ(f32_bits(core::half_bits_to_float(0x3C00)), f32_bits(1.0f));
    DEBUG_EXPECT_EQ(f32_bits(core::half_bits_to_float(0xC000)), f32_bits(-2.0f));
    DEBUG_EXPECT_EQ(f32_bits(core::half_bits_to_float(0x0200)),
                    f32_bits(std::ldexp(1.0f, -15)));  // 2^-15
    DEBUG_EXPECT_EQ(f32_bits(core::half_bits_to_float(0x0400)),
                    f32_bits(std::ldexp(1.0f, -14)));  // 2^-14 最小规格化
    DEBUG_EXPECT_EQ(f32_bits(core::half_bits_to_float(0x0001)),
                    f32_bits(std::ldexp(1.0f, -24)));  // 2^-24 最小 denormal
    DEBUG_EXPECT_EQ(f32_bits(core::half_bits_to_float(0x7BFF)), f32_bits(65504.0f));
}

// ═════════════════════════════════════════════════════════════════════════════
// 组 2：round-trip 误差界（规格区相对误差 ≤ 2^-11，半 ulp 推导包络）
// ═════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(fp16_fixture, round_trip_error_bound) {
    // 推导：v ∈ [2^E, 2^(E+1)) 且输出为 half 规格数时，half ulp = 2^(E-10)，
    // RNE 绝对误差 ≤ 0.5·ulp = 2^(E-11)，相对误差 ≤ 2^-11。
    // exp32 ∈ [113, 140] ⇒ e ∈ [1, 28]：无下溢、无溢出（e ≥ 31 才 inf）。
    const double k_half_rel = 4.8828125e-4; // 2^-11
    double max_rel = 0.0;
    size_t checked = 0;
    for (uint32_t exp32 = 113; exp32 <= 140; ++exp32) {
        for (uint32_t man32 : {0u, 0x12345u, 0x400000u, 0x7FFFFFu}) {
            for (uint32_t sign : {0u, 1u}) {
                const float v = make_f32(sign, exp32, man32);
                const float rt = core::half_bits_to_float(core::float_to_half_bits(v));
                const double av = std::fabs(static_cast<double>(v));
                // 相对误差对带符号 v 计算（对拍 rt 与 v 本身，勿用 av 作被减数）
                const double rel = std::fabs(static_cast<double>(rt) -
                                             static_cast<double>(v)) / av;
                if (rel > max_rel) max_rel = rel;
                ++checked;
                DEBUG_EXPECT_LE(rel, k_half_rel);
            }
        }
    }
    std::cout << "[G2] round-trip 误差界: 样本 " << checked
              << "，最大相对误差 " << max_rel
              << "（包络 2^-11=" << k_half_rel << "）" << std::endl;
    DEBUG_EXPECT_GT(checked, size_t(0));
}

// ═════════════════════════════════════════════════════════════════════════════
// 组 3：denormal 边界（e ∈ [-10,0] 逐边界 + 下溢 → ±0；R2 修复轮分支）
// ═════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(fp16_fixture, denormal_boundary) {
    // 构造：e = exp32 - 112（float 无偏指数相对 half 的偏移），
    // denormal 分支域 e ∈ [-10, 0] ⇔ exp32 ∈ [102, 112]。
    for (int e = -10; e <= 0; ++e) {
        const uint32_t exp32 = static_cast<uint32_t>(e + 112);

        // man32 = 0（值 = 2^(e-15)）：商 = 2^(e+9)；
        // e=-10 商 0.5 为中点 → RNE 偶 → 0；e ≥ -9 精确落格
        const uint32_t want_zero_man =
            (e == -10) ? 0u : (1u << (e + 9));
        DEBUG_EXPECT_EQ(
            static_cast<uint32_t>(core::float_to_half_bits(make_f32(0, exp32, 0))),
            want_zero_man);
        // 负号传播：置 sign 位后仅 bit15 置位
        DEBUG_EXPECT_EQ(
            static_cast<uint32_t>(core::float_to_half_bits(make_f32(1, exp32, 0))),
            want_zero_man | 0x8000u);

        // man32 = 0x7FFFFF（值 = (2-2^-23)·2^(e-15)，商 = 2^(e+10) - 极小量）
        // → 进位到 2^(e+10)；e=0 时 1024 = 0x0400 恰为最小规格化数（连续无特判）
        const uint32_t want_max_man = 1u << (e + 10);
        DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(
                            make_f32(0, exp32, 0x7FFFFFu))),
                        want_max_man);
        DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(
                            make_f32(1, exp32, 0x7FFFFFu))),
                        want_max_man | 0x8000u);
    }

    // e=0 中点进位特写：denormal 进位 → 0x0400（最小规格化），不回落 0x0000
    DEBUG_EXPECT_EQ(
        static_cast<uint32_t>(core::float_to_half_bits(make_f32(0, 112, 0x7FFFFFu))),
        0x0400u);

    // 下溢：e < -10（值 < 2^-25，含最大尾数）→ ±0
    for (int e = -12; e <= -11; ++e) {
        const uint32_t exp32 = static_cast<uint32_t>(e + 112);
        DEBUG_EXPECT_EQ(
            static_cast<uint32_t>(core::float_to_half_bits(make_f32(0, exp32, 0))),
            0u);
        DEBUG_EXPECT_EQ(
            static_cast<uint32_t>(core::float_to_half_bits(make_f32(0, exp32, 0x7FFFFFu))),
            0u);
        DEBUG_EXPECT_EQ(
            static_cast<uint32_t>(core::float_to_half_bits(make_f32(1, exp32, 0x7FFFFFu))),
            0x8000u); // 负数下溢 → -0
    }
}

// ═════════════════════════════════════════════════════════════════════════════
// 组 4：RNE 进位（rest==0x1000 偶/奇、rest 两侧、denormal→0x0400）
// ═════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(fp16_fixture, rne_carry) {
    // 规格区金标（exp32=127 ⇔ 值域 1.x×2^0，half 指数 15，目标 ulp=2^-10）：
    // 手算锚点 = 1 + man32·2^-23，目标候选 = 1 + man·2^-10。
    // ① rest == 0x1000 且 man 偶 → 不进位（RNE 偶数规则）
    //    man32=0x1000：值 = 1+2^-11 恰为 1.0 与 1+2^-10 中点 → 偶（man=0）胜
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(
                        make_f32(0, 127, 0x1000))),
                    0x3C00u);
    // ② rest == 0x1000 且 man 奇 → 进位
    //    man32=0x3000：man=1（奇），值 = 1+3·2^-11 为 (1+2^-10)/(1+2·2^-10) 中点
    //    → 进位到偶（man=2）→ 0x3C02
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(
                        make_f32(0, 127, 0x3000))),
                    0x3C02u);
    // ③ rest > 0x1000 → 进位：man32=0x1800（rest=0x1800，man=0）→ 0x3C01
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(
                        make_f32(0, 127, 0x1800))),
                    0x3C01u);
    // ④ rest < 0x1000 → 不进位：man32=0x0800 → 保持 0x3C00
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(
                        make_f32(0, 127, 0x0800))),
                    0x3C00u);
    // ⑤ 负数同规则（符号独立于尾数进位）：② 的符号位版本 → 0xBC02
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(
                        make_f32(1, 127, 0x3000))),
                    0xBC02u);

    // ⑥ denormal 进位到 0x0400（组 3 特写的独立复核：商 1023 进位 → 1024）
    DEBUG_EXPECT_EQ(
        static_cast<uint32_t>(core::float_to_half_bits(make_f32(0, 112, 0x7FFFFFu))),
        0x0400u);

    // ⑦ 正常分支 man 1023→1024 进位 × 奇/偶指数（P0 修复轮回归锚点）：
    //    值 = (2-2^-23)·2^(e-15) ≈ 2^(e-14) 正下方 → RNE 进位到 2^(e-14)
    //    = half 指数 (e+1)、尾数 0。e 奇（bit10 已置位）时旧 `|` 拼接会丢进位
    //    （结果小一半）——修复后 `+` 两分支均正确。
    for (int e : {1, 2, 15, 30}) { // 奇/偶 × 常用边界（e=30 进位到 inf 0x7C00）
        const uint32_t exp32 = static_cast<uint32_t>(e + 112);
        const uint32_t want = (e == 30) ? 0x7C00u // 溢出进位 → inf（可接受语义）
                                        : (static_cast<uint32_t>(e + 1) << 10);
        DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(
                            make_f32(0, exp32, 0x7FFFFFu))),
                        want);
    }
    //    直观锚点：(2-2^-23) → 2.0（0x4000）、(2-2^-23)×2^-14 → 2^-13（0x0800）
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(
                        make_f32(0, 127, 0x7FFFFFu))),
                    0x4000u);
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(
                        make_f32(0, 113, 0x7FFFFFu))),
                    0x0800u);
}

// ═════════════════════════════════════════════════════════════════════════════
// 组 5：inf / NaN 处理（双向）
// ═════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(fp16_fixture, inf_nan) {
    // float→half：±inf 位型
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(
                        std::numeric_limits<float>::infinity())),
                    0x7C00u);
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(
                        -std::numeric_limits<float>::infinity())),
                    0xFC00u);
    // float→half：NaN → quiet NaN（0x7E00，带符号 → 0xFE00）
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(
                        std::numeric_limits<float>::quiet_NaN())),
                    0x7E00u);
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(
                        -std::numeric_limits<float>::quiet_NaN())),
                    0xFE00u);
    // float→half：超出 half 值域（e ≥ 31，如 1e30）→ inf
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(1e30f)),
                    0x7C00u);

    // half→float：inf/NaN/带符号 inf
    DEBUG_EXPECT_TRUE(std::isinf(core::half_bits_to_float(0x7C00)));
    DEBUG_EXPECT_GT(core::half_bits_to_float(0x7C00), 0.0f);
    DEBUG_EXPECT_TRUE(std::isinf(core::half_bits_to_float(0xFC00)));
    DEBUG_EXPECT_LT(core::half_bits_to_float(0xFC00), 0.0f);
    DEBUG_EXPECT_TRUE(std::isnan(core::half_bits_to_float(0x7E00)));
    DEBUG_EXPECT_TRUE(std::isnan(core::half_bits_to_float(0x7F80))); // 非零尾数 NaN
    // inf 往返：half 位型保持 0x7C00（经 f32 往返）
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(core::float_to_half_bits(
                        core::half_bits_to_float(0x7C00))),
                    0x7C00u);
}

// ═════════════════════════════════════════════════════════════════════════════
// 组 6：packed 打包/解包（字级金标 + 奇偶索引 + 奇数长度 + 零越界写）
// ═════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(fp16_fixture, packed_parity_odd_length) {
    // ① 字级金标：低位半字=偶数元素、高位半字=奇数元素
    //    pack(1.0, -2.0) = 0x3C00 | (0xC000 << 16) = 0xC0003C00
    const uint32_t w = core::pack_half2x16(1.0f, -2.0f);
    DEBUG_EXPECT_EQ(w, 0xC0003C00u);
    float a = 0.0f, b = 0.0f;
    core::unpack_half2x16(w, a, b);
    DEBUG_EXPECT_EQ(f32_bits(a), f32_bits(1.0f));
    DEBUG_EXPECT_EQ(f32_bits(b), f32_bits(-2.0f));

    // ② 数组级偶数长度：索引映射 i → word[i/2] 分量 (i&1)，逐元素位级一致
    const float even_src[] = {1.0f, -2.0f, 0.5f, 3.0f};
    uint32_t even_words[2] = {0, 0};
    core::pack_half2x16(even_src, 4, even_words);
    DEBUG_EXPECT_EQ(even_words[0], 0xC0003C00u);                 // [0],[1]
    DEBUG_EXPECT_EQ(even_words[1], 0x42003800u);                 // [2]=0x3800,[3]=0x4200
    for (size_t i = 0; i < 4; ++i) {
        const uint32_t word = even_words[i / 2];
        const uint32_t shift = (i % 2) * 16u;
        DEBUG_EXPECT_EQ(static_cast<uint32_t>(
                            static_cast<uint16_t>((word >> shift) & 0xFFFFu)),
                        static_cast<uint32_t>(
                            core::float_to_half_bits(even_src[i])));
    }

    // ③ 数组级奇数长度：末字高半字半空（补 +0），round-trip 逐元素位级一致
    const float odd_src[] = {1.0f, -2.0f, 0.5f, 3.0f, 7.0f};
    uint32_t odd_words[3] = {0, 0, 0}; // (5+1)/2 = 3
    core::pack_half2x16(odd_src, 5, odd_words);
    DEBUG_EXPECT_EQ(odd_words[2], 0x00004700u);       // [4]=0x4700 低半字，高半字空
    DEBUG_EXPECT_EQ((odd_words[2] >> 16) & 0xFFFFu, 0u);
    float odd_dst[6];
    for (size_t i = 0; i < 6; ++i) odd_dst[i] = 999.0f; // 哨兵
    core::unpack_half2x16(odd_words, 5, odd_dst);
    for (size_t i = 0; i < 5; ++i) {
        DEBUG_EXPECT_EQ(f32_bits(odd_dst[i]),
                        f32_bits(core::half_bits_to_float(
                            core::float_to_half_bits(odd_src[i]))));
    }
    // 解包仅写 count 个元素：dst[5] 哨兵不被踩（奇数长度零越界写）
    DEBUG_EXPECT_FLOAT_EQ(odd_dst[5], 999.0f, 0.0f);
}

// ═════════════════════════════════════════════════════════════════════════════
// 组 7：size_bytes dtype 分支（P0 判据：fp32 与旧公式逐位相等）
// ═════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(fp16_fixture, size_bytes_dtype) {
    // ① 缺省 dtype = fp32：size_bytes ≡ 旧公式 element_count * sizeof(float)
    gpu::GpuTensor gt;
    DEBUG_EXPECT_TRUE(gt.dtype() == gpu::GpuDType::fp32);
    const size_t counts[] = {0u, 1u, 64u, 4097u, 1000001u};
    for (size_t n : counts) {
        std::vector<float> host(n, 1.0f);
        gpu::GpuTensor t;
        t.set_host(host);
        DEBUG_EXPECT_EQ(t.element_count(), n);
        DEBUG_EXPECT_EQ(t.size_bytes(), n * sizeof(float)); // 旧公式等价断言
        DEBUG_EXPECT_TRUE(t.dtype() == gpu::GpuDType::fp32);
    }

    // ② set_buffer 缺省参数 = fp32（既有调用点行为不变）
    gt.set_buffer(nullptr, 64);
    DEBUG_EXPECT_TRUE(gt.dtype() == gpu::GpuDType::fp32);
    DEBUG_EXPECT_EQ(gt.size_bytes(), size_t(64) * sizeof(float));

    // ③ fp16 = ceil(n/2)*4（packed half，按 word 取整）
    gt.set_dtype(gpu::GpuDType::fp16);
    DEBUG_EXPECT_EQ(gt.size_bytes(), size_t(64) * sizeof(uint16_t));
    DEBUG_EXPECT_EQ(gt.size_bytes(), size_t(128));

    // ③b 奇数长度：末字高半字半空仍占整字 ⇒ ceil(101/2)*4 = 204（≠ 101*2=202）。
    //     分配侧必须 word 取整，否则写端按 word 落盘越界 2 字节（P2 关键陷阱）
    gpu::GpuTensor t_odd;
    t_odd.set_buffer(nullptr, 101, LayoutKind::image, gpu::GpuDType::fp16);
    DEBUG_EXPECT_EQ(t_odd.size_bytes(), size_t(204));
    gpu::GpuTensor t_even;
    t_even.set_buffer(nullptr, 100, LayoutKind::image, gpu::GpuDType::fp16);
    DEBUG_EXPECT_EQ(t_even.size_bytes(), size_t(200));

    // ④ set_buffer 显式 dtype 透传
    gpu::GpuTensor t2;
    t2.set_buffer(nullptr, 100, LayoutKind::image, gpu::GpuDType::fp16);
    DEBUG_EXPECT_TRUE(t2.dtype() == gpu::GpuDType::fp16);
    DEBUG_EXPECT_EQ(t2.size_bytes(), size_t(200));

    // ⑤ share_buffer 传播 dtype（否则缓冲字节数口径失真）
    gpu::GpuTensor shared = gt.share_buffer();
    DEBUG_EXPECT_TRUE(shared.dtype() == gpu::GpuDType::fp16);
    DEBUG_EXPECT_EQ(shared.size_bytes(), size_t(128));
    DEBUG_EXPECT_EQ(shared.element_count(), gt.element_count());
}

// ═════════════════════════════════════════════════════════════════════════════
// 组 8：precision_scope RAII（精度状态管道：激活 / 析构复位 / 不激活 no-op）
// ═════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(fp16_fixture, precision_scope_raii) {
    // 编译期契约：拷贝/赋值删除（RAII 独占生命周期）
    static_assert(!std::is_copy_constructible_v<compute::precision_scope>,
                  "precision_scope 不可拷贝");
    static_assert(!std::is_copy_assignable_v<compute::precision_scope>,
                  "precision_scope 不可赋值");

    auto& ctx = compute::compute_context::instance();
    // 缺省：fp16_storage 恒 false（OFF 轨 = 现状位级一致 C1）
    DEBUG_EXPECT_FALSE(ctx.fp16_storage());

    // 激活：生活期内 true
    {
        compute::precision_scope on(true);
        DEBUG_EXPECT_TRUE(on.active());
        DEBUG_EXPECT_TRUE(ctx.fp16_storage());
    }
    // 析构复位 false
    DEBUG_EXPECT_FALSE(ctx.fp16_storage());

    // 不激活（autocast=0 或 CPU no-op 路径）：全程 false，等价 no-op
    {
        compute::precision_scope off(false);
        DEBUG_EXPECT_FALSE(off.active());
        DEBUG_EXPECT_FALSE(ctx.fp16_storage());
    }
    DEBUG_EXPECT_FALSE(ctx.fp16_storage());
}

// ==============================================================================
// main 入口（与邻测惯例一致）
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
