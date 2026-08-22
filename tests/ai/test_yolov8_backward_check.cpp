// test_yolov8_backward_check.cpp - YOLOv8 反向传播与权重更新轻量验证
//
// 功能：
//   1. 使用真实 yolov8.yaml 构建网络（小输入尺寸，避免 test_yolov8 过重）。
//   2. 前向传播后构造均匀初始梯度，调用 backward_dag + weight_update_dag。
//   3. 验证：网络参数发生更新（dw 非零导致权重变化），且无 NaN/Inf。
//
// 用法：test_yolov8_backward_check [yaml_path]

#include <debug/test.hpp>
#include "AI/network/Compatible/yolov8/yolov8_network.h"
#include "AI/network/Compatible/yolov8/yolov8.h"
#include "AI/network/core/scheduler.h"
#include "message/print.hpp"

#include <cmath>
#include <random>
#include <string>
#include <utility>

using namespace AI::network::compatible::yolov8;

// 默认 YAML 路径
static const std::string DEFAULT_YAML = "E:\\文档\\work_space\\C++\\My_lib\\res\\yolov8.yaml";

// 轻量测试夹具
class backward_check_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        yaml_path = DEFAULT_YAML;
        input_h = 320;
        input_w = 320;
        batch_size = 1;
        learning_rate = 0.001f;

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

    std::string yaml_path;
    int input_h;
    int input_w;
    int batch_size;
    float learning_rate;
};

// ══════════════════════════════════════════════════════════════════════════════
// 测试套件：yolov8_backward_check
// ══════════════════════════════════════════════════════════════════════════════

// ── 反向传播后权重必须发生更新 ──
DEBUG_TEST_F(backward_check_fixture, weights_update_after_backward) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] YOLOv8 反向传播权重更新验证");
    print(MES::_inf, "  YAML: {}", yaml_path);
    print(MES::_inf, "  输入尺寸: {}x{}, batch={}", input_h, input_w, batch_size);
    print(MES::_inf, "========================================");

    // 1. 加载 YAML 配置
    parser::model_config cfg = load_config_from_yaml(yaml_path);
    DEBUG_ASSERT_TRUE(!cfg.backbone.empty());
    DEBUG_ASSERT_TRUE(!cfg.head.empty());

    // 2. 构建网络
    auto network_result = yolov8_network::build_from_config(cfg, input_h, input_w);
    DEBUG_ASSERT_TRUE(network_result.ok());
    auto& network = network_result.value();
    network.set_training_mode(true);

    // 3. 构造全 1 输入（避免随机初始化导致死 ReLU，确保梯度能传播）
    const int input_size = 3 * input_h * input_w;
    std::vector<std::vector<float>> inputs(batch_size, std::vector<float>(input_size, 1.0f));

    // 4. 前向传播
    auto& sched = AI::network::core::ai_scheduler::get_instance();
    int op_threads = static_cast<int>(sched.core_threads());
    auto predictions = network.forward_batch(inputs, batch_size, op_threads);
    DEBUG_EXPECT_FALSE(predictions.empty());

    // 5. 记录更新前参数
    std::vector<float> params_before = network.get_parameters();
    DEBUG_ASSERT_TRUE(!params_before.empty());

    // 6. 构造均匀初始梯度
    const size_t grad_size = network.get_last_batch_output_size();
    DEBUG_EXPECT_GT(grad_size, static_cast<size_t>(0));
    std::vector<float> initial_grad(grad_size, 0.01f);

    // 7. DAG 反向传播 + 权重更新
    network.backward_dag(initial_grad, batch_size);
    network.weight_update_dag(learning_rate, op_threads);

    // 8. 记录更新后参数
    std::vector<float> params_after = network.get_parameters();
    DEBUG_ASSERT_EQ(params_before.size(), params_after.size());

    // 9. 计算变化量
    double sum_abs_diff = 0.0;
    double sum_abs_dw = 0.0;
    size_t nan_count = 0;
    size_t inf_count = 0;
    for (size_t i = 0; i < params_before.size(); ++i) {
        float diff = params_after[i] - params_before[i];
        sum_abs_diff += static_cast<double>(std::abs(diff));
        sum_abs_dw += static_cast<double>(std::abs(diff / learning_rate));
        if (std::isnan(params_after[i])) ++nan_count;
        if (std::isinf(params_after[i])) ++inf_count;
    }

    print(MES::_inf, "  参数总量: {}", params_before.size());
    print(MES::_inf, "  更新前后绝对差之和: {:.6f}", sum_abs_diff);
    print(MES::_inf, "  等效 |dw| 之和: {:.6f}", sum_abs_dw);

    // 10. 断言
    DEBUG_EXPECT_EQ(nan_count, static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(inf_count, static_cast<size_t>(0));
    DEBUG_EXPECT_GT(sum_abs_diff, 1e-6);
    DEBUG_EXPECT_GT(sum_abs_dw, 1e-3);

    if (nan_count == 0 && inf_count == 0 && sum_abs_diff > 1e-6) {
        print(MES::_inf, "  [OK] 反向传播成功，权重已更新");
    } else {
        print(MES::_err, "  [FAIL] 权重未更新或出现非法数值");
    }
}

// ── 主函数 ──
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);

    print(MES::_inf, "================================================");
    print(MES::_inf, "  YOLOv8 反向传播轻量验证（debug::test 框架）");
    print(MES::_inf, "================================================");

    return debug::test::run_all_tests(config);
}
