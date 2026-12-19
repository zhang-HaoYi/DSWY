// test_v3_batch_parity.cpp - T3 批处理打通的数值对拍验收用例（2026-12-18）
//
// C3 硬约束：同输入下批化（n>1）与逐样本（n=1）路径的 loss 与梯度在浮点容差内一致，
// 容差写进用例。本文件钉住 T3 解除两道门之后的三条对拍：
//   ① cpu_batched_vs_per_sample：CPU 臂批化 vs 逐样本——同权重同输入，紧容差
//      （支持集纪律下两路应逐位接近，见 test_v3_train_batch 的位级矩阵）；
//   ② rhi_batched_vs_rhi_per_sample：DX12 臂批化（T5 C2 起走 GPU 批前向/批反向，
//      MYLIB_V3_TRAIN_BATCH_GPU 缺省开）vs DX12 臂逐样本（GPU 常驻路径）——
//      跨设备口径，容差与 test_v3_train_gpu 的 dx12_forward_parity 同源（相对 5e-2）；
//   ③ rhi_batched_matches_cpu_batched：DX12 批化（GPU 批路径）与 CPU 批化（CPU 入口）——
//      T5 C2 起为跨设备口径，容差与 ② 同源（相对 5e-2）。
//
// 每臂独立装配计划 + 确定性同源权重（init_weights 配方与 test_v3_train_gpu 一致），
// 梯度口径 = GradPolicy::accumulate 下一次批/逐样本反向后的 Parameter::grad 全量快照；
// 损失 = 各样本 step_sample 损失之和（与 Trainer 的批 loss 同口径，不除批大小）。
// 每臂独立构造 LossBridge：assigner 可能有跨调用状态，共用桥会让后跑的臂读到前臂状态。
// 无 DX12 设备时 ②③ 跳过（打印 skip 行），①恒跑。

#include "debug/test.hpp"

#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/json/frontend_json.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/multitask.h"
#include "AI/neural_network/v3/loss/loss.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/run/train_session.h"
#include "AI/neural_network/v3/train/loss_bridge.h"
#include "AI/neural_network/v3/train/train_plan.h"
#include "AI/neural_network/v3/train/trainer.h"
#include "rhi/force_register_all.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::v3;
namespace v3c = AI::neural_network::v3::compile;
namespace v3reg = AI::neural_network::v3::registry;
namespace v3frontend = AI::neural_network::v3::frontend;
namespace v3train = AI::neural_network::v3::train;
namespace v3run = AI::neural_network::v3::run;

