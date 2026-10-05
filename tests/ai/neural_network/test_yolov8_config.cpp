// test_yolov8_config.cpp - YOLOv8 配置驱动端到端测试
// 验证 YOLOv8n 预设配置的解析、网络构建、算子注册和前向传播
//
// 测试内容：
// - ConfigParser 解析 YOLOV8N_JSON 写出的临时配置文件，验证 name/version/operators 数量
// - NetworkBuilder from_config 构建网络，验证 operator_count > 0
// - OperatorRegistry 验证所有 YOLOv8 相关类型已注册
// - 从配置构建算子链，用小尺寸输入验证前向传播不崩溃

#include "debug/test.hpp"
#include "AI/neural_network/config/config_parser.h"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/builder/network_builder.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/activation_operator.h"
#include "AI/neural_network/operators/pooling_operator.h"
#include "AI/neural_network/core/tensor.h"
#include "message/print.hpp"

#include <string>
#include <memory>
#include <vector>
#include <random>
#include <filesystem>
#include <fstream>

using namespace AI::neural_network;
using namespace AI::neural_network::operators;
using namespace AI::neural_network::registry;
using namespace AI::neural_network::builder;

// ==============================================================================
// 辅助：将 YOLOV8N_JSON 预设写入临时配置文件
// （原依赖的 tests/ai/neural_network/yolov8s_config.json 在 3af14c5a 重写
//   yolov8_presets.h 后已废弃、全仓不存在；改用现存的 YOLOV8N_JSON 预设）
// ==============================================================================

static std::string write_temp_config() {
    std::error_code ec;
    auto base = std::filesystem::temp_directory_path(ec);
    if (ec) base = std::filesystem::current_path();
    auto path = base / "yolov8n_test_config.json";
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return {};
    ofs << AI::neural_network::yolov8::presets::YOLOV8N_JSON;
    ofs.close();
    return path.string();
}

// ==============================================================================
// 测试夹具
// ==============================================================================

class yolov8_config_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        config_path = write_temp_config();
    }
    void tear_down() override {
        // 清理临时配置文件（失败不影响测试）
        if (!config_path.empty()) {
            std::error_code ec;
            std::filesystem::remove(config_path, ec);
        }
    }

    std::string config_path;
};

// ==============================================================================
// 1. ConfigParser 测试：解析 YOLOV8N_JSON 写出的临时配置文件
// ==============================================================================

DEBUG_TEST_F(yolov8_config_fixture, parse_config_file) {
    DEBUG_EXPECT_FALSE(config_path.empty());

    auto result = ConfigParser::parse_network(config_path);
    DEBUG_EXPECT_TRUE(result.ok());

    if (result.ok()) {
        auto& cfg = result.value();
        // 3af14c5a 后预设仅存 YOLOv8n（name="yolov8n"，原 yolov8s 已删）
        DEBUG_EXPECT_STREQ(cfg.name.c_str(), "yolov8n");
        DEBUG_EXPECT_STREQ(cfg.version.c_str(), "1.0");
        // 新架构（对齐官方 YAML）算子数 = 37（手数 YOLOV8N_JSON operators 段）
        DEBUG_EXPECT_EQ(cfg.operators.size(), static_cast<size_t>(37));
    }
}

// ==============================================================================
// 2. NetworkBuilder 测试：from_config 构建网络
// ==============================================================================

DEBUG_TEST_F(yolov8_config_fixture, build_network_from_config) {
    DEBUG_EXPECT_FALSE(config_path.empty());

    auto result = NetworkBuilder::from_config(config_path);
    DEBUG_EXPECT_TRUE(result.ok());

    if (result.ok()) {
        auto& network = result.value();
        DEBUG_EXPECT_STREQ(network->name().c_str(), "yolov8n");
        DEBUG_EXPECT_GT(network->operator_count(), static_cast<size_t>(0));
        // 验证算子数量与配置一致（BasicNetwork 按 config 逐条存储，不做融合折叠）
        DEBUG_EXPECT_EQ(network->operator_count(), static_cast<size_t>(37));
    }
}

// ==============================================================================
// 3. OperatorRegistry 测试：验证所有 YOLOv8 相关类型已注册
// ==============================================================================

DEBUG_TEST_F(yolov8_config_fixture, all_yolov8_types_registered) {
    // 验证所有 YOLOv8 相关算子类型已注册
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("conv2d"));
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("batch_norm"));
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("silu"));
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("c2f"));
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("sppf"));
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("upsample"));
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("concat"));
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("detect_head"));

    // 验证附加算子类型
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("relu"));
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("sigmoid"));
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("max_pool2d"));
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("avg_pool2d"));
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("dense"));
}

// ==============================================================================
// 4. OperatorRegistry 测试：从注册表创建每个算子
// ==============================================================================

