// test_compile_passes.cpp - T2 编译管线 pass 链测试
//
// 覆盖（方案 §6 T2 质量门与检查点测试规划）：
//   ① P1 常量折叠：恒等 BN 消除（参数恒等且 eps 显式 0；与权重无关）+ eps 缺省/
//      正值与非恒等均不折叠 + 「折叠 vs 不折叠」位级取证；DFL anchor 参数内联
//      （payload 并入唯一消费者、端口重编号）
//   ② P3 规则化融合：同一 IR 在「无规则 / 有 CBS 规则」两个注册表下产出不同图
//      —— 融合只由注册表驱动，编译器与执行器零改动（T2 质量门 5）
//   ③ P4 显式 bridge：IR 声明的桥物化进 plan，无桥 IR 计划零桥（零隐式插入）
//   ④ P5/P6 位图与调度：预算 1 vs 8 → blocks/bitmap_version/plan_hash 全区分；
//      位图删除重建哈希一致（C10）；schedule 与 bitmap 逐条一致
//   ⑤ P7 内存计划：生命周期、同尺寸别名、峰值/arena 核算、动态槽（全整数）
//   ⑥ P8 train|infer 变体：plan_hash 可区分、反向序、缓存键三元组固定（C11/C12）
//   ⑦ P2 权重重排逐位：恒等路径 memcmp==0（diff 计数打印）；非恒等轴置换
//      按金标转置逐位验证（C5 权重重排逐位对拍）
//   ⑧ 前置校验闸门：未注册算子的 IR 确定性拒绝（V3C1001）
//
// 全部使用合成确定性数据，不依赖 res/ 资产 ⇒ 不需要 SKIP_RETURN_CODE。

#include "debug/test.hpp"

#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/operator_registry.h"

#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/compile/weight_layout.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/run/interpreter.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::v3;
namespace v3c = AI::neural_network::v3::compile;
// 同时 using 了 AI::neural_network 与 v3 ⇒ 裸 registry:: 有二义，统一走别名
namespace v3reg = AI::neural_network::v3::registry;
namespace v3run = AI::neural_network::v3::run;

