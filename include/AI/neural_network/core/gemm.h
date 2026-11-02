// gemm.h - 高性能通用矩阵乘法（GEMM）核心组件
//
// 从旧 AI::network::core::gemm 迁移至 AI::neural_network::core，
// 并扩展为支持多级 SIMD 自动路由（AVX-512 / AVX2 / SSE / NAIVE）。
//
// 优化策略（单线程手写 + 可选行块并行，无第三方库）：
// 1. SIMD 向量化（AVX-512 / AVX2 / SSE）- 利用处理器向量指令集
// 2. 循环展开 - 减少循环开销，提高指令级并行
// 3. 缓存分块 - 提高缓存命中率，减少内存延迟
// 4. 数据预取 - 减少内存访问延迟
// 5. 内存布局优化 - 连续访问提高带宽利用率
// 6. 运行时对齐检测 - 根据数据对齐状态选择 load/store 指令
// 7. gemm_mt 行块并行（Phase 2-P2-A）- 按 M 行块切线程池，
//    位级等价单线程（见 gemm_mt 声明处论证与 §5.5 手册节）
//
// 路由机制：
//   通过 CPUDispatch::instance().best_gemm_impl() 获取初始化时选定的
//   最佳实现，自动路由到对应的 SIMD 版本。

#pragma once

#include <string>
#include <cstdint>
#include <cstring>
#include <cassert>
#include <algorithm>
#include <cmath>

// SIMD 头文件（x64 平台始终包含，运行时由 CPUDispatch 路由）
// MSVC x64: immintrin.h 包含所有 SIMD 类型（SSE/AVX/AVX-512），
// 编译器在调用点生成对应指令，无需 /arch 标志。
// 运行时通过 CPUDispatch 检测 CPU 能力，选择最优路径。
#include <emmintrin.h>  // SSE2
#include <pmmintrin.h>  // SSE3
#include <smmintrin.h>  // SSE4.1/4.2
#include <immintrin.h>  // AVX/AVX2/FMA/AVX-512

// P2-E（2026-10-21）：half 操作数内核的标量半字解码（half_bits_to_float 单源权威，
// N/M 余数标量路径与回退路径共用同一转换语义）
#include "AI/neural_network/core/fp16.h"

namespace AI::neural_network::core {

// ==============================================================================
// GEMM 配置参数
// ==============================================================================

// 缓存分块大小（根据 L1/L2 缓存大小调优）
// L1 缓存：32KB → 分块大小 32
// L2 缓存：256KB → 分块大小 128（沿 M/N 方向的大分块）
constexpr int GEMM_BLOCK_L1 = 32;     // L1 缓存分块
constexpr int GEMM_BLOCK_L2 = 128;    // L2 缓存分块

// 微核尺寸
// AVX-512：8x16（8行 x 16列，16个float = 512位）
// AVX2：4x8（4行 x 8列，8个float = 256位）
// SSE：2x4（2行 x 4列，4个float = 128位）
constexpr int GEMM_MICRO_M_AVX512 = 8;
constexpr int GEMM_MICRO_N_AVX512 = 16;
constexpr int GEMM_MICRO_M_AVX2   = 4;
constexpr int GEMM_MICRO_N_AVX2   = 8;
constexpr int GEMM_MICRO_M_SSE    = 2;
constexpr int GEMM_MICRO_N_SSE    = 4;

// ==============================================================================
// GEMM 结果结构
// ==============================================================================

struct gemm_result {
    bool success = false;
    std::string error_msg;