DEBUG_TEST_F(yolov8_config_fixture, create_operators_from_registry) {
    std::vector<std::string> types = {
        "conv2d", "batch_norm", "silu", "c2f", "sppf",
        "upsample", "concat", "detect_head"
    };
    for (auto& type : types) {
        auto result = OperatorRegistry::create(type);
        DEBUG_EXPECT_TRUE(result.ok());
    }
}

// ==============================================================================
// 5. 前向传播测试：从配置构建算子链，验证前向传播不崩溃
//    测试 backbone 链：conv2d → batch_norm → silu → upsample
// ==============================================================================

DEBUG_TEST_F(yolov8_config_fixture, forward_propagation_backbone_chain) {
    std::mt19937 rng(42);

    // --- 创建 stem_conv: Conv2d(3 -> 32, k=3, s=2, p=1) ---
    Conv2dOperator conv(3, 32, 3, 2, 1);
    auto init_ok = conv.init_params(rng);
    DEBUG_EXPECT_TRUE(init_ok.ok());

    // 输入: [3, 8, 8] (C, H, W)
    Tensor input({3, 8, 8});
    std::uniform_real_distribution<float> dist(-0.5f, 0.5f);
    for (size_t i = 0; i < input.size(); ++i) {
        input.data()[i] = dist(rng);
    }

    auto conv_out = conv.forward(input);
    DEBUG_EXPECT_TRUE(conv_out.ok());
    // 输出形状: [32, 4, 4] (H_out = (8+2*1-3)/2+1 = 4)
    if (conv_out.ok()) {
        DEBUG_EXPECT_EQ(conv_out.value().dim(0), static_cast<size_t>(32));
        DEBUG_EXPECT_EQ(conv_out.value().dim(1), static_cast<size_t>(4));
        DEBUG_EXPECT_EQ(conv_out.value().dim(2), static_cast<size_t>(4));
    }

    // --- 创建 stem_bn: BatchNorm(32) ---
    BatchNormOperator bn(32);
    bn.set_training(false);  // 推理模式
    auto init_bn = bn.init_params(rng);
    DEBUG_EXPECT_TRUE(init_bn.ok());

    if (conv_out.ok()) {
        auto bn_out = bn.forward(conv_out.value());
        DEBUG_EXPECT_TRUE(bn_out.ok());
        if (bn_out.ok()) {
            DEBUG_EXPECT_EQ(bn_out.value().dim(0), static_cast<size_t>(32));
            DEBUG_EXPECT_EQ(bn_out.value().dim(1), static_cast<size_t>(4));
            DEBUG_EXPECT_EQ(bn_out.value().dim(2), static_cast<size_t>(4));

            // --- 创建 stem_silu: SiLU ---
            SiluOperator silu;
            auto silu_out = silu.forward(bn_out.value());
            DEBUG_EXPECT_TRUE(silu_out.ok());
            if (silu_out.ok()) {
                DEBUG_EXPECT_EQ(silu_out.value().dim(0), static_cast<size_t>(32));
                DEBUG_EXPECT_EQ(silu_out.value().dim(1), static_cast<size_t>(4));
                DEBUG_EXPECT_EQ(silu_out.value().dim(2), static_cast<size_t>(4));

                // --- 测试 upsample: Upsample(scale=2, nearest) ---
                UpsampleOperator upsample(2, "nearest");
                auto up_out = upsample.forward(silu_out.value());
                DEBUG_EXPECT_TRUE(up_out.ok());
                if (up_out.ok()) {
                    DEBUG_EXPECT_EQ(up_out.value().dim(0), static_cast<size_t>(32));
                    DEBUG_EXPECT_EQ(up_out.value().dim(1), static_cast<size_t>(8));
                    DEBUG_EXPECT_EQ(up_out.value().dim(2), static_cast<size_t>(8));
                }
            }
        }
    }
}

// ==============================================================================
// 6. 前向传播测试：C2f 算子 setup 和 forward
// ==============================================================================

DEBUG_TEST_F(yolov8_config_fixture, forward_propagation_c2f) {
    std::mt19937 rng(42);

    // 创建 C2f(32 -> 64, n=1, shortcut=true)
    auto c2f_result = OperatorRegistry::create("c2f");
    DEBUG_EXPECT_TRUE(c2f_result.ok());
    auto* c2f = static_cast<C2fOperator*>(c2f_result.value().get());

    OperatorConfig c2f_cfg;
    c2f_cfg.type = "c2f";
    c2f_cfg.name = "stage2";
    c2f_cfg.params["in_channels"] = 32;
    c2f_cfg.params["out_channels"] = 64;
    c2f_cfg.params["n"] = 1;
    c2f_cfg.params["shortcut"] = true;

    auto setup_ok = c2f->setup(c2f_cfg);
    DEBUG_EXPECT_TRUE(setup_ok.ok());

    auto init_ok = c2f->init_params(rng);
    DEBUG_EXPECT_TRUE(init_ok.ok());

    // 输入: [1, 32, 4, 4] (N, C, H, W) — C2f 要求 4D 输入
    Tensor input({1, 32, 4, 4});
    std::uniform_real_distribution<float> dist(-0.5f, 0.5f);
    for (size_t i = 0; i < input.size(); ++i) {
        input.data()[i] = dist(rng);
    }

    auto out = c2f->forward(input);
    DEBUG_EXPECT_TRUE(out.ok());
    // 输出形状: [1, 64, 4, 4]
    if (out.ok()) {
        DEBUG_EXPECT_EQ(out.value().dim(0), static_cast<size_t>(1));
        DEBUG_EXPECT_EQ(out.value().dim(1), static_cast<size_t>(64));
        DEBUG_EXPECT_EQ(out.value().dim(2), static_cast<size_t>(4));
        DEBUG_EXPECT_EQ(out.value().dim(3), static_cast<size_t>(4));
    }
}