namespace {

// ── 类型化参数构造辅助（避免 int → variant 歧义） ───────────────────────────
ParamValue I(std::int64_t v) { return v; }
ParamValue D(double v) { return v; }
ParamValue S(std::string v) { return v; }
ParamValue IL(std::vector<std::int64_t> v) { return v; }
ParamValue DL(std::vector<double> v) { return v; }

v3reg::Registry make_reg(bool with_cbs_fusion = false) {
    v3reg::Registry reg;
    v3c::ensure_builtin_registered(reg);
    if (with_cbs_fusion) {
        v3reg::FusionRule r;
        r.name = "fuse_conv_bn_silu";
        r.pattern = {"conv2d", "batch_norm", "silu"};
        r.replacement = "conv_bn_silu";
        r.weight_transform = [](const std::vector<Params>& in)
            -> mylib::result<Params> {
            if (in.empty()) {
                return mylib::result<Params>::failure(
                    mylib::error_code::invalid_argument, "empty pattern params");
            }
            return mylib::result<Params>::success(in.front());
        };
        r.description = "CBS triad fold (test rule)";
        (void)reg.register_fusion(std::move(r));
    }
    return reg;
}

Value mk_value(const std::string& name, ValueKind kind,
               const std::string& producer,
               std::vector<std::int64_t> shape = {},
               Layout layout = Layout::nchw) {
    Value v;
    v.name = name;
    v.kind = kind;
    v.dtype = DType::f32;
    v.shape = std::move(shape);
    v.layout = layout;
    v.bitmap_space = BitmapSpace::none;
    v.producer = producer;
    return v;
}

Params conv_params(std::int64_t in, std::int64_t out, std::int64_t k,
                   std::int64_t s, std::int64_t p) {
    return {{"in_channels", I(in)},
            {"out_channels", I(out)},
            {"kernel_size", I(k)},
            {"stride", I(s)},
            {"padding", I(p)}};
}

// ── 合成 IR：input → conv_1 → bn_1 → silu_1 → up_1 ─────────────────────────
// identity_bn=true 时 BN 参数恒等；set_eps=true 才写 "eps"（缺省 = 算子 1e-5）。
Ir make_cbs_ir(bool identity_bn, bool set_eps = false, double eps = 0.0) {
    Ir ir;
    ir.name = "synth_cbs";
    ir.values.push_back(mk_value("input", ValueKind::input, ""));
    ir.values.push_back(mk_value("v_conv_1", ValueKind::activation, "conv_1"));
    ir.values.push_back(mk_value("v_bn_1", ValueKind::activation, "bn_1"));
    ir.values.push_back(mk_value("v_silu_1", ValueKind::activation, "silu_1"));
    ir.values.push_back(mk_value("v_up_1", ValueKind::activation, "up_1"));

    Node conv;
    conv.name = "conv_1";
    conv.op_key = "conv2d";
    conv.params = conv_params(3, 8, 3, 2, 1);
    conv.inputs = {{"input_00", "input"}};
    conv.outputs = {{"output_00", "v_conv_1"}};

    Node bn;
    bn.name = "bn_1";
    bn.op_key = "batch_norm";
    bn.params = {{"num_features", I(8)}};
    if (set_eps) bn.params["eps"] = D(eps);
    // 通道数 = conv 输出 8：参数/统计按 8 通道给出（与 num_features 一致，
    // 否则 compile 的 BN running 统计注入会确定性拒绝 V3C1018）
    auto dl_c8 = [](double v) { return DL(std::vector<double>(8, v)); };
    if (identity_bn) {
        bn.params["gamma"] = dl_c8(1.0);
        bn.params["beta"] = dl_c8(0.0);
        bn.params["running_mean"] = dl_c8(0.0);
        bn.params["running_var"] = dl_c8(1.0);
    } else {
        bn.params["gamma"] = dl_c8(1.5);
        bn.params["beta"] = dl_c8(0.1);
        bn.params["running_mean"] = dl_c8(0.2);
        bn.params["running_var"] = dl_c8(1.1);
    }
    bn.inputs = {{"input_00", "v_conv_1"}};
    bn.outputs = {{"output_00", "v_bn_1"}};

    Node silu;
    silu.name = "silu_1";
    silu.op_key = "silu";
    silu.inputs = {{"input_00", "v_bn_1"}};
    silu.outputs = {{"output_00", "v_silu_1"}};

    Node up;
    up.name = "up_1";
    up.op_key = "upsample";
    up.params = {{"mode", S("nearest")}, {"scale_factor", I(2)}};
    up.inputs = {{"input_00", "v_silu_1"}};
    up.outputs = {{"output_00", "v_up_1"}};

    ir.nodes = {conv, bn, silu, up};
    ir.outputs = {"v_up_1"};
    ir.rebuild_connectivity();
    return ir;
}

// ── 合成 IR：conv + dfl_anchor 常量 → detect（两输入） ──────────────────────
Ir make_anchor_ir() {
    Ir ir;
    ir.name = "synth_anchor";
    ir.values.push_back(mk_value("input", ValueKind::input, ""));
    ir.values.push_back(mk_value("v_conv_1", ValueKind::activation, "conv_1"));
    ir.values.push_back(mk_value("v_anchor", ValueKind::constant, "dfl_anchor"));
    ir.values.push_back(mk_value("v_detect", ValueKind::activation, "detect_1"));

    Node conv;
    conv.name = "conv_1";
    conv.op_key = "conv2d";
    conv.params = conv_params(3, 8, 3, 2, 1);
    conv.inputs = {{"input_00", "input"}};
    conv.outputs = {{"output_00", "v_conv_1"}};

    Node anchor;
    anchor.name = "dfl_anchor";
    anchor.op_key = "dfl_anchor";
    anchor.params = {{"values", DL({0.5, 1.5, 2.5, 3.5})}};
    anchor.outputs = {{"output_00", "v_anchor"}};

    Node det;
    det.name = "detect_1";
    det.op_key = "detect_head";
    det.params = {{"in_channels_list", IL({8})},
                  {"num_classes", I(1)},
                  {"reg_max", I(16)},
                  {"branch_depth", I(3)}};
    det.inputs = {{"input_00", "v_conv_1"}, {"input_01", "v_anchor"}};
    det.outputs = {{"output_00", "v_detect"}};

    ir.nodes = {conv, anchor, det};
    ir.outputs = {"v_detect"};
    ir.rebuild_connectivity();
    return ir;
}

// ── 合成 IR：conv → 桥 → up（布局 nchw → sequence 边界） ────────────────────
Ir make_bridge_ir() {
    Ir ir;
    ir.name = "synth_bridge";
    ir.values.push_back(mk_value("input", ValueKind::input, ""));
    ir.values.push_back(mk_value("v_conv_1", ValueKind::activation, "conv_1"));
    ir.values.push_back(mk_value("v_seq_1", ValueKind::activation, "br_1",
                                 {}, Layout::sequence));
    ir.values.push_back(mk_value("v_up_1", ValueKind::activation, "up_1",
                                 {}, Layout::sequence));

    Node conv;
    conv.name = "conv_1";
    conv.op_key = "conv2d";
    conv.params = conv_params(3, 8, 3, 2, 1);
    conv.inputs = {{"input_00", "input"}};
    conv.outputs = {{"output_00", "v_conv_1"}};

    Node up;
    up.name = "up_1";
    up.op_key = "upsample";
    up.params = {{"mode", S("nearest")}, {"scale_factor", I(2)}};
    up.inputs = {{"input_00", "v_seq_1"}};
    up.outputs = {{"output_00", "v_up_1"}};

    Bridge br;
    br.name = "br_1";
    br.bridge_key = "layout.image_to_sequence";
    br.input = "v_conv_1";
    br.output = "v_seq_1";

    ir.nodes = {conv, up};
    ir.bridges = {br};
    ir.outputs = {"v_up_1"};
    ir.rebuild_connectivity();
    return ir;
}

// ── 合成 IR：单个大卷积（位图预算区分用） ───────────────────────────────────
Ir make_big_conv_ir() {
    Ir ir;
    ir.name = "synth_big";
    ir.values.push_back(mk_value("input", ValueKind::input, ""));
    ir.values.push_back(mk_value("v_big", ValueKind::activation, "big_conv"));
    Node conv;
    conv.name = "big_conv";
    conv.op_key = "conv2d";
    conv.params = conv_params(512, 512, 3, 1, 1);
    conv.inputs = {{"input_00", "input"}};
    conv.outputs = {{"output_00", "v_big"}};
    ir.nodes = {conv};
    ir.outputs = {"v_big"};
    ir.rebuild_connectivity();
    return ir;
}

// ── 合成 IR：a1 → a2 → a3 三段链（内存计划用，具体形状） ────────────────────
Ir make_chain3_ir(bool dynamic_mid) {
    Ir ir;
    ir.name = "synth_chain3";
    ir.values.push_back(mk_value("input", ValueKind::input, "",
                                 {1, 3, 4, 4}));
    ir.values.push_back(mk_value("v1", ValueKind::activation, "a1",
                                 {1, 8, 4, 4}));
    ir.values.push_back(mk_value("v2", ValueKind::activation, "a2",
                                 dynamic_mid ? std::vector<std::int64_t>{1, -1, 4, 4}
                                             : std::vector<std::int64_t>{1, 16, 4, 4}));
    ir.values.push_back(mk_value("v3", ValueKind::activation, "a3",
                                 {1, 8, 4, 4}));

    Node a1;
    a1.name = "a1";
    a1.op_key = "conv2d";
    a1.params = conv_params(3, 8, 1, 1, 0);
    a1.inputs = {{"input_00", "input"}};
    a1.outputs = {{"output_00", "v1"}};

    Node a2;
    a2.name = "a2";
    a2.op_key = "conv2d";
    a2.params = conv_params(8, 16, 1, 1, 0);
    a2.inputs = {{"input_00", "v1"}};
    a2.outputs = {{"output_00", "v2"}};

    Node a3;
    a3.name = "a3";
    a3.op_key = "conv2d";
    a3.params = conv_params(16, 8, 1, 1, 0);
    a3.inputs = {{"input_00", "v2"}};
    a3.outputs = {{"output_00", "v3"}};

    ir.nodes = {a1, a2, a3};
    ir.outputs = {"v3"};
    ir.rebuild_connectivity();
    return ir;
}

const ExecPlan* ok_plan(mylib::result<ExecPlan>& r) {
    if (!r.ok()) {
        std::cout << "[compile 失败] " << r.message() << std::endl;
        return nullptr;
    }
    return &r.value();
}

const MemorySlot* slot_of(const ExecPlan& p, const std::string& v) {
    for (const auto& s : p.memory.slots) {
        if (s.value == v) return &s;
    }
    return nullptr;
}

}  // namespace

class compile_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { ensure_built_in_registered(); }
};

