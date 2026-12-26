// test_v3_pose_train.cpp - T2：v3 pose 训练链（D8 探针 / kpt 任务入口 / kpt 损失梯度 / 真实数据 e2e）
//
// 覆盖：
//   1) D8 探针：pose 预设经 lower_json_config 后仍是一个 pose_head 复合算子节点（三输入），
//      不是拆开的标准算子序列；训练图里 pose_head 与 detect_head 并存；
//   2) kpt 任务过 compile_train 入口（V3TR1001 不触发），计划含 loss_det 与 loss_kpt；
//   3) kpt 损失（v3/loss 类条件 + vis 概率口径）解析梯度与中心差分对拍；
//   4) 辣椒苗 DSWY 真实数据 e2e：EpochStats 序列、loss 趋势、kpt 指标、nan_grad_count=0、
//      同 seed 两实例逐位一致。真实数据缺失时本用例打印 SKIP 行（其余用例照跑）。

#include "debug/test.hpp"

#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/config/yolov8_pose_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/data/dswy_dataset.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/json/frontend_json.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/multitask.h"
#include "AI/neural_network/v3/loss/loss.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/train/train_plan.h"
#include "AI/neural_network/v3/train/train_runner.h"
#include "AI/neural_network/v3/train/trainer.h"
#include "AI/neural_network/v3/run/train_session.h"
#include "AI/neural_network/gpu/compute_io.h"
#include "AI/neural_network/gpu/gpu_tensor.h"
#include "AI/neural_network/operators/pose_head_operator.h"
#include "rhi/fp16_env.h"
#include "parser/dswy/dswy_codec.h"
#include "parser/dswy/dswy_validator.h"
#include "rhi/force_register_all.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#ifndef SOURCE_DIR
#define SOURCE_DIR "."
#endif

using namespace AI::neural_network;
namespace v3 = AI::neural_network::v3;
namespace v3loss = AI::neural_network::v3::loss;
namespace v3train = AI::neural_network::v3::train;
namespace v3compile = AI::neural_network::v3::compile;
namespace v3reg = AI::neural_network::v3::registry;
namespace v3front = AI::neural_network::v3::frontend;
using v3::Ir;
using v3::Node;
using v3::Task;

namespace {

float det(std::size_t seed) {
    return static_cast<float>(std::sin(static_cast<double>(seed) * 0.173 + 0.7));
}

std::filesystem::path chili_path() {
    const std::string rel =
        std::string(SOURCE_DIR) +
        reinterpret_cast<const char*>(
            u8"/examples/model/res/datasets/辣椒苗/annotations/instances.json");
    return std::filesystem::u8path(rel);
}
std::filesystem::path chili_images() {
    const std::string rel =
        std::string(SOURCE_DIR) +
        reinterpret_cast<const char*>(u8"/examples/model/res/datasets/辣椒苗/images");
    return std::filesystem::u8path(rel);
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
        why = std::string("后端不是 directx12（实际 ") + compute::backend_label(ctx.backend()) + "）";
        return false;
    }
    return true;
}

bool chili_available() {
    std::error_code ec;
    return std::filesystem::exists(chili_path(), ec) &&
           std::filesystem::is_directory(chili_images(), ec);
}

// e2e 数据进入训练前必须经 DSWY 协议校验（C3）：独立解析原文并跑全量 V1..V12。
bool chili_protocol_valid() {
    auto r = parser::dswy::load_file(chili_path(), parser::dswy::read_mode::auto_detect);
    if (!r.ok()) {
        std::cout << "[e2e] DSWY 协议解析失败: " << r.message() << std::endl;
        return false;
    }
    auto rep = parser::dswy::validate(r.value());
    if (rep.has_error()) {
        std::cout << "[e2e] DSWY 协议校验失败: " << rep.to_string() << std::endl;
        return false;
    }
    return true;
}

// 与 trainer.cpp 的元数据派生同口径（5 类：辣椒苗 protected、细长叶 slot1、针状叶 slot2；
// 稀疏槽位表示：每个全局 slot 一个单点物种，class 1/2 各占自己的 slot，slot0 无类占用）。
v3::HeadSpec make_kpt_head_spec(const std::string& branch_node) {
    v3::HeadSpec spec;
    spec.kind = "kpt";
    spec.branch_node = branch_node;
    spec.num_classes = 5;
    spec.reg_max = 16;
    spec.branch_depth = 3;
    spec.strides = {8, 16, 32};
    for (int s = 0; s < 3; ++s) {
        v3::SpeciesKpt sp;
        sp.name = "dswy_slot_" + std::to_string(s);
        sp.keypoints = 1;
        sp.crop = false;
        sp.slot = s;
        spec.species.push_back(std::move(sp));
    }
    spec.class_species = {-1, 1, 2, -1, -1};
    spec.outputs = {"pose_out"};
    return spec;
}

bool build_pose_ir(const NetworkConfig& base, Ir& out) {
    NetworkConfig net = base;
    for (auto& op : net.operators) {
        if (op.type == "detect_head") op.params["num_classes"] = 5;
    }
    v3front::FrontendDiagnostics diag;
    auto fr = v3front::lower_json_config(net, &diag);
    if (!fr.ok()) return false;
    Ir ir = std::move(fr).value().ir;
    const Node* det_node = nullptr;
    const Node* pose_node = nullptr;
    for (const auto& n : ir.nodes) {
        if (n.op_key == "detect_head") det_node = &n;
        if (n.op_key == "pose_head") pose_node = &n;
    }
    if (!det_node || !pose_node) return false;
    const auto det_value = det_node->outputs.at("output_00");
    const auto pose_value = pose_node->outputs.at("output_00");
    v3::HeadSpec dspec;
    dspec.kind = "det";
    dspec.branch_node = det_node->name;
    dspec.num_classes = 5;
    dspec.reg_max = 16;
    dspec.branch_depth = 3;
    dspec.strides = {8, 16, 32};
    dspec.outputs = {det_value};
    for (int c = 0; c < 5; ++c) {
        v3::SpeciesKpt sp;
        sp.name = "class_" + std::to_string(c);
        sp.keypoints = 0;
        sp.crop = true;
        dspec.species.push_back(sp);
        dspec.class_species.push_back(c);
    }
    auto dp = v3::head_spec_to_params(dspec);
    if (!dp.ok()) return false;
    auto kspec = make_kpt_head_spec(pose_node->name);
    kspec.outputs = {pose_value};
    auto kp = v3::head_spec_to_params(kspec);
    if (!kp.ok()) return false;
    v3::Task d;
    d.name = "det";
    d.kind = "det";
    d.outputs = {det_value};
    d.head_spec = std::move(dp).value();
    d.loss = "det";
    v3::Task k;
    k.name = "kpt";
    k.kind = "kpt";
    k.outputs = {pose_value};
    k.head_spec = std::move(kp).value();
    k.loss = "kpt";
    ir.tasks = {d, k};
    if (!v3::apply_task_head_specs(ir).ok()) return false;
    for (auto& v : ir.values) {
        if (v.kind == v3::ValueKind::input) {
            v.shape = {1, 3, 64, 64};
        }
    }
    out = std::move(ir);
    return true;
}

} // namespace

// ── 1) D8 探针：训练图形态 ────────────────────────────────────────────────────
DEBUG_TEST(v3_pose_train, d8_probe_graph_shape) {
    auto cfg = ConfigParser::parse_json(yolov8::presets::YOLOV8N_POSE_KEYPOINT_JSON);
    DEBUG_ASSERT_TRUE(cfg.ok());
    NetworkConfig net = std::move(cfg).value();
    auto fr = v3front::lower_json_config(net, nullptr);
    DEBUG_ASSERT_TRUE(fr.ok());
    const Ir& ir = fr.value().ir;
    int pose_nodes = 0;
    int det_nodes = 0;
    for (const auto& n : ir.nodes) {
        if (n.op_key == "pose_head") {
            ++pose_nodes;
            DEBUG_EXPECT_EQ(n.inputs.size(), static_cast<std::size_t>(3));
        }
        if (n.op_key == "detect_head") {
            ++det_nodes;
            DEBUG_EXPECT_EQ(n.inputs.size(), static_cast<std::size_t>(3));
        }
    }
    DEBUG_EXPECT_EQ(pose_nodes, 1);
    DEBUG_EXPECT_EQ(det_nodes, 1);
    // 三尺度特征各被 detect 与 pose 消费一次（复合算子未被拆成标准算子序列）
    int pose_c2f_in = 0;
    for (const auto& n : ir.nodes) {
        if (n.op_key != "pose_head") continue;
        for (const auto& [port, v] : n.inputs) {
            (void)port;
            (void)v;
            ++pose_c2f_in;
        }
    }
    DEBUG_EXPECT_EQ(pose_c2f_in, 3);
    std::cout << "[d8-probe] IR nodes=" << ir.nodes.size() << " pose_head=1(composite,3-input)"
              << " detect_head=1 outputs=" << ir.outputs.size() << std::endl;
}

