// test_conv_bn_silu_fusion.cpp - Conv+BN+SiLU 融合算子 + 自动推导对拍测试
//
// 覆盖：
// - 融合算子推理前向 与 其原子子算子链 数值对拍（同 running 统计）
// - 融合算子训练前向（走子链）与手式子链一致
// - DAGBuilder 自动推导：conv2d→bn→silu 三连折叠为单一 conv_bn_silu 节点

#include "debug/test.hpp"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/operators/conv_bn_silu_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/core/aligned_allocator.h"

#include <memory>
#include <random>
#include <string>

using namespace AI::neural_network;

namespace {

// 构造一个小型 conv2d→batch_norm→silu 的算子配置（结构参数与融合算子 setup 约定 key一致）
OperatorConfig make_conv_cfg() {
    OperatorConfig cfg;
    cfg.type = "conv2d";
    cfg.params["in_channels"] = 3;
    cfg.params["out_channels"] = 8;
    cfg.params["kernel_size"] = 3;
    cfg.params["stride"] = 1;
    cfg.params["padding"] = 1;
    return cfg;
}

// 全矩阵最大绝对差
float max_abs_diff(const Tensor& a, const Tensor& b) {
    float m = 0.0f;
    size_t n = a.size() < b.size() ? a.size() : b.size();
    for (size_t i = 0; i < n; ++i) {
        float d = std::fabs(a.data()[i] - b.data()[i]);
        if (d > m) m = d;
    }
    return m;
}

} // namespace

class conv_bn_silu_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { ensure_built_in_registered(); }
    void tear_down() override {}
};

// ==============================================================================
// 融合算子推理前向 vs 原子子链 数值对拍
// ==============================================================================
DEBUG_TEST_F(conv_bn_silu_fixture, inference_fusion_matches_chain) {
    auto base = registry::OperatorRegistry::create("conv_bn_silu");
    DEBUG_EXPECT_TRUE(base.ok());
    auto* fused = dynamic_cast<operators::ConvBnSiLUOperator*>(base.value().get());
    DEBUG_EXPECT_TRUE(fused != nullptr);
    if (!fused) return;

    DEBUG_EXPECT_TRUE(fused->setup(make_conv_cfg()).ok());

    // 初始化参数 + 推理态
    std::mt19937 rng(12345);
    DEBUG_EXPECT_TRUE(fused->init_params(rng).ok());
    fused->set_training(false);

    // 取得融合算子持有的三个子算子
    const auto& subs = fused->sub_operators();
    DEBUG_EXPECT_EQ(subs.size(), static_cast<size_t>(3));
    auto* conv = dynamic_cast<operators::Conv2dOperator*>(subs[0].get());
    auto* bn = dynamic_cast<operators::BatchNormOperator*>(subs[1].get());
    if (!conv || !bn) return;

    // 设非默认 running 统计，验证融合路径真实读取 running/eps 而非拟合恒等
    core::aligned_vector<float> mean = {0.3f, -0.2f, 0.1f, 0.5f, -0.4f, 0.2f, -0.1f, 0.6f};
    core::aligned_vector<float> var = {1.2f, 0.8f, 1.5f, 0.9f, 1.1f, 1.3f, 0.7f, 1.0f};
    DEBUG_EXPECT_TRUE(bn->set_running(mean, var).ok());

    Tensor input({1, 3, 16, 16});
    for (size_t i = 0; i < input.size(); ++i) {
        input.data()[i] = 0.02f * static_cast<float>(i % 50) - 0.5f;
    }

    // 融合推理 forward
    auto fused_out = fused->forward(input);
    DEBUG_EXPECT_TRUE(fused_out.ok());
    if (!fused_out.ok()) return;

    // 参考：原子链 conv→bn→silu（同一批子算子）
    auto z = conv->forward(input);
    auto u = bn->forward(z.value());
    auto ref = subs[2]->forward(u.value());
    DEBUG_EXPECT_TRUE(ref.ok());
    if (!ref.ok()) return;

    DEBUG_EXPECT_FLOAT_EQ(max_abs_diff(fused_out.value(), ref.value()), 0.0f, 1e-3f);
}