// ── P1：恒等 BN 消除仅限 eps 显式 0 / eps 缺省或正值不折叠 / 非恒等不折叠 ──
// 位级依据：BN 推理式 out = gamma*(x-mean)/sqrt(var+eps)+beta。即使参数恒等，
// eps=1e-5（算子缺省）仍把输出缩放为 x/sqrt(1+1e-5) ≈ 0.999995x ⇒ 折叠会破坏与
// 未折叠 V1 的位级一致（C2）。只有 eps=0 才满足 x/sqrt(1+0)=x 位级精确
// （src/AI/neural_network/operators/batch_norm_operator.cpp:113-115）。
DEBUG_TEST_F(compile_fixture, constant_fold_identity_bn) {
    auto reg = make_reg();
    auto count_named = [](const ExecPlan& p, const std::string& name) {
        size_t n = 0;
        for (const auto& node : p.nodes) {
            if (node.name == name) ++n;
        }
        return n;
    };
    auto has_value = [](const ExecPlan& p, const std::string& name) {
        for (const auto& v : p.values) {
            if (v.name == name) return true;
        }
        return false;
    };

    {
        // (a) eps 缺省（= 算子 1e-5）：参数恒等但非位级恒等 ⇒ 必须保留 BN
        Ir ir = make_cbs_ir(/*identity_bn=*/true);
        auto r = v3c::compile(ir, reg);
        const ExecPlan* p = ok_plan(r);
        DEBUG_ASSERT_TRUE(p != nullptr);
        if (!p) return;
        DEBUG_EXPECT_EQ(p->nodes.size(), static_cast<size_t>(4));
        DEBUG_EXPECT_EQ(count_named(*p, "bn_1"), static_cast<size_t>(1));
        DEBUG_EXPECT_TRUE(has_value(*p, "v_bn_1"));
        std::cout << "[fold] identity BN w/o eps kept -> " << p->nodes.size()
                  << " nodes" << std::endl;
    }
    {
        // (b) eps=1e-5（显式等于缺省）：仍非位级恒等 ⇒ 保留
        Ir ir = make_cbs_ir(true, /*set_eps=*/true, 1e-5);
        auto r = v3c::compile(ir, reg);
        const ExecPlan* p = ok_plan(r);
        DEBUG_ASSERT_TRUE(p != nullptr);
        if (!p) return;
        DEBUG_EXPECT_EQ(p->nodes.size(), static_cast<size_t>(4));
        DEBUG_EXPECT_EQ(count_named(*p, "bn_1"), static_cast<size_t>(1));
        DEBUG_EXPECT_TRUE(has_value(*p, "v_bn_1"));
    }
    {
        // (c) eps=1e-6（更小的正值）：仍非 0 ⇒ 保留
        Ir ir = make_cbs_ir(true, true, 1e-6);
        auto r = v3c::compile(ir, reg);
        const ExecPlan* p = ok_plan(r);
        DEBUG_ASSERT_TRUE(p != nullptr);
        if (!p) return;
        DEBUG_EXPECT_EQ(p->nodes.size(), static_cast<size_t>(4));
        DEBUG_EXPECT_EQ(count_named(*p, "bn_1"), static_cast<size_t>(1));
        DEBUG_EXPECT_TRUE(has_value(*p, "v_bn_1"));
    }
    {
        // (d) eps=0（double）：位级恒等 ⇒ 折叠成功（节点数减 1，v_bn_1 消失）
        Ir ir = make_cbs_ir(true, true, 0.0);
        auto r = v3c::compile(ir, reg);
        const ExecPlan* p = ok_plan(r);
        DEBUG_ASSERT_TRUE(p != nullptr);
        if (!p) return;
        DEBUG_EXPECT_EQ(p->nodes.size(), static_cast<size_t>(3));
        DEBUG_EXPECT_STREQ(p->nodes[0].name.c_str(), "conv_1");
        DEBUG_EXPECT_STREQ(p->nodes[1].name.c_str(), "silu_1");
        DEBUG_EXPECT_STREQ(p->nodes[2].name.c_str(), "up_1");
        // 重连：silu 直接消费 conv 输出
        DEBUG_EXPECT_STREQ(p->nodes[1].inputs.at("input_00").c_str(), "v_conv_1");
        // 折叠后的 value 集不含 v_bn_1
        for (const auto& v : p->values) {
            DEBUG_EXPECT_TRUE(v.name != "v_bn_1");
        }
        std::cout << "[fold] identity BN eps=0 → " << p->nodes.size()
                  << " nodes" << std::endl;
    }
    {
        // (e) T9：batch_norm schema 已声明 eps 为 float64（ONNX `epsilon` 的 IR 落点，
        //     src/AI/neural_network/v3/compile/lower.cpp:166）⇒ int64 形态的 eps 不再是
        //     合法 IR：**确定性拒绝**（V3C1001 / param_type_mismatch），不再静默按 0 折叠。
        //     double 形态 eps=0 的折叠由 (d) 覆盖；前端（ONNX matcher）写 float→double。
        Ir ir = make_cbs_ir(true);
        ir.nodes[1].params["eps"] = I(0);
        auto r = v3c::compile(ir, reg);
        DEBUG_EXPECT_TRUE(!r.ok());
        if (!r.ok()) {
            const bool schema_hit =
                r.message().find("V3C1001") != std::string::npos &&
                r.message().find("param_type_mismatch") != std::string::npos;
            DEBUG_EXPECT_TRUE(schema_hit);
            std::cout << "[fold] int64 eps rejected by schema="
                      << (schema_hit ? "YES" : "NO") << std::endl;
        }
    }
    {
        // (f) 非恒等（gamma≠1）：不得折叠（既有断言保留）
        Ir ir = make_cbs_ir(/*identity_bn=*/false);
        auto r = v3c::compile(ir, reg);
        const ExecPlan* p = ok_plan(r);
        DEBUG_ASSERT_TRUE(p != nullptr);
        if (!p) return;
        DEBUG_EXPECT_EQ(p->nodes.size(), static_cast<size_t>(4));
        bool has_bn = false;
        for (const auto& n : p->nodes) {
            if (n.name == "bn_1") has_bn = true;
        }
        DEBUG_EXPECT_TRUE(has_bn);
    }
}

