// test_multitask_head_spec.cpp - V3 T5 多任务 IR 一等 / head spec / 草种表（改表零代码）
//
// 覆盖：
//   - tasks[] / outputs[] 一等：det + kpt 两个任务共享同一 backbone（节点实例计数 == 1）；
//   - head spec 声明式：草种表来自 **JSON 配置**（task_config），改表零代码；
//   - 关键点按草种独立通道 + 类别 embedding 参数（形状 {nc, embed_dim}）；
//   - 一级作物（crop）结构上没有关键点通道（class_kpt_channels == 0，非运行时过滤）；
//   - nc>=2 多作物（2 个作物类 + 2 个杂草类）与杂草多目标（多物种多实例同帧由通道容量
//     与 decode 体现，这里验证通道布局与可执行性）；
//   - 改草种表（weed_a 8 → 6 关键点）后重新 attach + 重编译通过，通道数/mask 形状正确
//     且 plan_hash 可区分；
//   - 合成输入可执行并产出结构化多输出（2 个张量，kpt 张量通道数 == Σ3K_s）。

#include "debug/test.hpp"

#include "AI/neural_network/registry/builtin_registry.h"

#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/json/task_config.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/multitask.h"
#include "AI/neural_network/v3/ir/serialize.h"
#include "AI/neural_network/v3/ir/validate.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/run/interpreter.h"

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <map>
#include <string>
#include <vector>

using namespace AI::neural_network;
namespace v3 = AI::neural_network::v3;
namespace v3c = AI::neural_network::v3::compile;
namespace v3f = AI::neural_network::v3::frontend;
namespace v3r = AI::neural_network::v3::registry;

namespace {

void add_node(v3::Ir& ir, const std::string& name, const std::string& op,
              const std::vector<std::pair<std::string, std::string>>& ins,
              const std::string& out, const v3::Params& params) {
    v3::Node n;
    n.name = name;
    n.op_key = op;
    n.version = 1;
    for (const auto& [port, v] : ins) n.inputs[port] = v;
    n.outputs["output_00"] = out;
    n.params = params;
    ir.nodes.push_back(std::move(n));
    v3::Value v;
    v.name = out;
    v.kind = v3::ValueKind::activation;
    v.dtype = v3::DType::f32;
    v.layout = v3::Layout::nchw;
    v.producer = name;
    ir.values.push_back(std::move(v));
}

// det + kpt 双任务共享 backbone 的合成 IR（nc=4：asparagus / pepper / weed_a / weed_b）
v3::Ir make_ir() {
    v3::Ir ir;
    ir.name = "multitask";
    v3::Value in;
    in.name = "input";
    in.kind = v3::ValueKind::input;
    in.dtype = v3::DType::f32;
    in.layout = v3::Layout::nchw;
    ir.values.push_back(in);

    v3::Params stem{{"in_channels", std::int64_t{3}},
                    {"out_channels", std::int64_t{8}},
                    {"kernel_size", std::int64_t{3}},
                    {"stride", std::int64_t{1}},
                    {"padding", std::int64_t{1}}};
    add_node(ir, "stem", "conv2d", {{"input_00", "input"}}, "v_stem", stem);

    v3::Params branch = stem;
    branch["in_channels"] = std::int64_t{8};
    add_node(ir, "p3", "conv2d", {{"input_00", "v_stem"}}, "v_p3", branch);
    add_node(ir, "p4", "conv2d", {{"input_00", "v_stem"}}, "v_p4", branch);
    add_node(ir, "p5", "conv2d", {{"input_00", "v_stem"}}, "v_p5", branch);

    v3::Params det;
    det["in_channels_list"] = std::vector<std::int64_t>{8, 8, 8};
    det["num_classes"] = std::int64_t{4};
    det["reg_max"] = std::int64_t{16};
    det["branch_depth"] = std::int64_t{1};
    add_node(ir, "head_det", "detect_head",
             {{"input_00", "v_p3"}, {"input_01", "v_p4"}, {"input_02", "v_p5"}},
             "v_head_det", det);

    // kpt 分支：1×1 conv，out_channels 由 head spec 的草种表派生（这里先占位 6）
    v3::Params kpt{{"in_channels", std::int64_t{8}},
                   {"out_channels", std::int64_t{6}},
                   {"kernel_size", std::int64_t{1}},
                   {"stride", std::int64_t{1}},
                   {"padding", std::int64_t{0}}};
    add_node(ir, "head_kpt", "conv2d", {{"input_00", "v_stem"}}, "v_head_kpt", kpt);

    ir.outputs = {"v_head_det", "v_head_kpt"};
    ir.rebuild_connectivity();
    return ir;
}

std::string task_json(std::int64_t weed_a_kpts) {
    return std::string(R"({
  "species": [
    {"name": "asparagus", "keypoints": 0, "crop": true},
    {"name": "pepper",    "keypoints": 0, "crop": true},
    {"name": "weed_a",    "keypoints": )") +
           std::to_string(weed_a_kpts) + R"(, "crop": false},
    {"name": "weed_b",    "keypoints": 10, "crop": false}
  ],
  "class_species": [0, 1, 2, 3],
  "tasks": [
    {"name": "det", "kind": "det", "outputs": ["v_head_det"],
     "head": {"branch_node": "head_det", "num_classes": 4, "reg_max": 16,
              "branch_depth": 1, "strides": [8,16,32], "embed_dim": 8}},
    {"name": "kpt", "kind": "kpt", "outputs": ["v_head_kpt"],
     "head": {"branch_node": "head_kpt", "num_classes": 4, "reg_max": 16,
              "embed_dim": 8}}
  ]
})";
}

