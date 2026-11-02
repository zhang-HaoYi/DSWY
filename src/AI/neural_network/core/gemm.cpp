// gemm.cpp - GEMM 核心实现（非内联函数部分）
//
// 提供 gemm() 主入口、各 SIMD 版本入口、辅助矩阵运算的实现。
// SIMD 内联实现在 gemm.h 中（编译器需要在调用点内联以生成正确的 SIMD 指令）。

#include "AI/neural_network/core/gemm.h"
#include "AI/neural_network/core/cpu_dispatch.h"
#include "runtime/thread_pool.hpp"

#include <cstdlib>
#include <atomic>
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

namespace {

// ==============================================================================
// T4a：推理路径算子内并行提示（intra-op hint）——线程局部状态
// ==============================================================================
//
// 只由 ParallelInferenceEngine 的帧执行器置位（包住一次算子 forward），
// 缺省 0 = 关闭 ⇒ 训练链、V1 推理链、任何未接线的调用点与改前逐位一致（C1）。
thread_local int t_intraop_subtasks = 0;

// 观测计数（原子；测试/诊断读，进程级累加）
std::atomic<uint64_t> g_intraop_parallel_calls{0};
std::atomic<uint64_t> g_intraop_fallback_calls{0};
std::atomic<uint64_t> g_intraop_peak_blocks{0};

void note_intraop_blocks(int blocks) {
    if (blocks > 1) {
        g_intraop_parallel_calls.fetch_add(1, std::memory_order_relaxed);
        uint64_t peak = g_intraop_peak_blocks.load(std::memory_order_relaxed);
        const uint64_t want = static_cast<uint64_t>(blocks);
        while (want > peak &&
               !g_intraop_peak_blocks.compare_exchange_weak(
                   peak, want, std::memory_order_relaxed)) {
        }
    } else {
        g_intraop_fallback_calls.fetch_add(1, std::memory_order_relaxed);
    }
}

} // anonymous namespace

void set_intraop_subtasks(int n) {
    t_intraop_subtasks = (n > 1) ? n : 0;
}

int intraop_subtasks() {
    return t_intraop_subtasks;
}

intraop_subtask_scope::intraop_subtask_scope(int n) noexcept : prev_(t_intraop_subtasks) {
    t_intraop_subtasks = (n > 1) ? n : 0;
}

intraop_subtask_scope::~intraop_subtask_scope() noexcept {
    t_intraop_subtasks = prev_;
}

intraop_gemm_stats get_intraop_gemm_stats() {
    intraop_gemm_stats s;
    s.parallel_calls = g_intraop_parallel_calls.load(std::memory_order_relaxed);
    s.fallback_calls = g_intraop_fallback_calls.load(std::memory_order_relaxed);
    s.peak_blocks = g_intraop_peak_blocks.load(std::memory_order_relaxed);
    return s;
}

