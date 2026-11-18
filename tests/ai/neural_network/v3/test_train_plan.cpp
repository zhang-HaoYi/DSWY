// test_train_plan.cpp - T7 训练计划 + 多输出损失编排 + 类条件 mask + CPU 收敛（全门一文件）
//
// 覆盖方案 §6 T7 质量门：
//   ① 同一 IR 产 infer/train 两份 plan，plan_hash 可区分；IR 序列化无 mode/fusion 字段
//   ② 反向由 plan 驱动：解释器口径（顺序前向）与执行器口径（节点级并行前向）各跑一遍，
//      梯度逐字节一致（差异计数打印；memcmp 口径）
//   ③ 多输出 loss：det cls/box/dfl + kpt 类条件 + 加权和；dPerOutput 分路回写形状正确
//   ④ 类条件 mask：nc=4 真 schema（0 asparagus 作物 / 1..3 grass_a/b/c 各 1 个 slot、
//      KPT_SHAPE=(3,3)、vis∈{0,1}）下作物实例与无标注实例的关键点梯度 == 0（数值断言）
//   ⑤ 合成数据 loss 单调下降 + 固定种子可复现 + 断点续训（位精确）
//   ⑥ 训练出的权重回载推理计划，输出与训练前不同（链路闭环）
//
// 合成图（A=4 anchors，nc=4，reg_max=16，kpt_channels=27）：
//   x{4,4} → trunk(dense 4→8) → act(silu) → head_det(dense 8→68) = v_det{4,68}
//                                          └→ head_kpt(dense 8→27) = v_kpt{4,27}
// 说明：分支节点是 dense 替身（真实的 detect_head/conv2d 分支几何属 T5 面），故本用例
// 关闭 IR 校验；用例前半段**显式断言**该 IR 在校验开启时被 V3T1005 拒绝（没有偷偷绕过
// 生产校验），损失布局/mask/梯度口径仍来自真实 task head spec（nc=4 草种表）。

#include "debug/test.hpp"

#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/operator_registry.h"

#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/multitask.h"
#include "AI/neural_network/v3/ir/serialize.h"
#include "AI/neural_network/v3/loss/loss.h"
#include "AI/neural_network/v3/run/interpreter.h"
#include "AI/neural_network/v3/train/train_plan.h"
#include "AI/neural_network/v3/train/train_runner.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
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

namespace {

constexpr int kAnchors = 4;
constexpr int kNc = 4;        // asparagus(作物) + grass_a/b/c
constexpr int kRegMax = 16;
constexpr int kKpt = 27;      // 3 个杂草类 × (3 点 × (x,y,vis)) = 27
constexpr int kMaxK = 3;      // KPT_SHAPE = (3,3)
constexpr int kDetCh = kNc + 4 * kRegMax;  // 68

ParamValue I(std::int64_t v) { return v; }
ParamValue S(std::string v) { return std::move(v); }

v3reg::Registry make_reg() {
    v3reg::Registry reg;
    v3c::ensure_builtin_registered(reg);
    return reg;
}

// 真实草种表：0 asparagus（crop，无关键点）/ 1/2/3 grass_a/b/c（K=3，各占 1 个 slot）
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
    ir.name = "t7_synth";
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

