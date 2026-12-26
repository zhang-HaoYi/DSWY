// test_gpu_parity_ops.cpp - T10.4 官方门：13 个 V3 注册表算子键 × {GPU, 回退} 对拍
//
// 方案：docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md §1 G2（阈值口径）、
//       §6 T10.4；口径：docs/开发手册/ai/neural_network/v3/gpu_backend.md §4.2 / §4.4 / §5。
// 权威键清单：tests/ai/neural_network/v3/t10_parity_keys.h 的 kGpuParityKeys（13 键，
//   与 probe/t10_gpu_probe.cpp 的 kKeys 同源；与 src/AI/neural_network/v3/compile/
//   lower.cpp 的注册表一一对应）：
//   activation, batch_norm, c2f, concat, conv2d, conv_bn_silu, dense, detect_head,
//   dfl_anchor, max_pool2d, silu, sppf, upsample
//   - concat / detect_head 只有 forward_multi_device（按输入数分流）；
//   - dfl_anchor 编译期常量折叠（无算子实例/无节点）⇒ N/A（只验证折叠位级）；
//   - conv_bn_silu 有 fp16 存储核（路线 A，无 native 源）⇒ 与其它键同口径实跑 fp16-A。
//   运行期交叉核对（T10.4 修复轮②）：`[KEYS] bind=header`（本侧 kExpected vs
//   probe_key_set）与 `[KEYS] bind=registry`（vs operator_keys()）必须都 SAME。
//
// 三条测量口径（全部来自上面两份文档，不在本文件里改口径）：
//  ① GPU 档（算子级 = 官方门）：IR → compile → CPU fp32 参考（v3 解释器）→ 输入整份
//     上传 GPU（逐位精确）→ 算子 GPU 入口（forward_device / forward_multi_device）→
//     下载结果与 CPU fp32 参考比 max_abs / max_ulp / ulp@5e-2 / max_rel。
//     判定：fp32 `max_abs ≤ 1e-4` 且良态（|ref| ≥ 5e-2）`max_ulp ≤ 256`；朴素 max_ulp
//     只打印不设门。fp16-A/B：`max_abs ≤ 5e-3`，ULP 只打印；双参考（CPU fp32 判定、
//     GPU fp32 只作归因列）。fp16-A/B 用 RHI 全局开关显式钉轨（探针做法）：
//       A 轨 `rhi::fp16_legacy_fp32 = true`（fp32 算 + fp16 存）
//       B 轨 `rhi::g_dx12_native_fp16_avail_override = 1`（DXC cs_6_2 native）
//  ② 回退档（执行器级）：同一计划副本把节点 backend 钉成 "cpu"（= 编译期未选 dx12，
//     执行器按 `no_gpu_entry_nodes` 计数 → 节点回退 CPU），整帧输出与「全 CPU」（同一
//     plan 的 v3 解释器）逐字节比，要求 `memcmp == 0`；打印 bytes / memcmp / 计数。
//  ③ 双向集合断言（T10.4 修复轮①改为**纯集合代数**，不写死 12/1）：
//     tested ∪ skipped ∪ na == probe_key_set（两向）、两两互斥、
//     |tested|+|skipped|+|na| == |probe_key_set|；缺一即 FAIL 并打印差集。
//     skipped 分区的唯一写入口是 mark_key_skipped()（整键 SKIP 必须走它；「fp32 GPU 档
//     未成立 ⇒ fp16 档不可测」是**轨道级** SKIP，不写 skipped）。另加负向自检 `[COV-SELFTEST]`：
//     故意少一键 / 故意重叠的临时分区必须被判 FAIL，证明断言不是空转。
//
// 报告表列（gpu_backend.md §4.4）：op_key / track / backend / max_abs / max_ulp /
//   ulp@5e-2 / max_rel / ref_cpu_fp32_max_abs / ref_gpu_fp32_max_abs / verdict。
//
// 退出码：0 = 全 PASS；2 = 有 FAIL；77 = 无可用 GPU 上下文（ctest SKIP_RETURN_CODE）。
// 无 DX12 机器：打印 `[SKIP] 无可用 GPU 上下文: <last_error>` 后 return 77。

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

#include "t10_parity_keys.h"  // 13 键清单（与 probe/t10_gpu_probe.cpp 共享同一份）
#include "test_op_parity_common.h"  // op_parity::ulp_diff / compare_outputs（T9 同口径）

using namespace AI::neural_network;
using namespace AI::neural_network::v3;
namespace v3c = AI::neural_network::v3::compile;
namespace v3r = AI::neural_network::v3::registry;
namespace v3run = AI::neural_network::v3::run;
namespace comp = AI::neural_network::compute;