// ── 2) kpt 任务过 compile_train 入口 ─────────────────────────────────────────
DEBUG_TEST(v3_pose_train, compile_train_kpt_entry) {
    auto cfg = ConfigParser::parse_json(yolov8::presets::YOLOV8N_POSE_KEYPOINT_JSON);
    DEBUG_ASSERT_TRUE(cfg.ok());
    Ir ir;
    DEBUG_ASSERT_TRUE(build_pose_ir(std::move(cfg).value(), ir));
    ensure_built_in_registered();
    v3reg::Registry reg;
    v3compile::ensure_builtin_registered(reg);
    v3compile::CompileOptions copts;
    copts.variant = v3::PlanVariant::train;
    v3train::TrainOptions topts;
    topts.optimizer = "sgd";
    topts.momentum = 0.0;
    topts.loss_params["loss_pose"] = 12.0;
    topts.loss_params["loss_vis"] = 1.0;
    auto plan_r = v3train::compile_train(ir, reg, copts, topts);
    DEBUG_ASSERT_TRUE(plan_r.ok());
    if (!plan_r.ok()) {
        std::cout << "[compile] " << plan_r.message() << std::endl;
        return;
    }
    const v3train::TrainPlan& tp = plan_r.value();
    int loss_det = 0;
    int loss_kpt = 0;
    for (const auto& ln : tp.losses) {
        if (ln.spec.has_det()) ++loss_det;
        if (ln.spec.has_kpt()) ++loss_kpt;
    }
    DEBUG_EXPECT_EQ(tp.losses.size(), static_cast<std::size_t>(2));
    DEBUG_EXPECT_EQ(loss_det, 1);
    DEBUG_EXPECT_EQ(loss_kpt, 1);
    bool has_plan_loss_kpt = false;
    for (const auto& n : tp.plan.nodes) {
        if (n.op_key == "loss_kpt") has_plan_loss_kpt = true;
    }
    DEBUG_EXPECT_TRUE(has_plan_loss_kpt);
    // kpt 损失节点参数：稀疏槽位布局（class 1 -> offset3/channels3，class 2 -> offset6/
    // channels3，其余 0；kpt_channels 仍 3K=9，max_k=类内最大点数=1）。权重来自 loss_params，
    // vis 概率口径由 compile_train 从 pose_head.decode_folded 派生（不是 Trainer 本地置位）。
    for (const auto& ln : tp.losses) {
        if (!ln.spec.has_kpt()) continue;
        DEBUG_EXPECT_EQ(ln.spec.kpt_channels(), 9);
        DEBUG_EXPECT_EQ(ln.spec.max_k, 1);
        DEBUG_EXPECT_EQ(ln.spec.class_kpt_channels.size(), static_cast<std::size_t>(5));
        DEBUG_EXPECT_EQ(ln.spec.class_kpt_offset.size(), static_cast<std::size_t>(5));
        DEBUG_EXPECT_EQ(ln.spec.class_kpt_channels[0], static_cast<std::int64_t>(0));
        DEBUG_EXPECT_EQ(ln.spec.class_kpt_channels[1], static_cast<std::int64_t>(3));
        DEBUG_EXPECT_EQ(ln.spec.class_kpt_channels[2], static_cast<std::int64_t>(3));
        DEBUG_EXPECT_EQ(ln.spec.class_kpt_channels[4], static_cast<std::int64_t>(0));
        DEBUG_EXPECT_EQ(ln.spec.class_kpt_offset[0], static_cast<std::int64_t>(-1));
        DEBUG_EXPECT_EQ(ln.spec.class_kpt_offset[1], static_cast<std::int64_t>(3));
        DEBUG_EXPECT_EQ(ln.spec.class_kpt_offset[2], static_cast<std::int64_t>(6));
        DEBUG_EXPECT_EQ(ln.spec.class_kpt_offset[4], static_cast<std::int64_t>(-1));
        DEBUG_EXPECT_TRUE(ln.spec.kpt_vis_is_probability);
        DEBUG_EXPECT_TRUE(std::fabs(ln.spec.weights.pose - 12.0) < 1e-12);
        DEBUG_EXPECT_TRUE(std::fabs(ln.spec.weights.vis - 1.0) < 1e-12);
    }
    // 计划节点参数序列化：kpt_vis_is_probability 进入 loss_kpt 节点 params（进 plan_hash）
    bool vis_prob_param = false;
    for (const auto& n : tp.plan.nodes) {
        if (n.op_key != "loss_kpt") continue;
        auto it = n.params.find("kpt_vis_is_probability");
        if (it != n.params.end() && std::get<std::int64_t>(it->second) == 1) {
            vis_prob_param = true;
        }
    }
    DEBUG_EXPECT_TRUE(vis_prob_param);
    // pose_head 节点已被注入任务级布局
    for (const auto& n : tp.plan.nodes) {
        if (n.op_key != "pose_head") continue;
        auto it = n.params.find("kpt_channels");
        DEBUG_ASSERT_TRUE(it != n.params.end());
        DEBUG_EXPECT_EQ(std::get<std::int64_t>(it->second), static_cast<std::int64_t>(9));
    }
    std::cout << "[compile] train plan nodes=" << tp.plan.nodes.size()
              << " forward=" << tp.forward_node_count << " losses=" << tp.losses.size()
              << " backward=" << tp.plan.backward_order.size() << std::endl;
}

