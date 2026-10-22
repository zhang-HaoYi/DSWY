// test_gemm_f16.cpp - P2-E half 操作数 GEMM（gemm_f16 / gemm_mt_f16）单元测试
//
// 覆盖（方案 docs/compose/plans/2026-10-20-cpu-mixed-precision-pipeline-overlap.md
//       §5.5 P2-E + §9.2 验收；接续 handoff §3 T-next-2）：
//   ① double 金标紧包络：half B 操作数 + fp32 A，FMA 累加误差走标准模型
//      |err| ≤ γ_K·Σ|a·b|（γ_K = K·u/(1−K·u)，u=2^-24；half→fp32 转换精确不入误差）
//      ——硬断言、逐超限归因，不追求与 fp32 内核位级之外的放宽；
//   ② native vs 回退路径对拍：gemm_f16（native 档位）vs 强制回退（测试钩子
//      gemm_f16_set_force_fallback）vs 显式「unpack + gemm_with_impl(best)」参考
//      ——三者**逐位一致**（内核镜像 gemm_avx512 累加序 + 转换精确的构造性论证，
//      比容差对拍更强；回退注入 = env MYLIB_GEMM_F16 的进程内等价物）；
//   ③ 边界形状：1×1×1、K<4（UNROLL 尾）、N<16、M<8、奇数 K/M/N、非对齐/加宽
//      lda/ldb/ldc（含 **奇数 ldb**——生产 dW 传 ldb=K 可奇）、非法参数拒绝；
//   ④ OFF 轨回归：gemm_f16 不触既有入口；test_gemm（22/22）/test_gemm_mt（6/6）
//      独立套件位级不破（gemm.h/gemm.cpp 改动只增不改，见检查点）；
//   ⑤ 嵌套降级：池任务内调 gemm_mt_f16 强制单线程（in_pool_task 守卫）不死锁、
//      位级不差；mt vs st 位级 + 块数独立复算。
//
// 依赖：ai_neural_network（gemm.cpp）+ debug_test；纯 CPU。

#include "debug/test.hpp"
#include "AI/neural_network/core/gemm.h"
#include "AI/neural_network/core/fp16.h"
#include "AI/neural_network/core/cpu_dispatch.h"
#include "runtime/thread_pool.hpp"

#include <vector>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <iostream>

using namespace AI::neural_network::core;

namespace {

std::vector<float> random_matrix(int rows, int cols, float scale = 1.0f) {
    std::vector<float> mat(static_cast<size_t>(rows) * cols);
    for (auto& v : mat) {
        v = (static_cast<float>(std::rand()) / RAND_MAX - 0.5f) * scale;
    }
    return mat;
}

// fp32 源 → half 矩阵（uint16 行主序，行距 ldb；RNE 单源 = fp16.h）
std::vector<uint16_t> to_half_matrix(const float* src, int rows, int cols, int ldb) {
    std::vector<uint16_t> h(static_cast<size_t>(rows) * ldb, 0u);
    for (int i = 0; i < rows; ++i) {
        for (int j = 0; j < cols; ++j) {
            h[static_cast<size_t>(i) * ldb + j] =
                float_to_half_bits(src[static_cast<size_t>(i) * cols + j]);
        }
    }
    return h;
}

// half 矩阵 → fp32（回退路径同款解包：行距 N 紧排）
std::vector<float> half_to_fp32_packed(const uint16_t* h, int rows, int cols, int ldb) {
    std::vector<float> f(static_cast<size_t>(rows) * cols);
    for (int i = 0; i < rows; ++i) {
        for (int j = 0; j < cols; ++j) {
            f[static_cast<size_t>(i) * cols + j] = half_bits_to_float(h[static_cast<size_t>(i) * ldb + j]);
        }
    }
    return f;
}

bool bit_equal(const float* a, const float* b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        uint32_t ba, bb;
        std::memcpy(&ba, &a[i], sizeof(ba));
        std::memcpy(&bb, &b[i], sizeof(bb));
        if (ba != bb) {
            std::cerr << "BIT MISMATCH at " << i << ": a=" << a[i]
                      << " b=" << b[i] << std::endl;
            return false;
        }
    }
    return true;
}