// ── P1 数值取证：eps=1e-5 保留 BN vs eps=0 折叠 ⇒ 位级不等 ──────────────────
// 最小图：input → conv_1(1×1 恒等权重) → bn_1(恒等参数, eps) → output：
//   eps=1e-5：BN 保留，输出 = x/sqrt(1+1e-5)（逐元素被缩放）
//   eps=0   ：BN 折叠，输出 = conv 输出 = x（单位卷积 + 零偏置位级恒等）
// 关键前提：infer 计划在编译末尾已把算子统一置推理态（compile.cpp 的「infer⇒eval」段），
// BN 用 running 统计（0/1）而非 batch 统计；否则 keep 臂是训练态归一化（审查 D1 FAIL）。
// 同输入同 conv 权重下断言两臂 memcmp != 0、相对差异 ≈ 5e-6（只可能来自 eps），并打印
// 两臂位模式；「折叠臂 = 输入位级」断言保留。选解释器实跑而非仅浮点数学断言：
// 脚手架成本低（只需填 conv 权重），且覆盖 P1 改动后的真实路径。
DEBUG_TEST_F(compile_fixture, identity_bn_eps_fold_bitwise) {
    auto reg = make_reg();
    auto make_bn_ir = [](double eps) {
        Ir ir;
        ir.name = "synth_bn_bits";
        ir.values.push_back(mk_value("input", ValueKind::input, ""));
        ir.values.push_back(mk_value("v_conv_1", ValueKind::activation, "conv_1"));
        ir.values.push_back(mk_value("v_bn_1", ValueKind::activation, "bn_1"));
        Node conv;
        conv.name = "conv_1";
        conv.op_key = "conv2d";
        conv.params = conv_params(2, 2, 1, 1, 0);
        conv.inputs = {{"input_00", "input"}};
        conv.outputs = {{"output_00", "v_conv_1"}};
        Node bn;
        bn.name = "bn_1";
        bn.op_key = "batch_norm";
        bn.params = {{"num_features", I(2)},
                     {"gamma", DL({1.0, 1.0})},
                     {"beta", DL({0.0, 0.0})},
                     {"running_mean", DL({0.0, 0.0})},
                     {"running_var", DL({1.0, 1.0})},
                     {"eps", D(eps)}};
        bn.inputs = {{"input_00", "v_conv_1"}};
        bn.outputs = {{"output_00", "v_bn_1"}};
        ir.nodes = {conv, bn};
        ir.outputs = {"v_bn_1"};
        ir.rebuild_connectivity();
        return ir;
    };
    // conv 权重 [out=2, in*k*k=2] 填单位阵、bias 置 0 ⇒ y = x 位级拷贝
    auto bind_identity_conv = [](ExecPlan& plan) {
        for (size_t i = 0; i < plan.nodes.size(); ++i) {
            if (plan.nodes[i].name != "conv_1") continue;
            const auto params = plan.operators[i]->parameters();
            if (params.size() < 2) return false;
            auto& w = params[0]->value().values();
            auto& b = params[1]->value().values();
            if (w.size() != 4 || b.size() != 2) return false;
            std::fill(w.begin(), w.end(), 0.0f);
            std::fill(b.begin(), b.end(), 0.0f);
            w[0] = 1.0f;  // out 0 ← in 0
            w[3] = 1.0f;  // out 1 ← in 1
            return true;
        }
        return false;
    };

    v3c::CompileOptions o;
    o.thread_budget = 2;

    auto r_keep = v3c::compile(make_bn_ir(1e-5), reg, o);
    const ExecPlan* p_keep = ok_plan(r_keep);
    DEBUG_ASSERT_TRUE(p_keep != nullptr);
    if (!p_keep) return;
    DEBUG_EXPECT_EQ(p_keep->nodes.size(), static_cast<size_t>(2));  // conv + bn

    // infer 计划 ⇒ eval：BN 必须已置推理态，否则输出由 batch 统计主导（与 eps 无关）
    size_t bn_idx = p_keep->nodes.size();
    for (size_t i = 0; i < p_keep->nodes.size(); ++i) {
        if (p_keep->nodes[i].name == "bn_1") bn_idx = i;
    }
    DEBUG_ASSERT_TRUE(bn_idx < p_keep->nodes.size());
    if (bn_idx >= p_keep->nodes.size()) return;
    auto& bn_keep =
        static_cast<operators::BatchNormOperator&>(*p_keep->operators[bn_idx]);
    DEBUG_EXPECT_FALSE(bn_keep.training());
    DEBUG_EXPECT_EQ(bn_keep.running_mean().size(), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(bn_keep.running_var().size(), static_cast<size_t>(2));
    if (bn_keep.running_mean().size() == 2 && bn_keep.running_var().size() == 2) {
        // plan 内 running 统计 = IR 声明值（0/1），推理式才与 eps 口径一致
        DEBUG_EXPECT_TRUE(bn_keep.running_mean()[0] == 0.0f &&
                          bn_keep.running_mean()[1] == 0.0f);
        DEBUG_EXPECT_TRUE(bn_keep.running_var()[0] == 1.0f &&
                          bn_keep.running_var()[1] == 1.0f);
    }

    auto r_fold = v3c::compile(make_bn_ir(0.0), reg, o);
    const ExecPlan* p_fold = ok_plan(r_fold);
    DEBUG_ASSERT_TRUE(p_fold != nullptr);
    if (!p_fold) return;
    DEBUG_EXPECT_EQ(p_fold->nodes.size(), static_cast<size_t>(1));  // BN 已折叠

    DEBUG_EXPECT_TRUE(bind_identity_conv(r_keep.value()));
    DEBUG_EXPECT_TRUE(bind_identity_conv(r_fold.value()));

    // 确定性输入 1×2×2×2（LCG，同 t9 口径）
    std::vector<float> data(8);
    std::uint32_t s = 20261114u;
    for (auto& x : data) {
        s = s * 1664525u + 1013904223u;
        x = (static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f - 0.5f) * 2.0f;
    }
    const Tensor input({1, 2, 2, 2}, data);

    v3run::Interpreter interp_keep(*p_keep);
    v3run::Interpreter interp_fold(*p_fold);
    auto out_keep = interp_keep.forward({input});
    auto out_fold = interp_fold.forward({input});
    DEBUG_ASSERT_TRUE(out_keep.ok() && out_fold.ok());
    if (!out_keep.ok() || !out_fold.ok()) {
        std::cout << "[bn_bits] forward 失败: "
                  << (out_keep.ok() ? out_fold.message() : out_keep.message())
                  << std::endl;
        return;
    }
    const Tensor& a = out_keep.value()[0];
    const Tensor& b = out_fold.value()[0];
    DEBUG_ASSERT_TRUE(a.size() == b.size() && a.size() == input.size());
    if (a.size() != b.size() || a.size() != input.size()) return;

    size_t diff = 0;
    size_t first_i = 0;
    std::uint32_t first_keep = 0;
    std::uint32_t first_fold = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        std::uint32_t ua = 0;
        std::uint32_t ub = 0;
        std::memcpy(&ua, a.data() + i, sizeof(float));
        std::memcpy(&ub, b.data() + i, sizeof(float));
        if (ua != ub) {
            if (diff == 0) {
                first_i = i;
                first_keep = ua;
                first_fold = ub;
            }
            ++diff;
        }
    }
    // 折叠（eps=0）与保留（eps=1e-5）位级不等：折叠会破坏 C2
    DEBUG_EXPECT_GT(diff, static_cast<size_t>(0));
    DEBUG_EXPECT_TRUE(std::memcmp(a.data(), b.data(),
                                  a.size() * sizeof(float)) != 0);
    // 折叠臂 = 单位卷积输出 = 输入位级（差异只能来自被折叠的 BN eps）
    DEBUG_EXPECT_EQ(std::memcmp(b.data(), input.data(),
                                input.size() * sizeof(float)),
                    0);
    // 差异幅度必须由 eps 决定：eval 下 keep = fold / sqrt(1+1e-5) ⇒ 相对差 ≈ 5e-6。
    // 训练态 BN（batch 统计）会给出 ~0.24 的相对差 ⇒ eval 未生效时此断言大声失败。
    const double fold_f = static_cast<double>(b.data()[first_i]);
    DEBUG_ASSERT_TRUE(first_i < a.size() && fold_f != 0.0);
    double rel_diff = 0.0;
    if (first_i < a.size() && fold_f != 0.0) {
        rel_diff =
            std::fabs(static_cast<double>(a.data()[first_i]) - fold_f) /
            std::fabs(fold_f);
    }
    DEBUG_EXPECT_LT(rel_diff, 1e-4);
    std::cout << "[bn_bits] nodes keep=" << p_keep->nodes.size()
              << " fold=" << p_fold->nodes.size() << " diff=" << diff << "/"
              << a.size() << " first i=" << first_i << " keep=0x" << std::hex
              << first_keep << " fold=0x" << first_fold << std::dec
              << " rel=" << rel_diff << " (expected keep~0x3f3f4981)"
              << " bn_training=" << (bn_keep.training() ? 1 : 0) << std::endl;

    // F1.3：BN running 统计按 IR 参数槽注入。bind_weights 只搬 parameters()（gamma/beta），
    // running 统计不是参数槽；compile() 在实例化后按 IR 声明注入。非缺省值必须真的进入
    // plan 算子（此前 IR 声明会被 setup 忽略，仅因缺省 0/1 与 IR 巧合一致）。
    {
        Ir ir = make_bn_ir(1e-5);
        size_t bn_i = ir.nodes.size();
        for (size_t i = 0; i < ir.nodes.size(); ++i) {
            if (ir.nodes[i].name == "bn_1") bn_i = i;
        }
        DEBUG_ASSERT_TRUE(bn_i < ir.nodes.size());
        if (bn_i >= ir.nodes.size()) return;
        ir.nodes[bn_i].params["running_mean"] = DL({0.5, 0.5});
        ir.nodes[bn_i].params["running_var"] = DL({2.0, 2.0});
        auto rr = v3c::compile(ir, reg, o);
        const ExecPlan* pr = ok_plan(rr);
        DEBUG_ASSERT_TRUE(pr != nullptr);
        if (pr) {
            DEBUG_EXPECT_EQ(pr->nodes.size(), static_cast<size_t>(2));  // 非恒等 ⇒ BN 保留
            size_t bn_p = pr->nodes.size();
            for (size_t i = 0; i < pr->nodes.size(); ++i) {
                if (pr->nodes[i].name == "bn_1") bn_p = i;
            }
            DEBUG_ASSERT_TRUE(bn_p < pr->nodes.size());
            if (bn_p < pr->nodes.size()) {
                auto& bn_seed =
                    static_cast<operators::BatchNormOperator&>(*pr->operators[bn_p]);
                DEBUG_EXPECT_EQ(bn_seed.running_mean().size(),
                                static_cast<size_t>(2));
                DEBUG_EXPECT_EQ(bn_seed.running_var().size(),
                                static_cast<size_t>(2));
                if (bn_seed.running_mean().size() == 2 &&
                    bn_seed.running_var().size() == 2) {
                    DEBUG_EXPECT_TRUE(bn_seed.running_mean()[0] == 0.5f &&
                                      bn_seed.running_mean()[1] == 0.5f);
                    DEBUG_EXPECT_TRUE(bn_seed.running_var()[0] == 2.0f &&
                                      bn_seed.running_var()[1] == 2.0f);
                }
                std::cout << "[bn_stats] seeded mean=0.5 var=2.0 from IR params"
                          << std::endl;
            }
        }
    }
}

