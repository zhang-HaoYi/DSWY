// test_inference.cpp - 推理引擎测试
// 覆盖：单样本前向维度、批处理、softmax 后处理、保存/加载、DAG 构建、DAG 前向

#include "debug/test.hpp"
#include "AI/neural_network/inference/inference_engine.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/registry/operator_registry.h"

#include <vector>
#include <cmath>

using namespace AI::neural_network;

// dense 链配置：3 → 8 → 3
std::vector<OperatorConfig> make_dense_configs() {
    OperatorConfig c1, c2;
    c1.type = "dense";
    c1.params["in_features"] = 3;
    c1.params["out_features"] = 8;
    c2.type = "dense";
    c2.params["in_features"] = 8;
    c2.params["out_features"] = 3;
    return {c1, c2};
}

// 构造简单的 DAG 配置（线性链：dense1 → dense2）
NetworkConfig make_simple_dag_config() {
    NetworkConfig cfg;
    cfg.name = "test_dag";
    cfg.version = "1.0";

    OperatorConfig op1;
    op1.type = "dense";
    op1.name = "dense1";
    op1.params["in_features"] = 3;
    op1.params["out_features"] = 8;

    OperatorConfig op2;
    op2.type = "dense";
    op2.name = "dense2";
    op2.params["in_features"] = 8;
    op2.params["out_features"] = 4;

    cfg.operators = {op1, op2};
    cfg.connections = {{"dense1", "dense2", -1}};
    return cfg;
}

// 构造 DAG 配置：dense1 同时连到 dense2 和 dense3（fan-out DAG）
NetworkConfig make_fanout_dag_config() {
    NetworkConfig cfg;
    cfg.name = "test_fanout_dag";
    cfg.version = "1.0";

    OperatorConfig op1;
    op1.type = "dense";
    op1.name = "dense1";
    op1.params["in_features"] = 3;
    op1.params["out_features"] = 8;

    OperatorConfig op2;
    op2.type = "dense";
    op2.name = "dense2";
    op2.params["in_features"] = 8;
    op2.params["out_features"] = 4;

    OperatorConfig op3;
    op3.type = "dense";
    op3.name = "dense3";
    op3.params["in_features"] = 8;
    op3.params["out_features"] = 2;

    cfg.operators = {op1, op2, op3};
    cfg.connections = {
        {"dense1", "dense2", -1},
        {"dense1", "dense3", -1}
    };
    return cfg;
}

class inference_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// ==============================================================================
// 线性链模式测试
// ==============================================================================