    auto node = [](const std::string& name, const std::string& op,
                   const std::string& in, const std::string& out,
                   std::int64_t in_f, std::int64_t out_f) {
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

v3c::CompileOptions base_opts(bool validate) {
    v3c::CompileOptions o;
    o.thread_budget = 4;
    o.run_ir_validation = validate;
    return o;
}

v3train::TrainOptions train_opts() {
    v3train::TrainOptions t;
    t.optimizer = "sgd";
    t.lr = 0.01;  // 全批确定性 SGD：小步长 ⇒ 平滑损失上单调下降
    t.momentum = 0.0;
    t.weight_decay = 0.0;
    return t;
}

// 确定性权重初始化（固定种子口径：按节点下标 + 元素下标生成，不用随机引擎）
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
    t.cls[0 * kNc + 1] = 1.f;  // anchor0 → grass_a
    t.cls[1 * kNc + 0] = 1.f;  // anchor1 → asparagus（作物）
    t.cls[3 * kNc + 2] = 1.f;  // anchor3 → grass_b
    t.dist = {0.5f, 0.3f, 0.4f, 0.6f,
              1.0f, 1.0f, 2.0f, 2.0f,
              0.f,  0.f,  0.f,  0.f,
              0.2f, 0.7f, 0.5f, 0.9f};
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
    t.has = {1.f, 1.f, 0.f, 0.f};  // anchor3 是 weed_b 实例但无关键点标注
    t.xy.assign(static_cast<std::size_t>(kAnchors) * 2 * kMaxK, 0.f);
    const float pts[kAnchors][2 * kMaxK] = {
        {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f},
        {0.9f, 0.9f, 0.8f, 0.8f, 0.7f, 0.7f},  // 作物实例：结构性忽略
        {0.f, 0.f, 0.f, 0.f, 0.f, 0.f},
        {0.f, 0.f, 0.f, 0.f, 0.f, 0.f}};
    for (int a = 0; a < kAnchors; ++a) {
        for (int i = 0; i < 2 * kMaxK; ++i) {
            t.xy[static_cast<std::size_t>(a) * 2 * kMaxK + i] = pts[a][i];
        }
    }
    t.vis.assign(static_cast<std::size_t>(kAnchors) * kMaxK, 0.f);
    // anchor0（grass_a）：第 3 个关键点不可见 ⇒ 其 (x,y) 梯度必须为 0
    const float vis0[kMaxK] = {1.f, 1.f, 0.f};
    for (int j = 0; j < kMaxK; ++j) {
        t.vis[0 * kMaxK + j] = vis0[j];
    }
    return t;
}

v3train::TrainInputs make_inputs() {
    v3train::TrainInputs in;
    in.inputs = {make_input()};
    in.det = make_det_target();
    in.kpt = make_kpt_target();
    return in;
}

// 权重搬运：train 计划前向节点 → 推理计划同名节点（「权重回载推理」）
void copy_weights(const ExecPlan& src, ExecPlan& dst) {
    std::map<std::string, std::size_t> idx;
    for (std::size_t i = 0; i < src.nodes.size(); ++i) idx[src.nodes[i].name] = i;
    for (std::size_t i = 0; i < dst.nodes.size(); ++i) {
        auto it = idx.find(dst.nodes[i].name);
        if (it == idx.end()) continue;
        if (!src.operators[it->second] || !dst.operators[i]) continue;
        auto& sp = src.operators[it->second]->parameters();
        auto& dp = dst.operators[i]->parameters();
        if (sp.size() != dp.size()) continue;
        for (std::size_t j = 0; j < sp.size(); ++j) {
            dp[j]->value().values() = sp[j]->value().values();
            dp[j]->touch();
        }
    }
}

std::size_t bit_diff(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return std::max(a.size(), b.size());
    std::size_t d = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::memcmp(&a[i], &b[i], sizeof(float)) != 0) ++d;
    }
    return d;
}

std::size_t grad_bits_diff(
    const std::vector<std::pair<std::string, std::vector<float>>>& a,
    const std::vector<std::pair<std::string, std::vector<float>>>& b) {
    if (a.size() != b.size()) return 1;
    std::size_t d = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].first != b[i].first) ++d;
        d += bit_diff(a[i].second, b[i].second);
    }
    return d;
}

}  // namespace

class train_plan_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { ensure_built_in_registered(); }
};