// ── P1：DFL anchor 参数内联（唯一消费者 + 端口重编号） ─────────────────────
DEBUG_TEST_F(compile_fixture, constant_fold_dfl_anchor_inlined) {
    auto reg = make_reg();
    Ir ir = make_anchor_ir();
    auto r = v3c::compile(ir, reg);
    const ExecPlan* p = ok_plan(r);
    DEBUG_ASSERT_TRUE(p != nullptr);
    if (!p) return;

    DEBUG_EXPECT_EQ(p->nodes.size(), static_cast<size_t>(2));
    const PlanNode* det = nullptr;
    for (const auto& n : p->nodes) {
        if (n.name == "detect_1") det = &n;
        DEBUG_EXPECT_TRUE(n.name != "dfl_anchor");
    }
    DEBUG_ASSERT_TRUE(det != nullptr);
    if (!det) return;
    // 端口重编号后仅剩一个输入
    DEBUG_EXPECT_EQ(det->inputs.size(), static_cast<size_t>(1));
    DEBUG_EXPECT_STREQ(det->inputs.at("input_00").c_str(), "v_conv_1");
    // payload 并入 params
    DEBUG_EXPECT_TRUE(det->params.count("dfl_anchor") == 1);
    const auto* dl = std::get_if<std::vector<double>>(
        &det->params.at("dfl_anchor"));
    DEBUG_ASSERT_TRUE(dl != nullptr);
    if (dl) {
        DEBUG_EXPECT_EQ(dl->size(), static_cast<size_t>(4));
        DEBUG_EXPECT_TRUE((*dl)[0] == 0.5 && (*dl)[3] == 3.5);
    }
    for (const auto& v : p->values) {
        DEBUG_EXPECT_TRUE(v.name != "v_anchor");
    }
    std::cout << "[fold] DFL anchor inlined into detect_1" << std::endl;
}

// ── P3：融合只由注册表驱动（同一 IR、两个注册表 ⇒ 两种图） ─────────────────
DEBUG_TEST_F(compile_fixture, fusion_only_from_registry) {
    Ir ir = make_cbs_ir(/*identity_bn=*/false);  // 非恒等 ⇒ P1 不干扰

    auto reg_plain = make_reg(false);
    auto reg_fused = make_reg(true);
    DEBUG_EXPECT_TRUE(reg_plain.rule_set_version() !=
                      reg_fused.rule_set_version());

    // T9 前置 D 契约：P3 融合 pass 由 CompileOptions::enable_fusion 显式启用（缺省 false，
    // 保证未融合 plan 形态/plan_hash 守恒；见 compile.h 与 parity.md §7）。此处显式开启，
    // 断言语义不变：注册表里有规则 + 开关开 ⇒ 折成 conv_bn_silu。
    v3c::CompileOptions off;  // enable_fusion 缺省 false
    auto ra = v3c::compile(ir, reg_plain, off);
    const ExecPlan* pa = ok_plan(ra);
    DEBUG_ASSERT_TRUE(pa != nullptr);
    if (!pa) return;
    DEBUG_EXPECT_EQ(pa->nodes.size(), static_cast<size_t>(4));
    for (const auto& n : pa->nodes) {
        DEBUG_EXPECT_TRUE(n.op_key != "conv_bn_silu");
    }

    v3c::CompileOptions on = off;
    on.enable_fusion = true;
    auto rb = v3c::compile(ir, reg_fused, on);
    const ExecPlan* pb = ok_plan(rb);
    DEBUG_ASSERT_TRUE(pb != nullptr);
    if (!pb) return;
    // conv/bn 消失，末端名 silu_1 承载 conv_bn_silu
    DEBUG_EXPECT_EQ(pb->nodes.size(), static_cast<size_t>(2));
    const PlanNode* fused = nullptr;
    const PlanNode* up = nullptr;
    for (const auto& n : pb->nodes) {
        if (n.name == "silu_1") fused = &n;
        if (n.name == "up_1") up = &n;
    }
    DEBUG_ASSERT_TRUE(fused != nullptr && up != nullptr);
    if (!fused || !up) return;
    DEBUG_EXPECT_STREQ(fused->op_key.c_str(), "conv_bn_silu");
    // 链首输入接管、下游路由不变
    DEBUG_EXPECT_STREQ(fused->inputs.at("input_00").c_str(), "input");
    DEBUG_EXPECT_STREQ(up->inputs.at("input_00").c_str(), "v_silu_1");
    // 中间 value 已清除
    for (const auto& v : pb->values) {
        DEBUG_EXPECT_TRUE(v.name != "v_conv_1" && v.name != "v_bn_1");
    }
    DEBUG_EXPECT_TRUE(pa->plan_hash() != pb->plan_hash());
    std::cout << "[fusion] plain=" << pa->nodes.size()
              << " nodes, with-rule=" << pb->nodes.size()
              << " nodes, hash " << pa->plan_hash() << " vs "
              << pb->plan_hash() << std::endl;
}

// ── P4：显式 bridge 物化，零隐式插入 ───────────────────────────────────────
DEBUG_TEST_F(compile_fixture, bridge_explicit_no_implicit) {
    auto reg = make_reg();
    {
        v3reg::BridgeDesc bd;
        bd.key = "layout.image_to_sequence";
        bd.description = "nchw -> sequence";
        bd.from_layout = Layout::nchw;
        bd.to_layout = Layout::sequence;
        DEBUG_ASSERT_TRUE(reg.register_bridge(std::move(bd)).ok());

        Ir ir = make_bridge_ir();
        auto r = v3c::compile(ir, reg);
        const ExecPlan* p = ok_plan(r);
        DEBUG_ASSERT_TRUE(p != nullptr);
        if (!p) return;
        DEBUG_EXPECT_EQ(p->bridges.size(), static_cast<size_t>(1));
        DEBUG_EXPECT_STREQ(p->bridges[0].name.c_str(), "br_1");
        DEBUG_EXPECT_STREQ(p->bridges[0].bridge_key.c_str(),
                           "layout.image_to_sequence");
        DEBUG_EXPECT_STREQ(p->bridges[0].input.c_str(), "v_conv_1");
        DEBUG_EXPECT_STREQ(p->bridges[0].output.c_str(), "v_seq_1");
        // 桥不进执行节点列表（T2 解释器不执行桥）
        DEBUG_EXPECT_EQ(p->nodes.size(), static_cast<size_t>(2));
        for (const auto& n : p->nodes) {
            DEBUG_EXPECT_TRUE(n.name != "br_1");
        }
        // 规范化文本可见（取证）
        const std::string text = p->canonical_json();
        DEBUG_EXPECT_TRUE(text.find("br_1") != std::string::npos);
        DEBUG_EXPECT_TRUE(text.find("layout.image_to_sequence") !=
                          std::string::npos);
        std::cout << "[bridge] 1 explicit bridge materialized" << std::endl;
    }
    {
        // 无桥 IR：计划零桥（编译器不合成）
        Ir ir = make_cbs_ir(false);
        auto r = v3c::compile(ir, reg);
        const ExecPlan* p = ok_plan(r);
        DEBUG_ASSERT_TRUE(p != nullptr);
        if (!p) return;
        DEBUG_EXPECT_EQ(p->bridges.size(), static_cast<size_t>(0));
    }
}

