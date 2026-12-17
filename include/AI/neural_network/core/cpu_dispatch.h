// cpu_dispatch.h - CPU 能力检测和 GEMM 实现路由
//
// 功能：
// - 集成 runtime::device::CpuProbe 进行 CPU 架构/指令集检测
// - 在网络初始化时（单次）完成检测并缓存结果
// - 根据 CPU 能力自动选择最佳 GEMM 实现路径
//   优先级：AVX-512 → AVX2+FMA → AVX → SSE4.2 → SSE2 → 朴素
//
// 设计原则：
// - 检测结果在 init() 时缓存到成员变量，后续调用直接读缓存
// - 不在每次 GEMM 调用时重复检测
// - 单例模式，确保全局唯一实例

#pragma once

#include <string>
#include <cstddef>

namespace AI::neural_network::core {

// ==============================================================================
// GEMM 实现类型枚举
// ==============================================================================

enum class GemmImpl {
    AUTO,      // 自动选择（默认，由 init() 决定）
    AVX512,    // AVX-512 实现（512位，16个float并行）
    AVX2,      // AVX2 + FMA 实现（256位，8个float并行）
    SSE,       // SSE 实现（128位，4个float并行）
    NAIVE      // 朴素实现（纯标量，fallback）
};

// GemmImpl 转字符串
const char* gemm_impl_to_string(GemmImpl impl);

// ==============================================================================
// 向量化数学内核（中心距离权重等 elementwise 运算复用）
// ==============================================================================

// 批量计算 w[i] = clamp(exp(-x[i]), w_min, 1.0f)
// 用途：TAA 中心距离权重（x = d²/2σ²，恒 ≥0）；w_min ≥ 0
// 路由：AVX-512F（16 宽，MSVC /arch:AVX2 下可编译）→ AVX2（8 宽）→ 标量 std::exp
// 说明：SIMD 路径采用 2^r 多项式近似（[-0.5,0.5] 上误差 ~1e-8），
//       与标量 std::exp 存在 ~1e-7 级相对差异，对损失加权无影响
void exp_neg_clamp(const float* x, float* w, std::size_t n, float w_min);

// ==============================================================================
// 向量化 BN 归一化 + 仿射内核（运行时自动分派）
//
// 计算（布局 [N,C,spatial] 连续，逐通道参数）：
//   inv_std[c] = 1 / sqrt(var[c] + eps)
//   xhat[(n*C+c)*spatial+s] = (x[...] - mean[c]) * inv_std[c]
//   y[(n*C+c)*spatial+s]    = gamma[c] * xhat[...] + beta[c]
// 路由：AVX-512F 16 宽 -> AVX2 8 宽 -> 标量（未初始化或无能力回退标量）。
// 位级契约：三条路径逐元素同算式同阶（mul/sub 分离，不使用 FMA），结果逐位一致；
// 尾元素走标量。BN 算子前向/训练态归一化统一走本内核，算子内不再硬编码一轮 AVX2。
// ==============================================================================

enum class BnNormImpl {
    AUTO,    // 按 CPUDispatch 能力自动选择
    AVX512,  // AVX-512F 16 宽（仅测试/诊断显式指定，须当前 CPU 支持）
    AVX2,    // AVX2 8 宽（仅测试/诊断显式指定，须当前 CPU 支持）
    SCALAR   // 标量
};

// BnNormImpl 转字符串
const char* bn_norm_impl_to_string(BnNormImpl impl);

// 运行时 AUTO 路由结果（供诊断与测试核对选路；未初始化或能力不足时为 SCALAR）
BnNormImpl bn_normalize_affine_resolve_impl();

// AUTO 路由入口：等价于 bn_normalize_affine_with_impl(BnNormImpl::AUTO, ...)
void bn_normalize_affine(const float* x, float* xhat, float* y,
                         std::size_t N, std::size_t C, std::size_t spatial,
                         const float* mean, const float* var,
                         const float* gamma, const float* beta,
                         float eps, float* inv_std_out);

// 显式指定实现入口（测试对拍/诊断用）：
// AUTO 按 CPUDispatch 能力解析；显式 AVX512/AVX2 在未初始化或当前 CPU 不支持、
// 或编译期未启用时回退标量（不会在不支持的 CPU 上执行对应指令）。
// 任一指针为空或 N/C/spatial 为 0 时静默返回（与 exp_neg_clamp 防御口径一致）。
void bn_normalize_affine_with_impl(BnNormImpl impl,
                                   const float* x, float* xhat, float* y,
                                   std::size_t N, std::size_t C, std::size_t spatial,
                                   const float* mean, const float* var,
                                   const float* gamma, const float* beta,
                                   float eps, float* inv_std_out);

// ==============================================================================
// CPU 能力检测和路由（单例）
// ==============================================================================

class CPUDispatch {
public:
    // 获取单例实例
    static CPUDispatch& instance();

    // 初始化（网络初始化时调用一次）
    // 调用 runtime::device::CpuProbe 检测 CPU 能力并缓存结果
    void init();

    // 获取当前最佳 GEMM 实现
    GemmImpl best_gemm_impl() const;

    // 强制设置 GEMM 实现（用于测试或手动覆盖）
    void set_gemm_impl(GemmImpl impl);

    // ---- CPU 指令集检测查询 ----

    bool has_avx512() const;    // AVX-512F + VL + BW + DQ
    bool has_avx2() const;      // AVX2
    bool has_avx() const;       // AVX
    bool has_sse42() const;     // SSE4.2
    bool has_sse2() const;      // SSE2
    bool has_fma() const;       // FMA3

    // ---- CPU 信息查询 ----

    // CPU 品牌字符串
    std::string cpu_brand() const;

    // 硬件线程数
    size_t hw_thread_count() const;

    // 物理核心数
    size_t physical_core_count() const;

    // 是否已初始化
    bool is_initialized() const { return initialized_; }

private:
    CPUDispatch() = default;
    ~CPUDispatch() = default;
    CPUDispatch(const CPUDispatch&) = delete;
    CPUDispatch& operator=(const CPUDispatch&) = delete;

    // 根据缓存的 CPU 能力选择最佳实现
    void select_best_impl();

    bool initialized_ = false;
    GemmImpl best_impl_ = GemmImpl::NAIVE;

    // CPU 特性缓存（由 init() 填充）
    bool has_avx512_ = false;
    bool has_avx2_ = false;
    bool has_avx_ = false;
    bool has_sse42_ = false;
    bool has_sse2_ = false;
    bool has_fma_ = false;

    std::string cpu_brand_;
    size_t hw_threads_ = 0;
    size_t physical_cores_ = 0;
};

} // namespace AI::neural_network::core
