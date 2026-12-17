// test_train_session.cpp - T1 训练执行体 TrainSession 的验收用例
//
// 位级对拍对象：v3train::TrainRunner(ForwardMode::sequential)（T7 整步实现，零 diff）。
// 用例构造配方照抄 test_train_plan.cpp：同一 IR 编译多份 train 计划，确定性权重初始化。
//
// 用例清单：
//   ① driver 前向与 TrainRunner(sequential) 位级相同（memcmp）
//   ② 反向值梯度 + 参数梯度与 TrainRunner(sequential) 位级相同（memcmp）
//   ③ 确定性错误码：输入数不符 / 未前向就反向 / 坏 dPred / 依赖缺生产者 / 依赖成环
//   ④ 非 train 变体计划拒绝（V3TR1006）

#include "debug/test.hpp"

#include "AI/neural_network/core/cpu_dispatch.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/multitask.h"
#include "AI/neural_network/v3/loss/loss.h"
#include "AI/neural_network/v3/run/train_session.h"
#include "AI/neural_network/v3/train/train_plan.h"
#include "AI/neural_network/v3/train/train_runner.h"

#include <cmath>
#include <cstring>
#include <iostream>
#include <map>
#include <string>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::v3;
namespace v3c = AI::neural_network::v3::compile;
namespace v3reg = AI::neural_network::v3::registry;
namespace v3loss = AI::neural_network::v3::loss;
namespace v3train = AI::neural_network::v3::train;
namespace v3run = AI::neural_network::v3::run;