// ── P5/P6：位图预算区分 + 删除重建 + 调度一致 ──────────────────────────────
DEBUG_TEST_F(compile_fixture, bitmap_budget_and_rebuild) {
    auto reg = make_reg();
    Ir ir = make_big_conv_ir();

    v3c::CompileOptions o1;
    o1.thread_budget = 1;
    auto r1 = v3c::compile(ir, reg, o1);
    const ExecPlan* p1 = ok_plan(r1);
    DEBUG_ASSERT_TRUE(p1 != nullptr);
    if (!p1) return;

    v3c::CompileOptions o8;
    o8.thread_budget = 8;
    auto r8 = v3c::compile(ir, reg, o8);
    const ExecPlan* p8 = ok_plan(r8);
    DEBUG_ASSERT_TRUE(p8 != nullptr);
    if (!p8) return;

    DEBUG_EXPECT_EQ(p1->bitmap.thread_budget, 1);
    DEBUG_EXPECT_EQ(p8->bitmap.thread_budget, 8);
    for (const auto& e : p1->bitmap.entries) {
        DEBUG_EXPECT_EQ(e.blocks, 1);  // 预算 1 ⇒ 恒 1 块
    }
    DEBUG_EXPECT_EQ(p8->bitmap.entries[0].blocks, 8);  // 180 块需求 → clamp 8
    DEBUG_EXPECT_TRUE(p1->bitmap_version != p8->bitmap_version);
    DEBUG_EXPECT_TRUE(p1->plan_hash() != p8->plan_hash());
    DEBUG_EXPECT_TRUE(p1->cache_key() != p8->cache_key());

    // C10 删除重建：从 plan 结构重派生 ⇒ 同预算同版本
    Bitmap rebuilt = derive_bitmap(p1->nodes, p1->values, 1);
    DEBUG_EXPECT_STREQ(rebuilt.version.c_str(), p1->bitmap.version.c_str());
    Bitmap rebuilt8 = derive_bitmap(p1->nodes, p1->values, 8);
    DEBUG_EXPECT_TRUE(rebuilt8.version != rebuilt.version);

    // 调度与位图逐条一致
    DEBUG_EXPECT_EQ(p1->schedule.size(), p1->bitmap.entries.size());
    for (size_t i = 0; i < p1->schedule.size(); ++i) {
        DEBUG_EXPECT_STREQ(p1->schedule[i].node.c_str(),
                           p1->bitmap.entries[i].node.c_str());
        DEBUG_EXPECT_EQ(p1->schedule[i].blocks, p1->bitmap.entries[i].blocks);
        DEBUG_EXPECT_EQ(p1->schedule[i].width, p1->bitmap.entries[i].width);
        DEBUG_EXPECT_EQ(p1->schedule[i].cost, p1->bitmap.entries[i].cost);
    }
    std::cout << "[bitmap] budget1=" << p1->bitmap_version
              << " budget8=" << p8->bitmap_version
              << " blocks " << p1->bitmap.entries[0].blocks << " vs "
              << p8->bitmap.entries[0].blocks << std::endl;
}

// ── P7：内存计划（生命周期 / 别名 / 峰值 / 动态槽） ────────────────────────
DEBUG_TEST_F(compile_fixture, memory_plan_lifecycle_and_alias) {
    auto reg = make_reg();
    v3c::CompileOptions o;
    o.thread_budget = 4;

    {
        Ir ir = make_chain3_ir(/*dynamic_mid=*/false);
        auto r = v3c::compile(ir, reg, o);
        const ExecPlan* p = ok_plan(r);
        DEBUG_ASSERT_TRUE(p != nullptr);
        if (!p) return;

        const MemorySlot* in = slot_of(*p, "input");
        const MemorySlot* s1 = slot_of(*p, "v1");
        const MemorySlot* s2 = slot_of(*p, "v2");
        const MemorySlot* s3 = slot_of(*p, "v3");
        DEBUG_ASSERT_TRUE(in && s1 && s2 && s3);
        if (!in || !s1 || !s2 || !s3) return;

        // 生命周期（步 = 节点下标）
        DEBUG_EXPECT_EQ(in->first_step, -1);
        DEBUG_EXPECT_EQ(in->last_step, 0);
        DEBUG_EXPECT_EQ(s1->first_step, 0);
        DEBUG_EXPECT_EQ(s1->last_step, 1);
        DEBUG_EXPECT_EQ(s2->first_step, 1);
        DEBUG_EXPECT_EQ(s2->last_step, 2);
        DEBUG_EXPECT_EQ(s3->first_step, 2);
        DEBUG_EXPECT_EQ(s3->last_step, 2);

        // 尺寸与峰值核算（f32）
        DEBUG_EXPECT_EQ(in->size_bytes, static_cast<std::int64_t>(192));
        DEBUG_EXPECT_EQ(s1->size_bytes, static_cast<std::int64_t>(512));
        DEBUG_EXPECT_EQ(s2->size_bytes, static_cast<std::int64_t>(1024));
        DEBUG_EXPECT_EQ(s3->size_bytes, static_cast<std::int64_t>(512));
        // slots[] 每 value 一条（4 条）；实际 arena 槽 = 3：
        // input(192) + v1(512) + v2(1024)；v3 与 v1 同尺寸且生命周期不重叠 ⇒ 复用
        DEBUG_EXPECT_EQ(p->memory.slots.size(), static_cast<size_t>(4));
        {
            std::vector<int> distinct;
            for (const auto& sl : p->memory.slots) distinct.push_back(sl.slot);
            std::sort(distinct.begin(), distinct.end());
            distinct.erase(std::unique(distinct.begin(), distinct.end()),
                           distinct.end());
            DEBUG_EXPECT_EQ(distinct.size(), static_cast<size_t>(3));
        }
        DEBUG_EXPECT_EQ(s3->slot, s1->slot);
        bool alias_seen = false;
        for (const auto& a : p->memory.aliases) {
            if (a.first == "v3") {
                alias_seen = true;
                DEBUG_EXPECT_EQ(a.second, s1->slot);
            }
        }
        DEBUG_EXPECT_TRUE(alias_seen);
        DEBUG_EXPECT_EQ(p->memory.peak_bytes, static_cast<std::int64_t>(1536));
        DEBUG_EXPECT_EQ(p->memory.arena_bytes, static_cast<std::int64_t>(1728));

        // 确定性：重建同计划
        auto r2 = v3c::compile(ir, reg, o);
        DEBUG_ASSERT_TRUE(r2.ok());
        if (r2.ok()) DEBUG_EXPECT_STREQ(r2.value().plan_hash().c_str(),
                                        p->plan_hash().c_str());
        std::cout << "[memory] slots=" << p->memory.slots.size()
                  << " peak=" << p->memory.peak_bytes
                  << " arena=" << p->memory.arena_bytes << std::endl;
    }
    {
        // 动态轴（-1）：登记为 dynamic 槽、不参与峰值核算
        Ir ir = make_chain3_ir(/*dynamic_mid=*/true);
        auto r = v3c::compile(ir, reg, o);
        const ExecPlan* p = ok_plan(r);
        DEBUG_ASSERT_TRUE(p != nullptr);
        if (!p) return;
        const MemorySlot* s2 = slot_of(*p, "v2");
        DEBUG_ASSERT_TRUE(s2 != nullptr);
        if (!s2) return;
        DEBUG_EXPECT_TRUE(s2->dynamic);
        DEBUG_EXPECT_EQ(s2->size_bytes, static_cast<std::int64_t>(0));
        DEBUG_EXPECT_EQ(p->memory.peak_bytes, static_cast<std::int64_t>(704));
        DEBUG_EXPECT_EQ(p->memory.arena_bytes, static_cast<std::int64_t>(704));
        std::cout << "[memory] dynamic mid: peak=" << p->memory.peak_bytes
                  << " arena=" << p->memory.arena_bytes << std::endl;
    }
}

