// test_gemm.cpp - GEMM 核心组件单元测试
//
// 测试内容：
// - 各 SIMD 实现的正确性（与朴素实现对比）
// - 自动路由功能（CPUDispatch 选择最佳实现）
// - 性能对比（各实现耗时对比）
// - 边界条件（小矩阵、非对齐、alpha/beta 参数）
// - 辅助矩阵运算

#include "debug/test.hpp"
#include "AI/neural_network/core/gemm.h"
#include "AI/neural_network/core/cpu_dispatch.h"

#include <vector>
#include <cmath>
#include <chrono>
#include <cstring>
#include <cstdlib>
#include <iostream>

using namespace AI::neural_network::core;

// ==============================================================================
// 测试夹具
// ==============================================================================

class gemm_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        // 确保 CPUDispatch 已初始化
        CPUDispatch::instance().init();
    }

    void tear_down() override {}

    // 生成随机矩阵
    static std::vector<float> random_matrix(int rows, int cols, float scale = 1.0f) {
        std::vector<float> mat(rows * cols);
        for (int i = 0; i < rows * cols; ++i) {
            mat[i] = (static_cast<float>(std::rand()) / RAND_MAX - 0.5f) * scale;
        }
        return mat;
    }

    // 参考实现（朴素 GEMM）
    static void reference_gemm(
        int M, int N, int K,
        const float* A, int lda,
        const float* B, int ldb,
        float* C, int ldc,
        float alpha = 1.0f, float beta = 0.0f)
    {
        if (beta == 0.0f) {
            for (int i = 0; i < M; ++i)
                for (int j = 0; j < N; ++j)
                    C[i * ldc + j] = 0.0f;
        } else if (beta != 1.0f) {
            for (int i = 0; i < M; ++i)
                for (int j = 0; j < N; ++j)
                    C[i * ldc + j] *= beta;
        }

        for (int i = 0; i < M; ++i) {
            for (int k = 0; k < K; ++k) {
                float a_ik = alpha * A[i * lda + k];
                for (int j = 0; j < N; ++j) {
                    C[i * ldc + j] += a_ik * B[k * ldb + j];
                }
            }
        }
    }

    // 比较两个矩阵（允许浮点误差）
    static bool compare_matrices(
        const float* a, const float* b, int rows, int cols,
        float tolerance = 1e-4f)
    {
        for (int i = 0; i < rows * cols; ++i) {
            float diff = std::fabs(a[i] - b[i]);
            if (diff > tolerance) {
                std::cerr << "Mismatch at index " << i
                          << ": a=" << a[i] << " b=" << b[i]
                          << " diff=" << diff << std::endl;
                return false;
            }
        }
        return true;
    }
};

// ==============================================================================
// CPUDispatch 测试
// ==============================================================================

DEBUG_TEST_F(gemm_fixture, cpudispatch_singleton) {
    // 验证单例唯一性
    auto& a = CPUDispatch::instance();
    auto& b = CPUDispatch::instance();
    DEBUG_EXPECT_TRUE(&a == &b);
}

DEBUG_TEST_F(gemm_fixture, cpudispatch_init) {
    // 验证初始化
    auto& dispatch = CPUDispatch::instance();
    DEBUG_EXPECT_TRUE(dispatch.is_initialized());

    // 验证最佳实现不是 AUTO
    GemmImpl best = dispatch.best_gemm_impl();
    DEBUG_EXPECT_TRUE(best != GemmImpl::AUTO);

    // 验证核心数合理
    if (dispatch.physical_core_count() > 0) {
        DEBUG_EXPECT_TRUE(dispatch.physical_core_count() <= 256);
    }
}

DEBUG_TEST_F(gemm_fixture, cpudispatch_cpu_info) {
    auto& dispatch = CPUDispatch::instance();
    // CPU 品牌字符串不应为空
    std::string brand = dispatch.cpu_brand();
    DEBUG_EXPECT_TRUE(!brand.empty());
}

