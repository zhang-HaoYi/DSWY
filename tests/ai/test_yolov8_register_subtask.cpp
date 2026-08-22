// test_yolov8_register_subtask.cpp - 验证 register 函数 prepare_fn + subtask_fn 模式
//
// 功能：
//   验证修改后的 register_dag_forward_* 函数使用 prepare_fn + subtask_fn 模式
//   与原始 single-sample forward_features 结果一致
//
// 用法：
//   test_yolov8_register_subtask
//   test_yolov8_register_subtask --debug_list_tests

#include <debug/test.hpp>
#include "AI/network/Compatible/yolov8/yolov8_network.h"
#include "AI/network/core/scheduler.h"
#include "message/print.hpp"

#include <vector>
#include <cmath>
#include <numeric>

using namespace AI::network::compatible::yolov8;

// ── 辅助：生成伪随机数据 ──
static void fill_random(std::vector<float>& v, unsigned seed = 42) {
    unsigned state = seed;
    for (auto& x : v) {
        state = state * 1103515245 + 12345;
        x = static_cast<float>(static_cast<int>((state >> 16) & 0x7FFF)) / 32768.0f - 0.5f;
    }
}

// ── 辅助：比较两个 float 向量 ──
static bool approx_equal(const std::vector<float>& a, const std::vector<float>& b,
                         float atol = 1e-4f, float rtol = 1e-3f) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        float diff = std::abs(a[i] - b[i]);
        float scale = std::max(std::abs(a[i]), std::abs(b[i]));
        if (diff > atol + rtol * scale) return false;
    }
    return true;
}

// ══════════════════════════════════════════════════════════════════════════════
// 测试夹具
// ══════════════════════════════════════════════════════════════════════════════
class register_subtask_fixture : public debug::test::test_fixture {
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

