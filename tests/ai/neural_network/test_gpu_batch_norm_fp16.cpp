// test_gpu_batch_norm_fp16.cpp - P3 BN fp16 专项测试（方案 §5.2/§5.3 + §10 P3 测试门）
//
// 覆盖（§5.3 专项全清单）：
//   组0（纯 CPU）：pick_shader 4 组 BN 变体**独立 name/source 断言**（R6：变体共名会
//       错命中 set_shader 缓存——name 优先键的 CPU 级钉死）。
//   组1（GPU，手动 dispatch 直测 stats 核）：mean/var/std_dev 输出为 plain fp32 缓冲
//       可直接下载 ⇒ 三断言：
//       ① vs master fp32 参考：推导包络（half 输入量化 u=2^-11 + fp32 累积 count·2^-24），
//          超限逐元素归因打印（§5.3「超限逐元素归因，禁宽容差掩盖」）；
//       ② vs **量化输入 fp32 复刻参考**（同循环序、输入先 RNE half 往返）：紧包络
//          ⇒ 证明 sum/sum_sq 为 fp32 累积（half 累积在 count=8192 下必超）；
//       ③ **var+eps fp32 域可复现**：拿 GPU 自己的 var 缓冲位型，在 CPU 以 fp32 重算
//          var+eps 与 sqrt，与 GPU std_dev 缓冲比对（≤1e-5 相对；若着色器在 half 域做
//          var+eps，var≈1e-6 通道经 FTZ/量化后 inv_std 误差达数倍 ⇒ 必红）+ 中间位型打印。
//   组2（GPU）：训练态 forward ON vs CPU master（var≈1e-6/1e-4/1e-2/1 四档方差通道 +
//       极端 spatial count=8192 + 非平凡 gamma/beta），输出逐元素推导包络。
//   组3（GPU）：backward ON —— dX/dγ/dβ vs 全 fp32 CPU 参考，逐元素/逐通道推导包络
//       （含 1.14.31 x̂ 驻留 half 存储的二次量化项 + dy 上传 RNE 项 + 写端项）。
//   组4（GPU）：1.14.31 stale 回归 ON 臂 —— 同一实例连续 2 batch「ON 前向 → ON 反向」，
//       每轮对**本轮** CPU 参考达标 + 两轮参考互异元断言（沿用第 1 轮缓存必红）。
//   组5（GPU）：GPU 驻留反向 vs CPU 回退反向**同批对拍**（两分支输入同源，差 = dy 量化 +
//       写端量化 + GPU/CPU sqrt ulp，推导包络）。
//   组6（GPU）：推理态 forward ON vs CPU（running 非默认值，var+eps 同在 fp32 域）。
// 后端：GL 夹具跑全量；DX12 夹具跑核心子集（HLSL 原生）。无 GPU 全部 [跳过] 保持绿。
//
// ═══ 容差推导（§5.3 / §9.2② 纪律：推导式定死、超限逐元素归因、不贴限放宽）═══
//   u_rne  = 2^-11 = 4.8828125e-4 … half RNE 最大**相对**量化误差（0.5ulp；输入上传
//            收口① 与 GL packHalf2x16 均 RNE——P2 探针 2880/2880 实测）。
//   u_rtz  = 2^-10 = 9.765625e-4 … DX12 f32tof16 最大相对量化误差（1ulp=RTZ）。
//            **用户裁决已定：接受不补偿，仅在 ON 轨输出量化主导处包络计入 +2^-11**。
//   e32    = 2^-24 …… fp32 相对 ulp；count 项累加最坏 = count·e32（随机游走实测更小，
//            按最坏给并乘推导余量 k=1.5——不是贴限放宽，余量覆盖 CPU/GPU 运算次序差与
//            FMA 收缩差两个已知结构项）。
//   dabs   = 3e-8 …… half denormal 半间距 2^-25 的安全项（|x| 极小时量化误差下界）。
//   逐通道标量（Xmax/mean_abs/std）**实测取值**（不假设 4σ 上界——正态样本可越界）。
//   var 包络推导：Δ[(q(x)-m_q)²] 平均 ≤ 2·mean|d|·(u·Xmax+u·mean|x|) + (…)²
//            ≤ 4u·std·Xmax + 4u²·Xmax²，加累积 count·e32·var。
//   inv_std 包络：|1/√(v_g+ε) − 1/√(v_r+ε)| ≤ Δv / (2·(v+ε)^1.5) —— 分母含 ε=1e-5
//            ⇒ var≈1e-6 通道仍给得出紧界（half 域做 var+ε 则误差数倍，见组1③）。
//   dX 公式两实现代数同构：dX = g·inv·(dy − mean_dy − x̂·mean_dyx)，逐项传播。
//
// 容差不适用 OFF 轨：OFF 轨回归以 test_gpu_batch_norm 5 用例零变化为门（另跑）。

#include "rhi/force_register_all.h"
#include "debug/test.hpp"

#include "AI/neural_network/core/fp16.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/gpu/shaders/fp16_select.h"
#include "AI/neural_network/gpu/shaders/batch_norm_shader.h"

#include "AI/neural_network/operators/batch_norm_operator.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <random>
#include <string>
#include <vector>

using namespace AI::neural_network;

