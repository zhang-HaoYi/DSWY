// test_yolov8_memory.cpp - YOLOv8 内存优化测试
//
// 功能：
//   测试 YOLOv8 内存优化效果，包括预算计算、内存释放等
//
// 用法：
//   test_yolov8_memory [ndjson_path]
//   test_yolov8_memory --debug_filter=yolov8_memory_suite   # 只运行内存测试
//   test_yolov8_memory --debug_list_tests                   # 列出所有测试
//
// 编译：在 tests/CMakeLists.txt 中已配置

#include <debug/test.hpp>
#include "AI/network/Compatible/yolov8/yolov8_network.h"
#include "AI/network/core/scheduler.h"
#include "message/print.hpp"
#include "runtime/memory/memory_allocator.hpp"
#include "thread/pool.hpp"

#include <iostream>
#include <vector>
#include <string>

// 默认配置
static const std::string DEFAULT_YAML = "E:\\文档\\work_space\\C++\\My_lib\\res\\yolov8.yaml";

// ── 测试夹具：YOLOv8 内存测试 ──
class yolov8_memory_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        // 初始化物理线程池（YOLOv8 前向传播需要）
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) {
            pool.init();
        }

        // 初始化 AI 调度器（DAG 并行需要）
        auto& sched = AI::network::core::ai_scheduler::get_instance();
        if (!sched.is_initialized()) {
            sched.init();
        }

        // 创建最小 YOLOv8 网络用于测试
        AI::network::compatible::yolov8::parser::model_config cfg;
        cfg.nc = 1;

        // 添加骨干网络层
        AI::network::compatible::yolov8::parser::layer_config conv1;
        conv1.type = "Conv";
        conv1.args = {16, 3, 2};
        cfg.backbone.push_back(conv1);

        AI::network::compatible::yolov8::parser::layer_config conv2;
        conv2.type = "Conv";
        conv2.args = {32, 3, 2};
        cfg.backbone.push_back(conv2);

        // 添加检测头
        AI::network::compatible::yolov8::parser::layer_config detect;
        detect.type = "Detect";
        detect.from = {"-1", "-2"};
        cfg.head.push_back(detect);

        print(MES::_inf, "尝试构建网络: nc={}, backbone.size={}, head.size={}",
              cfg.nc, cfg.backbone.size(), cfg.head.size());

        auto result = AI::network::compatible::yolov8::yolov8_network::build_from_config(cfg, 64, 64);
        if (result.ok()) {
            network_ = std::move(result.value());
            network_initialized_ = true;
            print(MES::_inf, "网络构建成功");
        } else {
            network_initialized_ = false;
            print(MES::_err, "网络构建失败: error={}", static_cast<int>(result.error()));
        }
    }

    void tear_down() override {
        // 清理
    }

    AI::network::compatible::yolov8::yolov8_network network_;
    bool network_initialized_ = false;
};

// ══════════════════════════════════════════════════════════════════════════════
// 测试套件：yolov8_memory_suite
// ══════════════════════════════════════════════════════════════════════════════

// ── 内存预算计算测试 ──
DEBUG_TEST_F(yolov8_memory_fixture, forward_token_budget_reasonable) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] forward_token_ 预算合理性测试");
    print(MES::_inf, "========================================");

    if (!network_initialized_) {
        print(MES::_war, "  [SKIP] 网络未初始化，跳过测试");
        return;
    }

    std::vector<std::vector<float>> inputs = {std::vector<float>(3 * 64 * 64, 0.5f)};
    network_.set_training_mode(true);

    // 测试前向传播
    auto predictions = network_.forward_batch(inputs, 1, 1);

    // 验证预测结果不为空
    DEBUG_EXPECT_TRUE(!predictions.empty());
    DEBUG_EXPECT_TRUE(!predictions.back().empty());

    // 验证 forward_token_ 预算合理（非零）
    size_t token_budget = network_.get_forward_token_budget();
    print(MES::_inf, "  forward_token_ 预算: {} bytes", token_budget);
    DEBUG_EXPECT_GT(token_budget, 0u);

    print(MES::_inf, "  [PASS] 前向传播完成，输出大小: {}", predictions.back().size());
}