// ==============================================================================
// 7. 前向传播测试：SPPF 算子 setup 和 forward
// ==============================================================================

DEBUG_TEST_F(yolov8_config_fixture, forward_propagation_sppf) {
    std::mt19937 rng(42);

    // 创建 SPPF(512 -> 256, kernel=5)
    auto sppf_result = OperatorRegistry::create("sppf");
    DEBUG_EXPECT_TRUE(sppf_result.ok());
    auto* sppf = static_cast<SPPFOperator*>(sppf_result.value().get());

    OperatorConfig sppf_cfg;
    sppf_cfg.type = "sppf";
    sppf_cfg.name = "sppf";
    sppf_cfg.params["in_channels"] = 512;
    sppf_cfg.params["out_channels"] = 256;
    sppf_cfg.params["kernel_size"] = 5;

    auto setup_ok = sppf->setup(sppf_cfg);
    DEBUG_EXPECT_TRUE(setup_ok.ok());

    auto init_ok = sppf->init_params(rng);
    DEBUG_EXPECT_TRUE(init_ok.ok());

    // 输入: [1, 512, 2, 2]（4D，小尺寸，避免过大内存）
    Tensor input({1, 512, 2, 2});
    std::uniform_real_distribution<float> dist(-0.5f, 0.5f);
    for (size_t i = 0; i < input.size(); ++i) {
        input.data()[i] = dist(rng);
    }

    auto out = sppf->forward(input);
    DEBUG_EXPECT_TRUE(out.ok());
    // 输出形状: [1, 256, 2, 2]
    if (out.ok()) {
        DEBUG_EXPECT_EQ(out.value().dim(0), static_cast<size_t>(1));
        DEBUG_EXPECT_EQ(out.value().dim(1), static_cast<size_t>(256));
        DEBUG_EXPECT_EQ(out.value().dim(2), static_cast<size_t>(2));
        DEBUG_EXPECT_EQ(out.value().dim(3), static_cast<size_t>(2));
    }
}

// ==============================================================================
// 8. 前向传播测试：DetectHead setup 和 forward_multi
// ==============================================================================

DEBUG_TEST_F(yolov8_config_fixture, forward_propagation_detect_head) {
    std::mt19937 rng(42);

    // 创建 DetectHead(in_channels=[64,128,256], num_classes=80, reg_max=16)
    auto detect_result = OperatorRegistry::create("detect_head");
    DEBUG_EXPECT_TRUE(detect_result.ok());
    auto* detect = static_cast<DetectHeadOperator*>(detect_result.value().get());

    OperatorConfig detect_cfg;
    detect_cfg.type = "detect_head";
    detect_cfg.name = "detect";
    detect_cfg.params["in_channels_list"] = std::vector<int>{64, 128, 256};
    detect_cfg.params["num_classes"] = 80;
    detect_cfg.params["reg_max"] = 16;

    auto setup_ok = detect->setup(detect_cfg);
    DEBUG_EXPECT_TRUE(setup_ok.ok());

    auto init_ok = detect->init_params(rng);
    DEBUG_EXPECT_TRUE(init_ok.ok());

    // 构造 3 个尺度输入
    std::vector<Tensor> inputs;
    inputs.emplace_back(Tensor({1, 64, 8, 8}));
    inputs.emplace_back(Tensor({1, 128, 4, 4}));
    inputs.emplace_back(Tensor({1, 256, 2, 2}));

    // 填充随机数据
    std::uniform_real_distribution<float> dist(-0.5f, 0.5f);
    for (auto& t : inputs) {
        for (size_t i = 0; i < t.size(); ++i) {
            t.data()[i] = dist(rng);
        }
    }

    auto out = detect->forward_multi(inputs);
    DEBUG_EXPECT_TRUE(out.ok());
}

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);

    // 一次性注册全部内置算子/损失/优化器/分配器（幂等）
    ensure_built_in_registered();

    print(MES::_inf, "============================================");
    print(MES::_inf, "  YOLOv8n 配置驱动端到端测试");
    print(MES::_inf, "============================================");

    return debug::test::run_all_tests();
}