namespace {

namespace core = AI::neural_network::core;
namespace shaders = AI::neural_network::gpu::shaders;
namespace ops = AI::neural_network::operators;

// ── 容差常量（推导见文件头）──
constexpr float k_u_rne  = 4.8828125e-4f;   // 2^-11 half RNE 最大相对量化误差
constexpr float k_u_rtz  = 9.765625e-4f;    // 2^-10 DX12 f32tof16 RTZ 最大相对量化误差
constexpr float k_e32    = 5.9604644775390625e-8f;  // 2^-24 fp32 相对 ulp
constexpr float k_dabs   = 3.0e-8f;         // denormal 量化绝对安全项（2^-25）
constexpr float k_margin = 1.5f;            // 推导余量（覆盖 CPU/GPU 次序差 + FMA 收缩差）

// GPU 侧半字写端相对量化系数：GL packHalf2x16=RNE；DX12 f32tof16=RTZ（裁决不补偿，
// 包络计入 +2^-11 ⇒ u_rne → u_rtz）
inline float wr_u(bool dx12) { return dx12 ? k_u_rtz : k_u_rne; }

constexpr float k_bn_eps = 1e-5f;           // 算子默认 eps（batch_norm_operator.h:137）

// ── 输入构造：4 通道四档方差（var≈1e-6/1e-4/1e-2/1）+ 非零均值通道 ──
// §5.3「含接近 eps 量级方差的通道」：ch0 var≈1e-6 与 eps=1e-5 同量级，
// 是「var+eps 必须 fp32 域」的判别通道（half 域 FTZ 会让 inv_std 偏数倍）。
Tensor make_bn_input(const std::vector<size_t>& shape, unsigned seed) {
    const size_t C = shape[1];
    const size_t spatial = shape[2] * shape[3];
    static const float k_sigma[4] = {1.0e-3f, 1.0e-2f, 1.0e-1f, 1.0f};
    static const float k_mean[4]  = {0.0f, 0.0f, 0.0f, 0.5f};
    Tensor t(shape);
    std::mt19937 rng(seed);
    std::normal_distribution<float> nd(0.0f, 1.0f);
    for (size_t idx = 0; idx < t.size(); ++idx) {
        const size_t c = (idx / spatial) % C;
        const size_t k = c < 4 ? c : 3;
        t.data()[idx] = k_mean[k] + k_sigma[k] * nd(rng);
    }
    return t;
}

// 通用均匀输入（dy / 简单对拍用，[-1,1)）
Tensor make_uniform(const std::vector<size_t>& shape, unsigned seed) {
    Tensor t(shape);
    std::mt19937 rng(seed);
    for (size_t i = 0; i < t.size(); ++i) {
        t.data()[i] = (static_cast<float>(rng() % 2000) / 1000.0f) - 1.0f;
    }
    return t;
}

// ── 算子工厂：非平凡 gamma/beta（覆盖 fp32 参数缓冲读端，非恒等仿射）──
ops::BatchNormOperator make_bn_op(size_t C) {
    ops::BatchNormOperator op(C);
    auto& gv = op.parameters()[0]->value().values();
    auto& bv = op.parameters()[1]->value().values();
    for (size_t c = 0; c < C; ++c) {
        gv[c] = 0.5f + 0.15f * static_cast<float>(c);
        bv[c] = -0.2f + 0.05f * static_cast<float>(c);
    }
    return op;
}

// ── 逐通道 fp32 统计参考（与 CPU 前向着色器同序：idx 升序 == b 外层 s 内层）──
// quant=true：输入先经 RNE half 往返（复刻收口① 上传量化），供组1② 紧对拍。
struct ChStat {
    float m = 0.0f, var = 0.0f, inv = 0.0f;
    float mean_abs = 0.0f, max_abs = 0.0f;
};

std::vector<ChStat> ref_stats(const Tensor& x, size_t C, bool quant) {
    const size_t spatial = x.ndim() >= 4 ? x.dim(2) * x.dim(3) : x.size() / C;
    const size_t count = x.size() / C;
    std::vector<ChStat> st(C);
    auto q = [&](float v) -> float {
        if (!quant) return v;
        return core::half_bits_to_float(core::float_to_half_bits(v));
    };
    std::vector<float> mean(C, 0.0f), var(C, 0.0f), mabs(C, 0.0f);
    std::vector<float> xmax(C, 0.0f);
    for (size_t idx = 0; idx < x.size(); ++idx) {
        const size_t c = static_cast<size_t>((idx / spatial) % C);
        const float v = q(x.data()[idx]);
        mean[c] += v;
        mabs[c] += std::fabs(v);
        xmax[c] = std::max(xmax[c], std::fabs(v));
    }
    for (size_t c = 0; c < C; ++c) mean[c] /= static_cast<float>(count);
    for (size_t idx = 0; idx < x.size(); ++idx) {
        const size_t c = static_cast<size_t>((idx / spatial) % C);
        const float d = q(x.data()[idx]) - mean[c];
        var[c] += d * d;
    }
    for (size_t c = 0; c < C; ++c) {
        var[c] /= static_cast<float>(count);
        st[c].m = mean[c];
        st[c].var = var[c];
        st[c].inv = 1.0f / std::sqrt(var[c] + k_bn_eps);
        st[c].mean_abs = mabs[c] / static_cast<float>(count);
        st[c].max_abs = xmax[c];
    }
    return st;
}

// ── 包络对拍（逐元素 bound；超限打印归因，不放宽）──
// 返回 max(ratio=|got-ref|/bound)；打印 worst 与全部超限元素（上限 8 个）。
float check_bounds(const std::vector<float>& got, const std::vector<float>& ref,
                   const std::vector<float>& bounds, const char* tag) {
    const size_t n = std::min({got.size(), ref.size(), bounds.size()});
    float max_ratio = 0.0f;
    size_t worst = 0;
    size_t over = 0;
    for (size_t i = 0; i < n; ++i) {
        const float d = std::fabs(got[i] - ref[i]);
        const float b = bounds[i];
        const float r = (b > 0.0f) ? d / b : (d > 0.0f ? 1.0f : 0.0f);
        if (r > max_ratio) { max_ratio = r; worst = i; }
        if (r > 1.0f && over < 8) {
            std::cout << "[OVER " << tag << "] i=" << i
                      << " got=" << got[i] << " ref=" << ref[i]
                      << " bound=" << b << " ratio=" << r << std::endl;
            ++over;
        } else if (r > 1.0f) {
            ++over;
        }
    }
    std::cout << "[" << tag << "] n=" << n << " max_ratio=" << max_ratio
              << " (i=" << worst << " got=" << (worst < n ? got[worst] : 0.0f)
              << " ref=" << (worst < n ? ref[worst] : 0.0f)
              << " bound=" << (worst < n ? bounds[worst] : 0.0f) << ")"
              << " 超限=" << over << std::endl;
    if (got.size() != ref.size()) {
        std::cout << "[OVER " << tag << "] 长度不匹配 got=" << got.size()
                  << " ref=" << ref.size() << std::endl;
    }
    return max_ratio;
}

std::vector<float> to_fvec(const core::aligned_vector<float>& v) {
    return std::vector<float>(v.begin(), v.end());
}
std::vector<float> to_fvec(const Tensor& t) {
    return std::vector<float>(t.data(), t.data() + t.size());
}

// ── ON 前向（precision_scope(true) 下 forward_device → 下载展开 fp32）──
bool bn_on_forward(ops::BatchNormOperator& op, const Tensor& in,
                   std::vector<float>& out, std::string& err) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) { err = "GPU 上下文不可用"; return false; }
    op.set_compute_device(compute::compute_device::RHI);
    compute::precision_scope on_scope(true);   // ON 轨：入口上传 → packed fp16
    auto r = op.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    if (!r.ok()) { err = "forward_device 失败: " + r.message(); return false; }
    if (!r.value().has_gpu()) { err = "结果未在 GPU（CPU 回退，非 ON 轨）"; return false; }
    auto gt = r.value().gpu.share_buffer();
    if (gt.dtype() != gpu::GpuDType::fp16) { err = "输出存储非 fp16（ON 未生效）"; return false; }
    if (!ctx.download_from_gpu(gt)) { err = "下载失败: " + ctx.last_error(); return false; }
    out = gt.host_data();
    return true;
}

// 上传 dy 为 ON 存储（scope ON 时 active_dtype=fp16；校验确实落 fp16）
bool upload_dy(const Tensor& dy, gpu::GpuTensor& gdy, std::string& err) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.allocate_gpu_tensor(gdy, dy.size(), LayoutKind::image, ctx.active_dtype())) {
        err = "dy 分配失败: " + ctx.last_error();
        return false;
    }
    gdy.set_host(dy.values(), LayoutKind::image);
    if (dy.ndim() > 0) gdy.set_shape(dy.shape());
    if (!ctx.upload_to_gpu(gdy)) { err = "dy 上传失败: " + ctx.last_error(); return false; }
    if (gdy.dtype() != gpu::GpuDType::fp16) { err = "dy 非 fp16（ON 未生效）"; return false; }
    return true;
}

