// test_assigner.cpp - 目标分配器单元测试
// 验证：
//   - AssignerRegistry 注册和创建 TaskAlignedAssigner
//   - TaskAlignedAssigner 分配结果验证（正样本数、类别、分数）
//   - 空 GT 返回全负样本
//
// 测试内容：
// - Registry: register / create / has / registered_types
// - Assigner: 简单场景下的 topk 分配正确性
// - Assigner: 空 GT 场景

#include "debug/test.hpp"
#include "AI/neural_network/registry/assigner_registry.h"
#include "AI/neural_network/training/assigner.h"
#include "AI/neural_network/training/task_aligned_assigner.h"
#include "AI/neural_network/training/cqglw_taa_assigner.h"
#include "AI/neural_network/core/tensor.h"

#include <vector>
#include <array>
#include <string>
#include <memory>
#include <algorithm>
#include <cmath>
#include <map>
#include <any>

using namespace AI::neural_network;
using namespace AI::neural_network::training;
using namespace AI::neural_network::registry;

// ==============================================================================
// 测试夹具
// ==============================================================================

class assigner_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        // 每个测试前清空注册表，避免测试间干扰
        AssignerRegistry::get_registry().clear();
    }

    void tear_down() override {}
};

// ==============================================================================
// Registry 测试：注册和创建
// ==============================================================================

DEBUG_TEST_F(assigner_fixture, registry_register_and_create) {
    // 注册 TaskAlignedAssigner
    auto register_result = AssignerRegistry::register_assigner("task_aligned",
        []() { return std::make_unique<TaskAlignedAssigner>(); });
    DEBUG_EXPECT_TRUE(register_result.ok());

    // 检查已注册
    DEBUG_EXPECT_TRUE(AssignerRegistry::has_assigner("task_aligned"));

    // 创建
    auto create_result = AssignerRegistry::create("task_aligned");
    DEBUG_EXPECT_TRUE(create_result.ok());
    DEBUG_EXPECT_STREQ(create_result.value()->type().c_str(), "task_aligned");
}

// ==============================================================================
// Registry 测试：注册多种类型
// ==============================================================================

DEBUG_TEST_F(assigner_fixture, registry_multiple_types) {
    // 注册两个分配器（使用不同参数）
    AssignerRegistry::register_assigner("task_aligned_1",
        []() { return std::make_unique<TaskAlignedAssigner>(10, 0.5f, 6.0f); });
    AssignerRegistry::register_assigner("task_aligned_2",
        []() { return std::make_unique<TaskAlignedAssigner>(5, 0.6f, 2.0f); });

    auto types = AssignerRegistry::registered_types();
    DEBUG_EXPECT_TRUE(types.size() >= 2);

    auto it1 = std::find(types.begin(), types.end(), "task_aligned_1");
    auto it2 = std::find(types.begin(), types.end(), "task_aligned_2");
    DEBUG_EXPECT_TRUE(it1 != types.end());
    DEBUG_EXPECT_TRUE(it2 != types.end());
}

// ==============================================================================
// Registry 测试：未注册类型返回 not_found
// ==============================================================================

DEBUG_TEST_F(assigner_fixture, registry_create_unregistered) {
    auto result = AssignerRegistry::create("unregistered");
    DEBUG_EXPECT_TRUE(!result.ok());
}

// ==============================================================================
// Registry 测试：重复注册返回 already_exists
// ==============================================================================

DEBUG_TEST_F(assigner_fixture, registry_duplicate_register) {
    auto r1 = AssignerRegistry::register_assigner("task_aligned",
        []() { return std::make_unique<TaskAlignedAssigner>(); });
    DEBUG_EXPECT_TRUE(r1.ok());

    auto r2 = AssignerRegistry::register_assigner("task_aligned",
        []() { return std::make_unique<TaskAlignedAssigner>(); });
    DEBUG_EXPECT_TRUE(!r2.ok());
    DEBUG_EXPECT_TRUE(r2.error() == mylib::error_code::already_exists);
}

// ==============================================================================
// Registry 测试：初始状态为空
// ==============================================================================

DEBUG_TEST_F(assigner_fixture, registry_initial_empty) {
    auto types = AssignerRegistry::registered_types();
    DEBUG_EXPECT_TRUE(types.empty());
}

// ==============================================================================
// Assigner 测试：空 GT 返回全负样本
// ==============================================================================

DEBUG_TEST_F(assigner_fixture, assigner_empty_gt) {
    TaskAlignedAssigner assigner;

    // 3 个 anchor：anchor 网格中心 + 预测框(ltrb)
    std::vector<std::pair<float, float>> centers = {{0.5f,0.5f}, {0.3f,0.3f}, {0.7f,0.7f}};
    // pred_boxes 为 ltrb（左/上/右/下，几何有效）
    std::vector<std::array<float, 4>> boxes = {
        {0.4f,0.4f,0.6f,0.6f},
        {0.25f,0.25f,0.35f,0.35f},
        {0.55f,0.55f,0.85f,0.85f}
    };
    std::vector<std::vector<float>> scores = {
        {0.8f,0.2f},
        {0.3f,0.7f},
        {0.5f,0.5f}
    };
    std::vector<Target> gt_targets;  // 空 GT

    auto r = assigner.assign(centers, boxes, scores, gt_targets);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& result = r.value();

    // 全部应为负样本
    DEBUG_EXPECT_EQ(static_cast<int>(result.target_classes.size()), 3);
    for (int c : result.target_classes) {
        DEBUG_EXPECT_EQ(c, -1);
    }
    for (float s : result.target_scores) {
        DEBUG_EXPECT_TRUE(std::fabs(s) < 1e-6f);
    }
}

// ==============================================================================
// Assigner 测试：简单场景分配正确性
// ==============================================================================

DEBUG_TEST_F(assigner_fixture, assigner_simple_case) {
    // topk=2，alpha=0.5, beta=6.0
    TaskAlignedAssigner assigner(2, 0.5f, 6.0f);

    // 4 个 anchor：网格中心 + 预测框(ltrb)
    std::vector<std::pair<float, float>> centers = {
        {0.5f,0.5f}, {0.1f,0.1f}, {0.8f,0.8f}, {0.5f,0.5f}
    };
    // pred_boxes 为 ltrb；anchor1 中心 (0.1,0.1) 的小框，anchor3 与 anchor0 同中心更小框
    std::vector<std::array<float, 4>> boxes = {
        {0.4f,0.4f,0.6f,0.6f},
        {0.05f,0.05f,0.15f,0.15f},
        {0.7f,0.7f,0.9f,0.9f},
        {0.45f,0.45f,0.55f,0.55f}
    };
    std::vector<std::vector<float>> scores = {
        {0.9f,0.05f,0.05f},
        {0.05f,0.9f,0.05f},
        {0.05f,0.05f,0.9f},
        {0.5f,0.3f,0.2f}
    };

    // 2 个 GT（ltrb，几何有效：l<r 且 t<b）
    std::vector<Target> gt_targets = {
        Target{0, 0.4f, 0.4f, 0.6f, 0.6f},   // 类别 0，覆盖 anchor 0/3 的中心 (0.5,0.5)
        Target{2, 0.7f, 0.7f, 0.9f, 0.9f},   // 类别 2，覆盖 anchor 2 的中心 (0.8,0.8)
    };

    auto r = assigner.assign(centers, boxes, scores, gt_targets);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& result = r.value();

    // 验证 anchor 0 被分配给 GT[0]（类别 0），soft 标签 1.0
    DEBUG_EXPECT_EQ(result.target_classes[0], 0);
    DEBUG_EXPECT_TRUE(std::fabs(result.target_scores[0] - 1.0f) < 1e-6f);

    // 验证 anchor 2 被分配给 GT[1]（类别 2），soft 标签 1.0
    DEBUG_EXPECT_EQ(result.target_classes[2], 2);
    DEBUG_EXPECT_TRUE(std::fabs(result.target_scores[2] - 1.0f) < 1e-6f);

    // anchor 0 和 anchor 2 均为正样本
    DEBUG_EXPECT_TRUE(result.target_classes[0] >= 0);
    DEBUG_EXPECT_TRUE(result.target_classes[2] >= 0);
}

// ==============================================================================
// Assigner 测试：TaskAlignedAssigner 参数正确性
// ==============================================================================