namespace {

// 画布与类别口径与 test_v3_train_gpu 一致（64 画布把一次前向压到毫秒级）
constexpr int kImg = 64;
constexpr int kNc = 2;
constexpr int kRegMax = 16;
// 对拍批大小：4 个同形样本（批化 n>1，逐样本臂恰跑 4 次前向）
constexpr std::size_t kBatchN = 4;

// ── 容差（写进用例；相对档与 test_v3_train_gpu::dx12_forward_parity 同源）────────
// 紧容差：同设备同入口的两路（CPU 对拍、DX12 批化 vs CPU 批化）应在支持集纪律下逐位
// 接近，1e-5 留浮点头部空间。
constexpr double kTightAbs = 1e-5;
// 设备容差：DX12 逐样本（GPU 计算）vs DX12 批化（CPU 计算）为跨设备比较，单元素相对
// 5e-2（下限 1e-3 保护近零元素），全局按参考梯度尺度再放一层 5e-2。
constexpr double kDeviceRel = 5e-2;
constexpr double kDeviceFloor = 1e-3;

// ── 与生产装配同源的 train 计划（照 test_v3_train_gpu 的 build_plan 配方）────────
struct plan_bundle {
    std::unique_ptr<v3train::TrainPlan> plan;
    std::string det_value;
};

NetworkConfig make_net() {
    auto cfg_r = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    NetworkConfig net = std::move(cfg_r).value();
    net.operator_fusion = false;
    for (auto& op : net.operators) {
        if (op.type == "detect_head") {
            op.params["num_classes"] = kNc;
            break;
        }
    }
    return net;
}

bool build_plan(plan_bundle& out, std::string& err) {
    NetworkConfig net = make_net();
    OperatorConfig* head = nullptr;
    for (auto& op : net.operators) {
        if (op.type == "detect_head") {
            head = &op;
            break;
        }
    }
    if (head == nullptr) {
        err = "预设里没有 detect_head";
        return false;
    }

    v3frontend::FrontendDiagnostics diag;
    auto fr = v3frontend::lower_json_config(net, &diag);
    if (!fr.ok()) {
        err = "NetworkConfig→IR 失败: " + fr.message();
        return false;
    }
    Ir ir = std::move(fr).value().ir;

    const Node* head_node = nullptr;
    for (const auto& n : ir.nodes) {
        if (n.op_key == "detect_head") {
            head_node = &n;
            break;
        }
    }
    if (head_node == nullptr) {
        err = "IR 里没有 detect_head";
        return false;
    }
    auto out_it = head_node->outputs.find("output_00");
    if (out_it == head_node->outputs.end()) {
        err = "detect_head 无 output_00";
        return false;
    }
    out.det_value = out_it->second;

    HeadSpec spec;
    spec.kind = "det";
    spec.branch_node = head_node->name;
    spec.num_classes = kNc;
    spec.reg_max = kRegMax;
    spec.branch_depth = 1;
    spec.strides = {8, 16, 32};
    spec.outputs = {out.det_value};
    for (int c = 0; c < kNc; ++c) {
        SpeciesKpt sp;
        sp.name = "class_" + std::to_string(c);
        sp.keypoints = 0;
        sp.crop = true;
        spec.species.push_back(std::move(sp));
        spec.class_species.push_back(c);
    }
    auto spec_params = head_spec_to_params(spec);
    if (!spec_params.ok()) {
        err = "det head spec 编码失败: " + spec_params.message();
        return false;
    }
    Task det_task;
    det_task.name = "det";
    det_task.kind = "det";
    det_task.outputs = {out.det_value};
    det_task.head_spec = std::move(spec_params).value();
    det_task.loss = "det";
    ir.tasks = {det_task};
    auto applied = apply_task_head_specs(ir);
    if (!applied.ok()) {
        err = "head spec 注入失败: " + applied.message();
        return false;
    }
    for (auto& v : ir.values) {
        if (v.kind != ValueKind::input) continue;
        v.shape = {1, 3, static_cast<std::int64_t>(kImg), static_cast<std::int64_t>(kImg)};
    }

    ::AI::neural_network::ensure_built_in_registered();
    v3reg::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3c::CompileOptions copts;
    copts.variant = PlanVariant::train;
    copts.run_ir_validation = false;
    v3train::TrainOptions topts;
    topts.optimizer = "sgd";
    topts.momentum = 0.0;
    auto plan_r = v3train::compile_train(ir, reg, copts, topts);
    if (!plan_r.ok()) {
        err = "compile_train 失败: " + plan_r.message();
        return false;
    }
    out.plan = std::make_unique<v3train::TrainPlan>(std::move(plan_r).value());
    return true;
}

// 确定性权重初始化（同 test_v3_train_gpu 配方：逐算子逐参数按序号取三角函数值）
void init_weights(v3train::TrainPlan& plan) {
    for (std::size_t ni = 0; ni < plan.plan.operators.size(); ++ni) {
        auto& op = plan.plan.operators[ni];
        if (!op) continue;
        auto& params = op->parameters();
        for (std::size_t pi = 0; pi < params.size(); ++pi) {
            auto& vals = params[pi]->value().values();
            for (std::size_t i = 0; i < vals.size(); ++i) {
                const float seed = static_cast<float>(ni * 131 + pi * 17 + i);
                vals[i] = 0.05f * std::sin(seed * 0.7f) + 0.01f * std::cos(seed * 1.3f);
            }
            params[pi]->touch();
        }
    }
}

// 逐样本输入（variant 只改常数偏移，保证批内 4 个样本互不同形同值）
Tensor make_input(std::size_t variant) {
    const std::size_t n = static_cast<std::size_t>(3) * kImg * kImg;
    std::vector<float> x(n);
    const float off = 0.05f * static_cast<float>(variant);
    for (std::size_t i = 0; i < n; ++i) {
        x[i] = 0.25f * std::sin(static_cast<float>(i) * 0.017f) + off;
    }
    return Tensor({1, 3, static_cast<std::size_t>(kImg), static_cast<std::size_t>(kImg)}, x);
}

// 逐样本目标 [1,5]（class, cx, cy, w, h），类别在 0/1 间交替
Tensor make_target(std::size_t variant) {
    core::aligned_vector<float> tgt = {static_cast<float>(variant % kNc), 0.25f, 0.25f, 0.75f,
                                       0.75f};
    return Tensor({1, 5}, tgt);
}

// 环境变量 MYLIB_V3_TRAIN_BATCH 的钉住与恢复（批化=1，逐样本=0 逃生开关）
struct EnvGuard {
    std::string old_value_;
    bool had_old_ = false;
    explicit EnvGuard(const char* v) {
        const char* s = std::getenv("MYLIB_V3_TRAIN_BATCH");
        if (s != nullptr) {
            had_old_ = true;
            old_value_ = s;
        }
        _putenv_s("MYLIB_V3_TRAIN_BATCH", v);
    }
    ~EnvGuard() {
        _putenv_s("MYLIB_V3_TRAIN_BATCH", had_old_ ? old_value_.c_str() : "");
    }
};

// 单臂结果：损失和 + 全参数梯度快照（按算子序×参数序展平，名字与下标同序可核对）
struct arm_result {
    bool ok = false;
    std::string note;
    float loss = 0.0f;
    std::vector<std::pair<std::string, std::vector<float>>> grads;
    bool batched = false;
    std::uint64_t forward_calls = 0;
    std::uint64_t fwd_batch_cpu = 0;
    std::uint64_t bwd_batch_cpu = 0;
    std::uint64_t fwd_gpu = 0;
    std::uint64_t bwd_gpu = 0;
};

// 跑一臂：device 决定 CPU/RHI，batched 决定批化/逐样本节拍（env 由本函数钉住）。
// 每臂独立装配计划与 LossBridge，权重同源确定，臂间无状态泄漏。
arm_result run_arm(compute::compute_device device, bool batched) {
    arm_result out;
    plan_bundle b;
    std::string err;
    if (!build_plan(b, err)) {
        out.note = "build_plan: " + err;
        return out;
    }
    init_weights(*b.plan);

    std::size_t det_idx = 0;
    bool det_found = false;
    for (std::size_t i = 0; i < b.plan->plan.outputs.size(); ++i) {
        if (b.plan->plan.outputs[i] == b.det_value) {
            det_idx = i;
            det_found = true;
            break;
        }
    }
    if (!det_found) {
        out.note = "计划输出表不含 det 输出 " + b.det_value;
        return out;
    }

    v3train::LossBridgeConfig bcfg;
    bcfg.det_value = b.det_value;
    bcfg.img_size = kImg;
    bcfg.strides = {8, 16, 32};
    v3train::LossBridge bridge(make_net(), bcfg);
    if (!bridge.valid()) {
        out.note = "LossBridge: " + bridge.error();
        return out;
    }

    v3run::TrainSession session(*b.plan);
    if (!session.valid()) {
        out.note = "TrainSession: " + session.error();
        return out;
    }
    session.set_grad_policy(v3run::GradPolicy::accumulate);
    if (device != compute::compute_device::CPU) {
        auto dev = session.set_device(device);
        if (!dev.ok()) {
            out.note = "set_device: " + dev.message();
            return out;
        }
    }

    EnvGuard guard(batched ? "1" : "0");

    std::vector<std::vector<Tensor>> inputs;
    std::vector<Tensor> targets;
    inputs.reserve(kBatchN);
    targets.reserve(kBatchN);
    for (std::size_t s = 0; s < kBatchN; ++s) {
        inputs.push_back({make_input(s)});
        targets.push_back(make_target(s));
    }

    float loss_sum = 0.0f;
    if (batched) {
        auto fwd = session.forward_batch(inputs);
        if (!fwd.ok()) {
            out.note = "forward_batch: " + fwd.message();
            return out;
        }
        if (fwd.value().size() != kBatchN) {
            out.note = "forward_batch 输出份数与批大小不符";
            return out;
        }
        std::vector<float> dpred_parts;
        for (std::size_t s = 0; s < kBatchN; ++s) {
            const auto& outs = fwd.value()[s];
            if (det_idx >= outs.size()) {
                out.note = "批前向输出个数与计划输出表不符";
                return out;
            }
            auto step = bridge.step_sample(outs[det_idx], targets[s]);
            if (!step.ok()) {
                out.note = "step_sample: " + step.message();
                return out;
            }
            loss_sum += step.value().loss;
            dpred_parts.insert(dpred_parts.end(), step.value().dpred.begin(),
                               step.value().dpred.end());
        }
        auto inj = session.inject_dpred(b.det_value, dpred_parts);
        if (!inj.ok()) {
            out.note = "inject_dpred: " + inj.message();
            return out;
        }
        auto bwd = session.backward();
        if (!bwd.ok()) {
            out.note = "backward: " + bwd.message();
            return out;
        }
    } else {
        for (std::size_t s = 0; s < kBatchN; ++s) {
            auto fwd = session.forward(inputs[s]);
            if (!fwd.ok()) {
                out.note = "forward: " + fwd.message();
                return out;
            }
            if (det_idx >= fwd.value().size()) {
                out.note = "前向输出个数与计划输出表不符";
                return out;
            }
            auto step = bridge.step_sample(fwd.value()[det_idx], targets[s]);
            if (!step.ok()) {
                out.note = "step_sample: " + step.message();
                return out;
            }
            loss_sum += step.value().loss;
            auto inj = session.inject_dpred(b.det_value, step.value().dpred);
            if (!inj.ok()) {
                out.note = "inject_dpred: " + inj.message();
                return out;
            }
            auto bwd = session.backward();
            if (!bwd.ok()) {
                out.note = "backward: " + bwd.message();
                return out;
            }
        }
    }

    out.loss = loss_sum;
    for (std::size_t ni = 0; ni < b.plan->plan.operators.size(); ++ni) {
        auto& op = b.plan->plan.operators[ni];
        if (!op) continue;
        auto& params = op->parameters();
        for (std::size_t pi = 0; pi < params.size(); ++pi) {
            Parameter* p = params[pi];
            std::vector<float> g;
            if (p != nullptr && p->has_grad()) {
                const auto& src = p->grad();
                g.assign(src.begin(), src.end());
            } else if (p != nullptr) {
                g.assign(p->value().size(), 0.0f);
            }
            out.grads.emplace_back(std::to_string(ni) + "." + std::to_string(pi), std::move(g));
        }
    }
    out.batched = session.batch_stats().batched;
    out.forward_calls = session.forward_calls();
    out.fwd_batch_cpu = session.gpu_stats().fwd_batch_cpu_nodes;
    out.bwd_batch_cpu = session.gpu_stats().bwd_batch_cpu_nodes;
    out.fwd_gpu = session.gpu_stats().fwd_gpu_nodes;
    out.bwd_gpu = session.gpu_stats().bwd_gpu_nodes + session.gpu_stats().bwd_gpu_multi_nodes;
    out.ok = true;
    return out;
}

// 梯度比较：元素数必须一致；统计 NaN 计数、最大绝对差、最大相对差（分母下限 1e-6）
struct grad_diff {
    bool size_match = true;
    std::size_t elems = 0;
    std::size_t nan_count = 0;
    double max_abs = 0.0;
    double max_rel = 0.0;
    double ref_scale = 0.0;  // 参考梯度全局最大绝对值（设备容差的尺度基准）
};

grad_diff compare_grads(const std::vector<std::pair<std::string, std::vector<float>>>& got,
                        const std::vector<std::pair<std::string, std::vector<float>>>& ref) {
    grad_diff d;
    if (got.size() != ref.size()) {
        d.size_match = false;
        return d;
    }
    for (std::size_t k = 0; k < ref.size(); ++k) {
        if (got[k].first != ref[k].first || got[k].second.size() != ref[k].second.size()) {
            d.size_match = false;
            return d;
        }
        for (std::size_t i = 0; i < ref[k].second.size(); ++i) {
            const double a = static_cast<double>(got[k].second[i]);
            const double b = static_cast<double>(ref[k].second[i]);
            if (!std::isfinite(a)) ++d.nan_count;
            const double ad = std::fabs(a - b);
            d.max_abs = std::max(d.max_abs, ad);
            const double denom = std::max(std::fabs(b), 1e-6);
            d.max_rel = std::max(d.max_rel, ad / denom);
            d.ref_scale = std::max(d.ref_scale, std::fabs(b));
            ++d.elems;
        }
    }
    return d;
}

// DX12 设备就绪（与 test_v3_train_gpu 同口径：已初始化则复用，后端硬校验真为 directx12）
bool dx12_ready(std::string& why) {
    rhi::force_register_all();
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() && !ctx.initialize(rhi::backend_type::directx12)) {
        why = "initialize(directx12) 失败: " + ctx.last_error();
        return false;
    }
    if (!ctx.available()) {
        why = "compute_context 不可用";
        return false;
    }
    if (ctx.backend() != rhi::backend_type::directx12) {
        why = std::string("后端不是 directx12（实际 ") + compute::backend_label(ctx.backend()) + "）";
        return false;
    }
    return true;
}