namespace {

// ── 容差常量（只出现在本测试的断言里；不进 src/ include/）──────────────────
constexpr double kFp32MaxAbs = 1e-4;   // G2：fp32 算子级 max_abs 门
constexpr std::uint32_t kFp32UlpGood = 256;  // G2：fp32 良态（|ref|≥5e-2）ULP 门
constexpr double kFp16MaxAbs = 5e-3;   // G2：fp16 算子级 max_abs 门（ULP 只打印）
constexpr double kGoodAbs = 5e-2;      // 良态定义 |ref| ≥ 5e-2
constexpr double kRelFloor = 1e-3;     // max_rel 只在 |ref| ≥ 1e-3 上统计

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

std::string shape_str(const Tensor& t) {
    std::vector<std::size_t> s(t.shape().begin(), t.shape().end());
    return shape_str(s);
}

// 确定性输入（与 T10.0 探针 / T9 对拍同口径：LCG，±1）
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

// ── 单节点 / 折叠图 IR 构造（与 t10_gpu_probe.cpp 的 build_case 逐档同形）────
ParamValue I(std::int64_t v) { return v; }
ParamValue S(const char* v) { return std::string(v); }
ParamValue B(bool v) { return v; }
ParamValue IL(std::initializer_list<std::int64_t> v) {
    return std::vector<std::int64_t>(v);
}
ParamValue FL(std::initializer_list<double> v) { return std::vector<double>(v); }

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

// tier 语义（同探针）：conv2d/conv_bn_silu 的 tier3 = 1×1 16→16；其余 tier0/1/2 =
// 160/320/640 输入尺度（dense tier0=[1,64]，tier1=[4,256]；detect_head tier0=160 尺度）。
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
        if (tier == 2) {
            ir.values.push_back(make_value("x", "", ValueKind::input));
            if (key == "max_pool2d") {
                add_node(ir, "n", key, {{"input_00", "x"}}, "y",
                         {{"kernel_size", I(2)}, {"stride", I(2)}, {"padding", I(0)}});
            } else if (key == "activation") {
                add_node(ir, "n", key, {{"input_00", "x"}}, "y", {{"type", S("relu")}});
            } else {
                add_node(ir, "n", key, {{"input_00", "x"}}, "y", {});
            }
            inputs = {make_input({1, 3, 640, 640}, seed)};
        } else {
            const std::size_t hw = (tier == 0) ? 160 : 320;
            ir.values.push_back(make_value("x", "", ValueKind::input));
            if (key == "max_pool2d") {
                add_node(ir, "n", key, {{"input_00", "x"}}, "y",
                         {{"kernel_size", I(2)}, {"stride", I(2)}, {"padding", I(0)}});
            } else if (key == "activation") {
                add_node(ir, "n", key, {{"input_00", "x"}}, "y", {{"type", S("relu")}});
            } else {
                add_node(ir, "n", key, {{"input_00", "x"}}, "y", {});
            }
            inputs = {make_input({1, 8, hw, hw}, seed)};
        }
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
    shape_label = shape_str(inputs[0]);
    for (std::size_t i = 1; i < inputs.size(); ++i) {
        shape_label += "+" + shape_str(inputs[i]);
    }
    return true;
}

// dfl_anchor：只验证编译期常量折叠（无算子实例可执行）
bool build_dfl_case(Ir& ir, std::vector<Tensor>& inputs) {
    ir.values.push_back(make_value("x", "", ValueKind::input));
    add_node(ir, "n_silu", "silu", {{"input_00", "x"}}, "v_s", {});
    {
        Node a;
        a.name = "n_anchor";
        a.op_key = "dfl_anchor";
        a.version = 1;
        a.outputs = {{"output_00", "v_a"}};
        a.params = {{"values", FL({0.125, 0.25, 0.375, 0.5})}};
        ir.nodes.push_back(std::move(a));
        ir.values.push_back(make_value("v_a", "n_anchor", ValueKind::constant));
    }
    add_node(ir, "n_cat", "concat", {{"input_00", "v_s"}, {"input_01", "v_a"}}, "y",
             {{"dim", I(1)}});
    ir.outputs = {"y"};
    inputs = {make_input({1, 4, 4, 4}, 16)};
    ir.rebuild_connectivity();
    return true;
}

// ── 权重：确定性填充（同 T10.0 探针口径：±0.245）+ BN running 统计 ─────────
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

// ── 数值度量（T9 口径：ULP = op_parity::ulp_diff；良态 |ref| ≥ 5e-2）────────
struct Metrics {
    bool shape_mismatch = false;
    bool bit_equal = false;
    std::size_t elems = 0;
    std::size_t diff = 0;
    double max_abs = 0.0;
    std::uint32_t max_ulp = 0;
    std::uint32_t ulp_good = 0;
    double max_rel = 0.0;
    std::size_t good_elems = 0;
};

Metrics metrics_vs(const std::vector<float>& got, const Tensor& ref) {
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
        const float r = ref.data()[i];
        const double rr = static_cast<double>(r);
        const double d = std::fabs(static_cast<double>(g) - rr);
        if (std::memcmp(&g, &r, sizeof(float)) != 0) ++m.diff;
        if (d > m.max_abs) m.max_abs = d;
        const std::uint32_t u = op_parity::ulp_diff(g, r);
        if (u > m.max_ulp) m.max_ulp = u;
        const double ar = std::fabs(rr);
        if (ar >= kGoodAbs) {
            ++m.good_elems;
            if (u > m.ulp_good) m.ulp_good = u;
        }
        if (ar >= kRelFloor) {
            const double rel = d / ar;
            if (rel > m.max_rel) m.max_rel = rel;
        }
    }
    return m;
}