void reset_intraop_gemm_stats() {
    g_intraop_parallel_calls.store(0, std::memory_order_relaxed);
    g_intraop_fallback_calls.store(0, std::memory_order_relaxed);
    g_intraop_peak_blocks.store(0, std::memory_order_relaxed);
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

    // T4a：算子内并行提示（仅当前线程）生效时改走行块并行入口。
    // 位级等价论证见 gemm.h「intra-op hint」段；三层回退（env / in_pool_task /
    // 池未初始化 / 规模阈值）全部由 gemm_mt 自身判定，本处不复刻，避免两处判据漂移。
    if (t_intraop_subtasks > 1) {
        int blocks = 1;
        gemm_result r = gemm_mt(M, N, K, A, lda, B, ldb, C, ldc, alpha, beta, &blocks);
        note_intraop_blocks(blocks);
        return r;
    }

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
    // T4a：intra-op 提示同时是**并行宽度上限**——多帧重叠推进时每帧只占
    // 「声明子任务数」个块，避免 3 帧 × 全核把池/内存带宽占满（宽度由
    // ParallelInferenceEngine::Options::intraop_subtasks 按 硬件并发/在途帧数 定）。
    const int hint_subtasks = intraop_subtasks();
    if (hint_subtasks > 1 && static_cast<size_t>(hint_subtasks) < nt) {
        nt = static_cast<size_t>(hint_subtasks);
    }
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
// P2-E（2026-10-21）：half 操作数 GEMM 入口（B 为 IEEE binary16）
// ==============================================================================

namespace {

// 故障回退 env：MYLIB_GEMM_F16=0 强制走回退路线（B_h 解包 fp32 + 既有 fp32
// 内核；MYLIB_GEMM_MT 同款，不进 TrainConfig 面）。首调读取一次并缓存。
bool gemm_f16_env_enabled()
{
    static const bool enabled = []() {
        const char* e = std::getenv("MYLIB_GEMM_F16");
        return !(e != nullptr && e[0] == '0');
    }();
    return enabled;
}

// 测试/诊断钩子状态（gemm_f16_set_force_fallback 写、gemm_f16_native_available 读）
bool g_gemm_f16_force_fallback = false;

bool validate_gemm_f16_params(
    int M, int N, int K,
    const float* A, int lda,
    const uint16_t* Bh, int ldb,
    float* C, int ldc,
    gemm_result& out)
{
    if (M <= 0 || N <= 0 || K <= 0) {
        out = gemm_result::error("矩阵维度必须为正数: M=" + std::to_string(M) +
                                 ", N=" + std::to_string(N) + ", K=" + std::to_string(K));
        return false;
    }
    if (!A || !Bh || !C) {
        out = gemm_result::error("矩阵指针不能为空");
        return false;
    }
    if (lda < K) {
        out = gemm_result::error("A的前导维度lda必须 >= K: lda=" + std::to_string(lda) +
                                 ", K=" + std::to_string(K));
        return false;
    }
    if (ldb < N) {
        out = gemm_result::error("B_h的前导维度ldb(half元素)必须 >= N: ldb=" +
                                 std::to_string(ldb) + ", N=" + std::to_string(N));
        return false;
    }
    if (ldc < N) {
        out = gemm_result::error("C的前导维度ldc必须 >= N: ldc=" + std::to_string(ldc) +
                                 ", N=" + std::to_string(N));
        return false;
    }
    return true;
}

// 回退路线：B_h 解包成 fp32（行距 N 紧排）后走既有路由。行内容与 native 读取的
// 位级同值（half→fp32 精确）⇒ 输出与 native 逐位一致（test_gemm_f16 钉死）。
gemm_result gemm_f16_fallback(
    int M, int N, int K,
    const float* A, int lda,
    const uint16_t* Bh, int ldb,
    float* C, int ldc,
    float alpha, float beta)
{
    std::vector<float> Bf(static_cast<size_t>(K) * static_cast<size_t>(N));
    for (int k = 0; k < K; ++k) {
        for (int j = 0; j < N; ++j) {
            Bf[static_cast<size_t>(k) * N + j] =
                half_bits_to_float(Bh[static_cast<size_t>(k) * ldb + j]);
        }
    }
    GemmImpl impl = GemmImpl::AUTO;
    if (CPUDispatch::instance().is_initialized()) {
        impl = CPUDispatch::instance().best_gemm_impl();
    }
    return gemm_with_impl(impl, M, N, K, A, lda, Bf.data(), N, C, ldc, alpha, beta);
}

} // anonymous namespace

bool gemm_f16_native_available()
{
    // native 判据与 best_gemm_impl==AVX512 同源（vcvtph2ps/FMA 均为 AVX512F 级，
    // CPUDispatch::has_avx512 = avx512f+vl+bw+dq）——保证 native 内核与 fp32 路由
    // 在同一机器走同一指令集档位，「native == unpack+fp32」位级契约成立。
    // 原生 _mm512_madd_ph 需要 AVX512-FP16：本机硬件无（CPUID EDX.23=0 + #UD 实测）
    // 且 MSVC 工具链未声明该 intrinsic（详见 gemm.h 内核头注/检查点 T2-p2e；2026-10-21
    // 修复轮更正，早期「硬件有」为探针位误读）⇒ 本判据不含 AVX512-FP16。
    return gemm_f16_env_enabled() && !g_gemm_f16_force_fallback &&
           CPUDispatch::instance().is_initialized() &&
           CPUDispatch::instance().has_avx512();
}

void gemm_f16_set_force_fallback(bool force) {
    g_gemm_f16_force_fallback = force;
}

gemm_result gemm_f16(
    int M, int N, int K,
    const float* A, int lda,
    const uint16_t* Bh, int ldb,
    float* C, int ldc,
    float alpha, float beta)
{
    gemm_result validate_result;
    if (!validate_gemm_f16_params(M, N, K, A, lda, Bh, ldb, C, ldc, validate_result)) {
        return validate_result;
    }

    if (gemm_f16_native_available()) {
        detail::gemm_f16_avx512(M, N, K, A, lda, Bh, ldb, C, ldc, alpha, beta);
        return gemm_result::ok();
    }
    return gemm_f16_fallback(M, N, K, A, lda, Bh, ldb, C, ldc, alpha, beta);
}

gemm_result gemm_mt_f16(
    int M, int N, int K,
    const float* A, int lda,
    const uint16_t* Bh, int ldb,
    float* C, int ldc,
    float alpha, float beta,
    int* out_blocks)
{
    // 参数校验（与 gemm_f16 同源）；失败时块数记 0
    gemm_result validate_result;
    if (!validate_gemm_f16_params(M, N, K, A, lda, Bh, ldb, C, ldc, validate_result)) {
        if (out_blocks) *out_blocks = 0;
        return validate_result;
    }

    // 单线程回退（同一 gemm_f16 代码体 ⇒ 与 MT 路径位级同源）
    auto st_single = [&]() -> gemm_result {
        if (out_blocks) *out_blocks = 1;
        return gemm_f16(M, N, K, A, lda, Bh, ldb, C, ldc, alpha, beta);
    };

    // ── 三层回退判据（与 gemm_mt 完全同源）──
    if (!gemm_mt_env_enabled()) {
        return st_single();  // env 故障回退（MYLIB_GEMM_MT）
    }
    if (runtime::in_pool_task()) {
        return st_single();  // 嵌套防过载
    }
    auto& pool = runtime::get_pool();
    if (!pool.is_initialized()) {
        return st_single();  // 池未初始化
    }
    if (static_cast<long long>(M) * N * K < kGemmMtMinWork) {
        return st_single();  // 小矩阵不值得池开销
    }

    // ── 块划分：块大小为微核 M 整数倍（round-up），末块可余 ──
    // native 档位用 AVX512 微核 M=8；回退档位与 fp32 路由同源（gemm_micro_m）。
    int micro = GEMM_MICRO_M_AVX512;
    if (!gemm_f16_native_available()) {
        GemmImpl impl = GemmImpl::AUTO;
        if (CPUDispatch::instance().is_initialized()) {
            impl = CPUDispatch::instance().best_gemm_impl();
        }
        micro = gemm_micro_m(impl);
    }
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

    // ── 提交 + 屏障收割（结构与 gemm_mt 逐行同构）──
    std::vector<runtime::task_token<gemm_result>> tokens;
    tokens.reserve(static_cast<size_t>(blocks));
    size_t submitted = 0;
    try {
        for (int b = 0; b < blocks; ++b) {
            const int i0 = b * block_rows;
            const int i1 = (std::min)(i0 + block_rows, M);
            tokens.push_back(pool.submit([i0, i1, N, K, A, lda, Bh, ldb, C, ldc,
                                          alpha, beta]() {
                return gemm_f16(i1 - i0, N, K,
                                A + static_cast<size_t>(i0) * lda, lda,
                                Bh, ldb,
                                C + static_cast<size_t>(i0) * ldc, ldc,
                                alpha, beta);
            }));
            ++submitted;
        }
    } catch (...) {
        // 提交中途失败：已入队任务先收割（防悬垂），未入队块内联执行
    }

    gemm_result outcome = gemm_result::ok();
    for (size_t i = 0; i < submitted; ++i) {
        try {
            gemm_result r = tokens[i].get();
            if (!r.success && outcome.success) outcome = r;
        } catch (...) {
            if (outcome.success) outcome = gemm_result::error("gemm_mt_f16: 块任务异常");
        }
    }
    for (int b = static_cast<int>(submitted); b < blocks; ++b) {
        const int i0 = b * block_rows;
        const int i1 = (std::min)(i0 + block_rows, M);
        gemm_result r = gemm_f16(i1 - i0, N, K,
                                  A + static_cast<size_t>(i0) * lda, lda,
                                  Bh, ldb,
                                  C + static_cast<size_t>(i0) * ldc, ldc,
                                  alpha, beta);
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
