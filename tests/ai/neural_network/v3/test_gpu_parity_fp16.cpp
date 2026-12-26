// test_gpu_parity_fp16.cpp - T10.4 fp16 双轨对拍（A：legacy fp32 存储 / B：DXC native）
//
// 方案：docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md §1 G2 / §1 G6 / §6 T10.4；
// 口径：docs/开发手册/ai/neural_network/v3/gpu_backend.md §4.2 / §4.3 / §6。
//
// G6 三条硬要求（本目标逐条断言）：
//  ① **两轨必须显式钉住**（否则 DXC 可用时 A 轨会自动选 native、两轨同值）：
//       A 轨 `rhi::fp16_legacy_fp32 = true`（fp32 算 + fp16 存）
//       B 轨 `rhi::g_dx12_native_fp16_avail_override = 1`（DXC cs_6_2 native）
//     钉住后断言 `conv2d`/`dense` 的 A/B 数值**不恒等**（恒等 ⇒ 轨道未生效，FAIL）。
//  ② 计数断言（按探针实测集）：`fp16_native_keys == {conv2d, dense}`（native fp16 源
//     全仓只有这两个键）；`fp16_unsupported_keys == ∅`（13 键全部支持 fp16 ——
//     `conv_bn_silu` 自 T6 起有 fp16 存储核（路线 A，无 native 源），执行器与其它键同口径
//     计入 `fp16_nodes`，不再记 unsupported）。
//     计数来源 = 执行器 `GpuFrameStats::fp16_native_nodes / fp16_unsupported_nodes`
//     逐键单节点计划的实测累计（不是按注册表猜）。
//  ③ 判定口径：fp16 `max_abs ≤ 5e-3`，**ULP 只打印不设门**；双参考（CPU fp32 判定、
//     GPU fp32 只作归因列）。链级 fp16 不承诺（本目标只做算子级）。
//
// 退出码：0 = 全 PASS；2 = 有 FAIL；77 = 无可用 GPU 上下文（ctest SKIP_RETURN_CODE）。

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <variant>
#include <vector>

#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/core/aligned_allocator.h"
#include "AI/neural_network/core/layout.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/gpu/compute_io.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/run/gpu_executor.h"
#include "AI/neural_network/v3/run/interpreter.h"
#include "rhi/device.h"
#include "rhi/force_register_all.h"
#include "rhi/fp16_env.h"

#include "test_op_parity_common.h"  // op_parity::ulp_diff（T9 同口径）
#include "t10_parity_keys.h"        // GPU 对拍键集 + 非 GPU 对拍排除集（T9 修复轮）

using namespace AI::neural_network;
using namespace AI::neural_network::v3;
namespace v3c = AI::neural_network::v3::compile;
namespace v3r = AI::neural_network::v3::registry;
namespace v3run = AI::neural_network::v3::run;
namespace comp = AI::neural_network::compute;