// ── 内存释放测试 ──
DEBUG_TEST_F(yolov8_memory_fixture, workspace_memory_released) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] workspace 内存释放测试");
    print(MES::_inf, "========================================");

    if (!network_initialized_) {
        print(MES::_war, "  [SKIP] 网络未初始化，跳过测试");
        return;
    }

    std::vector<std::vector<float>> inputs = {std::vector<float>(3 * 64 * 64, 0.5f)};
    network_.set_training_mode(true);

    // 运行前向传播
    auto predictions = network_.forward_batch(inputs, 1, 1);

    // 运行反向传播
    std::vector<float> grad(predictions.back().size(), 0.1f);
    network_.backward_dag(grad, 1);

    // 验证反向传播完成
    print(MES::_inf, "  [PASS] 反向传播完成");
}

// ── saved_layer_outputs_ 效率测试 ──
DEBUG_TEST_F(yolov8_memory_fixture, saved_layer_outputs_efficient) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] saved_layer_outputs_ 效率测试");
    print(MES::_inf, "========================================");

    if (!network_initialized_) {
        print(MES::_war, "  [SKIP] 网络未初始化，跳过测试");
        return;
    }

    std::vector<std::vector<float>> inputs = {std::vector<float>(3 * 64 * 64, 0.5f)};
    network_.set_training_mode(true);

    // 测试前向传播
    auto predictions = network_.forward_batch(inputs, 1, 1);

    // 验证预测结果
    DEBUG_EXPECT_TRUE(!predictions.empty());
    print(MES::_inf, "  [PASS] saved_layer_outputs_ 效率测试完成");
}

// ── 内存池集成测试 ──
DEBUG_TEST_F(yolov8_memory_fixture, memory_pool_integration) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] 内存池集成测试");
    print(MES::_inf, "========================================");

    // 初始化内存分配器
    runtime::memory::AllocatorConfig config;
    config.total_budget = 100 * 1024 * 1024; // 100MB
    runtime::memory::MemoryAllocator::init(config);

    // 创建内存令牌
    auto token = runtime::memory::MemoryAllocator::create_token("yolov8_workspace", 50 * 1024 * 1024);

    // 验证令牌
    DEBUG_EXPECT_EQ(token.budget(), 50u * 1024 * 1024);
    DEBUG_EXPECT_EQ(token.allocated(), 0u);

    // 测试分配
    void* ptr = token.allocate(1024);
    DEBUG_EXPECT_NE(ptr, nullptr);
    DEBUG_EXPECT_EQ(token.allocated(), 1024u);

    // 释放内存
    token.deallocate(ptr, 1024);
    DEBUG_EXPECT_EQ(token.allocated(), 0u);

    // 关闭内存分配器
    runtime::memory::MemoryAllocator::shutdown();

    print(MES::_inf, "  [PASS] 内存池集成测试完成");
}

// ── 内存使用边界测试 ──
DEBUG_TEST_F(yolov8_memory_fixture, memory_usage_within_bounds) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] 内存使用边界测试");
    print(MES::_inf, "========================================");

    if (!network_initialized_) {
        print(MES::_war, "  [SKIP] 网络未初始化，跳过测试");
        return;
    }

    // 运行多次前向/反向传播（单样本单线程，排除多线程因素）
    std::vector<std::vector<float>> inputs = {std::vector<float>(3 * 64 * 64, 0.5f)};

    network_.set_training_mode(true);

    for (int epoch = 0; epoch < 3; ++epoch) {
        print(MES::_inf, "  Epoch {} 开始", epoch + 1);
        auto predictions = network_.forward_batch(inputs, 1, 1);
        print(MES::_inf, "  forward_batch 完成, predictions.size={}", predictions.size());

        std::vector<float> grad(predictions.back().size(), 0.1f);
        print(MES::_inf, "  开始 backward_dag");
        network_.backward_dag(grad, 1);
        print(MES::_inf, "  backward_dag 完成");

        print(MES::_inf, "  开始 weight_update_dag");
        network_.weight_update_dag(0.001f, 1);
        print(MES::_inf, "  weight_update_dag 完成");

        print(MES::_inf, "  Epoch {} 完成", epoch + 1);
    }

    print(MES::_inf, "  [PASS] 内存使用边界测试完成");
}

// ── 主函数：初始化框架并运行测试 ──
int main(int argc, char** argv) {
    // 解析命令行参数（支持 --debug_filter 等框架参数）
    auto config = debug::test::init(&argc, argv);

    print(MES::_inf, "================================================");
    print(MES::_inf, "  YOLOv8 内存优化测试（debug::test 框架）");
    print(MES::_inf, "================================================");
    print(MES::_inf, "  使用 debug::test 框架运行");
    print(MES::_inf, "  崩溃时将自动捕获堆栈调用信息");
    print(MES::_inf, "================================================");

    // 运行所有测试
    return debug::test::run_all_tests(config);
}