DEBUG_TEST_F(assigner_fixture, assigner_default_params) {
    TaskAlignedAssigner assigner;
    DEBUG_EXPECT_EQ(assigner.topk(), 13);   // 官方默认值
    DEBUG_EXPECT_TRUE(std::fabs(assigner.alpha() - 0.5f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(assigner.beta() - 6.0f) < 1e-6f);
    DEBUG_EXPECT_STREQ(assigner.type().c_str(), "task_aligned");
}

DEBUG_TEST_F(assigner_fixture, assigner_custom_params) {
    TaskAlignedAssigner assigner(5, 0.6f, 2.0f);
    DEBUG_EXPECT_EQ(assigner.topk(), 5);
    DEBUG_EXPECT_TRUE(std::fabs(assigner.alpha() - 0.6f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(assigner.beta() - 2.0f) < 1e-6f);
    DEBUG_EXPECT_STREQ(assigner.type().c_str(), "task_aligned");
}

// 还原验收：预测框中心在 GT 外、但 anchor 网格中心在 GT 内 → 仍成正样本
// （官方 TAA 仅以 anchor 网格中心 ∈ GT 为候选；旧魔改的「预测框中心 ∈ GT」已移除）
DEBUG_TEST_F(assigner_fixture, assigner_pred_center_outside_gt_still_positive) {
    TaskAlignedAssigner assigner;

    // anchor 网格中心 (0.5,0.5) 在 GT (0.4,0.4)-(0.6,0.6) 内；
    // 预测框 {0.55,0.55,0.85,0.85} 中心 (0.7,0.7) 在 GT 外，但与 GT 有交叠（IoU>0）
    std::vector<std::pair<float, float>> centers = {{0.5f, 0.5f}};
    std::vector<std::array<float, 4>> boxes = {{0.55f, 0.55f, 0.85f, 0.85f}};
    std::vector<std::vector<float>> scores = {{0.9f, 0.05f, 0.05f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};

    auto r = assigner.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_EQ(r.value().num_pos, 1);
    DEBUG_EXPECT_EQ(r.value().target_classes[0], 0);
}

// 还原验收：assign() 不填充 target_weights（保持空向量 = 未启用，消费端 resize 全 1.0）
DEBUG_TEST_F(assigner_fixture, assigner_target_weights_empty) {
    TaskAlignedAssigner assigner;

    std::vector<std::pair<float, float>> centers = {{0.5f, 0.5f}, {0.1f, 0.1f}};
    std::vector<std::array<float, 4>> boxes = {
        {0.4f, 0.4f, 0.6f, 0.6f},
        {0.05f, 0.05f, 0.15f, 0.15f},
    };
    std::vector<std::vector<float>> scores = {{0.9f, 0.05f, 0.05f}, {0.3f, 0.7f, 0.0f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};

    auto r = assigner.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_EQ(r.value().num_pos, 1);                  // 正常产生正样本
    DEBUG_EXPECT_TRUE(r.value().target_weights.empty());    // 权重字段未填充
}

// ==============================================================================
// CQGLW_TAA 两阶段状态机分配器测试
// ==============================================================================

namespace {
// 注册辅助：夹具 set_up 会清空注册表，涉及注册的用例需手动注册
void register_cqglw() {
    auto r = AssignerRegistry::register_assigner("cqglw_taa",
        []() { return std::make_unique<CqglwTaaAssigner>(); });
    (void)r;
}

// 两候选几何（用例 2/4 复用）：
//   GT 类 0 = (0.4,0.4,0.6,0.6)；anchor0 中心 (0.45,0.45)、anchor1 中心 (0.55,0.55) 均在 GT 内
//   anchor0 预测框 = 0.02×0.02 小框居中于 (0.45,0.45) → IoU≈0.01（低），conf=sigmoid(2.197)≈0.9
//   anchor1 预测框 = 0.16×16 框 → IoU≈0.64（高），conf=sigmoid(-2.197)≈0.1
//   ⇒ 阶段A（score 键）选 anchor0；阶段B（align 键，align≈0.0217 vs 9.5e-13）选 anchor1
struct TwoCandGeom {
    std::vector<std::pair<float, float>> centers = {{0.45f, 0.45f}, {0.55f, 0.55f}};
    std::vector<std::array<float, 4>> boxes = {
        {0.44f, 0.44f, 0.46f, 0.46f},
        {0.42f, 0.42f, 0.58f, 0.58f},
    };
    std::vector<std::vector<float>> scores = {{2.1972f}, {-2.1972f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};
};
} // namespace

// 1. 注册 / 创建 / type()
DEBUG_TEST_F(assigner_fixture, cqglw_registry_register_and_create) {
    register_cqglw();
    DEBUG_EXPECT_TRUE(AssignerRegistry::has_assigner("cqglw_taa"));
    auto created = AssignerRegistry::create("cqglw_taa");
    DEBUG_EXPECT_TRUE(created.ok());
    DEBUG_EXPECT_STREQ(created.value()->type().c_str(), "cqglw_taa");
}

// 1b. configure 键与访问器（含 bool 的 int/double 回退）
DEBUG_TEST_F(assigner_fixture, cqglw_configure_accessors) {
    CqglwTaaAssigner a;
    // 默认值
    DEBUG_EXPECT_EQ(a.topk(), 13);
    DEBUG_EXPECT_TRUE(std::fabs(a.alpha() - 0.5f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(a.beta() - 6.0f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(a.eps() - 1e-9f) < 1e-15f);
    DEBUG_EXPECT_TRUE(std::fabs(a.negmax_threshold() - 0.5f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(a.ema_alpha() - 0.9f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(a.gtmin() - 0.5f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(a.boost_ema() - 0.9f) < 1e-6f);   // F4 默认 0.9
    DEBUG_EXPECT_TRUE(std::fabs(a.soft_gamma() - 6.0f) < 1e-6f);   // R4 默认 6.0（阶段A 分层幂次）
    DEBUG_EXPECT_TRUE(a.greedy_fallback());
    DEBUG_EXPECT_TRUE(!a.falloff_skip_starved_gt());   // R3b 默认 false = 现行为

    // 全键配置（number 走 double、bool 先走 bool 再验 int 回退）
    std::map<std::string, std::any> p;
    p["topk"] = 7;
    p["alpha"] = 0.6;                 // double（JSON number 同型）
    p["beta"] = 2.0;                  // double
    p["eps"] = 1e-8;                  // double
    p["top_boost_negmax"] = 0.3;      // double
    p["top_boost_ema"] = 0.8;         // double
    p["top_boost_gtmin"] = 0.4;       // double
    p["boost_ema"] = 0.5;             // double（q_ema 持续质量记忆惯性 β）
    p["soft_gamma"] = 4.0;            // double（阶段A soft 质量分层幂次 γ）
    p["greedy_fallback"] = false;     // bool 路径
    p["falloff_skip_starved_gt"] = true;   // R3b bool 路径（JSON 同型）
    a.configure(p);
    DEBUG_EXPECT_EQ(a.topk(), 7);
    DEBUG_EXPECT_TRUE(std::fabs(a.alpha() - 0.6f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(a.beta() - 2.0f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(a.eps() - 1e-8f) < 1e-14f);
    DEBUG_EXPECT_TRUE(std::fabs(a.negmax_threshold() - 0.3f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(a.ema_alpha() - 0.8f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(a.gtmin() - 0.4f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(a.boost_ema() - 0.5f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(a.soft_gamma() - 4.0f) < 1e-6f);   // 软分层幂次注入生效
    DEBUG_EXPECT_TRUE(!a.greedy_fallback());
    DEBUG_EXPECT_TRUE(a.falloff_skip_starved_gt());                // R3b 注入生效

    // int 回退路径
    std::map<std::string, std::any> p2;
    p2["greedy_fallback"] = 1;
    p2["falloff_skip_starved_gt"] = 0;   // R3b int 回退路径（0 = false）
    a.configure(p2);
    DEBUG_EXPECT_TRUE(a.greedy_fallback());
    DEBUG_EXPECT_TRUE(!a.falloff_skip_starved_gt());
}

// 1c. P2-1 soft_gamma≤0 防护：configure 传入负值/0 → 非法拒收，访问器回默认 6.0
//     （γ≤0 破坏 soft∈(0,1] 界：负 γ 使 pow(ratio,γ)>1，分层反转）
DEBUG_TEST_F(assigner_fixture, cqglw_soft_gamma_nonpositive_guard) {
    CqglwTaaAssigner a;
    DEBUG_EXPECT_TRUE(std::fabs(a.soft_gamma() - 6.0f) < 1e-6f);   // 默认 6.0

    std::map<std::string, std::any> p;
    p["soft_gamma"] = -1.0f;                     // float 路径：非法负值
    a.configure(p);
    DEBUG_EXPECT_TRUE(std::fabs(a.soft_gamma() - 6.0f) < 1e-6f);   // 拒收保默认 6.0

    std::map<std::string, std::any> p0;
    p0["soft_gamma"] = 0.0;                      // double 路径：0 亦非法
    a.configure(p0);
    DEBUG_EXPECT_TRUE(std::fabs(a.soft_gamma() - 6.0f) < 1e-6f);   // 仍 6.0
}

// 2. 阶段A 按置信度选（topk=1 → 选 conf 0.9 的 anchor0）
DEBUG_TEST_F(assigner_fixture, cqglw_phase_a_selects_by_score) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["topk"] = 1;
    a.configure(p);

    TwoCandGeom g;
    auto r = a.assign(g.centers, g.boxes, g.scores, g.gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 1);
    DEBUG_EXPECT_EQ(res.target_classes[0], 0);   // 高置信低 IoU 胜出（score 键——选样键不变）
    DEBUG_EXPECT_EQ(res.target_classes[1], -1);
    // 阶段A soft（R4 相对质量分层）：topk=1 单锚当选 = 该 GT 最佳 →
    // soft=(iou/iou)^γ×iou = 自己的 IoU = 0.01（与 R3 单锚同值；旧 conf 相对公式
    // score/best_score=1.0 必红）：
    // anchor0 预测框 0.02×0.02 ⊂ GT 0.2×0.2 → IoU = 0.0004/0.04 = 0.01
    DEBUG_EXPECT_TRUE(std::fabs(res.target_scores[0] - 0.01f) < 1e-5f);
    // t = soft×w ≤ soft×1 = 0.01（废框拿不到梯度——泵拆除的直接断言）
    DEBUG_EXPECT_TRUE(res.target_scores[0] * res.target_weights[0] <= 0.01f + 1e-5f);
    DEBUG_EXPECT_EQ(res.num_neg, 1);
}

// 2c. F1 泵拆除验收：in-GT 双候选，A = conf 全场最高 + IoU 0.1（废框），
//     B = conf 中等 + IoU 0.9（好框）。topk=1 → 阶段A 必选 A（选样键没变），
//     但 A 的 target_scores ≈ 0.1（R4 分层下单锚当选 = 自己的 IoU；旧 conf 相对
//     公式 ≈1.0 必红）、t ≤ 0.1×w_geo 上界；
//     topk=2 时 B 进场且 B 是该 GT 最佳 → soft = 自己的 IoU ≈ 0.9025（分层只压
//     非最佳——A 被压至 (0.1/0.9025)^6×0.9025 ≈ 1.7e-6，本用例不断言 A 的 soft）。
DEBUG_TEST_F(assigner_fixture, cqglw_phase_a_soft_is_absolute_iou_no_pump) {
    // GT 0.2×0.2=0.04；候选构造：
    //   A: 框 0.08×0.05 ⊂ GT ⇒ IoU = 0.004/0.04 = 0.1；logit 2.1972 ⇒ conf≈0.9（最高）
    //   B: 框 0.19×0.19 ⊂ GT ⇒ IoU = 0.0361/0.04 = 0.9025；logit 0 ⇒ conf=0.5（中等）
    std::vector<std::pair<float, float>> centers = {{0.46f, 0.445f}, {0.5f, 0.5f}};
    std::vector<std::array<float, 4>> boxes = {
        {0.42f, 0.42f, 0.50f, 0.47f},      // A：低 IoU 废框（中心在 GT 内 = 候选）
        {0.405f, 0.405f, 0.595f, 0.595f},  // B：高 IoU 好框
    };
    std::vector<std::vector<float>> scores = {{2.1972f}, {0.0f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};

    // ① topk=1：选样键（score）不变 → 废框 A 胜出
    CqglwTaaAssigner a1;
    std::map<std::string, std::any> p1;
    p1["topk"] = 1;
    a1.configure(p1);
    auto r1 = a1.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r1.ok());
    const auto& res1 = r1.value();
    DEBUG_EXPECT_EQ(res1.num_pos, 1);
    DEBUG_EXPECT_EQ(res1.target_classes[0], 0);   // 高 conf 废框仍被选中（选样键没变）
    DEBUG_EXPECT_EQ(res1.target_classes[1], -1);
    // soft = 单锚当选 = 该 GT 最佳 → 自己的 IoU = 0.1（旧公式 conf/conf = 1.0 → 本断言必红）
    DEBUG_EXPECT_TRUE(std::fabs(res1.target_scores[0] - 0.1f) < 1e-5f);
    // t = soft×w ≤ 0.1 × w_geo 上界（w_geo ≤ 1 ⇒ 上界 0.1）
    DEBUG_EXPECT_TRUE(res1.target_scores[0] * res1.target_weights[0] <= 0.1f + 1e-5f);

    // ② topk=2：好框 B 也进场，且 B 是该 GT 最佳 → soft=(iou/iou)^γ×iou = 自己的 IoU ≈ 0.9025
    //   （分层只压非最佳：A 同轮被压至 ≈1.7e-6，本处不断言 A——断言 A=0.1 会在 R4 下红）
    CqglwTaaAssigner a2;
    std::map<std::string, std::any> p2;
    p2["topk"] = 2;
    a2.configure(p2);
    auto r2 = a2.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r2.ok());
    const auto& res2 = r2.value();
    DEBUG_EXPECT_EQ(res2.num_pos, 2);
    DEBUG_EXPECT_TRUE(std::fabs(res2.target_scores[1] - 0.9025f) < 1e-4f);   // 好框≈0.9
    DEBUG_EXPECT_TRUE(res2.target_scores[1] > 0.85f);
}

// 2d. R4 阶段A soft 相对质量分层（默认 γ=6）：同 GT 两候选均入选（topk=2），
//     iou 0.95（conf 高，先选）与 iou 0.6（conf 低）：
//       最佳锚 soft = (0.95/0.95)^6 × 0.95 = 0.95（自己的 IoU，与 R3 单锚同值）
//       次优锚 soft = (0.6/0.95)^6 × 0.95 ≈ 0.0603（手算 (12/19)^6×0.95 = 2985984/47045881×0.95）
//     R3 公式（soft=iou 绝对值）下次优得 0.6 → 本用例必红（分层是唯一区分点）。
DEBUG_TEST_F(assigner_fixture, cqglw_phase_a_soft_relative_tiering) {
    // GT 0.2×0.2 = 0.04；两 pred 均居中于 GT ⇒ pred ⊂ GT ⇒ IoU = pred面积/0.04：
    //   anchor0：side=√0.038 ⇒ IoU=0.95；logit 2.0 ⇒ conf≈0.881（最高 → 先选）
    //   anchor1：side=√0.024 ⇒ IoU=0.60；logit 0.0 ⇒ conf=0.5
    const float side_hi = std::sqrt(0.038f);
    const float side_lo = std::sqrt(0.024f);
    std::vector<std::pair<float, float>> centers = {{0.47f, 0.47f}, {0.53f, 0.53f}};
    std::vector<std::array<float, 4>> boxes = {
        {0.5f - side_hi * 0.5f, 0.5f - side_hi * 0.5f,
         0.5f + side_hi * 0.5f, 0.5f + side_hi * 0.5f},
        {0.5f - side_lo * 0.5f, 0.5f - side_lo * 0.5f,
         0.5f + side_lo * 0.5f, 0.5f + side_lo * 0.5f},
    };
    std::vector<std::vector<float>> scores = {{2.0f}, {0.0f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};

    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["topk"] = 2;          // 两候选均入选（默认 soft_gamma=6.0 不传）
    p["soft_floor"] = 0.0;  // 本用例验证 R4 纯幂律分层：显式关线性下限（0 合法=关闭
                            // 语义；floor=0.5 默认下 0.6 锚会被抬到 0.30 破坏分层断言）
    a.configure(p);
    auto r = a.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 2);
    DEBUG_EXPECT_EQ(res.target_classes[0], 0);   // 选样键（score）不变：conf 高者先选
    DEBUG_EXPECT_EQ(res.target_classes[1], 0);

    // 最佳锚：soft = 自己的 IoU = 0.95（R3 单锚同值性质保留）
    DEBUG_EXPECT_TRUE(std::fabs(res.target_scores[0] - 0.95f) < 1e-4f);
    // 次优锚：γ=6 手算 (0.6/0.95)^6×0.95 ≈ 0.0603（容差内）；R3 soft=iou → 0.6 必红
    const float expect_lo = std::pow(0.6f / 0.95f, 6.0f) * 0.95f;
    DEBUG_EXPECT_TRUE(std::fabs(expect_lo - 0.0603f) < 2e-3f);   // 手算核对（≈0.0603）
    DEBUG_EXPECT_TRUE(std::fabs(res.target_scores[1] - expect_lo) < 1e-4f);
    DEBUG_EXPECT_TRUE(res.target_scores[1] < 0.3f);              // R3 公式下 = 0.6 → 本断言红
    // t = soft×w 上界（w_geo ≤ 1）：次优锚 t ≈ 0.0603（总质量被分层压沉；容差含 IoU 舍入）
    DEBUG_EXPECT_TRUE(res.target_scores[1] * res.target_weights[1] <= expect_lo + 1e-3f);
}

// 2e. soft_gamma configure：γ=2.0 → 分层变缓，
//     次优 soft = (0.6/0.95)^2 × 0.95 ≈ 0.3789（γ=6 时 ≈0.0603，差一个量级）。
DEBUG_TEST_F(assigner_fixture, cqglw_phase_a_soft_gamma_configure) {
    const float side_hi = std::sqrt(0.038f);
    const float side_lo = std::sqrt(0.024f);
    std::vector<std::pair<float, float>> centers = {{0.47f, 0.47f}, {0.53f, 0.53f}};
    std::vector<std::array<float, 4>> boxes = {
        {0.5f - side_hi * 0.5f, 0.5f - side_hi * 0.5f,
         0.5f + side_hi * 0.5f, 0.5f + side_hi * 0.5f},
        {0.5f - side_lo * 0.5f, 0.5f - side_lo * 0.5f,
         0.5f + side_lo * 0.5f, 0.5f + side_lo * 0.5f},
    };
    std::vector<std::vector<float>> scores = {{2.0f}, {0.0f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};

    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["topk"] = 2;
    p["soft_gamma"] = 2.0;   // double（JSON number 同型）
    a.configure(p);
    DEBUG_EXPECT_TRUE(std::fabs(a.soft_gamma() - 2.0f) < 1e-6f);
    auto r = a.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 2);
    // 最佳锚不变：soft = 自己的 IoU = 0.95（γ 不影响 ratio=1）
    DEBUG_EXPECT_TRUE(std::fabs(res.target_scores[0] - 0.95f) < 1e-4f);
    // γ=2 次优：(0.6/0.95)^2×0.95 ≈ 0.3789（分层变缓、比 γ=6 的 0.0603 高一个量级）
    const float expect_lo_g2 = std::pow(0.6f / 0.95f, 2.0f) * 0.95f;
    DEBUG_EXPECT_TRUE(std::fabs(expect_lo_g2 - 0.3789f) < 1e-3f);
    DEBUG_EXPECT_TRUE(std::fabs(res.target_scores[1] - expect_lo_g2) < 1e-4f);
}

// 2f. R5 soft_floor 默认值：新构造实例访问器 == 0.5
DEBUG_TEST_F(assigner_fixture, cqglw_soft_floor_default) {
    CqglwTaaAssigner a;
    DEBUG_EXPECT_TRUE(std::fabs(a.soft_floor() - 0.5f) < 1e-6f);   // R5 默认 0.5
}

// 2g. R5 soft_floor configure 生效：double 0.3（JSON number 同型）/ float 0.7（代码路径）
DEBUG_TEST_F(assigner_fixture, cqglw_soft_floor_configure) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["soft_floor"] = 0.3;    // double 路径
    a.configure(p);
    DEBUG_EXPECT_TRUE(std::fabs(a.soft_floor() - 0.3f) < 1e-6f);

    std::map<std::string, std::any> p2;
    p2["soft_floor"] = 0.7f;  // float 路径
    a.configure(p2);
    DEBUG_EXPECT_TRUE(std::fabs(a.soft_floor() - 0.7f) < 1e-6f);
}

// 2h. R5 soft_floor 值域防护：<0 与 >1 非法拒收保默认 0.5；
//     **0 合法**（= 关闭下限，逐位退化 R4），不得拒收。
DEBUG_TEST_F(assigner_fixture, cqglw_soft_floor_invalid_guard) {
    CqglwTaaAssigner a;
    DEBUG_EXPECT_TRUE(std::fabs(a.soft_floor() - 0.5f) < 1e-6f);   // 默认 0.5

    std::map<std::string, std::any> p;
    p["soft_floor"] = -0.1;   // double 路径：负值非法（破坏 t∈[0,1] 界）
    a.configure(p);
    DEBUG_EXPECT_TRUE(std::fabs(a.soft_floor() - 0.5f) < 1e-6f);   // 拒收保默认 0.5

    std::map<std::string, std::any> p2;
    p2["soft_floor"] = 1.5f;  // float 路径：>1 非法（下限反客为主压垮分层）
    a.configure(p2);
    DEBUG_EXPECT_TRUE(std::fabs(a.soft_floor() - 0.5f) < 1e-6f);   // 拒收保默认 0.5

    std::map<std::string, std::any> p0;
    p0["soft_floor"] = 0.0;   // double 路径：0 = 关闭下限，**合法**值
    a.configure(p0);
    DEBUG_EXPECT_TRUE(std::fabs(a.soft_floor() - 0.0f) < 1e-6f);   // 保持 0（不得拒收回 0.5）
}

// 2i. R5 核心：阶段A soft 双分支 max(幂律, floor×iou) 手算断言。
//     三候选（GT 0.2×0.2=0.04，pred 均居中于 GT ⇒ pred ⊂ GT ⇒ IoU = pred面积/0.04）：
//       锚0 iou=0.95（best，logit 2.0 先选）→ max((1)^6×0.95, 0.5×0.95) = 0.95
//       锚1 iou=0.80 → 幂律 (0.8/0.95)^6×0.95 = 0.338783（双精度独立复核
//                     0.3387832231…）、下限 0.5×0.8 = 0.40 → 取大 = 0.40【floor 分支】
//       锚2 iou=0.90 → 幂律 (0.9/0.95)^6×0.95 = 0.686811（双精度独立复核
//                     0.6868106646…）、下限 0.5×0.9 = 0.45 → 取大 = 0.686811【幂律分支】
//     退化判据（用例级，验收判据）：纯幂律实现 → 锚1 读 0.338783 偏离 0.40 必红；
//     纯 floor 实现 → 锚2 读 0.45 偏离 0.686811 必红；max 误写 min 双红。
DEBUG_TEST_F(assigner_fixture, cqglw_phase_a_soft_floor_dual_branch) {
    // GT 0.2×0.2 = 0.04；三 pred 均居中于 (0.5,0.5) ⇒ IoU = side²/0.04：
    const float side_95 = std::sqrt(0.038f);   // → IoU 0.95（best）
    const float side_80 = std::sqrt(0.032f);   // → IoU 0.80（floor 分支锚）
    const float side_90 = std::sqrt(0.036f);   // → IoU 0.90（幂律分支锚）
    std::vector<std::pair<float, float>> centers = {
        {0.47f, 0.47f}, {0.53f, 0.53f}, {0.45f, 0.55f}};   // 均在 GT 内 = 候选
    std::vector<std::array<float, 4>> boxes = {
        {0.5f - side_95 * 0.5f, 0.5f - side_95 * 0.5f,
         0.5f + side_95 * 0.5f, 0.5f + side_95 * 0.5f},
        {0.5f - side_80 * 0.5f, 0.5f - side_80 * 0.5f,
         0.5f + side_80 * 0.5f, 0.5f + side_80 * 0.5f},
        {0.5f - side_90 * 0.5f, 0.5f - side_90 * 0.5f,
         0.5f + side_90 * 0.5f, 0.5f + side_90 * 0.5f},
    };
    std::vector<std::vector<float>> scores = {{2.0f}, {0.0f}, {1.0f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};

    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["topk"] = 3;   // 三候选全入选（soft_gamma=6.0、soft_floor=0.5 走默认不传）
    a.configure(p);
    auto r = a.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 3);
    DEBUG_EXPECT_EQ(res.target_classes[0], 0);
    // best 锚：max(幂律 0.95, 下限 0.475) = 0.95（ratio=1 幂律恒占优，性质保留）
    DEBUG_EXPECT_TRUE(std::fabs(res.target_scores[0] - 0.95f) < 1e-5f);
    // floor 分支：0.40 = 0.5×0.8（纯常量）；纯幂律实现读 0.338783 → 本断言红
    DEBUG_EXPECT_TRUE(std::fabs(res.target_scores[1] - 0.40f) < 1e-5f);
    // 幂律分支：0.686811（独立复核手算值）；纯 floor 实现读 0.45 → 本断言红
    DEBUG_EXPECT_TRUE(std::fabs(res.target_scores[2] - 0.686811f) < 1e-5f);
}

// 2j. R5 floor=0 关闭语义：同场景 soft 逐位退化 R4 纯幂律（独立常量断言）；
//     锚1 期望 0.338783 = pow(0.8/0.95,6)×0.95（若 floor 未关闭仍 0.5 → 读 0.40 必红），
//     锚2 期望 0.686811 = pow(0.9/0.95,6)×0.95。
DEBUG_TEST_F(assigner_fixture, cqglw_phase_a_soft_floor_zero_degrades_r4) {
    const float side_95 = std::sqrt(0.038f);
    const float side_80 = std::sqrt(0.032f);
    const float side_90 = std::sqrt(0.036f);
    std::vector<std::pair<float, float>> centers = {
        {0.47f, 0.47f}, {0.53f, 0.53f}, {0.45f, 0.55f}};
    std::vector<std::array<float, 4>> boxes = {
        {0.5f - side_95 * 0.5f, 0.5f - side_95 * 0.5f,
         0.5f + side_95 * 0.5f, 0.5f + side_95 * 0.5f},
        {0.5f - side_80 * 0.5f, 0.5f - side_80 * 0.5f,
         0.5f + side_80 * 0.5f, 0.5f + side_80 * 0.5f},
        {0.5f - side_90 * 0.5f, 0.5f - side_90 * 0.5f,
         0.5f + side_90 * 0.5f, 0.5f + side_90 * 0.5f},
    };
    std::vector<std::vector<float>> scores = {{2.0f}, {0.0f}, {1.0f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};

    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["topk"] = 3;
    p["soft_floor"] = 0.0;   // 0 合法 = 关闭下限
    a.configure(p);
    DEBUG_EXPECT_TRUE(std::fabs(a.soft_floor() - 0.0f) < 1e-6f);
    auto r = a.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 3);
    DEBUG_EXPECT_TRUE(std::fabs(res.target_scores[0] - 0.95f) < 1e-5f);
    DEBUG_EXPECT_TRUE(std::fabs(res.target_scores[1] - 0.338783f) < 1e-5f);   // R4 纯幂律常量
    DEBUG_EXPECT_TRUE(std::fabs(res.target_scores[2] - 0.686811f) < 1e-5f);
}

// 2b. 阶段B 按对齐得分选（negmax_threshold=1.01 → ema=1.0 < 1.01 恒真，
//     首次 assign 即阶段B；topk=1 → 选 align 高的 anchor1）
DEBUG_TEST_F(assigner_fixture, cqglw_phase_b_selects_by_align) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["topk"] = 1;
    p["top_boost_negmax"] = 1.01;
    a.configure(p);

    TwoCandGeom g;
    auto r = a.assign(g.centers, g.boxes, g.scores, g.gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 1);
    DEBUG_EXPECT_EQ(res.target_classes[1], 0);   // 低置信高 IoU 胜出（align 键）
    DEBUG_EXPECT_EQ(res.target_classes[0], -1);
}

// 3. 阶段A 几何门控：贴近 GT 中心的正样本 w_geo=1；预测中心偏出 GT 的按
//    **新公式** w = clamp(1 − ρ²/gt_diag², 0, 1) 深压（可到 0）——
//    旧式 w = 1 − ρ²/c²（分母=两框最小外接矩形）下 IoU>0 必 >0.75，拦不住废框。
DEBUG_TEST_F(assigner_fixture, cqglw_geo_weight_gating) {
    CqglwTaaAssigner a;   // 默认参数：阶段A（ema 初值 1.0 ≥ 0.5）

    std::vector<std::pair<float, float>> centers = {
        {0.45f, 0.45f},   // anchor0：中心贴近 GT 中心
        {0.5f, 0.5f},     // anchor1：中心在 GT 内（候选），预测框中心漂远
        {0.48f, 0.48f},   // anchor2：中心在 GT 内，但预测框是远处小框（IoU=0 → 非候选）
    };
    std::vector<std::array<float, 4>> boxes = {
        {0.4f, 0.4f, 0.6f, 0.6f},           // 与 GT 重合：pred 中心 = GT 中心 → ρ=0 → w=1
        {-1000.f, -1000.f, 0.4001f, 0.4001f}, // 远大框从左上延伸到 GT 角：IoU>0 但中心极远
        {5.0f, 5.0f, 5.1f, 5.1f},           // 远小框：IoU=0 → 不是候选
    };
    std::vector<std::vector<float>> scores = {{0.0f}, {0.0f}, {0.0f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};

    auto r = a.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();

    // 贴近中心：ρ=0 → w_geo = 1 > 0.9
    DEBUG_EXPECT_TRUE(res.target_classes[0] == 0);
    DEBUG_EXPECT_TRUE(res.target_weights[0] > 0.9f);

    // 漂远远框（仍是候选）：按新公式手算 —— 分母是 **GT 自身对角线** gt_diag²=0.08，
    // ρ²≈5.006e5 ⇒ ρ²/gt_diag²≈6.26e6 ⇒ 1−ratio 深负 ⇒ clamp 到 0
    DEBUG_EXPECT_TRUE(res.target_classes[1] == 0);
    const float pcx = (-1000.0f + 0.4001f) * 0.5f;   // pred 中心 = ltrb 中点（x=y）
    const float rho2 = 2.0f * (pcx - 0.5f) * (pcx - 0.5f);
    const float gt_diag2 = (0.6f - 0.4f) * (0.6f - 0.4f) +
                           (0.6f - 0.4f) * (0.6f - 0.4f);   // = 0.04+0.04 = 0.08
    const float expect_w = std::min(1.0f, std::max(0.0f, 1.0f - rho2 / gt_diag2));  // = 0
    DEBUG_EXPECT_TRUE(res.target_weights[1] < 0.5f);       // 中心偏出 GT → 显著小于 0.5
    DEBUG_EXPECT_FLOAT_EQ(res.target_weights[1], expect_w, 1e-6f);

    // 远小框（IoU=0）不入候选：保持负样本，负样本权重按规格恒 1.0
    DEBUG_EXPECT_EQ(res.target_classes[2], -1);
    DEBUG_EXPECT_FLOAT_EQ(res.target_weights[2], 1.0f, 0.0f);
}

// 3b. 改法2 存在意义用例：pred 中心**偏出 GT** 但 IoU>0 的候选，w_geo 必须显著 < 0.5
//     手算：GT (0.4,0.4,0.6,0.6) ⇒ gt 中心 (0.5,0.5)、gt_diag² = 0.2²+0.2² = 0.08
//           pred {0.55,0.55,0.75,0.75} ⇒ 中心 (0.65,0.65)（已偏出 GT 右/下边界 0.6）
//           ρ² = 2×(0.65−0.5)² = 0.045 ⇒ w = 1 − 0.045/0.08 = 1 − 0.5625 = 0.4375
//     旧式对照：c² = 外接 (0.4..0.75)² 对角 = 2×0.35² = 0.245 ⇒ w_old = 1−0.045/0.245
//              ≈ 0.8163 ≥ 0.75 ⇒ 旧公式下「<0.5」断言必红（这正是改公式的理由）。
DEBUG_TEST_F(assigner_fixture, cqglw_geo_weight_center_outside_gt_suppressed) {
    CqglwTaaAssigner a;   // 默认参数：阶段A

    std::vector<std::pair<float, float>> centers = {{0.5f, 0.5f}};   // anchor 中心在 GT 内（候选前提）
    std::vector<std::array<float, 4>> boxes = {{0.55f, 0.55f, 0.75f, 0.75f}};  // 中心 (0.65,0.65) 偏出
    std::vector<std::vector<float>> scores = {{1.0f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};

    auto r = a.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();

    // IoU = (0.6−0.55)² / (0.04+0.04−0.0025) ≈ 0.0323 > 0 ⇒ 确为候选
    DEBUG_EXPECT_EQ(res.num_pos, 1);
    DEBUG_EXPECT_EQ(res.target_classes[0], 0);

    const float expect_w = 0.4375f;   // 手算：1 − 0.045/0.08
    DEBUG_EXPECT_TRUE(res.target_weights[0] < 0.5f);      // 存在意义断言：显著小于 0.5
    DEBUG_EXPECT_FLOAT_EQ(res.target_weights[0], expect_w, 1e-5f);
}

// 4. EMA 过渡：**精确切换调用号**（原版只断言 >0，零区分力——EMA 更新位置
//     从开头挪到结尾它照样绿）。默认参数（α=0.9、阈值 0.5、ema 初值 1.0、
//     last_neg 初值 1.0）+ 每轮全正样本（每轮结尾 last_neg 更新为 0）时递推：
//       call1 = 0.9×1.0 + 0.1×1.0 = 1.0   （last_neg 仍是初值 1.0）
//       call2 = 0.9×1.0 + 0.1×0   = 0.9
//       call3 = 0.81 … call7 = 0.9⁶ ≈ 0.531 ≥ 0.5（仍门关）
//       call8 = 0.9⁷ ≈ 0.478 < 0.5 ⇒ 首次门开（与插桩日志实测 ema=0.478297 吻合）
//     ⇒ 断言前 7 轮 phase_switch_count()==0、第 8 轮 ==1；差一轮即打红。
DEBUG_TEST_F(assigner_fixture, cqglw_ema_transition_switches_key) {
    CqglwTaaAssigner a;   // 默认参数：α=0.9、阈值 0.5、ema/last_neg 初值 1.0
    std::map<std::string, std::any> p;
    p["topk"] = 1;   // 终局复测需要 topk=1 才能区分选择键
    a.configure(p);

    // 覆盖轮几何：单 anchor 全正 → 每轮 num_neg=0 → last_neg_max=0
    std::vector<std::pair<float, float>> c1 = {{0.5f, 0.5f}};
    std::vector<std::array<float, 4>> b1 = {{0.4f, 0.4f, 0.6f, 0.6f}};
    std::vector<std::vector<float>> s1 = {{1.0f}};
    std::vector<Target> g1 = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};

    // 精确切换调用号：第 1..7 次仍门关（count==0），第 8 次首次门开（count==1）
    for (int call = 1; call <= 8; ++call) {
        auto rc = a.assign(c1, b1, s1, g1);
        DEBUG_EXPECT_TRUE(rc.ok());
        DEBUG_EXPECT_EQ(rc.value().num_pos, 1);
        DEBUG_EXPECT_EQ(rc.value().num_neg, 0);
        DEBUG_EXPECT_EQ(a.phase_switch_count(), call <= 7 ? 0 : 1);
    }

    // 终局复测：用例 2 几何 + topk=1 → 阶段B 下 align 键应选 anchor1
    TwoCandGeom g;
    auto r = a.assign(g.centers, g.boxes, g.scores, g.gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 1);
    DEBUG_EXPECT_EQ(res.target_classes[1], 0);   // 切到 align 键
    DEBUG_EXPECT_EQ(res.target_classes[0], -1);
    // 诊断插桩：全程只发生过那一次 A→B 切换（终局复测已在阶段B，不再新增）
    DEBUG_EXPECT_EQ(a.phase_switch_count(), 1);
}

// 5a. 阶段B 持续顶升（F2 q_ema）：单轮高 IoU 记忆未起 → soft<1（新面孔单轮
//     align 再高也顶不上去）；连续 K 轮同 anchor 高 IoU → q_ema ≥ gtmin → soft=1。
//     参数 β=boost_ema=0.5、gtmin=0.6：soft 先算后更新 ⇒ 递推
//       轮1 soft=min(1,0/0.6)=0      → q=0.5
//       轮2 soft=min(1,0.5/0.6)=0.833 → q=0.75
//       轮3 soft=min(1,0.75/0.6)=1    → q=0.875（顶升达成）
//     R2 双路径：默认 w_geo_boost_enable=true 时路径2（w_geo≥0.8∧q≥0.1）会把居中
//     锚 soft 轮2 就顶成 1 遮蔽路径1 爬升——本用例关路径2 专测 q_ema 顶升金标。
DEBUG_TEST_F(assigner_fixture, cqglw_phase_b_boost_reaches_one) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["top_boost_negmax"] = 1.01;   // 首次 assign 即阶段B（ema 初值 1.0 < 1.01 恒真）
    p["boost_ema"] = 0.5;           // β=0.5 → 记忆 3 轮内可起
    p["top_boost_gtmin"] = 0.6;     // 质量门槛 0.6
    p["w_geo_boost_enable"] = false;  // 关路径2，专测路径1 q_ema 顶升（R2）
    a.configure(p);

    // pred 与 GT 完全重合：iou=1、w_geo=1、唯一候选 align/best=1
    std::vector<std::pair<float, float>> centers = {{0.5f, 0.5f}};
    std::vector<std::array<float, 4>> boxes = {{0.4f, 0.4f, 0.6f, 0.6f}};
    std::vector<std::vector<float>> scores = {{5.0f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};

    auto run = [&]() {
        auto r = a.assign(centers, boxes, scores, gts);
        DEBUG_EXPECT_TRUE(r.ok());
        DEBUG_EXPECT_EQ(r.value().num_pos, 1);
        DEBUG_EXPECT_TRUE(r.value().target_weights[0] > 0.9f);   // w_geo=1 且 align/best=1
        return r;
    };

    // 轮1（F2-2a）：记忆未起 → soft=0 < 1（旧 per-GT align 公式此轮 soft=1 必红）
    auto r1 = run();
    DEBUG_EXPECT_TRUE(r1.value().target_scores[0] < 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.5f, 1e-5f);          // 本轮 IoU 已进记忆

    // 轮2：soft = 0.5/0.6 ≈ 0.833 < 1（记忆爬升中）
    auto r2 = run();
    DEBUG_EXPECT_TRUE(std::fabs(r2.value().target_scores[0] - 0.8333333f) < 1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.75f, 1e-5f);

    // 轮3（F2-2b）：q_ema=0.75 ≥ 0.6 → soft=1 顶升；t=1×1×1>0.9
    auto r3 = run();
    DEBUG_EXPECT_FLOAT_EQ(r3.value().target_scores[0], 1.0f, 1e-6f);
    DEBUG_EXPECT_TRUE(r3.value().target_scores[0] * r3.value().target_weights[0] > 0.9f);
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.875f, 1e-5f);
}

// 5b. 阶段B gtmin 门槛：烂匹配 soft<1（防假 1.0）——首轮记忆未起 soft=0；
//     持续 30 轮后 q_ema 收敛于低 IoU（≈0.053 ≪ gtmin=0.5）→ soft 仍 ≪ 0.5，
//     低质量 anchor 永远拿不到顶升。
DEBUG_TEST_F(assigner_fixture, cqglw_phase_b_gtmin_blocks_bad_match) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["top_boost_negmax"] = 1.01;
    a.configure(p);

    // 中心在 GT 内但预测框只擦到 GT 角：iou≈0.053、conf=sigmoid(-3)≈0.047
    // → align≈4.8e-9；新公式 soft = min(1, q_ema/gtmin)，记忆收敛于 iou≈0.053
    std::vector<std::pair<float, float>> centers = {{0.5f, 0.5f}};
    std::vector<std::array<float, 4>> boxes = {{0.55f, 0.55f, 0.65f, 0.65f}};
    std::vector<std::vector<float>> scores = {{-3.0f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};

    auto r = a.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 1);                 // 仍是候选（中心在 GT 内、IoU>0）
    DEBUG_EXPECT_TRUE(res.target_scores[0] < 0.5f);  // 首轮记忆未起 → soft=0 < gtmin

    // 持续低质量 30 轮：q_ema → 0.053×(1−0.9³⁰) ≈ 0.051 → soft ≈ 0.102 仍 < 0.5
    for (int k = 0; k < 29; ++k) {
        auto rk = a.assign(centers, boxes, scores, gts);
        DEBUG_EXPECT_TRUE(rk.ok());
    }
    auto rl = a.assign(centers, boxes, scores, gts);   // 第 31 轮（收敛观测）
    DEBUG_EXPECT_TRUE(rl.ok());
    DEBUG_EXPECT_TRUE(rl.value().target_scores[0] < 0.2f);   // 收敛值 ≈0.102，永不可达 gtmin
    DEBUG_EXPECT_TRUE(a.q_ema_at(0) > 0.0f);                 // 记忆确在累积（非恒 0）
    DEBUG_EXPECT_TRUE(a.q_ema_at(0) < 0.06f);                // q_ema 收敛 < iou≈0.053+微余量
}

// 5c. F2-2c 换人/掉质量模拟：anchor 高 IoU 3 轮把 q_ema 顶到 0.875 后改低 IoU(0.1)
//     → soft 按 β 衰减下降（旧公式下该值为 align 极小量 ≈1.7e-6，同样 <0.5，但语义不同
//     ——本用例现在测的是 q_ema 记忆收敛，无跨步记忆旧公式下必红；单轮高 align 就顶的
//     回归由 5a 轮1 拦截）。
//     递推（β=0.5、gtmin=0.6、soft 先算后更新）：
//       轮4 soft=min(1,0.875/0.6)=1（记忆滞后一轮）→ q=0.5×0.875+0.5×0.1=0.4875
//       轮5 soft=0.4875/0.6=0.8125 → q=0.29375
//       轮6 soft=0.29375/0.6≈0.4896（继续下降）
//     R2 双路径：默认 w_geo_boost_enable=true 时路径2（w_geo≥0.8∧q≥0.1）会把居中
//     锚 soft 恒顶 1 遮蔽路径1 衰减——本用例关路径2 专测 q_ema 衰减金标。
DEBUG_TEST_F(assigner_fixture, cqglw_phase_b_q_ema_decays_when_quality_drops) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["top_boost_negmax"] = 1.01;   // 首轮即阶段B
    p["boost_ema"] = 0.5;
    p["top_boost_gtmin"] = 0.6;
    p["w_geo_boost_enable"] = false;  // 关路径2，专测路径1 q_ema 衰减（R2）
    a.configure(p);

    std::vector<std::pair<float, float>> centers = {{0.5f, 0.5f}};
    std::vector<std::vector<float>> scores = {{5.0f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};
    std::vector<std::array<float, 4>> box_good = {{0.4f, 0.4f, 0.6f, 0.6f}};   // iou=1
    std::vector<std::array<float, 4>> box_bad = {{0.42f, 0.42f, 0.50f, 0.47f}}; // iou=0.1

    // 轮1-3：高 IoU 建立记忆（同 5a：soft 0 → 0.833 → 1，q → 0.875）
    for (int k = 0; k < 3; ++k) {
        auto r = a.assign(centers, box_good, scores, gts);
        DEBUG_EXPECT_TRUE(r.ok());
    }
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.875f, 1e-5f);

    // 轮4：换低 IoU 框（仍是候选 → 仍正样本）→ soft 用旧记忆仍 =1（滞后一轮）
    auto r4 = a.assign(centers, box_bad, scores, gts);
    DEBUG_EXPECT_TRUE(r4.ok());
    DEBUG_EXPECT_EQ(r4.value().num_pos, 1);
    DEBUG_EXPECT_FLOAT_EQ(r4.value().target_scores[0], 1.0f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.4875f, 1e-5f);   // 0.5×0.875+0.5×0.1

    // 轮5-6：soft 按记忆衰减逐轮下降（换人/掉质量不再恒顶 1.0）
    auto r5 = a.assign(centers, box_bad, scores, gts);
    DEBUG_EXPECT_TRUE(r5.ok());
    const float s5 = r5.value().target_scores[0];
    DEBUG_EXPECT_TRUE(std::fabs(s5 - 0.8125f) < 1e-5f);
    DEBUG_EXPECT_TRUE(s5 < 1.0f);
    auto r6 = a.assign(centers, box_bad, scores, gts);
    DEBUG_EXPECT_TRUE(r6.ok());
    const float s6 = r6.value().target_scores[0];
    DEBUG_EXPECT_TRUE(std::fabs(s6 - 0.4895833f) < 1e-4f);
    DEBUG_EXPECT_TRUE(s6 < s5);   // 单调下降（衰减不锁死）
}

// 5d. F2-2d 非正样本衰减：两 anchor 均为正样本建记忆后，anchor1 中心移出 GT
//     变非正样本 → q_ema 按 β 纯衰减（不锁死）；anchor0 保持正样本继续累积。
DEBUG_TEST_F(assigner_fixture, cqglw_phase_b_q_ema_decays_for_non_positive) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["top_boost_negmax"] = 1.01;   // 首轮即阶段B
    p["boost_ema"] = 0.5;
    p["top_boost_gtmin"] = 0.6;
    a.configure(p);

    // 两 anchor 中心均在 GT 内、预测框与 GT 重合（iou=1），默认 topk=13 → 双正样本
    std::vector<std::pair<float, float>> centers = {{0.45f, 0.45f}, {0.55f, 0.55f}};
    std::vector<std::array<float, 4>> boxes = {
        {0.4f, 0.4f, 0.6f, 0.6f},
        {0.4f, 0.4f, 0.6f, 0.6f},
    };
    std::vector<std::vector<float>> scores = {{5.0f}, {5.0f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};

    // 轮1-2：双正样本建记忆
    for (int k = 0; k < 2; ++k) {
        auto r = a.assign(centers, boxes, scores, gts);
        DEBUG_EXPECT_TRUE(r.ok());
        DEBUG_EXPECT_EQ(r.value().num_pos, 2);
    }
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.75f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(1), 0.75f, 1e-5f);

    // 轮3：anchor1 中心移出 GT → 非候选 → 非正样本 → 纯 β 衰减
    centers[1] = {0.1f, 0.1f};
    auto r3 = a.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r3.ok());
    DEBUG_EXPECT_EQ(r3.value().num_pos, 1);                 // 仅 anchor0 正样本
    DEBUG_EXPECT_EQ(r3.value().target_classes[1], -1);
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.875f, 1e-5f);    // 正样本继续累积
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(1), 0.375f, 1e-5f);    // 0.5×0.75（衰减向 0）

    // 轮4：继续几何衰减
    auto r4 = a.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r4.ok());
    DEBUG_EXPECT_TRUE(a.q_ema_at(1) < 0.2f);                // ≈0.1875
    DEBUG_EXPECT_TRUE(a.q_ema_at(1) > 0.0f);
}

// 5e. F3.4 心跳观测：阶段A 心跳计数器 phase_a_calls_ 随 assign 增长；
//     跑满 100 次（低开销微几何，恒阶段A——高 conf 负样本保持 last_neg≈1 ⇒ ema 不掉）
//     触发一次整百心跳打印路径（输出内容无法从断言层捕获，按规格采用
//     「计数器访问器 + 断言计数增长」的轻量判据）。
DEBUG_TEST_F(assigner_fixture, cqglw_phase_a_heartbeat_counter) {
    CqglwTaaAssigner a;   // 默认阈值 0.5：恒阶段A 前提由下方几何保证

    // anchor0 在 GT 内（正样本）；anchor1 中心在 GT 外（恒非正、logit 5 → 负样本
    // conf≈0.9999 ⇒ last_neg≈1 ⇒ ema 恒≈1 ≥ 0.5 ⇒ 100 轮不切阶段A）
    std::vector<std::pair<float, float>> centers = {{0.5f, 0.5f}, {0.1f, 0.1f}};
    std::vector<std::array<float, 4>> boxes = {
        {0.4f, 0.4f, 0.6f, 0.6f},
        {0.05f, 0.05f, 0.15f, 0.15f},
    };
    std::vector<std::vector<float>> scores = {{1.0f}, {5.0f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};

    DEBUG_EXPECT_EQ(a.phase_a_calls(), 0);
    for (int k = 0; k < 100; ++k) {
        auto r = a.assign(centers, boxes, scores, gts);
        DEBUG_EXPECT_TRUE(r.ok());
        DEBUG_EXPECT_EQ(r.value().num_pos, 1);   // 全程阶段A（阶段B 会改选样但此断言不变，
                                                 // 真正判据在下方切换计数）
        DEBUG_EXPECT_EQ(a.phase_switch_count(), 0);   // 恒阶段A（不切 = 心跳属阶段A）
    }
    DEBUG_EXPECT_EQ(a.phase_a_calls(), 100);          // 计数增长到整百（心跳打印路径触发）
    DEBUG_EXPECT_TRUE(a.q_ema_at(0) >= 0.0f);         // 记忆已挂载（size=num_pred）
    DEBUG_EXPECT_TRUE(a.q_ema_at(1) >= 0.0f);
}

// 6. 贪心兜底：微型 GT 不含任何网格中心 → greedy_fallback=true 时
//     每 GT 按最大 IoU 强制造正样本；关掉则 num_pos==0
//     R3a 语义修复：补入 soft 不再恒 1 —— clamp(iou,0,1)（本例 IoU≈0.0044 →
//     soft≈0.0044 < 0.1，旧 soft=1（垃圾框拿最大梯度）下本断言必红）；w 仍恒 1。
DEBUG_TEST_F(assigner_fixture, cqglw_greedy_fallback) {
    // GT 微缩在 (0.3,0.3)-(0.31,0.31)：不含 anchor 中心 (0.5,0.5)/(0.1,0.1) → 无候选
    std::vector<std::pair<float, float>> centers = {{0.5f, 0.5f}, {0.1f, 0.1f}};
    std::vector<std::array<float, 4>> boxes = {
        {0.0f, 0.0f, 0.2f, 0.2f},      // 与 GT 无交叠（iou=0）
        {0.25f, 0.25f, 0.4f, 0.4f},    // 与 GT 有交叠（iou≈0.0044）
    };
    std::vector<std::vector<float>> scores = {{0.5f}, {0.5f}};
    std::vector<Target> gts = {Target{0, 0.3f, 0.3f, 0.31f, 0.31f}};

    // 开（默认）：兜底选 IoU 最大的 anchor1
    CqglwTaaAssigner on;
    auto r1 = on.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r1.ok());
    const auto& res1 = r1.value();
    DEBUG_EXPECT_EQ(res1.num_pos, 1);
    DEBUG_EXPECT_EQ(res1.target_gt_inds[1], 0);
    DEBUG_EXPECT_EQ(res1.target_classes[1], 0);
    // R3a：soft = clamp(iou,0,1)。手算 IoU = 0.0001/0.0225 ≈ 0.0044444
    //（inter=(0.3..0.31)²=1e-4，union=0.0225+1e-4−1e-4=0.0225）；
    // 旧断言 soft==1.0（垃圾框拿最大梯度）在 R3a 下必红 → 改断言属预期语义修复。
    DEBUG_EXPECT_TRUE(std::fabs(res1.target_scores[1] - 0.0044444f) < 1e-5f);
    DEBUG_EXPECT_TRUE(res1.target_scores[1] < 0.1f);              // 核心判据：低 IoU 兜底 t<0.1
    DEBUG_EXPECT_TRUE(res1.target_scores[1] * res1.target_weights[1] < 0.1f);   // t = soft×w < 0.1
    DEBUG_EXPECT_FLOAT_EQ(res1.target_weights[1], 1.0f, 0.0f);    // w=1 不变
    DEBUG_EXPECT_EQ(res1.target_classes[0], -1);

    // 关（int 回退路径）：零正样本
    CqglwTaaAssigner off;
    std::map<std::string, std::any> p;
    p["greedy_fallback"] = 0;
    off.configure(p);
    auto r2 = off.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r2.ok());
    DEBUG_EXPECT_EQ(r2.value().num_pos, 0);
    DEBUG_EXPECT_EQ(r2.value().num_neg, 2);
}

// R3a-1. 多 GT 饥饿逐 GT 兜底：GT1 唯一候选被序号更小的 GT0 抢占 → GT1 正常
//        选择零正样本。旧「全局 num_pos==0 才触发」下 GT1 整格全负（错监督）；
//        R3a 后逐 GT 兜底为 GT1 补入（R3a 前 target_gt_inds[1]==-1 / num_pos==1
//        必红）。补入锚 IoU≈0.0052 → soft=clamp(iou)≈0.0052 < 0.1（顺带覆盖
//        「兜底 soft 不恒 1」低 IoU 判据）；GT0 不受影响走正常 soft 公式。
DEBUG_TEST_F(assigner_fixture, cqglw_r3a_starved_gt_gets_fallback) {
    // GT0 类0 = (0.3,0.3)-(0.7,0.7)；GT1 类1 = (0.55,0.55)-(0.9,0.9)（两 GT 重叠）
    std::vector<Target> gts = {
        Target{0, 0.3f, 0.3f, 0.7f, 0.7f},
        Target{1, 0.55f, 0.55f, 0.9f, 0.9f},
    };
    std::vector<std::pair<float, float>> centers = {
        {0.6f, 0.6f},    // a0 中心 ∈ GT0 ∩ GT1 → 双候选（被 GT0 抢先占用）
        {0.1f, 0.1f},    // a1 中心 ∉ 两 GT → 永不入正常候选集
    };
    std::vector<std::array<float, 4>> boxes = {
        {0.5f, 0.5f, 0.8f, 0.8f},    // 对 GT0 IoU=0.04/0.21≈0.1905、对 GT1 IoU=0.0625/0.15≈0.4167
        {0.0f, 0.0f, 0.6f, 0.6f},    // 中心外但与 GT1 交叠：IoU=0.0025/0.48≈0.0052083
    };
    std::vector<std::vector<float>> scores = {{0.5f, 0.5f}, {0.5f, 0.5f}};

    CqglwTaaAssigner a;   // 默认 greedy_fallback=true
    auto r = a.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();

    // 正常选择：GT0 先占 a0；GT1 唯一候选 a0 已被占 → 兜底前 GT1 零正样本
    DEBUG_EXPECT_EQ(res.target_gt_inds[0], 0);
    DEBUG_EXPECT_EQ(res.target_classes[0], 0);
    // R3a 兜底：a1 是未占用且 IoU>0 的最大者 → 补给 GT1（R3a 前此断言红）
    DEBUG_EXPECT_EQ(res.num_pos, 2);
    DEBUG_EXPECT_EQ(res.target_gt_inds[1], 1);
    DEBUG_EXPECT_EQ(res.target_classes[1], 1);
    // 兜底 soft = clamp(iou,0,1) ≈ 0.0052083（旧 soft=1 必红）；t=soft×w<0.1
    DEBUG_EXPECT_TRUE(std::fabs(res.target_scores[1] - 0.0052083f) < 1e-5f);
    DEBUG_EXPECT_TRUE(res.target_scores[1] < 0.1f);
    DEBUG_EXPECT_TRUE(res.target_scores[1] * res.target_weights[1] < 0.1f);
    DEBUG_EXPECT_FLOAT_EQ(res.target_weights[1], 1.0f, 0.0f);   // w 保持 1
    // GT0 正常路径不受兜底影响：单候选当选 = 自己的 IoU ≈ 0.190476（非兜底 soft）
    DEBUG_EXPECT_TRUE(std::fabs(res.target_scores[0] - 0.190476f) < 1e-4f);

    // 对照：关兜底 → GT1 保持零正样本（证明补入确实来自 per-GT 兜底）
    CqglwTaaAssigner off;
    std::map<std::string, std::any> p;
    p["greedy_fallback"] = false;
    off.configure(p);
    auto r2 = off.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r2.ok());
    DEBUG_EXPECT_EQ(r2.value().num_pos, 1);
    DEBUG_EXPECT_EQ(r2.value().target_gt_inds[1], -1);
}

// R3a-2. 兜底 soft 高 IoU 侧：GT 无任何网格中心（无候选）但存在与之大幅重叠的
//        anchor（IoU≈0.694）→ 兜底补入 soft=0.694（相称给量、仍 <1 不顶格）。
DEBUG_TEST_F(assigner_fixture, cqglw_r3a_fallback_soft_high_iou) {
    std::vector<std::pair<float, float>> centers = {{0.1f, 0.1f}};   // 中心 ∉ GT → 无候选
    std::vector<std::array<float, 4>> boxes = {{0.38f, 0.38f, 0.62f, 0.62f}};
    std::vector<std::vector<float>> scores = {{0.5f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};

    CqglwTaaAssigner a;
    auto r = a.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 1);
    DEBUG_EXPECT_EQ(res.target_gt_inds[0], 0);
    // 手算 IoU：inter=0.2²=0.04，union=0.0576+0.04−0.04=0.0576 → 0.694444
    DEBUG_EXPECT_TRUE(std::fabs(res.target_scores[0] - 0.694444f) < 1e-4f);
    DEBUG_EXPECT_TRUE(res.target_scores[0] > 0.5f);   // 高 IoU 兜底拿相称监督
    DEBUG_EXPECT_TRUE(res.target_scores[0] < 1.0f);   // 但不再顶格（旧 soft=1 才会 =1）
    DEBUG_EXPECT_FLOAT_EQ(res.target_weights[0], 1.0f, 0.0f);
}

// R3b. 饥饿 GT 负样本 falloff 豁免开关（falloff_skip_starved_gt）：
//      轮1-2 GT1 正常拿 a2 为正样本建 q_ema（β=0.5 → q=1/9 收敛至 0.0833333）；
//      轮3 换框使 a2 对 GT1 IoU=0 → GT1 失去全部候选 → 饥饿（且无 IoU>0 锚可兜底），
//      a2 掉为负样本但 center 仍在 GT1 内、q_ema>0。
//        默认关（现行为）：w = 1+(k−1)·q = 1+4×0.0833333 = 1.333333 > 1；
//        开启：a2 ∈ 饥饿 GT 中心区 → 豁免 falloff，w 恒 1.0 精确。
DEBUG_TEST_F(assigner_fixture, cqglw_r3b_starved_gt_neg_falloff_exempt) {
    std::vector<Target> gts = {
        Target{0, 0.3f, 0.3f, 0.7f, 0.7f},
        Target{1, 0.2f, 0.2f, 0.21f, 0.21f},   // 微小 GT（仅容纳 a2 中心）
    };
    std::vector<std::pair<float, float>> centers = {
        {0.4f, 0.4f}, {0.6f, 0.6f}, {0.205f, 0.205f},
    };
    std::vector<std::vector<float>> scores = {{0.5f, 0.5f}, {0.5f, 0.5f}, {0.5f, 0.5f}};
    const std::vector<std::array<float, 4>> boxes_r12 = {
        {0.35f, 0.35f, 0.65f, 0.65f},   // a0：GT0 候选（IoU=0.09/0.16=0.5625）
        {0.5f, 0.5f, 0.7f, 0.7f},       // a1：GT0 候选（IoU=0.04/0.16=0.25）
        {0.19f, 0.19f, 0.22f, 0.22f},   // a2：GT1 候选（IoU=0.0001/0.0009=1/9）
    };
    // 轮3：a2 换框 → 与 GT1 无交叠（IoU=0，中心仍在 GT1 → 非候选 → 负样本）
    std::vector<std::array<float, 4>> boxes_r3 = boxes_r12;
    boxes_r3[2] = {0.5f, 0.5f, 0.55f, 0.55f};

    // 两台分配器：默认关 / 显式开（其余配置一致）
    CqglwTaaAssigner off_a;
    CqglwTaaAssigner on_a;
    std::map<std::string, std::any> p;
    p["boost_ema"] = 0.5;                       // β=0.5 → q 快速分化
    p["falloff_skip_starved_gt"] = true;        // 开启 R3b 豁免
    on_a.configure(p);
    std::map<std::string, std::any> p_off;
    p_off["boost_ema"] = 0.5;
    off_a.configure(p_off);

    auto round12 = [&](CqglwTaaAssigner& asg) {
        for (int k = 0; k < 2; ++k) {
            auto rr = asg.assign(centers, boxes_r12, scores, gts);
            DEBUG_EXPECT_TRUE(rr.ok());
            DEBUG_EXPECT_EQ(rr.value().num_pos, 3);   // a0/a1→GT0、a2→GT1（建记忆）
            DEBUG_EXPECT_EQ(rr.value().target_gt_inds[2], 1);
        }
    };
    round12(off_a);
    round12(on_a);
    // q_ema(a2) = β·q+(1−β)·(1/9) 两轮 → 0.0833333（两侧一致）
    DEBUG_EXPECT_TRUE(std::fabs(off_a.q_ema_at(2) - 0.0833333f) < 1e-5f);
    DEBUG_EXPECT_TRUE(std::fabs(on_a.q_ema_at(2) - 0.0833333f) < 1e-5f);

    // 轮3：a2 掉为负样本
    auto r3_off = off_a.assign(centers, boxes_r3, scores, gts);
    auto r3_on = on_a.assign(centers, boxes_r3, scores, gts);
    DEBUG_EXPECT_TRUE(r3_off.ok() && r3_on.ok());
    DEBUG_EXPECT_EQ(r3_off.value().target_classes[2], -1);   // 负样本
    DEBUG_EXPECT_EQ(r3_on.value().target_classes[2], -1);
    DEBUG_EXPECT_EQ(r3_off.value().num_pos, 2);              // GT1 饥饿且无可兜底 IoU>0 锚
    DEBUG_EXPECT_EQ(r3_on.value().num_pos, 2);
    // 默认关：现行为 w = 1+4×0.0833333 = 1.333333（>1 的压制在）
    DEBUG_EXPECT_TRUE(std::fabs(r3_off.value().target_weights[2] - 1.3333333f) < 1e-4f);
    DEBUG_EXPECT_TRUE(r3_off.value().target_weights[2] > 1.2f);
    // 开启：饥饿 GT（GT1 兜底前零正样本）中心区豁免 → w 恒 1.0 精确
    DEBUG_EXPECT_FLOAT_EQ(r3_on.value().target_weights[2], 1.0f, 0.0f);
    // 非豁免锚不受开关影响：a0/a1 是正样本，w 走阶段A 正常公式（两侧一致）
    DEBUG_EXPECT_FLOAT_EQ(r3_off.value().target_weights[0],
                          r3_on.value().target_weights[0], 0.0f);
}

// 7. 空 GT：全负，target_weights 尺寸 = na 且全 1
DEBUG_TEST_F(assigner_fixture, cqglw_empty_gt_all_negative_weights_one) {
    CqglwTaaAssigner a;
    std::vector<std::pair<float, float>> centers = {{0.5f, 0.5f}, {0.3f, 0.3f}, {0.7f, 0.7f}};
    std::vector<std::array<float, 4>> boxes = {
        {0.4f, 0.4f, 0.6f, 0.6f},
        {0.25f, 0.25f, 0.35f, 0.35f},
        {0.55f, 0.55f, 0.85f, 0.85f},
    };
    std::vector<std::vector<float>> scores = {{0.8f}, {0.3f}, {0.5f}};
    std::vector<Target> gts;   // 空

    auto r = a.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 0);
    DEBUG_EXPECT_EQ(res.num_neg, 3);
    DEBUG_EXPECT_EQ(static_cast<int>(res.target_weights.size()), 3);
    for (float w : res.target_weights) {
        DEBUG_EXPECT_FLOAT_EQ(w, 1.0f, 0.0f);
    }
    for (int c : res.target_classes) {
        DEBUG_EXPECT_EQ(c, -1);
    }
}

// ==============================================================================
// R6 新增用例：特性 A（选样键 EMA 滑窗 align_ema）+ 特性 C-soft（负样本 q_ema 加权）
// ==============================================================================

// R6-T1. align_ema / falloff_boost：默认值（0.9/5.0）、double+float configure 生效、
//        非法值拒收保默认（align_ema：<0 与 >=1；falloff_boost：<1）、
//        **0/1 合法**（align_ema=0 = 关闭滑窗保持 0、falloff_boost=1 = 关闭保持 1）
DEBUG_TEST_F(assigner_fixture, cqglw_align_ema_falloff_configure) {
    CqglwTaaAssigner a;
    // 默认值
    DEBUG_EXPECT_TRUE(std::fabs(a.align_ema() - 0.9f) < 1e-6f);      // λ 默认 0.9
    DEBUG_EXPECT_TRUE(std::fabs(a.falloff_boost() - 5.0f) < 1e-6f);  // k 默认 5.0

    // double（JSON number 同型）路径生效
    std::map<std::string, std::any> p;
    p["align_ema"] = 0.8;
    p["falloff_boost"] = 3.0;
    a.configure(p);
    DEBUG_EXPECT_TRUE(std::fabs(a.align_ema() - 0.8f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(a.falloff_boost() - 3.0f) < 1e-6f);

    // float（代码路径）生效
    std::map<std::string, std::any> pf;
    pf["align_ema"] = 0.7f;
    pf["falloff_boost"] = 2.5f;
    a.configure(pf);
    DEBUG_EXPECT_TRUE(std::fabs(a.align_ema() - 0.7f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(a.falloff_boost() - 2.5f) < 1e-6f);

    // 非法值拒收保**内建默认**（不是保旧值）
    std::map<std::string, std::any> pn1;
    pn1["align_ema"] = -0.1;   // <0 非法（负键破坏排序语义）
    a.configure(pn1);
    DEBUG_EXPECT_TRUE(std::fabs(a.align_ema() - 0.9f) < 1e-6f);      // 回 0.9

    std::map<std::string, std::any> pn2;
    pn2["align_ema"] = 1.0;    // >=1 非法（λ=1 记忆永不吸收新 align → 锁死平局）
    a.configure(pn2);
    DEBUG_EXPECT_TRUE(std::fabs(a.align_ema() - 0.9f) < 1e-6f);      // 回 0.9

    std::map<std::string, std::any> pn3;
    pn3["falloff_boost"] = 0.5;  // <1 非法（负权重反转压制方向）
    a.configure(pn3);
    DEBUG_EXPECT_TRUE(std::fabs(a.falloff_boost() - 5.0f) < 1e-6f);  // 回 5.0

    // 合法边界：0/1 不得被拒收
    std::map<std::string, std::any> p0;
    p0["align_ema"] = 0.0;      // 0 合法 = 关闭时间滑窗（选样键回本轮 align；多 GT 为 per-anchor 代表值，单 GT 与 R4 逐位等价）
    p0["falloff_boost"] = 1.0;  // 1 合法 = 完全关闭加权（w 恒 1）
    a.configure(p0);
    DEBUG_EXPECT_TRUE(std::fabs(a.align_ema() - 0.0f) < 1e-6f);      // 保持 0
    DEBUG_EXPECT_TRUE(std::fabs(a.falloff_boost() - 1.0f) < 1e-6f);  // 保持 1
}

// R6-T2. 阶段B 选样键 EMA 滑窗稳定性（特性 A 核心）：
//        单 GT、两候选锚、score 固定（logit ±0.5）、IoU/box 交替抖动使
//        **本轮 align 排序逐轮翻转**——
//          高轮（轮1/3）：a0 IoU=0.9 vs a1 IoU=0.3 ⇒ 本轮 align a0 大胜
//          翻转轮（轮2/4）：a0 IoU=0.4 vs a1 IoU=0.45 ⇒ 本轮 align a1 微胜
//        top_boost_negmax=1.01 ⇒ 首轮即阶段B（状态机门恒开）。
//        λ=0.9（默认）：首帧 q_align 全 0 ⇒ 轮1 与本轮单调等价选 a0；
//          轮2 起 d = 0.9×(0.1·Δ_high) + 0.1·δ_small ≈ +0.0375 > 0
//          （历史主导，微小翻轮被压住）⇒ 轮2/3/4 连续选 a0 —— 从第二轮起断言。
//        λ=0 对照（0 合法 = 关闭滑窗）：选样键 = 本轮 align ⇒ 轮1 a0、轮2 a1、
//          轮3 a0、轮4 a1 —— 逐轮翻转（无滑窗的 R4 旧行为）。
DEBUG_TEST_F(assigner_fixture, cqglw_align_ema_window_stabilizes_selection) {
    // GT 0.2×0.2=0.04；框居中 GT（pred ⊂ GT ⇒ IoU = side²/0.04）；anchor 中心另给
    const float s90 = std::sqrt(0.036f);   // → IoU 0.90
    const float s30 = std::sqrt(0.012f);   // → IoU 0.30
    const float s40 = std::sqrt(0.016f);   // → IoU 0.40
    const float s45 = std::sqrt(0.018f);   // → IoU 0.45
    auto box_of = [](float side) {
        const float h = side * 0.5f;
        return std::array<float, 4>{0.5f - h, 0.5f - h, 0.5f + h, 0.5f + h};
    };
    std::vector<std::pair<float, float>> centers = {{0.47f, 0.47f}, {0.53f, 0.53f}};  // 均 ∈ GT
    std::vector<std::vector<float>> scores = {{0.5f}, {-0.5f}};   // 固定 conf ≈ 0.622 / 0.378
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};
    const std::vector<std::array<float, 4>> boxes_hi  = {box_of(s90), box_of(s30)};  // 高轮
    const std::vector<std::array<float, 4>> boxes_rot = {box_of(s40), box_of(s45)};  // 翻转轮

    // 各跑 4 轮（奇数轮高、偶数轮翻转），收集每轮当选 anchor
    auto run = [&](CqglwTaaAssigner& asg, std::vector<int>& winners) {
        for (int r = 1; r <= 4; ++r) {
            const auto& bb = (r % 2 == 1) ? boxes_hi : boxes_rot;
            auto rr = asg.assign(centers, bb, scores, gts);
            DEBUG_EXPECT_TRUE(rr.ok());
            const auto& res = rr.value();
            DEBUG_EXPECT_EQ(res.num_pos, 1);   // topk=1 ⇒ 每轮恰一个正样本
            int win = -1;
            for (size_t i = 0; i < res.target_classes.size(); ++i) {
                if (res.target_classes[i] >= 0) win = static_cast<int>(i);
            }
            DEBUG_EXPECT_TRUE(win >= 0);
            winners.push_back(win);
        }
    };

    // λ=0.9 默认：滑窗稳定 —— 从第二轮起 a0 连续入选（不逐轮翻转）
    CqglwTaaAssigner a_w;
    std::map<std::string, std::any> pw;
    pw["topk"] = 1;
    pw["top_boost_negmax"] = 1.01;   // 首轮即阶段B
    a_w.configure(pw);
    std::vector<int> win_a;
    run(a_w, win_a);
    DEBUG_EXPECT_EQ(static_cast<int>(win_a.size()), 4);
    DEBUG_EXPECT_EQ(win_a[0], 0);   // 轮1 首帧单调等价（双方一致，不作区分）
    for (int r = 1; r < 4; ++r) {
        DEBUG_EXPECT_EQ(win_a[r], 0);   // 轮2/3/4 连续 a0：本轮翻转被历史记忆压住
    }

    // λ=0 对照：关闭滑窗 ⇒ 选样随本轮 align 排序逐轮翻转
    CqglwTaaAssigner a_0;
    std::map<std::string, std::any> p0;
    p0["topk"] = 1;
    p0["top_boost_negmax"] = 1.01;
    p0["align_ema"] = 0.0;   // 0 合法 = 关闭滑窗
    a_0.configure(p0);
    std::vector<int> win_b;
    run(a_0, win_b);
    DEBUG_EXPECT_EQ(static_cast<int>(win_b.size()), 4);
    DEBUG_EXPECT_EQ(win_b[0], 0);   // 轮1 高轮 a0
    DEBUG_EXPECT_EQ(win_b[1], 1);   // 轮2 翻转轮 a1（随本轮 = 无滑窗旧行为）
    DEBUG_EXPECT_EQ(win_b[2], 0);   // 轮3 高轮 a0
    DEBUG_EXPECT_EQ(win_b[3], 1);   // 轮4 翻转轮 a1（逐轮翻转）
}

// R6-T3. 负样本 q_ema 加权填充（C-soft）：
//        掉出正样本集的高 q_ema 锚 w = 1+(k−1)·q（**更新前**的 q_ema——
//        轮3 断言 4.0 = 1+4×0.75 而非更新后 0.375 对应的 2.5，时序判据）；
//        从未正样本 q_ema=0 者 w=1 精确；正样本 w 不走该式；
//        falloff_boost=1（合法=关闭）后负样本全 w=1。
DEBUG_TEST_F(assigner_fixture, cqglw_neg_falloff_weights_by_q_ema) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["boost_ema"] = 0.5;   // β=0.5 → q_ema 两轮即分化（0 → 0.5 → 0.75）
    a.configure(p);

    // a0/a1 中心在 GT 内、框与 GT 全等（IoU=1）；a2 中心恒在 GT 外（从未正样本）
    std::vector<std::pair<float, float>> centers = {
        {0.45f, 0.45f}, {0.55f, 0.55f}, {0.1f, 0.1f}};
    std::vector<std::array<float, 4>> boxes = {
        {0.4f, 0.4f, 0.6f, 0.6f},
        {0.4f, 0.4f, 0.6f, 0.6f},
        {0.05f, 0.05f, 0.15f, 0.15f},
    };
    std::vector<std::vector<float>> scores = {{5.0f}, {5.0f}, {5.0f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};

    // 轮1-2：a0/a1 双正建记忆（q: 0 → 0.5 → 0.75）；a2 恒负 q 恒 0
    for (int k = 0; k < 2; ++k) {
        auto r = a.assign(centers, boxes, scores, gts);
        DEBUG_EXPECT_TRUE(r.ok());
        DEBUG_EXPECT_EQ(r.value().num_pos, 2);
    }
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(1), 0.75f, 1e-5f);   // 记忆已分化
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(2), 0.0f, 1e-6f);    // 从未正样本恒 0

    // 轮3：a1 中心移出 GT → 掉出正样本集 → 负样本；
    // w 用**更新前** q_ema=0.75 ⇒ w = 1 + (5−1)×0.75 = 4.0（若用更新后的
    // 0.375 会得 2.5 → 本断言红，锁死「先填后更新」时序）
    std::vector<std::pair<float, float>> centers_out = centers;
    centers_out[1] = {0.1f, 0.1f};
    auto r3 = a.assign(centers_out, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r3.ok());
    DEBUG_EXPECT_EQ(r3.value().target_classes[1], -1);                 // 掉出者 = 负样本
    DEBUG_EXPECT_FLOAT_EQ(r3.value().target_weights[1], 4.0f, 1e-5f);  // 1+4×0.75
    // 从未正样本 q_ema=0 → w = 1 精确
    DEBUG_EXPECT_EQ(r3.value().target_classes[2], -1);
    DEBUG_EXPECT_FLOAT_EQ(r3.value().target_weights[2], 1.0f, 0.0f);
    // 正样本 w 不走负样本公式（本场景 w_geo=1、align 比=1 ⇒ w ≤ 1）
    DEBUG_EXPECT_EQ(r3.value().target_classes[0], 0);
    DEBUG_EXPECT_TRUE(r3.value().target_weights[0] <= 1.0f + 1e-6f);

    // 轮4：轮3 末 q_ema 按 β 衰减为 0.375 ⇒ 本轮更新前 w = 1+4×0.375 = 2.5（衰减链）
    auto r4 = a.assign(centers_out, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r4.ok());
    DEBUG_EXPECT_FLOAT_EQ(r4.value().target_weights[1], 2.5f, 1e-5f);

    // falloff_boost=1（合法 = 完全关闭）→ 负样本全 w=1（q_ema 记忆仍在但不参与）
    std::map<std::string, std::any> p1;
    p1["falloff_boost"] = 1.0;
    a.configure(p1);
    auto r5 = a.assign(centers_out, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r5.ok());
    for (size_t i = 0; i < r5.value().target_classes.size(); ++i) {
        if (r5.value().target_classes[i] < 0) {
            DEBUG_EXPECT_FLOAT_EQ(r5.value().target_weights[i], 1.0f, 0.0f);
        }
    }
}

// ==============================================================================
// behavior_rev：默认值版本锚（T2；E2 缺省 V1 / E3 V1≡V2 / E6 显式键永远赢）
// ==============================================================================

namespace {

// 全部 25 键访问器逐一比对（精确 ==：两条路径都来自同一组 float/bool/int 字面量，
// any_cast 链保位 ⇒ 精确相等即位级相等，不用容差掩盖漂移）
void expect_assigner_params_identical(const CqglwTaaAssigner& a, const CqglwTaaAssigner& b) {
    DEBUG_EXPECT_TRUE(a.topk() == b.topk());
    DEBUG_EXPECT_TRUE(a.alpha() == b.alpha());
    DEBUG_EXPECT_TRUE(a.beta() == b.beta());
    DEBUG_EXPECT_TRUE(a.eps() == b.eps());
    DEBUG_EXPECT_TRUE(a.negmax_threshold() == b.negmax_threshold());
    DEBUG_EXPECT_TRUE(a.ema_alpha() == b.ema_alpha());
    DEBUG_EXPECT_TRUE(a.gtmin() == b.gtmin());
    DEBUG_EXPECT_TRUE(a.boost_ema() == b.boost_ema());
    DEBUG_EXPECT_TRUE(a.soft_gamma() == b.soft_gamma());
    DEBUG_EXPECT_TRUE(a.soft_floor() == b.soft_floor());
    DEBUG_EXPECT_TRUE(a.align_ema() == b.align_ema());
    DEBUG_EXPECT_TRUE(a.stage_a_score_ema() == b.stage_a_score_ema());
    DEBUG_EXPECT_TRUE(a.conflict_rule() == b.conflict_rule());
    DEBUG_EXPECT_TRUE(a.falloff_boost() == b.falloff_boost());
    DEBUG_EXPECT_TRUE(a.greedy_fallback() == b.greedy_fallback());
    DEBUG_EXPECT_TRUE(a.falloff_skip_starved_gt() == b.falloff_skip_starved_gt());
    DEBUG_EXPECT_TRUE(a.monitor_interval() == b.monitor_interval());
    DEBUG_EXPECT_TRUE(a.min_pos_iou() == b.min_pos_iou());
    DEBUG_EXPECT_TRUE(a.size_select_gamma() == b.size_select_gamma());
    DEBUG_EXPECT_TRUE(a.select_w_geo_gamma() == b.select_w_geo_gamma());
    DEBUG_EXPECT_TRUE(a.w_geo_boost_enable() == b.w_geo_boost_enable());
    DEBUG_EXPECT_TRUE(a.w_geo_boost_min() == b.w_geo_boost_min());
    DEBUG_EXPECT_TRUE(a.w_geo_boost_qmin() == b.w_geo_boost_qmin());
    DEBUG_EXPECT_TRUE(a.boost_no_align_dilute() == b.boost_no_align_dilute());
    // 注：behavior_rev 不在参数面比对内——V1 臂与 V2 臂的 rev 标识本身不同（V1 vs V2
    // 是预期），E3 要求相同的是**参数与行为**；rev 标识相等与否由各用例单独断言。
}

// 全部访问器 == 全新实例内建默认（= V1 展开值的可执行核对）
void expect_assigner_params_are_v1_defaults(const CqglwTaaAssigner& a) {
    CqglwTaaAssigner fresh;
    expect_assigner_params_identical(a, fresh);
    DEBUG_EXPECT_STREQ(a.behavior_rev().c_str(), "V1");
}

// 状态机+记忆读数逐一比对（位级：assign 调用序列相同 ⇒ 状态演化必须逐位一致）
void expect_assigner_state_identical(const CqglwTaaAssigner& a, const CqglwTaaAssigner& b,
                                     size_t n) {
    DEBUG_EXPECT_TRUE(a.phase_switch_count() == b.phase_switch_count());
    DEBUG_EXPECT_TRUE(a.phase_a_calls() == b.phase_a_calls());
    DEBUG_EXPECT_TRUE(a.in_phase_b() == b.in_phase_b());
    DEBUG_EXPECT_TRUE(a.ema_value() == b.ema_value());
    for (size_t i = 0; i < n; ++i) {
        DEBUG_EXPECT_TRUE(a.q_ema_at(i) == b.q_ema_at(i));
        DEBUG_EXPECT_TRUE(a.q_align_at(i) == b.q_align_at(i));
    }
}

// 6 轮状态演化场景（4 锚 2 GT：两锚在 GT0、一锚在 GT1、一锚在外——覆盖候选/落选/
// 负样本衰减/兜底不触发的常规路径；第 4 轮起把 anchor2 中心移出 GT1 诱发记忆衰减）
void run_state_evolution(CqglwTaaAssigner& a) {
    std::vector<std::pair<float, float>> centers = {
        {0.45f, 0.45f}, {0.55f, 0.55f}, {0.80f, 0.80f}, {0.10f, 0.10f}};
    std::vector<std::array<float, 4>> boxes = {
        {0.42f, 0.42f, 0.48f, 0.48f},    // GT0 内小框（低 IoU 高 conf 臂见 scores）
        {0.405f, 0.405f, 0.595f, 0.595f},// GT0 内大框（高 IoU）
        {0.70f, 0.70f, 0.95f, 0.95f},    // GT1 内
        {0.05f, 0.05f, 0.15f, 0.15f},    // 两 GT 外（恒负样本）
    };
    std::vector<std::vector<float>> scores = {{2.1f}, {-1.0f}, {0.7f}, {3.0f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f},
                               Target{1, 0.7f, 0.7f, 0.95f, 0.95f}};
    for (int r = 0; r < 6; ++r) {
        if (r == 3) centers[2] = {0.10f, 0.10f};   // anchor2 移出 GT1 → 掉出正样本集
        auto rr = a.assign(centers, boxes, scores, gts);
        DEBUG_EXPECT_TRUE(rr.ok());
    }
}

} // namespace

// 1. 键表形状：25 键（24 分配器键 + behavior_rev 末尾）、顺序固定、map_only 恒 true。
//    顺序是 serialize 输出序的事实源——被意外重排会改变回环 JSON 逐字节形态，此处钉死。
DEBUG_TEST_F(assigner_fixture, cqglw_config_keys_table_shape) {
    CqglwTaaAssigner a;
    const auto& keys = a.config_keys();
    DEBUG_EXPECT_EQ(keys.size(), static_cast<size_t>(25));
    const char* expect_order[] = {
        "topk", "alpha", "beta", "eps", "top_boost_negmax", "top_boost_ema",
        "top_boost_gtmin", "boost_ema", "soft_gamma", "soft_floor", "align_ema",
        "falloff_boost", "greedy_fallback", "falloff_skip_starved_gt",
        "monitor_interval", "stage_a_score_ema", "conflict_rule", "min_pos_iou",
        "size_select_gamma", "select_w_geo_gamma", "w_geo_boost_enable",
        "w_geo_boost_min", "w_geo_boost_qmin", "boost_no_align_dilute",
        "behavior_rev"};
    for (size_t i = 0; i < 25; ++i) {
        DEBUG_EXPECT_STREQ(keys[i].name, expect_order[i]);
        DEBUG_EXPECT_TRUE(keys[i].map_only);      // loss 无对应成员，序列化从累积 map 取
        DEBUG_EXPECT_TRUE(keys[i].doc != nullptr && keys[i].doc[0] != '\0');
    }
}

// 2. TaskAlignedAssigner 自己的键表 = configure 实际认的 4 键；behavior_rev 不在表内
//    ⇒ loss 键表过滤后静默忽略该键（E7 的键表侧证据）。
DEBUG_TEST_F(assigner_fixture, task_aligned_config_keys_four_and_no_rev) {
    TaskAlignedAssigner t;
    const auto& keys = t.config_keys();
    DEBUG_EXPECT_EQ(keys.size(), static_cast<size_t>(4));
    DEBUG_EXPECT_STREQ(keys[0].name, "topk");
    DEBUG_EXPECT_STREQ(keys[1].name, "alpha");
    DEBUG_EXPECT_STREQ(keys[2].name, "beta");
    DEBUG_EXPECT_STREQ(keys[3].name, "eps");
    for (const auto& k : keys) DEBUG_EXPECT_TRUE(k.map_only);

    // E7 分配器侧：configure 收到 behavior_rev 静默忽略、不报错、不半生效
    std::map<std::string, std::any> p;
    p["behavior_rev"] = std::string("V2");
    p["topk"] = 7;
    t.configure(p);
    DEBUG_EXPECT_EQ(t.topk(), 7);                        // 显式键照常生效
    DEBUG_EXPECT_TRUE(t.alpha() == TaskAlignedAssigner().alpha());   // 其余不动
    DEBUG_EXPECT_TRUE(t.beta() == TaskAlignedAssigner().beta());
}

// 3. 缺省 = V1；显式 "V1" 与缺省逐位相同（E2：缺省不得改成"缺省最新"）
DEBUG_TEST_F(assigner_fixture, cqglw_behavior_rev_default_and_explicit_v1_equal) {
    CqglwTaaAssigner def;
    DEBUG_EXPECT_STREQ(def.behavior_rev().c_str(), "V1");   // 缺省 V1

    CqglwTaaAssigner v1;
    std::map<std::string, std::any> p;
    p["behavior_rev"] = std::string("V1");
    v1.configure(p);
    expect_assigner_params_are_v1_defaults(v1);
    expect_assigner_params_identical(def, v1);              // 参数面：显式 V1 ≡ 缺省（位级）
    DEBUG_EXPECT_TRUE(def.behavior_rev() == v1.behavior_rev());   // rev 标识同为 "V1"
}

// 4. E3：V2 占位记录与 V1 逐值相同 ⇒ 当前代码下两 rev 行为必须逐位相同
DEBUG_TEST_F(assigner_fixture, cqglw_behavior_rev_v2_placeholder_equals_v1) {
    CqglwTaaAssigner v1, v2;
    std::map<std::string, std::any> p1;
    p1["behavior_rev"] = std::string("V1");
    v1.configure(p1);
    std::map<std::string, std::any> p2;
    p2["behavior_rev"] = std::string("V2");
    v2.configure(p2);
    DEBUG_EXPECT_STREQ(v2.behavior_rev().c_str(), "V2");    // rev 本身被接受并记录
    expect_assigner_params_identical(v1, v2);               // 参数面逐位相同

    // 行为面：同调用序列 6 轮 assign（含状态机/记忆演化）结果与状态逐位相同
    run_state_evolution(v1);
    run_state_evolution(v2);
    DEBUG_EXPECT_TRUE(v1.phase_a_calls() == 6);             // 场景确实跑了 6 轮
    expect_assigner_state_identical(v1, v2, 4);
}

// 5. E6 显式覆盖优先：rev 播种后显式键永远赢（显式值经 read_* + 值域校验落地）
DEBUG_TEST_F(assigner_fixture, cqglw_behavior_rev_explicit_key_wins) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["behavior_rev"] = std::string("V2");
    p["w_geo_boost_enable"] = false;      // bool 显式键
    p["topk"] = 5;                        // int 显式键
    p["soft_gamma"] = 3.5;                // double 显式键
    p["conflict_rule"] = std::string("iou");   // 字符串显式键
    a.configure(p);
    DEBUG_EXPECT_TRUE(!a.w_geo_boost_enable());   // 显式值赢 rev 展开（V2 展开为 true）
    DEBUG_EXPECT_EQ(a.topk(), 5);
    DEBUG_EXPECT_TRUE(a.soft_gamma() == 3.5f);
    DEBUG_EXPECT_STREQ(a.conflict_rule().c_str(), "iou");
    // 未显式给出的键落 rev 展开值（= V1/V2 默认）
    DEBUG_EXPECT_TRUE(a.select_w_geo_gamma() == 1.0f);
    DEBUG_EXPECT_TRUE(a.boost_no_align_dilute());
}