DEBUG_TEST_F(gemm_fixture, cpudispatch_set_impl) {
    auto& dispatch = CPUDispatch::instance();
    GemmImpl original = dispatch.best_gemm_impl();

    // 强制设置为 NAIVE
    dispatch.set_gemm_impl(GemmImpl::NAIVE);
    DEBUG_EXPECT_TRUE(dispatch.best_gemm_impl() == GemmImpl::NAIVE);

    // 恢复
    dispatch.set_gemm_impl(original);
    DEBUG_EXPECT_TRUE(dispatch.best_gemm_impl() == original);
}

// ==============================================================================
// 朴素 GEMM 正确性测试
// ==============================================================================

DEBUG_TEST_F(gemm_fixture, gemm_naive_basic) {
    // 基本矩阵乘法：2x3 * 3x2 = 2x2
    std::vector<float> A = {1, 2, 3, 4, 5, 6};
    std::vector<float> B = {7, 8, 9, 10, 11, 12};
    std::vector<float> C(4, 0.0f);
    std::vector<float> C_ref(4, 0.0f);

    reference_gemm(2, 2, 3, A.data(), 3, B.data(), 2, C_ref.data(), 2);
    auto result = gemm_naive(2, 2, 3, A.data(), 3, B.data(), 2, C.data(), 2);
    DEBUG_EXPECT_TRUE(result.is_ok());
    DEBUG_EXPECT_TRUE(compare_matrices(C.data(), C_ref.data(), 2, 2));
}

DEBUG_TEST_F(gemm_fixture, gemm_naive_identity) {
    // 单位矩阵
    int N = 4;
    std::vector<float> I(N * N, 0.0f);
    for (int i = 0; i < N; ++i) I[i * N + i] = 1.0f;

    std::vector<float> A = random_matrix(N, N);
    std::vector<float> C(N * N, 0.0f);

    auto result = gemm_naive(N, N, N, A.data(), N, I.data(), N, C.data(), N);
    DEBUG_EXPECT_TRUE(result.is_ok());
    DEBUG_EXPECT_TRUE(compare_matrices(C.data(), A.data(), N, N));
}

DEBUG_TEST_F(gemm_fixture, gemm_naive_alpha_beta) {
    // 测试 alpha 和 beta 参数
    // C = 2.0 * A * B + 0.5 * C_old
    int M = 3, N = 3, K = 3;
    std::vector<float> A = {1, 2, 3, 4, 5, 6, 7, 8, 9};
    std::vector<float> B = {9, 8, 7, 6, 5, 4, 3, 2, 1};
    std::vector<float> C = {1, 1, 1, 1, 1, 1, 1, 1, 1};
    // C_ref 必须用相同的初始值，确保与 gemm_naive 的 beta 处理一致
    std::vector<float> C_ref = {1, 1, 1, 1, 1, 1, 1, 1, 1};

    reference_gemm(M, N, K, A.data(), K, B.data(), N, C_ref.data(), N, 2.0f, 0.5f);
    auto result = gemm_naive(M, N, K, A.data(), K, B.data(), N, C.data(), N, 2.0f, 0.5f);
    DEBUG_EXPECT_TRUE(result.is_ok());
    DEBUG_EXPECT_TRUE(compare_matrices(C.data(), C_ref.data(), M, N));
}

// ==============================================================================
// SSE GEMM 正确性测试
// ==============================================================================

DEBUG_TEST_F(gemm_fixture, gemm_sse_correctness) {
    // 与朴素实现对比
    int M = 4, N = 4, K = 4;
    auto A = random_matrix(M, K);
    auto B = random_matrix(K, N);
    std::vector<float> C_ref(M * N, 0.0f);
    std::vector<float> C_sse(M * N, 0.0f);

    reference_gemm(M, N, K, A.data(), K, B.data(), N, C_ref.data(), N);
    auto result = gemm_sse(M, N, K, A.data(), K, B.data(), N, C_sse.data(), N);

    if (result.is_ok()) {
        DEBUG_EXPECT_TRUE(compare_matrices(C_sse.data(), C_ref.data(), M, N));
    }
    // 如果 SSE 不可用，result 会返回错误，这也是正常行为
}