// ── P8：train|infer 编译变体（C11） + 缓存键三元组（C12） ───────────────────
DEBUG_TEST_F(compile_fixture, variant_infer_train_distinct) {
    auto reg = make_reg();
    Ir ir = make_cbs_ir(false);
    v3c::CompileOptions o;
    o.thread_budget = 4;

    auto ri = v3c::compile(ir, reg, o);
    const ExecPlan* pi = ok_plan(ri);
    DEBUG_ASSERT_TRUE(pi != nullptr);
    if (!pi) return;

    o.variant = PlanVariant::train;
    auto rt = v3c::compile(ir, reg, o);
    const ExecPlan* pt = ok_plan(rt);
    DEBUG_ASSERT_TRUE(pt != nullptr);
    if (!pt) return;

    DEBUG_EXPECT_TRUE(pi->plan_hash() != pt->plan_hash());  // 可区分
    DEBUG_EXPECT_TRUE(pi->canonical_json().find("\"infer\"") !=
                      std::string::npos);
    DEBUG_EXPECT_TRUE(pt->canonical_json().find("\"train\"") !=
                      std::string::npos);
    DEBUG_EXPECT_TRUE(pi->backward_order.empty());
    DEBUG_EXPECT_EQ(pt->backward_order.size(), pi->nodes.size());
    if (pt->backward_order.size() == pi->nodes.size()) {
        for (size_t i = 0; i < pt->backward_order.size(); ++i) {
            DEBUG_EXPECT_STREQ(pt->backward_order[i].c_str(),
                               pi->nodes[pi->nodes.size() - 1 - i].name.c_str());
        }
    }
    // C12 缓存键固定为三元组（变体由 plan_hash 区分，不进缓存键）
    DEBUG_EXPECT_STREQ(pi->cache_key().c_str(),
                       (pi->ir_hash + "|" + pi->rule_set_version + "|" +
                        pi->bitmap_version)
                           .c_str());
    DEBUG_EXPECT_STREQ(pi->cache_key().c_str(), pt->cache_key().c_str());
    std::cout << "[variant] infer=" << pi->plan_hash()
              << " train=" << pt->plan_hash() << std::endl;
}