namespace {

constexpr int kAnchors = 4;
constexpr int kNc = 4;
constexpr int kRegMax = 16;
constexpr int kKpt = 27;
constexpr int kMaxK = 3;
constexpr int kDetCh = kNc + 4 * kRegMax;  // 68

ParamValue I(std::int64_t v) { return v; }

v3reg::Registry make_reg() {
    v3reg::Registry reg;
    v3c::ensure_builtin_registered(reg);
    return reg;
}

Params kpt_head_params(const std::string& branch) {
    HeadSpec spec;
    spec.kind = "kpt";
    spec.branch_node = branch;
    spec.num_classes = kNc;
    spec.reg_max = kRegMax;
    spec.strides = {8, 16, 32};
    spec.species = {{"asparagus", 0, true},
                    {"grass_a", kMaxK, false},
                    {"grass_b", kMaxK, false},
                    {"grass_c", kMaxK, false}};
    spec.class_species = {0, 1, 2, 3};
    spec.embed_dim = 0;
    spec.outputs = {"v_kpt"};
    auto p = head_spec_to_params(spec);
    return p.ok() ? p.value() : Params{};
}

Params det_head_params(const std::string& branch) {
    HeadSpec spec;
    spec.kind = "det";
    spec.branch_node = branch;
    spec.num_classes = kNc;
    spec.reg_max = kRegMax;
    spec.strides = {8, 16, 32};
    spec.species = {{"asparagus", 0, true},
                    {"grass_a", kMaxK, false},
                    {"grass_b", kMaxK, false},
                    {"grass_c", kMaxK, false}};
    spec.class_species = {0, 1, 2, 3};
    spec.outputs = {"v_det"};
    auto p = head_spec_to_params(spec);
    return p.ok() ? p.value() : Params{};
}

Ir make_ir() {
    Ir ir;
    ir.name = "t1_synth";
    auto val = [](const std::string& n, const std::string& prod,
                  std::vector<std::int64_t> shape) {
        Value v;
        v.name = n;
        v.kind = prod.empty() ? ValueKind::input : ValueKind::activation;
        v.dtype = DType::f32;
        v.shape = std::move(shape);
        v.layout = Layout::nchw;
        v.producer = prod;
        return v;
    };
    ir.values.push_back(val("x", "", {kAnchors, 4}));
    ir.values.push_back(val("v_trunk", "trunk", {kAnchors, 8}));
    ir.values.push_back(val("v_act", "act", {kAnchors, 8}));
    ir.values.push_back(val("v_det", "head_det", {kAnchors, kDetCh}));
    ir.values.push_back(val("v_kpt", "head_kpt", {kAnchors, kKpt}));

    auto node = [](const std::string& name, const std::string& op, const std::string& in,
                   const std::string& out, std::int64_t in_f, std::int64_t out_f) {
        Node n;
        n.name = name;
        n.op_key = op;
        n.inputs = {{"input_00", in}};
        n.outputs = {{"output_00", out}};
        if (in_f > 0) n.params = {{"in_features", I(in_f)}, {"out_features", I(out_f)}};
        return n;
    };
    ir.nodes.push_back(node("trunk", "dense", "x", "v_trunk", 4, 8));
    ir.nodes.push_back(node("act", "silu", "v_trunk", "v_act", 0, 0));
    ir.nodes.push_back(node("head_det", "dense", "v_act", "v_det", 8, kDetCh));
    ir.nodes.push_back(node("head_kpt", "dense", "v_act", "v_kpt", 8, kKpt));
    ir.outputs = {"v_det", "v_kpt"};

    Task det;
    det.name = "det";
    det.kind = "det";
    det.outputs = {"v_det"};
    det.head_spec = det_head_params("head_det");
    det.loss = "det";
    Task kpt;
    kpt.name = "kpt";
    kpt.kind = "kpt";
    kpt.outputs = {"v_kpt"};
    kpt.head_spec = kpt_head_params("head_kpt");
    kpt.loss = "kpt";
    ir.tasks = {det, kpt};
    ir.rebuild_connectivity();
    return ir;
}

v3c::CompileOptions base_opts() {
    v3c::CompileOptions o;
    o.thread_budget = 4;
    o.run_ir_validation = false;
    return o;
}

v3train::TrainOptions train_opts() {
    v3train::TrainOptions t;
    t.optimizer = "sgd";
    t.lr = 0.01;
    t.momentum = 0.0;
    t.weight_decay = 0.0;
    return t;
}

// 与 test_train_plan.cpp 完全同一份确定性权重初始化（对拍前提）
void init_weights(ExecPlan& plan) {
    for (std::size_t ni = 0; ni < plan.operators.size(); ++ni) {
        auto& op = plan.operators[ni];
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

Tensor make_input() {
    std::vector<float> x(static_cast<std::size_t>(kAnchors) * 4);
    for (std::size_t i = 0; i < x.size(); ++i) {
        x[i] = 0.3f * std::sin(static_cast<float>(i) * 0.9f);
    }
    return Tensor({kAnchors, 4}, x);
}

v3loss::DetTarget make_det_target() {
    v3loss::DetTarget t;
    t.anchors = kAnchors;
    t.nc = kNc;
    t.reg_max = kRegMax;
    t.obj = {1.f, 1.f, 0.f, 1.f};
    t.cls.assign(static_cast<std::size_t>(kAnchors) * kNc, 0.f);
    t.cls[0 * kNc + 1] = 1.f;
    t.cls[1 * kNc + 0] = 1.f;
    t.cls[3 * kNc + 2] = 1.f;
    t.dist = {0.5f, 0.3f, 0.4f, 0.6f, 1.0f, 1.0f, 2.0f, 2.0f,
              0.f,  0.f,  0.f,  0.f,  0.2f, 0.7f, 0.5f, 0.9f};
    t.dfl.assign(static_cast<std::size_t>(kAnchors) * 4 * kRegMax, 0.f);
    const int centers[4][4] = {{2, 1, 2, 3}, {4, 4, 8, 8}, {0, 0, 0, 0}, {1, 3, 2, 4}};
    const int pos[4] = {1, 1, 0, 1};
    for (int a = 0; a < kAnchors; ++a) {
        if (!pos[a]) continue;
        for (int s = 0; s < 4; ++s) {
            const int c = centers[a][s];
            double sum = 0.0;
            for (int b = 0; b < kRegMax; ++b) {
                const double w = std::max(0.0, 1.0 - std::fabs(static_cast<double>(b - c)));
                t.dfl[(static_cast<std::size_t>(a) * 4 + s) * kRegMax + b] =
                    static_cast<float>(w);
                sum += w;
            }
            for (int b = 0; b < kRegMax; ++b) {
                auto& q = t.dfl[(static_cast<std::size_t>(a) * 4 + s) * kRegMax + b];
                q = static_cast<float>(q / (sum > 0.0 ? sum : 1.0));
            }
        }
    }
    return t;
}

v3loss::KptTarget make_kpt_target() {
    v3loss::KptTarget t;
    t.anchors = kAnchors;
    t.max_k = kMaxK;
    t.cls = {1.f, 0.f, 0.f, 2.f};
    t.has = {1.f, 1.f, 0.f, 0.f};
    t.xy.assign(static_cast<std::size_t>(kAnchors) * 2 * kMaxK, 0.f);
    const float pts[kAnchors][2 * kMaxK] = {
        {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f},
        {0.9f, 0.9f, 0.8f, 0.8f, 0.7f, 0.7f},
        {0.f, 0.f, 0.f, 0.f, 0.f, 0.f},
        {0.f, 0.f, 0.f, 0.f, 0.f, 0.f}};
    for (int a = 0; a < kAnchors; ++a) {
        for (int i = 0; i < 2 * kMaxK; ++i) {
            t.xy[static_cast<std::size_t>(a) * 2 * kMaxK + i] = pts[a][i];
        }
    }
    t.vis.assign(static_cast<std::size_t>(kAnchors) * kMaxK, 0.f);
    const float vis0[kMaxK] = {1.f, 1.f, 0.f};
    for (int j = 0; j < kMaxK; ++j) t.vis[0 * kMaxK + j] = vis0[j];
    return t;
}

v3train::TrainInputs make_inputs() {
    v3train::TrainInputs in;
    in.inputs = {make_input()};
    in.det = make_det_target();
    in.kpt = make_kpt_target();
    return in;
}

std::size_t bit_diff(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return std::max(a.size(), b.size());
    std::size_t d = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::memcmp(&a[i], &b[i], sizeof(float)) != 0) ++d;
    }
    return d;
}

std::vector<float> tensor_values(const Tensor& t) {
    return std::vector<float>(t.values().begin(), t.values().end());
}

std::size_t forward_diff(const std::vector<Tensor>& a, const std::vector<Tensor>& b) {
    if (a.size() != b.size()) return std::max(a.size(), b.size()) + 1;
    std::size_t d = 0;
    for (std::size_t i = 0; i < a.size(); ++i) d += bit_diff(tensor_values(a[i]), tensor_values(b[i]));
    return d;
}

std::size_t grad_bits_diff(const std::vector<std::pair<std::string, std::vector<float>>>& a,
                           const std::vector<std::pair<std::string, std::vector<float>>>& b) {
    if (a.size() != b.size()) return 1;
    std::size_t d = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].first != b[i].first) ++d;
        d += bit_diff(a[i].second, b[i].second);
    }
    return d;
}