// ── ① infer/train 两份 plan：hash 可区分；IR 无 mode/fusion；前向节点复用 ────
DEBUG_TEST_F(train_plan_fixture, two_plans_and_ir_no_mode) {
    auto reg = make_reg();
    const Ir ir = make_ir();

    // 生产校验没有绕过：替身分支节点在校验开启时被 V3T1005 拒绝
    auto bad = v3c::compile(ir, reg, base_opts(/*validate=*/true));
    DEBUG_EXPECT_TRUE(!bad.ok());
    if (!bad.ok()) {
        DEBUG_EXPECT_TRUE(bad.message().find("bad_head_spec") != std::string::npos);
        std::cout << "[plan] 校验开启时按预期拒绝（IR 校验失败 + bad_head_spec）: "
                  << bad.message().substr(0, 60) << std::endl;
    }

    auto inf = v3c::compile(ir, reg, base_opts(false));
    DEBUG_ASSERT_TRUE(inf.ok());
    if (!inf.ok()) {
        std::cout << "[plan] infer compile 失败: " << inf.message() << std::endl;
        return;
    }
    auto trn = v3train::compile_train(ir, reg, base_opts(false), train_opts());
    DEBUG_ASSERT_TRUE(trn.ok());
    if (!trn.ok()) {
        std::cout << "[plan] train compile 失败: " << trn.message() << std::endl;
        return;
    }
    const ExecPlan& pi = inf.value();
    const v3train::TrainPlan& tp = trn.value();

    // 两份计划 hash 可区分（variant + 损失节点 + 梯度槽）
    DEBUG_EXPECT_TRUE(pi.plan_hash() != tp.plan_hash());
    DEBUG_EXPECT_TRUE(pi.variant == PlanVariant::infer);
    DEBUG_EXPECT_TRUE(tp.plan.variant == PlanVariant::train);
    DEBUG_EXPECT_TRUE(pi.backward_order.empty());
    DEBUG_EXPECT_TRUE(!tp.plan.backward_order.empty());

    // 前向节点复用：train 计划前向段与推理计划逐节点同名同算子同端口
    DEBUG_EXPECT_TRUE(tp.forward_node_count == pi.nodes.size());
    for (std::size_t i = 0; i < tp.forward_node_count && i < pi.nodes.size(); ++i) {
        DEBUG_EXPECT_TRUE(tp.plan.nodes[i].name == pi.nodes[i].name);
        DEBUG_EXPECT_TRUE(tp.plan.nodes[i].op_key == pi.nodes[i].op_key);
        DEBUG_EXPECT_TRUE(tp.plan.nodes[i].inputs == pi.nodes[i].inputs);
        DEBUG_EXPECT_TRUE(tp.plan.nodes[i].outputs == pi.nodes[i].outputs);
        DEBUG_EXPECT_TRUE(tp.plan.nodes[i].weight_axis_perm ==
                          pi.nodes[i].weight_axis_perm);
    }

    // 损失节点：每任务一个；反向序由 plan 生成（= 贡献子图逆序）
    DEBUG_EXPECT_TRUE(tp.losses.size() == 2);
    DEBUG_EXPECT_TRUE(tp.plan.nodes.size() == tp.forward_node_count + 2);
    DEBUG_EXPECT_TRUE(tp.plan.backward_order.size() == tp.forward_node_count);
    DEBUG_EXPECT_TRUE(tp.plan.backward_order.front() == "head_kpt");
    DEBUG_EXPECT_TRUE(tp.plan.backward_order.back() == "trunk");

    // 梯度缓冲来自内存计划（"grad/<value>" 槽 + 字节数）
    DEBUG_EXPECT_TRUE(!tp.grad_buffers.empty());
    bool has_det_grad = false, has_kpt_grad = false;
    for (const auto& gb : tp.grad_buffers) {
        if (gb.value == "grad/v_det") {
            has_det_grad = true;
            DEBUG_EXPECT_TRUE(gb.bytes == kAnchors * kDetCh * 4);
        }
        if (gb.value == "grad/v_kpt") {
            has_kpt_grad = true;
            DEBUG_EXPECT_TRUE(gb.bytes == kAnchors * kKpt * 4);
        }
    }
    DEBUG_EXPECT_TRUE(has_det_grad && has_kpt_grad);

    // 编译可复现：同 IR 再编译 ⇒ 两份计划 hash 均一致
    auto trn2 = v3train::compile_train(ir, reg, base_opts(false), train_opts());
    DEBUG_ASSERT_TRUE(trn2.ok());
    if (trn2.ok()) {
        DEBUG_EXPECT_TRUE(trn2.value().plan_hash() == tp.plan_hash());
    }

    // C11：IR 序列化中没有图级模式字段
    auto text = dump_json(ir);
    DEBUG_ASSERT_TRUE(text.ok());
    if (text.ok()) {
        const char* forbidden[] = {"\"mode\"", "\"fusion\"", "\"operator_fusion\"",
                                   "\"variant\"", "\"train\"", "\"infer\""};
        for (const char* f : forbidden) {
            DEBUG_EXPECT_TRUE(text.value().find(f) == std::string::npos);
        }
        std::cout << "[plan] IR 序列化长度=" << text.value().size()
                  << "（mode/fusion/variant/train/infer 均无命中）" << std::endl;
        // 取证：T7 合成 IR 序列化落盘（供质量轮独立 grep 复现；仅当设置 T7_IR_DUMP 时写，
        // 常规运行不产生文件、stdout 不变）
        if (const char* dumpPath = std::getenv("T7_IR_DUMP")) {
            std::ofstream f(dumpPath, std::ios::binary);
            f << text.value();
            if (f.good()) {
                std::cout << "[plan] IR dump 已落盘: " << dumpPath << "（"
                          << text.value().size() << " 字节）" << std::endl;
            }
        }
    }
    // 变体只出现在 plan 侧
    DEBUG_EXPECT_TRUE(tp.plan.canonical_json().find("\"variant\":\"train\"") !=
                      std::string::npos);
    DEBUG_EXPECT_TRUE(pi.canonical_json().find("\"variant\":\"infer\"") !=
                      std::string::npos);

    std::cout << "[plan] infer_hash=" << pi.plan_hash()
              << " train_hash=" << tp.plan_hash()
              << " backward=" << tp.plan.backward_order.size()
              << " grad_slots=" << tp.grad_buffers.size() << std::endl;
}

