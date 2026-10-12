// cpu_dispatch.cpp - CPU 能力检测和 GEMM 实现路由实现
//
// 集成 runtime::device::CpuProbe 进行 CPU 能力检测，
// 在 init() 时完成检测并缓存结果，供后续 GEMM 路由使用。

#include "AI/neural_network/core/cpu_dispatch.h"
#include "AI/neural_network/core/aligned_allocator.h"
#include "runtime/device/cpu_info.hpp"
#include "message/message.h"

#include <thread>

namespace AI::neural_network::core {

// ==============================================================================
// GemmImpl 转字符串
// ==============================================================================

const char* gemm_impl_to_string(GemmImpl impl) {
    switch (impl) {
        case GemmImpl::AUTO:   return "AUTO";
        case GemmImpl::AVX512: return "AVX-512";
        case GemmImpl::AVX2:   return "AVX2+FMA";
        case GemmImpl::SSE:    return "SSE";
        case GemmImpl::NAIVE:  return "NAIVE";
    }
    return "UNKNOWN";
}

// ==============================================================================
// 向量化数学内核：w = clamp(exp(-x), w_min, 1)
// ==============================================================================

namespace {

// 2^r 在 r∈[-0.5,0.5] 的泰勒系数（2^r = exp(r·ln2)，系数 = ln2^k / k!）
constexpr float kLog2E    = 1.4426950408889634f;
constexpr float kPoly[6] = {
    1.0f,
    6.9314718055994529e-1f,
    2.4022650695910066e-1f,
    5.5508108158304545e-2f,
    9.6181291076284772e-3f,
    1.3333558146428443e-3f,
};
constexpr float kMaxX = 87.0f;   // exp(-87) ≈ 1e-38，直接置 0（随后被 clamp 收敛）

// AVX-512F 主路径：16 宽（MSVC /arch:AVX2 可编译 AVX512F 基础内联，实测验证；
// GCC/Clang 需 -mavx512f，由 __AVX512F__ 宏守卫）
#if defined(_MSC_VER) || defined(__AVX512F__)
__m512 poly_2pow_r_avx512(__m512 r) {
    __m512 p = _mm512_set1_ps(kPoly[5]);
    p = _mm512_fmadd_ps(p, r, _mm512_set1_ps(kPoly[4]));
    p = _mm512_fmadd_ps(p, r, _mm512_set1_ps(kPoly[3]));
    p = _mm512_fmadd_ps(p, r, _mm512_set1_ps(kPoly[2]));
    p = _mm512_fmadd_ps(p, r, _mm512_set1_ps(kPoly[1]));
    p = _mm512_fmadd_ps(p, r, _mm512_set1_ps(kPoly[0]));
    return p;
}
#endif

// AVX2 路径：8 宽
#if defined(__AVX2__) || (defined(_MSC_VER) && defined(__AVX__))
__m256 poly_2pow_r_avx2(__m256 r) {
    __m256 p = _mm256_set1_ps(kPoly[5]);
    p = _mm256_fmadd_ps(p, r, _mm256_set1_ps(kPoly[4]));
    p = _mm256_fmadd_ps(p, r, _mm256_set1_ps(kPoly[3]));
    p = _mm256_fmadd_ps(p, r, _mm256_set1_ps(kPoly[2]));
    p = _mm256_fmadd_ps(p, r, _mm256_set1_ps(kPoly[1]));
    p = _mm256_fmadd_ps(p, r, _mm256_set1_ps(kPoly[0]));
    return p;
}
#endif

void exp_neg_clamp_scalar(const float* x, float* w, std::size_t n, float w_min) {
    for (std::size_t i = 0; i < n; ++i) {
        float v = (x[i] < kMaxX) ? std::exp(-x[i]) : 0.0f;
        w[i] = std::max(w_min, std::min(1.0f, v));
    }
}

} // anonymous namespace

void exp_neg_clamp(const float* x, float* w, std::size_t n, float w_min) {
    if (n == 0) return;
    if (!x || !w) return;

    // 运行时路由：AVX-512F → AVX2 → 标量（未 init 或无 SIMD 能力时回退标量）
    const CPUDispatch& cpu = CPUDispatch::instance();
    if (!cpu.is_initialized()) {
        exp_neg_clamp_scalar(x, w, n, w_min);
        return;
    }

#if defined(_MSC_VER) || defined(__AVX512F__)
    if (cpu.has_avx512()) {
        const __m512 vwmin = _mm512_set1_ps(w_min);
        const __m512 vone  = _mm512_set1_ps(1.0f);
        const __m512 vhalf = _mm512_set1_ps(0.5f);
        std::size_t i = 0;
        for (; i + 16 <= n; i += 16) {
            __m512 t = _mm512_mul_ps(_mm512_loadu_ps(x + i), _mm512_set1_ps(-kLog2E));
            // x ≥ 0 → t ≤ 0；用 max 保下界（t 不会低于 -kMaxX）保证 k 有界（越界时 exp≈0，随 clamp 收敛）
            __m512 t2 = _mm512_max_ps(t, _mm512_set1_ps(-kMaxX));
            __m512 k = _mm512_floor_ps(_mm512_add_ps(t2, vhalf));   // rint(t) ≈ floor(t+0.5)
            __m512 r = _mm512_sub_ps(t2, k);
            __m512 p = poly_2pow_r_avx512(r);
            __m512 v = _mm512_scalef_ps(p, k);                       // p × 2^k（AVX512F）
            v = _mm512_max_ps(vwmin, _mm512_min_ps(vone, v));
            _mm512_storeu_ps(w + i, v);
        }
        for (; i < n; ++i) {
            float v = (x[i] < kMaxX) ? std::exp(-x[i]) : 0.0f;
            w[i] = std::max(w_min, std::min(1.0f, v));
        }
        return;
    }
#endif

#if defined(__AVX2__) || (defined(_MSC_VER) && defined(__AVX__))
    if (cpu.has_avx2()) {
        const __m256 vwmin = _mm256_set1_ps(w_min);
        const __m256 vone  = _mm256_set1_ps(1.0f);
        const __m256 vhalf = _mm256_set1_ps(0.5f);
        std::size_t i = 0;
        for (; i + 8 <= n; i += 8) {
            __m256 t = _mm256_mul_ps(_mm256_loadu_ps(x + i), _mm256_set1_ps(-kLog2E));
            __m256 k = _mm256_floor_ps(_mm256_add_ps(t, vhalf));     // rint(t) ≈ floor(t+0.5)
            __m256 r = _mm256_sub_ps(t, k);
            __m256 p = poly_2pow_r_avx2(r);
            // p × 2^k：k 取整后构造 (k+127)<<23 位模式（AVX2 无 scalef）
            // x≥0 保证 t≤0 → k≤0；|k| 大时 clamp 到 0 指数（结果下溢为 0，随 clamp 收敛）
            __m256 kc = _mm256_max_ps(_mm256_set1_ps(-126.0f), _mm256_min_ps(k, _mm256_set1_ps(127.0f)));
            __m256i ik = _mm256_cvtps_epi32(_mm256_add_ps(kc, _mm256_set1_ps(127.0f)));
            __m256i bits = _mm256_slli_epi32(ik, 23);
            __m256 pow2k = _mm256_castsi256_ps(bits);
            __m256 v = _mm256_mul_ps(p, pow2k);
            v = _mm256_max_ps(vwmin, _mm256_min_ps(vone, v));
            _mm256_storeu_ps(w + i, v);
        }
        for (; i < n; ++i) {
            float v = (x[i] < kMaxX) ? std::exp(-x[i]) : 0.0f;
            w[i] = std::max(w_min, std::min(1.0f, v));
        }
        return;
    }
#endif

    exp_neg_clamp_scalar(x, w, n, w_min);
}

// ==============================================================================
// CPUDispatch 单例
// ==============================================================================

CPUDispatch& CPUDispatch::instance() {
    static CPUDispatch s_instance;
    return s_instance;
}

// ==============================================================================
// 初始化
// ==============================================================================

void CPUDispatch::init() {
    if (initialized_) {
        return;  // 已初始化，跳过（保证只执行一次）
    }

    // 使用 runtime 模块的 CpuProbe 进行检测
    auto info = runtime::device::CpuProbe::query();

    // 缓存 CPU 品牌和核心数
    cpu_brand_ = info.brand.empty() ? info.vendor : info.brand;
    hw_threads_ = info.hw_threads;
    physical_cores_ = info.physical_cores;

    // 缓存指令集特性
    has_sse2_ = info.supports(runtime::device::cpu_feature::sse2);
    has_sse42_ = info.supports(runtime::device::cpu_feature::sse4_2);
    has_avx_ = info.supports(runtime::device::cpu_feature::avx);
    has_fma_ = info.supports(runtime::device::cpu_feature::fma);
    has_avx2_ = info.supports(runtime::device::cpu_feature::avx2);
    has_avx512_ = info.supports(runtime::device::cpu_feature::avx512f)
               && info.supports(runtime::device::cpu_feature::avx512vl)
               && info.supports(runtime::device::cpu_feature::avx512bw)
               && info.supports(runtime::device::cpu_feature::avx512dq);

    // 选择最佳实现
    select_best_impl();

    // 设置 SIMD 对齐值（供 aligned_allocator 使用）
    if (has_avx512_) {
        core::set_current_alignment(64);
    } else if (has_avx2_) {
        core::set_current_alignment(32);
    } else {
        core::set_current_alignment(16);
    }

    initialized_ = true;

    // 打印检测结果（格式对齐 <OpenGL_Context> 的多行输出风格）
    print(MES::_inf, "<CPUDispatch> CPU信息:");
    print(MES::_inf, "  - CPU: {}", cpu_brand_);
    print(MES::_inf, "  - 核心: {}", physical_cores_);
    print(MES::_inf, "  - 线程: {}", hw_threads_);
    print(MES::_inf, "<CPUDispatch> 指令集:");
    print(MES::_inf, "  - SSE2={}, SSE4.2={}, AVX={}, FMA={}, AVX2={}, AVX-512={}",
          has_sse2_, has_sse42_, has_avx_, has_fma_, has_avx2_, has_avx512_);
    print(MES::_inf, "<CPUDispatch> 最佳 GEMM 实现: {}, 对齐: {} 字节",
          gemm_impl_to_string(best_impl_), core::current_alignment());
    print(MES::_inf, "<CPUDispatch> CPUDispatch初始化成功");
}

// ==============================================================================
// 选择最佳实现
// ==============================================================================

void CPUDispatch::select_best_impl() {
    // 路由策略（优先级从高到低）：
    // 1. AVX-512（avx512f + avx512vl + avx512bw + avx512dq）
    // 2. AVX2 + FMA（avx2 + fma）
    // 3. SSE（sse2/sse4.2，x64 baseline）
    // 4. 朴素实现（理论 fallback，x64 平台不会到达）

    if (has_avx512_) {
        best_impl_ = GemmImpl::AVX512;
    } else if (has_avx2_ && has_fma_) {
        best_impl_ = GemmImpl::AVX2;
    } else if (has_sse2_) {
        best_impl_ = GemmImpl::SSE;
    } else {
        best_impl_ = GemmImpl::NAIVE;
    }
}

// ==============================================================================
// 查询接口
// ==============================================================================

GemmImpl CPUDispatch::best_gemm_impl() const {
    return best_impl_;
}

void CPUDispatch::set_gemm_impl(GemmImpl impl) {
    best_impl_ = impl;
}

bool CPUDispatch::has_avx512() const { return has_avx512_; }
bool CPUDispatch::has_avx2() const { return has_avx2_; }
bool CPUDispatch::has_avx() const { return has_avx_; }
bool CPUDispatch::has_sse42() const { return has_sse42_; }
bool CPUDispatch::has_sse2() const { return has_sse2_; }
bool CPUDispatch::has_fma() const { return has_fma_; }

std::string CPUDispatch::cpu_brand() const { return cpu_brand_; }
size_t CPUDispatch::hw_thread_count() const { return hw_threads_; }
size_t CPUDispatch::physical_core_count() const { return physical_cores_; }

} // namespace AI::neural_network::core
