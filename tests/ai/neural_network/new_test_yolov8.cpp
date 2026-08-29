// new_test_yolov8.cpp - YOLOv8 测试（使用新的 neural_network 模块）
//
// 功能：
//   使用新的 neural_network 模块测试 YOLOv8 网络构建和配置解析
//   保持与旧 test_yolov8 相同的数据配置
//
// 编译：在 tests/ai/neural_network/CMakeLists.txt 中已配置

#include <debug/test.hpp>
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/network.h"
#include "AI/neural_network/builder/network_builder.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/activation_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/registry/loss_operators.h"
#include "message/print.hpp"
#include "thread/pool.hpp"

#include <iostream>
#include <fstream>
#include <filesystem>
#include <string>

// 静态库按需拉取 .obj：链接 AI 库时，若本 TU 不引用算子/损失实现源符号，
// 其全局静态注册对象（驱动 OperatorRegistry/LossRegistry 注册的构造器）不会被执行。
// 这里通过 include 这些实现头 + 实例化无害符号，强制拉入对应 .obj，使注册生效。
namespace {
void force_register_neural_network() {
    using namespace AI::neural_network::operators;
    Conv2dOperator c;         (void)c;
    DenseOperator d;          (void)d;
    ActivationOperator a(AI::neural_network::operators::ActivationType::RELU); (void)a;
    BatchNormOperator b;      (void)b;
    MseLoss ml;               (void)ml;
    CrossEntropyLoss ce;      (void)ce;
}
}

// 默认配置（与旧 test_yolov8 保持一致）
static const std::string DEFAULT_YAML = "E:\\文档\\work_space\\C++\\My_lib\\res\\yolov8.yaml";
static const int DEFAULT_EPOCHS = 10;
static const int DEFAULT_BATCH_SIZE = 20;

// ── 测试夹具：YOLOv8 新模块配置 ──
class new_yolov8_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        // 初始化物理线程池
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) {
            pool.init();
            print(MES::_inf, "<new_test_yolov8> 物理线程池已初始化，核心线程数: {}", pool.core_threads());
        }

        // 默认配置（与旧 test_yolov8 保持一致）
        yaml_path = DEFAULT_YAML;
        epochs = DEFAULT_EPOCHS;
        batch_size = DEFAULT_BATCH_SIZE;
    }

    // 创建 YOLOv8 网络配置 JSON（与旧 test_yolov8 相同的网络结构）
    std::string create_yolov8_config() {
        return R"({
            "name": "yolov8_detection",
            "version": "2.0",
            "operators": [
                {
                    "type": "conv2d",
                    "name": "backbone_conv1",
                    "params": {
                        "in_channels": 3,
                        "out_channels": 64,
                        "kernel_size": 3,
                        "stride": 1,
                        "padding": 1
                    }
                },
                {
                    "type": "batch_norm",
                    "name": "backbone_bn1",
                    "params": {
                        "num_features": 64
                    }
                },
                {
                    "type": "relu",
                    "name": "backbone_relu1"
                },
                {
                    "type": "conv2d",
                    "name": "backbone_conv2",
                    "params": {
                        "in_channels": 64,
                        "out_channels": 128,
                        "kernel_size": 3,
                        "stride": 2,
                        "padding": 1
                    }
                },
                {
                    "type": "batch_norm",
                    "name": "backbone_bn2",
                    "params": {
                        "num_features": 128
                    }
                },
                {
                    "type": "relu",
                    "name": "backbone_relu2"
                },
                {
                    "type": "conv2d",
                    "name": "backbone_conv3",
                    "params": {
                        "in_channels": 128,
                        "out_channels": 256,
                        "kernel_size": 3,
                        "stride": 2,
                        "padding": 1
                    }
                },
                {
                    "type": "batch_norm",
                    "name": "backbone_bn3",
                    "params": {
                        "num_features": 256
                    }
                },
                {
                    "type": "relu",
                    "name": "backbone_relu3"
                },
                {
                    "type": "conv2d",
                    "name": "backbone_conv4",
                    "params": {
                        "in_channels": 256,
                        "out_channels": 512,
                        "kernel_size": 3,
                        "stride": 2,
                        "padding": 1
                    }
                },
                {
                    "type": "batch_norm",
                    "name": "backbone_bn4",
                    "params": {
                        "num_features": 512
                    }
                },
                {
                    "type": "relu",
                    "name": "backbone_relu4"
                },
                {
                    "type": "conv2d",
                    "name": "neck_conv1",
                    "params": {
                        "in_channels": 512,
                        "out_channels": 256,
                        "kernel_size": 1,
                        "stride": 1,
                        "padding": 0
                    }
                },
                {
                    "type": "batch_norm",
                    "name": "neck_bn1",
                    "params": {
                        "num_features": 256
                    }
                },
                {
                    "type": "relu",
                    "name": "neck_relu1"
                },
                {
                    "type": "conv2d",
                    "name": "head_conv1",
                    "params": {
                        "in_channels": 256,
                        "out_channels": 80,
                        "kernel_size": 1,
                        "stride": 1,
                        "padding": 0
                    }
                }
            ],
            "connections": [
                {"from": "input", "to": "backbone_conv1"},
                {"from": "backbone_conv1", "to": "backbone_bn1"},
                {"from": "backbone_bn1", "to": "backbone_relu1"},
                {"from": "backbone_relu1", "to": "backbone_conv2"},
                {"from": "backbone_conv2", "to": "backbone_bn2"},
                {"from": "backbone_bn2", "to": "backbone_relu2"},
                {"from": "backbone_relu2", "to": "backbone_conv3"},
                {"from": "backbone_conv3", "to": "backbone_bn3"},
                {"from": "backbone_bn3", "to": "backbone_relu3"},
                {"from": "backbone_relu3", "to": "backbone_conv4"},
                {"from": "backbone_conv4", "to": "backbone_bn4"},
                {"from": "backbone_bn4", "to": "backbone_relu4"},
                {"from": "backbone_relu4", "to": "neck_conv1"},
                {"from": "neck_conv1", "to": "neck_bn1"},
                {"from": "neck_bn1", "to": "neck_relu1"},
                {"from": "neck_relu1", "to": "head_conv1"},
                {"from": "head_conv1", "to": "output"}
            ],
            "loss": {
                "type": "ciou",
                "params": {
                    "IoU_type": "ciou"
                }
            },
            "training": {
                "epochs": 10,
                "batch_size": 20,
                "learning_rate": 0.01,
                "optimizer": "sgd",
                "momentum": 0.9,
                "weight_decay": 0.0005
            }
        })";
    }

    std::string yaml_path;
    int epochs;
    int batch_size;
};