// ── 3) kpt 损失解析梯度 vs 中心差分 ──────────────────────────────────────────
DEBUG_TEST(v3_pose_train, kpt_loss_gradient_matches_numeric) {
    const int A = 84;
    const int kc = 9;
    const int max_k = 1;  // 稀疏槽位：类内最大点数 = 1（slot1/slot2 各 3 通道）
    v3loss::LossSpec spec;
    spec.name = "kpt";
    spec.kpt_output = "kpt";
    spec.nc = 5;
    spec.reg_max = 16;
    spec.max_k = max_k;
    spec.class_kpt_offset = {-1, 3, 6, -1, -1};
    spec.class_kpt_channels = {0, 3, 3, 0, 0};
    spec.weights.pose = 12.0;
    spec.weights.vis = 1.0;
    DEBUG_EXPECT_EQ(spec.kpt_channels(), kc);

    v3loss::KptTarget t;
    t.anchors = A;
    t.max_k = max_k;
    t.cls.assign(A, 0.0f);
    t.has.assign(A, 0.0f);
    t.xy.assign(static_cast<std::size_t>(A) * 2 * max_k, 0.0f);
    t.vis.assign(static_cast<std::size_t>(A) * max_k, 0.0f);
    for (int a = 0; a < A; a += 13) {
        const int c = (a % 2 == 0) ? 1 : 2;
        t.has[a] = 1.0f;
        t.cls[a] = static_cast<float>(c);
        t.xy[(static_cast<std::size_t>(a) * 2 + 0) * max_k + 0] = 8.0f;
        t.xy[(static_cast<std::size_t>(a) * 2 + 1) * max_k + 0] = 6.0f;
        t.vis[static_cast<std::size_t>(a) * max_k + 0] = 1.0f;
    }
    v3loss::DetTarget dummy;
    dummy.anchors = A;
    dummy.nc = 5;
    dummy.reg_max = 16;

    for (int mode = 0; mode < 2; ++mode) {
        spec.kpt_vis_is_probability = (mode == 1);
        std::vector<float> pred(static_cast<std::size_t>(A) * kc, 0.0f);
        for (std::size_t i = 0; i < pred.size(); ++i) {
            const int ch = static_cast<int>(i % kc);
            if (ch % 3 == 2) {
                pred[i] = (mode == 1) ? (0.35f + 0.3f * std::fabs(det(i + 3)))
                                      : (0.5f * det(i + 1));
            } else {
                pred[i] = static_cast<float>(4.0 * std::fabs(det(i)) + 0.5f);
            }
        }
        auto r0 = v3loss::compute_loss(spec, {}, pred, dummy, t);
        DEBUG_ASSERT_TRUE(r0.ok());
        if (!r0.ok()) {
            std::cout << "[kpt-grad] " << r0.message() << std::endl;
            continue;
        }
        const auto& g_analytic = r0.value().d_outputs.at("kpt");
        DEBUG_EXPECT_EQ(g_analytic.size(), pred.size());
        const float eps = 1e-3f;
        std::size_t checked = 0;
        for (std::size_t i = 0; i < pred.size(); i += 11) {
            const float orig = pred[i];
            const int ch = static_cast<int>(i % kc);
            float numeric = 0.0f;
            if (mode == 1 && ch % 3 == 2) {
                // 概率 vis 口径的梯度在 logit 空间（p=sigmoid(z)，梯度 p-v）：数值对拍
                // 以 z 为独立变量，p 由 sigmoid(z) 给出（不能直接扰动 p 后除以 2eps）。
                const float p0 = orig;
                const float z0 = std::log(p0 / (1.0f - p0));
                pred[i] = 1.0f / (1.0f + std::exp(-(z0 + eps)));
                auto rp = v3loss::compute_loss(spec, {}, pred, dummy, t);
                pred[i] = 1.0f / (1.0f + std::exp(-(z0 - eps)));
                auto rm = v3loss::compute_loss(spec, {}, pred, dummy, t);
                pred[i] = orig;
                DEBUG_ASSERT_TRUE(rp.ok() && rm.ok());
                numeric = (static_cast<float>(rp.value().total) -
                           static_cast<float>(rm.value().total)) /
                          (2.0f * eps);
            } else {
                pred[i] = orig + eps;
                auto rp = v3loss::compute_loss(spec, {}, pred, dummy, t);
                pred[i] = orig - eps;
                auto rm = v3loss::compute_loss(spec, {}, pred, dummy, t);
                pred[i] = orig;
                DEBUG_ASSERT_TRUE(rp.ok() && rm.ok());
                numeric = (static_cast<float>(rp.value().total) -
                           static_cast<float>(rm.value().total)) /
                          (2.0f * eps);
            }
            const float tol = 2e-2f * std::max(1.0f, std::fabs(numeric));
            DEBUG_EXPECT_TRUE(std::fabs(numeric - g_analytic[i]) <= tol);
            if (std::fabs(numeric - g_analytic[i]) > tol) {
                std::cout << "[kpt-grad] mode=" << mode << " i=" << i
                          << " numeric=" << numeric << " analytic=" << g_analytic[i] << std::endl;
            }
            ++checked;
        }
        DEBUG_EXPECT_TRUE(checked > 20);
    }
    // 稀疏槽位语义：class 2 的梯度只落在 offset=6（channel 6..8），class 1 只落在
    // offset=3（channel 3..5）；两者都不触碰未占用 slot0（channel 0..2）。
    {
        spec.kpt_vis_is_probability = true;
        std::vector<float> pred(static_cast<std::size_t>(A) * kc, 0.0f);
        for (std::size_t i = 0; i < pred.size(); ++i) {
            const int ch = static_cast<int>(i % kc);
            pred[i] = (ch % 3 == 2) ? (0.5f + 0.1f * det(i)) : 1.0f;
        }
        auto r1 = v3loss::compute_loss(spec, {}, pred, dummy, t);
        DEBUG_ASSERT_TRUE(r1.ok());
        const auto& g = r1.value().d_outputs.at("kpt");
        float slot0_abs = 0.0f;
        float class1_abs = 0.0f;
        float class2_abs = 0.0f;
        for (int a = 0; a < A; ++a) {
            for (int ch = 0; ch < 3; ++ch) {
                slot0_abs = std::max(slot0_abs, std::fabs(g[static_cast<std::size_t>(a) * kc + ch]));
            }
            for (int ch = 3; ch < 6; ++ch) {
                class1_abs = std::max(class1_abs, std::fabs(g[static_cast<std::size_t>(a) * kc + ch]));
            }
            for (int ch = 6; ch < 9; ++ch) {
                class2_abs = std::max(class2_abs, std::fabs(g[static_cast<std::size_t>(a) * kc + ch]));
            }
        }
        DEBUG_EXPECT_TRUE(slot0_abs == 0.0f);
        DEBUG_EXPECT_TRUE(class1_abs > 0.0f);
        DEBUG_EXPECT_TRUE(class2_abs > 0.0f);
    }
}

// ── 3b) vis 概率口径边界：p=0/1 与 fp16 量化边界无 NaN/溢出，梯度恒 p-v ──────
DEBUG_TEST(v3_pose_train, kpt_vis_probability_boundary_numeric) {
    const int A = 7;
    const int kc = 9;
    v3loss::LossSpec spec;
    spec.name = "kpt";
    spec.kpt_output = "kpt";
    spec.nc = 5;
    spec.reg_max = 16;
    spec.max_k = 1;
    spec.class_kpt_offset = {-1, 3, 6, -1, -1};
    spec.class_kpt_channels = {0, 3, 3, 0, 0};
    spec.weights.pose = 12.0;
    spec.weights.vis = 1.0;
    spec.kpt_vis_is_probability = true;

    // 含精确 0/1、fp16 最小次正规数 2^-24≈5.96e-8 边界、fp16 最小正规数 2^-14≈6.1e-5。
    const float kPs[7] = {0.0f, 1.0f, 5.9604645e-8f, 1.0f - 5.9604645e-8f,
                          6.103515625e-5f, 1.0f - 6.103515625e-5f, 0.5f};
    const float kTargets[7] = {1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f, 1.0f};
    v3loss::KptTarget t;
    t.anchors = A;
    t.max_k = 1;
    t.cls.assign(A, 0.0f);
    t.has.assign(A, 0.0f);
    t.xy.assign(static_cast<std::size_t>(A) * 2, 0.0f);
    t.vis.assign(A, 0.0f);
    std::vector<float> pred(static_cast<std::size_t>(A) * kc, 0.0f);
    for (int a = 0; a < A; ++a) {
        const int cls = (a % 2 == 0) ? 1 : 2;
        const std::size_t off = cls == 1 ? 3u : 6u;
        t.has[a] = 1.0f;
        t.cls[a] = static_cast<float>(cls);
        t.vis[a] = kTargets[a];
        pred[static_cast<std::size_t>(a) * kc + off + 2] = kPs[a];
    }
    v3loss::DetTarget dummy;
    dummy.anchors = A;
    dummy.nc = 5;
    dummy.reg_max = 16;
    auto r = v3loss::compute_loss(spec, {}, pred, dummy, t);
    DEBUG_ASSERT_TRUE(r.ok());
    if (!r.ok()) return;
    DEBUG_EXPECT_TRUE(std::isfinite(r.value().total));
    const auto& g = r.value().d_outputs.at("kpt");
    DEBUG_EXPECT_EQ(g.size(), pred.size());
    for (float v : g) DEBUG_EXPECT_TRUE(std::isfinite(v));
    // 每个 anchor 只有一个负样本（positives=A? has 全 1 => A 个正样本），梯度除以 npos=A。
    const double npos = static_cast<double>(A);
    for (int a = 0; a < A; ++a) {
        const int cls = (a % 2 == 0) ? 1 : 2;
        const std::size_t off = cls == 1 ? 3u : 6u;
        const double expect = (static_cast<double>(kPs[a]) - kTargets[a]) / npos;
        const double got = g[static_cast<std::size_t>(a) * kc + off + 2];
        DEBUG_EXPECT_TRUE(std::fabs(got - expect) <= 1e-6 * std::max(1.0, std::fabs(expect)));
        // 另一类通道与 slot0 不受影响
        const std::size_t other = cls == 1 ? 6u : 3u;
        DEBUG_EXPECT_TRUE(g[static_cast<std::size_t>(a) * kc + other + 2] == 0.0f);
    }
}