std::int64_t int_param(const v3::Node& n, const char* key) {
    auto it = n.params.find(key);
    if (it == n.params.end()) return -1;
    const auto* v = std::get_if<std::int64_t>(&it->second);
    return v ? *v : -1;
}

std::vector<std::int64_t> list_param(const v3::Node& n, const char* key) {
    auto it = n.params.find(key);
    if (it == n.params.end()) return {};
    const auto* v = std::get_if<std::vector<std::int64_t>>(&it->second);
    return v ? *v : std::vector<std::int64_t>{};
}

const v3::Node* node_named(const v3::Ir& ir, const std::string& name) {
    for (const auto& n : ir.nodes) {
        if (n.name == name) return &n;
    }
    return nullptr;
}

void fill_weights(v3::ExecPlan& plan) {
    std::size_t idx = 0;
    for (auto& op : plan.operators) {
        for (auto& p : op->parameters()) {
            auto& vals = p->value().values();
            for (std::size_t i = 0; i < vals.size(); ++i) {
                vals[i] = 0.001f * static_cast<float>((idx + i) % 97) - 0.04f;
            }
            ++idx;
        }
    }
}

v3r::Registry make_registry() {
    ::AI::neural_network::ensure_built_in_registered();
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);
    return reg;
}

}  // namespace