// double 金标：C[i,j] = Σ_k A[i,k]·half(B)[k,j]（double 顺序累加，γ_K^double ≈ 0）
// 返回逐元素 Σ|a·b|（包络分子）
double golden_f16(const float* A, int lda,
                  const uint16_t* Bh, int ldb,
                  int i, int j, int K, float* out) {
    double acc = 0.0, abs_sum = 0.0;
    for (int k = 0; k < K; ++k) {
        const double a = static_cast<double>(A[static_cast<size_t>(i) * lda + k]);
        const double b = static_cast<double>(half_bits_to_float(Bh[static_cast<size_t>(k) * ldb + j]));
        acc += a * b;
        abs_sum += std::fabs(a * b);
    }
    *out = static_cast<float>(acc);
    return abs_sum;
}

runtime::thread_pool& ensure_pool() {
    auto& pool = runtime::get_pool();
    if (!pool.is_initialized()) {
        pool.init(4, true, 8);
    }
    return pool;
}

// 按 gemm_mt 同款公式复算期望块数（独立复算作断言）
int expected_blocks(int M, size_t nt, int micro) {
    int raw = static_cast<int>((static_cast<size_t>(M) + nt - 1) / nt);
    if (raw < 1) raw = 1;
    int block = ((raw + micro - 1) / micro) * micro;
    if (block < micro) block = micro;
    return (M + block - 1) / block;
}

} // anonymous namespace

class gemm_f16_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        CPUDispatch::instance().init();
    }
    void tear_down() override {
        gemm_f16_set_force_fallback(false); // 钩子复位，防跨用例污染
    }
};

// ==============================================================================
// ② native vs 回退 vs 显式 unpack 参考：三者逐位一致（多形状含奇尾/加宽 lda,ldb）
// ==============================================================================
DEBUG_TEST_F(gemm_f16_fixture, native_vs_fallback_bitwise) {
    struct Shape { int M, N, K; int lda_pad, ldb_pad, ldc_pad; const char* tag; };
    const Shape shapes[] = {
        { 64, 128, 128, 0,  0, 0, "对齐主形状" },
        {100,  64,  64, 3,  5, 2, "加宽非对齐 stride（ldb=69 奇）" },
        { 13,  33,  17, 1,  1, 1, "全奇形状尾（M/N/K 全奇；ldb=34 偶——奇 ldb 由本表 ldb_pad=5/1 两形状覆盖）" },
        {  9,  20,   5, 0,  1, 0, "短 K 尾（K=5=4·1+1，UNROLL 尾 1；N=20 余数 4）" },
    };

    for (const auto& sh : shapes) {
        const int lda = sh.M > 0 ? sh.K + sh.lda_pad : sh.K;
        const int ldb = sh.N + sh.ldb_pad;
        const int ldc = sh.N + sh.ldc_pad;

        auto A = random_matrix(sh.M, sh.K);
        auto Bsrc = random_matrix(sh.K, sh.N);
        auto Bh = to_half_matrix(Bsrc.data(), sh.K, sh.N, ldb);

        // 参考：显式 unpack（行距 N）+ 当前路由 fp32 实现
        auto Bf = half_to_fp32_packed(Bh.data(), sh.K, sh.N, ldb);
        GemmImpl impl = CPUDispatch::instance().best_gemm_impl();
        std::vector<float> C_ref(sh.M * ldc, 7.0f);
        std::vector<float> C_native(sh.M * ldc, 7.0f);
        std::vector<float> C_fb(sh.M * ldc, 7.0f);

        DEBUG_EXPECT_TRUE(gemm_with_impl(impl, sh.M, sh.N, sh.K,
                                         A.data(), lda, Bf.data(), sh.N,
                                         C_ref.data(), ldc).is_ok());
        // native 档位（本机 AVX-512 ⇒ 走流式转换内核；无 AVX-512 机器即回退自身）
        gemm_f16_set_force_fallback(false);
        DEBUG_EXPECT_TRUE(gemm_f16(sh.M, sh.N, sh.K, A.data(), lda,
                                   Bh.data(), ldb, C_native.data(), ldc).is_ok());
        // 强制回退（env MYLIB_GEMM_F16=0 的进程内等价注入）
        gemm_f16_set_force_fallback(true);
        DEBUG_EXPECT_TRUE(gemm_f16(sh.M, sh.N, sh.K, A.data(), lda,
                                   Bh.data(), ldb, C_fb.data(), ldc).is_ok());
        gemm_f16_set_force_fallback(false);

        DEBUG_EXPECT_TRUE(bit_equal(C_ref.data(), C_native.data(), C_ref.size()));
        DEBUG_EXPECT_TRUE(bit_equal(C_ref.data(), C_fb.data(), C_ref.size()));
        std::cout << "[ INFO ] " << sh.tag << " M=" << sh.M << " N=" << sh.N
                  << " K=" << sh.K << "：native==回退==unpack 参考，位级一致"
                  << std::endl;
    }
    std::cout << "[ INFO ] gemm_f16_native_available="
              << (gemm_f16_native_available() ? 1 : 0)
              << "（本机 CPUID AVX-512 ⇒ 预期 1；强制回退注入已验）" << std::endl;
}

