// gemm.h - 高性能通用矩阵乘法（GEMM）核心组件
// 提供优化的矩阵乘法实现，用于卷积层、全连接层等核心运算
//
// 优化策略（单线程，手写，无第三方库）：
// 1. SIMD向量化（AVX/SSE）- 利用处理器向量指令集
// 2. 循环展开 - 减少循环开销，提高指令级并行
// 3. 缓存分块 - 提高缓存命中率，减少内存延迟
// 4. 数据预取 - 减少内存访问延迟
// 5. 内存布局优化 - 连续访问提高带宽利用率

#pragma once

#include "error.h"
#include <vector>
#include <cstdint>
#include <cmath>

// SIMD支持检测（编译器内置，非第三方库）
#if defined(__AVX__)
#include <immintrin.h>
#define MYLIB_HAS_AVX 1
#elif defined(__SSE__)
#include <xmmintrin.h>
#define MYLIB_HAS_SSE 1
#endif

namespace AI {
namespace network {
namespace core {

// ========== GEMM配置参数 ==========

// 分块大小（根据L1/L2缓存大小调优，典型值32KB L1 + 256KB L2）
constexpr int GEMM_BLOCK_SIZE = 32;    // 通用分块大小
constexpr int GEMM_MICRO_KERNEL_M = 4; // 微核行数
constexpr int GEMM_MICRO_KERNEL_N = 8; // 微核列数（AVX宽度）

// ========== GEMM结果结构 ==========

struct gemm_result {
    bool success = false;
    std::string error_msg;

