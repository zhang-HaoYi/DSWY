// test_gemm_mt.cpp - GEMM 行块并行（Phase 2-P2-A）单元测试
//
// 测试内容：
// - 位级对拍：gemm_mt vs 同实现单线程（gemm/gemm_with_impl）max_diff=0（逐位）
//   多组 M/N/K，含 M 为微核整倍 / M 非块整倍 / M 小于块 / 小于并行阈值
// - mt vs naive：容差对拍（SIMD FMA 与标量累加序不同，不追求位级）
// - 池未初始化回退单线程（out_blocks==1，新进程首个用例时池必然未初始化）
// - 嵌套：池任务内调 gemm_mt 强制单线程（in_pool_task 守卫）不死锁、位级不差
// - alpha/beta 路径位级
// - env 关断：MYLIB_GEMM_MT=0 强制单线程（进程级缓存首调定格 ⇒ 子进程臂）
// - padded lda/ldc（行跨距 > 列宽）：mt vs st 含 padding 全缓冲位级 + 哨兵不越界
//
// out_blocks 观测面：1 = 回退单线程；≥2 = 实际并行块数。
// 池固定 4 核心线程（ensure_pool），块数断言在此口径下确定。

#include "debug/test.hpp"
#include "AI/neural_network/core/gemm.h"
#include "AI/neural_network/core/cpu_dispatch.h"
#include "runtime/thread_pool.hpp"

#include <vector>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <chrono>
#include <iostream>
#include <limits>   // padded 臂：A padding NaN 毒化
#include <string>

#ifdef _WIN32
#  include <windows.h>   // env 子进程臂：GetModuleFileNameW / CreateProcessW
#else
#  include <unistd.h>    // POSIX 回退臂：readlink(/proc/self/exe)
#endif

using namespace AI::neural_network::core;

namespace {

// 并行阈值口径（与 gemm.cpp kGemmMtMinWork 一致：64³）
constexpr long long kMinWork = 64LL * 64 * 64;

std::vector<float> random_matrix(int rows, int cols, float scale = 1.0f) {
    std::vector<float> mat(static_cast<size_t>(rows) * cols);
    for (auto& v : mat) {
        v = (static_cast<float>(std::rand()) / RAND_MAX - 0.5f) * scale;
    }
    return mat;
}

// 逐位比较（位级断言用）：IEEE 位模式全等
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

bool near_equal(const float* a, const float* b, size_t n, float tol) {
    for (size_t i = 0; i < n; ++i) {
        float d = std::fabs(a[i] - b[i]);
        if (d > tol) {
            std::cerr << "TOL MISMATCH at " << i << ": a=" << a[i]
                      << " b=" << b[i] << " diff=" << d << std::endl;
            return false;
        }
    }
    return true;
}

// 确保池就绪（无参 init() = 本机硬件并发数；测试 1 会先以未初始化态跑，此处兜底幂等）
runtime::thread_pool& ensure_pool() {
    auto& pool = runtime::get_pool();
    if (!pool.is_initialized()) {
        pool.init();
    }
    return pool;
}

// 按 gemm_mt 同款公式复算期望块数（独立复算作断言，不复用实现内部值）
int expected_blocks(int M, size_t nt, int micro) {
    int raw = static_cast<int>((static_cast<size_t>(M) + nt - 1) / nt);
    if (raw < 1) raw = 1;
    int block = ((raw + micro - 1) / micro) * micro;
    if (block < micro) block = micro;
    return (M + block - 1) / block;
}

int micro_of(GemmImpl impl) {
    switch (impl) {
        case GemmImpl::AVX512: return GEMM_MICRO_M_AVX512;
        case GemmImpl::AVX2:   return GEMM_MICRO_M_AVX2;
        case GemmImpl::SSE:    return GEMM_MICRO_M_SSE;
        default:               return 1;
    }
}

} // anonymous namespace