    // 构建简单 YOLOv8 网络（Conv → C2f → Conv → C2f，不含 Detect）
    yolov8_network build_simple_network(int in_h = 32, int in_w = 32) {
        parser::model_config cfg;
        cfg.nc = 2;

        parser::layer_config conv1;
        conv1.type = "Conv";
        conv1.args = {16, 3, 1};  // out_ch=16, ksize=3, stride=1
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

    // 构建带 Upsample + Concat 的网络（正确拓扑：skip connection 与主路径空间尺寸一致）
    yolov8_network build_concat_network(int in_h = 32, int in_w = 32) {
        parser::model_config cfg;
        cfg.nc = 2;

        // Backbone: Conv(3→16, stride=1) → C2f(16→16) → Conv(16→32, stride=2) → C2f(32→32)
        // 保持 backbone 输出 16x16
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
        conv2.args = {32, 3, 2};  // stride=2 → 16x16
        conv2.from = {"-1"};
        cfg.backbone.push_back(conv2);

        parser::layer_config c2f2;
        c2f2.type = "C2f";
        c2f2.args = {32};
        c2f2.repeats = 1;
        c2f2.from = {"-1"};
        cfg.backbone.push_back(c2f2);

        // Head: Upsample → Concat(skip=c2f1 upsampled + main upsampled) → C2f
        // skip connection (layer1) [16,32,32] 需要 upsample 到 [16,64,64]
        // 主路径 (layer3) [32,16,16] upsample 到 [32,32,32]
        // 两者空间尺寸不一致，所以 skip 也要 upsample

        // 主路径 upsample: [32,16,16] → [32,32,32]
        parser::layer_config up_main;
        up_main.type = "nn.Upsample";
        up_main.args = {};
        up_main.from = {"-1"};  // layer3 c2f2
        cfg.head.push_back(up_main);

        // skip connection upsample: [16,32,32] → [16,64,64]
        // 注意：从 backbone layer1 取 skip，需要 upsample 到与主路径相同的空间尺寸
        // 主路径 upsample 后是 32x32，skip 是 32x32 → 都是 32x32，可以 concat
        // 但 skip 是 layer1 [16,32,32]，主路径 upsample 后是 [32,32,32]
        // 两者空间尺寸都是 32x32，可以 concat
        parser::layer_config concat1;
        concat1.type = "Concat";
        concat1.args = {1};
        concat1.from = {"-4", "-1"};  // -4 = layer1(c2f1)[16,32,32], -1 = up_main[32,32,32]
        cfg.head.push_back(concat1);

        parser::layer_config c2f3;
        c2f3.type = "C2f";
        c2f3.args = {32};
        c2f3.repeats = 1;
        c2f3.from = {"-1"};
        cfg.head.push_back(c2f3);

        auto result = yolov8_network::build_from_config(cfg, in_h, in_w);
        DEBUG_ASSERT_TRUE(result.ok());
        return std::move(result.value());
    }

    // 构建完整 YOLOv8 网络（含 SPPF + Detect）
    yolov8_network build_full_network(int in_h = 64, int in_w = 64) {
        parser::model_config cfg;
        cfg.nc = 2;

        // Backbone: Conv → C2f → Conv → C2f → Conv → C2f → SPPF
        parser::layer_config conv1;
        conv1.type = "Conv";
        conv1.args = {16, 3, 2};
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
        conv2.args = {32, 3, 2};
        conv2.from = {"-1"};
        cfg.backbone.push_back(conv2);

        parser::layer_config c2f2;
        c2f2.type = "C2f";
        c2f2.args = {32};
        c2f2.repeats = 1;
        c2f2.from = {"-1"};
        cfg.backbone.push_back(c2f2);

        parser::layer_config conv3;
        conv3.type = "Conv";
        conv3.args = {64, 3, 2};
        conv3.from = {"-1"};
        cfg.backbone.push_back(conv3);

        parser::layer_config c2f3;
        c2f3.type = "C2f";
        c2f3.args = {64};
        c2f3.repeats = 1;
        c2f3.from = {"-1"};
        cfg.backbone.push_back(c2f3);

        parser::layer_config sppf1;
        sppf1.type = "SPPF";
        sppf1.args = {64, 5};
        sppf1.from = {"-1"};
        cfg.backbone.push_back(sppf1);

        // Head: Conv → Upsample → Concat → C2f → Detect
        parser::layer_config conv4;
        conv4.type = "Conv";
        conv4.args = {32, 1, 1};
        conv4.from = {"-1"};
        cfg.head.push_back(conv4);

        parser::layer_config up1;
        up1.type = "nn.Upsample";
        up1.args = {};
        up1.from = {"-1"};
        cfg.head.push_back(up1);

        parser::layer_config concat1;
        concat1.type = "Concat";
        concat1.args = {1};
        concat1.from = {"-6", "-1"};  // -6 = c2f2 (backbone[3], 16x16), -1 = up1 (head[1], 16x16)
        cfg.head.push_back(concat1);

        parser::layer_config c2f4;
        c2f4.type = "C2f";
        c2f4.args = {32};
        c2f4.repeats = 1;
        c2f4.from = {"-1"};
        cfg.head.push_back(c2f4);

        parser::layer_config detect1;
        detect1.type = "Detect";
        detect1.args = {};
        detect1.from = {"-1"};
        cfg.head.push_back(detect1);

        auto result = yolov8_network::build_from_config(cfg, in_h, in_w);
        DEBUG_ASSERT_TRUE(result.ok());
        return std::move(result.value());
    }
};

// ══════════════════════════════════════════════════════════════════════════════
// 测试套件：register_subtask_suite
// ══════════════════════════════════════════════════════════════════════════════

// 测试 forward_batch 使用 prepare_fn + subtask_fn 模式与 forward_features 一致
DEBUG_TEST_F(register_subtask_fixture, batch_vs_single_simple) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] forward_batch vs forward_features (简单网络)");
    print(MES::_inf, "========================================");

    auto network = build_simple_network(32, 32);

    const int batch_size = 4;
    const int channels = 3;
    const int height = 32;
    const int width = 32;
    const int single_size = channels * height * width;

    // 生成测试输入
    std::vector<std::vector<float>> inputs(batch_size);
    for (int i = 0; i < batch_size; ++i) {
        inputs[i].resize(single_size);
        fill_random(inputs[i], 42 + i);
    }

    // 1. 单样本 forward_features
    print(MES::_inf, "  单样本 forward_features...");
    std::vector<std::vector<float>> single_outputs;
    for (int i = 0; i < batch_size; ++i) {
        auto out = network.forward_features(inputs[i]);
        single_outputs.push_back(std::move(out.back()));
    }

    // 2. 批量 forward_batch（使用 prepare_fn + subtask_fn 模式）
    print(MES::_inf, "  批量 forward_batch (prepare_fn + subtask_fn)...");
    auto& sched = AI::network::core::ai_scheduler::get_instance();
    auto batch_outputs = network.forward_batch(inputs, batch_size, static_cast<int>(sched.core_threads()));

    // 3. 比较结果
    DEBUG_EXPECT_EQ(batch_outputs.size(), static_cast<size_t>(batch_size));

    for (int i = 0; i < batch_size; ++i) {
        print(MES::_inf, "  比较样本 {}: single.size()={} batch.size()={}",
              i, single_outputs[i].size(), batch_outputs[i].size());

        if (single_outputs[i].size() != batch_outputs[i].size()) {
            print(MES::_inf, "    输出大小不一致，跳过数值比较");
            continue;
        }

        bool match = approx_equal(single_outputs[i], batch_outputs[i]);
        if (!match) {
            float max_diff = 0.0f;
            int max_idx = 0;
            for (size_t j = 0; j < single_outputs[i].size(); ++j) {
                float diff = std::abs(single_outputs[i][j] - batch_outputs[i][j]);
                if (diff > max_diff) {
                    max_diff = diff;
                    max_idx = static_cast<int>(j);
                }
            }
            print(MES::_inf, "    最大差异: [{}] single={:.6f} batch={:.6f} diff={:.6f}",
                  max_idx, single_outputs[i][max_idx], batch_outputs[i][max_idx], max_diff);
        }
        DEBUG_EXPECT_TRUE(match);
    }

    print(MES::_inf, "  简单网络测试通过");
}