// ==============================================================================
// AVX2 GEMM 正确性测试
// ==============================================================================

DEBUG_TEST_F(gemm_fixture, gemm_avx2_correctness) {
    // 与朴素实现对比
    int M = 8, N = 8, K = 8;
    auto A = random_matrix(M, K);
    auto B = random_matrix(K, N);
    std::vector<float> C_ref(M * N, 0.0f);
    std::vector<float> C_avx2(M * N, 0.0f);

    reference_gemm(M, N, K, A.data(), K, B.data(), N, C_ref.data(), N);
    auto result = gemm_avx2(M, N, K, A.data(), K, B.data(), N, C_avx2.data(), N);

    if (result.is_ok()) {
        DEBUG_EXPECT_TRUE(compare_matrices(C_avx2.data(), C_ref.data(), M, N));
    }
}

// ==============================================================================
// AVX-512 GEMM 正确性测试
// ==============================================================================

DEBUG_TEST_F(gemm_fixture, gemm_avx512_correctness) {
    // 与朴素实现对比
    int M = 16, N = 16, K = 16;
    auto A = random_matrix(M, K);
    auto B = random_matrix(K, N);
    std::vector<float> C_ref(M * N, 0.0f);
    std::vector<float> C_avx512(M * N, 0.0f);

    reference_gemm(M, N, K, A.data(), K, B.data(), N, C_ref.data(), N);
    auto result = gemm_avx512(M, N, K, A.data(), K, B.data(), N, C_avx512.data(), N);

    if (result.is_ok()) {
        DEBUG_EXPECT_TRUE(compare_matrices(C_avx512.data(), C_ref.data(), M, N));
    }
}

// ==============================================================================
// 自动路由 GEMM 测试
// ==============================================================================

DEBUG_TEST_F(gemm_fixture, gemm_auto_routing) {
    // 使用自动路由（通过 gemm() 主入口）
    int M = 16, N = 16, K = 16;
    auto A = random_matrix(M, K);
    auto B = random_matrix(K, N);
    std::vector<float> C_ref(M * N, 0.0f);
    std::vector<float> C_auto(M * N, 0.0f);

    reference_gemm(M, N, K, A.data(), K, B.data(), N, C_ref.data(), N);
    auto result = gemm(M, N, K, A.data(), K, B.data(), N, C_auto.data(), N);

    DEBUG_EXPECT_TRUE(result.is_ok());
    DEBUG_EXPECT_TRUE(compare_matrices(C_auto.data(), C_ref.data(), M, N));
}

DEBUG_TEST_F(gemm_fixture, gemm_with_impl_explicit) {
    // 使用 gemm_with_impl 指定实现
    int M = 8, N = 8, K = 8;
    auto A = random_matrix(M, K);
    auto B = random_matrix(K, N);
    std::vector<float> C_ref(M * N, 0.0f);
    std::vector<float> C_impl(M * N, 0.0f);

    reference_gemm(M, N, K, A.data(), K, B.data(), N, C_ref.data(), N);
    auto result = gemm_with_impl(GemmImpl::NAIVE, M, N, K, A.data(), K, B.data(), N, C_impl.data(), N);

    DEBUG_EXPECT_TRUE(result.is_ok());
    DEBUG_EXPECT_TRUE(compare_matrices(C_impl.data(), C_ref.data(), M, N));
}

// ==============================================================================
// 边界条件测试
// ==============================================================================

DEBUG_TEST_F(gemm_fixture, gemm_invalid_dimensions) {
    std::vector<float> A(4), B(4), C(4);
    auto result = gemm_naive(0, 2, 2, A.data(), 2, B.data(), 2, C.data(), 2);
    DEBUG_EXPECT_TRUE(!result.is_ok());
}