// ══════════════════════════════════════════════════════════════════════════════
// 测试套件：new_yolov8_suite
// ══════════════════════════════════════════════════════════════════════════════

// ── 网络构建测试 ──
DEBUG_TEST_F(new_yolov8_fixture, build_network_from_config) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] YOLOv8 网络构建（新模块）");
    print(MES::_inf, "========================================");

    std::string json = create_yolov8_config();
    auto result = AI::neural_network::builder::NetworkBuilder::from_json(json);

    DEBUG_EXPECT_TRUE(result.ok());

    if (result.ok()) {
        auto& network = result.value();
        print(MES::_inf, "  [BUILD] 网络名称: {}", network->name());
        print(MES::_inf, "  [BUILD] 网络版本: {}", network->version());
        print(MES::_inf, "  [BUILD] 算子数量: {}", network->operator_count());

        DEBUG_EXPECT_EQ(network->name(), "yolov8_detection");
        DEBUG_EXPECT_EQ(network->version(), "2.0");
        DEBUG_EXPECT_GT(network->operator_count(), 0);
    } else {
        print(MES::_err, "  [BUILD] 网络构建失败: {}", result.message());
    }
}

// ── 算子注册表测试 ──
DEBUG_TEST_F(new_yolov8_fixture, operator_registry_has_all_operators) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] 算子注册表验证");
    print(MES::_inf, "========================================");

    auto types = AI::neural_network::registry::OperatorRegistry::registered_types();

    print(MES::_inf, "  [REGISTRY] 已注册算子数量: {}", types.size());
    for (const auto& type : types) {
        print(MES::_inf, "  [REGISTRY] - {}", type);
    }

    // 验证必需的算子已注册
    DEBUG_EXPECT_TRUE(AI::neural_network::registry::OperatorRegistry::is_registered("conv2d"));
    DEBUG_EXPECT_TRUE(AI::neural_network::registry::OperatorRegistry::is_registered("dense"));
    DEBUG_EXPECT_TRUE(AI::neural_network::registry::OperatorRegistry::is_registered("relu"));
    DEBUG_EXPECT_TRUE(AI::neural_network::registry::OperatorRegistry::is_registered("sigmoid"));
}

// ── 损失函数注册表测试 ──
DEBUG_TEST_F(new_yolov8_fixture, loss_registry_has_required_losses) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] 损失函数注册表验证");
    print(MES::_inf, "========================================");

    auto types = AI::neural_network::registry::LossRegistry::registered_types();

    print(MES::_inf, "  [REGISTRY] 已注册损失函数数量: {}", types.size());
    for (const auto& type : types) {
        print(MES::_inf, "  [REGISTRY] - {}", type);
    }

    // 验证必需的损失函数已注册
    DEBUG_EXPECT_TRUE(AI::neural_network::registry::LossRegistry::is_registered("mse"));
    DEBUG_EXPECT_TRUE(AI::neural_network::registry::LossRegistry::is_registered("cross_entropy"));
}