// ── 前向输出逐元素包络（组2 共用）──
// 链路：输入上传量化(u_rne，收口① RNE) → x̂ 计算（(q(x)-m_q)·inv_g） → x̂ 写端
// 半字量化(u_wr) → 输出 y=γ·x̂+β 计算 → 输出写端半字量化(u_wr)。
// inv_std 由 var 包络传导：Δinv ≤ Δv/(2(v+ε)^1.5)。
std::vector<float> fwd_bounds(const Tensor& in, const std::vector<ChStat>& st,
                              size_t C, const std::vector<float>& gv,
                              const std::vector<float>& bv, float u_wr) {
    const size_t spatial = in.ndim() >= 4 ? in.dim(2) * in.dim(3) : in.size() / C;
    const size_t count = in.size() / C;
    std::vector<float> b(in.size(), 0.0f);
    for (size_t c = 0; c < C; ++c) {
        const ChStat& s = st[c];
        const float gamma_abs = std::fabs(gv[c]);
        const float beta_abs = std::fabs(bv[c]);
        const float std_r = std::sqrt(s.var);
        // Δv（GPU var vs master var）：4u·std·Xmax + 4u²·Xmax² + count·e32·var（×余量）
        const float dv = k_margin * (4.0f * k_u_rne * std_r * s.max_abs
             + 4.0f * k_u_rne * k_u_rne * s.max_abs * s.max_abs
             + 2.0f * count * k_e32 * s.var);
        const float d_inv = k_margin * (dv / (2.0f * std::pow(s.var + k_bn_eps, 1.5f))
                                        + 4.0f * k_e32 * s.inv);
        const float ex = k_u_rne * s.max_abs + k_dabs;   // |q(x)-x| 通道上界（上传 RNE）
        const float em = k_u_rne * s.mean_abs + k_dabs;  // |m_q-m|
        for (size_t idx = 0; idx < in.size(); ++idx) {
            if (static_cast<size_t>((idx / spatial) % C) != c) continue;
            const float xr = in.data()[idx];
            const float xhat_r = (xr - s.m) * s.inv;
            // x̂ 计算误差 → +x̂ 写端（GPU 半字，u_wr）
            float exh = (ex + em) * s.inv + std::fabs(xr - s.m) * d_inv;
            exh = exh + u_wr * (std::fabs(xhat_r) + exh);
            // y 误差：γ 放大 x̂ 误差 + 输出写端（幅值上界 = |γ|·|x̂|+|β|+γ·exh）
            const float y_mag = gamma_abs * (std::fabs(xhat_r) + exh) + beta_abs;
            b[idx] = k_margin * gamma_abs * exh + u_wr * y_mag;
        }
    }
    return b;
}

// ── 推理态前向输出逐元素包络（组6）──
// y = γ·(q(x)-rm)·inv + β；inv = 1/sqrt(rv+ε) 两端同值（CPU/GPU sqrt 最差 1-2 ulp
// fp32 ⇒ d_inv = 2^-21·inv）；输入上传量化 + 输出写端量化。
std::vector<float> inference_bounds(const Tensor& in,
                                    const core::aligned_vector<float>& rm,
                                    const core::aligned_vector<float>& rv,
                                    size_t C, const std::vector<float>& gv,
                                    const std::vector<float>& bv, float u_wr) {
    const size_t spatial = in.ndim() >= 4 ? in.dim(2) * in.dim(3) : in.size() / C;
    std::vector<float> b(in.size(), 0.0f);
    for (size_t c = 0; c < C; ++c) {
        const float gamma_abs = std::fabs(gv[c]);
        const float beta_abs = std::fabs(bv[c]);
        const float inv = 1.0f / std::sqrt(rv[c] + k_bn_eps);
        const float d_inv = 4.0f * k_e32 * inv;   // CPU/GPU sqrt ulp 差（fp32 域）
        float xmax = 0.0f;
        for (size_t idx = 0; idx < in.size(); ++idx) {
            if (static_cast<size_t>((idx / spatial) % C) == c) {
                xmax = std::max(xmax, std::fabs(in.data()[idx]));
            }
        }
        const float ex = k_u_rne * xmax + k_dabs;
        for (size_t idx = 0; idx < in.size(); ++idx) {
            if (static_cast<size_t>((idx / spatial) % C) != c) continue;
            const float xr = in.data()[idx];
            const float xhat_r = (xr - rm[c]) * inv;
            // 计算误差：输入量化过 inv + inv 的 CPU/GPU ulp 差（推理态 x̂ 无独立存储）
            const float xhat_err = ex * inv + std::fabs(xr - rm[c]) * d_inv;
            const float y_mag = gamma_abs * (std::fabs(xhat_r) + xhat_err) + beta_abs;
            b[idx] = k_margin * gamma_abs * xhat_err + u_wr * y_mag;
        }
    }
    return b;
}

}  // namespace

