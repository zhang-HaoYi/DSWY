// test_gpu_dense_backward_dx12.cpp - T10.4 DX12 dense 反向长期回归
//
// 方案：docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md §6 T10.4；
// 口径：docs/开发手册/ai/neural_network/v3/gpu_backend.md §4.2（fp32 算子级门）/
//       §8.1（dense HLSL 缺口已于 T10.0b 修复）。
//
// 目的：把「dense 反向的 DX12 实现」从一次性对拍升级为**长期回归**：
//   - 同一权重 + 同一输入/梯度序列，连续 ≥50 次（本用例 64 次）GPU 前向+反向；
//   - 每次 `max_abs(∇x_gpu, ∇x_cpu) ≤ 1e-4`，且良态（|ref| ≥ 5e-2）`max_ulp ≤ 256`
//     （与 fp32 算子级门同口径）；
//   - **无单调漂移**：首末次误差差 ≤ 1e-5 且误差跨度（max-min）≤ 1e-5；同时打印
//     单调上升步数（诊断项；其判定作用已被 drift_ok 完全覆盖，见文件末尾注释）。
//   - **逐位确定性设门**（修复轮⑦①）：同一输入/权重下 64 轮 ∇x 必须逐字节相同
//     （bit_same_as_first == 64/64），否则 FAIL——GPU 路径上的驻留缓存/scratch 复用
//     若引入非确定性，这是唯一能抓到的判据。
//   - **前向每轮核对**（修复轮⑦②）：不再抽样 5 次，64 轮全部下载前向输出并核对
//     max_abs ≤ 1e-4（门覆盖全部 64 轮，逐轮打印 fwd_max_abs）。
//   - 覆盖 fp32（不做 fp16；fp16 双轨见 test_gpu_parity_fp16）。
//
// 为什么连跑 64 次有意义：GPU 路径上有权重驻留缓存（ensure_params_on_gpu 版本号）、
//   前向输入缓存（backward_gpu_tensor 的零重传前置）、参数梯度 pending scratch
//   （T-P1B 批尾读回）三块跨迭代状态——一次性用例覆盖不到「第 N 次仍正确/不漂移」。
//
// 退出码：0 = 全 PASS；2 = 有 FAIL；77 = 无可用 GPU 上下文（ctest SKIP_RETURN_CODE）。

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/compute/compute_device.h"
#include "AI/neural_network/core/layout.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/gpu/compute_io.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "rhi/device.h"
#include "rhi/force_register_all.h"
#include "rhi/fp16_env.h"

#include "test_op_parity_common.h"  // op_parity::ulp_diff（T9 同口径）

using namespace AI::neural_network;
namespace comp = AI::neural_network::compute;