// 6. 非法 rev 拒收保 "V1"：大小写/未知版本/空串/类型不符一律拒收，且不 panic
DEBUG_TEST_F(assigner_fixture, cqglw_behavior_rev_illegal_rejected) {
    for (const char* bad : {"v1", "V3", "", "v2", "1"}) {
        CqglwTaaAssigner a;
        std::map<std::string, std::any> p;
        p["behavior_rev"] = std::string(bad);
        a.configure(p);
        DEBUG_EXPECT_STREQ(a.behavior_rev().c_str(), "V1");   // 拒收保 V1
        expect_assigner_params_are_v1_defaults(a);
    }
    // 类型不符（int）同样拒收保 V1，不抛异常
    CqglwTaaAssigner a;
    std::map<std::string, std::any> pi;
    pi["behavior_rev"] = 42;
    a.configure(pi);
    DEBUG_EXPECT_STREQ(a.behavior_rev().c_str(), "V1");
    // std::string / const char* 两型均可收（conflict_rule 同款先例）
    CqglwTaaAssigner b;
    std::map<std::string, std::any> pc;
    pc["behavior_rev"] = "V2";
    b.configure(pc);
    DEBUG_EXPECT_STREQ(b.behavior_rev().c_str(), "V2");
}

// 7. rev 播种语义：显式 rev 出现时，展开表把「params 未显式给出」的键拨回该 rev 默认
//    ——陈旧成员值被覆盖（这正是"给没说的地方钉默认"的可执行定义；与 §4.2「缺键不动
//    原值」的既有契约不冲突：缺 behavior_rev 键时根本不播种）。
DEBUG_TEST_F(assigner_fixture, cqglw_behavior_rev_seeds_stale_members) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p1;
    p1["topk"] = 9;
    p1["soft_gamma"] = 2.0;
    a.configure(p1);
    DEBUG_EXPECT_EQ(a.topk(), 9);
    DEBUG_EXPECT_TRUE(a.soft_gamma() == 2.0f);

    // 不带 behavior_rev 的二次 configure：未提及键保持旧值（既有契约不变）
    std::map<std::string, std::any> p2;
    p2["greedy_fallback"] = false;
    a.configure(p2);
    DEBUG_EXPECT_EQ(a.topk(), 9);                          // 跨调用存活
    DEBUG_EXPECT_TRUE(a.soft_gamma() == 2.0f);
    DEBUG_EXPECT_TRUE(!a.greedy_fallback());

    // 显式 rev：未提及键播回 rev 展开值（陈旧 9/2.0 被覆盖），显式键仍赢
    std::map<std::string, std::any> p3;
    p3["behavior_rev"] = std::string("V1");
    a.configure(p3);
    DEBUG_EXPECT_EQ(a.topk(), 13);                         // 播回 V1 默认
    DEBUG_EXPECT_TRUE(a.soft_gamma() == 6.0f);
    DEBUG_EXPECT_TRUE(a.greedy_fallback());                // 播回 V1 默认 true
    DEBUG_EXPECT_STREQ(a.behavior_rev().c_str(), "V1");
}

