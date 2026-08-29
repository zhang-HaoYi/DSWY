// test_optimizer.cpp - 优化器（SGD/Adam/AdamW）单元测试
// 验证：
//   - SGD/Adam/AdamW 在简单二次目标 f=0.5*(x-3)^2 上收敛
//   - 权重衰减能缩小参数绝对值
//   - 梯度裁剪能限制单步更新幅度
// 使用 DEBUG_TEST_F 框架（参照 test_bn_op.cpp）

#include "debug/test.hpp"
#include "AI/neural_network/training/optimizer.h"

#include <vector>
#include <cmath>
#include <limits>

using namespace AI::neural_network;
using namespace AI::neural_network::training;

class optimizer_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// 在二次目标上训练单个参数，返回最终参数值
static float train_scalar(OptimizerConfig cfg, int epochs, float init = 0.0f) {
    Parameter p(Tensor({1}, {init}));
    Optimizer opt(cfg);
    (void)opt.add_parameters({&p});
    for (int e = 0; e < epochs; ++e) {
        float x = p.value().data()[0];
        p.grad() = {x - 3.0f};   // f=0.5*(x-3)^2 的梯度
        auto r = opt.step();
        if (!r.ok()) return std::numeric_limits<float>::quiet_NaN();
        opt.zero_grad();
    }
    return p.value().data()[0];
}

// --- SGD 无动量收敛 ---
DEBUG_TEST_F(optimizer_fixture, sgd_converges) {
    OptimizerConfig cfg;
    cfg.kind = OptimizerKind::SGD;
    cfg.learning_rate = 0.1f;
    cfg.momentum = 0.0f;
    float final_x = train_scalar(cfg, 2000, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(3.0f, final_x, 1e-2f);
}

// --- Adam 收敛 ---
DEBUG_TEST_F(optimizer_fixture, adam_converges) {
    OptimizerConfig cfg;
    cfg.kind = OptimizerKind::Adam;
    cfg.learning_rate = 0.1f;
    float final_x = train_scalar(cfg, 2000, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(3.0f, final_x, 1e-2f);
}

// --- AdamW 收敛 ---
DEBUG_TEST_F(optimizer_fixture, adamw_converges) {
    OptimizerConfig cfg;
    cfg.kind = OptimizerKind::AdamW;
    cfg.learning_rate = 0.05f;
    float final_x = train_scalar(cfg, 2000, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(3.0f, final_x, 1e-2f);
}

// --- 权重衰减（decoupled，AdamW 风格）缩小参数 ---
// 零梯度下仅靠权重衰减：param *= (1 - lr*wd)
DEBUG_TEST_F(optimizer_fixture, weight_decay_decoupled_shrinks) {
    OptimizerConfig cfg;
    cfg.kind = OptimizerKind::SGD;
    cfg.learning_rate = 0.1f;
    cfg.momentum = 0.0f;
    cfg.weight_decay = 1.0f;
    cfg.decoupled_weight_decay = true;

    Parameter p(Tensor({1}, {10.0f}));
    Optimizer opt(cfg);
    (void)opt.add_parameters({&p});
    const int epochs = 50;
    for (int e = 0; e < epochs; ++e) {
        p.grad() = {0.0f};  // 零梯度，观测纯衰减
        (void)opt.step();
    }
    float final_x = p.value().data()[0];
    // 理论值: 10 * (1 - 0.1)^50，远小于初始 10
    DEBUG_EXPECT_TRUE(std::abs(final_x) < 1.0f);
}

// --- 权重衰减（L2 风格）缩小参数 ---
DEBUG_TEST_F(optimizer_fixture, weight_decay_l2_shrinks) {
    OptimizerConfig cfg;
    cfg.kind = OptimizerKind::SGD;
    cfg.learning_rate = 0.1f;
    cfg.momentum = 0.0f;
    cfg.weight_decay = 1.0f;
    cfg.decoupled_weight_decay = false;

    Parameter p(Tensor({1}, {10.0f}));
    Optimizer opt(cfg);
    (void)opt.add_parameters({&p});
    for (int e = 0; e < 50; ++e) {
        p.grad() = {0.0f};
        (void)opt.step();
    }
    float final_x = p.value().data()[0];
    DEBUG_EXPECT_TRUE(std::abs(final_x) < 1.0f);
}

// --- 梯度裁剪生效：单步更新幅度受阈值限制 ---
DEBUG_TEST_F(optimizer_fixture, grad_clip_limits_step) {
    OptimizerConfig cfg;
    cfg.kind = OptimizerKind::SGD;
    cfg.learning_rate = 0.5f;
    cfg.momentum = 0.0f;
    cfg.max_grad_norm = 1.0f;  // 裁剪阈值

    Parameter p(Tensor({1}, {0.0f}));
    Optimizer opt(cfg);
    (void)opt.add_parameters({&p});
    p.grad() = {1000.0f};  // 远离剪裁阈值的大梯度

    auto r = opt.step();
    DEBUG_EXPECT_TRUE(r.ok());
    // 未裁减时更新量应为 lr*1000=500；裁减后 scale=1/1000，更新量=lr*1=0.5
    float final_x = p.value().data()[0];
    DEBUG_EXPECT_FLOAT_EQ(-0.5f, final_x, 1e-4f);
}

// --- NaN 防御：含 NaN 的梯度被置零，跳过更新 ---
DEBUG_TEST_F(optimizer_fixture, nan_grad_zeroed) {
    OptimizerConfig cfg;
    cfg.kind = OptimizerKind::SGD;
    cfg.learning_rate = 0.1f;
    cfg.momentum = 0.0f;

    Parameter p(Tensor({1}, {10.0f}));
    Optimizer opt(cfg);
    (void)opt.add_parameters({&p});
    p.grad() = {std::numeric_limits<float>::quiet_NaN()};

    auto r = opt.step();
    DEBUG_EXPECT_TRUE(r.ok());
    // 梯度被置零，参数不应发生改变
    DEBUG_EXPECT_FLOAT_EQ(10.0f, p.value().data()[0], 1e-6f);
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}