namespace {

constexpr int kIters = 64;             // ≥50（任务要求「连续 ≥50 次反向」）
constexpr double kFp32MaxAbs = 1e-4;   // fp32 算子级 max_abs 门
constexpr std::uint32_t kFp32UlpGood = 256;  // 良态（|ref| ≥ 5e-2）ULP 门
constexpr double kDriftMax = 1e-5;     // 首末误差差 / 误差跨度上限
constexpr double kGoodAbs = 5e-2;      // 良态定义

int g_fail = 0;

void say(const std::string& s) {
    std::printf("%s\n", s.c_str());
    std::fflush(stdout);
}

void sayf(const char* fmt, ...) {
    char buf[4096];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    say(buf);
}

Tensor make_input(const std::vector<std::size_t>& shape, std::uint32_t seed) {
    std::size_t n = 1;
    for (std::size_t d : shape) n *= d;
    std::vector<float> data(n);
    std::uint32_t s = seed * 2654435761u + 7u;
    for (std::size_t i = 0; i < n; ++i) {
        s = s * 1664525u + 1013904223u;
        data[i] = (static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f - 0.5f) * 2.0f;
    }
    return Tensor(shape, data);
}

// 确定性权重（同 T10.0 探针口径 ±0.245）：weight [out,in] / bias [out]
void fill_params(OperatorBase& op, std::uint32_t seed) {
    auto& params = op.parameters();
    for (std::size_t pi = 0; pi < params.size(); ++pi) {
        Parameter* p = params[pi];
        if (!p) continue;
        Tensor& t = p->value();
        for (std::size_t i = 0; i < t.size(); ++i) {
            const std::int64_t k = static_cast<std::int64_t>(i) +
                                   13 * static_cast<std::int64_t>(pi) +
                                   7 * static_cast<std::int64_t>(seed);
            t.data()[i] = (static_cast<float>(k % 197) - 98.0f) / 400.0f;
        }
        p->touch();
    }
}

void copy_params(OperatorBase& dst, OperatorBase& src) {
    auto& dp = dst.parameters();
    const auto& sp = src.parameters();
    for (std::size_t i = 0; i < dp.size() && i < sp.size(); ++i) {
        if (!dp[i] || !sp[i]) continue;
        Tensor& d = dp[i]->value();
        const Tensor& s = sp[i]->value();
        if (d.size() != s.size()) continue;
        std::copy(s.data(), s.data() + s.size(), d.data());
        dp[i]->touch();
    }
}

struct Diff {
    double max_abs = 0.0;
    double max_rel = 0.0;
    std::uint32_t max_ulp = 0;
    std::uint32_t ulp_good = 0;
    bool bit_equal = false;
    std::size_t elems = 0;
    std::size_t diff_elems = 0;
};

Diff diff_vs(const Tensor& got, const Tensor& ref) {
    Diff d;
    d.elems = ref.size();
    if (got.size() != ref.size() || ref.size() == 0) return d;
    d.bit_equal = std::memcmp(got.data(), ref.data(), ref.size() * sizeof(float)) == 0;
    for (std::size_t i = 0; i < ref.size(); ++i) {
        const float g = got.data()[i];
        const float r = ref.data()[i];
        const double rr = static_cast<double>(r);
        const double ad = std::fabs(static_cast<double>(g) - rr);
        if (std::memcmp(&g, &r, sizeof(float)) != 0) ++d.diff_elems;
        if (ad > d.max_abs) d.max_abs = ad;
        const std::uint32_t u = op_parity::ulp_diff(g, r);
        if (u > d.max_ulp) d.max_ulp = u;
        const double ar = std::fabs(rr);
        if (ar >= kGoodAbs && u > d.ulp_good) d.ulp_good = u;
        if (ar >= 1e-3) {
            const double rel = ad / ar;
            if (rel > d.max_rel) d.max_rel = rel;
        }
    }
    return d;
}

}  // namespace

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    const auto t0 = std::chrono::steady_clock::now();
    say("========================================================================");
    say("T10.4 DX12 dense 反向长期回归：连续 64 次前向+反向（同一权重/输入序列）");
    say("方案 docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md §6 T10.4");
    say("门：每轮反向 max_abs<=1e-4 且良态 ulp@5e-2<=256；每轮前向 max_abs<=1e-4（64/64 "
        "全覆盖）；首末误差差/跨度<=1e-5（无漂移）；∇x 64/64 逐字节相同（确定性门）");
    say("========================================================================");

    sayf("[DEV] force_register_all -> %d", rhi::force_register_all());
    auto& ctx = comp::compute_context::instance();
    if (!ctx.initialize(rhi::backend_type::directx12) || !ctx.available()) {
        say("[SKIP] 无可用 GPU 上下文: " + ctx.last_error());
        ctx.shutdown();
        return 77;
    }
    {
        rhi::device_info info{};
        try {
            info = ctx.device()->get_device_info();
        } catch (...) {
        }
        sayf("[DENSE-BWD-ENV] backend=%d adapter=\"%s\" feature_level=%d (%s) "
             "fp16_native=%d legacy_flag=%d native_override=%d（本用例纯 fp32）",
             static_cast<int>(info.backend), info.device_name.c_str(),
             info.feature_level, info.feature_level_name.c_str(),
             info.fp16_native_available ? 1 : 0, rhi::fp16_legacy_fp32 ? 1 : 0,
             rhi::g_dx12_native_fp16_avail_override.load(std::memory_order_relaxed));
    }
    AI::neural_network::ensure_built_in_registered();

    constexpr std::size_t kIn = 256;
    constexpr std::size_t kOut = 512;
    constexpr std::size_t kBatch = 4;

    operators::DenseOperator op(kIn, kOut);
    fill_params(op, 71);
    operators::DenseOperator ref_op(kIn, kOut);
    copy_params(ref_op, op);

    const Tensor input = make_input({kBatch, kIn}, 91);
    const Tensor grad = make_input({kBatch, kOut}, 92);

    // CPU 参考前向/反向（同一数值权重；ref_op 与 op 完全独立）
    auto ref_fwd = ref_op.forward(input);
    if (!ref_fwd.ok()) {
        say("[DENSE-BWD] FAIL: CPU 参考前向失败: " + ref_fwd.message());
        ctx.shutdown();
        return 2;
    }
    auto ref_bwd = ref_op.backward(grad);
    if (!ref_bwd.ok() || ref_bwd.value().size() != input.size()) {
        say("[DENSE-BWD] FAIL: CPU 参考反向失败/形状不符: " +
            (ref_bwd.ok() ? "size != input" : ref_bwd.message()));
        ctx.shutdown();
        return 2;
    }
    const Tensor& dx_ref = ref_bwd.value();
    sayf("[DENSE-BWD] in=%zu out=%zu batch=%zu input_elems=%zu grad_elems=%zu "
         "dx_elems=%zu",
         kIn, kOut, kBatch, input.size(), grad.size(), dx_ref.size());

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
    if (!gop) {
        say("[DENSE-BWD] FAIL: DenseOperator 未多继承 GpuOperator");
        ctx.shutdown();
        return 2;
    }
    gop->set_compute_device(comp::compute_device::RHI);
    if (!gop->gpu_enabled()) {
        say("[DENSE-BWD] FAIL: gpu_enabled()=false（设备=RHI 且 GPU 可用时应为 true）");
        ctx.shutdown();
        return 2;
    }
    op.warm_prologue_params(LayoutKind::image);  // 权重驻留一次；跨迭代零重传
    say("[DENSE-BWD] 权重驻留完成（warm_prologue_params，LayoutKind::image）");

    std::vector<double> errors;
    errors.reserve(kIters);
    std::vector<double> fwd_errors;
    fwd_errors.reserve(kIters);
    Tensor first_dx;
    std::size_t bit_stable = 0;
    std::size_t fwd_checked = 0;
    int completed = 0;
    bool fail = false;

    for (int it = 0; it < kIters; ++it) {
        gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(input, LayoutKind::image);
        auto fwd = op.forward_device(ci);
        if (!fwd.ok() || !fwd.value().has_gpu()) {
            sayf("[DENSE-BWD] it=%02d FAIL: GPU 前向未成立（%s）", it,
                 fwd.ok() ? "返回 CPU 结果（内部回退）" : fwd.message().c_str());
            fail = true;
            break;
        }
        // 前向核对：每轮都下载并核对（修复轮⑦②：门覆盖全部 64 轮，不再抽样；
        // 前向输出只有 4×512=2048 个 float，逐轮下载代价可忽略）。
        gpu::GpuTensor dl = fwd.value().gpu.share_buffer();
        if (!ctx.download_from_gpu(dl)) {
            sayf("[DENSE-BWD] it=%02d FAIL: 前向输出下载失败: %s", it,
                 ctx.last_error().c_str());
            fail = true;
            break;
        }
        Tensor got(dl.has_shape() ? dl.shape()
                                  : std::vector<std::size_t>{dl.host_data().size()});
        {
            std::size_t n = std::min(got.size(), dl.host_data().size());
            std::copy(dl.host_data().begin(),
                      dl.host_data().begin() + static_cast<std::ptrdiff_t>(n),
                      got.data());
        }
        const double fwd_max_abs = diff_vs(got, ref_fwd.value()).max_abs;
        fwd_errors.push_back(fwd_max_abs);
        ++fwd_checked;

        auto bwd = gop->run_gpu_backward(grad);
        if (!bwd.ok()) {
            sayf("[DENSE-BWD] it=%02d FAIL: run_gpu_backward 失败: %s", it,
                 bwd.message().c_str());
            fail = true;
            break;
        }
        gop->clear_pending_param_grads();  // 丢弃本轮 dW/db pending（本用例只验 ∇x）
        const Tensor& dx = bwd.value();
        if (dx.size() != dx_ref.size()) {
            sayf("[DENSE-BWD] it=%02d FAIL: ∇x 形状不符（%zu != %zu）", it, dx.size(),
                 dx_ref.size());
            fail = true;
            break;
        }
        const Diff d = diff_vs(dx, dx_ref);
        errors.push_back(d.max_abs);
        ++completed;
        if (first_dx.size() == 0) {
            first_dx = dx;
            bit_stable = 1;
        } else if (dx.size() == first_dx.size() &&
                   std::memcmp(dx.data(), first_dx.data(),
                               dx.size() * sizeof(float)) == 0) {
            ++bit_stable;
        }
        sayf("[DENSE-BWD] it=%02d max_abs=%-11.4g max_ulp=%-10u ulp@5e-2=%-6u "
             "max_rel=%-10.4g diff=%zu/%zu fwd_max_abs=%-11.4g bit_same_as_first=%d",
             it, d.max_abs, d.max_ulp, d.ulp_good, d.max_rel, d.diff_elems, d.elems,
             fwd_max_abs,
             (first_dx.size() && dx.size() == first_dx.size() &&
              std::memcmp(dx.data(), first_dx.data(), dx.size() * sizeof(float)) == 0)
                 ? 1
                 : 0);
        if (d.max_abs > kFp32MaxAbs || d.ulp_good > kFp32UlpGood) {
            sayf("[DENSE-BWD] it=%02d FAIL: 超过 fp32 门（max_abs<=1e-4 且 ulp@5e-2<=256）",
                 it);
            fail = true;
            break;
        }
        // 前向门（修复轮⑦②）：每轮都判，不再抽样。
        if (fwd_max_abs > kFp32MaxAbs) {
            sayf("[DENSE-BWD] it=%02d FAIL: 前向超过 fp32 门（fwd_max_abs=%.6g > 1e-4）",
                 it, fwd_max_abs);
            fail = true;
            break;
        }
    }

    // ── 判定：次数 / 每次门 / 无漂移（首末差 + 跨度）──────────────────────────
    say("");
    bool ok = !fail && completed == kIters && completed >= 50;
    double err_first = -1.0, err_last = -1.0, err_min = -1.0, err_max = -1.0;
    double err_span = -1.0, err_first_last = -1.0;
    int increasing_steps = 0;
    if (!errors.empty()) {
        err_first = errors.front();
        err_last = errors.back();
        err_min = *std::min_element(errors.begin(), errors.end());
        err_max = *std::max_element(errors.begin(), errors.end());
        err_span = err_max - err_min;
        err_first_last = std::fabs(err_last - err_first);
        for (std::size_t i = 1; i < errors.size(); ++i) {
            if (errors[i] > errors[i - 1]) ++increasing_steps;
        }
        const bool all_within = std::all_of(errors.begin(), errors.end(),
                                            [](double e) { return e <= kFp32MaxAbs; });
        // 修复轮⑦③：旧判据 mono_drift =（increasing_steps 全单调）&& |last-first|>kDriftMax
        // 中后半句已被 drift_ok（|last-first|<=1e-5 且 span<=1e-5）完全覆盖 ⇒ drift_ok
        // 成立时 mono_drift 恒 false，是冗余死判据，删除；increasing_steps 仅作诊断打印。
        const bool drift_ok = err_first_last <= kDriftMax && err_span <= kDriftMax;
        ok = ok && all_within && drift_ok;
        sayf("[DENSE-BWD-SUM] iters=%d/%d first=%.6g last=%.6g min=%.6g max=%.6g "
             "span=%.3g |last-first|=%.3g increasing_steps=%d/%zu",
             completed, kIters, err_first, err_last, err_min, err_max, err_span,
             err_first_last, increasing_steps, errors.size() - 1);
        sayf("[DENSE-BWD-SUM] 无漂移判据: |last-first|<=%.0e 且 span<=%.0e => %s；"
             "单调上升步=%d/%zu（诊断项，不参与判定——其判定作用已被 drift_ok 覆盖）",
             kDriftMax, kDriftMax, (err_first_last <= kDriftMax && err_span <= kDriftMax)
                                       ? "PASS"
                                       : "FAIL",
             increasing_steps, errors.size() - 1);
    } else {
        say("[DENSE-BWD-SUM] FAIL: 无有效迭代样本");
        ok = false;
    }
    double fwd_worst = 0.0;
    for (double e : fwd_errors) fwd_worst = std::max(fwd_worst, e);
    // 修复轮⑦②：前向门覆盖全部 64 轮（每轮都核对；抽样会漏掉「第 N 轮才漂」的情形）。
    const bool fwd_all_checked = fwd_checked == static_cast<std::size_t>(kIters) &&
                                 completed == kIters;
    const bool fwd_ok = !fwd_errors.empty() && fwd_worst <= kFp32MaxAbs && fwd_all_checked;
    sayf("[DENSE-BWD-SUM] 前向核对次数=%zu/%d worst_max_abs=%.6g "
         "判定(max_abs<=1e-4 且 64/64 全覆盖)=%s",
         fwd_checked, kIters, fwd_worst, fwd_ok ? "PASS" : "FAIL");
    // 修复轮⑦①：bit_same_as_first 从「只打印」升级为门：同输入同权重下 GPU 路径应确定性，
    // 64/64 逐字节相同才算过（∇x 任意一轮与首轮不同 ⇒ FAIL）。
    const bool bit_ok = completed > 0 && bit_stable == static_cast<std::size_t>(completed);
    sayf("[DENSE-BWD-SUM] ∇x 逐字节稳定性: bit_same_as_first=%zu/%d => %s"
         "（门：必须 %d/%d 全同；不稳定即 FAIL）",
         bit_stable, completed, bit_ok ? "STABLE" : "UNSTABLE", kIters, kIters);
    if (!fwd_ok) ok = false;
    if (!bit_ok) ok = false;
    if (!ok) g_fail = 1;

    const auto t1 = std::chrono::steady_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
    sayf("[DENSE-BWD-SUM] 耗时=%lld ms", static_cast<long long>(ms));
    say("");
    say(std::string("=== ") + (ok ? "ALL PASSED" : "FAILED") +
        " iters=" + std::to_string(completed) + "/" + std::to_string(kIters) +
        " hard_failures=" + std::to_string(g_fail) + " ===");
    ctx.shutdown();
    return ok ? 0 : 2;
}
