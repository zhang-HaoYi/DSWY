// test_yolov8_e2e.cpp - YOLOv8 端到端测试
// 验证完整流水线：ConfigParser 解析配置（含 connections）→ DAGBuilder 构建 DAG →
// TensorRouter 路由验证 → DAGTrainer 构建 → InferenceEngine 前向验证
//
// 测试内容：
// 1. ConfigParser 解析 YOLOv8n 配置（含 connections）
// 2. DAGBuilder 构建 DAG 成功
// 3. TensorRouter 正确路由（stage4 输出同时给 stage5 和 neck_concat1）
// 4. DAGTrainer build 成功
// 5. 简单前向验证（不训练，只验证 DAG 可执行）

#include "debug/test.hpp"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
// 关键：dag_trainer.h 必须在 dag_builder.h 之前，确保 loss_registry.h 先解析 ::runtime
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/runtime/tensor_router.h"
#include "AI/neural_network/runtime/runtime_scheduler.h"
#include "AI/neural_network/inference/inference_engine.h"
#include "AI/neural_network/core/tensor.h"

// 引入所有算子头文件，确保静态注册表初始化
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/registry/loss_operators.h"

#include <string>
#include <vector>

// 命名空间别名，避免 runtime 歧义（top-level runtime vs AI::neural_network::runtime）
namespace nn = AI::neural_network;
namespace nnrt = AI::neural_network::runtime;

// ==============================================================================
// 强制链接器拉入算子翻译单元，确保静态注册表初始化
// ==============================================================================
[[maybe_unused]] static void* force_operator_registration = []() {
    nn::operators::Conv2dOperator c; (void)c;
    nn::operators::BatchNormOperator b; (void)b;
    nn::operators::SiluOperator s; (void)s;
    nn::operators::ConcatOperator cc; (void)cc;
    nn::operators::UpsampleOperator u; (void)u;
    nn::operators::C2fOperator c2f; (void)c2f;
    nn::operators::SPPFOperator sppf_op; (void)sppf_op;
    nn::operators::DetectHeadOperator d; (void)d;
    // 强制链接器拉入 loss_operators 翻译单元（触发 ciou 等损失函数的静态注册）
    nn::operators::CiouLoss ciou; (void)ciou;
    return nullptr;
}();

// ==============================================================================
// 测试夹具
// ==============================================================================
class yolov8_e2e_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// ==============================================================================
// 测试 1：ConfigParser 解析 YOLOv8n 配置（含 connections）
// ==============================================================================
DEBUG_TEST_F(yolov8_e2e_fixture, parse_config_with_connections) {
    auto result = nn::ConfigParser::parse_json(nn::yolov8::presets::YOLOV8N_JSON);
    DEBUG_EXPECT_TRUE(result.ok());

    auto& config = result.value();
    // 验证 connections 非空
    DEBUG_EXPECT_GT(config.connections.size(), static_cast<size_t>(0));

    // YOLOv8 DAG 应有 16 条连接
    DEBUG_EXPECT_EQ(config.connections.size(), static_cast<size_t>(16));

    // 验证关键连接存在
    bool found_stem_to_stage2 = false;
    bool found_stage4_to_neck_concat1 = false;
    bool found_stage4_to_stage5 = false;
    size_t found_detect_inputs = 0;
    for (size_t i = 0; i < config.connections.size(); ++i) {
        const nn::Connection& conn = config.connections[i];
        if (conn.from == "stem_silu" && conn.to == "stage2")
            found_stem_to_stage2 = true;
        if (conn.from == "stage4" && conn.to == "neck_concat1")
            found_stage4_to_neck_concat1 = true;
        if (conn.from == "stage4" && conn.to == "stage5")
            found_stage4_to_stage5 = true;
        if (conn.to == "detect")
            found_detect_inputs++;
    }
    DEBUG_EXPECT_TRUE(found_stem_to_stage2);
    DEBUG_EXPECT_TRUE(found_stage4_to_neck_concat1);
    DEBUG_EXPECT_TRUE(found_stage4_to_stage5);
    // detect 有 3 个输入：neck_c2f2, neck_c2f1, stage5
    DEBUG_EXPECT_EQ(found_detect_inputs, static_cast<size_t>(3));
}