// ── ②③ 损失编排：det cls/box/dfl + kpt 类条件 + 加权和 + dPerOutput 分路 ─────
DEBUG_TEST_F(train_plan_fixture, loss_orchestration_and_mask_shape) {
    auto reg = make_reg();
    const Ir ir = make_ir();
    auto trn = v3train::compile_train(ir, reg, base_opts(false), train_opts());
    DEBUG_ASSERT_TRUE(trn.ok());
    if (!trn.ok()) return;
    const v3train::TrainPlan& tp = trn.value();

    // mask 形状与 T5 HeadLayout 同源同形：{nc, 3*maxK}
    const v3loss::LossSpec& kspec = [&]() -> const v3loss::LossSpec& {
        for (const auto& l : tp.losses) if (l.spec.has_kpt()) return l.spec;
        return tp.losses.front().spec;
    }();
    auto hs = head_spec_from_params(kpt_head_params("head_kpt"));
    DEBUG_ASSERT_TRUE(hs.ok());
    if (hs.ok()) {
        auto lay = derive_head_layout(hs.value());
        DEBUG_ASSERT_TRUE(lay.ok());
        if (lay.ok()) {
            DEBUG_EXPECT_TRUE(kspec.kpt_mask_shape() == lay.value().loss_mask_shape);
            const std::vector<std::int64_t> want_mask{kNc, 3 * kMaxK};
            DEBUG_EXPECT_TRUE(kspec.kpt_mask_shape() == want_mask);
            std::cout << "[loss] loss_mask_shape=[" << kspec.kpt_mask_shape()[0] << ","
                      << kspec.kpt_mask_shape()[1] << "] == HeadLayout（联调口径）"
                      << std::endl;
        }
    }
    // 作物类（class 0）结构上 0 通道 ⇒ mask 全 0；杂草类各 slot 全 1
    const auto mask = kspec.kpt_class_mask();
    DEBUG_EXPECT_TRUE(mask.size() == static_cast<std::size_t>(kNc * 3 * kMaxK));
    for (std::size_t j = 0; j < static_cast<std::size_t>(3 * kMaxK); ++j) {
        DEBUG_EXPECT_TRUE(mask[0 * (3 * kMaxK) + j] == 0.0f);  // asparagus
        DEBUG_EXPECT_TRUE(mask[1 * (3 * kMaxK) + j] == 1.0f);  // grass_a
        DEBUG_EXPECT_TRUE(mask[3 * (3 * kMaxK) + j] == 1.0f);  // grass_c
    }
    DEBUG_EXPECT_TRUE(kspec.class_kpt_offset[0] == -1);
    DEBUG_EXPECT_TRUE(kspec.class_kpt_channels[0] == 0);
    DEBUG_EXPECT_TRUE(kspec.class_kpt_offset[1] == 0);
    DEBUG_EXPECT_TRUE(kspec.class_kpt_offset[2] == 9);
    DEBUG_EXPECT_TRUE(kspec.class_kpt_offset[3] == 18);

    // 缺省权重 = Python 侧 ultralytics 口径（表驱动，不在 loss 代码里硬编码类别）
    DEBUG_EXPECT_TRUE(std::fabs(kspec.weights.cls - 0.5) < 1e-12);
    DEBUG_EXPECT_TRUE(std::fabs(kspec.weights.box - 7.5) < 1e-12);
    DEBUG_EXPECT_TRUE(std::fabs(kspec.weights.dfl - 1.5) < 1e-12);
    DEBUG_EXPECT_TRUE(std::fabs(kspec.weights.pose - 12.0) < 1e-12);
    DEBUG_EXPECT_TRUE(std::fabs(kspec.weights.vis - 1.0) < 1e-12);

    // 直接跑一步，检查分项与加权和、dPerOutput 形状
    v3train::TrainRunner runner(tp);
    DEBUG_ASSERT_TRUE(runner.valid());
    if (!runner.valid()) {
        std::cout << "[loss] runner 非法: " << runner.error() << std::endl;
        return;
    }
    auto in = make_inputs();
    auto r = runner.step(in);
    DEBUG_ASSERT_TRUE(r.ok());
    if (!r.ok()) {
        std::cout << "[loss] step 失败: " << r.message() << std::endl;
        return;
    }
    const auto& L = r.value();
    DEBUG_EXPECT_TRUE(L.parts.count("det.cls") && L.parts.count("det.box") &&
                      L.parts.count("det.dfl") && L.parts.count("kpt.pose") &&
                      L.parts.count("kpt.vis"));
    const double sum_w = L.weighted.at("det.cls") + L.weighted.at("det.box") +
                         L.weighted.at("det.dfl") + L.weighted.at("kpt.pose") +
                         L.weighted.at("kpt.vis");
    DEBUG_EXPECT_TRUE(std::fabs(L.total - sum_w) < 1e-12);
    DEBUG_EXPECT_TRUE(std::fabs(L.weighted.at("det.box") - 7.5 * L.parts.at("det.box")) < 1e-12);
    DEBUG_EXPECT_TRUE(std::fabs(L.weighted.at("det.cls") - 0.5 * L.parts.at("det.cls")) < 1e-12);
    DEBUG_EXPECT_TRUE(std::fabs(L.weighted.at("kpt.pose") - 12.0 * L.parts.at("kpt.pose")) < 1e-12);
    DEBUG_EXPECT_TRUE(L.d_outputs.size() == 2);
    DEBUG_EXPECT_TRUE(L.d_outputs.at("v_det").size() ==
                      static_cast<std::size_t>(kAnchors * kDetCh));
    DEBUG_EXPECT_TRUE(L.d_outputs.at("v_kpt").size() ==
                      static_cast<std::size_t>(kAnchors * kKpt));
    DEBUG_EXPECT_TRUE(L.positives == 3);

    // ── M1：执行期断言「梯度缓冲来自 plan.memory 的 grad/<value> 槽」（不是 step 内局部 vgrad）──
    // ① 槽号/字节数以 plan.memory 为权威；② 缓冲指针必须落在计划声明的梯度槽 arena 区间内，
    // ③ 反向确实写进该槽（执行后槽内容 == 对外记录的值梯度，逐字节）。
    {
        const auto* gb = runner.grad_buffer("grad/v_det");
        DEBUG_ASSERT_TRUE(gb != nullptr);
        if (gb) {
            int plan_slot = -1;
            std::int64_t plan_bytes = -1;
            std::size_t arena_plan_bytes = 0;
            for (const auto& s : tp.plan.memory.slots) {
                if (s.value == "grad/v_det") {
                    plan_slot = s.slot;
                    plan_bytes = s.size_bytes;
                }
                if (s.size_bytes > 0 && s.value.rfind("grad/", 0) == 0) {
                    arena_plan_bytes += static_cast<std::size_t>(s.size_bytes);
                }
            }
            DEBUG_EXPECT_TRUE(plan_slot >= 0);
            DEBUG_EXPECT_TRUE(gb->slot == plan_slot);
            DEBUG_EXPECT_TRUE(gb->bytes == plan_bytes);
            DEBUG_EXPECT_TRUE(gb->count == static_cast<std::size_t>(kAnchors * kDetCh));
            // arena 总字节 == 内存计划里全部静态 grad 槽的字节和
            DEBUG_EXPECT_TRUE(runner.grad_arena_size() * sizeof(float) == arena_plan_bytes);

            const float* p = runner.grad_buffer_data("grad/v_det");
            const float* base = runner.grad_arena_base();
            DEBUG_ASSERT_TRUE(p != nullptr && base != nullptr);
            if (p != nullptr && base != nullptr) {
                DEBUG_EXPECT_TRUE(p >= base);  // 指针落在计划梯度槽 arena 内
                DEBUG_EXPECT_TRUE(p + gb->count <= base + runner.grad_arena_size());
                DEBUG_EXPECT_TRUE(static_cast<std::size_t>(p - base) == gb->offset);
                auto vit = runner.value_grads().find("grad/v_det");
                DEBUG_ASSERT_TRUE(vit != runner.value_grads().end());
                if (vit != runner.value_grads().end()) {
                    const std::vector<float> at_slot(p, p + gb->count);
                    DEBUG_EXPECT_TRUE(bit_diff(at_slot, vit->second) == 0);
                }
            }
            std::cout << "[grad] 执行期梯度槽 grad/v_det slot=" << gb->slot
                      << " bytes=" << gb->bytes
                      << " arena_bytes=" << runner.grad_arena_size() * sizeof(float)
                      << "（指针落在 plan.memory 槽内，反向结果 == 槽内容）" << std::endl;
        }
    }

    // 表驱动：只改配置权重 ⇒ 加权分项比例变、plan_hash 变（零代码）
    auto t2 = train_opts();
    t2.loss_params["loss_box"] = 3.0;
    auto trn2 = v3train::compile_train(ir, reg, base_opts(false), t2);
    DEBUG_ASSERT_TRUE(trn2.ok());
    if (trn2.ok()) {
        DEBUG_EXPECT_TRUE(trn2.value().plan_hash() != tp.plan_hash());
        bool found = false;
        for (const auto& l : trn2.value().losses) {
            if (l.spec.has_det()) {
                found = true;
                DEBUG_EXPECT_TRUE(std::fabs(l.spec.weights.box - 3.0) < 1e-12);
            }
        }
        DEBUG_EXPECT_TRUE(found);
        std::cout << "[loss] 改配置 loss_box=3.0 ⇒ plan_hash 变化 "
                  << tp.plan_hash() << " → " << trn2.value().plan_hash() << std::endl;
    }
    std::cout << "[loss] total=" << L.total << " cls=" << L.parts.at("det.cls")
              << " box=" << L.parts.at("det.box") << " dfl=" << L.parts.at("det.dfl")
              << " pose=" << L.parts.at("kpt.pose") << " vis=" << L.parts.at("kpt.vis")
              << " positives=" << L.positives << std::endl;
}

