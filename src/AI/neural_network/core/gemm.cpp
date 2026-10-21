// gemm.cpp - GEMM 核心实现（非内联函数部分）
//
// 提供 gemm() 主入口、各 SIMD 版本入口、辅助矩阵运算的实现。
// SIMD 内联实现在 gemm.h 中（编译器需要在调用点内联以生成正确的 SIMD 指令）。

#include "AI/neural_network/core/gemm.h"
#include "AI/neural_network/core/cpu_dispatch.h"
#include "runtime/thread_pool.hpp"

#include <cstdlib>
#include <vector>

namespace AI::neural_network::core {

// ==============================================================================
// 参数验证（公共）
// ==============================================================================

namespace {

bool validate_gemm_params(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    gemm_result& out)
{
    if (M <= 0 || N <= 0 || K <= 0) {
        out = gemm_result::error("矩阵维度必须为正数: M=" + std::to_string(M) +
                                 ", N=" + std::to_string(N) + ", K=" + std::to_string(K));
        return false;
    }
    if (!A || !B || !C) {
        out = gemm_result::error("矩阵指针不能为空");
        return false;
    }
    if (lda < K) {
        out = gemm_result::error("A的前导维度lda必须 >= K: lda=" + std::to_string(lda) +
                                 ", K=" + std::to_string(K));
        return false;
    }
    if (ldb < N) {
        out = gemm_result::error("B的前导维度ldb必须 >= N: ldb=" + std::to_string(ldb) +
                                 ", N=" + std::to_string(N));
        return false;
    }
    if (ldc < N) {
        out = gemm_result::error("C的前导维度ldc必须 >= N: ldc=" + std::to_string(ldc) +
                                 ", N=" + std::to_string(N));
        return false;
    }
    return true;
}

} // anonymous namespace

// ==============================================================================
// 各 SIMD 版本的独立入口
// ==============================================================================

gemm_result gemm_naive(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha, float beta)
{
    gemm_result validate_result;
    if (!validate_gemm_params(M, N, K, A, lda, B, ldb, C, ldc, validate_result)) {
        return validate_result;
    }

    detail::gemm_naive(M, N, K, A, lda, B, ldb, C, ldc, alpha, beta);
    return gemm_result::ok();
}

gemm_result gemm_sse(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha, float beta)
{
    gemm_result validate_result;
    if (!validate_gemm_params(M, N, K, A, lda, B, ldb, C, ldc, validate_result)) {
        return validate_result;
    }

    detail::gemm_sse(M, N, K, A, lda, B, ldb, C, ldc, alpha, beta);
    return gemm_result::ok();
}

gemm_result gemm_avx2(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha, float beta)
{
    gemm_result validate_result;
    if (!validate_gemm_params(M, N, K, A, lda, B, ldb, C, ldc, validate_result)) {
        return validate_result;
    }

    detail::gemm_avx2(M, N, K, A, lda, B, ldb, C, ldc, alpha, beta);
    return gemm_result::ok();
}

gemm_result gemm_avx512(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha, float beta)
{
    gemm_result validate_result;
    if (!validate_gemm_params(M, N, K, A, lda, B, ldb, C, ldc, validate_result)) {
        return validate_result;
    }

    detail::gemm_avx512(M, N, K, A, lda, B, ldb, C, ldc, alpha, beta);
    return gemm_result::ok();
}

// ==============================================================================
// 指定实现的 GEMM
// ==============================================================================

gemm_result gemm_with_impl(
    GemmImpl impl,
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha, float beta)
{
    switch (impl) {
        case GemmImpl::AVX512:
            return gemm_avx512(M, N, K, A, lda, B, ldb, C, ldc, alpha, beta);
        case GemmImpl::AVX2:
            return gemm_avx2(M, N, K, A, lda, B, ldb, C, ldc, alpha, beta);
        case GemmImpl::SSE:
            return gemm_sse(M, N, K, A, lda, B, ldb, C, ldc, alpha, beta);
        case GemmImpl::NAIVE:
        default:
            return gemm_naive(M, N, K, A, lda, B, ldb, C, ldc, alpha, beta);
    }
}

// ==============================================================================
// 主入口：自动路由 GEMM
// ==============================================================================

gemm_result gemm(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha, float beta,
    const char* phase)
{
    (void)phase;

    // 获取 CPUDispatch 路由结果
    GemmImpl impl = GemmImpl::AUTO;
    if (CPUDispatch::instance().is_initialized()) {
        impl = CPUDispatch::instance().best_gemm_impl();
    }

    return gemm_with_impl(impl, M, N, K, A, lda, B, ldb, C, ldc, alpha, beta);
}

// ==============================================================================
// 行块并行 GEMM（Phase 2-P2-A）：按 M 行块切分到线程池，位级等价单线程
// ==============================================================================

namespace {

// 并行最小矩阵规模（M*N*K，方案 §5.1 P2-A：64³）——低于此值不并行，
// 避免小矩阵的提交/收割开销反超计算本身。
constexpr long long kGemmMtMinWork = 64LL * 64 * 64;

// 故障回退 env：MYLIB_GEMM_MT=0 关闭行块并行（RHI_* 同款，不进 TrainConfig 面）。
// 首次调用读取一次并缓存（进程级不变）。
bool gemm_mt_env_enabled()
{
    static const bool enabled = []() {
        const char* e = std::getenv("MYLIB_GEMM_MT");
        return !(e != nullptr && e[0] == '0');
    }();
    return enabled;
}

// 各实现的微核 M（块大小须为其整数倍；与 gemm.h 常量同源）
int gemm_micro_m(GemmImpl impl)
{
    switch (impl) {
        case GemmImpl::AVX512: return GEMM_MICRO_M_AVX512;
        case GemmImpl::AVX2:   return GEMM_MICRO_M_AVX2;
        case GemmImpl::SSE:    return GEMM_MICRO_M_SSE;
        case GemmImpl::NAIVE:
        case GemmImpl::AUTO:
        default:               return 1;  // 朴素版逐行独立，任何切分均安全
    }
}

} // anonymous namespace

gemm_result gemm_mt(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha, float beta,
    int* out_blocks)
{
    // 参数校验（与单线程入口同源）；失败时块数记 0
    gemm_result validate_result;
    if (!validate_gemm_params(M, N, K, A, lda, B, ldb, C, ldc, validate_result)) {
        if (out_blocks) *out_blocks = 0;
        return validate_result;
    }

    // 路由与 gemm() 主入口同源（同一 best_gemm_impl 快照）
    GemmImpl impl = GemmImpl::AUTO;
    if (CPUDispatch::instance().is_initialized()) {
        impl = CPUDispatch::instance().best_gemm_impl();
    }

    // 单线程回退（同一 gemm_with_impl 代码体 ⇒ 与 MT 路径位级同源）
    auto st_single = [&]() -> gemm_result {
        if (out_blocks) *out_blocks = 1;
        return gemm_with_impl(impl, M, N, K, A, lda, B, ldb, C, ldc, alpha, beta);
    };

    // ── 三层回退判据（任一命中即单线程）──
    if (!gemm_mt_env_enabled()) {
        return st_single();  // env 故障回退
    }
    if (runtime::in_pool_task()) {
        // 嵌套防过载：已在池任务上下文（detect_head 链任务 / 调度器子任务 /
        // 本函数块任务）中——再提交并同步等待会过载甚至死锁 ⇒ 强制单线程
        return st_single();
    }
    auto& pool = runtime::get_pool();
    if (!pool.is_initialized()) {
        return st_single();  // 池未初始化
    }
    if (static_cast<long long>(M) * N * K < kGemmMtMinWork) {
        return st_single();  // 小矩阵不值得池开销
    }

    // ── 块划分：块大小为微核 M 整数倍（round-up），末块可余 ──
    const int micro = gemm_micro_m(impl);
    size_t nt = pool.core_threads();
    if (nt == 0) nt = 1;
    int raw_rows = static_cast<int>((static_cast<size_t>(M) + nt - 1) / nt);
    if (raw_rows < 1) raw_rows = 1;
    int block_rows = ((raw_rows + micro - 1) / micro) * micro;
    if (block_rows < micro) block_rows = micro;
    const int blocks = (M + block_rows - 1) / block_rows;
    if (blocks < 2) {
        return st_single();  // 单块无并行收益
    }

    // ── 提交 + 屏障收割 ──
    // 块任务体 = gemm_with_impl 子区间调用（与单线程同函数）；lambda 不抛
    // （校验已过，detail 内核仅 assert），异常面只在提交/收割环节。
    auto run_block = [&](int i0, int i1) -> gemm_result {
        return gemm_with_impl(impl, i1 - i0, N, K,
                              A + static_cast<size_t>(i0) * lda, lda,
                              B, ldb,
                              C + static_cast<size_t>(i0) * ldc, ldc,
                              alpha, beta);
    };

    std::vector<runtime::task_token<gemm_result>> tokens;
    tokens.reserve(static_cast<size_t>(blocks));
    size_t submitted = 0;
    try {
        for (int b = 0; b < blocks; ++b) {
            const int i0 = b * block_rows;
            const int i1 = (std::min)(i0 + block_rows, M);
            tokens.push_back(pool.submit([impl, i0, i1, N, K, A, lda, B, ldb, C, ldc,
                                          alpha, beta]() {
                return gemm_with_impl(impl, i1 - i0, N, K,
                                      A + static_cast<size_t>(i0) * lda, lda,
                                      B, ldb,
                                      C + static_cast<size_t>(i0) * ldc, ldc,
                                      alpha, beta);
            }));
            ++submitted;
        }
    } catch (...) {
        // 提交中途失败：已入队任务不可取消、其结果不得丢弃 ⇒ 先收割
        // （防 worker 仍引用本帧局部变量时栈展开悬垂），未入队块内联执行。
    }

    gemm_result outcome = gemm_result::ok();
    for (size_t i = 0; i < submitted; ++i) {
        try {
            gemm_result r = tokens[i].get();
            if (!r.success && outcome.success) outcome = r;
        } catch (...) {
            if (outcome.success) outcome = gemm_result::error("gemm_mt: 块任务异常");
        }
    }
    for (int b = static_cast<int>(submitted); b < blocks; ++b) {
        const int i0 = b * block_rows;
        const int i1 = (std::min)(i0 + block_rows, M);
        gemm_result r = run_block(i0, i1);
        if (!r.success && outcome.success) outcome = r;
    }

    if (out_blocks) *out_blocks = blocks;
    return outcome;
}

// ==============================================================================
// 辅助矩阵运算
// ==============================================================================

void transpose_matrix(
    int rows, int cols,
    const float* src, int src_stride,
    float* dst, int dst_stride)
{
    for (int i = 0; i < rows; ++i) {
        for (int j = 0; j < cols; ++j) {
            dst[j * dst_stride + i] = src[i * src_stride + j];
        }
    }
}

void matrix_add(
    int M, int N,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc)
{
    for (int i = 0; i < M; ++i) {
        for (int j = 0; j < N; ++j) {
            C[i * ldc + j] = A[i * lda + j] + B[i * ldb + j];
        }
    }
}

void add_bias_to_matrix(
    int M, int N,
    float* matrix, int ldc,
    const float* bias)
{
    for (int i = 0; i < M; ++i) {
        for (int j = 0; j < N; ++j) {
            matrix[i * ldc + j] += bias[i];
        }
    }
}

void matrix_scale(
    int M, int N,
    const float* A, int lda,
    float alpha,
    float* C, int ldc)
{
    for (int i = 0; i < M; ++i) {
        for (int j = 0; j < N; ++j) {
            C[i * ldc + j] = alpha * A[i * lda + j];
        }
    }
}

} // namespace AI::neural_network::core
