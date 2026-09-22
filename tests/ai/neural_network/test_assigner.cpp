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

// min_iou：中心在 GT 内但 IoU 低于阈值的候选不得成为正样本
DEBUG_TEST_F(assigner_fixture, assigner_min_iou_filters_low_overlap) {
    TaskAlignedAssigner assigner;
    std::map<std::string, std::any> params;
    params["min_iou"] = 0.5f;
    assigner.configure(params);
    DEBUG_EXPECT_TRUE(std::fabs(assigner.min_iou() - 0.5f) < 1e-6f);

    // anchor/预测框中心均在 GT 内，但小框 IoU=0.25 < 0.5
    std::vector<std::pair<float, float>> centers = {{0.5f, 0.5f}};
    std::vector<std::array<float, 4>> boxes = {{0.45f, 0.45f, 0.55f, 0.55f}};
    std::vector<std::vector<float>> scores = {{0.9f, 0.05f, 0.05f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};

    auto r = assigner.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_EQ(r.value().num_pos, 0);
    DEBUG_EXPECT_EQ(r.value().target_classes[0], -1);

    // 阈值 0 时同一几何应成为正样本
    TaskAlignedAssigner open;
    params["min_iou"] = 0.0f;
    open.configure(params);
    auto r2 = open.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(r2.ok());
    DEBUG_EXPECT_EQ(r2.value().num_pos, 1);
}

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