// ── 反向包络（组3/组4/组5 共用）──
// dX = g·inv·(dy − mean_dy − x̂·mean_dyx)（CPU/GPU 两实现代数同构）；
// 逐项传播：dy 上传量化(u_rne) + x̂ 驻留（输入量化+计算+写端）+ inv 由 Δv 传导
// + Σ 的 count·e32 累积 + dX 写端(u_wr)。
namespace {

struct BwdPack {
    std::vector<float> xhat;      // master x̂（EC）
    std::vector<float> e_xhat;    // x̂ 逐元素误差上界（EC）
    std::vector<float> dx_bounds; // dX 逐元素包络（EC）
    std::vector<float> dg_bounds; // dγ 逐通道包络（C）
    std::vector<float> db_bounds; // dβ 逐通道包络（C）
    std::vector<float> mean_dy;   // [C] master dy 通道均值
    std::vector<float> mean_dyx;  // [C] master Σdy·x̂/N
    // 组5（GPU 驻留 vs CPU 回退）对拍专用：两端 x̂/inv 同源，差=dy 量化+Σ 累积+sqrt ulp
    std::vector<float> emdy_ab;   // [C] Δmean_dy（dy 量化）
    std::vector<float> emdyx_ab;  // [C] Δmean_dyx（dy 量化过 Σ·x̂）
    std::vector<float> d_inv_ab;  // [C] GPU/CPU sqrt+除法 ulp 差
};

BwdPack make_bwd_pack(const Tensor& in, const Tensor& dy, const Tensor& dx_ref,
                      const std::vector<ChStat>& st, const std::vector<float>& gv,
                      size_t C, float u_wr) {
    const size_t spatial = in.dim(2) * in.dim(3);
    const size_t count = in.size() / C;
    BwdPack p;
    p.xhat.assign(in.size(), 0.0f);
    p.e_xhat.assign(in.size(), 0.0f);
    p.dx_bounds.assign(in.size(), 0.0f);
    p.dg_bounds.assign(C, 0.0f);
    p.db_bounds.assign(C, 0.0f);
    p.mean_dy.assign(C, 0.0f);
    p.mean_dyx.assign(C, 0.0f);
    p.emdy_ab.assign(C, 0.0f);
    p.emdyx_ab.assign(C, 0.0f);
    p.d_inv_ab.assign(C, 0.0f);

    std::vector<float> sum_edy(C, 0.0f), sum_dy_abs(C, 0.0f);
    std::vector<float> sum_dyx_abs(C, 0.0f), sum_dyx_cross(C, 0.0f);
    std::vector<float> E_meandy(C, 0.0f), E_meandyx(C, 0.0f);

    for (size_t c = 0; c < C; ++c) {
        const ChStat& s = st[c];
        const float std_r = std::sqrt(s.var);
        const float dv = k_margin * (4.0f * k_u_rne * std_r * s.max_abs
             + 4.0f * k_u_rne * k_u_rne * s.max_abs * s.max_abs
             + 2.0f * count * k_e32 * s.var);
        const float d_inv = k_margin * (dv / (2.0f * std::pow(s.var + k_bn_eps, 1.5f))
                                        + 4.0f * k_e32 * s.inv);
        const float ex = k_u_rne * s.max_abs + k_dabs;   // 输入 x 上传量化（进 x̂）
        const float em = k_u_rne * s.mean_abs + k_dabs;  // |m_q-m|
        p.d_inv_ab[c] = 8.0f * k_e32 * s.inv;            // GPU/CPU sqrt+div ulp 差（fp32）
        for (size_t idx = 0; idx < in.size(); ++idx) {
            if (static_cast<size_t>((idx / spatial) % C) != c) continue;
            const float xr = in.data()[idx];
            const float dyr = dy.data()[idx];
            const float xhat_r = (xr - s.m) * s.inv;
            p.xhat[idx] = xhat_r;
            // x̂ 驻留误差（输入量化 → 计算 → 写端半字）
            float exh = (ex + em) * s.inv + std::fabs(xr - s.m) * d_inv;
            exh = exh + u_wr * (std::fabs(xhat_r) + exh);
            p.e_xhat[idx] = exh;
            // Σ 累积用的 dy 量化项
            const float edy = k_u_rne * std::fabs(dyr) + k_dabs;
            sum_edy[c] += edy;
            sum_dy_abs[c] += std::fabs(dyr);
            sum_dyx_abs[c] += std::fabs(dyr * xhat_r);
            p.mean_dy[c] += dyr;
            p.mean_dyx[c] += dyr * xhat_r;
        }
    }

    // 第二遍：逐元素 dγ/dβ 包络与 dX 包络（需先有完整 x̂/e_xhat）
    for (size_t c = 0; c < C; ++c) {
        const ChStat& s = st[c];
        const float g_abs = std::fabs(gv[c]);
        // Σ dy·x̂ 的交叉误差：|q(dy)q(x̂)−dy·x̂| ≤ |q(dy)−dy|·|q(x̂)| + |dy|·|e_xhat|
        float raw_dyx = 0.0f;
        for (size_t idx = 0; idx < in.size(); ++idx) {
            if (static_cast<size_t>((idx / spatial) % C) != c) continue;
            const float dyr = dy.data()[idx];
            const float edy = k_u_rne * std::fabs(dyr) + k_dabs;
            raw_dyx += edy * (std::fabs(p.xhat[idx]) + p.e_xhat[idx])
                     + std::fabs(dyr) * p.e_xhat[idx];
        }
        // dγ = Σ dy·x̂：交叉误差 + count·e32·Σ|dy·x̂|（累积最坏）
        p.dg_bounds[c] = k_margin * (raw_dyx + 2.0f * count * k_e32 * sum_dyx_abs[c]);
        // dβ = Σ dy：量化 + 累积
        p.db_bounds[c] = k_margin * (sum_edy[c] + 2.0f * count * k_e32 * sum_dy_abs[c]);
        // dX 用的 Σ 误差（mean 形式）
        const float E_sumdy = sum_edy[c] + 2.0f * count * k_e32 * sum_dy_abs[c];
        const float E_sumdyx = raw_dyx + 2.0f * count * k_e32 * sum_dyx_abs[c];
        E_meandy[c] = E_sumdy / static_cast<float>(count);
        E_meandyx[c] = E_sumdyx / static_cast<float>(count);
        p.mean_dy[c] /= static_cast<float>(count);
        p.mean_dyx[c] /= static_cast<float>(count);
        // 组5 对拍专用（两端 x̂ 同源 ⇒ 无 e_xhat 项；仅 dy 量化 + 累积 + sqrt ulp）
        p.emdy_ab[c] = (sum_edy[c] + 2.0f * count * k_e32 * sum_dy_abs[c])
                       / static_cast<float>(count);
        float ab_c = 0.0f;   // Σ|q(dy)·x̂ − dy·x̂| 上界（x̂ 同源 ⇒ 仅 dy 端）
        for (size_t idx = 0; idx < in.size(); ++idx) {
            if (static_cast<size_t>((idx / spatial) % C) != c) continue;
            const float dyr = dy.data()[idx];
            ab_c += (k_u_rne * std::fabs(dyr) + k_dabs) * std::fabs(p.xhat[idx]);
        }
        p.emdyx_ab[c] = (ab_c + 2.0f * count * k_e32 * sum_dyx_abs[c])
                        / static_cast<float>(count);
    }
    for (size_t idx = 0; idx < in.size(); ++idx) {
        const size_t c = static_cast<size_t>((idx / spatial) % C);
        const ChStat& s = st[c];
        const float g_abs = std::fabs(gv[c]);
        const float dyr = dy.data()[idx];
        const float xh = p.xhat[idx];
        const float inner_r = dyr - p.mean_dy[c] - xh * p.mean_dyx[c];
        const float d_inner = (k_u_rne * std::fabs(dyr) + k_dabs)
            + E_meandy[c]
            + p.e_xhat[idx] * std::fabs(p.mean_dyx[c])
            + (std::fabs(xh) + p.e_xhat[idx]) * E_meandyx[c];
        // 通道 d_inv（与 fwd_bounds 同式）
        const float std_r = std::sqrt(s.var);
        const float dv = k_margin * (4.0f * k_u_rne * std_r * s.max_abs
             + 4.0f * k_u_rne * k_u_rne * s.max_abs * s.max_abs
             + 2.0f * count * k_e32 * s.var);
        const float d_inv = k_margin * (dv / (2.0f * std::pow(s.var + k_bn_eps, 1.5f))
                                        + 4.0f * k_e32 * s.inv);
        const float core = g_abs * s.inv * d_inner + g_abs * d_inv * std::fabs(inner_r);
        p.dx_bounds[idx] = k_margin * core
                         + u_wr * (std::fabs(dx_ref.data()[idx]) + core);
    }
    return p;
}

}  // namespace

// ═══════════════════════════════════════════════════════════════════════════
// 夹具：CPU / GL 全量 / DX12 核心子集
// ═══════════════════════════════════════════════════════════════════════════
class fp16_bn_cpu_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};
class fp16_bn_gl_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};
class fp16_bn_dx12_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::directx12);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

#define BN16_SKIP_IF_NO_GPU(ctx)                                              \
    do {                                                                      \
        if (!(ctx).available()) {                                             \
            std::cout << "[跳过] GPU 上下文不可用（真机验证待用户）" << std::endl; \
            DEBUG_EXPECT_TRUE(true);                                          \
            return;                                                           \
        }                                                                     \
    } while (0)

