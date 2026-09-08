// test_gpu_training_e2e.cpp - 端到端 GPU 训练验证测试
//
// 目标：验证 GPU 加速训练在完整训练循环中正常工作
//   - 构建简单网络：Dense(4→8) → ReLU → Dense(8→1)
//   - 固定输入 [4]，目标 [1.0]
//   - 设备 = RHI（GPU）训练 50 步
//   - 验证 loss 下降
//
// 说明：
//   - GPU 不可用时静默跳过（不算失败）
//   - GPU forward 失败时 DAGTrainer 自动回退 CPU（混合链路）
//   - 依赖：rhi + opengl + dx12(Win32) 全后端注册

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/activation_operator.h"

#include <vector>
#include <cmath>
#include <iostream>
#include <cstdio>

using namespace AI::neural_network;

// ==============================================================================
// 合成回归数据集：固定输入 [4]，目标 [1.0]
// ==============================================================================
class SimpleDataset : public data::Dataset {
public:
    explicit SimpleDataset(size_t n) : n_(n) {}

    size_t size() const override { return n_; }

    mylib::result<data::Sample> get(size_t index) const override {
        if (index >= n_) {
            return mylib::result<data::Sample>::failure(
                mylib::error_code::out_of_range, "SimpleDataset: index out of range");
        }
        data::Sample s;
        // 固定输入：[0.5, 0.3, -0.2, 0.8]
        s.input = Tensor({4}, {0.5f, 0.3f, -0.2f, 0.8f});
        // 目标：[1.0]
        s.target = Tensor({1}, {1.0f});
        return mylib::result<data::Sample>::success(std::move(s));
    }

private:
    size_t n_;
};

// ==============================================================================
// 构建 Dense(4→8) → ReLU → Dense(8→1) 网络配置
// ==============================================================================
static NetworkConfig make_dense_relu_config() {
    NetworkConfig config;
    config.name = "gpu_train_e2e";
    config.version = "1.0";

    // operator_fusion=false：保留独立算子，使各自的 GPU forward+backward 全链贯通
    config.operator_fusion = false;

    config.operators = {
        {"dense", {{"in_features", 4}, {"out_features", 8}}, "dense1"},
        {"relu",  {},                                        "relu1"},
        {"dense", {{"in_features", 8}, {"out_features", 1}}, "dense2"}
    };

    config.connections = {
        {"dense1", "relu1"},
        {"relu1",  "dense2"}
    };

    config.loss.type = "mse";

    return config;
}

// ==============================================================================
// 测试夹具：初始化/关闭 GPU 上下文
// ==============================================================================
class gpu_training_e2e_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        auto& ctx = compute::compute_context::instance();
        ctx.initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// ==============================================================================
// 测试：GPU 端到端训练 — loss 应下降
// ==============================================================================
DEBUG_TEST_F(gpu_training_e2e_fixture, gpu_train_loss_decreases) {
    // 检查 GPU 上下文是否可用
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[SKIP] GPU context not available, skipping" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    // 确保算子已注册
    ensure_built_in_registered();

    // 构建网络配置
    auto config = make_dense_relu_config();

    // 构建 DAG
    training::DAGTrainer trainer;
    auto build_result = trainer.build(config);
    DEBUG_EXPECT_TRUE(build_result.ok());
    if (!build_result.ok()) {
        std::cout << "[FAIL] DAG build failed: " << build_result.message() << std::endl;
        return;
    }

    // 创建数据集（单样本，每 epoch 训练一步）
    SimpleDataset ds(1);

    // 训练配置：GPU 模式，50 轮
    training::TrainConfig cfg;
    cfg.epochs = 50;
    cfg.batch_size = 1;
    cfg.learning_rate = 0.01f;
    cfg.seed = 42;
    cfg.log_every = 0;           // 关闭日志
    cfg.device = compute::compute_device::RHI;  // GPU

    // 记录训练前 dispatch 计数
    unsigned long long dispatch_before = 0;
    if (ctx.dispatcher()) {
        dispatch_before = ctx.dispatcher()->dispatch_count();
    }

    // 执行训练
    auto run_result = trainer.run(ds, cfg);
    DEBUG_EXPECT_TRUE(run_result.ok());
    DEBUG_EXPECT_TRUE(run_result.value().ok);

    if (!run_result.value().ok) {
        std::cout << "[FAIL] Training failed: " << run_result.value().message << std::endl;
        return;
    }

    const auto& losses = run_result.value().losses;
    DEBUG_EXPECT_TRUE(losses.size() == 50);

    float initial_loss = losses.front();
    float final_loss = losses.back();

    // 记录训练后 dispatch 计数
    unsigned long long dispatch_after = 0;
    if (ctx.dispatcher()) {
        dispatch_after = ctx.dispatcher()->dispatch_count();
    }

    std::cout << "[GPU Training E2E]" << std::endl;
    std::cout << "  initial_loss  = " << initial_loss << std::endl;
    std::cout << "  final_loss    = " << final_loss << std::endl;
    std::cout << "  GPU dispatches = " << (dispatch_after - dispatch_before) << std::endl;

    // 验证：loss 下降
    DEBUG_EXPECT_TRUE(final_loss < initial_loss);
    // 验证：loss 有限
    DEBUG_EXPECT_TRUE(std::isfinite(initial_loss));
    DEBUG_EXPECT_TRUE(std::isfinite(final_loss));
    // 验证：GPU 被实际使用（dispatch 次数 > 0）
    DEBUG_EXPECT_TRUE((dispatch_after - dispatch_before) > 0);

    // 打印 PASS/FAIL
    bool pass = (final_loss < initial_loss) && std::isfinite(final_loss)
                && (dispatch_after - dispatch_before) > 0;
    std::cout << (pass ? "PASS" : "FAIL") << std::endl;
}

// ==============================================================================
// main
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