// ── 4) 真实数据 e2e：loss 趋势 / kpt 指标 / nan / 同 seed 位级一致 ────────────
DEBUG_TEST(v3_pose_train, real_data_e2e_and_same_seed_parity) {
    if (!chili_available()) {
        std::cout << "[SKIP] 辣椒苗 DSWY 数据集缺失，e2e 用例未执行" << std::endl;
        return;
    }
    auto cfg = ConfigParser::parse_json(yolov8::presets::YOLOV8N_POSE_KEYPOINT_JSON);
    DEBUG_ASSERT_TRUE(cfg.ok());
    NetworkConfig net = std::move(cfg).value();
    net.operator_fusion = false;
    net.dataset.img_size = 64;
    const bool proto_ok = chili_protocol_valid();
    DEBUG_ASSERT_TRUE(proto_ok);
    if (!proto_ok) return;
    auto ds_r = data::DswyDataset::load_file(chili_path(), chili_images(), 64, 32);
    DEBUG_ASSERT_TRUE(ds_r.ok());
    if (!ds_r.ok()) {
        std::cout << "[e2e] " << ds_r.message() << std::endl;
        return;
    }
    data::DswyDataset dataset = std::move(ds_r).value();

    auto make_opts = [](int epochs, std::size_t max_samples, bool shuffle) {
        v3train::TrainOptions to;
        to.epochs = epochs;
        to.batch_size = 4;
        to.optimizer = "sgd";
        to.momentum = 0.0;
        to.weight_decay = 0.0;
        to.lr = 0.0005;
        to.lr_scheduler_type = "none";
        to.evaluate_val = false;
        to.log = false;
        to.device = compute::compute_device::CPU;
        v3train::TrainerOptions opts;
        opts.train = to;
        opts.img_size = 64;
        opts.train_split = "train";
        opts.shuffle = shuffle;
        opts.max_train_samples = max_samples;
        return opts;
    };

    auto run = [&](int epochs, std::size_t max_samples, bool shuffle,
                   std::vector<v3train::EpochStats>& hist,
                   std::vector<std::pair<std::string, std::vector<float>>>& params)
        -> std::unique_ptr<v3train::Trainer> {
        auto opts = make_opts(epochs, max_samples, shuffle);
        auto tr = v3train::Trainer::create(net, dataset, opts.train, opts);
        if (!tr.ok()) {
            std::cout << "[e2e] Trainer 创建失败: " << tr.message() << std::endl;
            return nullptr;
        }
        auto fit = tr.value()->fit();
        if (!fit.ok()) {
            std::cout << "[e2e] fit 失败: " << fit.message() << std::endl;
            return nullptr;
        }
        hist = std::move(fit).value();
        params = tr.value()->parameter_snapshot();
        return std::move(tr).value();
    };

    // e2e 主臂：8 样本（前 8 张含 2 张有关键点标注），20 轮
    std::vector<v3train::EpochStats> hist;
    std::vector<std::pair<std::string, std::vector<float>>> params;
    constexpr int e2e_epochs = 20;
    auto tr = run(e2e_epochs, 8, false, hist, params);
    DEBUG_ASSERT_TRUE(tr != nullptr);
    if (tr == nullptr) return;
    DEBUG_EXPECT_EQ(hist.size(), static_cast<std::size_t>(e2e_epochs));
    // 硬门：nan_grad_count=0；kpt 指标产出且非零正 anchor
    for (const auto& e : hist) {
        DEBUG_EXPECT_EQ(e.nan_grad_count, static_cast<std::uint64_t>(0));
        DEBUG_EXPECT_TRUE(e.kpt_positive_anchors > 0);
        DEBUG_EXPECT_TRUE(std::isfinite(e.kpt_pose_loss));
        DEBUG_EXPECT_TRUE(std::isfinite(e.kpt_vis_loss));
    }
    // loss 趋势：末轮 < 首轮（真实数据 20 轮只看趋势）
    DEBUG_EXPECT_TRUE(hist.back().train_loss < hist.front().train_loss);
    DEBUG_EXPECT_TRUE(hist.back().kpt_pose_loss <= hist.front().kpt_pose_loss * 1.5f);
    std::cout << "[e2e] loss 序列:";
    for (const auto& e : hist) std::cout << " " << e.train_loss;
    std::cout << " kpt_pose:";
    for (const auto& e : hist) std::cout << " " << e.kpt_pose_loss;
    std::cout << " kpt_vis:";
    for (const auto& e : hist) std::cout << " " << e.kpt_vis_loss;
    std::cout << " kpt_pos:";
    for (const auto& e : hist) std::cout << " " << e.kpt_positive_anchors;
    std::cout << std::endl;
    // GPU 归因（CPU 设备下无要求；打印供检查点）
    const auto& devs = tr->session()->node_devices();
    for (const auto& nd : devs) {
        if (nd.op_key == "pose_head") {
            std::cout << "[e2e] pose_head node device: fwd=" << nd.fwd_backend
                      << " bwd=" << nd.bwd_backend << " fwd_reason=" << nd.fwd_reason
                      << " bwd_reason=" << nd.bwd_reason << std::endl;
        }
    }

    // 同 seed 两实例逐位一致（2 轮 4 样本）
    std::vector<v3train::EpochStats> h1, h2;
    std::vector<std::pair<std::string, std::vector<float>>> p1, p2;
    auto a = run(2, 4, false, h1, p1);
    auto b = run(2, 4, false, h2, p2);
    DEBUG_ASSERT_TRUE(a != nullptr && b != nullptr);
    if (a == nullptr || b == nullptr) return;
    DEBUG_EXPECT_EQ(h1.size(), h2.size());
    for (std::size_t i = 0; i < std::min(h1.size(), h2.size()); ++i) {
        DEBUG_EXPECT_EQ(h1[i].batch_losses.size(), h2[i].batch_losses.size());
        for (std::size_t j = 0; j < std::min(h1[i].batch_losses.size(), h2[i].batch_losses.size()); ++j) {
            DEBUG_EXPECT_EQ(h1[i].batch_losses[j], h2[i].batch_losses[j]);
        }
    }
    DEBUG_EXPECT_EQ(p1.size(), p2.size());
    for (std::size_t i = 0; i < std::min(p1.size(), p2.size()); ++i) {
        DEBUG_EXPECT_EQ(p1[i].first, p2[i].first);
        DEBUG_EXPECT_EQ(p1[i].second.size(), p2[i].second.size());
        bool same = p1[i].second.size() == p2[i].second.size();
        for (std::size_t j = 0; same && j < p1[i].second.size(); ++j) {
            if (p1[i].second[j] != p2[i].second[j]) same = false;
        }
        DEBUG_EXPECT_TRUE(same);
    }
}