DEBUG_TEST_F(gemm_fixture, gemm_null_pointers) {
    auto result = gemm_naive(2, 2, 2, nullptr, 2, nullptr, 2, nullptr, 2);
    DEBUG_EXPECT_TRUE(!result.is_ok());
}

DEBUG_TEST_F(gemm_fixture, gemm_lda_too_small) {
    std::vector<float> A(4), B(4), C(4);
    auto result = gemm_naive(2, 2, 2, A.data(), 1, B.data(), 2, C.data(), 2);
    DEBUG_EXPECT_TRUE(!result.is_ok());
}

// ==============================================================================
// 性能对比测试
// ==============================================================================

DEBUG_TEST_F(gemm_fixture, gemm_performance_comparison) {
    int M = 128, N = 128, K = 128;
    auto A = random_matrix(M, K);
    auto B = random_matrix(K, N);
    std::vector<float> C(M * N, 0.0f);

    // 朴素实现
    auto start = std::chrono::high_resolution_clock::now();
    gemm_naive(M, N, K, A.data(), K, B.data(), N, C.data(), N);
    auto end = std::chrono::high_resolution_clock::now();
    double naive_ms = std::chrono::duration<double, std::milli>(end - start).count();

    // 自动路由实现
    std::fill(C.begin(), C.end(), 0.0f);
    start = std::chrono::high_resolution_clock::now();
    gemm(M, N, K, A.data(), K, B.data(), N, C.data(), N);
    end = std::chrono::high_resolution_clock::now();
    double auto_ms = std::chrono::duration<double, std::milli>(end - start).count();

    // SSE 实现
    std::fill(C.begin(), C.end(), 0.0f);
    start = std::chrono::high_resolution_clock::now();
    gemm_sse(M, N, K, A.data(), K, B.data(), N, C.data(), N);
    end = std::chrono::high_resolution_clock::now();
    double sse_ms = std::chrono::duration<double, std::milli>(end - start).count();

    // AVX2 实现
    std::fill(C.begin(), C.end(), 0.0f);
    start = std::chrono::high_resolution_clock::now();
    gemm_avx2(M, N, K, A.data(), K, B.data(), N, C.data(), N);
    end = std::chrono::high_resolution_clock::now();
    double avx2_ms = std::chrono::duration<double, std::milli>(end - start).count();

    // AVX-512 实现
    std::fill(C.begin(), C.end(), 0.0f);
    start = std::chrono::high_resolution_clock::now();
    gemm_avx512(M, N, K, A.data(), K, B.data(), N, C.data(), N);
    end = std::chrono::high_resolution_clock::now();
    double avx512_ms = std::chrono::duration<double, std::milli>(end - start).count();

    std::cout << "\n=== GEMM Performance (" << M << "x" << N << "x" << K << ") ===" << std::endl;
    std::cout << "NAIVE:    " << naive_ms << " ms" << std::endl;
    std::cout << "AUTO:     " << auto_ms << " ms" << std::endl;
    std::cout << "SSE:      " << sse_ms << " ms" << std::endl;
    std::cout << "AVX2:     " << avx2_ms << " ms" << std::endl;
    std::cout << "AVX-512:  " << avx512_ms << " ms" << std::endl;

    // 至少运行完不崩溃
    DEBUG_EXPECT_TRUE(true);
}

// ==============================================================================
// 辅助矩阵运算测试
// ==============================================================================

DEBUG_TEST_F(gemm_fixture, transpose_matrix_test) {
    int rows = 3, cols = 2;
    std::vector<float> src = {1, 2, 3, 4, 5, 6};
    std::vector<float> dst(cols * rows, 0.0f);

    transpose_matrix(rows, cols, src.data(), cols, dst.data(), rows);

    // 验证转置
    DEBUG_EXPECT_TRUE(dst[0] == 1.0f && dst[1] == 3.0f && dst[2] == 5.0f);
    DEBUG_EXPECT_TRUE(dst[3] == 2.0f && dst[4] == 4.0f && dst[5] == 6.0f);
}

