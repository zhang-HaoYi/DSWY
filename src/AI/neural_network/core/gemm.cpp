// gemm.cpp - GEMM 核心实现（非内联函数部分）
//
// 提供 gemm() 主入口、各 SIMD 版本入口、辅助矩阵运算的实现。
// SIMD 内联实现在 gemm.h 中（编译器需要在调用点内联以生成正确的 SIMD 指令）。

#include "AI/neural_network/core/gemm.h"
#include "AI/neural_network/core/cpu_dispatch.h"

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
#ifdef NN_GEMM_HAS_SSE
    gemm_result validate_result;
    if (!validate_gemm_params(M, N, K, A, lda, B, ldb, C, ldc, validate_result)) {
        return validate_result;
    }

    detail::gemm_sse(M, N, K, A, lda, B, ldb, C, ldc, alpha, beta);
    return gemm_result::ok();
#else
    return gemm_result::error("SSE 实现不可用（当前平台未编译 SSE 支持）");
#endif
}

gemm_result gemm_avx2(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha, float beta)
{
#ifdef NN_GEMM_HAS_AVX2
    gemm_result validate_result;
    if (!validate_gemm_params(M, N, K, A, lda, B, ldb, C, ldc, validate_result)) {
        return validate_result;
    }

    detail::gemm_avx2(M, N, K, A, lda, B, ldb, C, ldc, alpha, beta);
    return gemm_result::ok();
#else
    return gemm_result::error("AVX2 实现不可用（当前平台未编译 AVX2 支持）");
#endif
}

gemm_result gemm_avx512(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha, float beta)
{
#ifdef NN_GEMM_HAS_AVX512
    gemm_result validate_result;
    if (!validate_gemm_params(M, N, K, A, lda, B, ldb, C, ldc, validate_result)) {
        return validate_result;
    }

    detail::gemm_avx512(M, N, K, A, lda, B, ldb, C, ldc, alpha, beta);
    return gemm_result::ok();
#else
    return gemm_result::error("AVX-512 实现不可用（当前平台未编译 AVX-512 支持）");
#endif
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
        case GemmImpl::AVX512: {
            auto r = gemm_avx512(M, N, K, A, lda, B, ldb, C, ldc, alpha, beta);
            if (r.is_ok()) return r;
            // AVX-512 不可用，回退到 AVX2
            return gemm_with_impl(GemmImpl::AVX2, M, N, K, A, lda, B, ldb, C, ldc, alpha, beta);
        }
        case GemmImpl::AVX2: {
            auto r = gemm_avx2(M, N, K, A, lda, B, ldb, C, ldc, alpha, beta);
            if (r.is_ok()) return r;
            // AVX2 不可用，回退到 SSE
            return gemm_with_impl(GemmImpl::SSE, M, N, K, A, lda, B, ldb, C, ldc, alpha, beta);
        }
        case GemmImpl::AVX: {
#ifdef NN_GEMM_HAS_AVX2
            gemm_result validate_result;
            if (!validate_gemm_params(M, N, K, A, lda, B, ldb, C, ldc, validate_result)) {
                return validate_result;
            }
#if defined(__FMA__)
            detail::gemm_avx2(M, N, K, A, lda, B, ldb, C, ldc, alpha, beta);
#else
            detail::gemm_avx(M, N, K, A, lda, B, ldb, C, ldc, alpha, beta);
#endif
            return gemm_result::ok();
#else
            // AVX 不可用，回退到 SSE
            return gemm_with_impl(GemmImpl::SSE, M, N, K, A, lda, B, ldb, C, ldc, alpha, beta);
#endif
        }
        case GemmImpl::SSE: {
            auto r = gemm_sse(M, N, K, A, lda, B, ldb, C, ldc, alpha, beta);
            if (r.is_ok()) return r;
            // SSE 不可用，回退到 NAIVE
            return gemm_naive(M, N, K, A, lda, B, ldb, C, ldc, alpha, beta);
        }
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