namespace {

constexpr double kFp16MaxAbs = 5e-3;  // G2：fp16 算子级门（ULP 只打印）
constexpr double kGoodAbs = 5e-2;     // 良态 |ref| ≥ 5e-2（ULP 分档口径）
constexpr double kRelFloor = 1e-3;    // max_rel 统计下限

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

std::string shape_str(const std::vector<std::size_t>& s) {
    std::string out = "(";
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (i) out += ",";
        out += std::to_string(s[i]);
    }
    out += ")";
    return out;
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

// ── IR 构造（与 t10_gpu_probe.cpp build_case 逐档同形；tier 语义同探针）────────
ParamValue I(std::int64_t v) { return v; }
ParamValue S(const char* v) { return std::string(v); }
ParamValue B(bool v) { return v; }
ParamValue IL(std::initializer_list<std::int64_t> v) {
    return std::vector<std::int64_t>(v);
}

Value make_value(const std::string& name, const std::string& producer, ValueKind kind) {
    Value v;
    v.name = name;
    v.kind = kind;
    v.dtype = DType::f32;
    v.layout = Layout::nchw;
    v.producer = producer;
    return v;
}

void add_node(Ir& ir, const std::string& name, const std::string& op,
              std::map<std::string, std::string> inputs, const std::string& out,
              Params params) {
    Node n;
    n.name = name;
    n.op_key = op;
    n.version = 1;
    n.inputs = std::move(inputs);
    n.outputs = {{"output_00", out}};
    n.params = std::move(params);
    ir.nodes.push_back(std::move(n));
    ir.values.push_back(make_value(out, name, ValueKind::activation));
}

bool build_case(const std::string& key, int tier, Ir& ir, std::vector<Tensor>& inputs,
                std::string& shape_label) {
    const std::uint32_t seed = static_cast<std::uint32_t>(key.size() * 31 + tier + 1);
    if (key == "conv2d" || key == "conv_bn_silu") {
        if (tier == 3) {
            ir.values.push_back(make_value("x", "", ValueKind::input));
            add_node(ir, "n", key, {{"input_00", "x"}}, "y",
                     {{"in_channels", I(16)}, {"out_channels", I(16)},
                      {"kernel_size", I(1)}, {"stride", I(1)}, {"padding", I(0)}});
            inputs = {make_input({1, 16, 160, 160}, seed)};
        } else {
            const std::size_t hw = (tier == 0) ? 160 : (tier == 1 ? 320 : 640);
            ir.values.push_back(make_value("x", "", ValueKind::input));
            add_node(ir, "n", key, {{"input_00", "x"}}, "y",
                     {{"in_channels", I(3)}, {"out_channels", I(8)},
                      {"kernel_size", I(3)}, {"stride", I(2)}, {"padding", I(1)}});
            inputs = {make_input({1, 3, hw, hw}, seed)};
        }
    } else if (key == "batch_norm") {
        const std::size_t hw = (tier == 0) ? 160 : (tier == 1 ? 320 : 640);
        ir.values.push_back(make_value("x", "", ValueKind::input));
        add_node(ir, "n", "batch_norm", {{"input_00", "x"}}, "y",
                 {{"num_features", I(8)}});
        inputs = {make_input({1, 8, hw, hw}, seed)};
    } else if (key == "silu" || key == "activation" || key == "max_pool2d") {
        const std::size_t hw = (tier == 0) ? 160 : (tier == 1 ? 320 : 640);
        ir.values.push_back(make_value("x", "", ValueKind::input));
        if (key == "max_pool2d") {
            add_node(ir, "n", key, {{"input_00", "x"}}, "y",
                     {{"kernel_size", I(2)}, {"stride", I(2)}, {"padding", I(0)}});
        } else if (key == "activation") {
            add_node(ir, "n", key, {{"input_00", "x"}}, "y", {{"type", S("relu")}});
        } else {
            add_node(ir, "n", key, {{"input_00", "x"}}, "y", {});
        }
        const std::size_t ch = (tier == 2) ? 3 : 8;
        inputs = {make_input({1, ch, hw, hw}, seed)};
    } else if (key == "upsample") {
        const std::size_t hw = (tier == 0) ? 80 : (tier == 1 ? 160 : 320);
        const std::size_t ch = (tier == 2) ? 3 : 8;
        ir.values.push_back(make_value("x", "", ValueKind::input));
        add_node(ir, "n", key, {{"input_00", "x"}}, "y",
                 {{"mode", S("nearest")}, {"scale_factor", I(2)}});
        inputs = {make_input({1, ch, hw, hw}, seed)};
    } else if (key == "concat") {
        const std::size_t hw = (tier == 0) ? 160 : (tier == 1 ? 320 : 640);
        ir.values.push_back(make_value("in_a", "", ValueKind::input));
        ir.values.push_back(make_value("in_b", "", ValueKind::input));
        add_node(ir, "n", "concat", {{"input_00", "in_a"}, {"input_01", "in_b"}}, "y",
                 {{"dim", I(1)}});
        inputs = {make_input({1, 4, hw, hw}, seed),
                  make_input({1, 4, hw, hw}, seed + 101)};
    } else if (key == "c2f") {
        const std::size_t hw = (tier == 0) ? 160 : 320;
        ir.values.push_back(make_value("x", "", ValueKind::input));
        add_node(ir, "n", "c2f", {{"input_00", "x"}}, "y",
                 {{"in_channels", I(8)}, {"out_channels", I(8)}, {"n", I(1)},
                  {"shortcut", B(true)}});
        inputs = {make_input({1, 8, hw, hw}, seed)};
    } else if (key == "sppf") {
        const std::size_t hw = (tier == 0) ? 160 : 320;
        ir.values.push_back(make_value("x", "", ValueKind::input));
        add_node(ir, "n", "sppf", {{"input_00", "x"}}, "y",
                 {{"in_channels", I(8)}, {"out_channels", I(8)}, {"kernel_size", I(5)},
                  {"mid_channels", I(4)}});
        inputs = {make_input({1, 8, hw, hw}, seed)};
    } else if (key == "detect_head") {
        const std::size_t h0 = (tier == 0) ? 20 : 80;
        ir.values.push_back(make_value("in0", "", ValueKind::input));
        ir.values.push_back(make_value("in1", "", ValueKind::input));
        ir.values.push_back(make_value("in2", "", ValueKind::input));
        add_node(ir, "n", "detect_head",
                 {{"input_00", "in0"}, {"input_01", "in1"}, {"input_02", "in2"}}, "y",
                 {{"in_channels_list", IL({8, 16, 32})},
                  {"num_classes", I(4)},
                  {"reg_max", I(16)},
                  {"branch_depth", I(1)},
                  {"strides", IL({8, 16, 32})}});
        inputs = {make_input({1, 8, h0, h0}, seed),
                  make_input({1, 16, h0 / 2, h0 / 2}, seed + 11),
                  make_input({1, 32, h0 / 4, h0 / 4}, seed + 22)};
    } else if (key == "dense") {
        if (tier == 0) {
            ir.values.push_back(make_value("x", "", ValueKind::input));
            add_node(ir, "n", "dense", {{"input_00", "x"}}, "y",
                     {{"in_features", I(64)}, {"out_features", I(128)}});
            inputs = {make_input({1, 64}, seed)};
        } else {
            ir.values.push_back(make_value("x", "", ValueKind::input));
            add_node(ir, "n", "dense", {{"input_00", "x"}}, "y",
                     {{"in_features", I(256)}, {"out_features", I(512)}});
            inputs = {make_input({4, 256}, seed)};
        }
    } else {
        return false;
    }
    ir.outputs = {"y"};
    ir.rebuild_connectivity();
    shape_label = shape_str(std::vector<std::size_t>(inputs[0].shape().begin(),
                                                    inputs[0].shape().end()));
    for (std::size_t i = 1; i < inputs.size(); ++i) {
        shape_label += "+" + shape_str(std::vector<std::size_t>(
                                    inputs[i].shape().begin(), inputs[i].shape().end()));
    }
    return true;
}

// ── 权重（同探针口径 ±0.245）+ BN running 统计 ───────────────────────────────
void collect_bns(OperatorBase* op, std::vector<operators::BatchNormOperator*>& out) {
    if (!op) return;
    if (auto* bn = dynamic_cast<operators::BatchNormOperator*>(op)) {
        out.push_back(bn);
        return;
    }
    if (auto* cmp = dynamic_cast<operators::CompositeOperator*>(op)) {
        for (auto& sub : cmp->sub_operators()) collect_bns(sub.get(), out);
    }
}

void fill_weights(OperatorBase* op, std::uint32_t seed) {
    if (!op) return;
    auto& params = op->parameters();
    for (std::size_t pi = 0; pi < params.size(); ++pi) {
        Parameter* p = params[pi];
        if (!p) continue;
        Tensor& t = p->value();
        float* d = t.data();
        for (std::size_t i = 0; i < t.size(); ++i) {
            const std::int64_t k = static_cast<std::int64_t>(i) +
                                   13 * static_cast<std::int64_t>(pi) +
                                   7 * static_cast<std::int64_t>(seed);
            d[i] = (static_cast<float>(k % 197) - 98.0f) / 400.0f;
        }
        p->touch();
    }
    std::vector<operators::BatchNormOperator*> bns;
    collect_bns(op, bns);
    for (std::size_t bi = 0; bi < bns.size(); ++bi) {
        const std::size_t C = bns[bi]->running_mean().size();
        core::aligned_vector<float> mean(C), var(C);
        for (std::size_t c = 0; c < C; ++c) {
            mean[c] = 0.05f * static_cast<float>((c + 1) % 5) - 0.10f;
            var[c] = 0.45f + 0.10f * static_cast<float>((c + bi) % 7);
        }
        (void)bns[bi]->set_running(mean, var);
    }
}

void fill_plan_weights(ExecPlan& plan, std::uint32_t seed) {
    for (std::size_t i = 0; i < plan.operators.size(); ++i) {
        fill_weights(plan.operators[i].get(), seed + static_cast<std::uint32_t>(i));
    }
}

// ── 度量（fp16：max_abs 设门，ULP 只打印；双参考以 CPU fp32 判定）────────────
struct Metrics {
    bool shape_mismatch = false;
    bool bit_equal = false;
    std::size_t elems = 0;
    std::size_t diff = 0;
    double max_abs = 0.0;
    std::uint32_t max_ulp = 0;
    std::uint32_t ulp_good = 0;
    double max_rel = 0.0;
};

Metrics metrics_vs(const std::vector<float>& got, const std::vector<float>& ref) {
    Metrics m;
    m.elems = ref.size();
    if (got.size() != ref.size()) {
        m.shape_mismatch = true;
        return m;
    }
    if (ref.size() == 0) return m;
    m.bit_equal = std::memcmp(got.data(), ref.data(), ref.size() * sizeof(float)) == 0;
    for (std::size_t i = 0; i < ref.size(); ++i) {
        const float g = got[i];
        const float r = ref[i];
        const double rr = static_cast<double>(r);
        const double d = std::fabs(static_cast<double>(g) - rr);
        if (std::memcmp(&g, &r, sizeof(float)) != 0) ++m.diff;
        if (d > m.max_abs) m.max_abs = d;
        const std::uint32_t u = op_parity::ulp_diff(g, r);
        if (u > m.max_ulp) m.max_ulp = u;
        const double ar = std::fabs(rr);
        if (ar >= kGoodAbs && u > m.ulp_good) m.ulp_good = u;
        if (ar >= kRelFloor) {
            const double rel = d / ar;
            if (rel > m.max_rel) m.max_rel = rel;
        }
    }
    return m;
}

// ── 逐位上传 + 算子 GPU 入口（同 t10_gpu_probe 的测量方式）────────────────────
struct OpRun {
    bool dispatch_ok = false;
    bool gpu_result = false;
    std::string err;
    std::vector<float> data;
};

bool upload_tensor(const Tensor& t, gpu::GpuTensor& out) {
    auto& ctx = comp::compute_context::instance();
    if (!ctx.allocate_gpu_tensor(out, t.size(), LayoutKind::image, ctx.active_dtype())) {
        return false;
    }
    out.set_host(t.values(), LayoutKind::image);
    if (t.ndim() > 0) {
        std::vector<std::size_t> shape(t.shape().begin(), t.shape().end());
        out.set_shape(shape);
    }
    return ctx.upload_to_gpu(out);
}

OpRun run_gpu_op(ExecPlan& plan, const std::vector<Tensor>& inputs) {
    OpRun r;
    auto& ctx = comp::compute_context::instance();
    if (plan.operators.empty()) {
        r.err = "plan.operators 为空";
        return r;
    }
    OperatorBase* op = plan.operators[0].get();
    auto* gop = dynamic_cast<gpu::GpuOperator*>(op);
    if (!gop) {
        r.err = "算子不是 GpuOperator（无 GPU 入口）";
        return r;
    }
    gop->set_compute_device(comp::compute_device::RHI);
    std::vector<gpu::GpuTensor> gts(inputs.size());
    std::vector<gpu::ComputeInput> cis(inputs.size());
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        if (!upload_tensor(inputs[i], gts[i])) {
            r.err = "输入上传 GPU 失败: " + ctx.last_error();
            return r;
        }
        cis[i].device = comp::compute_device::RHI;
        cis[i].layout = LayoutKind::image;
        cis[i].cpu = inputs[i];
        cis[i].gpu = gts[i].share_buffer();
    }
    bool threw = false;
    mylib::result<gpu::ComputeOutput> out = [&]() -> mylib::result<gpu::ComputeOutput> {
        try {
            return (inputs.size() == 1) ? op->forward_device(cis[0])
                                        : op->forward_multi_device(cis);
        } catch (const std::exception& e) {
            threw = true;
            r.err = std::string("GPU 前向抛异常: ") + e.what();
        } catch (...) {
            threw = true;
            r.err = "GPU 前向抛未知异常";
        }
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, r.err);
    }();
    if (threw) return r;
    if (!out.ok()) {
        r.err = out.message();
        return r;
    }
    r.dispatch_ok = true;
    gpu::ComputeOutput& co = out.value();
    if (co.has_gpu()) {
        r.gpu_result = true;
        if (!ctx.download_from_gpu(co.gpu)) {
            r.err = "download_from_gpu 失败: " + ctx.last_error();
            r.gpu_result = false;
            return r;
        }
        r.data = co.gpu.host_data();
    } else if (co.has_cpu()) {
        r.data.assign(co.cpu.data(), co.cpu.data() + co.cpu.size());
    } else {
        r.err = "输出既无 GPU 也无 CPU 数据";
    }
    return r;
}