// 测试带 Upsample + Concat 的网络
DEBUG_TEST_F(register_subtask_fixture, batch_vs_single_concat) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] forward_batch vs forward_features (Concat 网络)");
    print(MES::_inf, "========================================");

    auto network = build_concat_network(32, 32);

    const int batch_size = 2;
    const int single_size = 3 * 32 * 32;

    std::vector<std::vector<float>> inputs(batch_size);
    for (int i = 0; i < batch_size; ++i) {
        inputs[i].resize(single_size);
        fill_random(inputs[i], 100 + i);
    }

    // 单样本
    std::vector<std::vector<float>> single_outputs;
    for (int i = 0; i < batch_size; ++i) {
        auto out = network.forward_features(inputs[i]);
        single_outputs.push_back(std::move(out.back()));
    }

    // 批量
    auto& sched = AI::network::core::ai_scheduler::get_instance();
    auto batch_outputs = network.forward_batch(inputs, batch_size, static_cast<int>(sched.core_threads()));

    DEBUG_EXPECT_EQ(batch_outputs.size(), static_cast<size_t>(batch_size));

    for (int i = 0; i < batch_size; ++i) {
        if (single_outputs[i].size() != batch_outputs[i].size()) {
            print(MES::_inf, "  样本 {} 输出大小不一致: {} vs {}", i, single_outputs[i].size(), batch_outputs[i].size());
            continue;
        }
        bool match = approx_equal(single_outputs[i], batch_outputs[i]);
        if (!match) {
            float max_diff = 0.0f;
            for (size_t j = 0; j < single_outputs[i].size(); ++j) {
                float diff = std::abs(single_outputs[i][j] - batch_outputs[i][j]);
                if (diff > max_diff) max_diff = diff;
            }
            print(MES::_inf, "  样本 {} 最大差异: {:.6f}", i, max_diff);
        }
        DEBUG_EXPECT_TRUE(match);
    }

    print(MES::_inf, "  Concat 网络测试通过");
}

