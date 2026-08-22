// test_yolov8_weight_update_dag.cpp - 权重更新 DAG 并行调度测试
//
// 功能：
//   1. 验证 weight_update_dag 基本功能（不崩溃）
//   2. 验证空网络调用安全
//   3. 性能测试：多次迭代权重更新
//   4. 不同网络结构测试
//   5. 训练集成测试（通过 train 方法）
//
// 编译：在 tests/CMakeLists.txt 中已配置

#include <debug/test.hpp>
#include "AI/network/Compatible/yolov8/yolov8_network.h"
#include "AI/network/core/scheduler.h"
#include "message/print.hpp"

#include <iostream>
#include <vector>
#include <chrono>
#include <cmath>

using namespace AI::network::compatible::yolov8;
// 避免 debug 符号歧义（yolov8::debug 与 ::debug 冲突）
using ::debug::test::test_fixture;
using ::debug::test::init;
using ::debug::test::run_all_tests;

// ── 测试夹具 ──
class weight_update_dag_fixture : public test_fixture {
protected:
    void set_up() override {
        // 先初始化物理线程池
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) {
            pool.init(4, true, 8);
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
        }
        // 再初始化 AI 调度器
        auto& sched = AI::network::core::ai_scheduler::get_instance();
        if (!sched.is_initialized()) {
            sched.init();
        }
    }

    // 构建简单 YOLOv8 网络（Conv → C2f → Conv → C2f，不含 Concat）
    yolov8_network build_simple_network(int in_h = 32, int in_w = 32) {
        parser::model_config cfg;
        cfg.nc = 2;

        parser::layer_config conv1;
        conv1.type = "Conv";
        conv1.args = {16, 3, 1};
        conv1.from = {};
        cfg.backbone.push_back(conv1);

        parser::layer_config c2f1;
        c2f1.type = "C2f";
        c2f1.args = {16};
        c2f1.repeats = 1;
        c2f1.from = {"-1"};
        cfg.backbone.push_back(c2f1);

        parser::layer_config conv2;
        conv2.type = "Conv";
        conv2.args = {32, 3, 1};
        conv2.from = {"-1"};
        cfg.head.push_back(conv2);

        parser::layer_config c2f2;
        c2f2.type = "C2f";
        c2f2.args = {32};
        c2f2.repeats = 1;
        c2f2.from = {"-1"};
        cfg.head.push_back(c2f2);

        auto result = yolov8_network::build_from_config(cfg, in_h, in_w);
        DEBUG_ASSERT_TRUE(result.ok());
        return std::move(result.value());
    }
};

// ══════════════════════════════════════════════════════════════════════════════
// 测试套件：weight_update_dag_suite
// ══════════════════════════════════════════════════════════════════════════════

// ── 基本功能测试：weight_update_dag 不崩溃 ──
DEBUG_TEST_F(weight_update_dag_fixture, basic_no_crash) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] weight_update_dag 基本功能");
    print(MES::_inf, "========================================");

    auto network = build_simple_network(32, 32);
    network.set_training_mode(true);

    // weight_update_dag 应该在没有梯度的情况下也能正常运行
    // （权重更新量为零，但不应崩溃）
    network.weight_update_dag(0.001f);

    print(MES::_inf, "  [OK] weight_update_dag 基本功能测试通过");
}

// ── 空网络安全测试 ──
DEBUG_TEST_F(weight_update_dag_fixture, empty_network_safe) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] weight_update_dag 空网络安全");
    print(MES::_inf, "========================================");

    yolov8_network network;

    // 空网络调用应该安全返回
    network.weight_update_dag(0.001f);

    print(MES::_inf, "  [OK] weight_update_dag 空网络安全测试通过");
}

// ── 带 forward_batch 的基本测试 ──
DEBUG_TEST_F(weight_update_dag_fixture, with_forward_batch) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] weight_update_dag with forward_batch");
    print(MES::_inf, "========================================");

    auto network = build_simple_network(32, 32);
    network.set_training_mode(true);

    const int batch_size = 2;
    const int input_size = 3 * 32 * 32;
    std::vector<std::vector<float>> inputs(batch_size, std::vector<float>(input_size, 0.5f));

    auto& sched = AI::network::core::ai_scheduler::get_instance();
    int op_threads = static_cast<int>(sched.core_threads());

    // 前向传播（初始化网络状态）
    auto predictions = network.forward_batch(inputs, batch_size, op_threads);
    DEBUG_EXPECT_FALSE(predictions.empty());

    // 权重更新 DAG（无梯度，更新量为零但不应崩溃）
    network.weight_update_dag(0.001f);

    print(MES::_inf, "  [OK] weight_update_dag with forward_batch 测试通过");
}