// ==============================================================================
// ① double 金标紧包络：|got−golden| ≤ γ_K·Σ|a·b|（硬断言，逐超限归因）
// ==============================================================================
DEBUG_TEST_F(gemm_f16_fixture, f16_vs_double_golden_envelope) {
    // u = 2^-24（fp32 有效位）；FMA 单步舍入 ⇒ 标准误差模型 γ_K = K·u/(1−K·u)
    const double u = std::ldexp(1.0, -24);

    struct Shape { int M, N, K; };
    const Shape shapes[] = { {7, 5, 3}, {9, 20, 5}, {13, 33, 17}, {16, 24, 64} };

    int checked = 0;
    for (const auto& sh : shapes) {
        auto A = random_matrix(sh.M, sh.K, 1.0f);
        auto Bsrc = random_matrix(sh.K, sh.N, 1.0f);
        auto Bh = to_half_matrix(Bsrc.data(), sh.K, sh.N, sh.N);
        std::vector<float> C(sh.M * sh.N, 0.0f);

        DEBUG_EXPECT_TRUE(gemm_f16(sh.M, sh.N, sh.K, A.data(), sh.K,
                                   Bh.data(), sh.N, C.data(), sh.N).is_ok());

        const double gK = (static_cast<double>(sh.K) * u) /
                          (1.0 - static_cast<double>(sh.K) * u);
        for (int i = 0; i < sh.M; ++i) {
            for (int j = 0; j < sh.N; ++j) {
                float gold_f = 0.0f;
                const double abs_sum = golden_f16(A.data(), sh.K, Bh.data(), sh.N,
                                                  i, j, sh.K, &gold_f);
                const double got = static_cast<double>(C[static_cast<size_t>(i) * sh.N + j]);
                const double bound = gK * abs_sum + 1e-6; // 绝对地板吸收 double 金标自身误差
                const double diff = std::fabs(got - static_cast<double>(gold_f));
                if (diff > bound) {
                    std::cerr << "ENVELOPE EXCEEDED: M=" << sh.M << " N=" << sh.N
                              << " K=" << sh.K << " (" << i << "," << j
                              << ") diff=" << diff << " bound=" << bound
                              << " got=" << got << " golden=" << gold_f << std::endl;
                }
                DEBUG_EXPECT_TRUE(diff <= bound);
                ++checked;
            }
        }
    }
    std::cout << "[ INFO ] double 金标包络硬断言通过：" << checked
              << " 元素（γ_K 紧界，含奇尾形状）" << std::endl;
}

