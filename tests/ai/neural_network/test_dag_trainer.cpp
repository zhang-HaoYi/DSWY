// test_dag_trainer.cpp - DAG训练流水线端到端测试
// 覆盖：DAGTrainer::build 成功创建 DAG、Conv→BN→ReLU 在小数据集上训练 1 epoch 损失非零

#include "debug/test.hpp"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/registry/loss_operators.h"

// 引入算子头文件，确保静态注册表初始化
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"

#include <vector>
#include <string>
#include <cmath>
#include <cstdio>

using namespace AI::neural_network;

// ==============================================================================
// 强制链接器拉入算子翻译单元
// ==============================================================================
[[maybe_unused]] static void* force_operator_registration = []() {
    operators::Conv2dOperator c; (void)c;
    operators::BatchNormOperator b; (void)b;
    operators::SiluOperator s; (void)s;
    // 强制链接器拉入 loss_operators 翻译单元（触发 MSE 等损失函数的静态注册）
    operators::MseLoss mse; (void)mse;
    return nullptr;
}();

// ==============================================================================
// 合成回归数据集：y = 2x + 1（逐元素）
// ==============================================================================
class SimpleDataset : public data::Dataset {
public:
    explicit SimpleDataset(size_t n, size_t in_channels, size_t out_channels, size_t h, size_t w)
        : n_(n), in_channels_(in_channels), out_channels_(out_channels), h_(h), w_(w) {}

    size_t size() const override { return n_; }

    mylib::result<data::Sample> get(size_t index) const override {
        if (index >= n_) {
            return mylib::result<data::Sample>::failure(
                mylib::error_code::out_of_range, "SimpleDataset: 越界");
        }
        data::Sample s;

        // 输入: [in_channels, H, W]
        size_t total = in_channels_ * h_ * w_;
        std::vector<float> x(total);
        for (size_t k = 0; k < total; ++k) {
            x[k] = static_cast<float>((index * 7 + k * 3) % 100) / 100.0f;
        }
        s.input = Tensor({in_channels_, h_, w_}, x);

        // 目标: [out_channels, H, W]（简单的线性变换模拟）
        size_t out_total = out_channels_ * h_ * w_;
        std::vector<float> t(out_total);
        for (size_t k = 0; k < out_total; ++k) {
            t[k] = 2.0f * x[k % total] + 1.0f;
        }
        s.target = Tensor({out_channels_, h_, w_}, t);

        return mylib::result<data::Sample>::success(std::move(s));
    }

private:
    size_t n_, in_channels_, out_channels_, h_, w_;
};

// ==============================================================================
// 构建 Conv→BN→SiLU 配置
// ==============================================================================
static NetworkConfig make_conv_bn_relu_config() {
    NetworkConfig config;
    config.name = "conv_bn_relu";
    config.version = "1.0";

    config.operators = {
        {"conv2d",    {{"in_channels", 3}, {"out_channels", 16}, {"kernel_size", 3}, {"stride", 1}, {"padding", 1}}, "conv1"},
        {"batch_norm", {{"num_features", 16}}, "bn1"},
        {"silu",      {}, "relu1"}
    };

    config.connections = {
        {"conv1", "bn1"},
        {"bn1",   "relu1"}
    };

    // 损失函数配置（MSE 用于回归测试）
    config.loss.type = "mse";

    return config;
}

// ==============================================================================
// 测试夹具
// ==============================================================================
class dag_trainer_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// ==============================================================================
// 测试 1：build() 成功创建 DAG
// ==============================================================================
DEBUG_TEST_F(dag_trainer_fixture, build_creates_dag) {
    auto config = make_conv_bn_relu_config();

    training::DAGTrainer trainer;
    auto build_result = trainer.build(config);
    DEBUG_EXPECT_TRUE(build_result.ok());

    // 验证 DAG 已创建（通过 run 可以执行来间接验证）
    SimpleDataset ds(4, 3, 16, 4, 4);  // out_channels=16 匹配 conv 的 out_channels
    training::TrainConfig cfg;
    cfg.epochs = 1;
    cfg.batch_size = 2;
    cfg.log_every = 0;      // 关闭日志
    cfg.seed = 42;

    auto run_result = trainer.run(ds, cfg);
    DEBUG_EXPECT_TRUE(run_result.ok());
    DEBUG_EXPECT_TRUE(run_result.value().ok);
}