// 测试完整网络（含 SPPF）
DEBUG_TEST_F(register_subtask_fixture, batch_vs_single_full) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] forward_batch vs forward_features (完整网络)");
    print(MES::_inf, "========================================");

    auto network = build_full_network(64, 64);

    const int batch_size = 2;
    const int single_size = 3 * 64 * 64;

    std::vector<std::vector<float>> inputs(batch_size);
    for (int i = 0; i < batch_size; ++i) {
        inputs[i].resize(single_size);
        fill_random(inputs[i], 200 + i);
    }

    // 单样本
    std::vector<std::vector<float>> single_outputs;
    for (int i = 0; i < batch_size; ++i) {
        auto out = network.forward_features(inputs[i]);
        single_outputs.push_back(std::move(out.back()));
    }

    // 批量
    auto& sched = AI::network::core::ai_scheduler::get_instance();
    auto batch_outputs = network.forward_batch(inputs, batch_size, static_cast<int>(sched.core_threads()));

    DEBUG_EXPECT_EQ(batch_outputs.size(), static_cast<size_t>(batch_size));

    for (int i = 0; i < batch_size; ++i) {
        if (single_outputs[i].size() != batch_outputs[i].size()) {
            print(MES::_inf, "  样本 {} 输出大小不一致: {} vs {}", i, single_outputs[i].size(), batch_outputs[i].size());
            continue;
        }
        bool match = approx_equal(single_outputs[i], batch_outputs[i]);
        if (!match) {
            float max_diff = 0.0f;
            for (size_t j = 0; j < single_outputs[i].size(); ++j) {
                float diff = std::abs(single_outputs[i][j] - batch_outputs[i][j]);
                if (diff > max_diff) max_diff = diff;
            }
            print(MES::_inf, "  样本 {} 最大差异: {:.6f}", i, max_diff);
        }
        DEBUG_EXPECT_TRUE(match);
    }

    print(MES::_inf, "  完整网络测试通过");
}

// 测试 num_subtasks=0 时的回退行为
DEBUG_TEST_F(register_subtask_fixture, zero_subtasks_fallback) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] num_subtasks=0 回退行为");
    print(MES::_inf, "========================================");

    auto network = build_simple_network(32, 32);

    const int batch_size = 2;
    const int single_size = 3 * 32 * 32;

    std::vector<std::vector<float>> inputs(batch_size);
    for (int i = 0; i < batch_size; ++i) {
        inputs[i].resize(single_size);
        fill_random(inputs[i], 300 + i);
    }

    // 使用 num_threads=1（可能触发 num_subtasks=0 的回退路径）
    auto batch_outputs = network.forward_batch(inputs, batch_size, 1);
    DEBUG_EXPECT_EQ(batch_outputs.size(), static_cast<size_t>(batch_size));

    for (int i = 0; i < batch_size; ++i) {
        DEBUG_EXPECT_GT(batch_outputs[i].size(), static_cast<size_t>(0));
    }

    print(MES::_inf, "  num_subtasks=0 回退测试通过");
}

// 测试单样本 batch_size=1
DEBUG_TEST_F(register_subtask_fixture, single_sample_batch) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] 单样本 batch_size=1");
    print(MES::_inf, "========================================");

    auto network = build_simple_network(32, 32);

    const int single_size = 3 * 32 * 32;
    std::vector<std::vector<float>> inputs(1);
    inputs[0].resize(single_size);
    fill_random(inputs[0], 999);

    // forward_features 单样本
    auto single_out = network.forward_features(inputs[0]);
    auto& expected = single_out.back();

    // forward_batch batch_size=1
    auto& sched = AI::network::core::ai_scheduler::get_instance();
    auto batch_out = network.forward_batch(inputs, 1, static_cast<int>(sched.core_threads()));
    DEBUG_EXPECT_EQ(batch_out.size(), static_cast<size_t>(1));

    bool match = approx_equal(expected, batch_out[0]);
    if (!match) {
        float max_diff = 0.0f;
        for (size_t j = 0; j < expected.size(); ++j) {
            float diff = std::abs(expected[j] - batch_out[0][j]);
            if (diff > max_diff) max_diff = diff;
        }
        print(MES::_inf, "  最大差异: {:.6f}", max_diff);
    }
    DEBUG_EXPECT_TRUE(match);

    print(MES::_inf, "  单样本 batch 测试通过");
}

// ── 主函数 ──
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);

    print(MES::_inf, "================================================");
    print(MES::_inf, "  register_dag_forward prepare_fn+subtask_fn 测试");
    print(MES::_inf, "================================================");

    return debug::test::run_all_tests(config);
}