// ── 性能测试：多次迭代权重更新 ──
DEBUG_TEST_F(weight_update_dag_fixture, performance_iterations) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] weight_update_dag 性能测试");
    print(MES::_inf, "========================================");

    auto network = build_simple_network(64, 64);
    network.set_training_mode(true);

    const int batch_size = 4;
    const int input_size = 3 * 64 * 64;
    std::vector<std::vector<float>> inputs(batch_size, std::vector<float>(input_size, 0.5f));

    auto& sched = AI::network::core::ai_scheduler::get_instance();
    int op_threads = static_cast<int>(sched.core_threads());

    // Warm up
    for (int i = 0; i < 2; ++i) {
        network.forward_batch(inputs, batch_size, op_threads);
        network.weight_update_dag(0.001f);
    }

    // 测试 DAG 权重更新
    const int iterations = 20;
    auto dag_start = std::chrono::high_resolution_clock::now();
    for (int i = 0; i < iterations; ++i) {
        network.forward_batch(inputs, batch_size, op_threads);
        network.weight_update_dag(0.001f);
    }
    auto dag_end = std::chrono::high_resolution_clock::now();
    double dag_time = std::chrono::duration<double>(dag_end - dag_start).count();

    print(MES::_inf, "  DAG weight update: {:.4f}s for {} iterations", dag_time, iterations);
    print(MES::_inf, "  Average per iteration: {:.4f}s", dag_time / iterations);
    print(MES::_inf, "  [OK] weight_update_dag 性能测试完成");
}

// ── 多次迭代稳定性测试 ──
DEBUG_TEST_F(weight_update_dag_fixture, stability_multiple_iterations) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] weight_update_dag 多次迭代稳定性");
    print(MES::_inf, "========================================");

    auto network = build_simple_network(32, 32);
    network.set_training_mode(true);

    const int batch_size = 2;
    const int input_size = 3 * 32 * 32;
    std::vector<std::vector<float>> inputs(batch_size, std::vector<float>(input_size, 0.5f));

    auto& sched = AI::network::core::ai_scheduler::get_instance();
    int op_threads = static_cast<int>(sched.core_threads());

    // 执行多个训练迭代
    const int iterations = 10;
    for (int i = 0; i < iterations; ++i) {
        auto predictions = network.forward_batch(inputs, batch_size, op_threads);
        DEBUG_EXPECT_FALSE(predictions.empty());

        network.weight_update_dag(0.001f);

        print(MES::_inf, "  Iteration {}/{} 完成", i + 1, iterations);
    }

    print(MES::_inf, "  [OK] weight_update_dag 多次迭代稳定性测试通过");
}

// ── 不同学习率测试 ──
DEBUG_TEST_F(weight_update_dag_fixture, different_learning_rates) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] weight_update_dag 不同学习率");
    print(MES::_inf, "========================================");

    auto network = build_simple_network(32, 32);
    network.set_training_mode(true);

    const int batch_size = 2;
    const int input_size = 3 * 32 * 32;
    std::vector<std::vector<float>> inputs(batch_size, std::vector<float>(input_size, 0.5f));

    auto& sched = AI::network::core::ai_scheduler::get_instance();
    int op_threads = static_cast<int>(sched.core_threads());

    // 前向传播
    network.forward_batch(inputs, batch_size, op_threads);

    // 测试不同学习率
    std::vector<float> learning_rates = {0.0001f, 0.001f, 0.01f, 0.1f, 1.0f};
    for (float lr : learning_rates) {
        network.weight_update_dag(lr);
        print(MES::_inf, "  learning_rate={} 完成", lr);
    }

    print(MES::_inf, "  [OK] weight_update_dag 不同学习率测试通过");
}

