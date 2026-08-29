// test_lr_scheduler.cpp - 学习率调度器单元测试
// 验证：
//   - Step：每 step_size 个 epoch 学习率乘 gamma
//   - Cosine：从 initial_lr 平滑衰减至 final_lr
//   - Exponential：每 epoch 学习率乘 gamma
//   - None：学习率保持不变
//   - Warmup：warmup_epochs 内线性升到 initial_lr，之后接原退火算法
// 使用 DEBUG_TEST_F 框架（参照 test_bn_op.cpp）

#include "debug/test.hpp"
#include "AI/neural_network/training/optimizer.h"
#include "AI/neural_network/training/lr_scheduler.h"

#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::training;

class lr_scheduler_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// 便捷函数：按调度器驱动 0..epochs 的学习率序列，返回第 last 个 epoch 后的学习率
static float run_scheduler(LRSchedulerConfig cfg, int epochs, int last) {
    OptimizerConfig ocfg;
    Optimizer opt(ocfg);  // 初始 lr=1e-3，会被调度器覆盖
    LRScheduler sched(cfg);
    for (int e = 0; e <= last && e < epochs; ++e) {
        sched.step(opt, e);
    }
    return opt.learning_rate();
}

// --- None：固定学习率 ---
DEBUG_TEST_F(lr_scheduler_fixture, none_constant) {
    LRSchedulerConfig cfg;
    cfg.kind = LRSchedulerKind::None;
    cfg.initial_lr = 0.002f;
    float lr = run_scheduler(cfg, 100, 50);
    DEBUG_EXPECT_FLOAT_EQ(0.002f, lr, 1e-6f);
}

// --- Step：初始至 step_size-1 保持，每 step_size 衰减 ---
DEBUG_TEST_F(lr_scheduler_fixture, step_decay) {
    OptimizerConfig ocfg;
    Optimizer opt(ocfg);
    LRSchedulerConfig cfg;
    cfg.kind = LRSchedulerKind::Step;
    cfg.initial_lr = 1.0f;
    cfg.step_size = 2;
    cfg.gamma = 0.1f;

    LRScheduler sched(cfg);
    sched.step(opt, 0);   // epoch0 -> 1.0
    DEBUG_EXPECT_FLOAT_EQ(1.0f, opt.learning_rate(), 1e-6f);
    sched.step(opt, 1);   // epoch1 -> 1.0
    DEBUG_EXPECT_FLOAT_EQ(1.0f, opt.learning_rate(), 1e-6f);
    sched.step(opt, 2);   // epoch2 -> 0.1
    DEBUG_EXPECT_FLOAT_EQ(0.1f, opt.learning_rate(), 1e-6f);
    sched.step(opt, 4);   // epoch4 -> 0.01
    DEBUG_EXPECT_FLOAT_EQ(0.01f, opt.learning_rate(), 1e-6f);
    sched.step(opt, 6);   // epoch6 -> 0.001
    DEBUG_EXPECT_FLOAT_EQ(0.001f, opt.learning_rate(), 1e-6f);
}

// --- Exponential：每 epoch 乘 gamma ---
DEBUG_TEST_F(lr_scheduler_fixture, exponential_decay) {
    OptimizerConfig ocfg;
    Optimizer opt(ocfg);
    LRSchedulerConfig cfg;
    cfg.kind = LRSchedulerKind::Exponential;
    cfg.initial_lr = 1.0f;
    cfg.gamma = 0.5f;

    LRScheduler sched(cfg);
    sched.step(opt, 0);   // 1.0
    DEBUG_EXPECT_FLOAT_EQ(1.0f, opt.learning_rate(), 1e-6f);
    sched.step(opt, 1);   // 0.5
    DEBUG_EXPECT_FLOAT_EQ(0.5f, opt.learning_rate(), 1e-6f);
    sched.step(opt, 3);   // 0.125
    DEBUG_EXPECT_FLOAT_EQ(0.125f, opt.learning_rate(), 1e-6f);
}