// ── 1) 双任务共享 backbone：节点实例计数 == 1；通道布局由草种表派生 ──────────
DEBUG_TEST(multitask, shared_backbone_single_instance_and_layout) {
    v3::Ir ir = make_ir();
    auto at = v3f::attach_task_config(ir, task_json(8));
    DEBUG_ASSERT_TRUE(at.ok());
    DEBUG_EXPECT_EQ(ir.tasks.size(), static_cast<std::size_t>(2));

    // 共享 backbone：IR 中 stem 只实例化一次，两个任务的上游都含它
    int stem_count = 0;
    for (const auto& n : ir.nodes) {
        if (n.name == "stem") ++stem_count;
    }
    DEBUG_EXPECT_EQ(stem_count, 1);
    std::size_t det_ups = 0, kpt_ups = 0;
    for (const auto& t : ir.tasks) {
        const auto ups = v3::task_upstream_nodes(ir, t);
        DEBUG_EXPECT_TRUE(std::find(ups.begin(), ups.end(), "stem") != ups.end());
        if (t.name == "det") det_ups = ups.size();
        if (t.name == "kpt") kpt_ups = ups.size();
    }
    DEBUG_EXPECT_TRUE(det_ups > 0 && kpt_ups > 0);

    // 通道布局：weed_a 8 → 24，weed_b 10 → 30；作物类 0 通道
    const v3::Node* kpt = node_named(ir, "head_kpt");
    DEBUG_ASSERT_TRUE(kpt != nullptr);
    DEBUG_EXPECT_EQ(int_param(*kpt, "out_channels"), std::int64_t{54});
    DEBUG_EXPECT_EQ(int_param(*kpt, "kpt_channels"), std::int64_t{54});
    const auto class_ch = list_param(*kpt, "class_kpt_channels");
    DEBUG_EXPECT_EQ(class_ch.size(), static_cast<std::size_t>(4));
    DEBUG_EXPECT_EQ(class_ch[0], std::int64_t{0});  // asparagus（一级作物）
    DEBUG_EXPECT_EQ(class_ch[1], std::int64_t{0});  // pepper（一级作物）
    DEBUG_EXPECT_EQ(class_ch[2], std::int64_t{24});
    DEBUG_EXPECT_EQ(class_ch[3], std::int64_t{30});
    const auto offsets = list_param(*kpt, "class_kpt_offset");
    DEBUG_EXPECT_EQ(offsets[2], std::int64_t{0});
    DEBUG_EXPECT_EQ(offsets[3], std::int64_t{24});
    const auto emb = list_param(*kpt, "embedding_shape");
    DEBUG_EXPECT_EQ(emb.size(), static_cast<std::size_t>(2));
    DEBUG_EXPECT_EQ(emb[0], std::int64_t{4});
    DEBUG_EXPECT_EQ(emb[1], std::int64_t{8});
    const auto mask = list_param(*kpt, "loss_mask_shape");
    DEBUG_EXPECT_EQ(mask.size(), static_cast<std::size_t>(2));
    DEBUG_EXPECT_EQ(mask[0], std::int64_t{4});
    DEBUG_EXPECT_EQ(mask[1], std::int64_t{30});  // 3 * max(8,10)

    const v3::Node* det = node_named(ir, "head_det");
    DEBUG_ASSERT_TRUE(det != nullptr);
    DEBUG_EXPECT_EQ(int_param(*det, "num_classes"), std::int64_t{4});
    DEBUG_EXPECT_EQ(int_param(*det, "det_channels"), std::int64_t{8});

    // 校验 + 编译（重编译通过）
    const v3r::Registry reg = make_registry();
    const auto rep = v3::validate(ir, reg);
    std::cout << "[multitask] validate=" << (rep.ok() ? "ok" : rep.to_string()) << std::endl;
    DEBUG_EXPECT_TRUE(rep.ok());
    auto plan = v3c::compile(ir, reg, {});
    if (!plan.ok()) std::cout << "[multitask] compile-fail: " << plan.message() << std::endl;
    DEBUG_ASSERT_TRUE(plan.ok());
    std::cout << "[multitask] nodes=" << plan.value().nodes.size()
              << " outputs=" << plan.value().outputs.size() << std::endl;
    DEBUG_EXPECT_EQ(plan.value().outputs.size(), static_cast<std::size_t>(2));
    int plan_stem = 0;
    for (const auto& n : plan.value().nodes) {
        if (n.name == "stem") ++plan_stem;
    }
    DEBUG_EXPECT_EQ(plan_stem, 1);
    DEBUG_EXPECT_EQ(plan.value().operators.size(), plan.value().nodes.size());
}