class gemm_mt_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        CPUDispatch::instance().init();
    }
    void tear_down() override {}
};

// ==============================================================================
// 1. 池未初始化回退单线程（须保持为首个注册用例：新进程此时池必然未初始化）
// ==============================================================================

DEBUG_TEST_F(gemm_mt_fixture, pool_not_initialized_fallback) {
    auto& pool = runtime::get_pool();
    const bool was_uninit = !pool.is_initialized();

    const int M = 64, N = 128, K = 128;  // 1M ≥ 阈值：非阈值因素回退
    auto A = random_matrix(M, K);
    auto B = random_matrix(K, N);
    std::vector<float> C_st(M * N, 0.0f);
    std::vector<float> C_mt(M * N, 0.0f);

    int blocks = -1;
    auto r_st = gemm(M, N, K, A.data(), K, B.data(), N, C_st.data(), N);
    auto r_mt = gemm_mt(M, N, K, A.data(), K, B.data(), N, C_mt.data(), N, 1.0f, 0.0f, &blocks);

    DEBUG_EXPECT_TRUE(r_st.is_ok());
    DEBUG_EXPECT_TRUE(r_mt.is_ok());
    DEBUG_EXPECT_TRUE(bit_equal(C_st.data(), C_mt.data(), C_st.size()));
    if (was_uninit) {
        // 池未初始化 ⇒ 必回退单线程
        DEBUG_EXPECT_TRUE(blocks == 1);
        std::cout << "[ INFO ] 池未初始化回退：blocks=" << blocks << std::endl;
    } else {
        std::cout << "[ WARN ] 池已初始化（跳过未初始化断言），blocks="
                  << blocks << std::endl;
    }

    // 本用例后为 MT 用例武装池（无参 init()，块数期望一律按 pool.core_threads() 复算）
    if (!pool.is_initialized()) {
        pool.init();
    }
    DEBUG_EXPECT_TRUE(runtime::get_pool().is_initialized());
}

// ==============================================================================
// 2. mt vs 同实现 st 逐位对拍：四实现 × 多形状（含非整倍 / 小于块 / alpha,beta）
// ==============================================================================

DEBUG_TEST_F(gemm_mt_fixture, mt_vs_st_bitwise) {
    ensure_pool();
    auto& dispatch = CPUDispatch::instance();
    const GemmImpl original = dispatch.best_gemm_impl();
    const size_t nt = runtime::get_pool().core_threads();

    struct Shape { int M, N, K; const char* tag; };
    const Shape shapes[] = {
        { 64, 128, 128, "M 微核整倍" },     // 1M ≥ 阈值
        {100,  64,  64, "M 非块整倍" },     // 409,600 ≥ 阈值
        { 13, 256, 256, "M 素数" },         // 851,968 ≥ 阈值
        {  3,2048,1024, "M 小于块" },       // 6.29M ≥ 阈值；块数依微核而定
    };

    const GemmImpl imps[] = { GemmImpl::AVX512, GemmImpl::AVX2,
                              GemmImpl::SSE, GemmImpl::NAIVE };

    for (GemmImpl imp : imps) {
        dispatch.set_gemm_impl(imp);
        const int micro = micro_of(imp);

        for (const auto& sh : shapes) {
            auto A = random_matrix(sh.M, sh.K);
            auto B = random_matrix(sh.K, sh.N);

            // alpha/beta 各取一组：beta=0 与 beta!=0/alpha!=1 路径都过
            const float alphas[] = {1.0f, 2.0f};
            const float betas[]  = {0.0f, 0.5f};
            for (int variant = 0; variant < 2; ++variant) {
                const float alpha = alphas[variant];
                const float beta = betas[variant];

                std::vector<float> C_init(sh.M * sh.N);
                for (auto& v : C_init) {
                    v = (static_cast<float>(std::rand()) / RAND_MAX - 0.5f);
                }
                std::vector<float> C_st = C_init;
                std::vector<float> C_mt = C_init;

                int blocks = -1;
                auto r_st = gemm_with_impl(imp, sh.M, sh.N, sh.K,
                                           A.data(), sh.K, B.data(), sh.N,
                                           C_st.data(), sh.N, alpha, beta);
                auto r_mt = gemm_mt(sh.M, sh.N, sh.K,
                                    A.data(), sh.K, B.data(), sh.N,
                                    C_mt.data(), sh.N, alpha, beta, &blocks);

                DEBUG_EXPECT_TRUE(r_st.is_ok());
                DEBUG_EXPECT_TRUE(r_mt.is_ok());
                DEBUG_EXPECT_TRUE(bit_equal(C_st.data(), C_mt.data(), C_st.size()));

                if (sh.M * 1LL * sh.N * sh.K >= kMinWork && sh.M >= 13) {
                    // 足够大的 M：4 线程口径下必切 ≥2 块，且与独立复算一致
                    DEBUG_EXPECT_TRUE(blocks == expected_blocks(sh.M, nt, micro));
                    DEBUG_EXPECT_TRUE(blocks >= 2);
                }
                if (imp == GemmImpl::AVX512 || imp == GemmImpl::AVX2) {
                    if (sh.M == 3) {
                        // M 小于块（micro≥4 时 1 块封顶）⇒ 回退单线程
                        DEBUG_EXPECT_TRUE(blocks == 1);
                    }
                }
            }
            std::cout << "[ INFO ] " << gemm_impl_to_string(imp)
                      << " M=" << sh.M << " N=" << sh.N << " K=" << sh.K
                      << " (" << sh.tag << ") 位级一致" << std::endl;
        }
    }

    dispatch.set_gemm_impl(original);  // 恢复
}