// --- Cosine：从 initial 平滑到 final，中点约为中间值 ---
DEBUG_TEST_F(lr_scheduler_fixture, cosine_annealing) {
    LRSchedulerConfig cfg;
    cfg.kind = LRSchedulerKind::Cosine;
    cfg.initial_lr = 1.0f;
    cfg.final_lr = 0.0f;
    cfg.total_epochs = 10;

    // 借助 run_scheduler 读取各 epoch 的 lr
    float lr0 = run_scheduler(cfg, 100, 0);   // epoch0 -> initial_lr=1.0
    float lr5 = run_scheduler(cfg, 100, 5);   // epoch5 -> mid=0.5
    float lr10 = run_scheduler(cfg, 100, 10); // epoch10 -> final=0.0
    DEBUG_EXPECT_FLOAT_EQ(1.0f, lr0, 1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(0.5f, lr5, 1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(0.0f, lr10, 1e-4f);
}

// --- Warmup：余弦退火前先线性升到 initial_lr ---
DEBUG_TEST_F(lr_scheduler_fixture, cosine_with_warmup) {
    LRSchedulerConfig cfg;
    cfg.kind = LRSchedulerKind::Cosine;
    cfg.initial_lr = 0.1f;
    cfg.final_lr = 0.0f;
    cfg.total_epochs = 10;
    cfg.warmup_epochs = 4;
    cfg.warmup_initial_lr = 0.01f;

    OptimizerConfig ocfg;
    Optimizer opt(ocfg);
    LRScheduler sched(cfg);

    // warmup 阶段：0.01 -> 0.0325 -> 0.055 -> 0.0775，共 4 个 epoch
    sched.step(opt, 0);
    DEBUG_EXPECT_FLOAT_EQ(0.01f, opt.learning_rate(), 1e-5f);
    sched.step(opt, 1);
    DEBUG_EXPECT_FLOAT_EQ(0.0325f, opt.learning_rate(), 1e-5f);
    sched.step(opt, 2);
    DEBUG_EXPECT_FLOAT_EQ(0.055f, opt.learning_rate(), 1e-5f);
    sched.step(opt, 3);
    DEBUG_EXPECT_FLOAT_EQ(0.0775f, opt.learning_rate(), 1e-5f);

    // 第 4 个 epoch（e_raw==warmup）进入退火：e'=0，Cosine 起点 = initial_lr
    sched.step(opt, 4);
    DEBUG_EXPECT_FLOAT_EQ(0.1f, opt.learning_rate(), 1e-5f);
    // 第 9 个 epoch：e'=5，总 10 个退火 epoch -> 中点 0.05
    sched.step(opt, 9);
    DEBUG_EXPECT_FLOAT_EQ(0.05f, opt.learning_rate(), 1e-4f);
    // 第 14 个 epoch：e'=10 -> final=0
    sched.step(opt, 14);
    DEBUG_EXPECT_FLOAT_EQ(0.0f, opt.learning_rate(), 1e-4f);
}

// --- Warmup：指数衰减前先线性升到 initial_lr ---
DEBUG_TEST_F(lr_scheduler_fixture, exponential_with_warmup) {
    LRSchedulerConfig cfg;
    cfg.kind = LRSchedulerKind::Exponential;
    cfg.initial_lr = 1.0f;
    cfg.gamma = 0.5f;
    cfg.warmup_epochs = 3;
    cfg.warmup_initial_lr = 0.0f;

    OptimizerConfig ocfg;
    Optimizer opt(ocfg);
    LRScheduler sched(cfg);

    // warmup：0 -> 1/3 -> 2/3 -> 1.0（第 3 个 epoch 达 initial_lr）
    sched.step(opt, 0);
    DEBUG_EXPECT_FLOAT_EQ(0.0f, opt.learning_rate(), 1e-4f);
    sched.step(opt, 1);
    DEBUG_EXPECT_FLOAT_EQ(1.0f / 3.0f, opt.learning_rate(), 1e-4f);
    sched.step(opt, 2);
    DEBUG_EXPECT_FLOAT_EQ(2.0f / 3.0f, opt.learning_rate(), 1e-4f);
    // 第 3 个 epoch 进入退火：e'=0 -> 1.0
    sched.step(opt, 3);
    DEBUG_EXPECT_FLOAT_EQ(1.0f, opt.learning_rate(), 1e-4f);
    // 第 4 个 epoch：e'=1 -> 0.5
    sched.step(opt, 4);
    DEBUG_EXPECT_FLOAT_EQ(0.5f, opt.learning_rate(), 1e-4f);
}

// --- 向后兼容：warmup 关闭时与旧 None/Step/Cosine/Exponential 输出完全一致 ---
DEBUG_TEST_F(lr_scheduler_fixture, warmup_disabled_preserves_legacy) {
    // 旧版 None 行为
    {
        LRSchedulerConfig cfg;
        cfg.kind = LRSchedulerKind::None;
        cfg.initial_lr = 0.002f;
        float lr = run_scheduler(cfg, 100, 50);
        DEBUG_EXPECT_FLOAT_EQ(0.002f, lr, 1e-6f);
    }
    // 旧版 Exponential 行为（与 exponential_decay 相同）
    {
        LRSchedulerConfig cfg;
        cfg.kind = LRSchedulerKind::Exponential;
        cfg.initial_lr = 1.0f;
        cfg.gamma = 0.5f;
        DEBUG_EXPECT_FLOAT_EQ(0.5f, run_scheduler(cfg, 100, 1), 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(0.125f, run_scheduler(cfg, 100, 3), 1e-6f);
    }
    // 旧版 Cosine 行为
    {
        LRSchedulerConfig cfg;
        cfg.kind = LRSchedulerKind::Cosine;
        cfg.initial_lr = 1.0f;
        cfg.final_lr = 0.0f;
        cfg.total_epochs = 10;
        DEBUG_EXPECT_FLOAT_EQ(0.5f, run_scheduler(cfg, 100, 5), 1e-4f);
    }
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}