// ── 5) GPU 归因：pose_head 前向/反向走 DX12 常驻路径（设备不可用则跳过）─────────
DEBUG_TEST(v3_pose_train, gpu_dx12_pose_backward_attribution) {
    if (!chili_available()) {
        std::cout << "[SKIP] 辣椒苗 DSWY 数据集缺失，GPU 归因用例未执行" << std::endl;
        return;
    }
    std::string why;
    if (!dx12_ready(why)) {
        std::cout << "[SKIP] DX12 不可用: " << why << std::endl;
        return;
    }
    auto cfg = ConfigParser::parse_json(yolov8::presets::YOLOV8N_POSE_KEYPOINT_JSON);
    DEBUG_ASSERT_TRUE(cfg.ok());
    NetworkConfig net = std::move(cfg).value();
    net.operator_fusion = false;
    net.dataset.img_size = 64;
    const bool proto_ok = chili_protocol_valid();
    DEBUG_ASSERT_TRUE(proto_ok);
    if (!proto_ok) return;
    auto ds_r = data::DswyDataset::load_file(chili_path(), chili_images(), 64, 32);
    DEBUG_ASSERT_TRUE(ds_r.ok());
    if (!ds_r.ok()) return;
    data::DswyDataset dataset = std::move(ds_r).value();
    auto make_to = [](int epochs) {
        v3train::TrainOptions to;
        to.epochs = epochs;
        to.batch_size = 4;
        to.optimizer = "sgd";
        to.momentum = 0.0;
        to.weight_decay = 0.0;
        to.lr = 0.0005;
        to.lr_scheduler_type = "none";
        to.evaluate_val = false;
        to.log = false;
        to.device = compute::compute_device::RHI;
        return to;
    };
    auto make_opts = [](const v3train::TrainOptions& to) {
        v3train::TrainerOptions opts;
        opts.train = to;
        opts.img_size = 64;
        opts.train_split = "train";
        opts.shuffle = false;
        opts.max_train_samples = 8;
        return opts;
    };
    auto opts = make_opts(make_to(20));
    auto tr_r = v3train::Trainer::create(net, dataset, opts.train, opts);
    if (!tr_r.ok()) {
        std::cout << "[gpu] Trainer 创建失败: " << tr_r.message() << std::endl;
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    auto tr = std::move(tr_r).value();
    auto fit = tr->fit();
    if (!fit.ok()) {
        std::cout << "[gpu] fit 失败: " << fit.message() << std::endl;
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    const auto& stats = tr->gpu_stats();
    std::cout << "[gpu] " << stats.summary() << std::endl;
    bool pose_gpu = false;
    for (const auto& nd : tr->session()->node_devices()) {
        if (nd.op_key != "pose_head") continue;
        std::cout << "[gpu] pose_head node device: fwd=" << nd.fwd_backend
                  << " bwd=" << nd.bwd_backend << " fwd_reason=" << nd.fwd_reason
                  << " bwd_reason=" << nd.bwd_reason << std::endl;
        pose_gpu = (nd.fwd_backend == "dx12" && nd.bwd_backend == "dx12");
    }
    DEBUG_EXPECT_TRUE(pose_gpu);
    DEBUG_EXPECT_TRUE(stats.fwd_gpu_nodes > 0);
    DEBUG_EXPECT_TRUE(stats.bwd_gpu_multi_nodes >= 1);
    DEBUG_EXPECT_EQ(stats.fwd_gpu_failed_nodes, static_cast<std::uint64_t>(0));
    DEBUG_EXPECT_EQ(stats.bwd_gpu_failed_nodes, static_cast<std::uint64_t>(0));
    for (const auto& e : fit.value()) {
        DEBUG_EXPECT_EQ(e.nan_grad_count, static_cast<std::uint64_t>(0));
        DEBUG_EXPECT_TRUE(std::isfinite(e.train_loss));
        DEBUG_EXPECT_TRUE(e.kpt_positive_anchors > 0);
    }
    DEBUG_EXPECT_TRUE(fit.value().back().train_loss < fit.value().front().train_loss);
    std::cout << "[gpu] loss:";
    for (const auto& e : fit.value()) std::cout << " " << e.train_loss;
    std::cout << " kpt_pose:";
    for (const auto& e : fit.value()) std::cout << " " << e.kpt_pose_loss;
    std::cout << std::endl;
    tr.reset();

    // 同 seed 两 GPU 实例逐位一致（4 样本 2 轮）
    auto run_small = [&](std::vector<v3train::EpochStats>& hist,
                         std::vector<std::pair<std::string, std::vector<float>>>& params) {
        auto o = make_opts(make_to(2));
        o.max_train_samples = 4;
        auto r = v3train::Trainer::create(net, dataset, o.train, o);
        if (!r.ok()) return false;
        auto f = r.value()->fit();
        if (!f.ok()) return false;
        hist = std::move(f).value();
        params = r.value()->parameter_snapshot();
        return true;
    };
    std::vector<v3train::EpochStats> gh1, gh2;
    std::vector<std::pair<std::string, std::vector<float>>> gp1, gp2;
    DEBUG_ASSERT_TRUE(run_small(gh1, gp1));
    DEBUG_ASSERT_TRUE(run_small(gh2, gp2));
    DEBUG_EXPECT_EQ(gh1.size(), gh2.size());
    for (std::size_t i = 0; i < std::min(gh1.size(), gh2.size()); ++i) {
        DEBUG_EXPECT_EQ(gh1[i].batch_losses.size(), gh2[i].batch_losses.size());
        for (std::size_t j = 0; j < std::min(gh1[i].batch_losses.size(), gh2[i].batch_losses.size()); ++j) {
            DEBUG_EXPECT_EQ(gh1[i].batch_losses[j], gh2[i].batch_losses[j]);
        }
        DEBUG_EXPECT_EQ(gh1[i].kpt_pose_loss, gh2[i].kpt_pose_loss);
    }
    DEBUG_EXPECT_EQ(gp1.size(), gp2.size());
    for (std::size_t i = 0; i < std::min(gp1.size(), gp2.size()); ++i) {
        bool same = gp1[i].second.size() == gp2[i].second.size();
        for (std::size_t j = 0; same && j < gp1[i].second.size(); ++j) {
            if (gp1[i].second[j] != gp2[i].second[j]) same = false;
        }
        DEBUG_EXPECT_TRUE(same);
    }

    // fp16 路线（autocast=true）：packed half 变体前向/反向跑通、无回退失败、无 NaN。
    // 不显式设 loss_scale_init（默认路径）：Trainer 对 pose 训练用安全默认初值（4），
    // 默认路径不丢步（skipped_steps==0 / nan_grad_count==0）。
    {
        auto fo = make_opts(make_to(4));
        fo.train.autocast = true;
        fo.train.loss_scale_init = 0.0f;
        fo.max_train_samples = 4;
        auto fr = v3train::Trainer::create(net, dataset, fo.train, fo);
        DEBUG_ASSERT_TRUE(fr.ok());
        if (fr.ok()) {
            auto ff = fr.value()->fit();
            DEBUG_ASSERT_TRUE(ff.ok());
            if (ff.ok()) {
                const auto& fs = fr.value()->gpu_stats();
                DEBUG_EXPECT_TRUE(fr.value()->autocast_active());
                DEBUG_EXPECT_EQ(fr.value()->skipped_steps(), static_cast<std::uint64_t>(0));
                DEBUG_EXPECT_EQ(fs.fwd_gpu_failed_nodes, static_cast<std::uint64_t>(0));
                DEBUG_EXPECT_EQ(fs.bwd_gpu_failed_nodes, static_cast<std::uint64_t>(0));
                for (const auto& e : ff.value()) {
                    DEBUG_EXPECT_EQ(e.nan_grad_count, static_cast<std::uint64_t>(0));
                    DEBUG_EXPECT_TRUE(std::isfinite(e.train_loss));
                }
                std::cout << "[gpu-fp16] " << fs.summary()
                          << " loss_scale=" << fr.value()->loss_scale()
                          << " skipped=" << fr.value()->skipped_steps() << std::endl;
                std::cout << "[gpu-fp16] loss:";
                for (const auto& e : ff.value()) std::cout << " " << e.train_loss;
                std::cout << std::endl;
            }
        }
    }
}

namespace {

// ── 测试夹具：可在测试里替换计划算子实例的“GPU 反向必失败”pose_head 代理 ──────
// 只把 backward_gpu_multi_tensor 变成失败；前向（CPU/GPU）、CPU 反向、同步钩子全部
// 继承真实实现 ⇒ 执行器走「GPU 反向失败 ⇒ sync_cpu_backward_cache_from_gpu ⇒ CPU
// backward_multi」回退链，验证回退计数与 CPU 梯度可用。
class FailBwdPoseHead final : public operators::PoseHeadOperator {
public:
    mylib::result<std::vector<gpu::GpuTensor>> backward_gpu_multi_tensor(
        const gpu::GpuTensor& /*grad_output*/) override {
        return mylib::result<std::vector<gpu::GpuTensor>>::failure(
            mylib::error_code::unavailable, "injected pose_head GPU backward failure");
    }
};

bool build_pose_head_op(operators::PoseHeadOperator& op, bool vis_logit_grad) {
    OperatorConfig cfg;
    cfg.type = "pose_head";
    cfg.name = "pose_head";
    cfg.params["kpt_channels"] = 9;
    cfg.params["kpt_shape"] = std::vector<int>{3, 3};
    cfg.params["strides"] = std::vector<int>{8, 16, 32};
    cfg.params["in_channels_list"] = std::vector<int>{4, 8, 16};
    cfg.params["decode_folded"] = true;
    cfg.params["branch_depth"] = 3;
    cfg.params["cbs_channels"] = std::vector<int>{4, 4, 9, 4, 4, 9, 4, 4, 9};
    cfg.params["kpt_vis_grad_logit_space"] = vis_logit_grad;
    auto r = op.setup(cfg);
    if (!r.ok()) {
        std::cout << "[pose-op] setup 失败: " << r.message() << std::endl;
        return false;
    }
    op.set_training(true);
    return true;
}

void fill_pose_head_weights(operators::PoseHeadOperator& op, std::size_t seed) {
    std::size_t s = seed;
    for (Parameter* p : op.parameters()) {
        for (std::size_t i = 0; i < p->value().size(); ++i) {
            p->value().data()[i] = 0.2f * det(s + i);
        }
        p->zero_grad();
        s += 1000;
    }
}

void fill_pose_inputs(std::vector<Tensor>& inputs) {
    inputs = {Tensor({1, 4, 8, 8}), Tensor({1, 8, 4, 4}), Tensor({1, 16, 2, 2})};
    std::size_t seed = 11;
    for (auto& t : inputs) {
        for (std::size_t i = 0; i < t.size(); ++i) t.data()[i] = det(seed + i);
        seed += 1000;
    }
}

struct PoseOpDiff {
    double max_diff = 0.0;
    double max_ref = 0.0;
    std::size_t nonfinite = 0;
    std::size_t n = 0;
};

PoseOpDiff diff_vs(const float* got, const float* ref, std::size_t n) {
    PoseOpDiff d;
    d.n = n;
    for (std::size_t i = 0; i < n; ++i) {
        if (!std::isfinite(got[i])) {
            ++d.nonfinite;
            continue;
        }
        d.max_diff = std::max(d.max_diff, static_cast<double>(std::fabs(got[i] - ref[i])));
        d.max_ref = std::max(d.max_ref, static_cast<double>(std::fabs(ref[i])));
    }
    return d;
}

// 确定性权重初始化（固定种子口径：按节点下标 + 参数下标 + 元素下标生成）
void init_plan_weights(v3train::TrainPlan& tp, float scale) {
    for (std::size_t ni = 0; ni < tp.plan.operators.size(); ++ni) {
        auto& op = tp.plan.operators[ni];
        if (!op) continue;
        auto& params = op->parameters();
        for (std::size_t pi = 0; pi < params.size(); ++pi) {
            auto& vals = params[pi]->value().values();
            for (std::size_t i = 0; i < vals.size(); ++i) {
                const float seed = static_cast<float>(ni * 131 + pi * 17 + i);
                vals[i] = scale * std::sin(seed * 0.7f) + 0.01f * std::cos(seed * 1.3f);
            }
            params[pi]->touch();
        }
    }
}

// GPU 张量上传（测试内直连 compute_context，不改生产路径）
bool upload_tensor_gpu(const Tensor& t, gpu::GpuTensor& g, gpu::GpuDType dt) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.allocate_gpu_tensor(g, t.size(), LayoutKind::image, dt)) return false;
    g.set_host(t.values(), LayoutKind::image);
    g.set_shape(t.shape());
    return ctx.upload_to_gpu(g);
}

}  // namespace