// ==============================================================================
// ③ 边界形状 + 非法参数
// ==============================================================================
DEBUG_TEST_F(gemm_f16_fixture, edge_shapes_and_validation) {
    struct Shape { int M, N, K; };
    const Shape shapes[] = {
        {1, 1, 1},      // 最小尺寸
        {1, 16, 4},     // M=1（仅 M 余数路径）
        {8, 1, 4},      // N=1（仅 N 余数路径）
        {8, 16, 3},     // K<UNROLL=4（K 尾路径主导）
        {8, 16, 4},     // K==UNROLL
        {9, 17, 5},     // 全奇
        {24, 48, 7},    // M 整微核 + N 整微核 + 奇 K
    };
    for (const auto& sh : shapes) {
        auto A = random_matrix(sh.M, sh.K);
        auto Bsrc = random_matrix(sh.K, sh.N);
        auto Bh = to_half_matrix(Bsrc.data(), sh.K, sh.N, sh.N);
        auto Bf = half_to_fp32_packed(Bh.data(), sh.K, sh.N, sh.N);

        GemmImpl impl = CPUDispatch::instance().best_gemm_impl();
        std::vector<float> C_ref(sh.M * sh.N, 0.0f);
        std::vector<float> C_f16(sh.M * sh.N, 0.0f);
        DEBUG_EXPECT_TRUE(gemm_with_impl(impl, sh.M, sh.N, sh.K,
                                         A.data(), sh.K, Bf.data(), sh.N,
                                         C_ref.data(), sh.N).is_ok());
        DEBUG_EXPECT_TRUE(gemm_f16(sh.M, sh.N, sh.K, A.data(), sh.K,
                                   Bh.data(), sh.N, C_f16.data(), sh.N).is_ok());
        DEBUG_EXPECT_TRUE(bit_equal(C_ref.data(), C_f16.data(), C_ref.size()));
    }

    // 非法参数：ldb < N 拒绝（mt 变体块数记 0）
    std::vector<float> A4(4), C4(4, 0.0f);
    std::vector<uint16_t> Bh4(4, 0u);
    auto bad = gemm_f16(2, 5, 2, A4.data(), 2, Bh4.data(), 3 /*ldb<N*/, C4.data(), 5);
    DEBUG_EXPECT_TRUE(!bad.success);
    int blocks = -1;
    auto bad_mt = gemm_mt_f16(2, 5, 2, A4.data(), 2, Bh4.data(), 3, C4.data(), 5,
                              1.0f, 0.0f, &blocks);
    DEBUG_EXPECT_TRUE(!bad_mt.success);
    DEBUG_EXPECT_TRUE(blocks == 0);
    std::cout << "[ INFO ] 边界形状位级一致 + 非法参数拒绝通过" << std::endl;
}