// ==============================================================================
// 测试 2：build() 失败 - 未注册的损失类型
// ==============================================================================
DEBUG_TEST_F(dag_trainer_fixture, build_fails_unregistered_loss) {
    NetworkConfig config;
    config.name = "test";
    config.version = "1.0";
    config.operators = {
        {"silu", {}, "node1"}
    };
    config.connections = {};
    config.loss.type = "nonexistent_loss_xyz";

    training::DAGTrainer trainer;
    auto build_result = trainer.build(config);
    DEBUG_EXPECT_FALSE(build_result.ok());
}

// ==============================================================================
// 测试 3：Conv→BN→ReLU 在小数据集上训练 1 epoch，损失非零
// ==============================================================================
DEBUG_TEST_F(dag_trainer_fixture, conv_bn_relu_train_1_epoch) {
    auto config = make_conv_bn_relu_config();

    training::DAGTrainer trainer;
    auto build_result = trainer.build(config);
    DEBUG_EXPECT_TRUE(build_result.ok());

    // 小数据集: 16 个样本, 3 通道输入, 16 通道输出, 4x4
    SimpleDataset ds(16, 3, 16, 4, 4);

    training::TrainConfig cfg;
    cfg.epochs = 1;
    cfg.batch_size = 4;
    cfg.log_every = 0;      // 关闭日志，避免测试输出噪声
    cfg.seed = 42;
    cfg.learning_rate = 0.01f;

    auto run_result = trainer.run(ds, cfg);
    DEBUG_EXPECT_TRUE(run_result.ok());
    DEBUG_EXPECT_TRUE(run_result.value().ok);

    // 验证损失非零
    DEBUG_EXPECT_EQ(run_result.value().losses.size(), static_cast<size_t>(1));
    float final_loss = run_result.value().final_loss;
    DEBUG_EXPECT_TRUE(final_loss > 0.0f);

    // 验证 final_loss 与 losses 尾部一致
    DEBUG_EXPECT_TRUE(run_result.value().losses.back() == final_loss);
}

// ==============================================================================
// 测试 4：多 epoch 训练，损失应有变化
// ==============================================================================
DEBUG_TEST_F(dag_trainer_fixture, multi_epoch_loss_recorded) {
    auto config = make_conv_bn_relu_config();

    training::DAGTrainer trainer;
    auto build_result = trainer.build(config);
    DEBUG_EXPECT_TRUE(build_result.ok());

    SimpleDataset ds(8, 3, 16, 4, 4);

    training::TrainConfig cfg;
    cfg.epochs = 3;
    cfg.batch_size = 4;
    cfg.log_every = 0;
    cfg.seed = 123;
    cfg.learning_rate = 0.01f;

    auto run_result = trainer.run(ds, cfg);
    DEBUG_EXPECT_TRUE(run_result.ok());
    DEBUG_EXPECT_TRUE(run_result.value().ok);

    // 应该有 3 个 epoch 的损失记录
    DEBUG_EXPECT_EQ(run_result.value().losses.size(), static_cast<size_t>(3));

    // 每个 epoch 损失都非零
    for (float l : run_result.value().losses) {
        DEBUG_EXPECT_TRUE(l > 0.0f);
    }
}

// ==============================================================================
// 测试 5：run() 未 build 应返回错误
// ==============================================================================
DEBUG_TEST_F(dag_trainer_fixture, run_without_build_fails) {
    training::DAGTrainer trainer;
    SimpleDataset ds(4, 3, 16, 4, 4);

    training::TrainConfig cfg;
    cfg.epochs = 1;
    cfg.batch_size = 2;

    auto run_result = trainer.run(ds, cfg);
    DEBUG_EXPECT_TRUE(run_result.ok());  // result 结构本身是 ok 的
    DEBUG_EXPECT_FALSE(run_result.value().ok);  // 但 ok 标志为 false
    DEBUG_EXPECT_TRUE(!run_result.value().message.empty());  // 有错误信息
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    // 注册内置算子/损失（conv2d/batch_norm/silu/mse 等在 builtin_registry 中，幂等）
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}