// ── 6) TrainRunner 直接消费 pose plan：vis 概率口径来自 plan（不走 Trainer）─────
DEBUG_TEST(v3_pose_train, train_runner_pose_plan_probability_vis) {
    auto cfg = ConfigParser::parse_json(yolov8::presets::YOLOV8N_POSE_KEYPOINT_JSON);
    DEBUG_ASSERT_TRUE(cfg.ok());
    Ir ir;
    DEBUG_ASSERT_TRUE(build_pose_ir(std::move(cfg).value(), ir));
    ensure_built_in_registered();
    v3reg::Registry reg;
    v3compile::ensure_builtin_registered(reg);
    v3compile::CompileOptions copts;
    copts.variant = v3::PlanVariant::train;
    v3train::TrainOptions topts;
    topts.optimizer = "sgd";
    topts.momentum = 0.0;
    topts.lr = 0.0001;
    topts.weight_decay = 0.0;
    topts.loss_params["loss_pose"] = 12.0;
    topts.loss_params["loss_vis"] = 1.0;
    auto plan_r = v3train::compile_train(ir, reg, copts, topts);
    DEBUG_ASSERT_TRUE(plan_r.ok());
    if (!plan_r.ok()) {
        std::cout << "[train-runner] " << plan_r.message() << std::endl;
        return;
    }
    v3train::TrainPlan tp = std::move(plan_r).value();
    init_plan_weights(tp, 0.05f);
    const v3train::LossNodeSpec* kpt_loss = nullptr;
    for (const auto& ln : tp.losses) {
        if (ln.spec.has_kpt()) kpt_loss = &ln;
    }
    DEBUG_ASSERT_TRUE(kpt_loss != nullptr);
    if (kpt_loss == nullptr) return;
    DEBUG_EXPECT_TRUE(kpt_loss->spec.kpt_vis_is_probability);

    v3train::TrainRunner runner(tp, v3train::ForwardMode::sequential);
    DEBUG_ASSERT_TRUE(runner.valid());
    Tensor input({1, 3, 64, 64});
    for (std::size_t i = 0; i < input.size(); ++i) input.data()[i] = 0.02f * det(i);
    auto out_r = runner.forward({input});
    DEBUG_ASSERT_TRUE(out_r.ok());
    if (!out_r.ok()) return;
    std::size_t pose_out_idx = static_cast<std::size_t>(-1);
    for (std::size_t i = 0; i < tp.plan.outputs.size(); ++i) {
        if (tp.plan.outputs[i] == kpt_loss->pred_value) pose_out_idx = i;
    }
    DEBUG_ASSERT_TRUE(pose_out_idx != static_cast<std::size_t>(-1));
    if (pose_out_idx == static_cast<std::size_t>(-1)) return;
    Tensor pose_out = out_r.value()[pose_out_idx];
    const std::size_t kc = static_cast<std::size_t>(kpt_loss->spec.kpt_channels());
    DEBUG_EXPECT_EQ(kc, static_cast<std::size_t>(9));
    DEBUG_ASSERT_TRUE(pose_out.size() % kc == 0);
    const std::size_t A = pose_out.size() / kc;
    DEBUG_EXPECT_EQ(A, static_cast<std::size_t>(84));

    v3train::TrainInputs in;
    in.inputs = {input};
    in.det.anchors = static_cast<int>(A);
    in.det.nc = 5;
    in.det.reg_max = 16;
    in.det.obj.assign(A, 0.0f);
    in.det.cls.assign(A * 5, 0.0f);
    in.det.dist.assign(A * 4, 0.0f);
    in.det.dfl.assign(A * 4 * 16, 0.0f);
    in.kpt.anchors = static_cast<int>(A);
    in.kpt.max_k = kpt_loss->spec.max_k;
    in.kpt.cls.assign(A, 0.0f);
    in.kpt.has.assign(A, 0.0f);
    in.kpt.xy.assign(A * 2 * static_cast<std::size_t>(in.kpt.max_k), 0.0f);
    in.kpt.vis.assign(A * static_cast<std::size_t>(in.kpt.max_k), 0.0f);
    // 正 anchor 0：class 1（slot1，offset=3，vis 通道=5），目标 vis=1。
    in.kpt.has[0] = 1.0f;
    in.kpt.cls[0] = 1.0f;
    in.kpt.xy[0] = 10.0f;
    in.kpt.xy[1] = 12.0f;
    in.kpt.vis[0] = 1.0f;

    auto step_r = runner.step(in);
    DEBUG_ASSERT_TRUE(step_r.ok());
    if (!step_r.ok()) {
        std::cout << "[train-runner] step 失败: " << step_r.message() << std::endl;
        return;
    }
    const auto& vg = runner.value_grads();
    auto git = vg.find(kpt_loss->pred_value);
    DEBUG_ASSERT_TRUE(git != vg.end());
    if (git == vg.end()) return;
    const auto& g = git->second;
    DEBUG_ASSERT_TRUE(g.size() == kc * A);
    DEBUG_EXPECT_EQ(g.size(), kc * A);
    // 值梯度是通道主序 [kc, A]：class1 vis 通道 = 3+2 = 5，anchor 0。
    const float p_vis = pose_out.data()[5 * A + 0];
    const double expect = static_cast<double>(p_vis) - 1.0;
    const double got = g[5 * A + 0];
    DEBUG_EXPECT_TRUE(std::isfinite(got));
    DEBUG_EXPECT_TRUE(std::fabs(got - expect) <= 1e-5 * std::max(1.0, std::fabs(expect)));
    // logit 口径（错误的二次 sigmoid）会得到 sigmoid(p_vis)-1；此处必须是 p_vis-1。
    std::cout << "[train-runner] pose_value_grad(vis, anchor0)=" << got
              << " expected(p-1)=" << expect << std::endl;
}