// ==============================================================================
// 3. mt vs naive 容差对拍 + mt vs st 位级（自动路由实现）
// ==============================================================================

DEBUG_TEST_F(gemm_mt_fixture, mt_vs_naive_tolerance) {
    ensure_pool();

    const int M = 96, N = 256, K = 128;  // 3.1M ≥ 阈值；M 非微核整倍（96=8×12 但 N/K 余数在内核）
    auto A = random_matrix(M, K, 0.5f);
    auto B = random_matrix(K, N, 0.5f);
    std::vector<float> C_naive(M * N, 0.0f);
    std::vector<float> C_st(M * N, 0.0f);
    std::vector<float> C_mt(M * N, 0.0f);

    int blocks = -1;
    DEBUG_EXPECT_TRUE(gemm_naive(M, N, K, A.data(), K, B.data(), N,
                                 C_naive.data(), N).is_ok());
    DEBUG_EXPECT_TRUE(gemm(M, N, K, A.data(), K, B.data(), N,
                           C_st.data(), N).is_ok());
    DEBUG_EXPECT_TRUE(gemm_mt(M, N, K, A.data(), K, B.data(), N,
                              C_mt.data(), N, 1.0f, 0.0f, &blocks).is_ok());

    // mt vs 同路由 st：逐位
    DEBUG_EXPECT_TRUE(bit_equal(C_st.data(), C_mt.data(), C_st.size()));
    // mt vs naive：容差（SIMD FMA 与标量标量累加舍入路径不同，不追求位级）
    DEBUG_EXPECT_TRUE(near_equal(C_naive.data(), C_mt.data(), C_mt.size(), 1e-3f));
    std::cout << "[ INFO ] mt vs naive 容差一致；mt vs st 位级一致；blocks="
              << blocks << std::endl;
}

// ==============================================================================
// 4. 小矩阵低于阈值回退单线程
// ==============================================================================

