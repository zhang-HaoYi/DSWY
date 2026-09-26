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
    DEBUG_EXPECT_TRUE(a.greedy_fallback());

    // 全键配置（number 走 double、bool 先走 bool 再验 int 回退）
    std::map<std::string, std::any> p;
    p["topk"] = 7;
    p["alpha"] = 0.6;                 // double（JSON number 同型）
    p["beta"] = 2.0;                  // double
    p["eps"] = 1e-8;                  // double
    p["top_boost_negmax"] = 0.3;      // double
    p["top_boost_ema"] = 0.8;         // double
    p["top_boost_gtmin"] = 0.4;       // double
    p["greedy_fallback"] = false;     // bool 路径
    a.configure(p);
    DEBUG_EXPECT_EQ(a.topk(), 7);
    DEBUG_EXPECT_TRUE(std::fabs(a.alpha() - 0.6f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(a.beta() - 2.0f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(a.eps() - 1e-8f) < 1e-14f);
    DEBUG_EXPECT_TRUE(std::fabs(a.negmax_threshold() - 0.3f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(a.ema_alpha() - 0.8f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(a.gtmin() - 0.4f) < 1e-6f);
    DEBUG_EXPECT_TRUE(!a.greedy_fallback());

    // int 回退路径
    std::map<std::string, std::any> p2;
    p2["greedy_fallback"] = 1;
    a.configure(p2);
    DEBUG_EXPECT_TRUE(a.greedy_fallback());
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
    DEBUG_EXPECT_EQ(res.target_classes[0], 0);   // 高置信低 IoU 胜出（score 键）
    DEBUG_EXPECT_EQ(res.target_classes[1], -1);
    // 阶段A soft = score/best_score → 最佳 anchor 归一化为 1
    DEBUG_EXPECT_TRUE(std::fabs(res.target_scores[0] - 1.0f) < 1e-5f);
    DEBUG_EXPECT_EQ(res.num_neg, 1);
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

// 5a. 阶段B 顶升：质量达标 GT 的最佳 anchor soft≈1 且 soft×w>0.9
DEBUG_TEST_F(assigner_fixture, cqglw_phase_b_boost_reaches_one) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["top_boost_negmax"] = 1.01;   // 首次 assign 即阶段B
    a.configure(p);

    // pred 与 GT 完全重合：iou=1、align≈0.997≥gtmin → soft=min(1, align/0.5)=1；w_geo=1
    std::vector<std::pair<float, float>> centers = {{0.5f, 0.5f}};
    std::vector<std::array<float, 4>> boxes = {{0.4f, 0.4f, 0.6f, 0.6f}};
    std::vector<std::vector<float>> scores = {{5.0f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};

    auto r = a.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 1);
    DEBUG_EXPECT_FLOAT_EQ(res.target_scores[0], 1.0f, 1e-3f);      // soft≈1（顶升）
    DEBUG_EXPECT_TRUE(res.target_weights[0] > 0.9f);               // w_geo=1 且 align/best=1
    DEBUG_EXPECT_TRUE(res.target_scores[0] * res.target_weights[0] > 0.9f);
}

// 5b. 阶段B gtmin 门槛：align_max ≪ gtmin 的烂匹配 soft<1（防假 1.0）
DEBUG_TEST_F(assigner_fixture, cqglw_phase_b_gtmin_blocks_bad_match) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["top_boost_negmax"] = 1.01;
    a.configure(p);

    // 中心在 GT 内但预测框只擦到 GT 角：iou≈0.053、conf=sigmoid(-3)≈0.047
    // → align≈4.8e-9 ≪ gtmin=0.5 → soft = align/gtmin ≈ 0
    std::vector<std::pair<float, float>> centers = {{0.5f, 0.5f}};
    std::vector<std::array<float, 4>> boxes = {{0.55f, 0.55f, 0.65f, 0.65f}};
    std::vector<std::vector<float>> scores = {{-3.0f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};

    auto r = a.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 1);                 // 仍是候选（中心在 GT 内、IoU>0）
    DEBUG_EXPECT_TRUE(res.target_scores[0] < 0.5f);  // soft 被 gtmin 门槛压住
}

// 6. 贪心兜底：微型 GT 不含任何网格中心 → greedy_fallback=true 时
//     每 GT 按最大 IoU 强制造正样本（soft=1、w=1）；关掉则 num_pos==0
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
    DEBUG_EXPECT_FLOAT_EQ(res1.target_scores[1], 1.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(res1.target_weights[1], 1.0f, 0.0f);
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
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