std::size_t value_grad_diff(const std::map<std::string, std::vector<float>>& a,
                            const std::map<std::string, std::vector<float>>& b) {
    std::size_t d = 0;
    if (a.size() != b.size()) ++d;
    for (const auto& [name, g] : a) {
        auto o = b.find(name);
        if (o == b.end()) {
            ++d;
            continue;
        }
        d += bit_diff(g, o->second);
    }
    return d;
}

// 生产某 value 的节点下标（-1 = 不存在）
int producer_index_of(const ExecPlan& plan, const std::string& value) {
    for (std::size_t i = 0; i < plan.nodes.size(); ++i) {
        for (const auto& kv : plan.nodes[i].outputs) {
            if (kv.second == value) return static_cast<int>(i);
        }
    }
    return -1;
}

}  // namespace

class train_session_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { ensure_built_in_registered(); }
};

// ── ⓪ T8-7：直连 TrainSession 的调用方也要使能 CPUDispatch 运行时自动分派 ──
DEBUG_TEST_F(train_session_fixture, initializes_cpu_dispatch_for_v3_training) {
    auto reg = make_reg();
    const Ir ir = make_ir();
    auto trn = v3train::compile_train(ir, reg, base_opts(), train_opts());
    DEBUG_ASSERT_TRUE(trn.ok());
    if (!trn.ok()) return;
    auto& tp = trn.value();
    init_weights(tp.plan);
    const core::CPUDispatch& pre = core::CPUDispatch::instance();
    const bool was_initialized = pre.is_initialized();
    v3run::TrainSession ses(tp);
    DEBUG_ASSERT_TRUE(ses.valid());
    const core::CPUDispatch& cpu = core::CPUDispatch::instance();
    DEBUG_EXPECT_TRUE(cpu.is_initialized());
    core::GemmImpl expected = core::GemmImpl::NAIVE;
    if (cpu.has_avx512()) {
        expected = core::GemmImpl::AVX512;
    } else if (cpu.has_avx2() && cpu.has_fma()) {
        expected = core::GemmImpl::AVX2;
    } else if (cpu.has_sse2()) {
        expected = core::GemmImpl::SSE;
    }
    DEBUG_EXPECT_EQ(static_cast<int>(cpu.best_gemm_impl()), static_cast<int>(expected));
    std::cout << "[session] t8-7 cpudispatch initialized=" << (was_initialized ? 1 : 0)
              << "->" << (cpu.is_initialized() ? 1 : 0)
              << " impl=" << core::gemm_impl_to_string(cpu.best_gemm_impl()) << std::endl;
}

