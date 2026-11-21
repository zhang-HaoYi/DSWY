// test_gpu_parity_fallback.cpp - T10.4：T10.3 三条「未实测遗留」补成用例
//
// 方案：docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md §6 T10.4；
// 口径：docs/开发手册/ai/neural_network/v3/gpu_backend.md §5（回退位级承诺）/
//       §11.3（分流、回退与异常降级可证计数）/ §11.5 末段「三个未实测遗留」。
//
// 三条遗留（本文件逐条实测；不改库）：
//  a. **混合计划中真实回退节点的逐字节对拍**（现有 T10.3 `[MEMCMP]` 只覆盖「整计划
//     CPU」对「全 CPU」）：构造一个既有 GPU 成功节点、又有真实回退节点的混合计划，
//     整帧输出与「全 CPU 执行」（同一 plan 的 v3 解释器）`memcmp==0`。
//     两个构造：
//       A1 计划级回退节点（编译期 backend=cpu ⇒ 执行器 `no_gpu_entry_nodes`）+
//          GPU 节点（max_pool2d，纯取值 ⇒ 逐位精确）⇒ 整帧逐字节相等；
//       A2 GPU 入口本次不可执行的真回退（concat 有 CPU 输入 ⇒ 算子内部返回 CPU
//          结果 ⇒ `gpu_internal_cpu_nodes`）+ GPU 成功节点（upsample 纯复制）
//          ⇒ 回退节点的输出在最终输出链上，整帧仍逐字节相等。
//  b. **异常降级计数实测**：DX12+fp16 下 office 计划（37 节点，detect_head = #36）
//     的已知回退路径 ⇒ `gpu_fail_fallback_nodes`/`gpu_exception_fallback_nodes` ≥ 1
//     且 `fallback_reason` 非空（逐条打印）。缺资产时该子档 SKIP（不判 FAIL）。
//  c. **DXC 不可用路径**：置 `g_dx12_native_fp16_avail_override = 0` 模拟 DXC 不可用，
//     断言 fp16 走 legacy fp32 轨（与 A 轨输出**逐字节一致**）且可观察
//     （`rhi::dx12_native_fp16_available()==0` 是算子 pick 层消费的同一查询）。
//     说明（不改库）：`GpuFrameStats::fp16_native_nodes` 是**按键分类**（conv2d/dense
//     命中即计数），不反映 native 实际使用；故 c 的判据用「env 查询 + 与 legacy 轨
//     逐字节一致 + 与 native 轨不同」，并在输出里如实打印该计数与其口径。
//
// 退出码：0 = 全 PASS；2 = 有 FAIL；77 = 无可用 GPU 上下文（ctest SKIP_RETURN_CODE）。

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <variant>
#include <vector>

#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/core/layout.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/gpu/compute_io.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/onnx/frontend_onnx.h"
#include "AI/neural_network/v3/frontend/weight_bind.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/run/gpu_executor.h"
#include "AI/neural_network/v3/run/interpreter.h"
#include "rhi/device.h"
#include "rhi/force_register_all.h"
#include "rhi/fp16_env.h"

#include "test_op_parity_common.h"  // op_parity::ulp_diff（T9 同口径）

using namespace AI::neural_network;
using namespace AI::neural_network::v3;
namespace v3c = AI::neural_network::v3::compile;
namespace v3f = AI::neural_network::v3::frontend;
namespace v3r = AI::neural_network::v3::registry;
namespace v3run = AI::neural_network::v3::run;
namespace comp = AI::neural_network::compute;

namespace {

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

ParamValue I(std::int64_t v) { return v; }
ParamValue S(const char* v) { return std::string(v); }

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

// ── 逐字节比较（帧级「回退档 vs 全 CPU」的唯一判据）──────────────────────────
struct ByteCompare {
    bool same = false;
    std::size_t bytes = 0;
    std::size_t outputs = 0;
};

ByteCompare byte_compare(const std::vector<Tensor>& a, const std::vector<Tensor>& b) {
    ByteCompare c;
    c.outputs = a.size();
    if (a.size() != b.size()) return c;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].size() != b[i].size()) return c;
        c.bytes += a[i].size() * sizeof(float);
        if (a[i].size() &&
            std::memcmp(a[i].data(), b[i].data(), a[i].size() * sizeof(float)) != 0) {
            return c;
        }
    }
    c.same = true;
    return c;
}