void print_loss_line(const char* tag, const arm_result& a, const arm_result& b) {
    std::cout << "[" << tag << "] loss 批化=" << a.loss << " 逐样本=" << b.loss
              << " |diff|=" << std::fabs(static_cast<double>(a.loss) - static_cast<double>(b.loss))
              << std::endl;
}

}  // namespace

// ══════════════════════════════════════════════════════════════════════════════
// ① CPU 臂：批化 vs 逐样本（紧容差）
// ══════════════════════════════════════════════════════════════════════════════
DEBUG_TEST(batch_parity, cpu_batched_vs_per_sample) {
    ::AI::neural_network::ensure_built_in_registered();
    arm_result batched = run_arm(compute::compute_device::CPU, true);
    arm_result per_sample = run_arm(compute::compute_device::CPU, false);
    if (!batched.ok) {
        std::cout << "[parity] 批化臂失败: " << batched.note << std::endl;
    }
    if (!per_sample.ok) {
        std::cout << "[parity] 逐样本臂失败: " << per_sample.note << std::endl;
    }
    DEBUG_EXPECT_TRUE(batched.ok && per_sample.ok);
    if (!batched.ok || !per_sample.ok) return;

    // 节拍断言：批化臂一次前向吃整批，逐样本臂每样本一次前向
    DEBUG_EXPECT_TRUE(batched.batched);
    DEBUG_EXPECT_TRUE(!per_sample.batched);
    DEBUG_EXPECT_TRUE(batched.forward_calls == 1);
    DEBUG_EXPECT_TRUE(per_sample.forward_calls == kBatchN);

    const grad_diff d = compare_grads(batched.grads, per_sample.grads);
    print_loss_line("parity-cpu", batched, per_sample);
    std::cout << "[parity-cpu] 梯度 elems=" << d.elems << " size_match=" << d.size_match
              << " nan=" << d.nan_count << " max_abs=" << d.max_abs
              << " max_rel=" << d.max_rel << " ref_scale=" << d.ref_scale << std::endl;
    DEBUG_EXPECT_TRUE(d.size_match);
    DEBUG_EXPECT_TRUE(d.nan_count == 0);
    DEBUG_EXPECT_TRUE(std::fabs(static_cast<double>(batched.loss) -
                                static_cast<double>(per_sample.loss)) <= kTightAbs);
    DEBUG_EXPECT_TRUE(d.max_abs <= kTightAbs);
}