// ── ① driver 前向与 TrainRunner(sequential) 位级相同 ───────────────────────
DEBUG_TEST_F(train_session_fixture, driver_forward_matches_runner) {
    auto reg = make_reg();
    const Ir ir = make_ir();
    auto trnA = v3train::compile_train(ir, reg, base_opts(), train_opts());
    auto trnB = v3train::compile_train(ir, reg, base_opts(), train_opts());
    DEBUG_ASSERT_TRUE(trnA.ok() && trnB.ok());
    if (!trnA.ok() || !trnB.ok()) return;
    auto& tpA = trnA.value();
    auto& tpB = trnB.value();
    init_weights(tpA.plan);
    init_weights(tpB.plan);

    v3train::TrainRunner ref(tpA, v3train::ForwardMode::sequential);
    v3run::TrainSession ses(tpB);
    DEBUG_ASSERT_TRUE(ref.valid() && ses.valid());
    if (!ref.valid() || !ses.valid()) {
        std::cout << "[session] 构造失败 ref=" << ref.error() << " ses=" << ses.error()
                  << std::endl;
        return;
    }
    const std::vector<Tensor> inputs{make_input()};
    auto fRef = ref.forward(inputs);
    auto fSes = ses.forward(inputs);
    DEBUG_ASSERT_TRUE(fRef.ok() && fSes.ok());
    if (!fRef.ok() || !fSes.ok()) return;
    const std::size_t fdiff = forward_diff(fRef.value(), fSes.value());
    DEBUG_EXPECT_TRUE(fdiff == 0);
    std::cout << "[session] driver forward vs TrainRunner(sequential) bit-diff=" << fdiff
              << " outputs=" << fRef.value().size() << std::endl;
}