    static gemm_result ok() { return {true, ""}; }
    static gemm_result error(const std::string& msg) { return {false, msg}; }
    bool is_ok() const { return success; }
    operator bool() const { return success; }
};

// ==============================================================================
// 朴素 GEMM（参考基准）
// ==============================================================================

namespace detail {

inline void gemm_naive(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha = 1.0f, float beta = 0.0f,
    const char* phase = "")
{
    (void)phase;

    // 处理 beta
    if (beta == 0.0f) {
        for (int i = 0; i < M; ++i)
            for (int j = 0; j < N; ++j)
                C[i * ldc + j] = 0.0f;
    } else if (beta != 1.0f) {
        for (int i = 0; i < M; ++i)
            for (int j = 0; j < N; ++j)
                C[i * ldc + j] *= beta;
    }

    // 核心计算：C = alpha * A * B + beta * C
    for (int i = 0; i < M; ++i) {
        for (int k = 0; k < K; ++k) {
            float a_ik = alpha * A[i * lda + k];
            for (int j = 0; j < N; ++j) {
                C[i * ldc + j] += a_ik * B[k * ldb + j];
            }
        }
    }
}

// ==============================================================================
// 缓存分块 GEMM（无 SIMD，但缓存友好）
// ==============================================================================

inline void gemm_blocked(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha = 1.0f, float beta = 0.0f)
{
    // 处理 beta
    if (beta == 0.0f) {
        for (int i = 0; i < M; ++i)
            for (int j = 0; j < N; ++j)
                C[i * ldc + j] = 0.0f;
    } else if (beta != 1.0f) {
        for (int i = 0; i < M; ++i)
            for (int j = 0; j < N; ++j)
                C[i * ldc + j] *= beta;
    }

    // 分块计算（沿 M/N/K 三维度分块）
    for (int i0 = 0; i0 < M; i0 += GEMM_BLOCK_L1) {
        int i1 = (std::min)(i0 + GEMM_BLOCK_L1, M);
        for (int j0 = 0; j0 < N; j0 += GEMM_BLOCK_L1) {
            int j1 = (std::min)(j0 + GEMM_BLOCK_L1, N);
            for (int k0 = 0; k0 < K; k0 += GEMM_BLOCK_L1) {
                int k1 = (std::min)(k0 + GEMM_BLOCK_L1, K);

                // 计算小块
                for (int i = i0; i < i1; ++i) {
                    for (int k = k0; k < k1; ++k) {
                        float a_ik = alpha * A[i * lda + k];
                        for (int j = j0; j < j1; ++j) {
                            C[i * ldc + j] += a_ik * B[k * ldb + j];
                        }
                    }
                }
            }
        }
    }
}

// ==============================================================================
// SSE 实现（128位，4个float并行，2x4微核）
// ==============================================================================

inline void gemm_micro_kernel_sse(
    int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc)
{
    // 运行时对齐检测
    const bool b_aligned = (reinterpret_cast<uintptr_t>(&B[0]) % 16 == 0);
    const bool c_aligned = (reinterpret_cast<uintptr_t>(&C[0]) % 16 == 0);

    // 初始化累加器（2行 x 4列）
    __m128 c0 = _mm_setzero_ps();
    __m128 c1 = _mm_setzero_ps();

    // 展开K循环（每次处理4个元素）
    int k = 0;
    constexpr int UNROLL = 4;

    for (; k <= K - UNROLL; k += UNROLL) {
        // 加载B矩阵的4列（4个float = 128位）
        __m128 b0 = b_aligned ? _mm_load_ps(&B[k * ldb])     : _mm_loadu_ps(&B[k * ldb]);
        __m128 b1 = b_aligned ? _mm_load_ps(&B[(k + 1) * ldb]) : _mm_loadu_ps(&B[(k + 1) * ldb]);
        __m128 b2 = b_aligned ? _mm_load_ps(&B[(k + 2) * ldb]) : _mm_loadu_ps(&B[(k + 2) * ldb]);
        __m128 b3 = b_aligned ? _mm_load_ps(&B[(k + 3) * ldb]) : _mm_loadu_ps(&B[(k + 3) * ldb]);

        // 广播A矩阵元素并FMA
        __m128 a0 = _mm_set1_ps(A[0 * lda + k]);
        __m128 a1 = _mm_set1_ps(A[1 * lda + k]);
        c0 = _mm_add_ps(_mm_mul_ps(a0, b0), c0);
        c1 = _mm_add_ps(_mm_mul_ps(a1, b0), c1);

        a0 = _mm_set1_ps(A[0 * lda + k + 1]);
        a1 = _mm_set1_ps(A[1 * lda + k + 1]);
        c0 = _mm_add_ps(_mm_mul_ps(a0, b1), c0);
        c1 = _mm_add_ps(_mm_mul_ps(a1, b1), c1);

        a0 = _mm_set1_ps(A[0 * lda + k + 2]);
        a1 = _mm_set1_ps(A[1 * lda + k + 2]);
        c0 = _mm_add_ps(_mm_mul_ps(a0, b2), c0);
        c1 = _mm_add_ps(_mm_mul_ps(a1, b2), c1);

        a0 = _mm_set1_ps(A[0 * lda + k + 3]);
        a1 = _mm_set1_ps(A[1 * lda + k + 3]);
        c0 = _mm_add_ps(_mm_mul_ps(a0, b3), c0);
        c1 = _mm_add_ps(_mm_mul_ps(a1, b3), c1);
    }

    // 处理剩余的K
    for (; k < K; ++k) {
        __m128 b_vec = b_aligned ? _mm_load_ps(&B[k * ldb]) : _mm_loadu_ps(&B[k * ldb]);
        __m128 a0 = _mm_set1_ps(A[0 * lda + k]);
        __m128 a1 = _mm_set1_ps(A[1 * lda + k]);
        c0 = _mm_add_ps(_mm_mul_ps(a0, b_vec), c0);
        c1 = _mm_add_ps(_mm_mul_ps(a1, b_vec), c1);
    }

    // 存储结果
    if (c_aligned) {
        _mm_store_ps(&C[0 * ldc], c0);
        _mm_store_ps(&C[1 * ldc], c1);
    } else {
        _mm_storeu_ps(&C[0 * ldc], c0);
        _mm_storeu_ps(&C[1 * ldc], c1);
    }
}

inline void gemm_sse(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha = 1.0f, float beta = 0.0f)
{
    assert(A != nullptr && B != nullptr && C != nullptr);
    assert(M > 0 && N > 0 && K > 0);
    assert(lda >= K && ldb >= N && ldc >= N);

    // 初始化C
    if (beta == 0.0f) {
        for (int i = 0; i < M; ++i)
            for (int j = 0; j < N; ++j)
                C[i * ldc + j] = 0.0f;
    } else if (beta != 1.0f) {
        for (int i = 0; i < M; ++i)
            for (int j = 0; j < N; ++j)
                C[i * ldc + j] *= beta;
    }

    // 主循环：沿 M×N 做 2×4 分块
    int i = 0;
    for (; i <= M - GEMM_MICRO_M_SSE; i += GEMM_MICRO_M_SSE) {
        const float* A_tile = A + i * lda;
        float* C_tile = C + i * ldc;

        int j = 0;
        for (; j <= N - GEMM_MICRO_N_SSE; j += GEMM_MICRO_N_SSE) {
            gemm_micro_kernel_sse(K, A_tile, lda, B + j, ldb, C_tile + j, ldc);
        }

        // N 方向余数
        for (int ii = 0; ii < GEMM_MICRO_M_SSE; ++ii) {
            for (int jj = j; jj < N; ++jj) {
                float sum = 0.0f;
                for (int k = 0; k < K; ++k) {
                    sum += A_tile[ii * lda + k] * B[k * ldb + jj];
                }
                C_tile[ii * ldc + jj] += sum;
            }
        }
    }

    // M 方向余数
    for (; i < M; ++i) {
        for (int j = 0; j < N; ++j) {
            float sum = 0.0f;
            for (int k = 0; k < K; ++k) {
                sum += A[i * lda + k] * B[k * ldb + j];
            }
            C[i * ldc + j] += sum;
        }
    }

    // 处理 alpha
    if (alpha != 1.0f) {
        for (int i = 0; i < M; ++i)
            for (int j = 0; j < N; ++j)
                C[i * ldc + j] *= alpha;
    }
}

// ==============================================================================
// AVX2 + FMA 实现（256位，8个float并行，4x8微核）
// ==============================================================================

inline void gemm_micro_kernel_avx2(
    int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc)
{
    // 运行时对齐检测
    const bool b_aligned = (reinterpret_cast<uintptr_t>(&B[0]) % 32 == 0);
    const bool c_aligned = (reinterpret_cast<uintptr_t>(&C[0]) % 32 == 0);

    // 初始化累加器（4行 x 8列）
    __m256 c0 = _mm256_setzero_ps();
    __m256 c1 = _mm256_setzero_ps();
    __m256 c2 = _mm256_setzero_ps();
    __m256 c3 = _mm256_setzero_ps();

    // 展开K循环（每次处理4个元素）
    int k = 0;
    constexpr int UNROLL = 4;

    for (; k <= K - UNROLL; k += UNROLL) {
        // 加载B矩阵的4行（每行8个float = 256位）
        __m256 b0 = b_aligned ? _mm256_load_ps(&B[k * ldb])         : _mm256_loadu_ps(&B[k * ldb]);
        __m256 b1 = b_aligned ? _mm256_load_ps(&B[(k + 1) * ldb])   : _mm256_loadu_ps(&B[(k + 1) * ldb]);
        __m256 b2 = b_aligned ? _mm256_load_ps(&B[(k + 2) * ldb])   : _mm256_loadu_ps(&B[(k + 2) * ldb]);
        __m256 b3 = b_aligned ? _mm256_load_ps(&B[(k + 3) * ldb])   : _mm256_loadu_ps(&B[(k + 3) * ldb]);

        // 第0行 FMA
        __m256 a0 = _mm256_set1_ps(A[0 * lda + k]);
        c0 = _mm256_fmadd_ps(a0, b0, c0);
        a0 = _mm256_set1_ps(A[0 * lda + k + 1]);
        c0 = _mm256_fmadd_ps(a0, b1, c0);
        a0 = _mm256_set1_ps(A[0 * lda + k + 2]);
        c0 = _mm256_fmadd_ps(a0, b2, c0);
        a0 = _mm256_set1_ps(A[0 * lda + k + 3]);
        c0 = _mm256_fmadd_ps(a0, b3, c0);

        // 第1行 FMA
        __m256 a1 = _mm256_set1_ps(A[1 * lda + k]);
        c1 = _mm256_fmadd_ps(a1, b0, c1);
        a1 = _mm256_set1_ps(A[1 * lda + k + 1]);
        c1 = _mm256_fmadd_ps(a1, b1, c1);
        a1 = _mm256_set1_ps(A[1 * lda + k + 2]);
        c1 = _mm256_fmadd_ps(a1, b2, c1);
        a1 = _mm256_set1_ps(A[1 * lda + k + 3]);
        c1 = _mm256_fmadd_ps(a1, b3, c1);

        // 第2行 FMA
        __m256 a2 = _mm256_set1_ps(A[2 * lda + k]);
        c2 = _mm256_fmadd_ps(a2, b0, c2);
        a2 = _mm256_set1_ps(A[2 * lda + k + 1]);
        c2 = _mm256_fmadd_ps(a2, b1, c2);
        a2 = _mm256_set1_ps(A[2 * lda + k + 2]);
        c2 = _mm256_fmadd_ps(a2, b2, c2);
        a2 = _mm256_set1_ps(A[2 * lda + k + 3]);
        c2 = _mm256_fmadd_ps(a2, b3, c2);

        // 第3行 FMA
        __m256 a3 = _mm256_set1_ps(A[3 * lda + k]);
        c3 = _mm256_fmadd_ps(a3, b0, c3);
        a3 = _mm256_set1_ps(A[3 * lda + k + 1]);
        c3 = _mm256_fmadd_ps(a3, b1, c3);
        a3 = _mm256_set1_ps(A[3 * lda + k + 2]);
        c3 = _mm256_fmadd_ps(a3, b2, c3);
        a3 = _mm256_set1_ps(A[3 * lda + k + 3]);
        c3 = _mm256_fmadd_ps(a3, b3, c3);
    }

    // 处理剩余的K
    for (; k < K; ++k) {
        __m256 b_vec = b_aligned ? _mm256_load_ps(&B[k * ldb]) : _mm256_loadu_ps(&B[k * ldb]);
        __m256 a0 = _mm256_set1_ps(A[0 * lda + k]);
        __m256 a1 = _mm256_set1_ps(A[1 * lda + k]);
        __m256 a2 = _mm256_set1_ps(A[2 * lda + k]);
        __m256 a3 = _mm256_set1_ps(A[3 * lda + k]);
        c0 = _mm256_fmadd_ps(a0, b_vec, c0);
        c1 = _mm256_fmadd_ps(a1, b_vec, c1);
        c2 = _mm256_fmadd_ps(a2, b_vec, c2);
        c3 = _mm256_fmadd_ps(a3, b_vec, c3);
    }

    // 存储结果
    if (c_aligned) {
        _mm256_store_ps(&C[0 * ldc], c0);
        _mm256_store_ps(&C[1 * ldc], c1);
        _mm256_store_ps(&C[2 * ldc], c2);
        _mm256_store_ps(&C[3 * ldc], c3);
    } else {
        _mm256_storeu_ps(&C[0 * ldc], c0);
        _mm256_storeu_ps(&C[1 * ldc], c1);
        _mm256_storeu_ps(&C[2 * ldc], c2);
        _mm256_storeu_ps(&C[3 * ldc], c3);
    }
}

inline void gemm_avx2(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha = 1.0f, float beta = 0.0f)
{
    assert(A != nullptr && B != nullptr && C != nullptr);
    assert(M > 0 && N > 0 && K > 0);
    assert(lda >= K && ldb >= N && ldc >= N);

    // 初始化C
    if (beta == 0.0f) {
        for (int i = 0; i < M; ++i)
            for (int j = 0; j < N; ++j)
                C[i * ldc + j] = 0.0f;
    } else if (beta != 1.0f) {
        for (int i = 0; i < M; ++i)
            for (int j = 0; j < N; ++j)
                C[i * ldc + j] *= beta;
    }

    // 主循环：沿 M×N 做 4×8 分块
    int i = 0;
    for (; i <= M - GEMM_MICRO_M_AVX2; i += GEMM_MICRO_M_AVX2) {
        const float* A_tile = A + i * lda;
        float* C_tile = C + i * ldc;

        int j = 0;
        for (; j <= N - GEMM_MICRO_N_AVX2; j += GEMM_MICRO_N_AVX2) {
            gemm_micro_kernel_avx2(K, A_tile, lda, B + j, ldb, C_tile + j, ldc);
        }

        // N 方向余数
        for (int ii = 0; ii < GEMM_MICRO_M_AVX2; ++ii) {
            for (int jj = j; jj < N; ++jj) {
                float sum = 0.0f;
                for (int k = 0; k < K; ++k) {
                    sum += A_tile[ii * lda + k] * B[k * ldb + jj];
                }
                C_tile[ii * ldc + jj] += sum;
            }
        }
    }

    // M 方向余数
    for (; i < M; ++i) {
        for (int j = 0; j < N; ++j) {
            float sum = 0.0f;
            for (int k = 0; k < K; ++k) {
                sum += A[i * lda + k] * B[k * ldb + j];
            }
            C[i * ldc + j] += sum;
        }
    }

    // 处理 alpha
    if (alpha != 1.0f) {
        for (int i = 0; i < M; ++i)
            for (int j = 0; j < N; ++j)
                C[i * ldc + j] *= alpha;
    }
}

// ==============================================================================
// AVX-512 实现（512位，16个float并行，8x16微核）
// ==============================================================================

inline void gemm_micro_kernel_avx512(
    int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc)
{
    // 运行时对齐检测
    const bool b_aligned = (reinterpret_cast<uintptr_t>(&B[0]) % 64 == 0);
    const bool c_aligned = (reinterpret_cast<uintptr_t>(&C[0]) % 64 == 0);

    // 初始化累加器（8行 x 16列）
    __m512 c0  = _mm512_setzero_ps();
    __m512 c1  = _mm512_setzero_ps();
    __m512 c2  = _mm512_setzero_ps();
    __m512 c3  = _mm512_setzero_ps();
    __m512 c4  = _mm512_setzero_ps();
    __m512 c5  = _mm512_setzero_ps();
    __m512 c6  = _mm512_setzero_ps();
    __m512 c7  = _mm512_setzero_ps();

    // 展开K循环（每次处理4个元素）
    int k = 0;
    constexpr int UNROLL = 4;

    for (; k <= K - UNROLL; k += UNROLL) {
        // 加载B矩阵的4行（每行16个float = 512位）
        __m512 b0 = b_aligned ? _mm512_load_ps(&B[k * ldb])         : _mm512_loadu_ps(&B[k * ldb]);
        __m512 b1 = b_aligned ? _mm512_load_ps(&B[(k + 1) * ldb])   : _mm512_loadu_ps(&B[(k + 1) * ldb]);
        __m512 b2 = b_aligned ? _mm512_load_ps(&B[(k + 2) * ldb])   : _mm512_loadu_ps(&B[(k + 2) * ldb]);
        __m512 b3 = b_aligned ? _mm512_load_ps(&B[(k + 3) * ldb])   : _mm512_loadu_ps(&B[(k + 3) * ldb]);

        // 第0行 FMA
        __m512 a0 = _mm512_set1_ps(A[0 * lda + k]);
        c0 = _mm512_fmadd_ps(a0, b0, c0);
        a0 = _mm512_set1_ps(A[0 * lda + k + 1]);
        c0 = _mm512_fmadd_ps(a0, b1, c0);
        a0 = _mm512_set1_ps(A[0 * lda + k + 2]);
        c0 = _mm512_fmadd_ps(a0, b2, c0);
        a0 = _mm512_set1_ps(A[0 * lda + k + 3]);
        c0 = _mm512_fmadd_ps(a0, b3, c0);

        // 第1行 FMA
        __m512 a1 = _mm512_set1_ps(A[1 * lda + k]);
        c1 = _mm512_fmadd_ps(a1, b0, c1);
        a1 = _mm512_set1_ps(A[1 * lda + k + 1]);
        c1 = _mm512_fmadd_ps(a1, b1, c1);
        a1 = _mm512_set1_ps(A[1 * lda + k + 2]);
        c1 = _mm512_fmadd_ps(a1, b2, c1);
        a1 = _mm512_set1_ps(A[1 * lda + k + 3]);
        c1 = _mm512_fmadd_ps(a1, b3, c1);

        // 第2行 FMA
        __m512 a2 = _mm512_set1_ps(A[2 * lda + k]);
        c2 = _mm512_fmadd_ps(a2, b0, c2);
        a2 = _mm512_set1_ps(A[2 * lda + k + 1]);
        c2 = _mm512_fmadd_ps(a2, b1, c2);
        a2 = _mm512_set1_ps(A[2 * lda + k + 2]);
        c2 = _mm512_fmadd_ps(a2, b2, c2);
        a2 = _mm512_set1_ps(A[2 * lda + k + 3]);
        c2 = _mm512_fmadd_ps(a2, b3, c2);

        // 第3行 FMA
        __m512 a3 = _mm512_set1_ps(A[3 * lda + k]);
        c3 = _mm512_fmadd_ps(a3, b0, c3);
        a3 = _mm512_set1_ps(A[3 * lda + k + 1]);
        c3 = _mm512_fmadd_ps(a3, b1, c3);
        a3 = _mm512_set1_ps(A[3 * lda + k + 2]);
        c3 = _mm512_fmadd_ps(a3, b2, c3);
        a3 = _mm512_set1_ps(A[3 * lda + k + 3]);
        c3 = _mm512_fmadd_ps(a3, b3, c3);

        // 第4行 FMA
        __m512 a4 = _mm512_set1_ps(A[4 * lda + k]);
        c4 = _mm512_fmadd_ps(a4, b0, c4);
        a4 = _mm512_set1_ps(A[4 * lda + k + 1]);
        c4 = _mm512_fmadd_ps(a4, b1, c4);
        a4 = _mm512_set1_ps(A[4 * lda + k + 2]);
        c4 = _mm512_fmadd_ps(a4, b2, c4);
        a4 = _mm512_set1_ps(A[4 * lda + k + 3]);
        c4 = _mm512_fmadd_ps(a4, b3, c4);

        // 第5行 FMA
        __m512 a5 = _mm512_set1_ps(A[5 * lda + k]);
        c5 = _mm512_fmadd_ps(a5, b0, c5);
        a5 = _mm512_set1_ps(A[5 * lda + k + 1]);
        c5 = _mm512_fmadd_ps(a5, b1, c5);
        a5 = _mm512_set1_ps(A[5 * lda + k + 2]);
        c5 = _mm512_fmadd_ps(a5, b2, c5);
        a5 = _mm512_set1_ps(A[5 * lda + k + 3]);
        c5 = _mm512_fmadd_ps(a5, b3, c5);

        // 第6行 FMA
        __m512 a6 = _mm512_set1_ps(A[6 * lda + k]);
        c6 = _mm512_fmadd_ps(a6, b0, c6);
        a6 = _mm512_set1_ps(A[6 * lda + k + 1]);
        c6 = _mm512_fmadd_ps(a6, b1, c6);
        a6 = _mm512_set1_ps(A[6 * lda + k + 2]);
        c6 = _mm512_fmadd_ps(a6, b2, c6);
        a6 = _mm512_set1_ps(A[6 * lda + k + 3]);
        c6 = _mm512_fmadd_ps(a6, b3, c6);

        // 第7行 FMA
        __m512 a7 = _mm512_set1_ps(A[7 * lda + k]);
        c7 = _mm512_fmadd_ps(a7, b0, c7);
        a7 = _mm512_set1_ps(A[7 * lda + k + 1]);
        c7 = _mm512_fmadd_ps(a7, b1, c7);
        a7 = _mm512_set1_ps(A[7 * lda + k + 2]);
        c7 = _mm512_fmadd_ps(a7, b2, c7);
        a7 = _mm512_set1_ps(A[7 * lda + k + 3]);
        c7 = _mm512_fmadd_ps(a7, b3, c7);
    }

    // 处理剩余的K
    for (; k < K; ++k) {
        __m512 b_vec = b_aligned ? _mm512_load_ps(&B[k * ldb]) : _mm512_loadu_ps(&B[k * ldb]);
        __m512 a0 = _mm512_set1_ps(A[0 * lda + k]);
        __m512 a1 = _mm512_set1_ps(A[1 * lda + k]);
        __m512 a2 = _mm512_set1_ps(A[2 * lda + k]);
        __m512 a3 = _mm512_set1_ps(A[3 * lda + k]);
        __m512 a4 = _mm512_set1_ps(A[4 * lda + k]);
        __m512 a5 = _mm512_set1_ps(A[5 * lda + k]);
        __m512 a6 = _mm512_set1_ps(A[6 * lda + k]);
        __m512 a7 = _mm512_set1_ps(A[7 * lda + k]);
        c0 = _mm512_fmadd_ps(a0, b_vec, c0);
        c1 = _mm512_fmadd_ps(a1, b_vec, c1);
        c2 = _mm512_fmadd_ps(a2, b_vec, c2);
        c3 = _mm512_fmadd_ps(a3, b_vec, c3);
        c4 = _mm512_fmadd_ps(a4, b_vec, c4);
        c5 = _mm512_fmadd_ps(a5, b_vec, c5);
        c6 = _mm512_fmadd_ps(a6, b_vec, c6);
        c7 = _mm512_fmadd_ps(a7, b_vec, c7);
    }

    // 存储结果
    if (c_aligned) {
        _mm512_store_ps(&C[0 * ldc], c0);
        _mm512_store_ps(&C[1 * ldc], c1);
        _mm512_store_ps(&C[2 * ldc], c2);
        _mm512_store_ps(&C[3 * ldc], c3);
        _mm512_store_ps(&C[4 * ldc], c4);
        _mm512_store_ps(&C[5 * ldc], c5);
        _mm512_store_ps(&C[6 * ldc], c6);
        _mm512_store_ps(&C[7 * ldc], c7);
    } else {
        _mm512_storeu_ps(&C[0 * ldc], c0);
        _mm512_storeu_ps(&C[1 * ldc], c1);
        _mm512_storeu_ps(&C[2 * ldc], c2);
        _mm512_storeu_ps(&C[3 * ldc], c3);
        _mm512_storeu_ps(&C[4 * ldc], c4);
        _mm512_storeu_ps(&C[5 * ldc], c5);
        _mm512_storeu_ps(&C[6 * ldc], c6);
        _mm512_storeu_ps(&C[7 * ldc], c7);
    }
}

inline void gemm_avx512(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha = 1.0f, float beta = 0.0f)
{
    assert(A != nullptr && B != nullptr && C != nullptr);
    assert(M > 0 && N > 0 && K > 0);
    assert(lda >= K && ldb >= N && ldc >= N);

    // 初始化C
    if (beta == 0.0f) {
        for (int i = 0; i < M; ++i)
            for (int j = 0; j < N; ++j)
                C[i * ldc + j] = 0.0f;
    } else if (beta != 1.0f) {
        for (int i = 0; i < M; ++i)
            for (int j = 0; j < N; ++j)
                C[i * ldc + j] *= beta;
    }

    // 主循环：沿 M×N 做 8×16 分块
    int i = 0;
    for (; i <= M - GEMM_MICRO_M_AVX512; i += GEMM_MICRO_M_AVX512) {
        const float* A_tile = A + i * lda;
        float* C_tile = C + i * ldc;

        int j = 0;
        for (; j <= N - GEMM_MICRO_N_AVX512; j += GEMM_MICRO_N_AVX512) {
            gemm_micro_kernel_avx512(K, A_tile, lda, B + j, ldb, C_tile + j, ldc);
        }

        // N 方向余数
        for (int ii = 0; ii < GEMM_MICRO_M_AVX512; ++ii) {
            for (int jj = j; jj < N; ++jj) {
                float sum = 0.0f;
                for (int k = 0; k < K; ++k) {
                    sum += A_tile[ii * lda + k] * B[k * ldb + jj];
                }
                C_tile[ii * ldc + jj] += sum;
            }
        }
    }

    // M 方向余数
    for (; i < M; ++i) {
        for (int j = 0; j < N; ++j) {
            float sum = 0.0f;
            for (int k = 0; k < K; ++k) {
                sum += A[i * lda + k] * B[k * ldb + j];
            }
            C[i * ldc + j] += sum;
        }
    }

    // 处理 alpha
    if (alpha != 1.0f) {
        for (int i = 0; i < M; ++i)
            for (int j = 0; j < N; ++j)
                C[i * ldc + j] *= alpha;
    }
}

// ==============================================================================
// P2-E（2026-10-21）：half 操作数 GEMM 内核（B 为 IEEE binary16）
// ==============================================================================
//
// 形态：C[M x N] = alpha * A[M x K] * B_h[K x N] + beta * C，A/C 恒 fp32，
// B_h 为行主序 half 矩阵（元素 half；row r 起点 = Bh + r*ldb，ldb 以 half 计、
// ldb >= N）。packed uint32 字流（偶→低半字、奇→高半字，fp16.h 布局）在
// ldb 为偶数时可 reinterpret_cast<const uint16_t*> 直喂。
//
// 计算语义（方案 §5.5 降级形态，设计裁决②）：B_h 行在微核内经 AVX-512F
// _mm512_cvtph_ps 流式转换为 __m512 后走 fp32 FMA 累加——不物化 fp32 B 大缓冲。
// half→fp32 转换精确（binary16 ⊂ binary32），故与「先 unpack 成 fp32 再跑
// gemm_avx512」**逐位等价**：K 循环序、UNROLL=4 展开、逐行 FMA 链、余数标量序、
// alpha/beta 后处理全部与 gemm_avx512 同构（对拍由 test_gemm_f16 钉死）。
// A 侧（conv2d backward 的 dY）保持 fp32 零量化；累加器恒 fp32（C3/C4）。
//
// 为何不是原生 _mm512_madd_ph（如实登记，检查点 T2-p2e；2026-10-21 修复轮更正）：
// 本机硬件**无** AVX512-FP16（独立 CPUID 探针 CPUID.7.0 EDX=0x00000110 ⇒
// EDX.23=0；VFMADD231PH 执行实测 0xC000001D 非法指令），且 MSVC 工具链 14.44/14.51
// 的 zmmintrin.h 均未声明 _mm512_madd_ph（实测 /arch:AVX2 与 /arch:AVX512 下
// C3861），仅有累加器为 fp16 的 _mm512_fmadd_ph（违反 C3/C4 不可用）⇒ 硬件+工具链
// 双阻断，原生路线不可达，按方案 §5.5 明示降级（本机唯一合法分支）。未来挂回需
// 硬件（真 FP16 机器）与工具链（MSVC 补 intrinsic 或 GCC/Clang -mavx512fp16）双具备，
// 届时 native 路线可作为本内核「B 加载+乘加」原语的局部替换挂回同一分派点。
// （注：早期表述「本机硬件 AVX512-FP16=1（P0 探针已证）」为 P0 探针位误读所致，
//  已在 2026-10-21 修复轮更正——根因见 tests/ai/neural_network/cpu_fp16_probe.cpp。）

inline void gemm_f16_micro_avx512(
    int K,
    const float* A, int lda,
    const uint16_t* Bh, int ldb,
    float* C, int ldc)
{
    // 初始化累加器（8行 x 16列，fp32——C3/C4）
    __m512 c0 = _mm512_setzero_ps();
    __m512 c1 = _mm512_setzero_ps();
    __m512 c2 = _mm512_setzero_ps();
    __m512 c3 = _mm512_setzero_ps();
    __m512 c4 = _mm512_setzero_ps();
    __m512 c5 = _mm512_setzero_ps();
    __m512 c6 = _mm512_setzero_ps();
    __m512 c7 = _mm512_setzero_ps();

    // 展开K循环（每次处理4行 B）——顺序与 gemm_micro_kernel_avx512 逐指令同构
    int k = 0;
    constexpr int UNROLL = 4;

    for (; k <= K - UNROLL; k += UNROLL) {
        // B 行流式加载：32B half → 精确转换为 __m512（与 fp32 直载位级同值）
        __m512 b0 = _mm512_cvtph_ps(_mm256_loadu_si256(
            reinterpret_cast<const __m256i*>(&Bh[k * ldb])));
        __m512 b1 = _mm512_cvtph_ps(_mm256_loadu_si256(
            reinterpret_cast<const __m256i*>(&Bh[(k + 1) * ldb])));
        __m512 b2 = _mm512_cvtph_ps(_mm256_loadu_si256(
            reinterpret_cast<const __m256i*>(&Bh[(k + 2) * ldb])));
        __m512 b3 = _mm512_cvtph_ps(_mm256_loadu_si256(
            reinterpret_cast<const __m256i*>(&Bh[(k + 3) * ldb])));

        // 第0行 FMA
        __m512 a0 = _mm512_set1_ps(A[0 * lda + k]);
        c0 = _mm512_fmadd_ps(a0, b0, c0);
        a0 = _mm512_set1_ps(A[0 * lda + k + 1]);
        c0 = _mm512_fmadd_ps(a0, b1, c0);
        a0 = _mm512_set1_ps(A[0 * lda + k + 2]);
        c0 = _mm512_fmadd_ps(a0, b2, c0);
        a0 = _mm512_set1_ps(A[0 * lda + k + 3]);
        c0 = _mm512_fmadd_ps(a0, b3, c0);

        // 第1行 FMA
        __m512 a1 = _mm512_set1_ps(A[1 * lda + k]);
        c1 = _mm512_fmadd_ps(a1, b0, c1);
        a1 = _mm512_set1_ps(A[1 * lda + k + 1]);
        c1 = _mm512_fmadd_ps(a1, b1, c1);
        a1 = _mm512_set1_ps(A[1 * lda + k + 2]);
        c1 = _mm512_fmadd_ps(a1, b2, c1);
        a1 = _mm512_set1_ps(A[1 * lda + k + 3]);
        c1 = _mm512_fmadd_ps(a1, b3, c1);

        // 第2行 FMA
        __m512 a2 = _mm512_set1_ps(A[2 * lda + k]);
        c2 = _mm512_fmadd_ps(a2, b0, c2);
        a2 = _mm512_set1_ps(A[2 * lda + k + 1]);
        c2 = _mm512_fmadd_ps(a2, b1, c2);
        a2 = _mm512_set1_ps(A[2 * lda + k + 2]);
        c2 = _mm512_fmadd_ps(a2, b2, c2);
        a2 = _mm512_set1_ps(A[2 * lda + k + 3]);
        c2 = _mm512_fmadd_ps(a2, b3, c2);

        // 第3行 FMA
        __m512 a3 = _mm512_set1_ps(A[3 * lda + k]);
        c3 = _mm512_fmadd_ps(a3, b0, c3);
        a3 = _mm512_set1_ps(A[3 * lda + k + 1]);
        c3 = _mm512_fmadd_ps(a3, b1, c3);
        a3 = _mm512_set1_ps(A[3 * lda + k + 2]);
        c3 = _mm512_fmadd_ps(a3, b2, c3);
        a3 = _mm512_set1_ps(A[3 * lda + k + 3]);
        c3 = _mm512_fmadd_ps(a3, b3, c3);

        // 第4行 FMA
        __m512 a4 = _mm512_set1_ps(A[4 * lda + k]);
        c4 = _mm512_fmadd_ps(a4, b0, c4);
        a4 = _mm512_set1_ps(A[4 * lda + k + 1]);
        c4 = _mm512_fmadd_ps(a4, b1, c4);
        a4 = _mm512_set1_ps(A[4 * lda + k + 2]);
        c4 = _mm512_fmadd_ps(a4, b2, c4);
        a4 = _mm512_set1_ps(A[4 * lda + k + 3]);
        c4 = _mm512_fmadd_ps(a4, b3, c4);

        // 第5行 FMA
        __m512 a5 = _mm512_set1_ps(A[5 * lda + k]);
        c5 = _mm512_fmadd_ps(a5, b0, c5);
        a5 = _mm512_set1_ps(A[5 * lda + k + 1]);
        c5 = _mm512_fmadd_ps(a5, b1, c5);
        a5 = _mm512_set1_ps(A[5 * lda + k + 2]);
        c5 = _mm512_fmadd_ps(a5, b2, c5);
        a5 = _mm512_set1_ps(A[5 * lda + k + 3]);
        c5 = _mm512_fmadd_ps(a5, b3, c5);

        // 第6行 FMA
        __m512 a6 = _mm512_set1_ps(A[6 * lda + k]);
        c6 = _mm512_fmadd_ps(a6, b0, c6);
        a6 = _mm512_set1_ps(A[6 * lda + k + 1]);
        c6 = _mm512_fmadd_ps(a6, b1, c6);
        a6 = _mm512_set1_ps(A[6 * lda + k + 2]);
        c6 = _mm512_fmadd_ps(a6, b2, c6);
        a6 = _mm512_set1_ps(A[6 * lda + k + 3]);
        c6 = _mm512_fmadd_ps(a6, b3, c6);

        // 第7行 FMA
        __m512 a7 = _mm512_set1_ps(A[7 * lda + k]);
        c7 = _mm512_fmadd_ps(a7, b0, c7);
        a7 = _mm512_set1_ps(A[7 * lda + k + 1]);
        c7 = _mm512_fmadd_ps(a7, b1, c7);
        a7 = _mm512_set1_ps(A[7 * lda + k + 2]);
        c7 = _mm512_fmadd_ps(a7, b2, c7);
        a7 = _mm512_set1_ps(A[7 * lda + k + 3]);
        c7 = _mm512_fmadd_ps(a7, b3, c7);
    }

    // 处理剩余的K
    for (; k < K; ++k) {
        __m512 b_vec = _mm512_cvtph_ps(_mm256_loadu_si256(
            reinterpret_cast<const __m256i*>(&Bh[k * ldb])));
        __m512 a0 = _mm512_set1_ps(A[0 * lda + k]);
        __m512 a1 = _mm512_set1_ps(A[1 * lda + k]);
        __m512 a2 = _mm512_set1_ps(A[2 * lda + k]);
        __m512 a3 = _mm512_set1_ps(A[3 * lda + k]);
        __m512 a4 = _mm512_set1_ps(A[4 * lda + k]);
        __m512 a5 = _mm512_set1_ps(A[5 * lda + k]);
        __m512 a6 = _mm512_set1_ps(A[6 * lda + k]);
        __m512 a7 = _mm512_set1_ps(A[7 * lda + k]);
        c0 = _mm512_fmadd_ps(a0, b_vec, c0);
        c1 = _mm512_fmadd_ps(a1, b_vec, c1);
        c2 = _mm512_fmadd_ps(a2, b_vec, c2);
        c3 = _mm512_fmadd_ps(a3, b_vec, c3);
        c4 = _mm512_fmadd_ps(a4, b_vec, c4);
        c5 = _mm512_fmadd_ps(a5, b_vec, c5);
        c6 = _mm512_fmadd_ps(a6, b_vec, c6);
        c7 = _mm512_fmadd_ps(a7, b_vec, c7);
    }

    // 存储结果（恒非对齐安全存储；与对齐/非对齐分支位级同值）
    _mm512_storeu_ps(&C[0 * ldc], c0);
    _mm512_storeu_ps(&C[1 * ldc], c1);
    _mm512_storeu_ps(&C[2 * ldc], c2);
    _mm512_storeu_ps(&C[3 * ldc], c3);
    _mm512_storeu_ps(&C[4 * ldc], c4);
    _mm512_storeu_ps(&C[5 * ldc], c5);
    _mm512_storeu_ps(&C[6 * ldc], c6);
    _mm512_storeu_ps(&C[7 * ldc], c7);
}

inline void gemm_f16_avx512(
    int M, int N, int K,
    const float* A, int lda,
    const uint16_t* Bh, int ldb,
    float* C, int ldc,
    float alpha = 1.0f, float beta = 0.0f)
{
    assert(A != nullptr && Bh != nullptr && C != nullptr);
    assert(M > 0 && N > 0 && K > 0);
    assert(lda >= K && ldb >= N && ldc >= N);

    // 初始化C
    if (beta == 0.0f) {
        for (int i = 0; i < M; ++i)
            for (int j = 0; j < N; ++j)
                C[i * ldc + j] = 0.0f;
    } else if (beta != 1.0f) {
        for (int i = 0; i < M; ++i)
            for (int j = 0; j < N; ++j)
                C[i * ldc + j] *= beta;
    }

    // 主循环：沿 M×N 做 8×16 分块（与 gemm_avx512 同构）
    int i = 0;
    for (; i <= M - GEMM_MICRO_M_AVX512; i += GEMM_MICRO_M_AVX512) {
        const float* A_tile = A + i * lda;
        float* C_tile = C + i * ldc;

        int j = 0;
        for (; j <= N - GEMM_MICRO_N_AVX512; j += GEMM_MICRO_N_AVX512) {
            gemm_f16_micro_avx512(K, A_tile, lda, Bh + j, ldb, C_tile + j, ldc);
        }

        // N 方向余数（标量序与 gemm_avx512 一致；half 解码 = fp16.h 单源）
        for (int ii = 0; ii < GEMM_MICRO_M_AVX512; ++ii) {
            for (int jj = j; jj < N; ++jj) {
                float sum = 0.0f;
                for (int kk = 0; kk < K; ++kk) {
                    sum += A_tile[ii * lda + kk] *
                           half_bits_to_float(Bh[kk * ldb + jj]);
                }
                C_tile[ii * ldc + jj] += sum;
            }
        }
    }

    // M 方向余数
    for (; i < M; ++i) {
        for (int j = 0; j < N; ++j) {
            float sum = 0.0f;
            for (int kk = 0; kk < K; ++kk) {
                sum += A[i * lda + kk] * half_bits_to_float(Bh[kk * ldb + j]);
            }
            C[i * ldc + j] += sum;
        }
    }

    // 处理 alpha
    if (alpha != 1.0f) {
        for (int i2 = 0; i2 < M; ++i2)
            for (int j2 = 0; j2 < N; ++j2)
                C[i2 * ldc + j2] *= alpha;
    }
}

} // namespace detail

// ==============================================================================
// 高级 GEMM 接口（带自动路由）
// ==============================================================================

// 前向声明
enum class GemmImpl;
class CPUDispatch;

// 主入口：C[M x N] = alpha * A[M x K] * B[K x N] + beta * C[M x N]
// 使用 CPUDispatch 缓存的路由结果自动选择实现
gemm_result gemm(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha = 1.0f,
    float beta = 0.0f,
    const char* phase = "");

// 指定实现的 GEMM（可用于测试或强制选择）
gemm_result gemm_with_impl(
    GemmImpl impl,
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha = 1.0f,
    float beta = 0.0f);

// 各实现版本的独立入口（可直接调用，用于测试）
gemm_result gemm_naive(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha = 1.0f,
    float beta = 0.0f);

gemm_result gemm_sse(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha = 1.0f,
    float beta = 0.0f);

gemm_result gemm_avx2(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha = 1.0f,
    float beta = 0.0f);

gemm_result gemm_avx512(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha = 1.0f,
    float beta = 0.0f);

// ==============================================================================
// 行块并行 GEMM（Phase 2-P2-A）—— 位级等价于单线程版
// ==============================================================================
//
// 按 M 行块切分到 runtime::thread_pool 并行，块大小为微核 M 的整数倍
// （末块可余），每个块调用与单线程入口【同一份】 gemm_with_impl 代码体
// （同一 TU 单实例化）——每行点积的 K 循环顺序、N 余数标量序、alpha/beta
// 行局部后处理、微核对齐判定（B+j / C+i*ldc+j 绝对地址）全部不变，
// 仅改「何时算」⇒ mt vs 同实现 st 逐位一致（detect_head T4-R1 同款论证）。
//
// 嵌套防过载（三层回退，任一命中即走单线程同序执行）：
//   1. runtime::in_pool_task() —— 池任务内（detect_head 链任务 / 调度器子任务 /
//      本函数自己的块任务）再提交并等待会过载甚至死锁 ⇒ 强制单线程；
//   2. 线程池未初始化 ⇒ 单线程；
//   3. M*N*K < 64³ 内部阈值 ⇒ 单线程（避免小矩阵池开销）。
// 另有故障回退 env：MYLIB_GEMM_MT=0 关闭并行（RHI_* 同款，不进 TrainConfig）。
//
// 路由：gemm() 缺省仍单线程；本入口为显式 MT，选择性接入 CPU 反向热路径
// （conv2d backward 的 dW/dX GEMM；detect_head 链体内经守卫自动回退单线程）。
//
// out_blocks：观测面（测试/诊断）——本调用实际并行块数，1 即回退单线程。
gemm_result gemm_mt(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha = 1.0f,
    float beta = 0.0f,
    int* out_blocks = nullptr);

// ==============================================================================
// T4a：推理路径算子内并行接线（intra-op hint）
// ==============================================================================
//
// 语义：把「本线程接下来执行的算子内 GEMM 最多并行到多少个子任务」做成**线程局部**
// 提示；`gemm()` 在提示 > 1 时改走 `gemm_mt`（按 M 行块切分到全局线程池）。
//
// 为什么算术结果不变（C3 ≤1e-5 的落地依据）：
//   gemm_mt 的块体调用与单线程入口**同一份** gemm_with_impl 代码体，块边界取微核
//   M 的整数倍 ⇒ 每行点积的 K 循环顺序、N 余数标量序、alpha/beta 行局部后处理、
//   微核对齐判定全部逐位不变，只有「何时算」变了。故 intra-op 开启前后**逐位一致**，
//   不是「误差在容差内」，而是位级相同（论证同 gemm_mt 声明处，交 test_parallel_inference
//   的 V1/V2 对拍与 test_gemm_mt 的 mt-vs-st 对拍双钉）。
//
// 三层回退仍由 gemm_mt 自身负责（env MYLIB_GEMM_MT=0 / in_pool_task 嵌套防过载 /
// 池未初始化 / M*N*K < 64³）：本提示只表达「允许并行的子任务数上限」，不改变任何回退判据。
// 嵌套防过载是硬约束——池任务上下文内本提示**不生效**（gemm_mt 会落单线程），
// 该退化由 ParallelInferenceEngine 统计（intraop_degraded_nodes）如实上报。
//
// 作用域必须包住整个算子 forward：提示按线程生效，同一个 forward 内的多段 GEMM 共享它。
void set_intraop_subtasks(int n);   // n<=1 关闭；仅对当前线程生效
int  intraop_subtasks();            // 当前线程的提示值（缺省 0）

// RAII 作用域（保存/恢复上一值，支持嵌套；析构后线程回到进入前的提示）
class intraop_subtask_scope {
public:
    explicit intraop_subtask_scope(int n) noexcept;
    ~intraop_subtask_scope() noexcept;
    intraop_subtask_scope(const intraop_subtask_scope&) = delete;
    intraop_subtask_scope& operator=(const intraop_subtask_scope&) = delete;
    intraop_subtask_scope(intraop_subtask_scope&&) = delete;
    intraop_subtask_scope& operator=(intraop_subtask_scope&&) = delete;
private:
    int prev_;
};

// 观测面（测试/诊断）：提示生效的累计次数与并行块数峰值。
// parallel_calls：因提示 >1 且实际并行块数 >1 的次数（= 真的用了算子内多线程）；
// fallback_calls：因提示 >1 但被回退（池上下文/池未初始化/规模不足）的次数；
// peak_blocks：观测到的并行块数峰值（1 表示从未真正并行）。
struct intraop_gemm_stats {
    uint64_t parallel_calls = 0;
    uint64_t fallback_calls = 0;
    uint64_t peak_blocks = 0;
};
intraop_gemm_stats get_intraop_gemm_stats();
void reset_intraop_gemm_stats();

// ==============================================================================
// P2-E（2026-10-21）：half 操作数 GEMM 入口（B 为 IEEE binary16，A/C 恒 fp32）
// ==============================================================================
//
// 语义：C[M x N] = alpha * A[M x K] * B_h[K x N] + beta * C。
//   - A：fp32，行主序，lda >= K（元素计）；
//   - B_h：half（IEEE binary16）行主序，ldb >= N（**half 元素计**）。packed
//     uint32 字流（fp16.h 布局：偶→低半字、奇→高半字）在矩阵行 stride 为偶数
//     时可 reinterpret_cast<const uint16_t*> 直接喂入；
//   - C：fp32，行主序，ldc >= N（元素计）。累加器恒 fp32（C3/C4 合规）。
//
// 分派与回退（设计裁决②，方案 §5.5）：
//   - native（gemm_f16_native_available()==true）：detail::gemm_f16_avx512——
//     B_h 行经 AVX-512F vcvtph2ps 流式转换 + fp32 FMA 累加，与「unpack 成 fp32
//     再跑 gemm_avx512」逐位等价（见内核头注）；
//   - 回退（无 AVX-512 / env 关断 / 测试强制）：B_h 解包成 fp32 临时（行距 N）
//     后走既有 gemm_with_impl 路由——任何机器正确，仅多一次瞬态转换。
//   原生 _mm512_madd_ph 路线被本工具链阻断的证据见 detail 内核头注与检查点。
//
// 故障回退 env：MYLIB_GEMM_F16=0 强制走回退路线（MYLIB_GEMM_MT 同款，不进
// TrainConfig 面，C1b）。gemm_f16_set_force_fallback 为测试/诊断钩子
// （CPUDispatch::set_gemm_impl 同款先例）：true 强制回退，false 复位。
bool gemm_f16_native_available();
void gemm_f16_set_force_fallback(bool force);

gemm_result gemm_f16(
    int M, int N, int K,
    const float* A, int lda,
    const uint16_t* Bh, int ldb,
    float* C, int ldc,
    float alpha = 1.0f,
    float beta = 0.0f);

// 行块并行 half 操作数 GEMM（gemm_mt 的 P2-E 对偶）：按 M 行块切池，块体调用
// gemm_f16（与单线程同一份代码体）⇒ mt vs st 逐位一致；三层回退（env
// MYLIB_GEMM_MT=0 / in_pool_task 嵌套守卫 / 池未初始化 / 64³ 阈值）与
// gemm_mt 完全同源，任一命中即单线程同序执行。out_blocks 语义同 gemm_mt。
gemm_result gemm_mt_f16(
    int M, int N, int K,
    const float* A, int lda,
    const uint16_t* Bh, int ldb,
    float* C, int ldc,
    float alpha = 1.0f,
    float beta = 0.0f,
    int* out_blocks = nullptr);

// ==============================================================================
// 辅助矩阵运算
// ==============================================================================

// 矩阵转置
void transpose_matrix(
    int rows, int cols,
    const float* src, int src_stride,
    float* dst, int dst_stride);

// 矩阵逐元素加法
void matrix_add(
    int M, int N,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc);

// 广播偏置加法（bias[i] 加到第 i 行所有列）
void add_bias_to_matrix(
    int M, int N,
    float* matrix, int ldc,
    const float* bias);

// 矩阵标量乘法
void matrix_scale(
    int M, int N,
    const float* A, int lda,
    float alpha,
    float* C, int ldc);

} // namespace AI::neural_network::core