// ══════════════════════════════════════════════════════════════════════════════
// ② DX12 臂：批化 vs 逐样本（跨设备容差，含批化落 CPU 的记账断言）
// ══════════════════════════════════════════════════════════════════════════════
DEBUG_TEST(batch_parity, rhi_batched_vs_rhi_per_sample) {
    ::AI::neural_network::ensure_built_in_registered();
    std::string why;
    if (!dx12_ready(why)) {
        std::cout << "[parity] skip: DX12 不可用（" << why << "）" << std::endl;
        return;
    }
    arm_result batched = run_arm(compute::compute_device::RHI, true);
    arm_result per_sample = run_arm(compute::compute_device::RHI, false);
    if (!batched.ok) {
        std::cout << "[parity] RHI 批化臂失败: " << batched.note << std::endl;
    }
    if (!per_sample.ok) {
        std::cout << "[parity] RHI 逐样本臂失败: " << per_sample.note << std::endl;
    }
    DEBUG_EXPECT_TRUE(batched.ok && per_sample.ok);
    if (!batched.ok || !per_sample.ok) return;

    // 节拍断言：批化臂走批维栈化，逐样本臂每样本一次前向
    DEBUG_EXPECT_TRUE(batched.batched);
    DEBUG_EXPECT_TRUE(!per_sample.batched);
    DEBUG_EXPECT_TRUE(batched.forward_calls == 1);
    DEBUG_EXPECT_TRUE(per_sample.forward_calls == kBatchN);
    // T5（C2）：RHI 批化默认走 GPU 批前向/批反向（MYLIB_V3_TRAIN_BATCH_GPU 缺省开）⇒
    // 节点落在 GPU（fwd_gpu/bwd_gpu 计数 > 0），不再整批落 CPU（fwd/bwd_batch_cpu == 0）。
    DEBUG_EXPECT_TRUE(batched.fwd_gpu > 0);
    DEBUG_EXPECT_TRUE(batched.bwd_gpu > 0);
    DEBUG_EXPECT_TRUE(batched.fwd_batch_cpu == 0);
    DEBUG_EXPECT_TRUE(batched.bwd_batch_cpu == 0);

    const grad_diff d = compare_grads(batched.grads, per_sample.grads);
    print_loss_line("parity-rhi", batched, per_sample);
    std::cout << "[parity-rhi] 梯度 elems=" << d.elems << " size_match=" << d.size_match
              << " nan=" << d.nan_count << " max_abs=" << d.max_abs
              << " max_rel=" << d.max_rel << " ref_scale=" << d.ref_scale << std::endl;
    const double grad_tol = kDeviceRel * std::max(d.ref_scale, kDeviceFloor);
    const double loss_tol =
        kDeviceRel * std::max(std::fabs(static_cast<double>(per_sample.loss)), kDeviceFloor);
    std::cout << "[parity-rhi] 容差: grad_tol=" << grad_tol << " loss_tol=" << loss_tol
              << std::endl;
    DEBUG_EXPECT_TRUE(d.size_match);
    DEBUG_EXPECT_TRUE(d.nan_count == 0);
    DEBUG_EXPECT_TRUE(std::fabs(static_cast<double>(batched.loss) -
                                static_cast<double>(per_sample.loss)) <= loss_tol);
    DEBUG_EXPECT_TRUE(d.max_abs <= grad_tol);
}