// ── ② 反向值梯度 + 参数梯度与 TrainRunner(sequential) 位级相同 ──────────────
DEBUG_TEST_F(train_session_fixture, backward_grads_match_runner) {
    auto reg = make_reg();
    const Ir ir = make_ir();
    auto trnA = v3train::compile_train(ir, reg, base_opts(), train_opts());
    auto trnB = v3train::compile_train(ir, reg, base_opts(), train_opts());
    DEBUG_ASSERT_TRUE(trnA.ok() && trnB.ok());
    if (!trnA.ok() || !trnB.ok()) return;
    auto& tpA = trnA.value();
    auto& tpB = trnB.value();
    init_weights(tpA.plan);
    init_weights(tpB.plan);

    v3train::TrainRunner ref(tpA, v3train::ForwardMode::sequential);
    v3run::TrainSession ses(tpB);
    DEBUG_ASSERT_TRUE(ref.valid() && ses.valid());
    if (!ref.valid() || !ses.valid()) return;

    const auto in = make_inputs();
    auto stepRef = ref.step(in);
    DEBUG_ASSERT_TRUE(stepRef.ok());
    if (!stepRef.ok()) {
        std::cout << "[session] 参照 step 失败: " << stepRef.message() << std::endl;
        return;
    }
    auto fSes = ses.forward(in.inputs);
    DEBUG_ASSERT_TRUE(fSes.ok());
    if (!fSes.ok()) return;
    for (const auto& [name, g] : stepRef.value().d_outputs) {
        auto r = ses.inject_dpred(name, g);
        DEBUG_ASSERT_TRUE(r.ok());
        if (!r.ok()) {
            std::cout << "[session] 注入 " << name << " 失败: " << r.message() << std::endl;
            return;
        }
    }
    auto bw = ses.backward();
    DEBUG_ASSERT_TRUE(bw.ok());
    if (!bw.ok()) {
        std::cout << "[session] backward 失败: " << bw.message() << std::endl;
        return;
    }

    const std::size_t pdiff =
        grad_bits_diff(ref.param_grad_snapshot(), ses.param_grad_snapshot());
    DEBUG_EXPECT_TRUE(pdiff == 0);
    const std::size_t vdiff = value_grad_diff(ref.value_grads(), ses.value_grads());
    DEBUG_EXPECT_TRUE(vdiff == 0);
    DEBUG_EXPECT_TRUE(ses.value_grads().size() == ref.value_grads().size());
    std::cout << "[session] backward vs TrainRunner(sequential) param_grad bit-diff=" << pdiff
              << " value_grad bit-diff=" << vdiff
              << " params=" << ses.parameters().size() << std::endl;
}

