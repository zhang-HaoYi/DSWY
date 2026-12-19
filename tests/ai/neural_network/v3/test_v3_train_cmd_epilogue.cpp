// test_v3_train_cmd_epilogue.cpp - T5 逐样本 GPU 路径两项读回收敛的对拍用例（2026-12-19）
//
// 钉住 T5 的两项会话层优化（只改 GPU↔CPU 读回的组织方式，不改数值路径）：
//   A. 批尾合并读回（MYLIB_V3_TRAIN_GRAD_EPILOGUE，缺省 1）：反向末尾把全网 pending
//      参数梯度收集后走一次 download_from_gpu_multi_ptrs（fence 3N→3）再统一 finish；
//      关闭（0）= 改动前的逐算子 flush_param_grads_to_parameters。
//   B. 节点级命令批（MYLIB_V3_TRAIN_CMD_BATCH，缺省 1）：前向每个 GPU 节点在一次
//      begin_batch/end_batch_submit 内录完全部 dispatch，批尾合并读回该节点（复合算子
//      子树）挂起的 BN running 统计；关闭（0）= 改动前逐 dispatch 提交。
//
// 验收口径：
//   ① 开关关闭态 = 改动前行为（param_readback_batches/command_batch_submits 恒 0，
//      param_flush_calls 逐算子计数）；
//   ② 开关打开态与关闭态在同一个二进制、同一份权重/输入下 loss 与全参数梯度逐位一致
//      （只改 fence/提交分组，不改累加顺序）；
//   ③ 打开态确实走了合并读回/节点批（计数 > 0）。
// 无 DX12 设备时跳过（打印 skip 行）。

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

constexpr int kImg = 64;
constexpr int kNc = 2;
constexpr int kRegMax = 16;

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

Tensor make_input(std::size_t variant) {
    const std::size_t n = static_cast<std::size_t>(3) * kImg * kImg;
    std::vector<float> x(n);
    const float off = 0.05f * static_cast<float>(variant);
    for (std::size_t i = 0; i < n; ++i) {
        x[i] = 0.25f * std::sin(static_cast<float>(i) * 0.017f) + off;
    }
    return Tensor({1, 3, static_cast<std::size_t>(kImg), static_cast<std::size_t>(kImg)}, x);
}

Tensor make_target(std::size_t variant) {
    core::aligned_vector<float> tgt = {static_cast<float>(variant % kNc), 0.25f, 0.25f, 0.75f,
                                       0.75f};
    return Tensor({1, 5}, tgt);
}

// 任意环境变量的钉住与恢复（空串 = 删除）
struct EnvGuard {
    std::string name_;
    std::string old_value_;
    bool had_old_ = false;
    EnvGuard(const char* name, const char* value) : name_(name) {
        const char* s = std::getenv(name);
        if (s != nullptr) {
            had_old_ = true;
            old_value_ = s;
        }
        _putenv_s(name, value);
    }
    ~EnvGuard() { _putenv_s(name_.c_str(), had_old_ ? old_value_.c_str() : ""); }
};

struct arm_result {
    bool ok = false;
    std::string note;
    float loss = 0.0f;
    std::vector<std::pair<std::string, std::vector<float>>> grads;
    std::uint64_t forward_calls = 0;
    std::uint64_t param_flush_calls = 0;
    std::uint64_t param_readback_batches = 0;
    std::uint64_t command_batch_submits = 0;
};

// 逐样本臂：4 个样本顺序 forward→loss→inject→backward（GradPolicy::accumulate 累积）。
arm_result run_persample(const char* cmd_batch, const char* grad_epilogue) {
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
        out.note = "计划输出表不含 det 输出";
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
    auto dev = session.set_device(compute::compute_device::RHI);
    if (!dev.ok()) {
        out.note = "set_device: " + dev.message();
        return out;
    }
    EnvGuard g_batch("MYLIB_V3_TRAIN_CMD_BATCH", cmd_batch);
    EnvGuard g_epi("MYLIB_V3_TRAIN_GRAD_EPILOGUE", grad_epilogue);
    EnvGuard g_ps("MYLIB_V3_TRAIN_BATCH", "0");

    float loss_sum = 0.0f;
    for (std::size_t s = 0; s < 4; ++s) {
        auto fwd = session.forward({make_input(s)});
        if (!fwd.ok()) {
            out.note = "forward: " + fwd.message();
            return out;
        }
        if (det_idx >= fwd.value().size()) {
            out.note = "前向输出个数与计划输出表不符";
            return out;
        }
        auto step = bridge.step_sample(fwd.value()[det_idx], make_target(s));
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
    out.forward_calls = session.forward_calls();
    out.param_flush_calls = session.gpu_stats().param_flush_calls;
    out.param_readback_batches = session.gpu_stats().param_readback_batches;
    out.command_batch_submits = session.gpu_stats().command_batch_submits;
    out.ok = true;
    return out;
}

struct grad_diff {
    bool size_match = true;
    std::size_t elems = 0;
    std::size_t nan_count = 0;
    double max_abs = 0.0;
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
            d.max_abs = std::max(d.max_abs, std::fabs(a - b));
            ++d.elems;
        }
    }
    return d;
}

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
        why = "后端不是 directx12";
        return false;
    }
    return true;
}