DEBUG_TEST_F(gemm_mt_fixture, threshold_small_matrix_falls_back) {
    ensure_pool();
    DEBUG_EXPECT_TRUE(runtime::get_pool().is_initialized());  // 池已就绪，回退只可能来自阈值

    // M=16,N=64,K=64：工作量 65,536 < 64³=262,144 ⇒ 阈值回退；
    // 若无阈值：block_rows=round_up(16/4,8)=8 ⇒ blocks=2 ≥2 ⇒ 本可并行——
    // 故 blocks==1 是阈值路径的区分性证据（排除 blocks<2 回退混淆，质量门 P2-1）
    const int M = 16, N = 64, K = 64;
    auto A = random_matrix(M, K);
    auto B = random_matrix(K, N);
    std::vector<float> C_st(M * N, 0.0f);
    std::vector<float> C_mt(M * N, 0.0f);

    int blocks = -1;
    DEBUG_EXPECT_TRUE(gemm(M, N, K, A.data(), K, B.data(), N, C_st.data(), N).is_ok());
    DEBUG_EXPECT_TRUE(gemm_mt(M, N, K, A.data(), K, B.data(), N,
                              C_mt.data(), N, 1.0f, 0.0f, &blocks).is_ok());

    DEBUG_EXPECT_TRUE(blocks == 1);  // 阈值回退（非 blocks<2）
    DEBUG_EXPECT_TRUE(bit_equal(C_st.data(), C_mt.data(), C_st.size()));
}

// ==============================================================================
// 5. 嵌套：池任务内调 gemm_mt 强制单线程（in_pool_task 守卫），不死锁
// ==============================================================================

DEBUG_TEST_F(gemm_mt_fixture, nested_pool_task_forces_st) {
    auto& pool = ensure_pool();

    const int M = 64, N = 256, K = 256;  // 4.2M ≥ 阈值：主线程会并行、池任务内必须回退
    auto A = random_matrix(M, K);
    auto B = random_matrix(K, N);
    std::vector<float> C_ref(M * N, 0.0f);
    // 参考：主线程单线程口径（池任务外）
    DEBUG_EXPECT_TRUE(gemm(M, N, K, A.data(), K, B.data(), N, C_ref.data(), N).is_ok());

    // 提交池任务：任务内断言 in_pool_task==true、gemm_mt 回退 blocks==1、位级一致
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
        auto r = gemm_mt(M, N, K, A.data(), K, B.data(), N,
                         C_mt.data(), N, 1.0f, 0.0f, &oc.blocks);
        oc.ok = r.is_ok();
        oc.bits_equal = oc.ok && bit_equal(C_ref.data(), C_mt.data(), C_mt.size());
        return oc;
    });
    // 屏障收割：守卫生效则任务内不再向池提交（无嵌套等待）⇒ 此处必然可达
    Outcome oc = token.get();

    DEBUG_EXPECT_TRUE(oc.in_pool);   // 任务确在池上下文
    DEBUG_EXPECT_TRUE(oc.ok);
    DEBUG_EXPECT_TRUE(oc.blocks == 1);      // 强制单线程（守卫命中）
    DEBUG_EXPECT_TRUE(oc.bits_equal);       // 位级不差
    std::cout << "[ INFO ] 嵌套回退：in_pool=" << oc.in_pool
              << " blocks=" << oc.blocks << " 位级一致" << std::endl;
}

// ==============================================================================
// 6. env 故障回退：MYLIB_GEMM_MT=0 强制单线程（子进程臂）
// ==============================================================================
//
// 语义（gemm.cpp gemm_mt_env_enabled 实读）：env 首字符 '0' 即关断（非精确
// 匹配），static 局部变量首次调用时缓存 ⇒ 进程内后续 _putenv 无效（本进程缓存
// 已在用例 1 的首次 gemm_mt 调用时定格为「开」，且无 reset 钩子——f16 面有
// gemm_f16_set_force_fallback 先例，mt 面没有）。故 env=0 只能先于「首次调用」
// 生效 ⇒ 子进程臂：父用例注入 MYLIB_GEMM_MT=0 后拉起自身 exe，--debug_filter
// 只跑 env_off_child_probe 探针，探针内 gemm_mt 首调即读到 env=0。
//
// 探针双模自证（同一注册用例，按 env 实读分支）：
// - 子进程（env=0）：池已武装 + 形状 ≥ 阈值 + 主线程非池任务（其余回退层全部
//   排除）⇒ blocks==1 只可能来自 env 回退——区分性证据 + mt vs st 位级一致；
// - 本进程全量跑（env 未设）：同形状 blocks==expected ≥ 2（对照臂——证明该形状
//   在 env 开启时必并行，子进程的 blocks==1 才不是形状/池因素的巧合）。