// ══════════════════════════════════════════════════════════════════════════════
// ③ DX12 批化 vs CPU 批化（同为算子 CPU 入口，紧容差）
// ══════════════════════════════════════════════════════════════════════════════
DEBUG_TEST(batch_parity, rhi_batched_matches_cpu_batched) {
    ::AI::neural_network::ensure_built_in_registered();
    std::string why;
    if (!dx12_ready(why)) {
        std::cout << "[parity] skip: DX12 不可用（" << why << "）" << std::endl;
        return;
    }
    arm_result cpu_batched = run_arm(compute::compute_device::CPU, true);
    arm_result rhi_batched = run_arm(compute::compute_device::RHI, true);
    if (!cpu_batched.ok) {
        std::cout << "[parity] CPU 批化臂失败: " << cpu_batched.note << std::endl;
    }
    if (!rhi_batched.ok) {
        std::cout << "[parity] RHI 批化臂失败: " << rhi_batched.note << std::endl;
    }
    DEBUG_EXPECT_TRUE(cpu_batched.ok && rhi_batched.ok);
    if (!cpu_batched.ok || !rhi_batched.ok) return;

    DEBUG_EXPECT_TRUE(rhi_batched.batched);
    DEBUG_EXPECT_TRUE(rhi_batched.forward_calls == 1);
    // T5（C2）：RHI 批化默认走 GPU 批前向（节点级 GPU 计数 > 0）
    DEBUG_EXPECT_TRUE(rhi_batched.fwd_gpu > 0);

    // 口径变更（T5 C2）：RHI 批化已改走 GPU 内核（此前与 CPU 批化同为算子 CPU 入口），
    // 故容差从「同为 CPU 入口的紧容差」换为与 ② 同源的跨设备容差（相对 5e-2）。
    const grad_diff d = compare_grads(rhi_batched.grads, cpu_batched.grads);
    print_loss_line("parity-rhi-vs-cpu", rhi_batched, cpu_batched);
    std::cout << "[parity-rhi-vs-cpu] 梯度 elems=" << d.elems << " size_match=" << d.size_match
              << " nan=" << d.nan_count << " max_abs=" << d.max_abs
              << " max_rel=" << d.max_rel << " ref_scale=" << d.ref_scale << std::endl;
    const double grad_tol = kDeviceRel * std::max(d.ref_scale, kDeviceFloor);
    const double loss_tol =
        kDeviceRel * std::max(std::fabs(static_cast<double>(cpu_batched.loss)), kDeviceFloor);
    DEBUG_EXPECT_TRUE(d.size_match);
    DEBUG_EXPECT_TRUE(d.nan_count == 0);
    DEBUG_EXPECT_TRUE(std::fabs(static_cast<double>(rhi_batched.loss) -
                                static_cast<double>(cpu_batched.loss)) <= loss_tol);
    DEBUG_EXPECT_TRUE(d.max_abs <= grad_tol);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