// ── 网络序列化测试 ──
DEBUG_TEST_F(new_yolov8_fixture, network_serialization) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] 网络序列化/反序列化");
    print(MES::_inf, "========================================");

    std::string json = create_yolov8_config();
    auto build_result = AI::neural_network::builder::NetworkBuilder::from_json(json);

    DEBUG_EXPECT_TRUE(build_result.ok());

    if (build_result.ok()) {
        auto& network = build_result.value();

        // 序列化
        auto serialize_result = network->serialize();
        DEBUG_EXPECT_TRUE(serialize_result.ok());

        if (serialize_result.ok()) {
            std::string serialized = serialize_result.value();
            print(MES::_inf, "  [SERIALIZE] 序列化成功，长度: {}", serialized.size());
            print(MES::_inf, "  [SERIALIZE] 前100字符: {}", serialized.substr(0, 100));

            // 验证序列化包含网络名称
            DEBUG_EXPECT_TRUE(serialized.find("yolov8_detection") != std::string::npos);
        }
    }
}

// ── 配置解析验证测试 ──
DEBUG_TEST_F(new_yolov8_fixture, config_parse_validation) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] 配置解析验证");
    print(MES::_inf, "========================================");

    // 测试有效配置
    std::string valid_json = create_yolov8_config();
    auto valid_result = AI::neural_network::ConfigParser::parse_json(valid_json);
    DEBUG_EXPECT_TRUE(valid_result.ok());

    if (valid_result.ok()) {
        auto& config = valid_result.value();
        print(MES::_inf, "  [CONFIG] 有效配置解析成功");
        print(MES::_inf, "  [CONFIG] 网络名称: {}", config.name);
        print(MES::_inf, "  [CONFIG] 算子数量: {}", config.operators.size());

        // 验证配置字段
        DEBUG_EXPECT_EQ(config.name, "yolov8_detection");
        DEBUG_EXPECT_EQ(config.version, "2.0");
        DEBUG_EXPECT_GT(config.operators.size(), 0);
        DEBUG_EXPECT_EQ(config.loss.type, "ciou");
    }

    // 测试无效配置（缺少名称）
    std::string invalid_json = R"({
        "version": "2.0",
        "operators": []
    })";
    auto invalid_result = AI::neural_network::ConfigParser::parse_json(invalid_json);
    // 注意：缺少name字段应该失败
    DEBUG_EXPECT_FALSE(invalid_result.ok());

    // 测试无效配置（空算子类型）
    std::string empty_type_json = R"({
        "name": "test",
        "version": "2.0",
        "operators": [
            {
                "name": "op1"
            }
        ]
    })";
    auto empty_type_result = AI::neural_network::ConfigParser::parse_json(empty_type_json);
    // 注意：缺少type字段应该失败
    DEBUG_EXPECT_FALSE(empty_type_result.ok());
}

// ── 训练配置验证测试 ──
DEBUG_TEST_F(new_yolov8_fixture, training_config_validation) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] 训练配置验证");
    print(MES::_inf, "========================================");

    std::string json = create_yolov8_config();
    auto result = AI::neural_network::ConfigParser::parse_json(json);

    DEBUG_EXPECT_TRUE(result.ok());

    if (result.ok()) {
        auto& config = result.value();

        // 验证训练配置
        DEBUG_EXPECT_TRUE(config.training.count("epochs"));
        DEBUG_EXPECT_TRUE(config.training.count("batch_size"));
        DEBUG_EXPECT_TRUE(config.training.count("learning_rate"));

        print(MES::_inf, "  [TRAINING] 训练配置验证通过");
        print(MES::_inf, "  [TRAINING] epochs: {}", std::any_cast<int>(config.training.at("epochs")));
        print(MES::_inf, "  [TRAINING] batch_size: {}", std::any_cast<int>(config.training.at("batch_size")));
        print(MES::_inf, "  [TRAINING] learning_rate: {}", std::any_cast<double>(config.training.at("learning_rate")));
    }
}

// ── 主函数：初始化框架并运行测试 ──
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);

    // 强制触发算子/损失实现的静态注册对象被执行（绕开静态库按需拉取）
    force_register_neural_network();

    print(MES::_inf, "================================================");
    print(MES::_inf, "  YOLOv8 新模块测试（neural_network）");
    print(MES::_inf, "================================================");
    print(MES::_inf, "  使用新的 neural_network 模块");
    print(MES::_inf, "  保持与旧 test_yolov8 相同的数据配置");
    print(MES::_inf, "================================================");

    return debug::test::run_all_tests(config);
}