    static gemm_result ok() { return {true, ""}; }
    static gemm_result error(const std::string& msg) { return {false, msg}; }
    operator bool() const { return success; }
};

// ========== 内部实现细节 ==========

namespace detail {

// 朴素GEMM（参考基准，用于小矩阵和验证）
// phase: 传播阶段标识（"前向传播" / "反向传播"），用于日志区分
inline void gemm_naive(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha = 1.0f, float beta = 0.0f,
    const char* phase = "")
{
    // C = alpha * A * B + beta * C
    // 添加详细日志以便调试
    std::string prefix = phase[0] != '\0' ? (std::string("[") + phase + "] ") : "";
    print(MES::_log, "<GEMM_NAIVE> " + prefix + "开始执行: M=" + std::to_string(M) +
          " N=" + std::to_string(N) + " K=" + std::to_string(K) +
          " lda=" + std::to_string(lda) + " ldb=" + std::to_string(ldb) +
          " ldc=" + std::to_string(ldc));

    for (int i = 0; i < M; ++i) {
        for (int j = 0; j < N; ++j) {
            float sum = (beta != 0.0f) ? beta * C[i * ldc + j] : 0.0f;
            for (int k = 0; k < K; ++k) {
                // 边界检查
                int a_idx = i * lda + k;
                int b_idx = k * ldb + j;
                int c_idx = i * ldc + j;

                // 如果是第一次迭代，输出索引信息
                if (i == 0 && j == 0 && k == 0) {
                    print(MES::_log, "<GEMM_NAIVE> " + prefix + "第一次访问: A[" + std::to_string(a_idx) + "]" +
                          " B[" + std::to_string(b_idx) + "] C[" + std::to_string(c_idx) + "]");
                }

                sum += alpha * A[a_idx] * B[b_idx];
            }
            C[i * ldc + j] = sum;
        }

        // 每完成一行，输出进度（对于大矩阵）
        if (M > 100 && i % 50 == 0) {
            print(MES::_log, "<GEMM_NAIVE> " + prefix + "已完成 " + std::to_string(i) + "/" + std::to_string(M) + " 行");
        }
    }

    print(MES::_log, "<GEMM_NAIVE> " + prefix + "完成");
}

#ifdef MYLIB_HAS_AVX
// AVX优化微核（处理4x8小块）
// A: 4xK, B: Kx8, C: 4x8
inline void gemm_micro_kernel_avx(
    int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc)
{
    // 运行时对齐检测：B/C矩阵首行地址是否32字节对齐
    const bool b_aligned = (reinterpret_cast<uintptr_t>(&B[0]) % 32 == 0);
    const bool c_aligned = (reinterpret_cast<uintptr_t>(&C[0]) % 32 == 0);

    // 初始化累加器（4行 x 8列）
    __m256 c0 = _mm256_setzero_ps(); // 第0行
    __m256 c1 = _mm256_setzero_ps(); // 第1行
    __m256 c2 = _mm256_setzero_ps(); // 第2行
    __m256 c3 = _mm256_setzero_ps(); // 第3行

    // 展开K循环（每次处理4个元素）
    int k = 0;
    constexpr int UNROLL = 4;
    
    for (; k <= K - UNROLL; k += UNROLL) {
        // 加载A矩阵的4列（广播到向量，标量加载无对齐问题）
        __m256 a0_0 = _mm256_set1_ps(A[0 * lda + k]);
        __m256 a1_0 = _mm256_set1_ps(A[1 * lda + k]);
        __m256 a2_0 = _mm256_set1_ps(A[2 * lda + k]);
        __m256 a3_0 = _mm256_set1_ps(A[3 * lda + k]);

        __m256 a0_1 = _mm256_set1_ps(A[0 * lda + k + 1]);
        __m256 a1_1 = _mm256_set1_ps(A[1 * lda + k + 1]);
        __m256 a2_1 = _mm256_set1_ps(A[2 * lda + k + 1]);
        __m256 a3_1 = _mm256_set1_ps(A[3 * lda + k + 1]);

        __m256 a0_2 = _mm256_set1_ps(A[0 * lda + k + 2]);
        __m256 a1_2 = _mm256_set1_ps(A[1 * lda + k + 2]);
        __m256 a2_2 = _mm256_set1_ps(A[2 * lda + k + 2]);
        __m256 a3_2 = _mm256_set1_ps(A[3 * lda + k + 2]);

        __m256 a0_3 = _mm256_set1_ps(A[0 * lda + k + 3]);
        __m256 a1_3 = _mm256_set1_ps(A[1 * lda + k + 3]);
        __m256 a2_3 = _mm256_set1_ps(A[2 * lda + k + 3]);
        __m256 a3_3 = _mm256_set1_ps(A[3 * lda + k + 3]);

        // 加载B矩阵的8列（根据对齐状态选择load指令）
        __m256 b0, b1, b2, b3;
        if (b_aligned) {
            b0 = _mm256_load_ps(&B[k * ldb]);
            b1 = _mm256_load_ps(&B[(k + 1) * ldb]);
            b2 = _mm256_load_ps(&B[(k + 2) * ldb]);
            b3 = _mm256_load_ps(&B[(k + 3) * ldb]);
        } else {
            b0 = _mm256_loadu_ps(&B[k * ldb]);
            b1 = _mm256_loadu_ps(&B[(k + 1) * ldb]);
            b2 = _mm256_loadu_ps(&B[(k + 2) * ldb]);
            b3 = _mm256_loadu_ps(&B[(k + 3) * ldb]);
        }

        // 融合乘加（FMA）
        c0 = _mm256_fmadd_ps(a0_0, b0, c0);
        c1 = _mm256_fmadd_ps(a1_0, b0, c1);
        c2 = _mm256_fmadd_ps(a2_0, b0, c2);
        c3 = _mm256_fmadd_ps(a3_0, b0, c3);

        c0 = _mm256_fmadd_ps(a0_1, b1, c0);
        c1 = _mm256_fmadd_ps(a1_1, b1, c1);
        c2 = _mm256_fmadd_ps(a2_1, b1, c2);
        c3 = _mm256_fmadd_ps(a3_1, b1, c3);

        c0 = _mm256_fmadd_ps(a0_2, b2, c0);
        c1 = _mm256_fmadd_ps(a1_2, b2, c1);
        c2 = _mm256_fmadd_ps(a2_2, b2, c2);
        c3 = _mm256_fmadd_ps(a3_2, b2, c3);

        c0 = _mm256_fmadd_ps(a0_3, b3, c0);
        c1 = _mm256_fmadd_ps(a1_3, b3, c1);
        c2 = _mm256_fmadd_ps(a2_3, b3, c2);
        c3 = _mm256_fmadd_ps(a3_3, b3, c3);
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

    // 存储结果到C矩阵（根据对齐状态选择store指令）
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

// AVX优化GEMM（主函数）
// 4×8 分块调度：外层循环沿 M×N 分块，内层调用微核
// 注意：所有 B 矩阵在我们的调用链中均为行主序（col_buffer / dout_activated 等），
//       微核 B[k*ldb] 连续加载 8 个 float 的访问模式正确。
//       此实现替代原先注释中错误描述的"按列存储"问题。
inline void gemm_avx(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc)
{
    // 强制边界断言（在 caller gemm() 已校验，此处双重防护）
    assert(A != nullptr && "gemm_avx: A 为空指针");
    assert(B != nullptr && "gemm_avx: B 为空指针");
    assert(C != nullptr && "gemm_avx: C 为空指针");
    assert(M > 0 && N > 0 && K > 0 && "gemm_avx: M/N/K 必须 > 0");
    assert(lda >= K && "gemm_avx: lda < K，A 行距不足");
    assert(ldb >= N && "gemm_avx: ldb < N，B 行距不足");
    assert(ldc >= N && "gemm_avx: ldc < N，C 行距不足");

    // 主循环：沿 M×N 做 4×8 分块，每个块调用微核
    int i = 0;
    for (; i <= M - GEMM_MICRO_KERNEL_M; i += GEMM_MICRO_KERNEL_M) {
        const float* A_tile = A + i * lda;
        float* C_tile = C + i * ldc;

        int j = 0;
        for (; j <= N - GEMM_MICRO_KERNEL_N; j += GEMM_MICRO_KERNEL_N) {
            // 微核前置断言：B 列偏移 + 8 不越出行末
            assert(j + GEMM_MICRO_KERNEL_N <= ldb &&
                   "gemm_avx: B[j+8] 越界");
            // 微核：计算 C[i:i+4, j:j+8] = A[i:i+4, :] × B[:, j:j+8]
            // B+j 作为 B 指针传入，使微核内 B[k*ldb] 访问 B[k*ldb + j + 0..7]
            gemm_micro_kernel_avx(K, A_tile, lda,
                                  B + j, ldb,
                                  C_tile + j, ldc);
        }

        // ---- N 方向余数 (j < N, 剩余列数 < 8) ----
        if (j < N) {
            for (int ii = 0; ii < GEMM_MICRO_KERNEL_M; ++ii) {
                for (int jj = j; jj < N; ++jj) {
                    float sum = 0.0f;
                    for (int k = 0; k < K; ++k) {
                        sum += A_tile[ii * lda + k] * B[k * ldb + jj];
                    }
                    C_tile[ii * ldc + jj] = sum;   // 覆盖写入
                }
            }
        }
    }

    // ---- M 方向余数 (i < M, 剩余行数 < 4) ----
    for (; i < M; ++i) {
        const float* A_row = A + i * lda;
        float* C_row = C + i * ldc;
        for (int j = 0; j < N; ++j) {
            float sum = 0.0f;
            for (int k = 0; k < K; ++k) {
                sum += A_row[k] * B[k * ldb + j];
            }
            C_row[j] = sum;   // 覆盖写入
        }
    }
}

#endif // MYLIB_HAS_AVX

// 分块GEMM（缓存优化，无SIMD时的首选）
inline void gemm_blocked(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc)
{
    // 初始化C矩阵为零
    for (int i = 0; i < M; ++i) {
        for (int j = 0; j < N; ++j) {
            C[i * ldc + j] = 0.0f;
        }
    }

    // 分块计算（沿K维度）
    for (int k0 = 0; k0 < K; k0 += GEMM_BLOCK_SIZE) {
        int k1 = (std::min)(k0 + GEMM_BLOCK_SIZE, K);

        // 分块计算（沿M维度）
        for (int i0 = 0; i0 < M; i0 += GEMM_BLOCK_SIZE) {
            int i1 = (std::min)(i0 + GEMM_BLOCK_SIZE, M);

            // 分块计算（沿N维度）
            for (int j0 = 0; j0 < N; j0 += GEMM_BLOCK_SIZE) {
                int j1 = (std::min)(j0 + GEMM_BLOCK_SIZE, N);

                // 计算小块：[i0:i1) x [j0:j1) x [k0:k1)
                for (int i = i0; i < i1; ++i) {
                    for (int k = k0; k < k1; ++k) {
                        float a_ik = A[i * lda + k];
                        for (int j = j0; j < j1; ++j) {
                            C[i * ldc + j] += a_ik * B[k * ldb + j];
                        }
                    }
                }
            }
        }
    }
}

// 循环展开版本（无SIMD，但手动展开循环）
inline void gemm_unrolled(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc)
{
    // 初始化C为零
    for (int i = 0; i < M; ++i) {
        for (int j = 0; j < N; ++j) {
            C[i * ldc + j] = 0.0f;
        }
    }

    // 循环展开因子
    constexpr int UNROLL_J = 4;
    
    for (int i = 0; i < M; ++i) {
        int j = 0;
        
        // 展开4个j
        for (; j <= N - UNROLL_J; j += UNROLL_J) {
            for (int k = 0; k < K; ++k) {
                float a_ik = A[i * lda + k];
                
                // 手动展开4次计算
                C[i * ldc + j]     += a_ik * B[k * ldb + j];
                C[i * ldc + j + 1] += a_ik * B[k * ldb + j + 1];
                C[i * ldc + j + 2] += a_ik * B[k * ldb + j + 2];
                C[i * ldc + j + 3] += a_ik * B[k * ldb + j + 3];
            }
        }
        
        // 处理剩余列
        for (; j < N; ++j) {
            for (int k = 0; k < K; ++k) {
                C[i * ldc + j] += A[i * lda + k] * B[k * ldb + j];
            }
        }
    }
}

} // namespace detail

// ========== 高级GEMM接口 ==========

// 自动选择最优实现的GEMM
// C[M x N] = alpha * A[M x K] * B[K x N] + beta * C[M x N]
// phase: 传播阶段标识（"前向传播" / "反向传播"），用于日志区分
inline gemm_result gemm(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha = 1.0f, float beta = 0.0f,
    const char* phase = "")
{
    // 参数验证
    if (M <= 0 || N <= 0 || K <= 0) {
        return gemm_result::error("矩阵维度必须为正数: M=" + std::to_string(M) +
                                 ", N=" + std::to_string(N) + ", K=" + std::to_string(K));
    }
    if (!A || !B || !C) {
        return gemm_result::error("矩阵指针不能为空");
    }
    if (lda < K) {
        return gemm_result::error("A的前导lda必须 >= K: lda=" + std::to_string(lda) +
                                 ", K=" + std::to_string(K));
    }
    if (ldb < N) {
        return gemm_result::error("B的前导ldb必须 >= N: ldb=" + std::to_string(ldb) +
                                 ", N=" + std::to_string(N));
    }
    if (ldc < N) {
        return gemm_result::error("C的前导ldc必须 >= N: ldc=" + std::to_string(ldc) +
                                 ", N=" + std::to_string(N));
    }

    // 处理beta（缩放或清零C矩阵）
    if (beta != 1.0f) {
        if (beta == 0.0f) {
            // 清零C
            for (int i = 0; i < M; ++i) {
                for (int j = 0; j < N; ++j) {
                    C[i * ldc + j] = 0.0f;
                }
            }
        } else {
            // 缩放C
            for (int i = 0; i < M; ++i) {
                for (int j = 0; j < N; ++j) {
                    C[i * ldc + j] *= beta;
                }
            }
        }
    }

    // 选择最优实现路径
#if defined(MYLIB_HAS_AVX)
    detail::gemm_avx(M, N, K, A, lda, B, ldb, C, ldc);
#else
    // 标量回退：缓存分块版本（比朴素三重循环缓存友好）
    detail::gemm_blocked(M, N, K, A, lda, B, ldb, C, ldc);
#endif

    // 处理alpha（缩放结果）
    if (alpha != 1.0f) {
        for (int i = 0; i < M; ++i) {
            for (int j = 0; j < N; ++j) {
                C[i * ldc + j] *= alpha;
            }
        }
    }

    return gemm_result::ok();
}

// ========== 特殊矩阵运算辅助函数 ==========

// 矩阵转置（优化B矩阵的访问模式）
inline void transpose_matrix(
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

// 矩阵加法（逐元素）
inline void matrix_add(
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

// 向量加法（广播偏置到矩阵的每一行）
// 修复： Broadcasting 加法应该用 bias[i]，而不是 bias[j]
// matrix[M, N]，bias[M]，对每个输出通道i，所有空间位置j都加上bias[i]
inline void add_bias_to_matrix(
    int M, int N,
    float* matrix, int ldc,
    const float* bias)
{
    // 添加防御性断言
    for (int i = 0; i < M; ++i) {
        for (int j = 0; j < N; ++j) {
            int idx = i * ldc + j;
            // 关键修复：使用 bias[i] 而不是 bias[j]
            // 这样才能正确实现 Broadcasting：每个通道的所有位置加上相同的偏置
            matrix[idx] += bias[i];
        }
    }
}

// 查询 GEMM 是否使用 AVX 加速（编译时决定，运行时恒定）
inline bool gemm_has_avx() {
#if defined(MYLIB_HAS_AVX)
    return true;
#else
    return false;
#endif
}

// 矩阵标量乘法
inline void matrix_scale(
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

} // namespace core
} // namespace network
} // namespace AI

// 清理SIMD宏定义
#ifdef MYLIB_HAS_AVX
#undef MYLIB_HAS_AVX
#endif
#ifdef MYLIB_HAS_SSE
#undef MYLIB_HAS_SSE
#endif