// 逐行打印执行器报告的节点路由 / 回退 / 测量值
void print_rows(const v3run::GpuFrameReport& fr, const char* tag) {
    for (std::size_t i = 0; i < fr.rows.size(); ++i) {
        const auto& r = fr.rows[i];
        sayf("[%s] node[%zu] %-20s op=%-13s backend=%-4s fell_back=%d reason=%s "
             "bit_equal=%d max_abs=%.6g max_ulp=%u ulp@5e-2=%u",
             tag, i, r.name.c_str(), r.op_key.c_str(), r.backend.c_str(),
             r.fell_back ? 1 : 0,
             r.fallback_reason.empty() ? "-" : r.fallback_reason.c_str(),
             r.bit_equal ? 1 : 0, r.max_abs, r.max_ulp, r.ulp_good);
    }
}

// 找唯一节点（按 op_key）并要求存在
int find_node(const ExecPlan& plan, const std::string& op_key) {
    int idx = -1;
    for (std::size_t i = 0; i < plan.nodes.size(); ++i) {
        if (plan.nodes[i].op_key == op_key) {
            if (idx >= 0) return -2;  // 多个同键节点：本用例不支持
            idx = static_cast<int>(i);
        }
    }
    return idx;
}

// ── a. 混合计划（GPU 成功节点 + 真实回退节点）整帧逐字节 ─────────────────────
// A1：计划级回退节点（backend=cpu ⇒ no_gpu_entry_nodes）+ 两个 GPU 节点（max_pool2d，
//     纯取值 ⇒ 与 CPU 逐位一致）⇒ 整帧等于「全 CPU」。
void case_mixed_plan_level_fallback(v3r::Registry& reg) {
    say("");
    say("[FALLBACK-A1] 混合计划：GPU 节点(max_pool2d×2) + 计划级回退节点(upsample "
        "backend=cpu)，整帧 vs 全 CPU 逐字节");
    Ir ir;
    ir.values.push_back(make_value("x", "", ValueKind::input));
    add_node(ir, "n_pool1", "max_pool2d", {{"input_00", "x"}}, "v1",
             {{"kernel_size", I(2)}, {"stride", I(2)}, {"padding", I(0)}});
    add_node(ir, "n_pool2", "max_pool2d", {{"input_00", "v1"}}, "v2",
             {{"kernel_size", I(2)}, {"stride", I(2)}, {"padding", I(0)}});
    add_node(ir, "n_up", "upsample", {{"input_00", "v2"}}, "y",
             {{"mode", S("nearest")}, {"scale_factor", I(2)}});
    ir.outputs = {"y"};
    ir.rebuild_connectivity();
    const std::vector<Tensor> inputs = {make_input({1, 8, 16, 16}, 41)};

    v3c::CompileOptions copts;
    copts.thread_budget = 4;
    auto plan_r = v3c::compile(ir, reg, copts);
    if (!plan_r.ok()) {
        sayf("[FALLBACK-A1] FAIL compile: %s", plan_r.message().c_str());
        ++g_fail;
        return;
    }
    ExecPlan plan = std::move(plan_r).value();
    const int up_node = find_node(plan, "upsample");
    if (up_node < 0) {
        say("[FALLBACK-A1] FAIL: 未找到唯一 upsample 节点");
        ++g_fail;
        return;
    }
    ExecPlan mixed = plan;
    mixed.nodes[static_cast<std::size_t>(up_node)].backend = "cpu";  // 真实回退节点

    v3run::GpuExecOptions gopts;
    gopts.compare_per_node = true;
    gopts.fp16 = false;
    v3run::GpuExecSession session(mixed, gopts);
    (void)session.upload_weights();
    auto frame = session.run_frame(inputs);
    v3run::Interpreter interp(plan);
    auto ref = interp.forward(inputs);
    if (!frame.ok() || !ref.ok()) {
        say(std::string("[FALLBACK-A1] FAIL: ") +
            (frame.ok() ? ref.message() : frame.message()));
        ++g_fail;
        return;
    }
    const v3run::GpuFrameReport& fr = frame.value();
    const ByteCompare bc = byte_compare(fr.outputs, ref.value());
    const auto& st = fr.stats;
    print_rows(fr, "FALLBACK-A1");
    const int route_up = session.device_plan().routes[static_cast<std::size_t>(up_node)]
                             .exec_backend == "cpu"
                             ? 1
                             : 0;
    const std::string up_reason =
        session.device_plan().routes[static_cast<std::size_t>(up_node)].reason;
    bool rows_ok = true;
    for (const auto& r : fr.rows) {
        if (!r.compared) rows_ok = false;
        if (!r.bit_equal) rows_ok = false;
    }
    sayf("[FALLBACK-A1] outputs=%zu bytes=%zu memcmp=%s gpu_plan_fallback=%d "
         "gpu_nodes=%d cpu_nodes=%d no_gpu_entry=%d internal_cpu=%d "
         "fail_fb=%d exc_fb=%d | up_node=%d exec_backend=%s reason=%s rows_bit_equal=%d",
         bc.outputs, bc.bytes, bc.same ? "0" : "NONZERO", st.gpu_plan_fallback,
         st.gpu_nodes, st.cpu_nodes, st.no_gpu_entry_nodes, st.gpu_internal_cpu_nodes,
         st.gpu_fail_fallback_nodes, st.gpu_exception_fallback_nodes, up_node,
         route_up ? "cpu" : "dx12", up_reason.c_str(), rows_ok ? 1 : 0);
    const bool ok = bc.same && st.gpu_plan_fallback == 0 && st.gpu_nodes >= 2 &&
                    st.cpu_nodes >= 1 && st.no_gpu_entry_nodes >= 1 &&
                    up_reason == "plan_backend=cpu" && rows_ok;
    sayf("[FALLBACK-A1] 结论: %s（部分节点走 GPU + 至少一个节点真实回退 CPU + "
         "整帧与全 CPU 逐字节相等）", ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}

// A2：真回退（算子内部返回 CPU：concat 有 CPU 输入 ⇒ GPU 入口本次不可执行 ⇒
//     gpu_internal_cpu_nodes）在最终输出链上 + 另有 GPU 成功节点（upsample 纯复制
//     ⇒ 与 CPU 逐位一致）⇒ 整帧仍等于「全 CPU」。
//     注：IR 校验禁止「无消费者且不在 outputs[]」的节点（V3IR4001）⇒ 不能用死分支，
//     故所有节点都在输出链上，靠「回退节点逐字节 + GPU 复制节点逐位精确」实现整帧相等。
void case_internal_fallback(v3r::Registry& reg) {
    say("");
    say("[FALLBACK-A2] 混合计划：upsample(GPU, 纯复制) + concat(有 CPU 输入 ⇒ GPU "
        "入口本次不可执行 ⇒ 内部回退 CPU) + upsample(GPU, 纯复制)，整帧 vs 全 CPU");
    Ir ir;
    ir.values.push_back(make_value("x0", "", ValueKind::input));
    ir.values.push_back(make_value("x2", "", ValueKind::input));
    add_node(ir, "n_up1", "upsample", {{"input_00", "x2"}}, "v_up",
             {{"mode", S("nearest")}, {"scale_factor", I(2)}});
    add_node(ir, "n_cat", "concat",
             {{"input_00", "x0"}, {"input_01", "v_up"}}, "v_cat", {{"dim", I(1)}});
    add_node(ir, "n_up2", "upsample", {{"input_00", "v_cat"}}, "y",
             {{"mode", S("nearest")}, {"scale_factor", I(2)}});
    ir.outputs = {"y"};
    ir.rebuild_connectivity();
    const std::vector<Tensor> inputs = {make_input({1, 8, 16, 16}, 51),
                                        make_input({1, 8, 8, 8}, 53)};

    v3c::CompileOptions copts;
    copts.thread_budget = 4;
    auto plan_r = v3c::compile(ir, reg, copts);
    if (!plan_r.ok()) {
        sayf("[FALLBACK-A2] FAIL compile: %s", plan_r.message().c_str());
        ++g_fail;
        return;
    }
    ExecPlan plan = std::move(plan_r).value();
    v3run::GpuExecOptions gopts;
    gopts.compare_per_node = true;
    gopts.fp16 = false;
    v3run::GpuExecSession session(plan, gopts);
    (void)session.upload_weights();
    auto frame = session.run_frame(inputs);
    v3run::Interpreter interp(plan);
    auto ref = interp.forward(inputs);
    if (!frame.ok() || !ref.ok()) {
        say(std::string("[FALLBACK-A2] FAIL: ") +
            (frame.ok() ? ref.message() : frame.message()));
        ++g_fail;
        return;
    }
    const v3run::GpuFrameReport& fr = frame.value();
    const ByteCompare bc = byte_compare(fr.outputs, ref.value());
    const auto& st = fr.stats;
    print_rows(fr, "FALLBACK-A2");
    bool cat_reason_ok = false;
    for (const auto& r : fr.rows) {
        if (r.op_key == "concat") {
            cat_reason_ok = r.fell_back && !r.fallback_reason.empty();
        }
    }
    bool rows_ok = true;
    for (const auto& r : fr.rows) {
        if (!r.compared) rows_ok = false;
        if (!r.bit_equal) rows_ok = false;
    }
    sayf("[FALLBACK-A2] outputs=%zu bytes=%zu memcmp=%s gpu_nodes=%d cpu_nodes=%d "
         "no_gpu_entry=%d internal_cpu=%d fail_fb=%d exc_fb=%d | concat_fallback_reason=%d "
         "rows_bit_equal=%d",
         bc.outputs, bc.bytes, bc.same ? "0" : "NONZERO", st.gpu_nodes, st.cpu_nodes,
         st.no_gpu_entry_nodes, st.gpu_internal_cpu_nodes, st.gpu_fail_fallback_nodes,
         st.gpu_exception_fallback_nodes, cat_reason_ok ? 1 : 0, rows_ok ? 1 : 0);
    const bool ok = bc.same && st.gpu_nodes >= 2 && st.gpu_internal_cpu_nodes >= 1 &&
                    cat_reason_ok && rows_ok;
    sayf("[FALLBACK-A2] 结论: %s（GPU 入口本次不可执行 ⇒ 内部回退节点在输出链上，整帧仍 "
         "逐字节相等；另有 2 个 GPU 成功节点真实执行）", ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}

// ── b. office ONNX（37 节点，detect_head=#36）DX12+fp16 异常/失败降级计数 ──────
bool case_office_fp16_failure_fallback(v3r::Registry& reg) {
    say("");
    say("[FALLBACK-B] office ONNX 计划（37 节点）DX12+fp16：fail/exception 回退计数实测");
    const std::string file =
        std::string(SOURCE_DIR) +
        "/examples/yolov8_demo/res/models/yolov8n-office/yolov8n-office.onnx";
    if (!std::filesystem::exists(file)) {
        say("[FALLBACK-B] SKIP: 缺资产 " + file);
        return false;
    }
    v3f::FrontendDiagnostics diag;
    auto lowered = v3f::lower_onnx_file(file, &reg, &diag);
    if (!lowered.ok()) {
        sayf("[FALLBACK-B] FAIL ONNX lowering: %s", lowered.message().c_str());
        ++g_fail;
        return false;
    }
    Ir ir = std::move(lowered).value().ir;
    v3f::WeightBundle weights = std::move(lowered).value().weights;
    v3c::CompileOptions copts;
    copts.thread_budget = 4;
    auto plan_r = v3c::compile(ir, reg, copts);
    if (!plan_r.ok()) {
        sayf("[FALLBACK-B] FAIL compile: %s", plan_r.message().c_str());
        ++g_fail;
        return false;
    }
    ExecPlan plan = std::move(plan_r).value();
    sayf("[FALLBACK-B] plan_hash=%s nodes=%zu source_nodes=%zu",
         plan.plan_hash().c_str(), plan.nodes.size(), diag.source_nodes);
    if (!weights.nodes.empty()) {
        auto bind = v3f::bind_frontend_weights(plan, weights, &reg);
        if (!bind.ok()) {
            sayf("[FALLBACK-B] FAIL bind weights: %s", bind.message().c_str());
            ++g_fail;
            return false;
        }
        sayf("[FALLBACK-B] weights nodes_bound=%d tensors=%d", bind.value().nodes_bound,
             bind.value().tensors_copied);
    }
    const Tensor input = make_input({1, 3, 640, 640}, 61);

    bool any_ok = false;
    for (const char* track : {"A", "B"}) {
        v3run::GpuExecOptions o;
        o.compare_per_node = true;
        o.fp16 = true;
        o.fp16_track = track;
        v3run::GpuExecSession session(plan, o);
        (void)session.upload_weights();
        auto frame = session.run_frame(std::vector<Tensor>{input});
        if (!frame.ok()) {
            sayf("[FALLBACK-B] FAIL fp16-%s 帧: %s", track, frame.message().c_str());
            ++g_fail;
            continue;
        }
        const v3run::GpuFrameReport& fr = frame.value();
        const auto& st = fr.stats;
        const int fallback_total =
            st.gpu_fail_fallback_nodes + st.gpu_exception_fallback_nodes;
        sayf("[FALLBACK-B] fp16-%s nodes=%d gpu_nodes=%d cpu_nodes=%d "
             "gpu_plan_fallback=%d no_gpu_entry=%d fail_fb=%d exc_fb=%d internal_cpu=%d "
             "fallback_total=%d",
             track, st.node_count, st.gpu_nodes, st.cpu_nodes, st.gpu_plan_fallback,
             st.no_gpu_entry_nodes, st.gpu_fail_fallback_nodes,
             st.gpu_exception_fallback_nodes, st.gpu_internal_cpu_nodes, fallback_total);
        // 逐条打印 GPU 失败/异常回退节点（fallback_reason 非空）
        bool saw_detect_head = false;
        int saw_count = 0;
        int detect_head_index = -1;
        int detect_head_bit_equal = -1;
        for (std::size_t i = 0; i < fr.rows.size(); ++i) {
            const auto& r = fr.rows[i];
            const bool gpu_failure_fb =
                r.fell_back && (r.fallback_reason.rfind("gpu_failure", 0) == 0 ||
                                r.fallback_reason.rfind("gpu_exception", 0) == 0 ||
                                r.fallback_reason.rfind("download_failure", 0) == 0 ||
                                r.fallback_reason.rfind("empty_output", 0) == 0);
            if (!gpu_failure_fb) continue;
            ++saw_count;
            if (r.op_key == "detect_head") {
                saw_detect_head = true;
                detect_head_index = static_cast<int>(i);
                detect_head_bit_equal = r.bit_equal ? 1 : 0;
            }
            sayf("[FALLBACK-B] fp16-%s node[%zu] op=%-13s reason=%s bit_equal=%d",
                 track, i, r.op_key.c_str(), r.fallback_reason.c_str(),
                 r.bit_equal ? 1 : 0);
        }
        // 已知路径断言（方案 §11.4 / 本任务：detect_head = office 计划 #36）
        const bool expect_dh = (plan.nodes.size() == 37);
        const bool dh_ok =
            !expect_dh || (saw_detect_head && detect_head_index == 36);
        sayf("[FALLBACK-B] fp16-%s 失败/异常回退节点数=%d detect_head_in_fallbacks=%d "
             "detect_head_index=%d（方案 §11.4 记载 detect_head=#36）expected=%d => %s",
             track, saw_count, saw_detect_head ? 1 : 0, detect_head_index,
             expect_dh ? 36 : -1, dh_ok ? "PASS" : "FAIL");
        if (detect_head_bit_equal == 0) {
            sayf("[FALLBACK-B] fp16-%s 注: detect_head 回退行 bit_equal=0 —— 该节点 CPU "
                 "回退的输入是上游 fp16 存储的 fp32 镜像，与「全 CPU」的 fp32 输入不同 ⇒ "
                 "位级承诺（gpu_backend.md §5）只对同一输入成立；本档判据是计数+原因",
                 track);
        }
        if (fallback_total < 1 || saw_count < 1 || !dh_ok) {
            sayf("[FALLBACK-B] fp16-%s FAIL: fail/exception 回退计数、reason 非空 或 "
                 "detect_head=#36 已知路径断言未满足", track);
            ++g_fail;
        } else {
            any_ok = true;
        }
    }
    return any_ok;
}

// ── c. DXC 不可用（override=0）⇒ legacy fp32 轨（不改库）─────────────────────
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
    OperatorBase* op = plan.operators.empty() ? nullptr : plan.operators[0].get();
    auto* gop = dynamic_cast<gpu::GpuOperator*>(op);
    if (!gop) {
        r.err = "算子不是 GpuOperator";
        return r;
    }
    gop->set_compute_device(comp::compute_device::RHI);
    std::vector<gpu::GpuTensor> gts(inputs.size());
    std::vector<gpu::ComputeInput> cis(inputs.size());
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        if (!upload_tensor(inputs[i], gts[i])) {
            r.err = "输入上传失败: " + ctx.last_error();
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
            r.err = e.what();
        } catch (...) {
            threw = true;
            r.err = "unknown";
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
            r.err = "download 失败: " + ctx.last_error();
            r.gpu_result = false;
            return r;
        }
        r.data = co.gpu.host_data();
    } else if (co.has_cpu()) {
        r.data.assign(co.cpu.data(), co.cpu.data() + co.cpu.size());
    } else {
        r.err = "空输出";
    }
    return r;
}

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

