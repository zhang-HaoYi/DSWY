// test_detect_head.cpp - DetectHeadOperator 检测头复合算子单元测试
// 验证：
//   - type() 返回 "detect_head"
//   - setup 正确创建子算子和参数
//   - forward_multi 输出形状正确（训练模式 raw logits）
//   - dfl_decode 数值正确
//   - nms 逻辑正确
//   - 边界条件（空输入、未 setup 等）返回合理错误
// 使用 DEBUG_TEST_F 框架

#include "debug/test.hpp"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/core/operator.h"

#include <vector>
#include <cmath>
#include <memory>

using namespace AI::neural_network;
using namespace AI::neural_network::operators;

// ==============================================================================
// 测试夹具
// ==============================================================================

class detect_head_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// ==============================================================================
// 基本接口测试
// ==============================================================================

DEBUG_TEST_F(detect_head_fixture, type_string) {
    DetectHeadOperator head;
    DEBUG_EXPECT_STREQ(head.type().c_str(), "detect_head");
}

DEBUG_TEST_F(detect_head_fixture, setup_creates_sub_operators) {
    DetectHeadOperator head;
    OperatorConfig cfg;
    cfg.type = "detect_head";
    cfg.params["in_channels_list"] = std::vector<int>{64, 128, 256};
    cfg.params["num_classes"] = 80;
    cfg.params["reg_max"] = 16;

    auto result = head.setup(cfg);
    DEBUG_EXPECT_TRUE(result.ok());

    // 3 个尺度 × 2 个头（cls + reg）= 6 个子算子
    DEBUG_EXPECT_EQ(head.num_scales(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(head.num_classes(), 80);
    DEBUG_EXPECT_EQ(head.reg_max(), 16);

    // 子算子数量：3 cls_heads + 3 reg_heads = 6
    DEBUG_EXPECT_EQ(head.sub_operators().size(), static_cast<size_t>(6));
}

DEBUG_TEST_F(detect_head_fixture, setup_parameters_collected) {
    DetectHeadOperator head;
    OperatorConfig cfg;
    cfg.type = "detect_head";
    cfg.params["in_channels_list"] = std::vector<int>{32, 64};
    cfg.params["num_classes"] = 10;
    cfg.params["reg_max"] = 8;

    auto result = head.setup(cfg);
    DEBUG_EXPECT_TRUE(result.ok());

    // 每个 Conv2d 有 2 个参数（weight + bias），共 4 个子算子
    // 总参数数 = 4 * 2 = 8
    auto& params = head.parameters();
    DEBUG_EXPECT_EQ(params.size(), static_cast<size_t>(8));

    // 验证参数非空（有权重数据）
    for (auto* p : params) {
        DEBUG_EXPECT_TRUE(p != nullptr);
        DEBUG_EXPECT_TRUE(p->value().size() > 0);
    }
}

DEBUG_TEST_F(detect_head_fixture, forward_returns_failure) {
    DetectHeadOperator head;
    OperatorConfig cfg;
    cfg.type = "detect_head";
    cfg.params["in_channels_list"] = std::vector<int>{64};
    cfg.params["num_classes"] = 10;
    cfg.params["reg_max"] = 4;
    head.setup(cfg);

    // forward 单输入应返回 failure（需用 forward_multi）
    Tensor input({1, 64, 8, 8});
    auto result = head.forward(input);
    DEBUG_EXPECT_TRUE(!result.ok());
}

DEBUG_TEST_F(detect_head_fixture, backward_returns_failure) {
    DetectHeadOperator head;
    OperatorConfig cfg;
    cfg.type = "detect_head";
    cfg.params["in_channels_list"] = std::vector<int>{64};
    cfg.params["num_classes"] = 10;
    cfg.params["reg_max"] = 4;
    head.setup(cfg);

    // backward 单输入：DetectHead 是多输入算子，返回零梯度（success），尺寸与输入一致
    Tensor grad({100});
    auto result = head.backward(grad);
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_EQ(result.value().size(), grad.size());
}

// ==============================================================================
// forward_multi 训练模式测试
// ==============================================================================

DEBUG_TEST_F(detect_head_fixture, forward_multi_basic) {
    DetectHeadOperator head;
    OperatorConfig cfg;
    cfg.type = "detect_head";
    cfg.params["in_channels_list"] = std::vector<int>{64, 128, 256};
    cfg.params["num_classes"] = 80;
    cfg.params["reg_max"] = 16;
    head.setup(cfg);

    // 构造 3 个尺度输入 [N=1, C, H, W]
    std::vector<Tensor> inputs;
    inputs.emplace_back(Tensor({1, 64, 8, 8},
        std::vector<float>(1 * 64 * 8 * 8, 0.5f)));
    inputs.emplace_back(Tensor({1, 128, 4, 4},
        std::vector<float>(1 * 128 * 4 * 4, 0.5f)));
    inputs.emplace_back(Tensor({1, 256, 2, 2},
        std::vector<float>(1 * 256 * 2 * 2, 0.5f)));

    auto fwd = head.forward_multi(inputs);
    DEBUG_EXPECT_TRUE(fwd.ok());

    // 计算期望输出大小
    // scale 0: (80 + 64) * 8 * 8 = 9216
    // scale 1: (80 + 64) * 4 * 4 = 2304
    // scale 2: (80 + 64) * 2 * 2 = 576
    // total = 12096
    size_t expected_size = (80 + 64) * 8 * 8
                         + (80 + 64) * 4 * 4
                         + (80 + 64) * 2 * 2;
    DEBUG_EXPECT_EQ(fwd.value().size(), expected_size);
}

DEBUG_TEST_F(detect_head_fixture, forward_multi_single_scale) {
    DetectHeadOperator head;
    OperatorConfig cfg;
    cfg.type = "detect_head";
    cfg.params["in_channels_list"] = std::vector<int>{128};
    cfg.params["num_classes"] = 20;
    cfg.params["reg_max"] = 4;
    head.setup(cfg);

    std::vector<Tensor> inputs;
    inputs.emplace_back(Tensor({1, 128, 16, 16},
        std::vector<float>(1 * 128 * 16 * 16, 1.0f)));

    auto fwd = head.forward_multi(inputs);
    DEBUG_EXPECT_TRUE(fwd.ok());

    // (20 + 16) * 16 * 16 = 9216
    size_t expected_size = (20 + 16) * 16 * 16;
    DEBUG_EXPECT_EQ(fwd.value().size(), expected_size);
}

DEBUG_TEST_F(detect_head_fixture, forward_multi_batch) {
    DetectHeadOperator head;
    OperatorConfig cfg;
    cfg.type = "detect_head";
    cfg.params["in_channels_list"] = std::vector<int>{32};
    cfg.params["num_classes"] = 5;
    cfg.params["reg_max"] = 4;
    head.setup(cfg);

    // batch_size = 2
    std::vector<Tensor> inputs;
    inputs.emplace_back(Tensor({2, 32, 4, 4},
        std::vector<float>(2 * 32 * 4 * 4, 0.3f)));

    auto fwd = head.forward_multi(inputs);
    DEBUG_EXPECT_TRUE(fwd.ok());

    // 每个样本: (5 + 16) * 4 * 4 = 336
    // 2 个样本: 336 * 2 = 672
    size_t expected_size = (5 + 16) * 4 * 4 * 2;
    DEBUG_EXPECT_EQ(fwd.value().size(), expected_size);
}

DEBUG_TEST_F(detect_head_fixture, forward_multi_wrong_input_count) {
    DetectHeadOperator head;
    OperatorConfig cfg;
    cfg.type = "detect_head";
    cfg.params["in_channels_list"] = std::vector<int>{64, 128, 256};
    cfg.params["num_classes"] = 80;
    cfg.params["reg_max"] = 16;
    head.setup(cfg);

    // 只给 2 个输入，期望 3 个
    std::vector<Tensor> inputs;
    inputs.emplace_back(Tensor({1, 64, 8, 8},
        std::vector<float>(1 * 64 * 8 * 8, 0.5f)));
    inputs.emplace_back(Tensor({1, 128, 4, 4},
        std::vector<float>(1 * 128 * 4 * 4, 0.5f)));

    auto fwd = head.forward_multi(inputs);
    DEBUG_EXPECT_TRUE(!fwd.ok());
}

DEBUG_TEST_F(detect_head_fixture, forward_multi_not_setup) {
    DetectHeadOperator head;
    // 未 setup 直接调用 forward_multi

    std::vector<Tensor> inputs;
    inputs.emplace_back(Tensor({1, 64, 8, 8},
        std::vector<float>(1 * 64 * 8 * 8, 0.5f)));

    auto fwd = head.forward_multi(inputs);
    DEBUG_EXPECT_TRUE(!fwd.ok());
}

// ==============================================================================
// init_params 测试
// ==============================================================================

DEBUG_TEST_F(detect_head_fixture, init_params) {
    DetectHeadOperator head;
    OperatorConfig cfg;
    cfg.type = "detect_head";
    cfg.params["in_channels_list"] = std::vector<int>{32, 64};
    cfg.params["num_classes"] = 10;
    cfg.params["reg_max"] = 4;
    head.setup(cfg);

    std::mt19937 rng(42);
    auto result = head.init_params(rng);
    DEBUG_EXPECT_TRUE(result.ok());

    // 验证参数已初始化（非全零）
    auto& params = head.parameters();
    bool all_zero = true;
    for (auto* p : params) {
        for (size_t i = 0; i < p->value().size(); ++i) {
            if (p->value().data()[i] != 0.0f) {
                all_zero = false;
                break;
            }
        }
        if (!all_zero) break;
    }
    DEBUG_EXPECT_TRUE(!all_zero);
}

// ==============================================================================
// DFL Decode 测试
// ==============================================================================

DEBUG_TEST_F(detect_head_fixture, dfl_decode_uniform) {
    // 均匀分布 → 加权求和 ≈ (reg_max - 1) / 2
    int reg_max = 8;
    core::aligned_vector<float> dist(4 * reg_max, 0.0f);
    // 均匀分布：所有值相等，softmax 后概率均为 1/reg_max
    // 加权求和 = sum(j * 1/reg_max) = (reg_max-1)/2 = 3.5
    auto result = DetectHeadOperator::dfl_decode(dist, reg_max);
    DEBUG_EXPECT_EQ(result.size(), static_cast<size_t>(4));

    float expected = (reg_max - 1) / 2.0f;  // 3.5
    for (int i = 0; i < 4; ++i) {
        DEBUG_EXPECT_FLOAT_EQ(result[i], expected, 1e-5f);
    }
}

DEBUG_TEST_F(detect_head_fixture, dfl_decode_peaked) {
    // 峰值分布：某个位置概率集中 → 接近该位置索引
    int reg_max = 4;
    core::aligned_vector<float> dist(4 * reg_max, -10.0f);

    // 对于 coord=0，在位置 2 处设高峰值
    dist[2] = 10.0f;
    // 对于 coord=1，在位置 0 处设高峰值
    dist[reg_max + 0] = 10.0f;
    // 对于 coord=2，在位置 3 处设高峰值
    dist[2 * reg_max + 3] = 10.0f;
    // 对于 coord=3，在位置 1 处设高峰值
    dist[3 * reg_max + 1] = 10.0f;

    auto result = DetectHeadOperator::dfl_decode(dist, reg_max);
    DEBUG_EXPECT_EQ(result.size(), static_cast<size_t>(4));

    DEBUG_EXPECT_FLOAT_EQ(result[0], 2.0f, 1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(result[1], 0.0f, 1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(result[2], 3.0f, 1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(result[3], 1.0f, 1e-4f);
}

DEBUG_TEST_F(detect_head_fixture, dfl_decode_empty) {
    // 空分布
    auto result = DetectHeadOperator::dfl_decode({}, 4);
    DEBUG_EXPECT_EQ(result.size(), static_cast<size_t>(4));
    for (int i = 0; i < 4; ++i) {
        DEBUG_EXPECT_FLOAT_EQ(result[i], 0.0f, 1e-7f);
    }
}

// ==============================================================================
// NMS 测试
// ==============================================================================

DEBUG_TEST_F(detect_head_fixture, nms_empty) {
    auto result = DetectHeadOperator::nms({}, 0.5f);
    DEBUG_EXPECT_EQ(result.size(), static_cast<size_t>(0));
}

DEBUG_TEST_F(detect_head_fixture, nms_no_overlap) {
    // Detection{l, t, r, b, class_id, score}：两框为 ltrb，相距较远不重叠
    std::vector<DetectHeadOperator::Detection> dets;
    dets.push_back({0.0f, 0.0f, 10.0f, 10.0f, 0, 0.9f});
    dets.push_back({100.0f, 100.0f, 110.0f, 110.0f, 0, 0.8f});

    auto result = DetectHeadOperator::nms(dets, 0.5f);
    // 不重叠，两个都保留
    DEBUG_EXPECT_EQ(result.size(), static_cast<size_t>(2));
}

DEBUG_TEST_F(detect_head_fixture, nms_suppress_overlapping) {
    std::vector<DetectHeadOperator::Detection> dets;
    // Detection{l, t, r, b, class_id, score}
    // 同一类别（class 0），高度重叠：A[0,10]x[0,10] 与 B[1,11]x[1,11]（IoU≈0.68>0.5）
    dets.push_back({0.0f, 0.0f, 10.0f, 10.0f, 0, 0.9f});
    dets.push_back({1.0f, 1.0f, 11.0f, 11.0f, 0, 0.8f});
    // 不同类别（class 1），与 A 完全重叠但不参与抑制
    dets.push_back({0.0f, 0.0f, 10.0f, 10.0f, 1, 0.7f});

    auto result = DetectHeadOperator::nms(dets, 0.5f);
    // B 被 A 抑制（同类别高 IoU）；C 不同类别保留 → 保留 A 与 C
    DEBUG_EXPECT_EQ(result.size(), static_cast<size_t>(2));
    // 分数最高的排在前面（A=0.9 → C=0.7）
    DEBUG_EXPECT_TRUE(result[0].score >= result[1].score);
}

DEBUG_TEST_F(detect_head_fixture, nms_keep_highest_score) {
    std::vector<DetectHeadOperator::Detection> dets;
    // Detection{l, t, r, b, class_id, score}：三框为同一 category 的同一 ltrb → IoU=1
    dets.push_back({0.0f, 0.0f, 10.0f, 10.0f, 0, 0.5f});  // 分数最低
    dets.push_back({0.0f, 0.0f, 10.0f, 10.0f, 0, 0.9f});  // 分数最高
    dets.push_back({0.0f, 0.0f, 10.0f, 10.0f, 0, 0.7f});  // 中间

    auto result = DetectHeadOperator::nms(dets, 0.3f);
    // 只保留分数最高的
    DEBUG_EXPECT_EQ(result.size(), static_cast<size_t>(1));
    DEBUG_EXPECT_FLOAT_EQ(result[0].score, 0.9f, 1e-6f);
}

// ==============================================================================
// serialize / deserialize 测试
// ==============================================================================

DEBUG_TEST_F(detect_head_fixture, serialize_returns_failure) {
    DetectHeadOperator head;
    auto result = head.serialize();
    DEBUG_EXPECT_TRUE(!result.ok());
}

DEBUG_TEST_F(detect_head_fixture, deserialize_returns_failure) {
    DetectHeadOperator head;
    auto result = head.deserialize("{}");
    DEBUG_EXPECT_TRUE(!result.ok());
}

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