DEBUG_TEST_F(gemm_fixture, matrix_add_test) {
    int M = 2, N = 2;
    std::vector<float> A = {1, 2, 3, 4};
    std::vector<float> B = {5, 6, 7, 8};
    std::vector<float> C(4, 0.0f);

    matrix_add(M, N, A.data(), N, B.data(), N, C.data(), N);

    DEBUG_EXPECT_TRUE(C[0] == 6.0f && C[1] == 8.0f && C[2] == 10.0f && C[3] == 12.0f);
}

DEBUG_TEST_F(gemm_fixture, add_bias_to_matrix_test) {
    int M = 2, N = 3;
    std::vector<float> matrix = {1, 2, 3, 4, 5, 6};
    std::vector<float> bias = {10.0f, 20.0f};

    add_bias_to_matrix(M, N, matrix.data(), N, bias.data());

    // 第0行所有元素加 bias[0]=10
    DEBUG_EXPECT_TRUE(matrix[0] == 11.0f && matrix[1] == 12.0f && matrix[2] == 13.0f);
    // 第1行所有元素加 bias[1]=20
    DEBUG_EXPECT_TRUE(matrix[3] == 24.0f && matrix[4] == 25.0f && matrix[5] == 26.0f);
}

DEBUG_TEST_F(gemm_fixture, matrix_scale_test) {
    int M = 2, N = 2;
    std::vector<float> A = {1, 2, 3, 4};
    std::vector<float> C(4, 0.0f);

    matrix_scale(M, N, A.data(), N, 2.0f, C.data(), N);

    DEBUG_EXPECT_TRUE(C[0] == 2.0f && C[1] == 4.0f && C[2] == 6.0f && C[3] == 8.0f);
}

// ==============================================================================
// gemm_impl_to_string 测试
// ==============================================================================

DEBUG_TEST_F(gemm_fixture, gemm_impl_to_string_test) {
    DEBUG_EXPECT_STREQ(gemm_impl_to_string(GemmImpl::AUTO), "AUTO");
    DEBUG_EXPECT_STREQ(gemm_impl_to_string(GemmImpl::AVX512), "AVX-512");
    DEBUG_EXPECT_STREQ(gemm_impl_to_string(GemmImpl::AVX2), "AVX2+FMA");
    DEBUG_EXPECT_STREQ(gemm_impl_to_string(GemmImpl::AVX), "AVX");
    DEBUG_EXPECT_STREQ(gemm_impl_to_string(GemmImpl::SSE), "SSE");
    DEBUG_EXPECT_STREQ(gemm_impl_to_string(GemmImpl::NAIVE), "NAIVE");
}

// ==============================================================================
// 大矩阵正确性测试
// ==============================================================================

DEBUG_TEST_F(gemm_fixture, gemm_large_correctness) {
    // 较大矩阵验证正确性
    int M = 64, N = 64, K = 64;
    auto A = random_matrix(M, K, 0.1f);
    auto B = random_matrix(K, N, 0.1f);
    std::vector<float> C_ref(M * N, 0.0f);
    std::vector<float> C_auto(M * N, 0.0f);

    reference_gemm(M, N, K, A.data(), K, B.data(), N, C_ref.data(), N);
    auto result = gemm(M, N, K, A.data(), K, B.data(), N, C_auto.data(), N);

    DEBUG_EXPECT_TRUE(result.is_ok());
    // 大矩阵需要更宽松的容差
    DEBUG_EXPECT_TRUE(compare_matrices(C_auto.data(), C_ref.data(), M, N, 1e-3f));
}

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    std::srand(42);  // 固定随机种子，确保测试可复现
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