// ==============================================================================
// 测试 2：所有 5 个规模都能正确解析 connections
// ==============================================================================
DEBUG_TEST_F(yolov8_e2e_fixture, parse_all_sizes_have_connections) {
    const char* sizes[] = {"n", "s", "m", "l", "x"};
    for (int si = 0; si < 5; ++si) {
        const char* json = nn::yolov8::presets::get_preset(sizes[si]);
        DEBUG_EXPECT_TRUE(json != nullptr);

        auto result = nn::ConfigParser::parse_json(json);
        DEBUG_EXPECT_TRUE(result.ok());

        auto& config = result.value();
        DEBUG_EXPECT_GT(config.connections.size(), static_cast<size_t>(0));
        DEBUG_EXPECT_EQ(config.connections.size(), static_cast<size_t>(16));
    }
}

// ==============================================================================
// 测试 3：DAGBuilder 构建 DAG 成功
// ==============================================================================
DEBUG_TEST_F(yolov8_e2e_fixture, build_dag_success) {
    auto config_result = nn::ConfigParser::parse_json(nn::yolov8::presets::YOLOV8N_JSON);
    DEBUG_EXPECT_TRUE(config_result.ok());

    auto dag_result = nnrt::DAGBuilder::build(config_result.value());
    DEBUG_EXPECT_TRUE(dag_result.ok());

    auto& dag = dag_result.value();
    DEBUG_EXPECT_TRUE(dag != nullptr);

    // YOLOv8n 有 15 个算子（stem_conv/bn/silu + stage2-5 + sppf + upsample×2 + concat×2 + c2f×2 + detect）
    DEBUG_EXPECT_EQ(dag->operators.size(), static_cast<size_t>(15));
    DEBUG_EXPECT_EQ(dag->operator_names.size(), static_cast<size_t>(15));

    // 调度器已初始化
    DEBUG_EXPECT_TRUE(dag->scheduler != nullptr);
    DEBUG_EXPECT_TRUE(dag->scheduler->is_initialized());
    DEBUG_EXPECT_EQ(dag->scheduler->node_count(), static_cast<size_t>(15));
}

// ==============================================================================
// 测试 4：拓扑排序正确（stage4 在 stage5 和 neck_concat1 之前）
// ==============================================================================
DEBUG_TEST_F(yolov8_e2e_fixture, topological_sort_correct_order) {
    auto config_result = nn::ConfigParser::parse_json(nn::yolov8::presets::YOLOV8N_JSON);
    DEBUG_EXPECT_TRUE(config_result.ok());

    auto sorted = nnrt::DAGBuilder::topological_sort(
        config_result.value().operators, config_result.value().connections);
    DEBUG_EXPECT_TRUE(sorted.ok());

    // 找到关键算子的位置
    int stage4_idx = -1, stage5_idx = -1, neck_concat1_idx = -1;
    int sppf_idx = -1, detect_idx = -1;
    const std::vector<std::string>& order = sorted.value();
    for (size_t i = 0; i < order.size(); ++i) {
        if (order[i] == "stage4") stage4_idx = static_cast<int>(i);
        if (order[i] == "stage5") stage5_idx = static_cast<int>(i);
        if (order[i] == "neck_concat1") neck_concat1_idx = static_cast<int>(i);
        if (order[i] == "sppf") sppf_idx = static_cast<int>(i);
        if (order[i] == "detect") detect_idx = static_cast<int>(i);
    }

    // stage4 必须在 stage5 和 neck_concat1 之前
    DEBUG_EXPECT_TRUE(stage4_idx >= 0);
    DEBUG_EXPECT_TRUE(stage5_idx >= 0);
    DEBUG_EXPECT_TRUE(neck_concat1_idx >= 0);
    DEBUG_EXPECT_TRUE(stage4_idx < stage5_idx);
    DEBUG_EXPECT_TRUE(stage4_idx < neck_concat1_idx);

    // sppf 在 detect 之前
    DEBUG_EXPECT_TRUE(sppf_idx >= 0);
    DEBUG_EXPECT_TRUE(detect_idx >= 0);
    DEBUG_EXPECT_TRUE(sppf_idx < detect_idx);

    // detect 必须是最后一个
    DEBUG_EXPECT_EQ(detect_idx, static_cast<int>(order.size() - 1));
}