// ── 2) 改草种表零代码：weed_a 8 → 6，通道 54 → 48、mask 30 → 30（max 仍 10） ──
DEBUG_TEST(multitask, species_table_change_no_code) {
    const v3r::Registry reg = make_registry();
    v3::Ir ir_a = make_ir();
    auto a = v3f::attach_task_config(ir_a, task_json(8));
    DEBUG_ASSERT_TRUE(a.ok());
    auto plan_a = v3c::compile(ir_a, reg, {});
    if (!plan_a.ok()) std::cout << "[multitask] compile-fail-a: " << plan_a.message() << std::endl;
    DEBUG_ASSERT_TRUE(plan_a.ok());
    const v3::Node* kpt_a = node_named(ir_a, "head_kpt");
    DEBUG_EXPECT_EQ(int_param(*kpt_a, "out_channels"), std::int64_t{54});

    v3::Ir ir_b = make_ir();
    auto b = v3f::attach_task_config(ir_b, task_json(6));
    DEBUG_ASSERT_TRUE(b.ok());
    const v3::Node* kpt_b = node_named(ir_b, "head_kpt");
    DEBUG_EXPECT_EQ(int_param(*kpt_b, "out_channels"), std::int64_t{48});
    const auto mask_b = list_param(*kpt_b, "loss_mask_shape");
    DEBUG_EXPECT_EQ(mask_b[1], std::int64_t{30});
    const auto ch_b = list_param(*kpt_b, "class_kpt_channels");
    DEBUG_EXPECT_EQ(ch_b[2], std::int64_t{18});

    const auto rep_b = v3::validate(ir_b, reg);
    DEBUG_EXPECT_TRUE(rep_b.ok());
    auto plan_b = v3c::compile(ir_b, reg, {});
    DEBUG_ASSERT_TRUE(plan_b.ok());
    std::cout << "[multitask] table 8->6 plan_a=" << plan_a.value().plan_hash()
              << " plan_b=" << plan_b.value().plan_hash() << std::endl;
    DEBUG_EXPECT_TRUE(plan_a.value().plan_hash() != plan_b.value().plan_hash());
}

// ── 3) 作物类结构上无 kpt 通道：给作物物种声明关键点 ⇒ 确定性拒绝 ─────────────
DEBUG_TEST(multitask, crop_species_cannot_have_keypoints) {
    std::string bad = task_json(8);
    const std::string from = R"({"name": "asparagus", "keypoints": 0, "crop": true})";
    const std::string to = R"({"name": "asparagus", "keypoints": 5, "crop": true})";
    bad.replace(bad.find(from), from.size(), to);
    v3::Ir ir = make_ir();
    auto at = v3f::attach_task_config(ir, bad);
    DEBUG_EXPECT_FALSE(at.ok());
    if (!at.ok()) {
        std::cout << "[multitask] crop-reject: " << at.message() << std::endl;
        DEBUG_EXPECT_TRUE(at.message().find("V3T1003") != std::string::npos);
    }
}

// ── 4) 合成输入可执行：2 个结构化输出，kpt 张量通道 == Σ3K_s ─────────────────
DEBUG_TEST(multitask, executes_synthetic_input_with_kpt_channels) {
    const v3r::Registry reg = make_registry();
    v3::Ir ir = make_ir();
    auto at = v3f::attach_task_config(ir, task_json(8));
    DEBUG_ASSERT_TRUE(at.ok());
    auto plan_r = v3c::compile(ir, reg, {});
    if (!plan_r.ok()) std::cout << "[multitask] compile-fail-r: " << plan_r.message() << std::endl;
    DEBUG_ASSERT_TRUE(plan_r.ok());
    v3::ExecPlan plan = std::move(plan_r).value();
    fill_weights(plan);

    v3::run::Interpreter interp(plan);
    Tensor input({1, 3, 16, 16});
    for (std::size_t i = 0; i < input.size(); ++i) {
        input.values()[i] = 0.05f * static_cast<float>(i % 31) - 0.7f;
    }
    auto out = interp.forward({input});
    DEBUG_ASSERT_TRUE(out.ok());
    const auto& tensors = out.value();
    DEBUG_ASSERT_EQ(tensors.size(), static_cast<std::size_t>(2));
    std::cout << "[multitask] exec output0 dims=";
    for (auto d : tensors[0].shape()) std::cout << d << "x";
    std::cout << " output1 dims=";
    for (auto d : tensors[1].shape()) std::cout << d << "x";
    std::cout << std::endl;
    // 输出 2 是 kpt 分支：通道维 == 54
    bool found_kpt = false;
    for (const auto& t : tensors) {
        if (t.shape().size() >= 2 && t.shape()[1] == 54) found_kpt = true;
    }
    DEBUG_EXPECT_TRUE(found_kpt);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