void check_pair(const char* tag, const arm_result& on, const arm_result& off) {
    DEBUG_EXPECT_TRUE(on.ok && off.ok);
    if (!on.ok || !off.ok) {
        std::cout << "[" << tag << "] 臂失败 on=" << on.note << " off=" << off.note << std::endl;
        return;
    }
    const grad_diff d = compare_grads(on.grads, off.grads);
    std::cout << "[" << tag << "] loss on=" << on.loss << " off=" << off.loss
              << " |diff|=" << std::fabs(static_cast<double>(on.loss) -
                                          static_cast<double>(off.loss))
              << " grads elems=" << d.elems << " size_match=" << d.size_match
              << " nan=" << d.nan_count << " max_abs=" << d.max_abs
              << " flush_calls(on/off)=" << on.param_flush_calls << "/" << off.param_flush_calls
              << " readback_batches(on/off)=" << on.param_readback_batches << "/"
              << off.param_readback_batches
              << " cmd_batches(on/off)=" << on.command_batch_submits << "/"
              << off.command_batch_submits << std::endl;
    DEBUG_EXPECT_TRUE(d.size_match);
    DEBUG_EXPECT_TRUE(d.nan_count == 0);
    // 只改读回/提交分组，不改累加顺序 ⇒ 逐位一致（容差只用来吸收编译期重排噪声）
    DEBUG_EXPECT_TRUE(d.max_abs <= 1e-6);
    DEBUG_EXPECT_TRUE(std::fabs(static_cast<double>(on.loss) -
                                static_cast<double>(off.loss)) <= 1e-6);
}

}  // namespace

// ① 批尾合并读回 vs 逐算子 flush：梯度/loss 一致；计数可证
DEBUG_TEST(train_cmd_epilogue, grad_epilogue_matches_per_node_flush) {
    ::AI::neural_network::ensure_built_in_registered();
    std::string why;
    if (!dx12_ready(why)) {
        std::cout << "[t5] skip: DX12 不可用（" << why << "）" << std::endl;
        return;
    }
    // 关闭命令批以隔离合并读回这一项；缺省/开态 = 合并读回
    const arm_result on = run_persample("0", "1");
    const arm_result off = run_persample("0", "0");
    check_pair("t5-epilogue", on, off);
    DEBUG_EXPECT_TRUE(on.param_readback_batches > 0);
    DEBUG_EXPECT_TRUE(off.param_readback_batches == 0);
    DEBUG_EXPECT_TRUE(on.command_batch_submits == 0 && off.command_batch_submits == 0);
    // 逐算子 flush 计数口径不变：两边都是每个 dx12 前向节点一次
    DEBUG_EXPECT_TRUE(on.param_flush_calls == off.param_flush_calls);
    DEBUG_EXPECT_TRUE(on.param_flush_calls > 0);
}

// ② 节点级命令批 vs 逐 dispatch 提交：梯度/loss 一致；计数可证
DEBUG_TEST(train_cmd_epilogue, node_command_batch_matches_dispatch) {
    ::AI::neural_network::ensure_built_in_registered();
    std::string why;
    if (!dx12_ready(why)) {
        std::cout << "[t5] skip: DX12 不可用（" << why << "）" << std::endl;
        return;
    }
    // 两边都开合并读回（与缺省一致），只切命令批
    const arm_result on = run_persample("1", "1");
    const arm_result off = run_persample("0", "1");
    check_pair("t5-node-batch", on, off);
    DEBUG_EXPECT_TRUE(on.command_batch_submits > 0);
    DEBUG_EXPECT_TRUE(off.command_batch_submits == 0);
    DEBUG_EXPECT_TRUE(on.param_readback_batches > 0);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
