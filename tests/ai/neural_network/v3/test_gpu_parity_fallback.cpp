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
//  b. **异常降级计数实测（双分支，T6 cbs-fp16 修复轮）**：DX12+fp16 下 office 计划
//     （37 节点，detect_head = #36）逐轨（fp16-A / fp16-B）判定：
//       有 GPU 失败/异常回退 ⇒ 旧断言保持（计数 ≥ 1、`fallback_reason` 非空、
//         detect_head = #36 在回退列表内）；
//       零回退 ⇒ 断言 fp16 链全程一致（按代码 6 项：gpu_nodes==node_count、cpu_nodes==0、
//         gpu_plan_fallback==0、no_gpu_entry==0、internal_cpu==0、fp16_nodes==node_count）。
//     背景：T6 给 conv_bn_silu 补 fp16 存储核后 office fp16 链全程一致 fp16，
//     detect_head 不再失败/回退（旧「detect_head 必回退」断言过期）；回退计数覆盖
//     由注入用例 `[LAZY-D4]` 承担。缺资产时该子档 SKIP（不判 FAIL）。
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
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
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

// ── 测试隔离（T6 M2 修复轮）：`MYLIB_V3_GPU_BATCH` / `MYLIB_V3_GPU_BATCH_CHUNK` ─────
// 批档的唯一真源是 `GpuExecOptions::batch_kernels`：`[BATCH-D1]` 两臂显式指定，其余
// 用例（LAZY-D1/D2/D3/D4 等）按「逐节点提交」的缺省语义验证。执行器在**会话构造期**
// 用 env 覆盖该选项（`gpu_executor.cpp`），故外部设 `MYLIB_V3_GPU_BATCH=1` 会让
// LAZY-D1/D3 意外走整帧批（位级 FAIL），也让 BATCH-D1 两臂被 env 改成同档（SKIP）。
// T6 M3 同型：子批粒度也由 env 覆盖，`[BATCH-D2]` 必须自己决定 K ⇒ 一并清除。
// ⇒ 测试进程入口**清除**这两个变量：读数只由用例自己的选项决定，与外部环境无关。
// 返回被清除的原值（空串 = 原本未设），由 main 打印成取证行。
std::string clear_batch_env_for_test() {
    const char* v = std::getenv("MYLIB_V3_GPU_BATCH");
    const char* c = std::getenv("MYLIB_V3_GPU_BATCH_CHUNK");
    const std::string saved = (v ? std::string(v) : std::string()) + "|" +
                              (c ? std::string(c) : std::string());
#ifdef _WIN32
    _putenv_s("MYLIB_V3_GPU_BATCH", "");
    _putenv_s("MYLIB_V3_GPU_BATCH_CHUNK", "");
#else
    ::unsetenv("MYLIB_V3_GPU_BATCH");
    ::unsetenv("MYLIB_V3_GPU_BATCH_CHUNK");
#endif
    return saved;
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

// ── b. office ONNX（37 节点，detect_head=#36）DX12+fp16 回退计数（双分支）────────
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
        // ── 双分支判据（T6 cbs-fp16 修复轮）──────────────────────────────────
        // 旧行为：cbs 不支持 fp16 存储 ⇒ fp16 链上 dtype 不一致（conv_bn_silu 产出
        // fp32）⇒ detect_head 的 fp16 入口失败并回退，故旧断言硬要求「有 fail/
        // exception 回退且列表里含 detect_head=#36、reason 非空」。
        // 现行为：T6 给 conv_bn_silu 加了 fp16 存储核，执行器把 fp16 相关的 13 个
        // 键统一成 `fp16_here=opts_.fp16` ⇒ office fp16 链全程一致 fp16，
        // detect_head 不再失败/回退。故本档改为**双分支**，两支都必须有显式判据
        // 与打印（不静默降级）：
        //   (1) 有回退轨：保持旧断言（detect_head=#36 在列表内、reason 非空）；
        //   (2) 零回退轨：断言整条 fp16 链一致（按代码 6 项：gpu_nodes==node_count、
        //       cpu_nodes==0、gpu_plan_fallback==0、no_gpu_entry==0、internal_cpu==0、
        //       fp16_nodes==node_count）。
        // 回退计数覆盖不在此丢失：`[LAZY-D4]` 已用注入代理制造真实 gpu 异常回退
        // （exc_fb=1 / fallback_total=1 / memcmp=0），由该档承担计数覆盖。
        const bool expect_dh = (plan.nodes.size() == 37);
        const bool no_fallback = (fallback_total == 0 && saw_count == 0);
        bool track_ok = false;
        if (no_fallback) {
            const bool chain_ok = st.gpu_nodes == st.node_count &&
                                  st.cpu_nodes == 0 && st.gpu_plan_fallback == 0 &&
                                  st.no_gpu_entry_nodes == 0 &&
                                  st.gpu_internal_cpu_nodes == 0 &&
                                  st.fp16_nodes == st.node_count;
            sayf("[FALLBACK-B] fp16-%s 零回退轨：gpu_nodes=%d/%d cpu_nodes=%d "
                 "fallback_total=%d fp16_nodes=%d/%d（T6 cbs-fp16 后 office fp16 链一致，"
                 "detect_head 不再回退；回退计数覆盖见 LAZY-D4 注入档）=> %s",
                 track, st.gpu_nodes, st.node_count, st.cpu_nodes, fallback_total,
                 st.fp16_nodes, st.node_count,
                 chain_ok ? "PASS(no-fallback: fp16 chain consistent)" : "FAIL");
            track_ok = chain_ok;
        } else {
            // 回退行的 reason 前缀已由上面的 gpu_failure/... 过滤保证非空
            const bool reason_ok = (saw_count >= 1);
            const bool dh_ok =
                !expect_dh || (saw_detect_head && detect_head_index == 36);
            sayf("[FALLBACK-B] fp16-%s 回退轨：回退节点数=%d reason 非空=%d "
                 "detect_head_in_fallbacks=%d detect_head_index=%d（方案 §11.4 记载 "
                 "detect_head=#36）expected=%d => %s",
                 track, saw_count, reason_ok ? 1 : 0, saw_detect_head ? 1 : 0,
                 detect_head_index, expect_dh ? 36 : -1, dh_ok ? "PASS" : "FAIL");
            if (detect_head_bit_equal == 0) {
                sayf("[FALLBACK-B] fp16-%s 注: detect_head 回退行 bit_equal=0 —— 该节点 CPU "
                     "回退的输入是上游 fp16 存储的 fp32 镜像，与「全 CPU」的 fp32 输入不同 ⇒ "
                     "位级承诺（gpu_backend.md §5）只对同一输入成立；本档判据是计数+原因",
                     track);
            }
            track_ok = reason_ok && dh_ok && fallback_total >= 1;
        }
        if (!track_ok) {
            sayf("[FALLBACK-B] fp16-%s FAIL: 双分支判据未满足（回退轨需计数≥1+reason 非空+"
                 "detect_head=#36；零回退轨需 fp16 链全程一致）", track);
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

// ══════════════════════════════════════════════════════════════════════════════
// d. T6 M1：惰性 CPU 镜像（中间张量不再逐节点下载）
//
// 判据（三档，全部围绕「输出必须与今天逐字节相同」）：
//   D1 office@640（37 节点）—— 同一 plan、同一帧，`eager_downloads=true`（改前语义）
//      与缺省惰性轨道两台会话的 `outputs` **memcmp==0**；惰性 `downloads` 从
//      gpu_nodes(37) 降到 outputs(1)，`deferred_nodes=36`；同窗**交错**取中位帧时
//      只报**比值**（绝对秒数跨窗不可比，T5 纪律）。
//   D2 小计划（GPU 节点 + 计划级 CPU 节点）—— 惰性轨道下 CPU 回退前必须先把输入镜像
//      物化（`lazy_mirror_downloads≥1`）；输出仍与「全 CPU」及 eager 逐字节相等。
//   D3 白名单外算子（`activation`，未逐行审计）—— 保守分支：调 GPU 前先物化输入镜像，
//      输出仍逐字节相等（证明「宁可少省几家」的兜底真的生效）。
// ══════════════════════════════════════════════════════════════════════════════

struct TimedArm {
    bool ok = false;
    std::string err;
    v3run::GpuFrameStats stats;
    std::vector<Tensor> outputs;
    std::vector<double> ms;
};

double median_of(std::vector<double> v) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

void case_lazy_mirror_office(v3r::Registry& reg) {
    say("");
    say("[LAZY-D1] office ONNX（37 节点）同一 plan 同一帧：eager_downloads=true（改前）vs "
        "缺省惰性 ⇒ outputs memcmp==0，downloads 37→1");
    const std::string file =
        std::string(SOURCE_DIR) +
        "/examples/yolov8_demo/res/models/yolov8n-office/yolov8n-office.onnx";
    if (!std::filesystem::exists(file)) {
        say("[LAZY-D1] SKIP: 缺资产 " + file);
        return;
    }
    v3f::FrontendDiagnostics diag;
    auto lowered = v3f::lower_onnx_file(file, &reg, &diag);
    if (!lowered.ok()) {
        sayf("[LAZY-D1] FAIL ONNX lowering: %s", lowered.message().c_str());
        ++g_fail;
        return;
    }
    Ir ir = std::move(lowered).value().ir;
    v3f::WeightBundle weights = std::move(lowered).value().weights;
    v3c::CompileOptions copts;
    copts.thread_budget = 4;
    auto plan_r = v3c::compile(ir, reg, copts);
    if (!plan_r.ok()) {
        sayf("[LAZY-D1] FAIL compile: %s", plan_r.message().c_str());
        ++g_fail;
        return;
    }
    ExecPlan plan = std::move(plan_r).value();
    if (!weights.nodes.empty()) {
        auto bind = v3f::bind_frontend_weights(plan, weights, &reg);
        if (!bind.ok()) {
            sayf("[LAZY-D1] FAIL bind weights: %s", bind.message().c_str());
            ++g_fail;
            return;
        }
    }
    sayf("[LAZY-D1] plan_hash=%s nodes=%zu（本改造不碰编译 ⇒ 与改前同 hash）",
         plan.plan_hash().c_str(), plan.nodes.size());
    const Tensor input = make_input({1, 3, 640, 640}, 61);

    v3run::GpuExecOptions eo;
    eo.compare_per_node = false;   // 性能形态：不跑纯 CPU 参考
    eo.fp16 = false;               // 与 bench 的 fp32 主档同口径
    eo.eager_downloads = true;     // 改前语义：每个 GPU 节点成功后立刻下载
    v3run::GpuExecOptions lo = eo;
    lo.eager_downloads = false;    // 缺省惰性（显式写出来，避免读者以为走的是缺省）

    // ── ① 位级：同一 plan、同一帧、两台会话并存 ⇒ outputs 必须逐字节相同 ──
    ByteCompare bc;
    v3run::GpuFrameStats es, ls;
    std::size_t out_count = 0;
    {
        v3run::GpuExecSession se(plan, eo);
        v3run::GpuExecSession sl(plan, lo);
        (void)se.upload_weights();
        (void)sl.upload_weights();
        if (!se.available() || !sl.available()) {
            say("[LAZY-D1] SKIP: 两臂都未进 GPU 计划（设备不可用）");
            return;
        }
        auto a = se.run_frame({input});
        auto b = sl.run_frame({input});
        if (!a.ok() || !b.ok()) {
            sayf("[LAZY-D1] FAIL 帧: %s", (a.ok() ? b.message() : a.message()).c_str());
            ++g_fail;
            return;
        }
        bc = byte_compare(a.value().outputs, b.value().outputs);
        es = a.value().stats;
        ls = b.value().stats;
        out_count = a.value().outputs.size();
    }  // 两台会话在此析构（不同臂不并存，见下方性能参考的口径说明）

    // ── ② 性能参考：两臂各自**顺序**建一台会话（不并存），预热 2 + 测 5，取中位 ──
    // 正式性能口径是 bench 的同窗交错 A/B（`old/t6_gpu_lazy/runs/<tag>/console.log`），
    // 这里只给量级参考、**不参与门**（同进程、顺序两臂 ⇒ 窗口漂移会污染比值）。
    TimedArm ea, la;
    auto time_arm = [&](const v3run::GpuExecOptions& o, TimedArm& arm) -> bool {
        v3run::GpuExecSession s(plan, o);
        (void)s.upload_weights();
        for (int i = 0; i < 2; ++i) {
            auto w = s.run_frame({input});
            if (!w.ok()) {
                arm.err = w.message();
                return false;
            }
        }
        for (int i = 0; i < 5; ++i) {
            const auto t0 = std::chrono::steady_clock::now();
            auto f = s.run_frame({input});
            const auto t1 = std::chrono::steady_clock::now();
            if (!f.ok()) {
                arm.err = f.message();
                return false;
            }
            arm.ms.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
            arm.stats = f.value().stats;
            arm.outputs = f.value().outputs;
        }
        arm.ok = true;
        return true;
    };
    const bool timed = time_arm(eo, ea) && time_arm(lo, la);

    const double med_e = timed ? median_of(ea.ms) : 0.0;
    const double med_l = timed ? median_of(la.ms) : 0.0;
    sayf("[LAZY-D1] eager : gpu_nodes=%d cpu_nodes=%d downloads=%llu download_bytes=%llu "
         "deferred=%d lazy_mirror=%llu",
         es.gpu_nodes, es.cpu_nodes, static_cast<unsigned long long>(es.downloads),
         static_cast<unsigned long long>(es.download_bytes), es.deferred_nodes,
         static_cast<unsigned long long>(es.lazy_mirror_downloads));
    sayf("[LAZY-D1] lazy  : gpu_nodes=%d cpu_nodes=%d downloads=%llu download_bytes=%llu "
         "deferred=%d lazy_mirror=%llu",
         ls.gpu_nodes, ls.cpu_nodes, static_cast<unsigned long long>(ls.downloads),
         static_cast<unsigned long long>(ls.download_bytes), ls.deferred_nodes,
         static_cast<unsigned long long>(ls.lazy_mirror_downloads));
    sayf("[LAZY-D1] outputs=%zu bytes=%zu memcmp=%s | 参考中位帧时 eager=%.1f ms "
         "lazy=%.1f ms 比值=%.3f（同进程顺序两臂，非性能口径；正式比值见 bench）",
         bc.outputs, bc.bytes, bc.same ? "0" : "NONZERO", med_e, med_l,
         (med_e > 0.0 ? med_l / med_e : -1.0));

    // 门 1：位级 —— 两臂 outputs 逐字节相同（本改造最强的验收杠杆）
    // 门 2：计数 —— eager downloads ≡ gpu_nodes（旧台账 37/帧）；惰性 = outputs 数；
    //        deferred_nodes = gpu_nodes − downloads；惰性轨道无「按需物化」。
    const bool bytes_same = bc.same && bc.outputs >= 1;
    const bool eager_ok = es.downloads == static_cast<std::uint64_t>(es.gpu_nodes) &&
                          es.gpu_nodes >= 1 && es.deferred_nodes == 0 &&
                          es.lazy_mirror_downloads == 0;
    const bool lazy_ok = ls.downloads == static_cast<std::uint64_t>(out_count) &&
                         ls.deferred_nodes == static_cast<int>(ls.gpu_nodes - ls.downloads) &&
                         ls.lazy_mirror_downloads == 0 && ls.cpu_nodes == 0 &&
                         ls.gpu_nodes == es.gpu_nodes;
    const bool bytes_count_ok = ls.download_bytes > 0 && ls.download_bytes < es.download_bytes;
    const bool ok = bytes_same && eager_ok && lazy_ok && bytes_count_ok;
    sayf("[LAZY-D1] 门: memcmp==0 %s | eager downloads==gpu_nodes(%d) %s | "
         "lazy downloads==outputs(%zu) 且 deferred=gpu-downloads %s | download_bytes 更小 %s",
         bytes_same ? "PASS" : "FAIL", es.gpu_nodes, eager_ok ? "PASS" : "FAIL",
         la.outputs.size(), lazy_ok ? "PASS" : "FAIL", bytes_count_ok ? "PASS" : "FAIL");
    sayf("[LAZY-D1] 结论: %s（惰性 CPU 镜像：中间张量不逐节点下载，输出逐字节不变）",
         ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}

// D2：小计划含**计划级 CPU 节点**（`backend=cpu`）⇒ 惰性轨道回退前必须物化输入镜像。
void case_lazy_mirror_fallback(v3r::Registry& reg) {
    say("");
    say("[LAZY-D2] 小计划 max_pool2d×2(GPU) + upsample(计划级 CPU 回退)：惰性轨道回退前"
        "物化输入镜像，输出仍与全 CPU/eager 逐字节相等");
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
    const std::vector<Tensor> inputs = {make_input({1, 8, 16, 16}, 43)};

    v3c::CompileOptions copts;
    copts.thread_budget = 4;
    auto plan_r = v3c::compile(ir, reg, copts);
    if (!plan_r.ok()) {
        sayf("[LAZY-D2] FAIL compile: %s", plan_r.message().c_str());
        ++g_fail;
        return;
    }
    ExecPlan plan = std::move(plan_r).value();
    const int up_node = find_node(plan, "upsample");
    if (up_node < 0) {
        say("[LAZY-D2] FAIL: 未找到唯一 upsample 节点");
        ++g_fail;
        return;
    }
    ExecPlan mixed = plan;
    mixed.nodes[static_cast<std::size_t>(up_node)].backend = "cpu";  // 真实回退节点

    v3run::Interpreter interp(plan);
    auto ref = interp.forward(inputs);
    if (!ref.ok()) {
        sayf("[LAZY-D2] FAIL 全 CPU 参考: %s", ref.message().c_str());
        ++g_fail;
        return;
    }

    v3run::GpuExecOptions eo;
    eo.compare_per_node = false;
    eo.eager_downloads = true;
    v3run::GpuExecOptions lo = eo;
    lo.eager_downloads = false;
    v3run::GpuExecSession se(mixed, eo);
    v3run::GpuExecSession sl(mixed, lo);
    (void)se.upload_weights();
    (void)sl.upload_weights();
    auto fa = se.run_frame(inputs);
    auto fb = sl.run_frame(inputs);
    if (!fa.ok() || !fb.ok()) {
        sayf("[LAZY-D2] FAIL 帧: %s", (fa.ok() ? fb.message() : fa.message()).c_str());
        ++g_fail;
        return;
    }
    const ByteCompare bc_ref = byte_compare(fb.value().outputs, ref.value());
    const ByteCompare bc_ab = byte_compare(fa.value().outputs, fb.value().outputs);
    const auto& es = fa.value().stats;
    const auto& ls = fb.value().stats;
    sayf("[LAZY-D2] eager: gpu_nodes=%d cpu_nodes=%d downloads=%llu lazy_mirror=%llu "
         "deferred=%d",
         es.gpu_nodes, es.cpu_nodes, static_cast<unsigned long long>(es.downloads),
         static_cast<unsigned long long>(es.lazy_mirror_downloads), es.deferred_nodes);
    sayf("[LAZY-D2] lazy : gpu_nodes=%d cpu_nodes=%d downloads=%llu lazy_mirror=%llu "
         "deferred=%d",
         ls.gpu_nodes, ls.cpu_nodes, static_cast<unsigned long long>(ls.downloads),
         static_cast<unsigned long long>(ls.lazy_mirror_downloads), ls.deferred_nodes);
    sayf("[LAZY-D2] lazy_vs_fullcpu memcmp=%s bytes=%zu | lazy_vs_eager memcmp=%s bytes=%zu",
         bc_ref.same ? "0" : "NONZERO", bc_ref.bytes, bc_ab.same ? "0" : "NONZERO",
         bc_ab.bytes);
    // 期望：pool1/pool2 各 GPU 成功（惰性 ⇒ 2 个 deferred），upsample 为计划级 CPU 节点
    // ⇒ 回退前按需物化 v2 的镜像 1 次；lazy downloads = 1、eager downloads = 2。
    const bool ok = bc_ref.same && bc_ab.same && ls.gpu_nodes == 2 && ls.cpu_nodes == 1 &&
                    ls.downloads == 1 && ls.lazy_mirror_downloads == 1 &&
                    ls.deferred_nodes == 2 && es.downloads == 2 && es.deferred_nodes == 0;
    sayf("[LAZY-D2] 结论: %s（回退前的输入镜像物化真的发生且输出逐字节不变）",
         ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}

// D3：白名单外算子（`activation`，v3 键；relu/sigmoid/tanh/leaky_relu 同一入口，
//     未逐行审计）—— 保守分支：调 GPU 前先物化输入镜像（等价改前行为）。
void case_lazy_mirror_conservative_op(v3r::Registry& reg) {
    say("");
    say("[LAZY-D3] max_pool2d(GPU, 惰性 deferred) + activation(**白名单外** ⇒ 保守物化输入)"
        "：输出逐字节相等");
    Ir ir;
    ir.values.push_back(make_value("x", "", ValueKind::input));
    add_node(ir, "n_pool", "max_pool2d", {{"input_00", "x"}}, "v1",
             {{"kernel_size", I(2)}, {"stride", I(2)}, {"padding", I(0)}});
    add_node(ir, "n_act", "activation", {{"input_00", "v1"}}, "y", {{"type", S("relu")}});
    ir.outputs = {"y"};
    ir.rebuild_connectivity();
    const std::vector<Tensor> inputs = {make_input({1, 4, 12, 12}, 47)};

    v3c::CompileOptions copts;
    copts.thread_budget = 4;
    auto plan_r = v3c::compile(ir, reg, copts);
    if (!plan_r.ok()) {
        sayf("[LAZY-D3] FAIL compile: %s", plan_r.message().c_str());
        ++g_fail;
        return;
    }
    ExecPlan plan = std::move(plan_r).value();
    v3run::Interpreter interp(plan);
    auto ref = interp.forward(inputs);
    if (!ref.ok()) {
        sayf("[LAZY-D3] FAIL 全 CPU 参考: %s", ref.message().c_str());
        ++g_fail;
        return;
    }
    v3run::GpuExecOptions eo;
    eo.compare_per_node = false;
    eo.eager_downloads = true;
    v3run::GpuExecOptions lo = eo;
    lo.eager_downloads = false;
    v3run::GpuExecSession se(plan, eo);
    v3run::GpuExecSession sl(plan, lo);
    (void)se.upload_weights();
    (void)sl.upload_weights();
    sayf("[LAZY-D3] routes: pool=%s activation=%s",
         se.device_plan().routes[0].exec_backend.c_str(),
         se.device_plan().routes[1].exec_backend.c_str());
    auto fa = se.run_frame(inputs);
    auto fb = sl.run_frame(inputs);
    if (!fa.ok() || !fb.ok()) {
        sayf("[LAZY-D3] FAIL 帧: %s", (fa.ok() ? fb.message() : fa.message()).c_str());
        ++g_fail;
        return;
    }
    const ByteCompare bc_ref = byte_compare(fb.value().outputs, ref.value());
    const ByteCompare bc_ab = byte_compare(fa.value().outputs, fb.value().outputs);
    const auto& es = fa.value().stats;
    const auto& ls = fb.value().stats;
    sayf("[LAZY-D3] eager: gpu_nodes=%d downloads=%llu deferred=%d lazy_mirror=%llu | "
         "lazy: gpu_nodes=%d downloads=%llu deferred=%d lazy_mirror=%llu | "
         "memcmp(fullcpu)=%s memcmp(eager)=%s",
         es.gpu_nodes, static_cast<unsigned long long>(es.downloads), es.deferred_nodes,
         static_cast<unsigned long long>(es.lazy_mirror_downloads), ls.gpu_nodes,
         static_cast<unsigned long long>(ls.downloads), ls.deferred_nodes,
         static_cast<unsigned long long>(ls.lazy_mirror_downloads),
         bc_ref.same ? "0" : "NONZERO", bc_ab.same ? "0" : "NONZERO");
    // relu 若未路由到 dx12（设备/注册差异），本档只判位级，不判保守分支的计数。
    const bool relu_on_gpu = se.device_plan().routes.size() > 1 &&
                             se.device_plan().routes[1].exec_backend == "dx12";
    const bool conservative_ok =
        !relu_on_gpu || (ls.lazy_mirror_downloads == 1 && ls.deferred_nodes == 1);
    const bool ok = bc_ref.same && bc_ab.same && conservative_ok;
    sayf("[LAZY-D3] 结论: %s（白名单外算子走保守分支；relu_on_gpu=%d）", ok ? "PASS" : "FAIL",
         relu_on_gpu ? 1 : 0);
    if (!ok) ++g_fail;
}

// ══════════════════════════════════════════════════════════════════════════════
// T6 M1 修复轮 · D4：惰性轨道下**真实 GPU 失败/异常**的回退路径
//
// 缺口（质量轮）：A1/A2/B 的回退都在 `compare_per_node=true`（强制 eager）下跑，D2 只覆盖
// 「计划级 CPU 节点」；惰性轨道 + **GPU 入口真失败**这条最重要的路径没有直接用例。
//
// 注入方式（不改库）：`ExecPlan::operators` 是 `shared_ptr<OperatorBase>`，测试把目标节点的
// 算子换成「CPU 前向委托真实算子、GPU 入口必抛」的代理。路由按
// `supports_gpu() + dynamic_cast<GpuOperator*>` 判定，代理两者都给足 ⇒ 该节点仍判为 dx12，
// 于是执行器走 `gpu_exception_fallback_nodes` 分支：先物化输入镜像 → 同一 Tensor& 调 CPU 前向。
//
// 判据：
//   1 惰性输出的 `outputs` 与 eager（改前语义）**memcmp==0**，并与「全 CPU 解释器」一致；
//   2 `mirror_failure_nodes==0`（镜像物化成功，不是 V3R1015 失败帧）；
//   3 `fallback_nodes>0`（真实发生了 GPU 异常回退）；
//   4 惰性 `lazy_mirror_downloads≥1`（回退前**按需**物化了上游输入镜像）+ `deferred_nodes≥1`
//     （上游 GPU 节点确实没有被逐节点下载）；
//   5 eager 轨道 `deferred_nodes==0`、`downloads==gpu_nodes`（旧口径未回归）。
// ══════════════════════════════════════════════════════════════════════════════

// 故障注入代理：CPU 前向委托真实算子（数值正确性不变），GPU 入口抛异常。
// 多继承 `gpu::GpuOperator` 是为了让 `node_has_gpu_entry()` 仍判为「有 GPU 入口」。
class InjectedGpuFailureOp final : public OperatorBase, public gpu::GpuOperator {
public:
    explicit InjectedGpuFailureOp(std::shared_ptr<OperatorBase> inner)
        : inner_(std::move(inner)) {}
    mylib::result<Tensor> forward(const Tensor& in) override { return inner_->forward(in); }
    mylib::result<Tensor> forward_multi(const std::vector<Tensor>& ins) override {
        return inner_->forward_multi(ins);
    }
    mylib::result<Tensor> backward(const Tensor& g) override { return inner_->backward(g); }
    mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput&) override {
        throw std::runtime_error("injected GPU failure (LAZY-D4)");
    }
    mylib::result<gpu::ComputeOutput> forward_multi_device(
        const std::vector<gpu::ComputeInput>&) override {
        throw std::runtime_error("injected GPU failure (LAZY-D4, multi)");
    }
    bool supports_gpu() const override { return true; }
    const std::vector<Parameter*>& parameters() override { return inner_->parameters(); }
    std::string type() const override { return inner_->type(); }
    mylib::result<void> init_params(std::mt19937& rng) override {
        return inner_->init_params(rng);
    }
    mylib::result<std::string> serialize() const override { return inner_->serialize(); }
    mylib::result<void> deserialize(const std::string& d) override {
        return inner_->deserialize(d);
    }

private:
    std::shared_ptr<OperatorBase> inner_;
};

void case_lazy_gpu_failure_fallback(v3r::Registry& reg) {
    say("");
    say("[LAZY-D4] 惰性 + 真实 GPU 异常（注入 conv2d 的 GPU 入口必抛）：先物化输入镜像 ⇒ "
        "CPU 回退，输出与 eager 逐字节相等");
    Ir ir;
    ir.values.push_back(make_value("x", "", ValueKind::input));
    add_node(ir, "n_pool", "max_pool2d", {{"input_00", "x"}}, "v1",
             {{"kernel_size", I(2)}, {"stride", I(2)}, {"padding", I(0)}});
    add_node(ir, "n_conv", "conv2d", {{"input_00", "v1"}}, "y",
             {{"in_channels", I(4)}, {"out_channels", I(4)}, {"kernel_size", I(1)},
              {"stride", I(1)}, {"padding", I(0)}});
    ir.outputs = {"y"};
    ir.rebuild_connectivity();
    const std::vector<Tensor> inputs = {make_input({1, 4, 12, 12}, 49)};

    v3c::CompileOptions copts;
    copts.thread_budget = 4;
    auto plan_r = v3c::compile(ir, reg, copts);
    if (!plan_r.ok()) {
        sayf("[LAZY-D4] FAIL compile: %s", plan_r.message().c_str());
        ++g_fail;
        return;
    }
    ExecPlan plan = std::move(plan_r).value();
    const int conv_idx = find_node(plan, "conv2d");
    if (conv_idx < 0) {
        say("[LAZY-D4] FAIL: 未找到唯一 conv2d 节点");
        ++g_fail;
        return;
    }
    // 只替换该节点的算子实例（CPU 前向仍委托真实 conv2d，数值与参考一致）。
    plan.operators[static_cast<std::size_t>(conv_idx)] = std::make_shared<InjectedGpuFailureOp>(
        plan.operators[static_cast<std::size_t>(conv_idx)]);

    // 全 CPU 参考（解释器也走 plan.operators ⇒ 代理的 forward 委托真实算子）。
    v3run::Interpreter interp(plan);
    auto ref = interp.forward(inputs);
    if (!ref.ok()) {
        sayf("[LAZY-D4] FAIL 全 CPU 参考: %s", ref.message().c_str());
        ++g_fail;
        return;
    }

    v3run::GpuExecOptions eo;
    eo.compare_per_node = false;
    eo.eager_downloads = true;   // 改前语义
    v3run::GpuExecOptions lo = eo;
    lo.eager_downloads = false;  // 惰性
    v3run::GpuExecSession se(plan, eo);
    v3run::GpuExecSession sl(plan, lo);
    if (!se.available() || !sl.available()) {
        say("[LAZY-D4] SKIP: 两臂未进 GPU 计划（设备不可用）");
        return;
    }
    (void)se.upload_weights();
    (void)sl.upload_weights();
    const auto& route_conv = se.device_plan().routes[static_cast<std::size_t>(conv_idx)];
    sayf("[LAZY-D4] routes: pool=%s conv=%s（注入代理 ⇒ 仍判 dx12）",
         se.device_plan().routes[0].exec_backend.c_str(), route_conv.exec_backend.c_str());
    if (route_conv.exec_backend != "dx12") {
        say("[LAZY-D4] SKIP: conv2d 未路由到 dx12（设备/编译期限制）⇒ 本档不适用");
        return;
    }

    auto fa = se.run_frame(inputs);
    auto fb = sl.run_frame(inputs);
    if (!fa.ok() || !fb.ok()) {
        sayf("[LAZY-D4] FAIL 帧: %s",
             (fa.ok() ? fb.message() : fa.message()).c_str());
        sayf("[LAZY-D4] 注: 惰性臂 mirror_failure_nodes=%d（会话侧出口，失败帧 report 不返回）",
             sl.last_frame_mirror_failure_nodes());
        ++g_fail;
        return;
    }
    const ByteCompare bc_ref = byte_compare(fb.value().outputs, ref.value());
    const ByteCompare bc_ab = byte_compare(fa.value().outputs, fb.value().outputs);
    const auto& es = fa.value().stats;
    const auto& ls = fb.value().stats;
    const int lazy_fallback = ls.gpu_exception_fallback_nodes + ls.gpu_fail_fallback_nodes +
                              ls.gpu_internal_cpu_nodes;
    sayf("[LAZY-D4] eager: gpu_nodes=%d cpu_nodes=%d downloads=%llu deferred=%d lazy_mirror=%llu "
         "exc_fb=%d fail_fb=%d mirror_fail=%d",
         es.gpu_nodes, es.cpu_nodes, static_cast<unsigned long long>(es.downloads),
         es.deferred_nodes, static_cast<unsigned long long>(es.lazy_mirror_downloads),
         es.gpu_exception_fallback_nodes, es.gpu_fail_fallback_nodes, es.mirror_failure_nodes);
    sayf("[LAZY-D4] lazy : gpu_nodes=%d cpu_nodes=%d downloads=%llu deferred=%d lazy_mirror=%llu "
         "exc_fb=%d fail_fb=%d mirror_fail=%d fallback_total=%d",
         ls.gpu_nodes, ls.cpu_nodes, static_cast<unsigned long long>(ls.downloads),
         ls.deferred_nodes, static_cast<unsigned long long>(ls.lazy_mirror_downloads),
         ls.gpu_exception_fallback_nodes, ls.gpu_fail_fallback_nodes,
         ls.mirror_failure_nodes, lazy_fallback);
    sayf("[LAZY-D4] lazy_vs_fullcpu memcmp=%s bytes=%zu | lazy_vs_eager memcmp=%s bytes=%zu | "
         "session_last_mirror_fail=%d",
         bc_ref.same ? "0" : "NONZERO", bc_ref.bytes, bc_ab.same ? "0" : "NONZERO",
         bc_ab.bytes, sl.last_frame_mirror_failure_nodes());

    // 上游 pool 在惰性轨道必须真的没被下载（deferred≥1），回退前才按需物化其镜像（lazy_mirror≥1）。
    const bool ok = bc_ab.same && bc_ref.same && ls.mirror_failure_nodes == 0 &&
                    sl.last_frame_mirror_failure_nodes() == 0 && lazy_fallback > 0 &&
                    ls.gpu_exception_fallback_nodes >= 1 && ls.lazy_mirror_downloads >= 1 &&
                    ls.deferred_nodes >= 1 && ls.downloads == 1 && es.deferred_nodes == 0 &&
                    es.downloads == static_cast<std::uint64_t>(es.gpu_nodes);
    sayf("[LAZY-D4] 结论: %s（GPU 异常 ⇒ 回退前按需物化输入镜像 ⇒ CPU 回退；输出与 eager "
         "逐字节相等；不产生 V3R1015 失败帧）",
         ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}

// ══════════════════════════════════════════════════════════════════════════════
// e. T6 M2：命令批（每帧 `begin_batch` → 帧末 `end_batch_submit`）
//
// 判据（同一 plan、同一帧、同一惰性下载档，只有「提交时机」不同）：
//   D1 office@640（37 节点）—— `batch_kernels=false`（逐节点 submit_and_wait，改前语义）
//      与 `true`（帧内一批）两臂：`outputs` **memcmp==0**；批臂 `batch.calls>=1`、
//      `batch.submits>=1`、`batch.flushes==0`（批真的合上：帧内 0 次强制同步）；
//      关臂三个批计数恒 0；两臂 `gpu_nodes` 与 `downloads` 相同。
//      另跑 fp16 档：能进 GPU 就按同一门对拍（T6 cbs-fp16 后 office fp16 链一致、
//      无回退 ⇒ flushes 实测 0；本档仍只记录、不设门，核心门在 fp32 档）。
//
// 为什么 `flushes==0` 才是本题的核心门：`memcmp==0` 只证明「结果对」。批没合上时结果
// **也**会是对的 —— `compute_context::download_from_gpu` 会先 `flush_batch_if_active`
// 再读（`compute_context.h:398-404`）。只有 flush 计数能区分「一批到底」和「每节点被拆」。
// ══════════════════════════════════════════════════════════════════════════════

struct BatchArm {
    bool ok = false;
    std::string err;
    bool effective_batch = false;   // 该臂**实际生效**的批档（env 可覆盖选项）
    int effective_chunk = 0;        // T6 M3：该臂**实际生效**的子批粒度（0 = 整帧批）
    v3run::GpuFrameStats stats;     // 最近一测量帧的统计
    std::vector<Tensor> outputs;    // 最近一测量帧的输出
    double median_ms = 0.0;         // 只作量级参考（同进程顺序两臂，非性能口径）
};

BatchArm run_batch_arm(const ExecPlan& plan, const Tensor& input, bool batch_on, bool fp16,
                       int batch_chunk = 0) {
    BatchArm arm;
    v3run::GpuExecOptions o;
    o.compare_per_node = false;   // 性能形态（与 bench 同口径；true 会强制 eager）
    o.fp16 = fp16;
    o.eager_downloads = false;    // 惰性：批模式的**前提**（帧内不下载中间张量）
    o.batch_kernels = batch_on;
    o.batch_chunk = batch_chunk;  // T6 M3：0/1 = 整帧批；K>=2 = 子批
    v3run::GpuExecSession s(plan, o);
    (void)s.upload_weights();
    arm.effective_batch = s.effective_batch_kernels();
    arm.effective_chunk = s.effective_batch_chunk();
    for (int i = 0; i < 2; ++i) {   // 轮内预热（丢弃；批模式首帧可能仍有参数上传）
        auto w = s.run_frame({input});
        if (!w.ok()) {
            arm.err = w.message();
            return arm;
        }
    }
    std::vector<double> ms;
    for (int i = 0; i < 3; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        auto f = s.run_frame({input});
        const auto t1 = std::chrono::steady_clock::now();
        if (!f.ok()) {
            arm.err = f.message();
            return arm;
        }
        ms.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
        arm.stats = f.value().stats;
        arm.outputs = f.value().outputs;
    }
    arm.median_ms = median_of(ms);
    arm.ok = true;
    return arm;
}

void case_batch_kernels_office(v3r::Registry& reg) {
    say("");
    say("[BATCH-D1] office ONNX（37 节点）同一 plan 同一帧：batch_kernels=false（逐节点提交，"
        "改前语义）vs true（帧内一批）⇒ outputs memcmp==0 且批臂 flushes=0");
    const std::string file =
        std::string(SOURCE_DIR) +
        "/examples/yolov8_demo/res/models/yolov8n-office/yolov8n-office.onnx";
    if (!std::filesystem::exists(file)) {
        say("[BATCH-D1] SKIP: 缺资产 " + file);
        return;
    }
    v3f::FrontendDiagnostics diag;
    auto lowered = v3f::lower_onnx_file(file, &reg, &diag);
    if (!lowered.ok()) {
        sayf("[BATCH-D1] FAIL ONNX lowering: %s", lowered.message().c_str());
        ++g_fail;
        return;
    }
    Ir ir = std::move(lowered).value().ir;
    v3f::WeightBundle weights = std::move(lowered).value().weights;
    v3c::CompileOptions copts;
    copts.thread_budget = 4;
    auto plan_r = v3c::compile(ir, reg, copts);
    if (!plan_r.ok()) {
        sayf("[BATCH-D1] FAIL compile: %s", plan_r.message().c_str());
        ++g_fail;
        return;
    }
    ExecPlan plan = std::move(plan_r).value();
    if (!weights.nodes.empty()) {
        auto bind = v3f::bind_frontend_weights(plan, weights, &reg);
        if (!bind.ok()) {
            sayf("[BATCH-D1] FAIL bind weights: %s", bind.message().c_str());
            ++g_fail;
            return;
        }
    }
    sayf("[BATCH-D1] plan_hash=%s nodes=%zu（批只改提交时机 ⇒ 不改编译/ hash）",
         plan.plan_hash().c_str(), plan.nodes.size());
    const Tensor input = make_input({1, 3, 640, 640}, 61);

    // 一档 = 同一精度下「批关 vs 批开」的一次完整对拍。返回该档是否 PASS/SKIP。
    auto check_track = [&](const char* tag, bool fp16, bool flush_gate) -> bool {
        const BatchArm off = run_batch_arm(plan, input, /*batch_on=*/false, fp16);
        const BatchArm on = run_batch_arm(plan, input, /*batch_on=*/true, fp16);
        if (!off.ok || !on.ok) {
            sayf("[BATCH-D1] %s FAIL 帧: %s", tag,
                 (off.ok ? on.err : off.err).c_str());
            return false;
        }
        if (off.stats.gpu_nodes == 0 && on.stats.gpu_nodes == 0) {
            sayf("[BATCH-D1] %s SKIP: 两臂都未产出 GPU 节点（该精度档未走 GPU）", tag);
            return true;
        }
        if (off.effective_batch || !on.effective_batch) {
            // env 覆盖了两臂选项 ⇒ 这一档无法对拍。如实说明，不判 FAIL（环境因素）。
            sayf("[BATCH-D1] %s SKIP: 生效批档被 env MYLIB_V3_GPU_BATCH 覆盖（off=%d on=%d）",
                 tag, off.effective_batch ? 1 : 0, on.effective_batch ? 1 : 0);
            return true;
        }
        const ByteCompare bc = byte_compare(off.outputs, on.outputs);
        sayf("[BATCH-D1] %-4s off: gpu_nodes=%d downloads=%llu batch_calls=%d submits=%d "
             "flushes=%llu | on: gpu_nodes=%d downloads=%llu batch_calls=%d submits=%d "
             "flushes=%llu",
             tag, off.stats.gpu_nodes,
             static_cast<unsigned long long>(off.stats.downloads), off.stats.batch.calls,
             off.stats.batch.submits,
             static_cast<unsigned long long>(off.stats.batch.flushes), on.stats.gpu_nodes,
             static_cast<unsigned long long>(on.stats.downloads), on.stats.batch.calls,
             on.stats.batch.submits,
             static_cast<unsigned long long>(on.stats.batch.flushes));
        sayf("[BATCH-D1] %-4s outputs=%zu bytes=%zu memcmp=%s | 参考中位帧时 off=%.1f ms "
             "on=%.1f ms 比值=%.3f（同进程顺序两臂，非性能口径；正式比值见 bench）",
             tag, bc.outputs, bc.bytes, bc.same ? "0" : "NONZERO", off.median_ms,
             on.median_ms, (off.median_ms > 0.0 ? on.median_ms / off.median_ms : -1.0));

        const bool mem_ok = bc.same && bc.outputs >= 1;
        const bool batch_ok = on.stats.batch.calls >= 1 && on.stats.batch.submits >= 1;
        const bool off_ok = off.stats.batch.calls == 0 && off.stats.batch.submits == 0 &&
                            off.stats.batch.flushes == 0;
        const bool nodes_ok =
            on.stats.gpu_nodes == off.stats.gpu_nodes && on.stats.gpu_nodes >= 1;
        const bool dl_ok = on.stats.downloads == off.stats.downloads;
        const bool flush_ok = !flush_gate || on.stats.batch.flushes == 0;
        const bool ok = mem_ok && batch_ok && off_ok && nodes_ok && dl_ok && flush_ok;
        sayf("[BATCH-D1] %-4s 门: memcmp==0 %s | 批臂 calls/submits>=1 %s | 关臂三计数=0 %s | "
             "gpu_nodes 相同(%d) %s | downloads 相同 %s | flushes==0 %s%s",
             tag, mem_ok ? "PASS" : "FAIL", batch_ok ? "PASS" : "FAIL",
             off_ok ? "PASS" : "FAIL", on.stats.gpu_nodes, nodes_ok ? "PASS" : "FAIL",
             dl_ok ? "PASS" : "FAIL", flush_ok ? "PASS" : "FAIL",
             flush_gate ? "" : "（本档不设 flush 门：核心门在 fp32；T6 cbs-fp16 后 fp16 链一致、"
                                "实测 flushes 亦为 0）");
        return ok;
    };

    const bool fp32_ok = check_track("fp32", /*fp16=*/false, /*flush_gate=*/true);
    const bool fp16_ok = check_track("fp16", /*fp16=*/true, /*flush_gate=*/false);
    bool d1_ok = fp32_ok && fp16_ok;
    sayf("[BATCH-D1] 结论: %s（命令批只改提交时机：一批到底、输出逐字节不变）",
         d1_ok ? "PASS" : "FAIL");
    if (!d1_ok) ++g_fail;

    // ── T6 M3：[BATCH-D2] 子批（每 K 节点关批+重开）vs K=0（无批）逐字节 ───────────
    // 同一 plan 同一帧、同一惰性下载档、fp32；唯一差异 = 提交时机。
    //   门 1：K∈{2,4,8} 的 `outputs` 与「无批」**memcmp==0**（批不改 kernel/顺序/数据）；
    //   门 2：`downloads` 三臂相同、且 == outputs 数（惰性口径不因子批改变）；
    //   门 3：子批臂 `calls == submits == ceil(N/K)`（N=节点数）且 flushes==0；
    //          无批臂三个批计数恒 0。
    //   门 4：`effective_batch_chunk() == K`（env 未篡改档位，否则 SKIP 不判 FAIL）。
    const int node_n = static_cast<int>(plan.nodes.size());
    const BatchArm base = run_batch_arm(plan, input, /*batch_on=*/false, /*fp16=*/false);
    if (!base.ok) {
        sayf("[BATCH-D2] FAIL 无批臂帧: %s", base.err.c_str());
        ++g_fail;
        return;
    }
    const bool base_off_ok = !base.effective_batch && base.effective_chunk == 0 &&
                             base.stats.batch.calls == 0 && base.stats.batch.submits == 0 &&
                             base.stats.batch.flushes == 0;
    sayf("[BATCH-D2] base(K=0 无批): gpu_nodes=%d downloads=%llu batch_calls=%d submits=%d "
         "flushes=%llu effective_batch=%d chunk=%d 中位帧时=%.1f ms",
         base.stats.gpu_nodes, static_cast<unsigned long long>(base.stats.downloads),
         base.stats.batch.calls, base.stats.batch.submits,
         static_cast<unsigned long long>(base.stats.batch.flushes),
         base.effective_batch ? 1 : 0, base.effective_chunk, base.median_ms);

    bool d2_ok = base_off_ok && base.stats.gpu_nodes >= 1;
    if (!base_off_ok) say("[BATCH-D2] FAIL 无批臂的批计数/档位不为 0");
    for (int k : {2, 4, 8}) {
        const BatchArm arm = run_batch_arm(plan, input, /*batch_on=*/true, /*fp16=*/false, k);
        if (!arm.ok) {
            sayf("[BATCH-D2] K=%d FAIL 帧: %s", k, arm.err.c_str());
            d2_ok = false;
            continue;
        }
        if (arm.effective_chunk != k) {
            sayf("[BATCH-D2] K=%d SKIP: 生效子批粒度被 env 覆盖为 %d（隔离失败，不判 FAIL）",
                 k, arm.effective_chunk);
            continue;
        }
        const int expect_chunks = (node_n + k - 1) / k;
        const ByteCompare bc = byte_compare(base.outputs, arm.outputs);
        const bool mem_ok = bc.same && bc.outputs >= 1;
        const bool chunks_ok = arm.stats.batch.calls == expect_chunks &&
                               arm.stats.batch.submits == expect_chunks;
        const bool flush_ok = arm.stats.batch.flushes == 0;
        const bool nodes_ok = arm.stats.gpu_nodes == base.stats.gpu_nodes;
        const bool dl_ok = arm.stats.downloads == base.stats.downloads &&
                           base.stats.downloads == base.outputs.size();
        const bool ok = mem_ok && chunks_ok && flush_ok && nodes_ok && dl_ok;
        sayf("[BATCH-D2] K=%-2d gpu_nodes=%d downloads=%llu calls=%d submits=%d flushes=%llu "
             "outputs=%zu bytes=%zu memcmp=%s 中位帧时=%.1f ms（vs base 比值 %.3f）",
             k, arm.stats.gpu_nodes, static_cast<unsigned long long>(arm.stats.downloads),
             arm.stats.batch.calls, arm.stats.batch.submits,
             static_cast<unsigned long long>(arm.stats.batch.flushes), bc.outputs, bc.bytes,
             bc.same ? "0" : "NONZERO", arm.median_ms,
             (base.median_ms > 0.0 ? arm.median_ms / base.median_ms : -1.0));
        sayf("[BATCH-D2] K=%-2d 门: memcmp==0 %s | calls==submits==ceil(%d/%d)=%d %s | "
             "flushes==0 %s | gpu_nodes 相同 %s | downloads==outputs(%zu) 且三臂相同 %s",
             k, mem_ok ? "PASS" : "FAIL", node_n, k, expect_chunks,
             chunks_ok ? "PASS" : "FAIL", flush_ok ? "PASS" : "FAIL",
             nodes_ok ? "PASS" : "FAIL", base.outputs.size(), dl_ok ? "PASS" : "FAIL");
        d2_ok = d2_ok && ok;
    }
    sayf("[BATCH-D2] 结论: %s（子批只改提交时机：K 段提交、输出与无批逐字节相同）",
         d2_ok ? "PASS" : "FAIL");
    if (!d2_ok) ++g_fail;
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

    // 测试隔离（T6 M2/M3 修复轮）：清除批/子批 env，档位只由用例显式选项决定。
    // 返回值形如 "<BATCH>|<CHUNK>"（空串段 = 原本未设）。
    const std::string batch_env_saved = clear_batch_env_for_test();
    const std::size_t sep = batch_env_saved.find('|');
    const std::string saved_batch = batch_env_saved.substr(0, sep);
    const std::string saved_chunk =
        sep == std::string::npos ? std::string() : batch_env_saved.substr(sep + 1);
    sayf("[FALLBACK-ENV] 批 env MYLIB_V3_GPU_BATCH=%s / MYLIB_V3_GPU_BATCH_CHUNK=%s ⇒ "
         "测试内已清除（隔离）：批档只由 GpuExecOptions::batch_kernels / batch_chunk 决定",
         saved_batch.empty() ? "(unset)" : saved_batch.c_str(),
         saved_chunk.empty() ? "(unset)" : saved_chunk.c_str());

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

    // T6 M1：惰性 CPU 镜像（中间张量不逐节点下载）—— 位级 + 计数 + 同窗比值
    case_lazy_mirror_office(reg);
    case_lazy_mirror_fallback(reg);
    case_lazy_mirror_conservative_op(reg);
    // T6 M1 修复轮 D4：惰性轨道 + 真实 GPU 异常 ⇒ 先物化输入镜像再 CPU 回退
    case_lazy_gpu_failure_fallback(reg);

    // T6 M2：命令批（每帧 begin_batch → 帧末 end_batch_submit）—— 同 plan 同帧
    // batch=off vs on 的逐字节对拍 + 帧内 flush 计数（目标 0）
    case_batch_kernels_office(reg);

    const auto t1 = std::chrono::steady_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
    sayf("[FALLBACK-SUM] 耗时=%lld ms", static_cast<long long>(ms));
    say("");
    say(std::string("=== ") + (g_fail == 0 ? "ALL PASSED" : "FAILED") +
        " hard_failures=" + std::to_string(g_fail) + " ===");
    ctx.shutdown();
    return g_fail == 0 ? 0 : 2;
}