// ── ④ 类条件 mask：作物实例 / 无标注实例 / 非本类 slot 的关键点梯度 == 0 ────
DEBUG_TEST_F(train_plan_fixture, class_conditional_mask_zero_grad) {
    auto reg = make_reg();
    const Ir ir = make_ir();
    auto trn = v3train::compile_train(ir, reg, base_opts(false), train_opts());
    DEBUG_ASSERT_TRUE(trn.ok());
    if (!trn.ok()) return;
    const v3train::TrainPlan& tp = trn.value();

    v3train::TrainRunner runner(tp);
    DEBUG_ASSERT_TRUE(runner.valid());
    if (!runner.valid()) return;
    auto r = runner.step(make_inputs());
    DEBUG_ASSERT_TRUE(r.ok());
    if (!r.ok()) {
        std::cout << "[mask] step 失败: " << r.message() << std::endl;
        return;
    }
    const auto& vg = runner.value_grads();
    auto it = vg.find("grad/v_kpt");
    DEBUG_ASSERT_TRUE(it != vg.end());
    if (it == vg.end()) return;
    const std::vector<float>& g = it->second;
    DEBUG_ASSERT_TRUE(g.size() == static_cast<std::size_t>(kAnchors * kKpt));
    if (g.size() != static_cast<std::size_t>(kAnchors * kKpt)) return;

    auto chan = [&](int a, int c) { return g[static_cast<std::size_t>(a) * kKpt + c]; };
    // anchor0：grass_a（class 1，slot 0..8）
    std::size_t nz_slot0 = 0;
    for (int c = 0; c < 9; ++c) if (chan(0, c) != 0.0f) ++nz_slot0;
    DEBUG_EXPECT_TRUE(nz_slot0 > 0);
    std::size_t nz_nonown = 0;
    for (int c = 9; c < kKpt; ++c) if (chan(0, c) != 0.0f) ++nz_nonown;
    DEBUG_EXPECT_TRUE(nz_nonown == 0);  // 非本类 slot 梯度 == 0

    // anchor1：asparagus（class 0，作物）带 has=1 标注 ⇒ 结构无关键点通道 ⇒ 全 0
    std::size_t nz_crop = 0;
    for (int c = 0; c < kKpt; ++c) if (chan(1, c) != 0.0f) ++nz_crop;
    DEBUG_EXPECT_TRUE(nz_crop == 0);

    // anchor3：weed_b（class 2）实例但无关键点标注（has=0）⇒ 全 0
    std::size_t nz_unlabeled = 0;
    for (int c = 0; c < kKpt; ++c) if (chan(3, c) != 0.0f) ++nz_unlabeled;
    DEBUG_EXPECT_TRUE(nz_unlabeled == 0);

    // vis=0 的关键点：其 (x,y) 梯度为 0，但 vis_logit 仍有存在性梯度
    DEBUG_EXPECT_TRUE(chan(0, 6) == 0.0f);  // point2.x
    DEBUG_EXPECT_TRUE(chan(0, 7) == 0.0f);  // point2.y
    DEBUG_EXPECT_TRUE(chan(0, 8) != 0.0f);  // point2.vis

    std::cout << "[mask] kpt_grad: anchor0_slot0_nonzero=" << nz_slot0
              << " anchor0_other_slots_nonzero=" << nz_nonown
              << " crop_nonzero=" << nz_crop
              << " unlabeled_nonzero=" << nz_unlabeled << std::endl;
}