// ==============================================================================
// ⑤ mt vs st 位级 + 块数独立复算（阈值口径同 gemm_mt：64³）
// ==============================================================================
DEBUG_TEST_F(gemm_f16_fixture, mt_vs_st_bitwise_and_blocks) {
    ensure_pool();
    const size_t nt = runtime::get_pool().core_threads();

    struct Shape { int M, N, K; bool expect_parallel; };
    const Shape shapes[] = {
        { 64, 128, 128, true  },  // 1M ≥ 阈值
        {100,  64,  64, true  },  // 409,600 ≥ 阈值
        { 13, 256, 256, true  },  // M 素数
        { 16,  64,  64, false },  // 65,536 < 阈值 ⇒ 回退单线程
    };

    for (const auto& sh : shapes) {
        auto A = random_matrix(sh.M, sh.K);
        auto Bsrc = random_matrix(sh.K, sh.N);
        auto Bh = to_half_matrix(Bsrc.data(), sh.K, sh.N, sh.N);

        for (int variant = 0; variant < 2; ++variant) {
            const float alpha = variant == 0 ? 1.0f : 2.0f;
            const float beta  = variant == 0 ? 0.0f : 0.5f;
            std::vector<float> C_init(sh.M * sh.N);
            for (auto& v : C_init) v = (static_cast<float>(std::rand()) / RAND_MAX - 0.5f);

            std::vector<float> C_st = C_init;
            std::vector<float> C_mt = C_init;

            int blocks = -1;
            DEBUG_EXPECT_TRUE(gemm_f16(sh.M, sh.N, sh.K, A.data(), sh.K,
                                       Bh.data(), sh.N, C_st.data(), sh.N,
                                       alpha, beta).is_ok());
            DEBUG_EXPECT_TRUE(gemm_mt_f16(sh.M, sh.N, sh.K, A.data(), sh.K,
                                          Bh.data(), sh.N, C_mt.data(), sh.N,
                                          alpha, beta, &blocks).is_ok());
            DEBUG_EXPECT_TRUE(bit_equal(C_st.data(), C_mt.data(), C_st.size()));

            if (sh.expect_parallel) {
                const int micro = GEMM_MICRO_M_AVX512; // native 档位（本机 AVX-512）
                DEBUG_EXPECT_TRUE(blocks == expected_blocks(sh.M, nt, micro));
                DEBUG_EXPECT_TRUE(blocks >= 2);
            } else {
                DEBUG_EXPECT_TRUE(blocks == 1);
            }
        }
        std::cout << "[ INFO ] mt vs st 位级一致 M=" << sh.M << " N=" << sh.N
                  << " K=" << sh.K << std::endl;
    }
}

// ==============================================================================
// ⑤ 嵌套：池任务内调 gemm_mt_f16 强制单线程（in_pool_task 守卫），不死锁
// ==============================================================================
DEBUG_TEST_F(gemm_f16_fixture, nested_pool_task_forces_st) {
    auto& pool = ensure_pool();

    const int M = 64, N = 256, K = 256;  // 4.2M ≥ 阈值：主线程会并行、池任务内必须回退
    auto A = random_matrix(M, K);
    auto Bsrc = random_matrix(K, N);
    auto Bh = to_half_matrix(Bsrc.data(), K, N, N);

    std::vector<float> C_ref(M * N, 0.0f);
    DEBUG_EXPECT_TRUE(gemm_f16(M, N, K, A.data(), K, Bh.data(), N,
                               C_ref.data(), N).is_ok());

    struct Outcome {
        bool in_pool = false;
        int blocks = -1;
        bool ok = false;
        bool bits_equal = false;
    };
    auto token = pool.submit([&]() -> Outcome {
        Outcome oc;
        oc.in_pool = runtime::in_pool_task();
        std::vector<float> C_mt(M * N, 0.0f);
        auto r = gemm_mt_f16(M, N, K, A.data(), K, Bh.data(), N,
                             C_mt.data(), N, 1.0f, 0.0f, &oc.blocks);
        oc.ok = r.is_ok();
        oc.bits_equal = oc.ok && bit_equal(C_ref.data(), C_mt.data(), C_mt.size());
        return oc;
    });
    Outcome oc = token.get(); // 屏障收割（守卫生效 ⇒ 任务内不再向池提交）

    DEBUG_EXPECT_TRUE(oc.in_pool);
    DEBUG_EXPECT_TRUE(oc.ok);
    DEBUG_EXPECT_TRUE(oc.blocks == 1);  // 强制单线程（守卫命中）
    DEBUG_EXPECT_TRUE(oc.bits_equal);   // 位级不差
    std::cout << "[ INFO ] 嵌套回退：in_pool=" << oc.in_pool
              << " blocks=" << oc.blocks << " 位级一致" << std::endl;
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    std::srand(42);
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