// ═══════════════════════════════════════════════════════════════════════════
// 组0（纯 CPU）：pick_shader 独立 name/source 断言（R6）
// ═══════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(fp16_bn_cpu_fixture, bn_fp16_pick_names_cpu) {
    struct PickCase {
        const char* tag;
        const char* glsl;
        const char* fp16_glsl;
        const char* hlsl;
        const char* fp16_hlsl;
        const char* base;
    };
    const PickCase cases[] = {
        {"bn_stats_forward", shaders::k_bn_stats_forward_glsl,
         shaders::k_bn_stats_forward_fp16_glsl, shaders::k_bn_stats_forward_hlsl,
         shaders::k_bn_stats_forward_fp16_hlsl, "bn_stats_forward"},
        {"bn_output", shaders::k_bn_output_glsl, shaders::k_bn_output_fp16_glsl,
         shaders::k_bn_output_hlsl, shaders::k_bn_output_fp16_hlsl, "bn_output"},
        {"bn_backward", shaders::k_bn_backward_glsl, shaders::k_bn_backward_fp16_glsl,
         shaders::k_bn_backward_hlsl, shaders::k_bn_backward_fp16_hlsl, "bn_backward"},
        {"bn_inference_forward", shaders::k_bn_inference_forward_glsl,
         shaders::k_bn_inference_forward_fp16_glsl, shaders::k_bn_inference_forward_hlsl,
         shaders::k_bn_inference_forward_fp16_hlsl, "bn_inference_forward"},
    };
    int checked = 0;
    for (const auto& c : cases) {
        const auto p32 = shaders::pick_shader(c.glsl, c.fp16_glsl, c.hlsl, c.fp16_hlsl,
                                              c.base, /*dx12=*/false, gpu::GpuDType::fp32);
        const auto p16 = shaders::pick_shader(c.glsl, c.fp16_glsl, c.hlsl, c.fp16_hlsl,
                                              c.base, /*dx12=*/false, gpu::GpuDType::fp16);
        const auto p32d = shaders::pick_shader(c.glsl, c.fp16_glsl, c.hlsl, c.fp16_hlsl,
                                               c.base, /*dx12=*/true, gpu::GpuDType::fp32);
        const auto p16d = shaders::pick_shader(c.glsl, c.fp16_glsl, c.hlsl, c.fp16_hlsl,
                                               c.base, /*dx12=*/true, gpu::GpuDType::fp16);
        // name：fp16 必带 `_fp16` 后缀、两轨名不等（共名错命中缓存 = R6 陷阱）
        DEBUG_EXPECT_TRUE(p32.name == std::string(c.base));
        DEBUG_EXPECT_TRUE(p16.name == std::string(c.base) + "_fp16");
        DEBUG_EXPECT_TRUE(p16.name != p32.name);
        DEBUG_EXPECT_TRUE(p32d.name == std::string(c.base));
        DEBUG_EXPECT_TRUE(p16d.name == std::string(c.base) + "_fp16");
        // source：四象限 fp16 ≠ fp32、均非空、GLSL ≠ HLSL（后端轴）
        DEBUG_EXPECT_TRUE(p16.source != p32.source);
        DEBUG_EXPECT_TRUE(p16d.source != p32d.source);
        DEBUG_EXPECT_TRUE(p32.source && p32.source[0] != '\0');
        DEBUG_EXPECT_TRUE(p16.source && p16.source[0] != '\0');
        DEBUG_EXPECT_TRUE(std::string(c.glsl) != std::string(c.hlsl));
        DEBUG_EXPECT_TRUE(std::string(c.fp16_glsl) != std::string(c.fp16_hlsl));
        ++checked;
    }
    std::cout << "[pick] BN 4 组变体独立 name/source 断言通过" << std::endl;
    DEBUG_EXPECT_EQ(checked, 4);
}

// ═══════════════════════════════════════════════════════════════════════════
// 组1：stats 核手动 dispatch 直测（§5.3：mean/var/inv_std 包络 + var+ε fp32 域）
// ═══════════════════════════════════════════════════════════════════════════
namespace {

void bn_stats_dispatch_case(const char* tag) {
    auto& ctx = compute::compute_context::instance();
    BN16_SKIP_IF_NO_GPU(ctx);
    const bool dx12 = ctx.backend() == rhi::backend_type::directx12;

    // 极端 spatial：count = N·H·W = 2·64·64 = 8192/通道（§5.3）
    const std::vector<size_t> shape = {2, 4, 64, 64};
    const size_t C = 4, N = 2, S = 4096, EC = 2 * 4 * 64 * 64;
    const size_t count = N * S;
    const Tensor in = make_bn_input(shape, 5);

    // GPU 侧缓冲：输入 packed fp16；mean/var/std plain fp32；normalized packed fp16
    gpu::GpuTensor gin, gnorm, gmean, gvar, gstd;
    DEBUG_EXPECT_TRUE(ctx.allocate_gpu_tensor(gin, EC, LayoutKind::image, gpu::GpuDType::fp16));
    gin.set_host(in.values(), LayoutKind::image);
    gin.set_shape(shape);
    DEBUG_EXPECT_TRUE(ctx.upload_to_gpu(gin));
    DEBUG_EXPECT_TRUE(ctx.allocate_gpu_tensor(gnorm, EC, LayoutKind::image, gpu::GpuDType::fp16));
    DEBUG_EXPECT_TRUE(ctx.allocate_gpu_tensor(gmean, C, LayoutKind::image, gpu::GpuDType::fp32));
    DEBUG_EXPECT_TRUE(ctx.allocate_gpu_tensor(gvar, C, LayoutKind::image, gpu::GpuDType::fp32));
    DEBUG_EXPECT_TRUE(ctx.allocate_gpu_tensor(gstd, C, LayoutKind::image, gpu::GpuDType::fp32));

    uint32_t eps_bits;
    const float eps = k_bn_eps;
    std::memcpy(&eps_bits, &eps, sizeof(float));

    rhi::compute_shader_config cfg;
    {
        const auto pick = shaders::pick_shader(
            shaders::k_bn_stats_forward_glsl, shaders::k_bn_stats_forward_fp16_glsl,
            shaders::k_bn_stats_forward_hlsl, shaders::k_bn_stats_forward_fp16_hlsl,
            "bn_stats_forward", dx12, gpu::GpuDType::fp16);
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = {static_cast<uint32_t>(C), static_cast<uint32_t>(EC),
                          static_cast<uint32_t>(S), static_cast<uint32_t>(N), eps_bits};
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0},
        {3, rhi::descriptor_type::storage_buffer, 1, 0},
        {4, rhi::descriptor_type::storage_buffer, 1, 0}};
    auto* disp = ctx.dispatcher();
    DEBUG_EXPECT_TRUE(disp->set_shader(cfg));
    DEBUG_EXPECT_TRUE(disp->create_and_bind_descriptor_set(bindings));
    disp->bind_buffer(0, &gin.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &gmean.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(2, &gvar.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(3, &gstd.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(4, &gnorm.buffer(), rhi::descriptor_type::storage_buffer);
    auto dr = disp->dispatch_global(static_cast<uint32_t>(C), 1, 1);
    DEBUG_EXPECT_TRUE(dr.success);
    if (!dr.success) {
        std::cout << "[" << tag << "] dispatch 失败: " << dr.error_message << std::endl;
        return;
    }
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gmean));
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gvar));
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gstd));

    const auto ms = ref_stats(in, C, false);   // master fp32 参考
    const auto qs = ref_stats(in, C, true);    // 量化输入 fp32 复刻参考

    // ── ① vs master：推导包络（half 输入量化 + 两端累积最坏 2·count·e32）──
    // ── ② vs 量化输入复刻：紧包络（同输入同序 ⇒ 仅 FMA/次序差；half 累积必超）──
    std::vector<float> got(C), ref(C), bnd(C);
    // ① mean
    for (size_t c = 0; c < C; ++c) {
        got[c] = gmean.host_data()[c]; ref[c] = ms[c].m;
        bnd[c] = k_margin * (k_u_rne * ms[c].mean_abs
                             + 2.0f * count * k_e32 * ms[c].mean_abs + k_dabs);
    }
    DEBUG_EXPECT_TRUE(check_bounds(got, ref, bnd, "stats_mean_master") <= 1.0f);
    // ① var（推导见文件头：4u·std·Xmax + 4u²·Xmax² + 累积）
    for (size_t c = 0; c < C; ++c) {
        got[c] = gvar.host_data()[c]; ref[c] = ms[c].var;
        const float std_r = std::sqrt(ms[c].var);
        bnd[c] = k_margin * (4.0f * k_u_rne * std_r * ms[c].max_abs
                             + 4.0f * k_u_rne * k_u_rne * ms[c].max_abs * ms[c].max_abs
                             + 2.0f * count * k_e32 * ms[c].var + k_dabs);
    }
    DEBUG_EXPECT_TRUE(check_bounds(got, ref, bnd, "stats_var_master") <= 1.0f);
    // ① inv_std：Δv/(2(v+ε)^1.5) 传导
    for (size_t c = 0; c < C; ++c) {
        got[c] = 1.0f / gstd.host_data()[c]; ref[c] = ms[c].inv;
        const float std_r = std::sqrt(ms[c].var);
        const float dv = 4.0f * k_u_rne * std_r * ms[c].max_abs
                       + 4.0f * k_u_rne * k_u_rne * ms[c].max_abs * ms[c].max_abs
                       + 2.0f * count * k_e32 * ms[c].var + k_dabs;
        bnd[c] = k_margin * (dv / (2.0f * std::pow(ms[c].var + k_bn_eps, 1.5f))
                             + 4.0f * k_e32 * ms[c].inv);
    }
    DEBUG_EXPECT_TRUE(check_bounds(got, ref, bnd, "stats_invstd_master") <= 1.0f);
    // ② mean（两端同输入同序、无乘加可收缩 ⇒ 实际逐位；包络按最坏给）
    for (size_t c = 0; c < C; ++c) {
        got[c] = gmean.host_data()[c]; ref[c] = qs[c].m;
        bnd[c] = k_margin * (2.0f * count * k_e32 * qs[c].mean_abs + 1.0e-9f);
    }
    DEBUG_EXPECT_TRUE(check_bounds(got, ref, bnd, "stats_mean_quant") <= 1.0f);
    // ② var（FMA 收缩差 ⇒ 两端各自最坏 count·e32·var ×2）
    for (size_t c = 0; c < C; ++c) {
        got[c] = gvar.host_data()[c]; ref[c] = qs[c].var;
        bnd[c] = k_margin * (2.0f * count * k_e32 * qs[c].var
                             + 1.0e-7f * qs[c].var + 1.0e-15f);
    }
    DEBUG_EXPECT_TRUE(check_bounds(got, ref, bnd, "stats_var_quant") <= 1.0f);
    // ② std_dev（CPU sqrt vs GPU sqrt，fp32 域 ulp 级）
    for (size_t c = 0; c < C; ++c) {
        got[c] = gstd.host_data()[c];
        ref[c] = std::sqrt(qs[c].var + k_bn_eps);
        bnd[c] = 1.0e-5f * std::fabs(ref[c]) + 1.0e-12f;
    }
    DEBUG_EXPECT_TRUE(check_bounds(got, ref, bnd, "stats_std_quant") <= 1.0f);

    // ── ③ var+ε fp32 域可复现（位型打印 + CPU fp32 重算对拍）──
    // 若着色器在 half 域做 var+ε：ch0 var≈1e-6 与 ε=1e-5 落 denormal 区（FTZ 即清零）
    // ⇒ inv_std 偏数倍，① 的 stats_invstd_master 与本条必红。
    uint32_t eps_u;
    std::memcpy(&eps_u, &eps, sizeof(float));
    for (size_t c = 0; c < C; ++c) {
        uint32_t vb, sumb, stdb;
        const float v = gvar.host_data()[c];
        const float sum_fp32 = v + eps;                 // CPU fp32 重算 var+ε
        const float std_cpu = std::sqrt(sum_fp32);
        std::memcpy(&vb, &v, sizeof(float));
        std::memcpy(&sumb, &sum_fp32, sizeof(float));
        std::memcpy(&stdb, &std_cpu, sizeof(float));
        uint32_t std_gpu_bits;
        std::memcpy(&std_gpu_bits, &gstd.host_data()[c], sizeof(float));
        const float rel = std::fabs(gstd.host_data()[c] - std_cpu)
                        / std::max(std::fabs(std_cpu), 1.0e-30f);
        std::cout << "[fp32域 " << tag << "] c=" << c
                  << " var_bits=0x" << std::hex << vb
                  << " eps_bits=0x" << eps_u
                  << " (var+eps)_bits=0x" << sumb
                  << " std_gpu_bits=0x" << std_gpu_bits
                  << " std_cpu_bits=0x" << stdb << std::dec
                  << " rel=" << rel
                  << " (master_var=" << ms[c].var << " gpu_var=" << v << ")" << std::endl;
        DEBUG_EXPECT_TRUE(rel <= 1.0e-5f);
    }
}

}  // namespace