// ── 显式钉轨（G6）：A = legacy fp32 存储；B = 强制 DXC native ─────────────────
struct Fp16PinScope {
    bool saved_legacy_ = false;
    int saved_override_ = -1;
    bool active_ = false;
    Fp16PinScope(bool fp16, bool legacy, int override_flag)
        : saved_legacy_(rhi::fp16_legacy_fp32),
          saved_override_(
              rhi::g_dx12_native_fp16_avail_override.load(std::memory_order_relaxed)) {
        if (!fp16) return;
        rhi::fp16_legacy_fp32 = legacy;
        if (override_flag >= 0) {
            rhi::g_dx12_native_fp16_avail_override.store(override_flag,
                                                         std::memory_order_relaxed);
        }
        active_ = true;
    }
    ~Fp16PinScope() {
        if (!active_) return;
        rhi::fp16_legacy_fp32 = saved_legacy_;
        rhi::g_dx12_native_fp16_avail_override.store(saved_override_,
                                                     std::memory_order_relaxed);
    }
    Fp16PinScope(const Fp16PinScope&) = delete;
    Fp16PinScope& operator=(const Fp16PinScope&) = delete;
};

// 逐键执行器计数（fp16 覆盖矩阵的可证来源）
struct KeyCounts {
    int fp16_nodes = 0;
    int native_nodes = 0;
    int unsupported_nodes = 0;
    int internal_cpu_nodes = 0;
    int gpu_nodes = 0;
    int fail_fallback_nodes = 0;
    int exception_fallback_nodes = 0;
    bool ran = false;
};