DEBUG_TEST_F(gemm_mt_fixture, env_off_child_probe) {
    ensure_pool();

    // 分支判据与实现同口径：env 首字符 '0' 即关断（gemm.cpp 实读复刻）
    const char* env = std::getenv("MYLIB_GEMM_MT");
    const bool env_off = (env != nullptr && env[0] == '0');

    const int M = 64, N = 128, K = 128;  // 1M ≥ 阈值；4 线程块数=4（区分性形状）
    auto A = random_matrix(M, K);
    auto B = random_matrix(K, N);
    std::vector<float> C_st(M * N, 0.0f);
    std::vector<float> C_mt(M * N, 0.0f);

    int blocks = -1;
    auto r_st = gemm(M, N, K, A.data(), K, B.data(), N, C_st.data(), N);
    auto r_mt = gemm_mt(M, N, K, A.data(), K, B.data(), N, C_mt.data(), N,
                        1.0f, 0.0f, &blocks);

    DEBUG_EXPECT_TRUE(r_st.is_ok());
    DEBUG_EXPECT_TRUE(r_mt.is_ok());
    DEBUG_EXPECT_TRUE(bit_equal(C_st.data(), C_mt.data(), C_st.size()));

    if (env_off) {
        // env 关断命中：回退单线程且位级不差（错误位级=0 口径不放宽）
        DEBUG_EXPECT_TRUE(blocks == 1);
        std::cout << "[ INFO ] env=0 关断：blocks=1（池已武装、形状≥阈值、"
                     "主线程非池任务——回退仅可能来自 env）位级一致" << std::endl;
    } else {
        // 对照臂：env 未关断时该形状必并行 ⇒ 子进程 blocks==1 有区分性
        const size_t nt = runtime::get_pool().core_threads();
        const int micro = micro_of(CPUDispatch::instance().best_gemm_impl());
        DEBUG_EXPECT_TRUE(blocks == expected_blocks(M, nt, micro));
        DEBUG_EXPECT_TRUE(blocks >= 2);
        std::cout << "[ INFO ] env 对照臂（未关断）：blocks=" << blocks
                  << "（≥2，为子进程 env=0 臂提供区分性对照）" << std::endl;
    }
}