// ── 7) pose_decode 前/反向 CPU↔GPU 数值容差对拍（fp32/fp16，两种 vis 反向口径）──
DEBUG_TEST(v3_pose_train, pose_decode_gpu_cpu_parity_fp32_fp16) {
    std::string why;
    if (!dx12_ready(why)) {
        std::cout << "[SKIP] DX12 不可用: " << why << std::endl;
        return;
    }
    ensure_built_in_registered();
    auto& ctx = compute::compute_context::instance();
    for (int prec = 0; prec < 2; ++prec) {
        const bool fp16 = (prec == 1);
        for (int vis_mode = 0; vis_mode < 2; ++vis_mode) {
            const bool logit_grad = (vis_mode == 1);
            // 路线 A 钉住（存储 fp16 + 计算 fp32），与 T13 路线契约一致。
            struct legacy_pin {
                bool prev;
                legacy_pin() : prev(rhi::fp16_legacy_fp32) { rhi::fp16_legacy_fp32 = true; }
                ~legacy_pin() { rhi::fp16_legacy_fp32 = prev; }
            } pin;
            std::unique_ptr<compute::precision_scope> scope;
            if (fp16) scope = std::make_unique<compute::precision_scope>(true);

            operators::PoseHeadOperator op_c;
            operators::PoseHeadOperator op_g;
            DEBUG_ASSERT_TRUE(build_pose_head_op(op_c, logit_grad));
            DEBUG_ASSERT_TRUE(build_pose_head_op(op_g, logit_grad));
            fill_pose_head_weights(op_c, 500);
            // 与 CPU 完全同一组权重
            {
                const auto& cp = op_c.parameters();
                const auto& gp = op_g.parameters();
                DEBUG_ASSERT_TRUE(cp.size() == gp.size());
                for (std::size_t i = 0; i < std::min(cp.size(), gp.size()); ++i) {
                    DEBUG_ASSERT_TRUE(cp[i]->value().size() == gp[i]->value().size());
                    for (std::size_t k = 0;
                         k < std::min(cp[i]->value().size(), gp[i]->value().size()); ++k) {
                        gp[i]->value().data()[k] = cp[i]->value().data()[k];
                    }
                    gp[i]->zero_grad();
                }
            }
            std::vector<Tensor> inputs;
            fill_pose_inputs(inputs);
            // CPU 前向 + 反向参考
            auto cpu_fwd = op_c.forward_multi(inputs);
            DEBUG_ASSERT_TRUE(cpu_fwd.ok());
            if (!cpu_fwd.ok()) continue;
            Tensor grad({1, 9, 84});
            for (std::size_t i = 0; i < grad.size(); ++i) grad.data()[i] = 0.1f * det(9000 + i);
            for (Parameter* p : op_c.parameters()) p->zero_grad();
            auto cpu_bwd = op_c.backward_multi(grad);
            DEBUG_ASSERT_TRUE(cpu_bwd.ok());
            if (!cpu_bwd.ok()) continue;

            // GPU 前向 + 反向
            op_g.set_compute_device(compute::compute_device::RHI);
            const gpu::GpuDType dt = ctx.active_dtype();
            std::vector<gpu::ComputeInput> gin;
            std::vector<gpu::GpuTensor> gins_gpu(3);
            for (std::size_t i = 0; i < inputs.size(); ++i) {
                if (!upload_tensor_gpu(inputs[i], gins_gpu[i], dt)) {
                    std::cout << "[SKIP] GPU 上传失败" << std::endl;
                    return;
                }
                gin.push_back(gpu::ComputeInput::from_gpu(gins_gpu[i], LayoutKind::image));
            }
            auto gpu_fwd = op_g.forward_multi_device(gin);
            DEBUG_ASSERT_TRUE(gpu_fwd.ok());
            if (!gpu_fwd.ok()) {
                std::cout << "[pose-parity] GPU forward 失败: " << gpu_fwd.message() << std::endl;
                continue;
            }
            gpu::GpuTensor out_dl = gpu_fwd.value().gpu.share_buffer();
            if (!ctx.download_from_gpu(out_dl)) {
                std::cout << "[pose-parity] 输出下载失败" << std::endl;
                continue;
            }
            const PoseOpDiff fd = diff_vs(out_dl.host_data().data(), cpu_fwd.value().data(),
                                           cpu_fwd.value().size());
            gpu::GpuTensor g_grad;
            DEBUG_ASSERT_TRUE(upload_tensor_gpu(grad, g_grad, dt));
            auto gpu_bwd = op_g.backward_gpu_multi_tensor(g_grad);
            DEBUG_ASSERT_TRUE(gpu_bwd.ok());
            double bwd_max_diff = 0.0;
            double bwd_max_ref = 0.0;
            std::size_t bwd_nonfinite = 0;
            if (gpu_bwd.ok()) {
                for (std::size_t s = 0; s < gpu_bwd.value().size(); ++s) {
                    gpu::GpuTensor dx = gpu_bwd.value()[s].share_buffer();
                    if (!ctx.download_from_gpu(dx)) continue;
                    const PoseOpDiff bd = diff_vs(dx.host_data().data(),
                                                   cpu_bwd.value()[s].data(),
                                                   cpu_bwd.value()[s].size());
                    bwd_max_diff = std::max(bwd_max_diff, bd.max_diff);
                    bwd_max_ref = std::max(bwd_max_ref, bd.max_ref);
                    bwd_nonfinite += bd.nonfinite;
                }
                op_g.flush_param_grads_to_parameters();
            }
            const double rel_fwd = fp16 ? 5e-2 : 2e-3;
            const double rel_bwd = fp16 ? 1e-1 : 5e-3;
            const bool ok = fd.nonfinite == 0 &&
                            fd.max_diff <= 1e-2 + rel_fwd * std::max(1.0, fd.max_ref) &&
                            gpu_bwd.ok() && bwd_nonfinite == 0 &&
                            bwd_max_diff <= 1e-2 + rel_bwd * std::max(1.0, bwd_max_ref);
            std::cout << "[pose-parity] prec=" << (fp16 ? "fp16" : "fp32")
                      << " vis_logit_grad=" << (logit_grad ? 1 : 0)
                      << " fwd_max_diff=" << fd.max_diff << " fwd_ref=" << fd.max_ref
                      << " fwd_nf=" << fd.nonfinite << " bwd_max_diff=" << bwd_max_diff
                      << " bwd_ref=" << bwd_max_ref << " bwd_nf=" << bwd_nonfinite
                      << " => " << (ok ? "PASS" : "FAIL") << std::endl;
            DEBUG_EXPECT_TRUE(ok);
        }
    }
}