// ── ③ 确定性错误码：输入数 / 未前向就反向 / 坏 dPred / 依赖缺生产者 / 成环 ───
DEBUG_TEST_F(train_session_fixture, error_codes_deterministic) {
    auto reg = make_reg();
    const Ir ir = make_ir();
    auto trn = v3train::compile_train(ir, reg, base_opts(), train_opts());
    DEBUG_ASSERT_TRUE(trn.ok());
    if (!trn.ok()) return;
    auto& tp = trn.value();
    init_weights(tp.plan);

    v3run::TrainSession ses(tp);
    DEBUG_ASSERT_TRUE(ses.valid());
    if (!ses.valid()) return;

    // 输入数不符
    auto r1 = ses.forward({});
    DEBUG_EXPECT_TRUE(!r1.ok());
    if (!r1.ok()) {
        DEBUG_EXPECT_TRUE(r1.message().find("V3TR1009") != std::string::npos);
        std::cout << "[session] 输入数不符 ⇒ " << r1.message() << std::endl;
    }
    // 未前向就反向
    auto r2 = ses.backward();
    DEBUG_EXPECT_TRUE(!r2.ok() && r2.message().find("V3TR1013") != std::string::npos);
    // 未前向就注入
    auto r3 = ses.inject_dpred("v_det", std::vector<float>(1, 0.0f));
    DEBUG_EXPECT_TRUE(!r3.ok() && r3.message().find("V3TR1013") != std::string::npos);

    // 坏 dPred：不存在的 value
    auto fw = ses.forward({make_input()});
    DEBUG_ASSERT_TRUE(fw.ok());
    if (!fw.ok()) return;
    auto r4 = ses.inject_dpred("no_such_value", std::vector<float>(1, 0.0f));
    DEBUG_EXPECT_TRUE(!r4.ok());
    if (!r4.ok()) {
        DEBUG_EXPECT_TRUE(r4.message().find("V3TR1014") != std::string::npos);
        std::cout << "[session] 坏 dPred ⇒ " << r4.message() << std::endl;
    }
    // 正常反向一次，再反向一次 ⇒ 必须拒绝（一次 forward 一次 backward）
    DEBUG_EXPECT_TRUE(
        ses.inject_dpred("v_det", std::vector<float>(kAnchors * kDetCh, 0.0f)).ok());
    auto bw1 = ses.backward();
    DEBUG_ASSERT_TRUE(bw1.ok());
    if (!bw1.ok()) {
        std::cout << "[session] backward 失败: " << bw1.message() << std::endl;
        return;
    }
    auto bw2 = ses.backward();
    DEBUG_EXPECT_TRUE(!bw2.ok() && bw2.message().find("V3TR1013") != std::string::npos);

    // 依赖缺生产者：把生产 v_trunk 的节点的输入改成不存在的 value
    const int trunk_node = producer_index_of(tp.plan, "v_trunk");
    DEBUG_EXPECT_TRUE(trunk_node >= 0);
    if (trunk_node >= 0) {
        v3train::TrainPlan bad = tp;
        for (auto& kv : bad.plan.nodes[static_cast<std::size_t>(trunk_node)].inputs) {
            kv.second = "no_such_value";
        }
        v3run::TrainSession sbad(bad);
        DEBUG_EXPECT_TRUE(!sbad.valid());
        if (!sbad.valid()) {
            DEBUG_EXPECT_TRUE(sbad.error().find("V3TR1011") != std::string::npos);
            std::cout << "[session] 依赖缺生产者 ⇒ " << sbad.error() << std::endl;
        }
    }

    // 依赖成环：生产 v_trunk 的节点改吃 v_act，生产 v_act 的节点改吃 v_trunk
    const int act_node = producer_index_of(tp.plan, "v_act");
    DEBUG_EXPECT_TRUE(act_node >= 0);
    if (trunk_node >= 0 && act_node >= 0) {
        v3train::TrainPlan cyc = tp;
        for (auto& kv : cyc.plan.nodes[static_cast<std::size_t>(trunk_node)].inputs) {
            kv.second = "v_act";
        }
        for (auto& kv : cyc.plan.nodes[static_cast<std::size_t>(act_node)].inputs) {
            kv.second = "v_trunk";
        }
        v3run::TrainSession scyc(cyc);
        DEBUG_EXPECT_TRUE(!scyc.valid());
        if (!scyc.valid()) {
            DEBUG_EXPECT_TRUE(scyc.error().find("V3TR1012") != std::string::npos);
            std::cout << "[session] 依赖成环 ⇒ " << scyc.error() << std::endl;
        }
    }
}

// ── ④ 非 train 变体计划拒绝（V3TR1006；与 V3R1006 各自独立）────────────────
DEBUG_TEST_F(train_session_fixture, rejects_infer_variant) {
    auto reg = make_reg();
    const Ir ir = make_ir();
    auto infer = v3c::compile(ir, reg, base_opts());
    DEBUG_ASSERT_TRUE(infer.ok());
    if (!infer.ok()) return;
    v3train::TrainPlan fake;
    fake.plan = infer.value();
    fake.forward_node_count = infer.value().nodes.size();
    v3run::TrainSession ses(fake);
    DEBUG_EXPECT_TRUE(!ses.valid());
    if (!ses.valid()) {
        DEBUG_EXPECT_TRUE(ses.error().find("V3TR1006") != std::string::npos);
        std::cout << "[session] infer 变体 ⇒ " << ses.error() << std::endl;
    }
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