KeyCounts run_executor_fp16(ExecPlan& plan, const std::vector<Tensor>& inputs) {
    KeyCounts kc;
    v3run::GpuExecOptions o;
    o.compare_per_node = false;  // 只要计数，不跑逐节点 CPU 参考
    o.fp16 = true;
    o.fp16_track = "B";  // 执行器内部会钉轨道；这里同时由外层显式钉（见调用点）
    v3run::GpuExecSession session(plan, o);
    auto up = session.upload_weights();
    (void)up;
    auto fr = session.run_frame(inputs);
    if (!fr.ok()) {
        say("[FP16-COUNT] 执行器帧失败: " + fr.message());
        return kc;
    }
    const auto& st = fr.value().stats;
    kc.ran = true;
    kc.fp16_nodes = st.fp16_nodes;
    kc.native_nodes = st.fp16_native_nodes;
    kc.unsupported_nodes = st.fp16_unsupported_nodes;
    kc.internal_cpu_nodes = st.gpu_internal_cpu_nodes;
    kc.gpu_nodes = st.gpu_nodes;
    kc.fail_fallback_nodes = st.gpu_fail_fallback_nodes;
    kc.exception_fallback_nodes = st.gpu_exception_fallback_nodes;
    return kc;
}

}  // namespace

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    const auto t0 = std::chrono::steady_clock::now();

    say("========================================================================");
    say("T10.4 fp16 双轨对拍（A: fp16_legacy_fp32=true / B: native override=1）");
    say("方案 docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md §1 G2/G6 / §6 T10.4");
    say("口径 docs/开发手册/ai/neural_network/v3/gpu_backend.md §4.2 / §4.3 / §6");
    say("门：fp16 max_abs<=5e-3（ULP 只打印）；A/B 不恒等（native 键）；"
        "fp16_native_keys=={conv2d,dense}；fp16_unsupported_keys==∅"
        "（13 键全部支持 fp16；cbs 走路线 A 存储核）");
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
#if defined(MYLIB_RHI_FP16_HAS_DXC)
        const int build_has_dxc = 1;