DEBUG_TEST_F(fp16_bn_gl_fixture, bn_stats_fp16_dispatch_gl) {
    bn_stats_dispatch_case("stats(GL)");
}
DEBUG_TEST_F(fp16_bn_dx12_fixture, bn_stats_fp16_dispatch_dx12) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    bn_stats_dispatch_case("stats(DX12)");
}

// ═══════════════════════════════════════════════════════════════════════════
// 组2：训练态 forward ON vs CPU master（§5.3 输入构造 + 输出推导包络）
// ═══════════════════════════════════════════════════════════════════════════
namespace {

std::vector<float> op_gv(ops::BatchNormOperator& op) {
    std::vector<float> v(op.parameters()[0]->value().size());
    const auto& src = op.parameters()[0]->value().values();
    std::copy(src.begin(), src.end(), v.begin());
    return v;
}
std::vector<float> op_bv(ops::BatchNormOperator& op) {
    std::vector<float> v(op.parameters()[1]->value().size());
    const auto& src = op.parameters()[1]->value().values();
    std::copy(src.begin(), src.end(), v.begin());
    return v;
}

void bn_forward_on_case(const char* tag) {
    auto& ctx = compute::compute_context::instance();
    BN16_SKIP_IF_NO_GPU(ctx);
    const bool dx12 = ctx.backend() == rhi::backend_type::directx12;
    constexpr size_t C = 4;
    const std::vector<size_t> shape = {2, C, 32, 32};
    const Tensor in = make_bn_input(shape, 17);

    ops::BatchNormOperator op_c = make_bn_op(C);
    op_c.set_training(true);
    auto ref = op_c.forward(in);
    DEBUG_EXPECT_TRUE(ref.ok());
    if (!ref.ok()) return;

    ops::BatchNormOperator op_g = make_bn_op(C);
    std::vector<float> out;
    std::string err;
    if (!bn_on_forward(op_g, in, out, err)) {
        std::cout << "[" << tag << "] 失败: " << err << std::endl;
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    const auto st = ref_stats(in, C, false);
    const auto bounds = fwd_bounds(in, st, C, op_gv(op_g), op_bv(op_g), wr_u(dx12));
    const float ratio = check_bounds(out, to_fvec(ref.value()), bounds, tag);
    DEBUG_EXPECT_TRUE(ratio <= 1.0f);
}

// ═══════════════════════════════════════════════════════════════════════════
// 组3/组4 共用：ON 反向单轮（scope 内前向 + 上传 fp16 dy + 张量反向 + 下载 dX）
// ═══════════════════════════════════════════════════════════════════════════
bool on_backward_round(ops::BatchNormOperator& op, const Tensor& in, const Tensor& dy,
                       std::vector<float>& dx_out, std::string& err) {
    auto& ctx = compute::compute_context::instance();
    op.set_compute_device(compute::compute_device::RHI);
    compute::precision_scope on_scope(true);
    auto fwd = op.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    if (!fwd.ok()) { err = "前向失败: " + fwd.message(); return false; }
    if (!fwd.value().has_gpu()) { err = "前向 CPU 回退（非 ON 轨）"; return false; }
    if (fwd.value().gpu.dtype() != gpu::GpuDType::fp16) {
        err = "前向输出非 fp16（ON 未生效）";
        return false;
    }
    gpu::GpuTensor gdy;
    if (!upload_dy(dy, gdy, err)) return false;
    auto dxg = op.backward_gpu_tensor(gdy);
    if (!dxg.ok()) { err = "backward_gpu_tensor 失败: " + dxg.message(); return false; }
    if (dxg.value().dtype() != gpu::GpuDType::fp16) {
        err = "dX 存储非 fp16（ON 未生效）";
        return false;
    }
    auto gdx = dxg.value().share_buffer();
    if (!ctx.download_from_gpu(gdx)) { err = "dX 下载失败: " + ctx.last_error(); return false; }
    dx_out = gdx.host_data();
    return true;
}

void bn_backward_on_case(const char* tag, unsigned seed_in, unsigned seed_dy) {
    auto& ctx = compute::compute_context::instance();
    BN16_SKIP_IF_NO_GPU(ctx);
    const bool dx12 = ctx.backend() == rhi::backend_type::directx12;
    constexpr size_t C = 4;
    const std::vector<size_t> shape = {2, C, 32, 32};
    const Tensor in = make_bn_input(shape, seed_in);
    const Tensor dy = make_uniform(shape, seed_dy);

    // CPU 全 fp32 参考臂
    ops::BatchNormOperator op_c = make_bn_op(C);
    op_c.set_training(true);
    DEBUG_EXPECT_TRUE(op_c.forward(in).ok());
    auto ref_dx = op_c.backward(dy);
    DEBUG_EXPECT_TRUE(ref_dx.ok());
    if (!ref_dx.ok()) return;
    const auto ref_dg = to_fvec(op_c.parameters()[0]->grad());
    const auto ref_db = to_fvec(op_c.parameters()[1]->grad());

    // 推导包络
    const auto st = ref_stats(in, C, false);
    const auto pack = make_bwd_pack(in, dy, ref_dx.value(), st, op_gv(op_c), C, wr_u(dx12));

    // GPU ON 臂
    ops::BatchNormOperator op_g = make_bn_op(C);
    op_g.set_training(true);
    std::vector<float> dx;
    std::string err;
    if (!on_backward_round(op_g, in, dy, dx, err)) {
        std::cout << "[" << tag << "] 失败: " << err << std::endl;
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    op_g.flush_param_grads_to_parameters();
    DEBUG_EXPECT_TRUE(op_g.parameters()[0]->has_grad());
    DEBUG_EXPECT_TRUE(op_g.parameters()[1]->has_grad());
    if (!op_g.parameters()[0]->has_grad() || !op_g.parameters()[1]->has_grad()) return;

    const float r_dx = check_bounds(dx, to_fvec(ref_dx.value()), pack.dx_bounds,
                                    (std::string(tag) + "/dX").c_str());
    DEBUG_EXPECT_TRUE(r_dx <= 1.0f);
    const float r_dg = check_bounds(to_fvec(op_g.parameters()[0]->grad()), ref_dg,
                                    pack.dg_bounds, (std::string(tag) + "/dgamma").c_str());
    DEBUG_EXPECT_TRUE(r_dg <= 1.0f);
    const float r_db = check_bounds(to_fvec(op_g.parameters()[1]->grad()), ref_db,
                                    pack.db_bounds, (std::string(tag) + "/dbeta").c_str());
    DEBUG_EXPECT_TRUE(r_db <= 1.0f);
}

}  // namespace

DEBUG_TEST_F(fp16_bn_gl_fixture, bn_forward_on_vs_cpu_gl) {
    bn_forward_on_case("bn_fwd(GL)");
}

// ── 组3（GL/DX12）：backward ON vs 全 fp32 参考 ──
DEBUG_TEST_F(fp16_bn_gl_fixture, bn_backward_on_vs_cpu_gl) {
    bn_backward_on_case("bn_bwd(GL)", 17, 19);
}

// ═══════════════════════════════════════════════════════════════════════════
// 组4：1.14.31 stale 回归 ON 臂 —— 同一实例连续 2 batch
// ═══════════════════════════════════════════════════════════════════════════
namespace {
void bn_two_rounds_on_case(const char* tag) {
    auto& ctx = compute::compute_context::instance();
    BN16_SKIP_IF_NO_GPU(ctx);
    const bool dx12 = ctx.backend() == rhi::backend_type::directx12;
    constexpr size_t C = 4;
    const std::vector<size_t> shape = {2, C, 32, 32};
    const Tensor ins[2] = {make_bn_input(shape, 11), make_bn_input(shape, 29)};
    const Tensor dys[2] = {make_uniform(shape, 13), make_uniform(shape, 31)};

    // 逐轮独立 CPU 参考组 + 包络
    Tensor refs[2];
    std::vector<std::vector<float>> ref_dxs(2);
    std::vector<BwdPack> packs(2);
    const auto gv = std::vector<float>{0.5f, 0.65f, 0.8f, 0.95f};
    for (size_t r = 0; r < 2; ++r) {
        ops::BatchNormOperator op_c = make_bn_op(C);
        op_c.set_training(true);
        auto f = op_c.forward(ins[r]);
        DEBUG_EXPECT_TRUE(f.ok());
        if (!f.ok()) return;
        auto b = op_c.backward(dys[r]);
        DEBUG_EXPECT_TRUE(b.ok());
        if (!b.ok()) return;
        refs[r] = b.value();
        ref_dxs[r] = to_fvec(refs[r]);
        packs[r] = make_bwd_pack(ins[r], dys[r], refs[r],
                                 ref_stats(ins[r], C, false), gv, C, wr_u(dx12));
    }
    // 元断言：两轮参考必须互异，否则「第 2 轮沿用第 1 轮」空门禁
    float ref_gap = 0.0f;
    const size_t n = std::min(ref_dxs[0].size(), ref_dxs[1].size());
    for (size_t i = 0; i < n; ++i) {
        ref_gap = std::max(ref_gap, std::fabs(ref_dxs[0][i] - ref_dxs[1][i]));
    }
    std::cout << "[" << tag << "] 两轮 CPU 参考差 max=" << ref_gap << std::endl;
    DEBUG_EXPECT_TRUE(ref_gap > 1.0e-3f);

    // GPU ON 臂：同一实例连续两轮（每轮 前向 → GPU 张量反向 → sync → CPU 反向）
    ops::BatchNormOperator op_g = make_bn_op(C);
    op_g.set_training(true);
    for (size_t r = 0; r < 2; ++r) {
        std::vector<float> dx;
        std::string err;
        if (!on_backward_round(op_g, ins[r], dys[r], dx, err)) {
            std::cout << "[" << tag << "] 第" << (r + 1) << "轮失败: " << err << std::endl;
            DEBUG_EXPECT_TRUE(false);
            return;
        }
        // ① GPU 驻留反向：必须对**本轮**参考达标
        const float ratio = check_bounds(dx, ref_dxs[r], packs[r].dx_bounds,
            (std::string(tag) + "/第" + std::to_string(r + 1) + "轮_gpu").c_str());
        DEBUG_EXPECT_TRUE(ratio <= 1.0f);
        // ② CPU 回退通道（1.14.31 契约）：sync 重建本轮缓存 → CPU 反向
        DEBUG_EXPECT_TRUE(op_g.sync_cpu_backward_cache_from_gpu());
        auto b2 = op_g.backward(dys[r]);
        DEBUG_EXPECT_TRUE(b2.ok());
        if (!b2.ok()) return;
        const float ratio2 = check_bounds(to_fvec(b2.value()), ref_dxs[r],
            packs[r].dx_bounds, (std::string(tag) + "/第" + std::to_string(r + 1) + "轮_cpu").c_str());
        DEBUG_EXPECT_TRUE(ratio2 <= 1.0f);
    }
}
}  // namespace

DEBUG_TEST_F(fp16_bn_gl_fixture, bn_two_rounds_on_stale_gl) {
    bn_two_rounds_on_case("bn两轮ON(GL)");
}

// ═══════════════════════════════════════════════════════════════════════════
// 组5：GPU 驻留反向 vs CPU 回退反向 —— 同批直接对拍
// ═══════════════════════════════════════════════════════════════════════════
namespace {
void bn_gpu_vs_cpu_fallback_case(const char* tag) {
    auto& ctx = compute::compute_context::instance();
    BN16_SKIP_IF_NO_GPU(ctx);
    const bool dx12 = ctx.backend() == rhi::backend_type::directx12;
    constexpr size_t C = 4;
    const std::vector<size_t> shape = {2, C, 32, 32};
    const Tensor in = make_bn_input(shape, 37);
    const Tensor dy = make_uniform(shape, 41);
    const auto gv = std::vector<float>{0.5f, 0.65f, 0.8f, 0.95f};
    const auto st = ref_stats(in, C, false);

    // 臂 A：GPU 驻留反向（resident x̂/mean/var + fp16 dy）
    ops::BatchNormOperator op_a = make_bn_op(C);
    op_a.set_training(true);
    std::vector<float> dx_a;
    std::string err;
    if (!on_backward_round(op_a, in, dy, dx_a, err)) {
        std::cout << "[" << tag << "] 臂A失败: " << err << std::endl;
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    // 臂 B：ON 前向 → sync → CPU 回退反向（x̂/inv_std 同源下载，dy 为 master fp32）
    ops::BatchNormOperator op_b = make_bn_op(C);
    op_b.set_training(true);
    op_b.set_compute_device(compute::compute_device::RHI);
    {
        compute::precision_scope on_scope(true);
        auto f = op_b.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
        DEBUG_EXPECT_TRUE(f.ok() && f.value().has_gpu());
        if (!f.ok() || !f.value().has_gpu()) return;
        DEBUG_EXPECT_TRUE(f.value().gpu.dtype() == gpu::GpuDType::fp16);
    }
    DEBUG_EXPECT_TRUE(op_b.sync_cpu_backward_cache_from_gpu());
    auto dx_b_r = op_b.backward(dy);
    DEBUG_EXPECT_TRUE(dx_b_r.ok());
    if (!dx_b_r.ok()) return;

    // 直接对拍包络：两端 x̂/inv 同源 ⇒ 差 = dy 量化（A 上传 RNE）+ Σ 累积
    // + GPU/CPU sqrt ulp（d_inv_ab）+ dX 写端（仅 A）
    const size_t spatial = in.dim(2) * in.dim(3);
    std::vector<float> bounds(in.size(), 0.0f);
    // dx_ref 占位传 dy（pack 内 dx_bounds 不被本用例消费；x̂/Σ 项与 dx_ref 无关）
    const auto pack = make_bwd_pack(in, dy, dy, st, gv, C, wr_u(dx12));
    for (size_t idx = 0; idx < in.size(); ++idx) {
        const size_t c = static_cast<size_t>((idx / spatial) % C);
        const float g_abs = std::fabs(gv[c]);
        const float dyr = dy.data()[idx];
        const float xh = pack.xhat[idx];
        const float inner_r = dyr - pack.mean_dy[c] - xh * pack.mean_dyx[c];
        const float d_inner = (k_u_rne * std::fabs(dyr) + k_dabs)
            + pack.emdy_ab[c] + std::fabs(xh) * pack.emdyx_ab[c];
        const float core = g_abs * st[c].inv * d_inner
                         + g_abs * pack.d_inv_ab[c] * std::fabs(inner_r);
        bounds[idx] = k_margin * core
                    + wr_u(dx12) * (std::fabs(dx_a[idx]) + core);
    }
    const float ratio = check_bounds(dx_a, to_fvec(dx_b_r.value()), bounds, tag);
    DEBUG_EXPECT_TRUE(ratio <= 1.0f);
}
}  // namespace

DEBUG_TEST_F(fp16_bn_gl_fixture, bn_gpu_vs_cpu_fallback_on_gl) {
    bn_gpu_vs_cpu_fallback_case("bn_ab(GL)");
}

// ═══════════════════════════════════════════════════════════════════════════
// 组6：推理态 forward ON vs CPU（running 非默认）
// ═══════════════════════════════════════════════════════════════════════════
namespace {
void bn_inference_on_case(const char* tag) {
    auto& ctx = compute::compute_context::instance();
    BN16_SKIP_IF_NO_GPU(ctx);
    const bool dx12 = ctx.backend() == rhi::backend_type::directx12;
    constexpr size_t C = 4;
    const std::vector<size_t> shape = {2, C, 32, 32};
    const Tensor in = make_bn_input(shape, 51);

    core::aligned_vector<float> rm(C), rv(C);
    for (size_t c = 0; c < C; ++c) {
        rm[c] = 0.05f * (static_cast<float>(c) - 1.5f);
        rv[c] = (c % 2 == 0) ? 0.5f : 2.0f;   // 非默认（缺省 var=1）
    }

    ops::BatchNormOperator op_c = make_bn_op(C);
    op_c.set_training(false);
    DEBUG_EXPECT_TRUE(op_c.set_running(rm, rv).ok());
    auto ref = op_c.forward(in);
    DEBUG_EXPECT_TRUE(ref.ok());
    if (!ref.ok()) return;

    ops::BatchNormOperator op_g = make_bn_op(C);
    op_g.set_training(false);
    DEBUG_EXPECT_TRUE(op_g.set_running(rm, rv).ok());
    std::vector<float> out;
    std::string err;
    if (!bn_on_forward(op_g, in, out, err)) {
        std::cout << "[" << tag << "] 失败: " << err << std::endl;
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    const auto st = ref_stats(in, C, false);
    const auto bounds = inference_bounds(in, rm, rv, C, op_gv(op_g), op_bv(op_g),
                                         wr_u(dx12));
    (void)st;
    const float ratio = check_bounds(out, to_fvec(ref.value()), bounds, tag);
    DEBUG_EXPECT_TRUE(ratio <= 1.0f);
}
}  // namespace

DEBUG_TEST_F(fp16_bn_gl_fixture, bn_inference_on_vs_cpu_gl) {
    bn_inference_on_case("bn_inf(GL)");
}

// ═══════════════════════════════════════════════════════════════════════════
// DX12 核心子集（HLSL 原生 fp16 变体；含 RTZ 写端包络 +2^-11 裁决项）
// ═══════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(fp16_bn_dx12_fixture, bn_core_on_dx12) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    std::cout << "[DX12] BN fp16 核心子集开始" << std::endl;
    bn_forward_on_case("bn_fwd(DX12)");
    bn_backward_on_case("bn_bwd(DX12)", 17, 19);
    bn_gpu_vs_cpu_fallback_case("bn_ab(DX12)");
    bn_inference_on_case("bn_inf(DX12)");
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