// ── 8) GPU 前向成功 + GPU 反向失败 ⇒ CPU 回退：sync 重建 cached_raw_、回退计数、
//      CPU 梯度与纯 CPU 会话一致（故障注入代理不改库代码）──────────────────────
DEBUG_TEST(v3_pose_train, gpu_backward_failure_cpu_fallback) {
    std::string why;
    if (!dx12_ready(why)) {
        std::cout << "[SKIP] DX12 不可用: " << why << std::endl;
        return;
    }
    auto cfg = ConfigParser::parse_json(yolov8::presets::YOLOV8N_POSE_KEYPOINT_JSON);
    DEBUG_ASSERT_TRUE(cfg.ok());
    Ir ir;
    DEBUG_ASSERT_TRUE(build_pose_ir(std::move(cfg).value(), ir));
    ensure_built_in_registered();
    v3reg::Registry reg;
    v3compile::ensure_builtin_registered(reg);
    v3compile::CompileOptions copts;
    copts.variant = v3::PlanVariant::train;
    v3train::TrainOptions topts;
    topts.optimizer = "sgd";
    topts.momentum = 0.0;
    topts.lr = 0.0001;
    topts.weight_decay = 0.0;
    topts.loss_params["loss_pose"] = 12.0;
    topts.loss_params["loss_vis"] = 1.0;
    auto plan_r = v3train::compile_train(ir, reg, copts, topts);
    DEBUG_ASSERT_TRUE(plan_r.ok());
    if (!plan_r.ok()) return;
    v3train::TrainPlan tp = std::move(plan_r).value();
    init_plan_weights(tp, 0.05f);
    std::size_t pose_ni = static_cast<std::size_t>(-1);
    std::string kpt_value;
    for (std::size_t i = 0; i < tp.plan.nodes.size(); ++i) {
        if (tp.plan.nodes[i].op_key == "pose_head") pose_ni = i;
    }
    for (const auto& ln : tp.losses) {
        if (ln.spec.has_kpt()) kpt_value = ln.pred_value;
    }
    DEBUG_ASSERT_TRUE(pose_ni != static_cast<std::size_t>(-1));
    DEBUG_ASSERT_TRUE(!kpt_value.empty());
    if (pose_ni == static_cast<std::size_t>(-1) || kpt_value.empty()) return;
    auto* orig = dynamic_cast<operators::PoseHeadOperator*>(
        tp.plan.operators[pose_ni].get());
    DEBUG_ASSERT_TRUE(orig != nullptr);
    if (orig == nullptr) return;
    // 用同一份节点参数重建一个“GPU 反向必失败”的代理并复制权重。
    OperatorConfig ocfg;
    ocfg.type = "pose_head";
    ocfg.name = tp.plan.nodes[pose_ni].name;
    {
        const v3::Params& np = tp.plan.nodes[pose_ni].params;
        auto i64 = [&](const char* k, std::int64_t def) {
            auto it = np.find(k);
            if (it == np.end()) return def;
            if (auto* v = std::get_if<std::int64_t>(&it->second)) return *v;
            return def;
        };
        auto ilist = [&](const char* k) {
            std::vector<int> out;
            auto it = np.find(k);
            if (it != np.end()) {
                if (auto* v = std::get_if<std::vector<std::int64_t>>(&it->second)) {
                    for (auto x : *v) out.push_back(static_cast<int>(x));
                }
            }
            return out;
        };
        auto bval = [&](const char* k, bool def) {
            auto it = np.find(k);
            if (it == np.end()) return def;
            if (auto* v = std::get_if<bool>(&it->second)) return *v;
            if (auto* v = std::get_if<std::int64_t>(&it->second)) return *v != 0;
            return def;
        };
        ocfg.params["kpt_channels"] = static_cast<int>(i64("kpt_channels", 0));
        ocfg.params["kpt_shape"] = ilist("kpt_shape");
        ocfg.params["strides"] = ilist("strides");
        ocfg.params["in_channels_list"] = ilist("in_channels_list");
        ocfg.params["decode_folded"] = bval("decode_folded", true);
        ocfg.params["branch_depth"] = static_cast<int>(i64("branch_depth", 1));
        ocfg.params["cbs_channels"] = ilist("cbs_channels");
        ocfg.params["kpt_vis_grad_logit_space"] = bval("kpt_vis_grad_logit_space", false);
    }
    auto injected = std::make_shared<FailBwdPoseHead>();
    auto sr = injected->setup(ocfg);
    DEBUG_ASSERT_TRUE(sr.ok());
    if (!sr.ok()) return;
    injected->set_training(true);
    {
        const auto& op = orig->parameters();
        const auto& np = injected->parameters();
        DEBUG_ASSERT_TRUE(op.size() == np.size());
        for (std::size_t i = 0; i < std::min(op.size(), np.size()); ++i) {
            DEBUG_ASSERT_TRUE(op[i]->value().size() == np[i]->value().size());
            for (std::size_t k = 0; k < std::min(op[i]->value().size(), np[i]->value().size()); ++k) {
                np[i]->value().data()[k] = op[i]->value().data()[k];
            }
            np[i]->zero_grad();
        }
    }
    tp.plan.operators[pose_ni] = injected;

    Tensor input({1, 3, 64, 64});
    for (std::size_t i = 0; i < input.size(); ++i) input.data()[i] = 0.05f * det(i);

    auto run_once = [&](compute::compute_device dev,
                        std::vector<float>& pose_grads,
                        v3::run::TrainGpuStats* stats_out,
                        std::string* pose_backend,
                        std::string* pose_reason,
                        std::string& why_fail) -> bool {
        auto sess = std::make_unique<v3::run::TrainSession>(tp);
        if (!sess->valid()) {
            why_fail = "session 构造失败: " + sess->error();
            return false;
        }
        if (dev != compute::compute_device::CPU) {
            auto dr = sess->set_device(dev);
            if (!dr.ok()) {
                why_fail = "set_device 失败: " + dr.message();
                return false;
            }
        }
        auto fo = sess->forward({input});
        if (!fo.ok()) {
            why_fail = "forward 失败: " + fo.message();
            return false;
        }
        const auto& outs = fo.value();
        std::size_t oi = static_cast<std::size_t>(-1);
        for (std::size_t i = 0; i < tp.plan.outputs.size(); ++i) {
            if (tp.plan.outputs[i] == kpt_value) oi = i;
        }
        if (oi == static_cast<std::size_t>(-1) || oi >= outs.size()) {
            why_fail = "找不到 kpt 输出";
            return false;
        }
        const std::size_t n = outs[oi].size();
        std::vector<float> dpred(n, 0.0f);
        for (std::size_t i = 0; i < n; ++i) dpred[i] = 0.05f * det(3000 + i);
        auto ir_r = sess->inject_dpred(kpt_value, dpred);
        if (!ir_r.ok()) {
            why_fail = "inject_dpred 失败: " + ir_r.message();
            return false;
        }
        auto br = sess->backward();
        if (!br.ok()) {
            why_fail = "backward 失败: " + br.message();
            return false;
        }
        pose_grads.clear();
        for (Parameter* p : injected->parameters()) {
            pose_grads.insert(pose_grads.end(), p->grad().begin(), p->grad().end());
        }
        if (stats_out != nullptr) *stats_out = sess->gpu_stats();
        if (pose_backend != nullptr) {
            for (const auto& nd : sess->node_devices()) {
                if (nd.op_key == "pose_head") {
                    *pose_backend = nd.bwd_backend;
                    if (pose_reason != nullptr) *pose_reason = nd.bwd_reason;
                }
            }
        }
        return true;
    };

    // ① CPU 参考会话
    for (Parameter* p : injected->parameters()) p->zero_grad();
    std::vector<float> cpu_grads;
    std::string cpu_why;
    DEBUG_ASSERT_TRUE(run_once(compute::compute_device::CPU, cpu_grads, nullptr, nullptr,
                               nullptr, cpu_why));
    if (cpu_grads.empty()) {
        std::cout << "[fallback] CPU 参考无梯度: " << cpu_why << std::endl;
        return;
    }

    // ② GPU 会话：pose_head GPU 反向注入失败 ⇒ 应回退 CPU 且梯度可用
    for (Parameter* p : injected->parameters()) p->zero_grad();
    std::vector<float> fb_grads;
    v3::run::TrainGpuStats st{};
    std::string fb_why;
    std::string pose_bwd_backend;
    std::string pose_bwd_reason;
    DEBUG_ASSERT_TRUE(run_once(compute::compute_device::RHI, fb_grads, &st, &pose_bwd_backend,
                               &pose_bwd_reason, fb_why));
    if (fb_grads.empty()) {
        std::cout << "[fallback] GPU 回退会话失败: " << fb_why << std::endl;
        return;
    }
    const bool pose_bwd_cpu = (pose_bwd_backend == "cpu");
    double max_diff = 0.0;
    double max_ref = 0.0;
    std::size_t nonfinite = 0;
    bool finite_ok = true;
    for (std::size_t i = 0; i < std::min(fb_grads.size(), cpu_grads.size()); ++i) {
        if (!std::isfinite(fb_grads[i])) {
            nonfinite++;
            finite_ok = false;
            continue;
        }
        max_diff = std::max(max_diff, static_cast<double>(std::fabs(fb_grads[i] - cpu_grads[i])));
        max_ref = std::max(max_ref, static_cast<double>(std::fabs(cpu_grads[i])));
    }
    bool any_nonzero = false;
    for (float v : fb_grads) {
        if (v != 0.0f) any_nonzero = true;
    }
    std::cout << "[fallback] stats: " << st.summary() << std::endl;
    std::cout << "[fallback] pose_head bwd_backend=" << (pose_bwd_cpu ? "cpu" : "dx12")
              << " reason=" << pose_bwd_reason << " grad_max_diff=" << max_diff
              << " grad_ref=" << max_ref << " nonfinite=" << nonfinite
              << " nonzero=" << (any_nonzero ? 1 : 0) << std::endl;
    DEBUG_EXPECT_TRUE(st.bwd_gpu_failed_nodes >= 1);
    DEBUG_EXPECT_TRUE(st.bwd_cpu_nodes >= 1);
    DEBUG_EXPECT_TRUE(pose_bwd_cpu);
    DEBUG_EXPECT_TRUE(pose_bwd_reason.find("gpu_backward_failure") != std::string::npos);
    DEBUG_EXPECT_TRUE(finite_ok);
    DEBUG_EXPECT_TRUE(any_nonzero);
    DEBUG_EXPECT_TRUE(max_diff <= 5e-2 * std::max(1.0, max_ref));
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    const int rc = debug::test::run_all_tests(config);
    // 真实数据资产缺失：非资产用例照跑（失败仍返回 1），全部通过时按 CTest SKIP 口径
    // 返回 77（CMake 设 SKIP_RETURN_CODE 77），不把缺资产误报成失败或静默通过。
    if (rc == 0 && !chili_available()) return 77;
    return rc;
}