#else
        const int build_has_dxc = 0;
#endif
        sayf("[FP16-ENV] backend=%d adapter=\"%s\" feature_level=%d fp16_native=%d"
             "(dev=%d,compiler=%d) build_has_dxc=%d native_cache=%d "
             "native_query=%d legacy_flag=%d override=%d",
             static_cast<int>(info.backend), info.device_name.c_str(),
             info.feature_level, info.fp16_native_available ? 1 : 0,
             info.fp16_device_support ? 1 : 0,
             info.fp16_shader_compiler_available ? 1 : 0, build_has_dxc,
             rhi::g_dx12_native_fp16_avail_cache.load(std::memory_order_relaxed),
             rhi::dx12_native_fp16_available() ? 1 : 0, rhi::fp16_legacy_fp32 ? 1 : 0,
             rhi::g_dx12_native_fp16_avail_override.load(std::memory_order_relaxed));
    }

    AI::neural_network::ensure_built_in_registered();
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    const std::vector<std::string> registry_keys = reg.operator_keys();
    std::vector<std::string> flat_keys;
    for (const auto& k : registry_keys) flat_keys.push_back(k);
    // T9 修复轮：键数核对口径 = 注册表键集 − 非 GPU 对拍排除集（kNonGpuParityKeys，
    // 语义 = 不适用本通用单输入算子对拍夹具的三输入复合头，现为 pose_head；T2 起
    // pose_head 已有 GPU 入口，其 CPU↔GPU 对拍在 test_v3_pose_train 的 pose_decode 用例）
    // == kGpuParityKeys（13 键）。
    const std::set<std::string> reg_set(flat_keys.begin(), flat_keys.end());
    const std::set<std::string> excl_set = t10_parity::non_gpu_parity_key_set();
    const std::set<std::string> reg_subset = t10_parity::gpu_parity_subset(reg_set);
    const std::set<std::string> expect_set = t10_parity::probe_key_set();
    sayf("[FP16-KEYS] registry_operator_keys=%zu excluded=%zu gpu_parity_subset=%zu",
         flat_keys.size(), excl_set.size(), reg_subset.size());
    if (reg_subset != expect_set) {
        say("[FP16-KEYS] FAIL: 注册表键集(剔除排除集)与 GPU 对拍键集不一致");
        ++g_fail;
    }
    // 排除集自检：排除键必须真的在注册表里（过期排除会掩盖注册表缩键）。
    for (const auto& k : excl_set) {
        if (reg_set.count(k) == 0) {
            sayf("[FP16-KEYS] FAIL: 排除键不在注册表中: %s", k.c_str());
            ++g_fail;
        }
    }

    // ── 逐档 A/B 两轨（算子级 = 官方门）─────────────────────────────────────
    struct CaseRef {
        const char* key;
        int tier;
    };
    const CaseRef cases[] = {
        {"activation", 0},  {"batch_norm", 0}, {"c2f", 0},   {"concat", 0},
        {"conv2d", 0},      {"conv2d", 3},     {"conv_bn_silu", 0},
        {"dense", 0},       {"dense", 1},      {"detect_head", 0},
        {"max_pool2d", 0},  {"silu", 0},       {"sppf", 0},  {"upsample", 0},
    };

    struct PairStat {
        std::string key;
        std::string shape_label;
        bool identical = false;
        double ab_max_abs = 0.0;
        bool a_ran = false;
        bool b_ran = false;
    };
    std::vector<PairStat> pair_stats;
    std::map<std::string, KeyCounts> counts;

    for (const CaseRef& c : cases) {
        const std::string key = c.key;
        Ir ir;
        std::vector<Tensor> inputs;
        std::string shape_label;
        if (!build_case(key, c.tier, ir, inputs, shape_label)) {
            sayf("[FP16] %-13s BUILD-FAIL tier=%d", c.key, c.tier);
            ++g_fail;
            continue;
        }
        v3c::CompileOptions copts;
        copts.thread_budget = 4;
        auto plan_r = v3c::compile(ir, reg, copts);
        if (!plan_r.ok()) {
            sayf("[FP16] %-13s %s COMPILE-FAIL: %s", c.key, shape_label.c_str(),
                 plan_r.message().c_str());
            ++g_fail;
            continue;
        }
        ExecPlan plan = std::move(plan_r).value();
        const std::uint32_t wseed =
            static_cast<std::uint32_t>(key.size() * 17 + c.tier * 5 + 3);
        fill_plan_weights(plan, wseed);

        // CPU fp32 参考（判定口径；GPU fp32 只作归因 —— 本目标同时给出）
        v3run::Interpreter interp(plan);
        auto ref_r = interp.forward(inputs);
        if (!ref_r.ok() || ref_r.value().empty()) {
            sayf("[FP16] %-13s %s CPU 参考失败: %s", c.key, shape_label.c_str(),
                 ref_r.ok() ? "空输出" : ref_r.message().c_str());
            ++g_fail;
            continue;
        }
        std::vector<float> ref_cpu(ref_r.value()[0].data(),
                                   ref_r.value()[0].data() + ref_r.value()[0].size());

        // GPU fp32 参考（归因列）
        OpRun fp32 = run_gpu_op(plan, inputs);
        const bool have_fp32 = fp32.dispatch_ok && fp32.gpu_result;

        // 逐键执行器计数（同键多档时只跑 tier0 一次）：fp16 覆盖矩阵的可证来源
        if (counts.find(key) == counts.end()) {
            Fp16PinScope pin(true, false, 1);  // 显式钉 B 轨后再进执行器
            counts[key] = run_executor_fp16(plan, inputs);
        }

        // A 轨（legacy = fp32 算 + fp16 存）
        OpRun a;
        double a_ms = 0.0;
        {
            Fp16PinScope pin(true, /*legacy=*/true, -1);
            // 钉住自证：A 轨必须 legacy=true（否则 DXC 可用时会自动选 native）
            if (!rhi::fp16_legacy_fp32) {
                say("[FP16] FAIL: A 轨钉住失败（fp16_legacy_fp32 未置 true）");
                ++g_fail;
            }
            comp::precision_scope scope(true);
            const auto ta0 = std::chrono::steady_clock::now();
            a = run_gpu_op(plan, inputs);
            a_ms = std::chrono::duration<double, std::milli>(
                       std::chrono::steady_clock::now() - ta0).count();
        }
        // B 轨（强制 DXC native；只有 conv2d/dense 有 native 源，其余键无源 ⇒ 仍走 legacy）
        OpRun b;
        double b_ms = 0.0;
        {
            Fp16PinScope pin(true, /*legacy=*/false, 1);
            if (rhi::fp16_legacy_fp32 ||
                rhi::g_dx12_native_fp16_avail_override.load(std::memory_order_relaxed) != 1) {
                say("[FP16] FAIL: B 轨钉住失败（legacy/override 未按 G6 置位）");
                ++g_fail;
            }
            comp::precision_scope scope(true);
            const auto tb0 = std::chrono::steady_clock::now();
            b = run_gpu_op(plan, inputs);
            b_ms = std::chrono::duration<double, std::milli>(
                       std::chrono::steady_clock::now() - tb0).count();
        }

        if (!a.dispatch_ok || !a.gpu_result || !b.dispatch_ok || !b.gpu_result) {
            sayf("[FP16] %-13s %-34s FAIL: A(%s,%s) B(%s,%s)", c.key,
                 shape_label.c_str(), a.dispatch_ok ? "ok" : "dispatch-fail",
                 a.gpu_result ? "gpu" : (a.err.c_str()), b.dispatch_ok ? "ok" : "dispatch-fail",
                 b.gpu_result ? "gpu" : (b.err.c_str()));
            ++g_fail;
            continue;
        }
        const Metrics ma = metrics_vs(a.data, ref_cpu);
        const Metrics mb = metrics_vs(b.data, ref_cpu);
        const Metrics mab = metrics_vs(a.data, b.data);   // A vs B（轨钉自证）
        const double b_vs_gpu32 = have_fp32 ? metrics_vs(b.data, fp32.data).max_abs : -1.0;
        const bool a_pass = !ma.shape_mismatch && ma.max_abs <= kFp16MaxAbs;
        const bool b_pass = !mb.shape_mismatch && mb.max_abs <= kFp16MaxAbs;
        const bool native_key = (key == "conv2d" || key == "dense");
        // 非 native 键的子算子图里可能含 conv2d/dense（c2f/sppf/detect_head），
        // B 轨内部会走 native ⇒ A/B 不同属合法；本目标的硬断言只落在 native 键。
        const bool gate = a_pass && b_pass;
        sayf("[FP16] %-13s %-34s A max_abs=%-10.4g ulp@5e-2=%-8u | B max_abs=%-10.4g "
             "ulp@5e-2=%-8u | A_vs_B bit_equal=%d max_abs=%-10.4g | B_vs_GPUfp32=%-10.4g "
             "| %s%s",
             c.key, shape_label.c_str(), ma.max_abs, ma.ulp_good, mb.max_abs, mb.ulp_good,
             mab.bit_equal ? 1 : 0, mab.max_abs, b_vs_gpu32, gate ? "PASS" : "FAIL",
             native_key ? (mab.bit_equal ? "  [NATIVE-KEY-IDENTICAL]" : "  [NATIVE-KEY-DISTINCT]")
                        : "");
        if (!gate) ++g_fail;
        // cbs：本轮新增 fp16 存储核（路线 A，无 native 源 ⇒ A/B 同源恒等），
        // 报告单次 op 调用耗时（含上下载，无 baseline；首次含管线编译）
        if (key == "conv_bn_silu") {
            sayf("[FP16-TIME] conv_bn_silu %s 单次op调用(含上下载) A=%.3f ms B=%.3f ms",
                 shape_label.c_str(), a_ms, b_ms);
        }

        PairStat ps;
        ps.key = key;
        ps.shape_label = shape_label;
        ps.identical = mab.bit_equal;
        ps.ab_max_abs = mab.max_abs;
        ps.a_ran = true;
        ps.b_ran = true;
        pair_stats.push_back(ps);
    }

    // ── 断言 1：native 键 A/B 必须不恒等（恒等 ⇒ 轨未钉住 / FAIL）────────────
    say("");
    std::map<std::string, bool> native_key_distinct;
    for (const auto& ps : pair_stats) {
        if (ps.key != "conv2d" && ps.key != "dense") continue;
        if (!ps.a_ran) continue;
        const bool distinct = !ps.identical;
        native_key_distinct[ps.key] = native_key_distinct[ps.key] || distinct;
        sayf("[FP16-PIN] %-13s %-34s A_vs_B bit_equal=%d max_abs=%.4g => %s", ps.key.c_str(),
             ps.shape_label.c_str(), ps.identical ? 1 : 0, ps.ab_max_abs,
             distinct ? "DISTINCT(轨已钉住)" : "IDENTICAL(两轨同值)");
    }
    for (const auto& [key, distinct] : native_key_distinct) {
        if (!distinct) {
            sayf("[FP16-PIN] FAIL: %s 的 A/B 两轨数值恒等 ⇒ 轨道未生效", key.c_str());
            ++g_fail;
        }
    }
    {
        // native 源集合自证（G6：全仓仅 conv2d/dense）；cbs 只有存储变体（无 native 源），
        // 不计入 native 集合，其 fp16 门由上面 A/B 轨直测
        bool conv_ok = native_key_distinct.count("conv2d") != 0 &&
                       native_key_distinct["conv2d"];
        bool dense_ok = native_key_distinct.count("dense") != 0 &&
                        native_key_distinct["dense"];
        sayf("[FP16-PIN] 两轨钉住自证: conv2d=%s dense=%s => %s",
             conv_ok ? "DISTINCT" : "IDENTICAL", dense_ok ? "DISTINCT" : "IDENTICAL",
             (conv_ok && dense_ok) ? "PINNED_OK" : "PINNED_FAIL");
        if (!(conv_ok && dense_ok)) ++g_fail;
    }

    // ── 断言 2：计数断言（执行器实测）fp16_native_keys / fp16_unsupported_keys ──
    say("");
    std::set<std::string> native_keys, unsupported_keys, fp16_keys;
    for (const auto& [key, kc] : counts) {
        sayf("[FP16-COUNT] %-13s ran=%d fp16_nodes=%d native_nodes=%d "
             "unsupported_nodes=%d gpu_nodes=%d internal_cpu=%d fail_fb=%d exc_fb=%d",
             key.c_str(), kc.ran ? 1 : 0, kc.fp16_nodes, kc.native_nodes,
             kc.unsupported_nodes, kc.gpu_nodes, kc.internal_cpu_nodes,
             kc.fail_fallback_nodes, kc.exception_fallback_nodes);
        if (kc.native_nodes > 0) native_keys.insert(key);
        if (kc.unsupported_nodes > 0) unsupported_keys.insert(key);
        if (kc.fp16_nodes > 0) fp16_keys.insert(key);
    }
    {
        std::string nk, uk, fk;
        for (const auto& k : native_keys) nk += (nk.empty() ? "" : ",") + k;
        for (const auto& k : unsupported_keys) uk += (uk.empty() ? "" : ",") + k;
        for (const auto& k : fp16_keys) fk += (fk.empty() ? "" : ",") + k;
        const std::set<std::string> expect_native = {"conv2d", "dense"};
        const bool native_ok = native_keys == expect_native;
        // 13 键同口径：当前没有「显式拒绝 fp16」的键 ⇒ 该集合必须为空
        const bool unsupported_ok = unsupported_keys.empty();
        // cbs 自 T6 起有 fp16 存储核（路线 A，无 native 源）：执行器与其它键同口径
        // 计入 fp16_nodes，且不再记 unsupported
        const auto cbs_it = counts.find("conv_bn_silu");
        const bool cbs_ok = cbs_it != counts.end() && cbs_it->second.ran &&
                            cbs_it->second.fp16_nodes > 0 &&
                            cbs_it->second.unsupported_nodes == 0;
        sayf("[FP16-COUNT] fp16_native_keys={%s} 期望={conv2d,dense} => %s", nk.c_str(),
             native_ok ? "PASS" : "FAIL");
        sayf("[FP16-COUNT] fp16_unsupported_keys={%s} 期望=∅ => %s", uk.c_str(),
             unsupported_ok ? "PASS" : "FAIL");
        sayf("[FP16-COUNT] fp16_keys={%s} conv_bn_silu 计入 fp16_nodes 且 unsupported=0 => %s",
             fk.c_str(), cbs_ok ? "PASS" : "FAIL");
        // 计数覆盖 13 键（dfl_anchor 编译期折叠无节点 ⇒ 无执行器产物，记 N/A）
        sayf("[FP16-COUNT] 执行器计数键数=%zu（13 键 - dfl_anchor 折叠 = 12 期望）",
             counts.size());
        if (!native_ok || !unsupported_ok || !cbs_ok || counts.size() != 12) ++g_fail;
        if (counts.find("dfl_anchor") != counts.end()) {
            say("[FP16-COUNT] 注: dfl_anchor 不应有执行器计数（编译期折叠，无节点）");
            ++g_fail;
        }
    }

    const auto t1 = std::chrono::steady_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
    sayf("[FP16-SUM] 耗时=%lld ms", static_cast<long long>(ms));
    say("");
    say(std::string("=== ") + (g_fail == 0 ? "ALL PASSED" : "FAILED") +
        " hard_failures=" + std::to_string(g_fail) + " ===");
    ctx.shutdown();
    return g_fail == 0 ? 0 : 2;
}