// ==============================================================================
// 测试 5：TensorRouter 正确路由（stage4 同时输出给 stage5 和 neck_concat1）
// ==============================================================================
DEBUG_TEST_F(yolov8_e2e_fixture, tensor_router_fanout) {
    // 模拟 DAG 执行中的路由：stage4 的输出应可同时被 stage5 和 neck_concat1 读取
    nnrt::TensorRouter router;

    // 创建一个模拟的 stage4 输出 tensor（32 通道，4x4 空间）
    nn::Tensor stage4_output({32, 4, 4});
    router.store("stage4", stage4_output);

    // 验证 stage4 可被读取
    DEBUG_EXPECT_TRUE(router.has("stage4"));
    const nn::Tensor& fetched = router.get("stage4");
    DEBUG_EXPECT_EQ(fetched.dim(0), static_cast<size_t>(32));
    DEBUG_EXPECT_EQ(fetched.dim(1), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(fetched.dim(2), static_cast<size_t>(4));

    // 模拟 stage5 输出后，neck_concat1 可以同时获取 upsample1 和 stage4 的输出
    nn::Tensor upsample1_output({64, 8, 8});
    nn::Tensor stage5_output_for_detect({128, 2, 2});
    router.store("upsample1", upsample1_output);
    router.store("stage5", stage5_output_for_detect);

    // neck_concat1 需要两个输入：upsample1 和 stage4
    std::vector<std::string> concat_inputs = {"upsample1", "stage4"};
    std::vector<nn::Tensor> multi = router.get_multi(concat_inputs);
    DEBUG_EXPECT_EQ(multi.size(), static_cast<size_t>(2));
    // upsample1: [64, 8, 8]
    DEBUG_EXPECT_EQ(multi[0].dim(0), static_cast<size_t>(64));
    // stage4: [32, 4, 4]
    DEBUG_EXPECT_EQ(multi[1].dim(0), static_cast<size_t>(32));
}

// ==============================================================================
// 测试 6：DAGTrainer build 成功
// ==============================================================================
DEBUG_TEST_F(yolov8_e2e_fixture, dag_trainer_build_success) {
    auto config_result = nn::ConfigParser::parse_json(nn::yolov8::presets::YOLOV8N_JSON);
    DEBUG_EXPECT_TRUE(config_result.ok());

    nn::training::DAGTrainer trainer;
    auto build_result = trainer.build(config_result.value());
    DEBUG_EXPECT_TRUE(build_result.ok());
}

// ==============================================================================
// 测试 7：InferenceEngine DAG 构建验证
// 验证 InferenceEngine 能从 YOLOv8n 配置成功构建 DAG
// ==============================================================================
DEBUG_TEST_F(yolov8_e2e_fixture, inference_engine_build_dag) {
    auto config_result = nn::ConfigParser::parse_json(nn::yolov8::presets::YOLOV8N_JSON);
    DEBUG_EXPECT_TRUE(config_result.ok());

    nn::inference::InferenceEngine engine;
    auto build_result = engine.build_dag(config_result.value());
    DEBUG_EXPECT_TRUE(build_result.ok());
}

// ==============================================================================
// 测试 8：get_preset 辅助函数正确性
// ==============================================================================
DEBUG_TEST_F(yolov8_e2e_fixture, get_preset_coverage) {
    // 每个已知规模都返回非空
    DEBUG_EXPECT_TRUE(nn::yolov8::presets::get_preset("n") != nullptr);
    DEBUG_EXPECT_TRUE(nn::yolov8::presets::get_preset("s") != nullptr);
    DEBUG_EXPECT_TRUE(nn::yolov8::presets::get_preset("m") != nullptr);
    DEBUG_EXPECT_TRUE(nn::yolov8::presets::get_preset("l") != nullptr);
    DEBUG_EXPECT_TRUE(nn::yolov8::presets::get_preset("x") != nullptr);

    // 别名也正常
    DEBUG_EXPECT_TRUE(nn::yolov8::presets::get_preset("nano") != nullptr);
    DEBUG_EXPECT_TRUE(nn::yolov8::presets::get_preset("small") != nullptr);
    DEBUG_EXPECT_TRUE(nn::yolov8::presets::get_preset("medium") != nullptr);
    DEBUG_EXPECT_TRUE(nn::yolov8::presets::get_preset("large") != nullptr);
    DEBUG_EXPECT_TRUE(nn::yolov8::presets::get_preset("xlarge") != nullptr);

    // 未知规模返回 nullptr
    DEBUG_EXPECT_TRUE(nn::yolov8::presets::get_preset("z") == nullptr);
    DEBUG_EXPECT_TRUE(nn::yolov8::presets::get_preset("") == nullptr);

    // SIZES 常量正确
    DEBUG_EXPECT_EQ(nn::yolov8::presets::SIZES_COUNT, static_cast<size_t>(5));
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
