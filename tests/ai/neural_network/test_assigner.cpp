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
#include <string>
#include <memory>
#include <algorithm>
#include <cmath>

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

    // 创建 1 个 batch 的预测：3 个 anchor
    // pred_boxes: [3, 4]
    Tensor boxes({3, 4}, {
        0.5f, 0.5f, 0.2f, 0.2f,
        0.3f, 0.3f, 0.1f, 0.1f,
        0.7f, 0.7f, 0.3f, 0.3f
    });

    // pred_scores: [3, 2]（2 个类别）
    Tensor scores({3, 2}, {
        0.8f, 0.2f,
        0.3f, 0.7f,
        0.5f, 0.5f
    });

    std::vector<Tensor> pred_boxes = {boxes};
    std::vector<Tensor> pred_scores = {scores};
    std::vector<Target> gt_targets;  // 空 GT

    auto result = assigner.assign(pred_boxes, pred_scores, gt_targets);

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

    // 创建 1 个 batch 的预测：4 个 anchor
    // pred_boxes: [4, 4]
    Tensor boxes({4, 4}, {
        // anchor 0: 接近 GT[0]
        0.5f, 0.5f, 0.2f, 0.2f,
        // anchor 1: 远离所有 GT
        0.1f, 0.1f, 0.05f, 0.05f,
        // anchor 2: 接近 GT[1]
        0.8f, 0.8f, 0.2f, 0.2f,
        // anchor 3: 中等距离
        0.5f, 0.5f, 0.1f, 0.1f
    });

    // pred_scores: [4, 3]（3 个类别）
    Tensor scores({4, 3}, {
        // anchor 0: 类别 0 高分
        0.9f, 0.05f, 0.05f,
        // anchor 1: 类别 1 高分
        0.05f, 0.9f, 0.05f,
        // anchor 2: 类别 2 高分
        0.05f, 0.05f, 0.9f,
        // anchor 3: 类别 0 中分
        0.5f, 0.3f, 0.2f
    });

    std::vector<Tensor> pred_boxes = {boxes};
    std::vector<Tensor> pred_scores = {scores};

    // 2 个 GT
    std::vector<Target> gt_targets = {
        Target{0, 0.5f, 0.5f, 0.2f, 0.2f},   // 类别 0，与 anchor 0 完美重合
        Target{2, 0.8f, 0.8f, 0.2f, 0.2f},    // 类别 2，与 anchor 2 完美重合
    };

    auto result = assigner.assign(pred_boxes, pred_scores, gt_targets);

    // 验证 anchor 0 被分配给 GT[0]（类别 0）
    DEBUG_EXPECT_EQ(result.target_classes[0], 0);
    DEBUG_EXPECT_TRUE(std::fabs(result.target_scores[0] - 1.0f) < 1e-6f);

    // 验证 anchor 2 被分配给 GT[1]（类别 2）
    DEBUG_EXPECT_EQ(result.target_classes[2], 2);
    DEBUG_EXPECT_TRUE(std::fabs(result.target_scores[2] - 1.0f) < 1e-6f);

    // anchor 1 和 anchor 3 的分配取决于 topk 排序
    // anchor 1 对 GT[0] 的匹配分数较低（IoU 小），但类别 1 分数高
    // anchor 3 对 GT[0] 的匹配分数中等（IoU 中等，类别 0 分数中等）
    // 由于 topk=2，每个 GT 选 2 个，但总共只有 4 个 anchor
    // GT[0] 选 2 个：anchor 0 (IoU=1.0, score=0.9) 和 anchor 3 (IoU≈0.25, score=0.5)
    // GT[1] 选 2 个：anchor 2 (IoU=1.0, score=0.9) 和 ...
    // 但 anchor 0 和 2 已被占用，所以 GT[1] 只能选 anchor 1 或 3

    // 至少验证 anchor 0 和 2 是正样本
    bool anchor0_positive = result.target_classes[0] >= 0;
    bool anchor2_positive = result.target_classes[2] >= 0;
    DEBUG_EXPECT_TRUE(anchor0_positive);
    DEBUG_EXPECT_TRUE(anchor2_positive);
}

// ==============================================================================
// Assigner 测试：TaskAlignedAssigner 参数正确性
// ==============================================================================

DEBUG_TEST_F(assigner_fixture, assigner_default_params) {
    TaskAlignedAssigner assigner;
    DEBUG_EXPECT_EQ(assigner.topk(), 10);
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

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