// 父用例：注入 env=0 后拉起自身 exe 只跑探针，收割子进程退出码（0=探针全绿）
DEBUG_TEST_F(gemm_mt_fixture, env_off_subprocess) {
#ifdef _WIN32
    // 自身 exe 绝对路径（宽字符——工作区路径含中文，A 面 system/
    // CreateProcessA 会因 ANSI 代码页丢字；GetModuleFileNameW 与进程实际映像
    // 一致，不依赖 argv[0] 传参形态）
    wchar_t exe_w[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, exe_w, MAX_PATH);
    DEBUG_EXPECT_TRUE(n > 0 && n < MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return;

    std::wstring cmd = L"\"" + std::wstring(exe_w) +
                       L"\" --debug_filter=gemm_mt_fixture.env_off_child_probe";
    std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());  // CreateProcessW 可改写缓冲
    cmd_buf.push_back(L'\0');

    // 注入 env=0 再拉起（子进程继承环境块；本进程缓存早已定格，不受影响）
    _putenv_s("MYLIB_GEMM_MT", "0");

    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    BOOL created = CreateProcessW(nullptr, cmd_buf.data(), nullptr, nullptr,
                                  FALSE, 0, nullptr, nullptr, &si, &pi);

    DWORD exit_code = 0xDEAD;  // 未收割占位（≠0 即失败，含创建失败）
    if (created) {
        WaitForSingleObject(pi.hProcess, 60000);
        GetExitCodeProcess(pi.hProcess, &exit_code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    _putenv_s("MYLIB_GEMM_MT", "");  // 回滚（MSVC CRT：空值 = 摘除变量）

    DEBUG_EXPECT_TRUE(created != FALSE);
    DEBUG_EXPECT_TRUE(exit_code == 0);  // 子进程探针全绿（env=0 关断臂）
    std::cout << "[ INFO ] env=0 子进程探针退出码=" << exit_code << std::endl;
#else
    // POSIX 回退：/proc/self/exe 取路径 + shell 前缀注入 env（路径含空格故引号）
    char exe[4096];
    ssize_t m = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    DEBUG_EXPECT_TRUE(m > 0);
    if (m <= 0) return;
    exe[m] = '\0';
    std::string cmd = std::string("MYLIB_GEMM_MT=0 \"") + exe +
                      "\" --debug_filter=gemm_mt_fixture.env_off_child_probe";
    int rc = std::system(cmd.c_str());
    DEBUG_EXPECT_TRUE(rc == 0);
    std::cout << "[ INFO ] env=0 子进程探针 system rc=" << rc << std::endl;
#endif
}

// ==============================================================================
// 7. padded lda/ldc（行跨距 > 列宽）：mt vs st 全逻辑区位级 + padding 哨兵不越界
// ==============================================================================
//
// 既有形状均用紧排 lda=K / ldc=N；本臂补「行跨距带 padding」形状（A 行距
// lda > K、C 行距 ldc > N），钉死块切分的 i0*lda / i0*ldc 绝对地址偏移在
// 非紧排布局下仍与单线程逐位同源（§5.5 论证不依赖 ld 取值，实测钉死）：
// - mt vs 同实现 st：逻辑 M×N 区逐位一致（max_diff=0 紧容差，不放宽）；
// - mt vs naive：仅 alpha=1/beta=0 变体按既有 1e-3 容差口径（K 方向累加序不同）；
// - padding 哨兵：C 的 [N, ldc) 列两次调用后逐位未动 ⇒ 无越界写；A 的 [K, lda)
//   列填 NaN 毒化——内核若越界读 K 方向立即污染结果，经 mt vs naive 容差断言
//   必然暴露（内核只读 k < K：gemm.h UNROLL 主循环 k <= K-4 + 标量 k < K 实读）。

DEBUG_TEST_F(gemm_mt_fixture, mt_vs_st_padded_leading_dims) {
    ensure_pool();
    auto& dispatch = CPUDispatch::instance();
    const GemmImpl original = dispatch.best_gemm_impl();
    const size_t nt = runtime::get_pool().core_threads();

    constexpr float kSentinel = -12345.0f;  // C padding 哨兵（内核不得写入）

    // 按行距铺矩阵：逻辑区 [0,cols) 随机，[cols,stride) 留 pad_fill（A 用 NaN 毒化）
    auto padded_matrix = [](int rows, int cols, int stride, float pad_fill) {
        std::vector<float> mat(static_cast<size_t>(rows) * stride, pad_fill);
        for (int i = 0; i < rows; ++i) {
            for (int j = 0; j < cols; ++j) {
                mat[static_cast<size_t>(i) * stride + j] =
                    (static_cast<float>(std::rand()) / RAND_MAX - 0.5f) * 0.5f;
            }
        }
        return mat;
    };

    // 逻辑 M×N 区逐位比较（行跨距 stride，只比每行前 cols 列）
    auto bit_equal_padded = [](const float* a, const float* b,
                               int rows, int cols, int stride) {
        for (int i = 0; i < rows; ++i) {
            for (int j = 0; j < cols; ++j) {
                uint32_t ba, bb;
                std::memcpy(&ba, &a[static_cast<size_t>(i) * stride + j], 4);
                std::memcpy(&bb, &b[static_cast<size_t>(i) * stride + j], 4);
                if (ba != bb) {
                    std::cerr << "PAD BIT MISMATCH at (" << i << "," << j
                              << "): a=" << a[static_cast<size_t>(i) * stride + j]
                              << " b=" << b[static_cast<size_t>(i) * stride + j]
                              << std::endl;
                    return false;
                }
            }
        }
        return true;
    };

    // C padding 区 [cols,stride) 逐位未动（对照初始副本）⇒ 无越界写
    auto padding_intact = [](const float* c, const float* init,
                             int rows, int cols, int stride) {
        for (int i = 0; i < rows; ++i) {
            for (int j = cols; j < stride; ++j) {
                uint32_t bc, bi;
                std::memcpy(&bc, &c[static_cast<size_t>(i) * stride + j], 4);
                std::memcpy(&bi, &init[static_cast<size_t>(i) * stride + j], 4);
                if (bc != bi) {
                    std::cerr << "PADDING OVERWRITTEN at (" << i << "," << j
                              << ")" << std::endl;
                    return false;
                }
            }
        }
        return true;
    };

    struct Shape { int M, N, K, lda, ldc; const char* tag; };
    const Shape shapes[] = {
        { 64, 128, 128, 192, 192, "对称加宽 1M" },        // ≥ 阈值
        {100,  96,  80, 112, 144, "M 非块整倍+非对称" },   // 768K ≥ 阈值
        { 13, 256, 200, 224, 312, "M 素数+大行距" },       // 665,600 ≥ 阈值
    };

    const GemmImpl imps[] = { GemmImpl::AVX512, GemmImpl::AVX2,
                              GemmImpl::SSE, GemmImpl::NAIVE };

    for (GemmImpl imp : imps) {
        dispatch.set_gemm_impl(imp);
        const int micro = micro_of(imp);

        for (const auto& sh : shapes) {
            auto A = padded_matrix(sh.M, sh.K, sh.lda,
                                   std::numeric_limits<float>::quiet_NaN());
            auto B = random_matrix(sh.K, sh.N, 0.5f);  // B 保持紧排（本臂只测 lda/ldc）

            const float alphas[] = {1.0f, 2.0f};
            const float betas[]  = {0.0f, 0.5f};
            for (int variant = 0; variant < 2; ++variant) {
                const float alpha = alphas[variant];
                const float beta = betas[variant];

                auto C_init = padded_matrix(sh.M, sh.N, sh.ldc, kSentinel);
                std::vector<float> C_st = C_init;
                std::vector<float> C_mt = C_init;

                int blocks = -1;
                auto r_st = gemm_with_impl(imp, sh.M, sh.N, sh.K,
                                           A.data(), sh.lda, B.data(), sh.N,
                                           C_st.data(), sh.ldc, alpha, beta);
                auto r_mt = gemm_mt(sh.M, sh.N, sh.K,
                                    A.data(), sh.lda, B.data(), sh.N,
                                    C_mt.data(), sh.ldc, alpha, beta, &blocks);

                DEBUG_EXPECT_TRUE(r_st.is_ok());
                DEBUG_EXPECT_TRUE(r_mt.is_ok());
                // mt vs st：逻辑区逐位（紧容差口径不放宽）
                DEBUG_EXPECT_TRUE(bit_equal_padded(C_st.data(), C_mt.data(),
                                                   sh.M, sh.N, sh.ldc));
                // padding 哨兵两次调用后逐位未动 ⇒ 无越界写
                DEBUG_EXPECT_TRUE(padding_intact(C_st.data(), C_init.data(),
                                                 sh.M, sh.N, sh.ldc));
                DEBUG_EXPECT_TRUE(padding_intact(C_mt.data(), C_init.data(),
                                                 sh.M, sh.N, sh.ldc));
                // 本臂形状全部 ≥ 阈值且 M ≥ 13 ⇒ 必真并行（防静默回退）
                DEBUG_EXPECT_TRUE(blocks == expected_blocks(sh.M, nt, micro));
                DEBUG_EXPECT_TRUE(blocks >= 2);

                // mt vs naive：仅 alpha=1/beta=0 变体（既有 1e-3 口径；NaN 毒化的
                // A padding 若被越界读，SIMD 路径必污染输出而 naive 不会 ⇒ 此处暴露）
                if (alpha == 1.0f && beta == 0.0f) {
                    std::vector<float> C_naive = C_init;
                    DEBUG_EXPECT_TRUE(gemm_naive(sh.M, sh.N, sh.K,
                                                 A.data(), sh.lda, B.data(), sh.N,
                                                 C_naive.data(), sh.ldc).is_ok());
                    DEBUG_EXPECT_TRUE(near_equal(C_naive.data(), C_mt.data(),
                                                 C_naive.size(), 1e-3f));
                }
            }
            std::cout << "[ INFO ] " << gemm_impl_to_string(imp)
                      << " M=" << sh.M << " N=" << sh.N << " K=" << sh.K
                      << " lda=" << sh.lda << " ldc=" << sh.ldc
                      << " (" << sh.tag << ") padded mt vs st 位级一致，"
                         "padding 未触碰" << std::endl;
        }
    }

    dispatch.set_gemm_impl(original);  // 恢复
}

// ==============================================================================
// 8. 可观测收益微基准（仅打印，不断言速度——负载波动不作验收）
// ==============================================================================

DEBUG_TEST_F(gemm_mt_fixture, mt_performance_report) {
    auto& pool = ensure_pool();
    const int M = 512, N = 512, K = 512;  // 134M ≥ 阈值
    auto A = random_matrix(M, K, 0.1f);
    auto B = random_matrix(K, N, 0.1f);
    std::vector<float> C(M * N, 0.0f);

    constexpr int kReps = 5;
    double st_ms = 0.0, mt_ms = 0.0;
    int blocks = -1;

    for (int r = 0; r < kReps; ++r) {
        std::fill(C.begin(), C.end(), 0.0f);
        auto t0 = std::chrono::high_resolution_clock::now();
        gemm(M, N, K, A.data(), K, B.data(), N, C.data(), N);
        auto t1 = std::chrono::high_resolution_clock::now();
        st_ms += std::chrono::duration<double, std::milli>(t1 - t0).count();
    }
    std::vector<float> C_check = C;

    for (int r = 0; r < kReps; ++r) {
        std::fill(C.begin(), C.end(), 0.0f);
        auto t0 = std::chrono::high_resolution_clock::now();
        gemm_mt(M, N, K, A.data(), K, B.data(), N, C.data(), N, 1.0f, 0.0f, &blocks);
        auto t1 = std::chrono::high_resolution_clock::now();
        mt_ms += std::chrono::duration<double, std::milli>(t1 - t0).count();
    }

    // 位级仍须成立（性能跑不豁免正确性）
    DEBUG_EXPECT_TRUE(bit_equal(C_check.data(), C.data(), C.size()));

    std::cout << "[ PERF ] 512^3 GEMM  st=" << (st_ms / kReps)
              << " ms  mt(blocks=" << blocks << ", pool=" << pool.core_threads()
              << ")=" << (mt_ms / kReps) << " ms  speedup="
              << (st_ms / mt_ms) << "x" << std::endl;
}

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    std::srand(42);
    // 应用 init 解析出的 config（含 --debug_filter）——env 子进程臂靠过滤只跑
    // 探针用例；无参运行时 config 为空，行为与直接 run_all_tests() 一致
    auto cfg = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(cfg);
}
