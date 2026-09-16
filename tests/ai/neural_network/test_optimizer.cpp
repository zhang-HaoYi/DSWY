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

// --- 多次 add_parameters 为累加注册（P0 回归：不得清空既有登记） ---
// 背景：DAGTrainer 在算子上循环调用 add_parameters（dag_trainer.cpp:301-307），
//       若 add_parameters 首行 reset 注册表，则只有拓扑序末位算子的参数会被更新。
// 本用例用同一 Optimizer 连续两次 add_parameters，断言两次登记的参数都被 step() 更新。
DEBUG_TEST_F(optimizer_fixture, add_parameters_accumulates) {
    OptimizerConfig cfg;
    cfg.kind = OptimizerKind::SGD;
    cfg.learning_rate = 0.1f;
    cfg.momentum = 0.0f;
    cfg.weight_decay = 0.0f;   // 关闭权重衰减，避免干扰断言
    cfg.max_grad_norm = 0.0f;  // 关闭梯度裁剪，避免干扰断言

    Parameter p1(Tensor({1}, {1.0f}));
    Parameter p2(Tensor({1}, {2.0f}));
    p1.grad() = {1.0f};
    p2.grad() = {1.0f};

    Optimizer opt(cfg);
    auto add1 = opt.add_parameters({&p1});
    DEBUG_EXPECT_TRUE(add1.ok());
    auto add2 = opt.add_parameters({&p2});
    DEBUG_EXPECT_TRUE(add2.ok());

    auto r = opt.step();
    DEBUG_EXPECT_TRUE(r.ok());

    // 两次登记都必须生效：朴素 SGD 下 p1 -= 0.1*1 = 0.9，p2 -= 0.1*1 = 1.9
    DEBUG_EXPECT_TRUE(p1.value().data()[0] != 1.0f);  // p1 真的变了
    DEBUG_EXPECT_TRUE(p2.value().data()[0] != 2.0f);  // p2 真的变了
    DEBUG_EXPECT_FLOAT_EQ(0.9f, p1.value().data()[0], 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(1.9f, p2.value().data()[0], 1e-5f);
}

// --- 空参数表调用是 no-op（P0 契约的另一半：不得清空既有登记） ---
// 契约：add_parameters 为**累加注册** ⇒ 传空表既不追加、也**不重置**。
// 旧语义（首行 `params_.clear(); state_.clear();`）下本用例必红：空表调用会把既有登记抹掉，
// 随后 step() 对空注册表无操作 ⇒ p 恒为初值 1.0f（`|0.9 - 1| = 0.1`）。
DEBUG_TEST_F(optimizer_fixture, empty_add_parameters_is_noop) {
    OptimizerConfig cfg;
    cfg.kind = OptimizerKind::SGD;
    cfg.learning_rate = 0.1f;
    cfg.momentum = 0.0f;
    cfg.weight_decay = 0.0f;   // 关闭权重衰减，避免干扰断言
    cfg.max_grad_norm = 0.0f;  // 关闭梯度裁剪，避免干扰断言

    Parameter p(Tensor({1}, {1.0f}));
    p.grad() = {1.0f};

    Optimizer opt(cfg);
    auto add_p = opt.add_parameters({&p});
    DEBUG_EXPECT_TRUE(add_p.ok());
    auto add_empty = opt.add_parameters(std::vector<Parameter*>{});
    DEBUG_EXPECT_TRUE(add_empty.ok());

    auto r = opt.step();
    DEBUG_EXPECT_TRUE(r.ok());
    // p 仍在注册表中 ⇒ p -= 0.1*1 = 0.9（旧语义下 p 原地不动）
    DEBUG_EXPECT_FLOAT_EQ(0.9f, p.value().data()[0], 1e-5f);
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}