// ── 不同网络结构测试 ──
DEBUG_TEST_F(weight_update_dag_fixture, different_network_structures) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] weight_update_dag 不同网络结构");
    print(MES::_inf, "========================================");

    auto& sched = AI::network::core::ai_scheduler::get_instance();
    int op_threads = static_cast<int>(sched.core_threads());

    // 测试 1: 最小网络（只有 Conv）
    {
        parser::model_config cfg;
        cfg.nc = 2;
        parser::layer_config conv1;
        conv1.type = "Conv";
        conv1.args = {8, 3, 1};
        conv1.from = {};
        cfg.backbone.push_back(conv1);

        auto result = yolov8_network::build_from_config(cfg, 16, 16);
        DEBUG_ASSERT_TRUE(result.ok());
        auto network = std::move(result.value());
        network.set_training_mode(true);

        std::vector<std::vector<float>> inputs(1, std::vector<float>(3 * 16 * 16, 0.5f));
        network.forward_batch(inputs, 1, op_threads);
        network.weight_update_dag(0.001f);
        print(MES::_inf, "  最小网络（Conv only）通过");
    }

    // 测试 2: 深层网络
    {
        parser::model_config cfg;
        cfg.nc = 2;
        for (int i = 0; i < 5; ++i) {
            parser::layer_config conv;
            conv.type = "Conv";
            conv.args = {16, 3, 1};
            conv.from = i == 0 ? std::vector<std::string>{} : std::vector<std::string>{"-1"};
            cfg.backbone.push_back(conv);

            parser::layer_config c2f;
            c2f.type = "C2f";
            c2f.args = {16};
            c2f.repeats = 1;
            c2f.from = {"-1"};
            cfg.backbone.push_back(c2f);
        }

        auto result = yolov8_network::build_from_config(cfg, 16, 16);
        DEBUG_ASSERT_TRUE(result.ok());
        auto network = std::move(result.value());
        network.set_training_mode(true);

        std::vector<std::vector<float>> inputs(1, std::vector<float>(3 * 16 * 16, 0.5f));
        network.forward_batch(inputs, 1, op_threads);
        network.weight_update_dag(0.001f);
        print(MES::_inf, "  深层网络（5层 Conv+C2f）通过");
    }

    // 测试 3: 宽通道网络
    {
        parser::model_config cfg;
        cfg.nc = 2;
        parser::layer_config conv1;
        conv1.type = "Conv";
        conv1.args = {64, 3, 1};
        conv1.from = {};
        cfg.backbone.push_back(conv1);

        parser::layer_config c2f1;
        c2f1.type = "C2f";
        c2f1.args = {64};
        c2f1.repeats = 2;
        c2f1.from = {"-1"};
        cfg.backbone.push_back(c2f1);

        auto result = yolov8_network::build_from_config(cfg, 32, 32);
        DEBUG_ASSERT_TRUE(result.ok());
        auto network = std::move(result.value());
        network.set_training_mode(true);

        std::vector<std::vector<float>> inputs(2, std::vector<float>(3 * 32 * 32, 0.5f));
        network.forward_batch(inputs, 2, op_threads);
        network.weight_update_dag(0.001f);
        print(MES::_inf, "  宽通道网络（64ch）通过");
    }

    print(MES::_inf, "  [OK] weight_update_dag 不同网络结构测试通过");
}

// ── 训练集成测试：通过 train 方法验证 ──
DEBUG_TEST_F(weight_update_dag_fixture, train_integration) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] weight_update_dag 训练集成");
    print(MES::_inf, "========================================");

    // 构建带 Detect 层的完整 YOLOv8 网络
    parser::model_config cfg;
    cfg.nc = 2;

    parser::layer_config conv1;
    conv1.type = "Conv";
    conv1.args = {16, 3, 1};
    conv1.from = {};
    cfg.backbone.push_back(conv1);

    parser::layer_config c2f1;
    c2f1.type = "C2f";
    c2f1.args = {16};
    c2f1.repeats = 1;
    c2f1.from = {"-1"};
    cfg.backbone.push_back(c2f1);

    parser::layer_config conv2;
    conv2.type = "Conv";
    conv2.args = {32, 3, 1};
    conv2.from = {"-1"};
    cfg.head.push_back(conv2);

    parser::layer_config c2f2;
    c2f2.type = "C2f";
    c2f2.args = {32};
    c2f2.repeats = 1;
    c2f2.from = {"-1"};
    cfg.head.push_back(c2f2);

    parser::layer_config detect;
    detect.type = "Detect";
    detect.from = {"-1", "-2"};
    cfg.head.push_back(detect);

    auto result = yolov8_network::build_from_config(cfg, 32, 32);
    DEBUG_ASSERT_TRUE(result.ok());
    auto network = std::move(result.value());

    // 使用 train 方法（内部已集成 forward_batch + backward + weight_update_dag）
    const int batch_size = 2;
    const int input_size = 3 * 32 * 32;
    std::vector<std::vector<float>> inputs(batch_size, std::vector<float>(input_size, 0.5f));
    std::vector<std::vector<float>> targets(batch_size, std::vector<float>(160, 0.5f));

    auto train_result = network.train(inputs, targets, 2, 0.001f);
    DEBUG_EXPECT_TRUE(train_result.success);
    DEBUG_EXPECT_EQ(train_result.epochs_completed, 2);
    DEBUG_EXPECT_GT(train_result.final_loss, 0.0f);

    print(MES::_inf, "  [OK] weight_update_dag 训练集成测试通过, loss={:.6f}", train_result.final_loss);
}

// ── 主函数 ──
int main(int argc, char** argv) {
    auto config = init(&argc, argv);

    print(MES::_inf, "================================================");
    print(MES::_inf, "  weight_update_dag 单元测试");
    print(MES::_inf, "================================================");

    return run_all_tests(config);
}