// ── P2：权重重排逐位（恒等 memcmp==0 + 非恒等轴置换金标） ───────────────────
DEBUG_TEST_F(compile_fixture, weight_reorder_bitwise) {
    auto reg = make_reg();
    Ir ir = make_cbs_ir(false);
    v3c::CompileOptions o;
    o.thread_budget = 4;

    // 源算子：再编译一份并填确定性权重
    auto rs = v3c::compile(ir, reg, o);
    const ExecPlan* src = ok_plan(rs);
    DEBUG_ASSERT_TRUE(src != nullptr);
    if (!src) return;
    ExecPlan& src_mut = rs.value();
    uint32_t s = 42u;
    for (auto& op : src_mut.operators) {
        for (Parameter* prm : op->parameters()) {
            if (!prm) continue;
            auto& vals = prm->value().values();
            for (size_t i = 0; i < vals.size(); ++i) {
                s = s * 1664525u + 1013904223u;
                vals[i] = static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f;
            }
        }
    }
    std::vector<std::string> src_names;
    for (const auto& n : src_mut.nodes) src_names.push_back(n.name);

    // 恒等路径：逐字节拷贝
    auto rd = v3c::compile(ir, reg, o);
    DEBUG_ASSERT_TRUE(rd.ok());
    if (!rd.ok()) return;
    auto br = v3c::bind_weights(rd.value(), src_names, src_mut.operators);
    DEBUG_ASSERT_TRUE(br.ok());
    if (!br.ok()) {
        std::cout << "[bind 失败] " << br.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_EQ(br.value().nodes_bound, static_cast<int>(src_mut.nodes.size()));
    DEBUG_EXPECT_EQ(br.value().tensors_permuted, static_cast<size_t>(0));
    DEBUG_EXPECT_GT(br.value().elements_copied, static_cast<size_t>(0));

    size_t memcmp_fail = 0;
    size_t compared = 0;
    for (size_t i = 0; i < rd.value().nodes.size(); ++i) {
        auto dp = rd.value().operators[i]->parameters();
        auto sp = src_mut.operators[i]->parameters();
        DEBUG_EXPECT_EQ(dp.size(), sp.size());
        for (size_t j = 0; j < dp.size() && j < sp.size(); ++j) {
            const Tensor& a = dp[j]->value();
            const Tensor& b = sp[j]->value();
            if (a.size() != b.size()) { ++memcmp_fail; continue; }
            if (a.size() == 0) continue;
            ++compared;
            if (std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) != 0) {
                ++memcmp_fail;
            }
        }
    }
    DEBUG_EXPECT_GT(compared, static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(memcmp_fail, static_cast<size_t>(0));
    std::cout << "[reorder] identity memcmp_fail=" << memcmp_fail
              << " tensors=" << compared << std::endl;

    // 非恒等：conv 权重为 2D [out, in*k*k]（GEMM 矩阵），声明轴置换 {1,0}
    // ⇒ 落位为 [in*k*k, out]（转置布局）
    v3c::CompileOptions o2 = o;
    o2.weight_axis_perm["conv2d"] = {1, 0};
    auto rp = v3c::compile(ir, reg, o2);
    DEBUG_ASSERT_TRUE(rp.ok());
    if (!rp.ok()) return;
    const PlanNode* conv_node = nullptr;
    for (const auto& n : rp.value().nodes) {
        if (n.name == "conv_1") conv_node = &n;
    }
    DEBUG_ASSERT_TRUE(conv_node != nullptr);
    if (!conv_node) return;
    DEBUG_EXPECT_EQ(conv_node->weight_axis_perm.size(), static_cast<size_t>(2));

    auto brp = v3c::bind_weights(rp.value(), src_names, src_mut.operators);
    DEBUG_ASSERT_TRUE(brp.ok());
    if (!brp.ok()) {
        std::cout << "[bind2 失败] " << brp.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_EQ(brp.value().tensors_permuted, static_cast<size_t>(1));

    // 金标：dst[i,j] == src[j,i]（conv 参数 0 = 2D 权重；偏置 rank1 不匹配置换长度 ⇒ 恒等）
    {
        size_t idx = 0;
        for (const auto& n : rp.value().nodes) {
            if (n.name == "conv_1") break;
            ++idx;
        }
        auto dp = rp.value().operators[idx]->parameters();
        auto sp = src_mut.operators[idx]->parameters();
        DEBUG_ASSERT_TRUE(!dp.empty() && !sp.empty());
        if (dp.empty() || sp.empty()) return;
        const Tensor& dst = dp[0]->value();
        const Tensor& srcw = sp[0]->value();
        DEBUG_EXPECT_EQ(dst.shape().size(), static_cast<size_t>(2));
        DEBUG_EXPECT_EQ(srcw.shape().size(), static_cast<size_t>(2));
        const size_t kOut = 8, kInKK = 3 * 3 * 3;  // kOut=8, in*k*k=27
        DEBUG_EXPECT_EQ(dst.shape()[0], kInKK);
        DEBUG_EXPECT_EQ(dst.shape()[1], kOut);
        DEBUG_EXPECT_EQ(srcw.shape()[0], kOut);
        DEBUG_EXPECT_EQ(srcw.shape()[1], kInKK);
        size_t wrong = 0;
        for (size_t i = 0; i < kInKK; ++i) {
            for (size_t j = 0; j < kOut; ++j) {
                if (dst.values()[i * kOut + j] != srcw.values()[j * kInKK + i]) {
                    ++wrong;
                }
            }
        }
        DEBUG_EXPECT_EQ(wrong, static_cast<size_t>(0));
        // 偏置恒等（rank 不匹配置换长度）
        if (dp.size() > 1 && sp.size() > 1) {
            const Tensor& db = dp[1]->value();
            const Tensor& sb = sp[1]->value();
            DEBUG_EXPECT_EQ(db.size(), sb.size());
            if (db.size() == sb.size() && db.size() > 0) {
                DEBUG_EXPECT_EQ(std::memcmp(db.data(), sb.data(),
                                            db.size() * sizeof(float)),
                                0);
            }
        }
        std::cout << "[reorder] transpose wrong=" << wrong << std::endl;
    }

    // 缺名源：确定性拒绝
    std::vector<std::string> bad_names = src_names;
    bad_names[0] = "no_such_node";
    auto rb = v3c::bind_weights(rd.value(), bad_names, src_mut.operators);
    DEBUG_EXPECT_FALSE(rb.ok());
    if (!rb.ok()) {
        DEBUG_EXPECT_TRUE(rb.message().find("V3W1001") != std::string::npos);
    }
}

// ── 前置校验闸门：未注册算子 ⇒ V3C1001 确定性拒绝 ──────────────────────────
DEBUG_TEST_F(compile_fixture, prevalidate_rejects_unknown_op) {
    auto reg = make_reg();
    Ir ir = make_cbs_ir(false);
    ir.nodes[0].op_key = "no_such_op";
    auto r = v3c::compile(ir, reg);
    DEBUG_EXPECT_FALSE(r.ok());
    if (!r.ok()) {
        DEBUG_EXPECT_TRUE(r.message().find("V3C1001") != std::string::npos);
        DEBUG_EXPECT_TRUE(r.message().find("unknown_op") != std::string::npos);
        std::cout << "[prevalidate] rejected with V3C1001" << std::endl;
    }
}

// ── T2 前置 (a)：BN running 统计非 0/1 回填（evaluate 态真实统计） ───────────
// 目的：office 的 7 个 BN running 统计恰为 0/1，位级门不能证明「非缺省回填」生效；
// 本用例用合成 IR 的 0.2/1.1 统计，断言 bind_weights 把参照算子的非缺省统计搬进
// 计划算子（覆盖「回填优先级高于算子缺省 0/1」）。
DEBUG_TEST_F(compile_fixture, bn_running_nondefault_bind_backfill) {
    auto reg = make_reg();
    v3c::CompileOptions o;
    o.thread_budget = 4;

    // 源计划：IR 声明非缺省统计 ⇒ compile 的参数槽注入生效
    auto src_r = v3c::compile(make_cbs_ir(false), reg, o);
    DEBUG_ASSERT_TRUE(src_r.ok());
    if (!src_r.ok()) return;
    // 目标计划：IR 不声明 running 统计 ⇒ 算子缺省 0/1
    Ir dst_ir;
    dst_ir.name = "bn_only";
    Value in;
    in.name = "input";
    in.kind = ValueKind::input;
    dst_ir.values.push_back(in);
    Value outv;
    outv.name = "v_bn_1";
    outv.kind = ValueKind::activation;
    outv.producer = "bn_1";
    dst_ir.values.push_back(outv);
    Node bn;
    bn.name = "bn_1";
    bn.op_key = "batch_norm";
    bn.params = {{"num_features", I(8)}};
    bn.inputs = {{"input_00", "input"}};
    bn.outputs = {{"output_00", "v_bn_1"}};
    dst_ir.nodes = {bn};
    dst_ir.outputs = {"v_bn_1"};
    dst_ir.rebuild_connectivity();
    auto dst_r = v3c::compile(dst_ir, reg, o);
    DEBUG_ASSERT_TRUE(dst_r.ok());
    if (!dst_r.ok()) return;

    auto* dst_bn = dynamic_cast<operators::BatchNormOperator*>(
        dst_r.value().operators.front().get());
    auto* src_bn = dynamic_cast<operators::BatchNormOperator*>(
        src_r.value().operators[1].get());
    DEBUG_ASSERT_TRUE(dst_bn != nullptr && src_bn != nullptr);
    if (!dst_bn || !src_bn) return;
    // 回填前：缺省 0/1
    DEBUG_EXPECT_EQ(dst_bn->running_mean().size(), static_cast<size_t>(8));
    DEBUG_EXPECT_EQ(dst_bn->running_var().size(), static_cast<size_t>(8));
    for (float v : dst_bn->running_mean()) DEBUG_EXPECT_EQ(v, 0.0f);
    for (float v : dst_bn->running_var()) DEBUG_EXPECT_EQ(v, 1.0f);
    // 源统计确实非缺省（0.2 / 1.1）
    DEBUG_EXPECT_TRUE(src_bn->running_mean().size() == 8);
    DEBUG_EXPECT_TRUE(src_bn->running_mean()[0] == 0.2f);
    DEBUG_EXPECT_TRUE(src_bn->running_var()[0] == 1.1f);

    std::vector<std::string> src_names;
    for (const auto& n : src_r.value().nodes) src_names.push_back(n.name);
    auto br = v3c::bind_weights(dst_r.value(), src_names, src_r.value().operators);
    DEBUG_ASSERT_TRUE(br.ok());
    if (!br.ok()) {
        std::cout << "[bn_backfill] bind 失败: " << br.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_EQ(std::memcmp(dst_bn->running_mean().data(),
                                src_bn->running_mean().data(),
                                8 * sizeof(float)),
                    0);
    DEBUG_EXPECT_EQ(std::memcmp(dst_bn->running_var().data(),
                                src_bn->running_var().data(),
                                8 * sizeof(float)),
                    0);
    std::cout << "[bn_backfill] mean[0]=" << dst_bn->running_mean()[0]
              << " var[0]=" << dst_bn->running_var()[0]
              << " src=" << src_bn->running_mean()[0] << "/" << src_bn->running_var()[0]
              << std::endl;
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