// ── ⑤ 反向由 plan 驱动：顺序（解释器口径）vs 节点并行（执行器口径）梯度逐字节一致
DEBUG_TEST_F(train_plan_fixture, backward_grad_parity_bitwise) {
    auto reg = make_reg();
    const Ir ir = make_ir();
    auto trnA = v3train::compile_train(ir, reg, base_opts(false), train_opts());
    auto trnB = v3train::compile_train(ir, reg, base_opts(false), train_opts());
    DEBUG_ASSERT_TRUE(trnA.ok() && trnB.ok());
    if (!trnA.ok() || !trnB.ok()) return;
    auto& tpA = trnA.value();
    auto& tpB = trnB.value();
    DEBUG_EXPECT_TRUE(tpA.plan_hash() == tpB.plan_hash());
    init_weights(tpA.plan);
    init_weights(tpB.plan);

    // 反向序由 plan 生成：两个独立编译的计划反向序一致
    DEBUG_EXPECT_TRUE(tpA.plan.backward_order == tpB.plan.backward_order);

    v3train::TrainRunner sequential(tpA, v3train::ForwardMode::sequential);
    v3train::TrainRunner parallel(tpB, v3train::ForwardMode::parallel);
    DEBUG_ASSERT_TRUE(sequential.valid() && parallel.valid());
    if (!sequential.valid() || !parallel.valid()) return;

    const auto in = make_inputs();
    // 前向位级一致（证明两种前向驱动的激活相同）
    auto fA = sequential.forward(in.inputs);
    auto fB = parallel.forward(in.inputs);
    DEBUG_ASSERT_TRUE(fA.ok() && fB.ok());
    if (fA.ok() && fB.ok()) {
        DEBUG_EXPECT_TRUE(fA.value().size() == fB.value().size());
        std::size_t fdiff = 0;
        for (std::size_t i = 0; i < fA.value().size() && i < fB.value().size(); ++i) {
            fdiff += bit_diff(std::vector<float>(fA.value()[i].values().begin(),
                                                 fA.value()[i].values().end()),
                              std::vector<float>(fB.value()[i].values().begin(),
                                                 fB.value()[i].values().end()));
        }
        DEBUG_EXPECT_TRUE(fdiff == 0);
        std::cout << "[parity] forward bit-diff=" << fdiff << std::endl;
    }

    auto rA = sequential.step(in);
    auto rB = parallel.step(in);
    DEBUG_ASSERT_TRUE(rA.ok() && rB.ok());
    if (!rA.ok() || !rB.ok()) {
        std::cout << "[parity] step 失败 A=" << (rA.ok() ? "" : rA.message())
                  << " B=" << (rB.ok() ? "" : rB.message()) << std::endl;
        return;
    }
    // 同一初始权重 + 同一计划 ⇒ 损失标量位级一致
    const std::vector<float> total_a{static_cast<float>(rA.value().total)};
    const std::vector<float> total_b{static_cast<float>(rB.value().total)};
    DEBUG_EXPECT_TRUE(bit_diff(total_a, total_b) == 0);

    // 参数梯度逐字节（memcmp）比较，打印差异计数
    const std::size_t pdiff =
        grad_bits_diff(sequential.param_grad_snapshot(), parallel.param_grad_snapshot());
    DEBUG_EXPECT_TRUE(pdiff == 0);
    // 值梯度（反向累积结果）同样逐字节比较
    std::size_t vdiff = 0;
    const auto& gA = sequential.value_grads();
    const auto& gB2 = parallel.value_grads();
    DEBUG_EXPECT_TRUE(gA.size() == gB2.size());
    for (const auto& [name, gv] : gA) {
        auto o = gB2.find(name);
        if (o == gB2.end()) {
            ++vdiff;
            continue;
        }
        vdiff += bit_diff(gv, o->second);
    }
    DEBUG_EXPECT_TRUE(vdiff == 0);
    std::cout << "[parity] param_grad bit-diff=" << pdiff
              << " value_grad bit-diff=" << vdiff
              << " params=" << sequential.param_grad_snapshot().size() << std::endl;
}