DEBUG_TEST_F(inference_fixture, forward_output_dimension) {
    auto ops = make_dense_configs();
    inference::InferenceEngine eng(ops);

    Tensor input({3}, {1.0f, 2.0f, 3.0f});
    auto out_res = eng.forward(input);
    DEBUG_EXPECT_TRUE(out_res.ok());
    const auto& out = out_res.value();

    // dense 输出为 [1, 3]
    DEBUG_EXPECT_EQ(out.ndim(), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(out.dim(0), static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(out.dim(1), static_cast<size_t>(3));
}

DEBUG_TEST_F(inference_fixture, forward_batch) {
    inference::InferenceEngine eng(make_dense_configs());

    std::vector<Tensor> inputs;
    inputs.emplace_back(Tensor({3}, {1.0f, 2.0f, 3.0f}));
    inputs.emplace_back(Tensor({3}, {-1.0f, 0.5f, 4.0f}));

    auto res = eng.forward_batch(inputs);
    DEBUG_EXPECT_TRUE(res.ok());
    DEBUG_EXPECT_EQ(res.value().size(), static_cast<size_t>(2));
    for (const auto& o : res.value()) {
        DEBUG_EXPECT_EQ(o.dim(1), static_cast<size_t>(3));
    }
}

DEBUG_TEST_F(inference_fixture, postprocess_softmax) {
    inference::InferenceEngine eng(make_dense_configs());
    // 直接给定一个显式输出做后处理
    Tensor output({1, 3}, {2.0f, 1.0f, 0.0f});
    auto pr_res = eng.postprocess(output);
    DEBUG_EXPECT_TRUE(pr_res.ok());
    const auto& pr = pr_res.value();

    DEBUG_EXPECT_EQ(pr.top_class, 0);
    DEBUG_EXPECT_EQ(pr.probabilities.size(), static_cast<size_t>(3));
    // softmax 概率之和 ≈ 1
    float sum = 0.0f;
    for (auto p : pr.probabilities) sum += p;
    DEBUG_EXPECT_FLOAT_EQ(sum, 1.0f, 1e-4f);
    // 最大置信度位于 top_class
    DEBUG_EXPECT_FLOAT_EQ(pr.confidence, pr.probabilities[0], 1e-6f);
}

DEBUG_TEST_F(inference_fixture, save_load_roundtrip) {
    auto ops = make_dense_configs();
    inference::InferenceEngine eng(ops);

    const std::string path = "tmp_inference_ckpt.yaml";
    auto saved = eng.save(path);
    DEBUG_EXPECT_TRUE(saved.ok());

    // 新建同结构引擎并加载，对比权重
    inference::InferenceEngine eng2(ops);
    auto loaded = eng2.load(path);
    DEBUG_EXPECT_TRUE(loaded.ok());

    const auto& a = eng.operators()[0]->parameters()[0]->value().values();
    const auto& b = eng2.operators()[0]->parameters()[0]->value().values();
    DEBUG_EXPECT_EQ(a.size(), b.size());
    bool same = (a.size() == b.size());
    for (size_t i = 0; same && i < a.size(); ++i) {
        if (std::fabs(a[i] - b[i]) > 1e-5f) same = false;
    }
    DEBUG_EXPECT_TRUE(same);
}

// ==============================================================================
// DAG 模式测试
// ==============================================================================

DEBUG_TEST_F(inference_fixture, build_dag_success) {
    inference::InferenceEngine eng;
    auto config = make_simple_dag_config();
    auto result = eng.build_dag(config);
    DEBUG_EXPECT_TRUE(result.ok());
}

DEBUG_TEST_F(inference_fixture, build_dag_fanout) {
    inference::InferenceEngine eng;
    auto config = make_fanout_dag_config();
    auto result = eng.build_dag(config);
    DEBUG_EXPECT_TRUE(result.ok());
}

DEBUG_TEST_F(inference_fixture, forward_dag_linear_chain) {
    inference::InferenceEngine eng;
    auto config = make_simple_dag_config();
    auto build = eng.build_dag(config);
    DEBUG_EXPECT_TRUE(build.ok());

    // 输入 [3] 对应 dense1 的 in_features=3
    std::vector<Tensor> inputs;
    inputs.emplace_back(Tensor({3}, {1.0f, 2.0f, 3.0f}));

    auto fwd = eng.forward_dag(inputs);
    DEBUG_EXPECT_TRUE(fwd.ok());

    // 输出应包含 dense2 的输出
    const auto& outputs = fwd.value();
    DEBUG_EXPECT_TRUE(outputs.size() > 0);

    // dense2 的输出形状为 [1, 4]（out_features=4）
    const auto& out = outputs[0];
    DEBUG_EXPECT_EQ(out.ndim(), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(out.dim(0), static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(out.dim(1), static_cast<size_t>(4));
}

DEBUG_TEST_F(inference_fixture, forward_dag_fanout) {
    inference::InferenceEngine eng;
    auto config = make_fanout_dag_config();
    auto build = eng.build_dag(config);
    DEBUG_EXPECT_TRUE(build.ok());

    std::vector<Tensor> inputs;
    inputs.emplace_back(Tensor({3}, {1.0f, 2.0f, 3.0f}));

    auto fwd = eng.forward_dag(inputs);
    DEBUG_EXPECT_TRUE(fwd.ok());

    // fan-out DAG 有两个叶节点（dense2 和 dense3），应有两个输出
    const auto& outputs = fwd.value();
    DEBUG_EXPECT_EQ(outputs.size(), static_cast<size_t>(2));

    // dense2 输出 [1, 4]
    DEBUG_EXPECT_EQ(outputs[0].dim(1), static_cast<size_t>(4));
    // dense3 输出 [1, 2]
    DEBUG_EXPECT_EQ(outputs[1].dim(1), static_cast<size_t>(2));
}

DEBUG_TEST_F(inference_fixture, forward_dag_input_count_mismatch) {
    inference::InferenceEngine eng;
    auto config = make_simple_dag_config();
    eng.build_dag(config);

    // 给 2 个输入，但 DAG 只有 1 个 source 算子
    std::vector<Tensor> inputs;
    inputs.emplace_back(Tensor({3}, {1.0f, 2.0f, 3.0f}));
    inputs.emplace_back(Tensor({3}, {4.0f, 5.0f, 6.0f}));

    auto fwd = eng.forward_dag(inputs);
    DEBUG_EXPECT_TRUE(!fwd.ok());
}

DEBUG_TEST_F(inference_fixture, forward_dag_without_build) {
    inference::InferenceEngine eng;
    // 未调用 build_dag，直接 forward_dag 应失败
    std::vector<Tensor> inputs;
    inputs.emplace_back(Tensor({3}, {1.0f, 2.0f, 3.0f}));

    auto fwd = eng.forward_dag(inputs);
    DEBUG_EXPECT_TRUE(!fwd.ok());
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}