// ==============================================================================
// 融合算子训练前向（走子链）与手式子链一致
// ==============================================================================
DEBUG_TEST_F(conv_bn_silu_fixture, training_path_matches_chain) {
    auto base = registry::OperatorRegistry::create("conv_bn_silu");
    DEBUG_EXPECT_TRUE(base.ok());
    auto* fused = dynamic_cast<operators::ConvBnSiLUOperator*>(base.value().get());
    DEBUG_EXPECT_TRUE(fused != nullptr);
    if (!fused) return;

    DEBUG_EXPECT_TRUE(fused->setup(make_conv_cfg()).ok());

    std::mt19937 rng(54321);
    DEBUG_EXPECT_TRUE(fused->init_params(rng).ok());
    fused->set_training(true);  // 训练态：BN 用 batch 统计，融合算子走子链

    Tensor input({1, 3, 16, 16});
    for (size_t i = 0; i < input.size(); ++i) {
        input.data()[i] = 0.01f * static_cast<float>(i % 71) - 0.3f;
    }

    auto fused_out = fused->forward(input);
    DEBUG_EXPECT_TRUE(fused_out.ok());
    if (!fused_out.ok()) return;

    // 参考：原子链（同一批子算子）
    const auto& subs = fused->sub_operators();
    auto* conv = dynamic_cast<operators::Conv2dOperator*>(subs[0].get());
    auto* bn = dynamic_cast<operators::BatchNormOperator*>(subs[1].get());
    if (!conv || !bn) return;
    auto z = conv->forward(input);
    auto u = bn->forward(z.value());
    auto ref = subs[2]->forward(u.value());
    DEBUG_EXPECT_TRUE(ref.ok());
    if (!ref.ok()) return;

    DEBUG_EXPECT_FLOAT_EQ(max_abs_diff(fused_out.value(), ref.value()), 0.0f, 1e-3f);
}

// ==============================================================================
// DAGBuilder 自动推导：conv2d→bn→silu 三连折叠为单一 conv_bn_silu
// ==============================================================================
DEBUG_TEST_F(conv_bn_silu_fixture, dag_auto_fold_triplet) {
    OperatorConfig conv_cfg = make_conv_cfg();
    conv_cfg.name = "c";
    OperatorConfig bn_cfg;
    bn_cfg.type = "batch_norm";
    bn_cfg.name = "b";
    bn_cfg.params["num_features"] = 8;
    OperatorConfig silu_cfg;
    silu_cfg.type = "silu";
    silu_cfg.name = "s";

    NetworkConfig cfg;
    cfg.operators = {conv_cfg, bn_cfg, silu_cfg};
    cfg.connections = {{"c", "b", -1}, {"b", "s", -1}};

    auto result = AI::neural_network::runtime::DAGBuilder::build(cfg);
    DEBUG_EXPECT_TRUE(result.ok());
    if (!result.ok()) return;

    // 折叠后应仅剩 1 个融合算子，且无独立 bn/silu 算子
    auto& dag = result.value();
    DEBUG_EXPECT_TRUE(dag != nullptr);
    const auto& ops = dag->operators;
    DEBUG_EXPECT_EQ(ops.size(), static_cast<size_t>(1));
    bool has_fusion = false, has_bn = false, has_silu = false;
    for (const auto& o : ops) {
        std::string t = o->type();
        if (t == "conv_bn_silu") has_fusion = true;
        else if (t == "batch_norm") has_bn = true;
        else if (t == "silu") has_silu = true;
    }
    DEBUG_EXPECT_TRUE(has_fusion);
    DEBUG_EXPECT_FALSE(has_bn);
    DEBUG_EXPECT_FALSE(has_silu);
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}