// ── ⑥ CPU 合成小样本：单调下降 + 固定种子可复现 + 断点续训 + 权重回载 ────────
DEBUG_TEST_F(train_plan_fixture, cpu_convergence_repro_and_resume) {
    auto reg = make_reg();
    const Ir ir = make_ir();
    const auto in = make_inputs();
    constexpr int kSteps = 300;

    auto run_steps = [&](v3train::TrainRunner& r, int n,
                         std::vector<double>* losses) -> bool {
        for (int s = 0; s < n; ++s) {
            auto rr = r.step(in);
            if (!rr.ok()) {
                std::cout << "[conv] step 失败: " << rr.message() << std::endl;
                return false;
            }
            losses->push_back(rr.value().total);
        }
        return true;
    };

    auto trn1 = v3train::compile_train(ir, reg, base_opts(false), train_opts());
    DEBUG_ASSERT_TRUE(trn1.ok());
    if (!trn1.ok()) return;
    auto& tp1 = trn1.value();
    init_weights(tp1.plan);  // 固定种子口径的确定性初始化

    v3train::TrainRunner r1(tp1);
    DEBUG_ASSERT_TRUE(r1.valid());
    if (!r1.valid()) return;
    std::vector<double> l1;
    DEBUG_ASSERT_TRUE(run_steps(r1, kSteps, &l1));

    // 单调下降：严格非增（容差 0，不允许用 1e-12 之类「数值噪声容差」掩盖回升）+ 末值显著低于首值
    bool monotone = true;
    for (std::size_t i = 1; i < l1.size(); ++i) {
        if (l1[i] > l1[i - 1]) {
            monotone = false;
            std::cout << "[conv] 非单调: i=" << i << " " << l1[i - 1] << " → " << l1[i]
                      << std::endl;
        }
    }
    DEBUG_EXPECT_TRUE(monotone);
    DEBUG_EXPECT_TRUE(l1.back() < l1.front());
    std::cout << "[conv] steps=" << kSteps << " loss[0]=" << l1.front()
              << " loss[149]=" << l1[149] << " loss.back=" << l1.back() << std::endl;

    // 固定种子可复现：同 IR 同配置再跑一遍 ⇒ 逐位相同
    auto trn2 = v3train::compile_train(ir, reg, base_opts(false), train_opts());
    DEBUG_ASSERT_TRUE(trn2.ok());
    if (trn2.ok()) {
        init_weights(trn2.value().plan);
        v3train::TrainRunner r2(trn2.value());
        std::vector<double> l2;
        DEBUG_ASSERT_TRUE(run_steps(r2, kSteps, &l2));
        std::size_t diff = 0;
        for (std::size_t i = 0; i < l1.size() && i < l2.size(); ++i) {
            if (std::memcmp(&l1[i], &l2[i], sizeof(double)) != 0) ++diff;
        }
        DEBUG_EXPECT_TRUE(diff == 0);
        std::cout << "[conv] 复现：两次运行 loss 序列逐位差异=" << diff << std::endl;
    }

    // 断点续训：同计划 12 步 → 检查点 → 新 runner(trnC) 回载 → 再跑 288 步（合计 300 步，
    // 与不间断 300 步等价：loss 序列逐位相同 ⇒ 参数轨迹相同 ⇒ trnC 最终 = 300 步权重）
    constexpr int kSplit = 12;
    auto trnC = v3train::compile_train(ir, reg, base_opts(false), train_opts());
    DEBUG_ASSERT_TRUE(trnC.ok());
    if (!trnC.ok()) return;
    init_weights(trnC.value().plan);
    v3train::TrainRunner rB(trnC.value());
    DEBUG_ASSERT_TRUE(rB.valid());
    if (!rB.valid()) return;
    std::vector<double> lB;
    DEBUG_ASSERT_TRUE(run_steps(rB, kSplit, &lB));
    auto ck = rB.save_checkpoint();
    DEBUG_ASSERT_TRUE(ck.ok());
    if (!ck.ok()) {
        std::cout << "[conv] 保存检查点失败: " << ck.message() << std::endl;
        return;
    }
    auto trn3 = v3train::compile_train(ir, reg, base_opts(false), train_opts());
    DEBUG_ASSERT_TRUE(trn3.ok());
    if (!trn3.ok()) return;
    init_weights(trn3.value().plan);
    v3train::TrainRunner rC(trn3.value());
    DEBUG_ASSERT_TRUE(rC.valid());
    if (!rC.valid()) return;
    auto ld = rC.load_checkpoint(ck.value());
    DEBUG_ASSERT_TRUE(ld.ok());
    if (!ld.ok()) {
        std::cout << "[conv] 回载失败: " << ld.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_TRUE(rC.steps() == static_cast<std::uint64_t>(kSplit));
    std::vector<double> lC;
    DEBUG_ASSERT_TRUE(run_steps(rC, kSteps - kSplit, &lC));
    std::size_t resume_diff = 0;
    for (std::size_t i = 0; i < lC.size(); ++i) {
        if (std::memcmp(&lC[i], &l1[kSplit + i], sizeof(double)) != 0) ++resume_diff;
    }
    DEBUG_EXPECT_TRUE(resume_diff == 0);
    std::cout << "[conv] 断点续训损失差异=" << resume_diff << "（回载点 " << kSplit
              << " 步，续跑 " << (kSteps - kSplit) << " 步，合计 " << kSteps << " 步）"
              << std::endl;

    // 权重回载推理：训练后权重搬进推理计划 ⇒ 输出与训练前不同（链路闭环）。
    // 这里的 trnC 是「12 步回载 + 288 步续跑 = 300 步」的权重（上面已断言与不间断 300 步
    // 的 loss 序列逐位相同），不是 12 步权重。
    auto inf = v3c::compile(ir, reg, base_opts(false));
    DEBUG_ASSERT_TRUE(inf.ok());
    if (!inf.ok()) return;
    init_weights(inf.value());
    run::Interpreter interpreter(inf.value());
    auto out_before = interpreter.forward({make_input()});
    DEBUG_ASSERT_TRUE(out_before.ok());
    if (!out_before.ok()) return;
    copy_weights(trnC.value().plan, inf.value());
    auto out_after = interpreter.forward({make_input()});
    DEBUG_ASSERT_TRUE(out_after.ok());
    if (!out_after.ok()) return;
    double max_abs = 0.0;
    for (std::size_t i = 0; i < out_before.value().size(); ++i) {
        const auto& b = out_before.value()[i].values();
        const auto& a = out_after.value()[i].values();
        DEBUG_EXPECT_TRUE(b.size() == a.size());
        for (std::size_t k = 0; k < b.size() && k < a.size(); ++k) {
            max_abs = std::max(max_abs, std::fabs(static_cast<double>(a[k]) - b[k]));
        }
    }
    DEBUG_EXPECT_TRUE(max_abs > 1e-5);
    std::cout << "[conv] 训练后回载推理：输出最大绝对差=" << max_abs << std::endl;
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