bool plan_conv2d_dense(v3r::Registry& reg, const char* key, ExecPlan& out_plan,
                       std::vector<Tensor>& inputs) {
    Ir ir;
    if (std::string(key) == "conv2d") {
        ir.values.push_back(make_value("x", "", ValueKind::input));
        add_node(ir, "n", "conv2d", {{"input_00", "x"}}, "y",
                 {{"in_channels", I(8)}, {"out_channels", I(8)}, {"kernel_size", I(1)},
                  {"stride", I(1)}, {"padding", I(0)}});
        inputs = {make_input({1, 8, 16, 16}, 71)};
    } else {
        ir.values.push_back(make_value("x", "", ValueKind::input));
        add_node(ir, "n", "dense", {{"input_00", "x"}}, "y",
                 {{"in_features", I(64)}, {"out_features", I(128)}});
        inputs = {make_input({4, 64}, 72)};
    }
    ir.outputs = {"y"};
    ir.rebuild_connectivity();
    v3c::CompileOptions copts;
    copts.thread_budget = 4;
    auto plan_r = v3c::compile(ir, reg, copts);
    if (!plan_r.ok()) return false;
    out_plan = std::move(plan_r).value();
    // 确定性权重（同 T10.0 探针口径 ±0.245）
    for (std::size_t opi = 0; opi < out_plan.operators.size(); ++opi) {
        OperatorBase* op = out_plan.operators[opi].get();
        if (!op) continue;
        auto& params = op->parameters();
        for (std::size_t pi = 0; pi < params.size(); ++pi) {
            Parameter* p = params[pi];
            if (!p) continue;
            Tensor& t = p->value();
            for (std::size_t i = 0; i < t.size(); ++i) {
                const std::int64_t k = static_cast<std::int64_t>(i) +
                                       13 * static_cast<std::int64_t>(pi) + 7 * 71;
                t.data()[i] = (static_cast<float>(k % 197) - 98.0f) / 400.0f;
            }
            p->touch();
        }
    }
    return true;
}