// 两个 float 序列的逐元素比较（fp16 双轨 / 归因列用）
Metrics metrics_vec(const std::vector<float>& got, const std::vector<float>& ref) {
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

// ── 输入整份上传（逐位精确）→ 算子 GPU 入口（探针同款测量方式）─────────────
struct OpRun {
    bool dispatch_ok = false;
    bool gpu_result = false;  // 结果在 GPU（未内部回退）
    std::string err;
    std::vector<float> data;  // 下载后的输出（恒 fp32；fp16 存储已 unpack）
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
        cis[i].cpu = inputs[i];  // 同时带 CPU 镜像 ⇒ 算子内部失败时可回退（链上真实形态）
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

// fp16 轨道钉住（+全局状态复原；A=legacy fp32 存储，B=强制 DXC native）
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

// ── 报告表 ─────────────────────────────────────────────────────────────────
struct Row {
    std::string key;
    std::string shape_label;
    std::string track;   // fp32 / fp16-A / fp16-B
    std::string backend; // dx12 / cpu / -
    bool compared = false;
    Metrics m;
    double ref_cpu = 0.0;  // max_abs vs CPU fp32（= 判定口径）
    double ref_gpu = 0.0;  // max_abs vs GPU fp32（fp16 归因列；fp32 行自参考 = 0）
    std::string verdict;   // PASS / FAIL / SKIP / N/A
    std::string note;
};

std::vector<Row> g_rows;

void print_row(const Row& r) {
    if (r.compared) {
        sayf("[PARITY] %-13s %-7s %-4s max_abs=%-11.4g max_ulp=%-10u ulp@5e-2=%-7u "
             "max_rel=%-10.3g ref_cpu_fp32_max_abs=%-11.4g ref_gpu_fp32_max_abs=%-11.4g "
             "%-4s shape=%-34s%s%s",
             r.key.c_str(), r.track.c_str(), r.backend.c_str(), r.m.max_abs,
             r.m.max_ulp, r.m.ulp_good, r.m.max_rel, r.ref_cpu, r.ref_gpu,
             r.verdict.c_str(), r.shape_label.c_str(), r.note.empty() ? "" : " reason=",
             r.note.c_str());
    } else {
        sayf("[PARITY] %-13s %-7s %-4s max_abs=%-11s max_ulp=%-10s ulp@5e-2=%-7s "
             "max_rel=%-10s ref_cpu_fp32_max_abs=%-11s ref_gpu_fp32_max_abs=%-11s "
             "%-4s shape=%-34s%s%s",
             r.key.c_str(), r.track.c_str(), r.backend.c_str(), "-", "-", "-", "-",
             "-", "-", r.verdict.c_str(), r.shape_label.c_str(),
             r.note.empty() ? "" : " reason=", r.note.c_str());
    }
}

void push_row(const Row& r) {
    g_rows.push_back(r);
    print_row(g_rows.back());
    if (r.verdict == "FAIL") ++g_fail;
}

std::vector<std::string> g_tested_keys;
std::vector<std::string> g_na_keys;
std::vector<std::string> g_skipped_keys;

bool key_in(const std::vector<std::string>& v, const std::string& k) {
    return std::find(v.begin(), v.end(), k) != v.end();
}

// 整键 SKIP 的唯一写入口（修复轮①）：任何「整个键一档都没测」的分支必须走这里，
// 把键写进 skipped 分区；覆盖断言靠它才能把该键算作「已登记跳过」而不是 UNCOVERED。
// 注意：**轨道级** SKIP 不得调用本函数——「fp32 GPU 档未成立 ⇒ fp16 档不可测」只是某一轨
// 跳过，键本身已在 fp32 轨测过，硬把它塞进 skipped 会让 skipped 分区失真、掩盖真正的
// 覆盖缺口（13 键当前无「显式拒绝 fp16」的整键跳过）。
void mark_key_skipped(const std::string& key, const std::string& why, bool verbose = true) {
    if (!key_in(g_skipped_keys, key)) g_skipped_keys.push_back(key);
    if (verbose) sayf("[COV] SKIP-KEY %-13s reason=%s", key.c_str(), why.c_str());
}

// ── 单档：CPU 参考 → GPU(fp32/fp16-A/fp16-B) 对拍 → 回退档逐字节 ───────────
void run_case(const std::string& key, int tier, v3r::Registry& reg,
              bool do_fallback) {
    Ir ir;
    std::vector<Tensor> inputs;
    std::string shape_label;
    if (!build_case(key, tier, ir, inputs, shape_label)) {
        sayf("[PARITY] %-13s BUILD-FAIL（build_case 不识别该键/档）", key.c_str());
        ++g_fail;
        return;
    }
    const std::string tag = key + "@" + shape_label;

    v3c::CompileOptions copts;
    copts.thread_budget = 4;
    auto plan_r = v3c::compile(ir, reg, copts);
    if (!plan_r.ok()) {
        Row r;
        r.key = key;
        r.shape_label = shape_label;
        r.track = "fp32";
        r.backend = "-";
        r.verdict = "FAIL";
        r.note = "compile: " + plan_r.message();
        push_row(r);
        return;
    }
    ExecPlan plan = std::move(plan_r).value();
    if (plan.nodes.size() != 1 || plan.operators.size() != 1) {
        Row r;
        r.key = key;
        r.shape_label = shape_label;
        r.track = "fp32";
        r.backend = "-";
        r.verdict = "FAIL";
        r.note = "期望单节点计划，实测 nodes=" + std::to_string(plan.nodes.size()) +
                 " operators=" + std::to_string(plan.operators.size());
        push_row(r);
        return;
    }
    const std::uint32_t wseed =
        static_cast<std::uint32_t>(key.size() * 17 + tier * 5 + 3);
    fill_plan_weights(plan, wseed);

    // ① CPU fp32 参考（v3 解释器 = 单节点 forward/forward_multi；官方门口的参考）
    v3run::Interpreter interp(plan);
    auto ref_r = interp.forward(inputs);
    if (!ref_r.ok() || ref_r.value().empty()) {
        Row r;
        r.key = key;
        r.shape_label = shape_label;
        r.track = "fp32";
        r.backend = "-";
        r.verdict = "FAIL";
        r.note = std::string("CPU 参考失败: ") +
                 (ref_r.ok() ? "空输出" : ref_r.message());
        push_row(r);
        return;
    }
    const Tensor& ref0 = ref_r.value()[0];

    // ② fp32 GPU 档（判定：max_abs ≤ 1e-4 且良态 ULP ≤ 256）
    const OpRun fp32 = run_gpu_op(plan, inputs);
    if (!fp32.dispatch_ok) {
        Row r;
        r.key = key;
        r.shape_label = shape_label;
        r.track = "fp32";
        r.backend = "-";
        r.verdict = "FAIL";
        r.note = "GPU 派发失败: " + fp32.err;
        push_row(r);
    } else if (!fp32.gpu_result) {
        Row r;
        r.key = key;
        r.shape_label = shape_label;
        r.track = "fp32";
        r.backend = "cpu";
        r.verdict = "FAIL";
        r.note = "算子内部回退 CPU（fp32 档要求 GPU 结果）";
        push_row(r);
    } else {
        Row r;
        r.key = key;
        r.shape_label = shape_label;
        r.track = "fp32";
        r.backend = "dx12";
        r.compared = true;
        r.m = metrics_vs(fp32.data, ref0);
        r.ref_cpu = r.m.max_abs;
        r.ref_gpu = 0.0;  // fp32 行 = GPU fp32 参考本身（自参考）
        const bool pass = !r.m.shape_mismatch && r.m.max_abs <= kFp32MaxAbs &&
                          r.m.ulp_good <= kFp32UlpGood;
        r.verdict = pass ? "PASS" : "FAIL";
        r.note = pass ? "" : ("fp32 门未过（max_abs≤1e-4 且 ulp@5e-2≤256）");
        push_row(r);
        if (!key_in(g_tested_keys, key)) g_tested_keys.push_back(key);
    }

    // ③ fp16 双轨（A：legacy fp32 存储；B：强制 DXC native，仅 conv2d/dense 有 native 源）
    // 13 键同口径：cbs 自 T6 起有 fp16 存储核（路线 A，无 native 源）⇒ 与其它键一样实跑
    // fp16-A，不再有「显式拒绝 fp16 ⇒ 轨道级 SKIP」的特例。
    if (fp32.dispatch_ok && fp32.gpu_result) {
        struct TrackDef {
            const char* name;
            bool legacy;
            int override_flag;
        };
        std::vector<TrackDef> tracks = {{"fp16-A", true, -1}};
        if (key == "conv2d" || key == "dense") {
            tracks.push_back({"fp16-B", false, 1});
        }
        for (const TrackDef& td : tracks) {
            Row r;
            r.key = key;
            r.shape_label = shape_label;
            r.track = td.name;
            OpRun run;
            {
                Fp16PinScope pin(true, td.legacy, td.override_flag);
                comp::precision_scope scope(true);
                run = run_gpu_op(plan, inputs);
            }
            if (!run.dispatch_ok) {
                r.backend = "-";
                r.verdict = "FAIL";
                r.note = std::string(td.name) + " 派发失败: " + run.err;
                push_row(r);
                continue;
            }
            if (!run.gpu_result) {
                r.backend = "cpu";
                r.verdict = "FAIL";
                r.note = std::string(td.name) + " 算子内部回退 CPU（fp16 档要求 GPU 结果）";
                push_row(r);
                continue;
            }
            r.backend = "dx12";
            r.compared = true;
            r.m = metrics_vs(run.data, ref0);
            r.ref_cpu = r.m.max_abs;                    // 判定参考：CPU fp32
            r.ref_gpu = metrics_vec(run.data, fp32.data).max_abs;  // 归因：GPU fp32
            const bool pass = !r.m.shape_mismatch && r.m.max_abs <= kFp16MaxAbs;
            r.verdict = pass ? "PASS" : "FAIL";
            r.note = pass ? "" : "fp16 门未过（max_abs≤5e-3；ULP 只打印不设门）";
            push_row(r);
        }
    } else {
        // 轨道级 SKIP：同上，只跳过 fp16 轨（fp32 轨此时已判 FAIL，键未被记入
        // g_tested_keys ⇒ 覆盖断言会如实报 UNCOVERED，这是期望的：失败不能被记成跳过）。
        Row r;
        r.key = key;
        r.shape_label = shape_label;
        r.track = "fp16-A";
        r.backend = "-";
        r.verdict = "SKIP";
        r.note = "fp32 GPU 档未成立 ⇒ fp16 档不可测";
        push_row(r);
    }

    // ④ 回退档：节点 backend 钉 cpu（= 无 GPU 入口 / 编译期未选 dx12）⇒ CPU 回退，
    //    整帧输出与「全 CPU」（同一 plan 的 v3 解释器）逐字节对拍。
    if (!do_fallback) return;
    {
        ExecPlan cpu_plan = plan;
        for (auto& n : cpu_plan.nodes) n.backend = "cpu";
        v3run::GpuExecOptions gopts;
        gopts.compare_per_node = true;
        gopts.fp16 = false;
        v3run::GpuExecSession session(cpu_plan, gopts);
        (void)session.upload_weights();
        auto frame = session.run_frame(inputs);
        if (!frame.ok()) {
            Row r;
            r.key = key;
            r.shape_label = shape_label;
            r.track = "fp32";
            r.backend = "cpu";
            r.verdict = "FAIL";
            r.note = "回退档帧失败: " + frame.message();
            push_row(r);
            return;
        }
        const v3run::GpuFrameReport& fr = frame.value();
        std::size_t bytes = 0;
        bool same = fr.outputs.size() == ref_r.value().size();
        if (same) {
            for (std::size_t i = 0; i < fr.outputs.size(); ++i) {
                if (fr.outputs[i].size() != ref_r.value()[i].size()) {
                    same = false;
                    break;
                }
                bytes += fr.outputs[i].size() * sizeof(float);
                if (std::memcmp(fr.outputs[i].data(), ref_r.value()[i].data(),
                                fr.outputs[i].size() * sizeof(float)) != 0) {
                    same = false;
                }
            }
        }
        const v3run::GpuFrameStats& st = fr.stats;
        bool rows_bit_equal = true;
        for (const auto& nr : fr.rows) {
            if (!nr.compared) continue;
            if (!nr.bit_equal) rows_bit_equal = false;
        }
        Row r;
        r.key = key;
        r.shape_label = shape_label;
        r.track = "fp32";
        r.backend = "cpu";
        r.verdict = same ? "PASS" : "FAIL";
        // 回退档已逐字节对上「全 CPU」⇒ 各度量列为 0（诚实值，不是缺失）
        r.compared = same;
        r.note = "FALLBACK bytes=" + std::to_string(bytes) +
                 " memcmp=" + (same ? "0" : "NONZERO") +
                 " gpu_plan_fallback=" + std::to_string(st.gpu_plan_fallback) +
                 " no_gpu_entry_nodes=" + std::to_string(st.no_gpu_entry_nodes) +
                 " gpu_nodes=" + std::to_string(st.gpu_nodes) +
                 " cpu_nodes=" + std::to_string(st.cpu_nodes) +
                 " rows_bit_equal=" + (rows_bit_equal ? "1" : "0");
        push_row(r);
        sayf("[PARITY-FALLBACK] %-13s plan_backend(all)=cpu reason=%s bytes=%zu "
             "memcmp=%s no_gpu_entry=%d gpu_nodes=%d cpu_nodes=%d rows_bit_equal=%d",
             key.c_str(),
             fr.rows.empty() ? "-" : fr.rows[0].fallback_reason.c_str(), bytes,
             same ? "0" : "NONZERO", st.no_gpu_entry_nodes, st.gpu_nodes,
             st.cpu_nodes, rows_bit_equal ? 1 : 0);
        // g_fail 计数（修复轮④）：push_row() 已对 verdict=="FAIL"（= !same）计过 1 次；
        // 这里只补「verdict 仍是 PASS（same==true）但附加判据 rows_bit_equal /
        // cpu_nodes / no_gpu_entry_nodes 不成立」的那 1 次。旧写法无条件 ++g_fail，
        // 同一行 FAIL 被计两次 ⇒ 只影响 hard_failures 数字，不影响退出码；判据语义不变
        // （任一判据不成立仍至少计 1 次失败）。
        if (r.verdict != "FAIL" &&
            (!rows_bit_equal || st.cpu_nodes < 1 || st.no_gpu_entry_nodes < 1)) {
            ++g_fail;
        }
    }
}

// ── dfl_anchor：编译期折叠（N/A）────────────────────────────────────────────
void run_dfl(v3r::Registry& reg) {
    Ir ir;
    std::vector<Tensor> inputs;
    build_dfl_case(ir, inputs);
    v3c::CompileOptions copts;
    copts.thread_budget = 4;
    auto plan_r = v3c::compile(ir, reg, copts);
    Row r;
    r.key = "dfl_anchor";
    r.shape_label = shape_str(inputs[0]);
    r.track = "-";
    r.backend = "-";
    if (!plan_r.ok()) {
        r.verdict = "FAIL";
        r.note = "compile: " + plan_r.message();
        push_row(r);
        return;
    }
    ExecPlan& plan = plan_r.value();
    std::size_t anchors = 0;
    const std::vector<double>* folded = nullptr;
    for (const auto& n : plan.nodes) {
        if (n.op_key == "dfl_anchor") ++anchors;
        auto it = n.params.find("dfl_anchor");
        if (it != n.params.end()) folded = std::get_if<std::vector<double>>(&it->second);
    }
    const std::vector<double> expect = {0.125, 0.25, 0.375, 0.5};
    bool bit = folded != nullptr && folded->size() == expect.size();
    if (bit) {
        for (std::size_t i = 0; i < expect.size(); ++i) {
            if (std::memcmp(&(*folded)[i], &expect[i], sizeof(double)) != 0) bit = false;
        }
    }
    // CPU 重复运行位级（折叠后的 silu+concat 图）
    v3run::Interpreter interp(plan);
    auto ref_r = interp.forward(inputs);
    bool rep_ok = false;
    std::size_t rep_diff = 0;
    if (ref_r.ok()) {
        auto again = interp.forward(inputs);
        if (again.ok()) {
            const op_parity::CompareResult c =
                op_parity::compare_outputs(again.value(), ref_r.value());
            rep_ok = c.bit_equal;
            rep_diff = c.diff_elems;
        }
    }
    r.verdict = bit ? "N/A" : "FAIL";
    r.note = "编译期常量折叠，无需执行；nodes=" + std::to_string(plan.nodes.size()) +
             " anchor_nodes=" + std::to_string(anchors) +
             " folded_bitequal=" + std::string(bit ? "YES" : "NO") +
             " cpu_repeat_bitequal=" + std::string(rep_ok ? "YES" : "NO") +
             " cpu_repeat_diff=" + std::to_string(rep_diff);
    push_row(r);
    if (bit) {
        g_na_keys.push_back("dfl_anchor");
    } else {
        ++g_fail;
    }
}

// ── 键清单绑定（修复轮②）：kExpected == probe 键集 == 注册表键集 ────────────
// kExpected 与 probe 的 kKeys 同源（t10_parity_keys.h）：任何一侧单方面改键名/漏键，
// 这条绑定核对都会在运行期以 MISMATCH / 差集行暴露，而不是等到人工核对。
// T9 修复轮：注册表键集先剔除非本清单排除集（kNonGpuParityKeys，语义 = 不适用本通用
// 单输入算子对拍夹具的三输入复合头，现为 pose_head；T2 起 pose_head 已有 GPU 入口，
// 其 CPU↔GPU 对拍在 test_v3_pose_train 的 pose_decode 对拍用例覆盖），再与 kExpected 比对 —— kExpected 的语义是
// 「GPU 对拍子集」而非「注册表全集」；排除集内但不在注册表的键另行报 EXCL-MISSING。
void check_key_binding(const v3r::Registry& reg) {
    const std::set<std::string> probe_set = t10_parity::probe_key_set();
    const std::set<std::string> expected(std::begin(t10_parity::kGpuParityKeys),
                                         std::end(t10_parity::kGpuParityKeys));
    const std::vector<std::string> reg_keys = reg.operator_keys();
    const std::set<std::string> reg_set(reg_keys.begin(), reg_keys.end());
    const std::set<std::string> excl_set = t10_parity::non_gpu_parity_key_set();
    const std::set<std::string> reg_subset = t10_parity::gpu_parity_subset(reg_set);

    std::vector<std::string> hdr_missing, hdr_extra;
    for (const auto& k : probe_set) {
        if (expected.count(k) == 0) hdr_missing.push_back(k);
    }
    for (const auto& k : expected) {
        if (probe_set.count(k) == 0) hdr_extra.push_back(k);
    }
    const bool header_same = hdr_missing.empty() && hdr_extra.empty() &&
                             t10_parity::probe_key_list_ok();
    sayf("[KEYS] bind=header kExpected=%zu probe_key_set=%zu dup=%zu "
         "missing=%zu extra=%zu => %s",
         expected.size(), probe_set.size(), t10_parity::probe_key_duplicates(),
         hdr_missing.size(), hdr_extra.size(), header_same ? "SAME" : "MISMATCH");
    for (const auto& k : hdr_missing) sayf("[KEYS] HEADER-DIFF (only probe) %s", k.c_str());
    for (const auto& k : hdr_extra) sayf("[KEYS] HEADER-DIFF (only expected) %s", k.c_str());

    std::vector<std::string> reg_missing, reg_extra;
    for (const auto& k : expected) {
        if (reg_subset.count(k) == 0) reg_missing.push_back(k);
    }
    for (const auto& k : reg_subset) {
        if (expected.count(k) == 0) reg_extra.push_back(k);
    }
    // 排除集自检：排除键必须真的在注册表里（否则是过期排除，会掩盖注册表缩键）。
    std::vector<std::string> excl_missing;
    for (const auto& k : excl_set) {
        if (reg_set.count(k) == 0) excl_missing.push_back(k);
    }
    const bool reg_same = reg_missing.empty() && reg_extra.empty() && excl_missing.empty();
    sayf("[KEYS] bind=registry registry_operator_keys=%zu kExpected=%zu "
         "excluded=%zu subset=%zu missing=%zu extra=%zu excl_missing=%zu => %s",
         reg_keys.size(), expected.size(), excl_set.size(), reg_subset.size(),
         reg_missing.size(), reg_extra.size(), excl_missing.size(),
         reg_same ? "SAME" : "MISMATCH");
    for (const auto& k : reg_missing) sayf("[KEYS] REG-MISSING %s", k.c_str());
    for (const auto& k : reg_extra) sayf("[KEYS] REG-EXTRA %s", k.c_str());
    for (const auto& k : excl_missing) sayf("[KEYS] EXCL-MISSING %s", k.c_str());
    for (const auto& k : excl_set) sayf("[KEYS] REG-EXCLUDED %s", k.c_str());
    if (!header_same || !reg_same) ++g_fail;
}

// ── 双向集合断言（修复轮①）：纯集合代数 + 负向自检 ─────────────────────────
// 语义：三分区 tested（fp32 GPU 档 PASS 的键）/ skipped（整键 SKIP，唯一写入口
//   mark_key_skipped）/ na（无需执行，如 dfl_anchor 编译期折叠）必须构成 probe_key_set
//   的一个**划分**：
//     tested ∪ skipped ∪ na == probe_key_set（两向：既无 UNCOVERED 也无 UNEXPECTED）
//     tested ∩ skipped == ∅、tested ∩ na == ∅、skipped ∩ na == ∅
//     |tested| + |skipped| + |na| == |probe_key_set|
//   不写死 |tested|==12 / |na|==1：数量由清单决定，增删键时断言自动跟随；写死数字会
//   让「新增键但未测」的漏检伪装成通过。
struct CoveragePartition {
    std::set<std::string> tested;
    std::set<std::string> skipped;
    std::set<std::string> na;
};

struct CoverageVerdict {
    bool ok = false;
    std::vector<std::string> missing;  // probe \ (tested∪skipped∪na)
    std::vector<std::string> extra;    // (tested∪skipped∪na) \ probe
    std::vector<std::string> overlap;  // 两两交集
    std::size_t union_size = 0;
    std::size_t sum_size = 0;
};

CoverageVerdict validate_coverage(const std::set<std::string>& probe_set,
                                  const CoveragePartition& part) {
    CoverageVerdict v;
    std::set<std::string> uni;
    uni.insert(part.tested.begin(), part.tested.end());
    uni.insert(part.skipped.begin(), part.skipped.end());
    uni.insert(part.na.begin(), part.na.end());
    v.union_size = uni.size();
    v.sum_size = part.tested.size() + part.skipped.size() + part.na.size();
    for (const auto& k : probe_set) {
        if (uni.count(k) == 0) v.missing.push_back(k);
    }
    for (const auto& k : uni) {
        if (probe_set.count(k) == 0) v.extra.push_back(k);
    }
    auto intersect = [&v](const std::set<std::string>& a, const std::set<std::string>& b) {
        for (const auto& k : a) {
            if (b.count(k) != 0) v.overlap.push_back(k);
        }
    };
    intersect(part.tested, part.skipped);
    intersect(part.tested, part.na);
    intersect(part.skipped, part.na);
    v.ok = v.missing.empty() && v.extra.empty() && v.overlap.empty() &&
           v.union_size == probe_set.size() && v.sum_size == probe_set.size();
    return v;
}

// 负向自检（修复轮①）：证明上面的断言不是空转。
//   full-set    : 整个 probe_set 记 tested ⇒ 必须 PASS（正向对照）
//   missing-one : 从 tested 去掉一键 ⇒ 必须 FAIL 且 missing 恰好 1 个
//   overlap     : 同一键同时记 tested 与 na ⇒ 必须 FAIL 且 overlap 恰好 1 个
//   skip-move   : 把一键从 tested 挪到 skipped ⇒ 必须仍 PASS（skipped 是真实的划分成员）
//   skipped-store: 真实调用 mark_key_skipped（整键 SKIP 唯一写入口）再复原 ⇒ 必须 PUSH
bool run_coverage_selftest() {
    const std::set<std::string> universe = t10_parity::probe_key_set();
    bool full_ok = false, missing_fail = false, overlap_fail = false, skip_pass = false,
         store_ok = false;
    if (!universe.empty()) {
        CoveragePartition full;
        full.tested = universe;
        full_ok = validate_coverage(universe, full).ok;

        CoveragePartition lacking = full;
        lacking.tested.erase(lacking.tested.begin());
        const CoverageVerdict vm = validate_coverage(universe, lacking);
        missing_fail = !vm.ok && vm.missing.size() == 1;

        CoveragePartition overlapped = full;
        overlapped.na.insert(*universe.begin());
        const CoverageVerdict vo = validate_coverage(universe, overlapped);
        overlap_fail = !vo.ok && vo.overlap.size() == 1;

        CoveragePartition shifted = full;
        const std::string moved = *shifted.tested.begin();
        shifted.tested.erase(shifted.tested.begin());
        shifted.skipped.insert(moved);
        skip_pass = validate_coverage(universe, shifted).ok;

        // skipped 写入口真实调用 + 复原：证明「整键 SKIP ⇒ 进 skipped 分区」这条
        // 通路是通的（不是声明后永不写入的死变量；真实分区里当前 skipped=0 属事实）。
        const std::size_t saved = g_skipped_keys.size();
        mark_key_skipped("__cov_selftest__", "COV-SELFTEST 临时探针（随即复原）", false);
        store_ok = g_skipped_keys.size() == saved + 1 &&
                   g_skipped_keys.back() == "__cov_selftest__";
        g_skipped_keys.resize(saved);
    }
    const bool ok = full_ok && missing_fail && overlap_fail && skip_pass && store_ok;
    sayf("[COV-SELFTEST] full-set(期望PASS)=%s missing-one(期望FAIL)=%s "
         "overlap(期望FAIL)=%s skip-move(期望PASS)=%s skipped-store(期望PUSH)=%s => %s",
         full_ok ? "PASS" : "FAIL", missing_fail ? "FAIL-detected" : "NOT-DETECTED",
         overlap_fail ? "FAIL-detected" : "NOT-DETECTED", skip_pass ? "PASS" : "FAIL",
         store_ok ? "PUSH" : "MISS", ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
    return ok;
}

void check_coverage() {
    const std::set<std::string> probe_set = t10_parity::probe_key_set();
    CoveragePartition part;
    part.tested = std::set<std::string>(g_tested_keys.begin(), g_tested_keys.end());
    part.skipped = std::set<std::string>(g_skipped_keys.begin(), g_skipped_keys.end());
    part.na = std::set<std::string>(g_na_keys.begin(), g_na_keys.end());
    const CoverageVerdict v = validate_coverage(probe_set, part);

    say("");
    run_coverage_selftest();
    sayf("[COV] probe_key_set=%zu tested=%zu skipped=%zu na=%zu union=%zu sum=%zu",
         probe_set.size(), part.tested.size(), part.skipped.size(), part.na.size(),
         v.union_size, v.sum_size);
    for (const auto& k : v.missing) sayf("[COV] UNCOVERED %s", k.c_str());
    for (const auto& k : v.extra) sayf("[COV] UNEXPECTED %s", k.c_str());
    for (const auto& k : v.overlap) sayf("[COV] OVERLAP %s", k.c_str());
    sayf("[COV] 双向集合断言 tested∪skipped∪na==probe_key_set 且两两互斥、"
         "|tested|+|skipped|+|na|==|probe_key_set| => %s（无硬编码 12/1）",
         v.ok ? "PASS" : "FAIL");
    if (!v.ok) ++g_fail;
}

}  // namespace

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    const auto t0 = std::chrono::steady_clock::now();

    say("========================================================================");
    say("T10.4 官方门：13 键 × {GPU, 回退} 对拍（fp32 / fp16-A / fp16-B，双参考）");
    say("方案 docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md §1 G2 / §6 T10.4");
    say("口径 docs/开发手册/ai/neural_network/v3/gpu_backend.md §4.2 / §4.4 / §5");
    say("门：fp32 max_abs<=1e-4 且良态(|ref|>=5e-2) max_ulp<=256；fp16 max_abs<=5e-3 "
        "（ULP 只打印、双参考以 CPU fp32 判定）；回退档 memcmp==0");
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
        sayf("[PARITY-ENV] backend=%d adapter=\"%s\" feature_level=%d (%s) "
             "fp16_native=%d(dev=%d,compiler=%d) compute_queue=%d vram=%zu "
             "fp16_legacy_fp32=%d native_override=%d",
             static_cast<int>(info.backend), info.device_name.c_str(), info.feature_level,
             info.feature_level_name.c_str(), info.fp16_native_available ? 1 : 0,
             info.fp16_device_support ? 1 : 0,
             info.fp16_shader_compiler_available ? 1 : 0, info.compute_queue_count,
             static_cast<std::size_t>(info.dedicated_video_memory),
             rhi::fp16_legacy_fp32 ? 1 : 0,
             rhi::g_dx12_native_fp16_avail_override.load(std::memory_order_relaxed));
    }

    AI::neural_network::ensure_built_in_registered();
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    // 键清单绑定（问题②）：必须在跑用例之前核对，漂移时先暴露来源而不是逐个用例失败。
    check_key_binding(reg);

    struct CaseRef {
        const char* key;
        int tier;
    };
    const CaseRef cases[] = {
        {"activation", 0},   {"batch_norm", 0}, {"c2f", 0},    {"concat", 0},
        {"conv2d", 0},       {"conv2d", 3},     {"conv_bn_silu", 0},
        {"dense", 0},        {"dense", 1},      {"detect_head", 0},
        {"max_pool2d", 0},   {"silu", 0},       {"sppf", 0},   {"upsample", 0},
    };
    std::set<std::string> fallback_done;
    for (const CaseRef& c : cases) {
        const std::string key = c.key;
        const bool do_fallback = fallback_done.insert(key).second;
        say("");
        sayf("---- %s tier=%d ----", c.key, c.tier);
        run_case(key, c.tier, reg, do_fallback);
    }
    run_dfl(reg);
    check_coverage();

    // 汇总：分轨最差值
    std::map<std::string, std::pair<double, std::string>> worst_abs;  // track -> (max_abs, key)
    std::map<std::string, std::uint32_t> worst_ulp;
    std::size_t fallback_rows = 0, fallback_fail = 0;
    std::size_t pass_rows = 0, fail_rows = 0, skip_rows = 0, na_rows = 0;
    for (const Row& r : g_rows) {
        if (r.verdict == "PASS") {
            ++pass_rows;
            if (r.note.rfind("FALLBACK", 0) == 0) ++fallback_rows;
            if (!r.compared) continue;
            auto it = worst_abs.find(r.track);
            if (it == worst_abs.end() || r.m.max_abs > it->second.first) {
                worst_abs[r.track] = {r.m.max_abs, r.key + "@" + r.shape_label};
            }
            const std::uint32_t u = r.m.ulp_good;
            if (u > worst_ulp[r.track]) worst_ulp[r.track] = u;
        } else if (r.verdict == "FAIL") {
            ++fail_rows;
            if (r.note.rfind("FALLBACK", 0) == 0) ++fallback_fail;
        } else if (r.verdict == "SKIP") {
            ++skip_rows;
        } else if (r.verdict == "N/A") {
            ++na_rows;
        }
    }
    say("");
    say("[PARITY-SUM] 表行：PASS=" + std::to_string(pass_rows) +
        " FAIL=" + std::to_string(fail_rows) + " SKIP=" + std::to_string(skip_rows) +
        " N/A=" + std::to_string(na_rows) + " 回退档行=" + std::to_string(fallback_rows) +
        "（回退 FAIL=" + std::to_string(fallback_fail) + "）");
    for (const auto& [track, w] : worst_abs) {
        sayf("[PARITY-SUM] %-7s worst max_abs=%-11.4g (%s) worst ulp@5e-2=%u", track.c_str(),
             w.first, w.second.c_str(), worst_ulp[track]);
    }
    const auto t1 = std::chrono::steady_clock::now();
    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
    sayf("[PARITY-SUM] 耗时=%lld ms", static_cast<long long>(ms));

    say("");
    say(std::string("=== ") + (g_fail == 0 ? "ALL PASSED" : "FAILED") +
        " hard_failures=" + std::to_string(g_fail) + " ===");
    ctx.shutdown();
    return g_fail == 0 ? 0 : 2;
}