// 8. V1 位级守护（分配器层）：缺省臂 / 显式 V1 臂 / 显式 V2 臂——同调用序列下
//    assign 结果向量与状态机/记忆读数逐位相同。loss 链路的 FNV/hex 金标臂即缺省臂
//    本身（15 套件原样跑），本用例补上"显式 V1 ≡ 缺省"的直接位级证据。
DEBUG_TEST_F(assigner_fixture, cqglw_behavior_rev_arms_bitwise_identical) {
    CqglwTaaAssigner def, v1, v2;
    std::map<std::string, std::any> p1;
    p1["behavior_rev"] = std::string("V1");
    v1.configure(p1);
    std::map<std::string, std::any> p2;
    p2["behavior_rev"] = std::string("V2");
    v2.configure(p2);
    expect_assigner_params_identical(def, v1);
    expect_assigner_params_identical(def, v2);

    run_state_evolution(def);
    run_state_evolution(v1);
    run_state_evolution(v2);
    DEBUG_EXPECT_TRUE(def.phase_a_calls() == 6);           // 三臂都真跑了 6 轮

    // 场景有区分力：状态确实演化了（记忆挂载、非全零），不是"空转比空转"
    DEBUG_EXPECT_TRUE(def.q_ema_at(0) > 0.0f);
    expect_assigner_state_identical(def, v1, 4);
    expect_assigner_state_identical(def, v2, 4);

    // 结果向量逐位比对（几何/分数再跑一轮取结果；三臂状态已同步 ⇒ 结果必须一致）
    std::vector<std::pair<float, float>> centers = {
        {0.45f, 0.45f}, {0.55f, 0.55f}, {0.80f, 0.80f}, {0.10f, 0.10f}};
    std::vector<std::array<float, 4>> boxes = {
        {0.42f, 0.42f, 0.48f, 0.48f}, {0.405f, 0.405f, 0.595f, 0.595f},
        {0.70f, 0.70f, 0.95f, 0.95f}, {0.05f, 0.05f, 0.15f, 0.15f}};
    std::vector<std::vector<float>> scores = {{2.1f}, {-1.0f}, {0.7f}, {3.0f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f},
                               Target{1, 0.7f, 0.7f, 0.95f, 0.95f}};
    auto rd = def.assign(centers, boxes, scores, gts);
    auto r1 = v1.assign(centers, boxes, scores, gts);
    auto r2 = v2.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(rd.ok() && r1.ok() && r2.ok());
    const auto& ad = rd.value();
    const auto& a1 = r1.value();
    const auto& a2 = r2.value();
    DEBUG_EXPECT_TRUE(ad.num_pos == a1.num_pos && ad.num_pos == a2.num_pos);
    for (size_t i = 0; i < ad.target_classes.size(); ++i) {
        DEBUG_EXPECT_TRUE(ad.target_classes[i] == a1.target_classes[i]);
        DEBUG_EXPECT_TRUE(ad.target_classes[i] == a2.target_classes[i]);
        DEBUG_EXPECT_TRUE(ad.target_gt_inds[i] == a1.target_gt_inds[i]);
        DEBUG_EXPECT_TRUE(ad.target_gt_inds[i] == a2.target_gt_inds[i]);
        DEBUG_EXPECT_TRUE(ad.target_scores[i] == a1.target_scores[i]);   // 精确 ==（位级）
        DEBUG_EXPECT_TRUE(ad.target_scores[i] == a2.target_scores[i]);
        DEBUG_EXPECT_TRUE(ad.target_weights[i] == a1.target_weights[i]);
        DEBUG_EXPECT_TRUE(ad.target_weights[i] == a2.target_weights[i]);
    }
}

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