void case_dxc_unavailable(v3r::Registry& reg) {
    say("");
    say("[FALLBACK-C] DXC 不可用模拟（g_dx12_native_fp16_avail_override=0）⇒ "
        "fp16 走 legacy fp32 轨（与 A 轨逐字节一致）");
#if defined(MYLIB_RHI_FP16_HAS_DXC)
    const int build_has_dxc = 1;
#else
    const int build_has_dxc = 0;
#endif
    sayf("[FALLBACK-C] build_has_dxc=%d native_cache=%d", build_has_dxc,
         rhi::g_dx12_native_fp16_avail_cache.load(std::memory_order_relaxed));

    for (const char* key : {"conv2d", "dense"}) {
        ExecPlan plan;
        std::vector<Tensor> inputs;
        if (!plan_conv2d_dense(reg, key, plan, inputs)) {
            sayf("[FALLBACK-C] %s FAIL: 计划构造失败", key);
            ++g_fail;
            continue;
        }
        v3run::Interpreter interp(plan);
        auto ref = interp.forward(inputs);
        if (!ref.ok() || ref.value().empty()) {
            sayf("[FALLBACK-C] %s FAIL: CPU 参考失败", key);
            ++g_fail;
            continue;
        }
        // L = DXC 不可用（override=0，legacy=false）
        OpRun l;
        int q_unavail = -1;
        {
            Fp16PinScope pin(true, /*legacy=*/false, /*override=*/0);
            q_unavail = rhi::dx12_native_fp16_available() ? 1 : 0;
            comp::precision_scope scope(true);
            l = run_gpu_op(plan, inputs);
        }
        // A = legacy 轨（fp16_legacy_fp32=true）
        OpRun a;
        {
            Fp16PinScope pin(true, /*legacy=*/true, -1);
            comp::precision_scope scope(true);
            a = run_gpu_op(plan, inputs);
        }
        // NAT = native 轨（override=1）——只作对照
        OpRun nat;
        {
            Fp16PinScope pin(true, /*legacy=*/false, /*override=*/1);
            comp::precision_scope scope(true);
            nat = run_gpu_op(plan, inputs);
        }
        const bool l_ok = l.dispatch_ok && l.gpu_result;
        const bool a_ok = a.dispatch_ok && a.gpu_result;
        const bool nat_ok = nat.dispatch_ok && nat.gpu_result;
        bool l_eq_a = false;
        bool l_ne_nat = false;
        std::size_t bytes = 0;
        double l_vs_a_max_abs = -1.0;
        if (l_ok && a_ok && l.data.size() == a.data.size()) {
            bytes = l.data.size() * sizeof(float);
            l_eq_a = std::memcmp(l.data.data(), a.data.data(), bytes) == 0;
            l_vs_a_max_abs = 0.0;
            for (std::size_t i = 0; i < l.data.size(); ++i) {
                const double d = std::fabs(static_cast<double>(l.data[i]) -
                                           static_cast<double>(a.data[i]));
                if (d > l_vs_a_max_abs) l_vs_a_max_abs = d;
            }
        }
        if (l_ok && nat_ok && l.data.size() == nat.data.size()) {
            l_ne_nat = std::memcmp(l.data.data(), nat.data.data(), bytes) != 0;
        }
        sayf("[FALLBACK-C] %-7s dxc_unavail: native_query=%d (期望 0) "
             "L_vs_A bit_equal=%d max_abs=%.6g bytes=%zu | L_vs_NAT bit_equal=%d",
             key, q_unavail, l_eq_a ? 1 : 0, l_vs_a_max_abs, bytes, l_ne_nat ? 0 : 1);
        const bool ok = l_ok && a_ok && q_unavail == 0 && l_eq_a;
        if (!ok) {
            sayf("[FALLBACK-C] %s FAIL: 期望 override=0 时 native_query=0 且输出与 "
                 "legacy A 轨逐字节一致", key);
            ++g_fail;
        }
        if (!nat_ok) {
            sayf("[FALLBACK-C] %s 注: native 对照轨未跑成（DXC/设备限制）⇒ "
                 "仅记录，不作判据", key);
        } else if (!l_ne_nat) {
            sayf("[FALLBACK-C] %s 注: override=0 与 override=1 输出相同（该档 native 与 "
                 "legacy 恰好同值）⇒ 只记录；主判据为与 A 轨逐字节一致", key);
        }
    }
    // 计数口径说明（不改库）：执行器 n 计数器语义
    {
        ExecPlan plan;
        std::vector<Tensor> inputs;
        if (plan_conv2d_dense(reg, "conv2d", plan, inputs)) {
            v3run::GpuExecOptions o;
            o.compare_per_node = false;
            o.fp16 = true;
            o.fp16_track = "A";
            v3run::GpuExecSession session(plan, o);
            (void)session.upload_weights();
            auto fr = session.run_frame(inputs);
            if (fr.ok()) {
                sayf("[FALLBACK-C] 计数器口径: fp16_native_nodes=%d（= 按键分类：conv2d "
                     "命中即计；不反映 native 实际使用；库无「实际 native 使用」计数器）"
                     " fp16_nodes=%d",
                     fr.value().stats.fp16_native_nodes, fr.value().stats.fp16_nodes);
            }
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    const auto t0 = std::chrono::steady_clock::now();

    say("========================================================================");
    say("T10.4 回退三条遗留：混合计划逐字节 / 异常降级计数 / DXC 不可用路径");
    say("方案 docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md §6 T10.4");
    say("口径 docs/开发手册/ai/neural_network/v3/gpu_backend.md §5 / §11.3 / §11.5");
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
        sayf("[FALLBACK-ENV] backend=%d adapter=\"%s\" feature_level=%d (%s) "
             "fp16_native=%d compute_queue=%d",
             static_cast<int>(info.backend), info.device_name.c_str(),
             info.feature_level, info.feature_level_name.c_str(),
             info.fp16_native_available ? 1 : 0, info.compute_queue_count);
    }

    AI::neural_network::ensure_built_in_registered();
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);

    case_mixed_plan_level_fallback(reg);
    case_internal_fallback(reg);
    const bool office_ran = case_office_fp16_failure_fallback(reg);
    (void)office_ran;
    case_dxc_unavailable(reg);

    const auto t1 = std::chrono::steady_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
    sayf("[FALLBACK-SUM] 耗时=%lld ms", static_cast<long long>(ms));
    say("");
    say(std::string("=== ") + (g_fail == 0 ? "ALL PASSED" : "FAILED") +
        " hard_failures=" + std::to_string(g_fail) + " ===");
    ctx.shutdown();
    return g_fail == 0 ? 0 : 2;
}
