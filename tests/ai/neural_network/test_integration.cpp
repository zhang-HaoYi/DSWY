// test_integration.cpp - 模块化神经网络架构集成测试
// 验证所有组件协同工作：配置解析 + 网络构建 + 算子注册表 + 损失函数注册表
//
// 测试内容：
// - 从 JSON 配置构建网络（ConfigParser → NetworkBuilder → BasicNetwork）
// - 算子注册表：注册、创建、查询已注册类型
// - 损失函数注册表：注册、创建、查询已注册类型
// - 端到端流水线：JSON → ConfigParser → NetworkBuilder → Network
// - 配置验证与错误传播
// - 序列化/反序列化

#include "debug/test.hpp"
#include "AI/neural_network/builder/network_builder.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/config/config_parser.h"
#include "AI/neural_network/basic/basic_network.h"
#include "AI/neural_network/core/tensor.h"

#include <string>
#include <memory>
#include <algorithm>
#include <vector>
#include <random>

using namespace AI::neural_network;

// ==============================================================================
// 测试用 Mock 算子实现
// ==============================================================================

class MockConv2dOperator : public OperatorBase {
public:
    mylib::result<Tensor> forward(const Tensor& input) override {
        return mylib::result<Tensor>::success(input);
    }
    mylib::result<Tensor> backward(const Tensor& grad) override {
        return mylib::result<Tensor>::success(grad);
    }
    const std::vector<Parameter*>& parameters() override {
        static std::vector<Parameter*> empty;
        return empty;
    }
    std::string type() const override { return "conv2d"; }
    size_t param_count() const override { return 5; }
    mylib::result<void> init_params(std::mt19937& /*rng*/) override {
        return mylib::result<void>::success();
    }
    mylib::result<std::string> serialize() const override {
        return mylib::result<std::string>::success(R"({"type":"conv2d"})");
    }
    mylib::result<void> deserialize(const std::string& /*data*/) override {
        return mylib::result<void>::success();
    }
};

class MockReluOperator : public OperatorBase {
public:
    mylib::result<Tensor> forward(const Tensor& input) override {
        return mylib::result<Tensor>::success(input);
    }
    mylib::result<Tensor> backward(const Tensor& grad) override {
        return mylib::result<Tensor>::success(grad);
    }
    const std::vector<Parameter*>& parameters() override {
        static std::vector<Parameter*> empty;
        return empty;
    }
    std::string type() const override { return "relu"; }
    size_t param_count() const override { return 0; }
    mylib::result<void> init_params(std::mt19937& /*rng*/) override {
        return mylib::result<void>::success();
    }
    mylib::result<std::string> serialize() const override {
        return mylib::result<std::string>::success(R"({"type":"relu"})");
    }
    mylib::result<void> deserialize(const std::string& /*data*/) override {
        return mylib::result<void>::success();
    }
};

class MockDenseOperator : public OperatorBase {
public:
    mylib::result<Tensor> forward(const Tensor& input) override {
        return mylib::result<Tensor>::success(input);
    }
    mylib::result<Tensor> backward(const Tensor& grad) override {
        return mylib::result<Tensor>::success(grad);
    }
    const std::vector<Parameter*>& parameters() override {
        static std::vector<Parameter*> empty;
        return empty;
    }
    std::string type() const override { return "dense"; }
    size_t param_count() const override { return 2; }
    mylib::result<void> init_params(std::mt19937& /*rng*/) override {
        return mylib::result<void>::success();
    }
    mylib::result<std::string> serialize() const override {
        return mylib::result<std::string>::success(R"({"type":"dense"})");
    }
    mylib::result<void> deserialize(const std::string& /*data*/) override {
        return mylib::result<void>::success();
    }
};

class MockSigmoidOperator : public OperatorBase {
public:
    mylib::result<Tensor> forward(const Tensor& input) override {
        return mylib::result<Tensor>::success(input);
    }
    mylib::result<Tensor> backward(const Tensor& grad) override {
        return mylib::result<Tensor>::success(grad);
    }
    const std::vector<Parameter*>& parameters() override {
        static std::vector<Parameter*> empty;
        return empty;
    }
    std::string type() const override { return "sigmoid"; }
    size_t param_count() const override { return 0; }
    mylib::result<void> init_params(std::mt19937& /*rng*/) override {
        return mylib::result<void>::success();
    }
    mylib::result<std::string> serialize() const override {
        return mylib::result<std::string>::success(R"({"type":"sigmoid"})");
    }
    mylib::result<void> deserialize(const std::string& /*data*/) override {
        return mylib::result<void>::success();
    }
};

// ==============================================================================
// 测试用 Mock 损失函数实现
// ==============================================================================

class MockMSELoss : public LossBase {
public:
    mylib::result<float> compute(const Tensor& /*pred*/, const Tensor& /*target*/) override {
        return mylib::result<float>::success(0.5f);
    }
    mylib::result<Tensor> gradient(const Tensor& /*pred*/, const Tensor& /*target*/) override {
        return mylib::result<Tensor>::success(Tensor());
    }
    std::string type() const override { return "mse"; }
    mylib::result<std::string> serialize_config() const override {
        return mylib::result<std::string>::success(R"({"type":"mse"})");
    }
};

class MockCrossEntropyLoss : public LossBase {
public:
    mylib::result<float> compute(const Tensor& /*pred*/, const Tensor& /*target*/) override {
        return mylib::result<float>::success(1.2f);
    }
    mylib::result<Tensor> gradient(const Tensor& /*pred*/, const Tensor& /*target*/) override {
        return mylib::result<Tensor>::success(Tensor());
    }
    std::string type() const override { return "cross_entropy"; }
    mylib::result<std::string> serialize_config() const override {
        return mylib::result<std::string>::success(R"({"type":"cross_entropy"})");
    }
};

// ==============================================================================
// 测试夹具：每次测试前清理注册表
// ==============================================================================

class integration_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        registry::OperatorRegistry::get_registry().clear();
        registry::LossRegistry::get_registry().clear();
    }

    void tear_down() override {}

    // 辅助：注册默认算子集合
    void register_default_operators() {
        registry::OperatorRegistry::register_operator("conv2d",
            []() { return std::make_unique<MockConv2dOperator>(); });
        registry::OperatorRegistry::register_operator("relu",
            []() { return std::make_unique<MockReluOperator>(); });
        registry::OperatorRegistry::register_operator("dense",
            []() { return std::make_unique<MockDenseOperator>(); });
        registry::OperatorRegistry::register_operator("sigmoid",
            []() { return std::make_unique<MockSigmoidOperator>(); });
    }

    // 辅助：注册默认损失函数集合
    void register_default_losses() {
        registry::LossRegistry::register_loss("mse",
            []() { return std::make_unique<MockMSELoss>(); });
        registry::LossRegistry::register_loss("cross_entropy",
            []() { return std::make_unique<MockCrossEntropyLoss>(); });
    }
};

// ==============================================================================
// 网络构建器集成测试：从 JSON 构建网络
// ==============================================================================

DEBUG_TEST_F(integration_fixture, build_network_from_json_basic) {
    std::string json = R"({
        "name": "test_network",
        "version": "2.0",
        "operators": [
            {
                "type": "conv2d",
                "name": "conv1",
                "params": {
                    "in_channels": 3,
                    "out_channels": 64,
                    "kernel_size": 3,
                    "stride": 1,
                    "padding": 1
                }
            },
            {
                "type": "relu",
                "name": "relu1"
            }
        ],
        "connections": [
            {"from": "input", "to": "conv1"},
            {"from": "conv1", "to": "relu1"},
            {"from": "relu1", "to": "output"}
        ],
        "loss": {
            "type": "mse"
        }
    })";

    auto result = builder::NetworkBuilder::from_json(json);
    DEBUG_EXPECT_TRUE(result.ok());

    auto& network = result.value();
    DEBUG_EXPECT_STREQ(network->name().c_str(), "test_network");
    DEBUG_EXPECT_EQ(network->operator_count(), static_cast<size_t>(2));
}

DEBUG_TEST_F(integration_fixture, build_network_version_preserved) {
    std::string json = R"({
        "name": "version_test",
        "version": "3.1.4",
        "operators": [
            {"type": "dense", "name": "fc1", "params": {"in_features": 128, "out_features": 64}}
        ],
        "loss": {"type": "cross_entropy"}
    })";

    auto result = builder::NetworkBuilder::from_json(json);
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_STREQ(result.value()->version().c_str(), "3.1.4");
}

DEBUG_TEST_F(integration_fixture, build_network_empty_operators_rejected) {
    std::string json = R"({
        "name": "empty_net",
        "version": "1.0",
        "operators": [],
        "loss": {"type": "mse"}
    })";

    auto result = builder::NetworkBuilder::from_json(json);
    DEBUG_EXPECT_FALSE(result.ok());
}

DEBUG_TEST_F(integration_fixture, build_network_missing_name_rejected) {
    std::string json = R"({
        "version": "1.0",
        "operators": [{"type": "conv2d", "name": "conv1"}],
        "loss": {"type": "mse"}
    })";

    auto result = builder::NetworkBuilder::from_json(json);
    DEBUG_EXPECT_FALSE(result.ok());
}

DEBUG_TEST_F(integration_fixture, build_network_invalid_json) {
    auto result = builder::NetworkBuilder::from_json("not valid json");
    DEBUG_EXPECT_FALSE(result.ok());
}

// ==============================================================================
// 网络构建器集成测试：多算子网络
// ==============================================================================

DEBUG_TEST_F(integration_fixture, build_network_multiple_operators) {
    std::string json = R"({
        "name": "multi_op_net",
        "version": "1.0",
        "operators": [
            {"type": "conv2d", "name": "backbone_conv1", "params": {"in_channels": 3, "out_channels": 64, "kernel_size": 3}},
            {"type": "relu", "name": "backbone_relu1"},
            {"type": "dense", "name": "head_fc1", "params": {"in_features": 64, "out_features": 10}}
        ],
        "connections": [
            {"from": "input", "to": "backbone_conv1"},
            {"from": "backbone_conv1", "to": "backbone_relu1"},
            {"from": "backbone_relu1", "to": "head_fc1"},
            {"from": "head_fc1", "to": "output"}
        ],
        "loss": {"type": "cross_entropy"}
    })";

    auto result = builder::NetworkBuilder::from_json(json);
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_STREQ(result.value()->name().c_str(), "multi_op_net");
    DEBUG_EXPECT_EQ(result.value()->operator_count(), static_cast<size_t>(3));
}

// ==============================================================================
// 网络构建器集成测试：序列化
// ==============================================================================

DEBUG_TEST_F(integration_fixture, network_serialize_after_build) {
    std::string json = R"({
        "name": "serialize_test",
        "version": "1.0",
        "operators": [
            {"type": "conv2d", "name": "conv1"},
            {"type": "relu", "name": "relu1"}
        ],
        "loss": {"type": "mse"}
    })";

    auto result = builder::NetworkBuilder::from_json(json);
    DEBUG_EXPECT_TRUE(result.ok());

    auto serialize_result = result.value()->serialize();
    DEBUG_EXPECT_TRUE(serialize_result.ok());
    // 序列化结果应包含网络名称
    DEBUG_EXPECT_TRUE(serialize_result.value().find("serialize_test") != std::string::npos);
}

// ==============================================================================
// 算子注册表集成测试
// ==============================================================================

DEBUG_TEST_F(integration_fixture, operator_registry_register_and_create) {
    register_default_operators();

    auto result = registry::OperatorRegistry::create("conv2d");
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_STREQ(result.value()->type().c_str(), "conv2d");
}

DEBUG_TEST_F(integration_fixture, operator_registry_create_unregistered) {
    auto result = registry::OperatorRegistry::create("unknown_op");
    DEBUG_EXPECT_FALSE(result.ok());
}

DEBUG_TEST_F(integration_fixture, operator_registry_query_types) {
    register_default_operators();

    auto types = registry::OperatorRegistry::registered_types();
    DEBUG_EXPECT_EQ(types.size(), static_cast<size_t>(4));

    DEBUG_EXPECT_TRUE(std::find(types.begin(), types.end(), "conv2d") != types.end());
    DEBUG_EXPECT_TRUE(std::find(types.begin(), types.end(), "relu") != types.end());
    DEBUG_EXPECT_TRUE(std::find(types.begin(), types.end(), "dense") != types.end());
    DEBUG_EXPECT_TRUE(std::find(types.begin(), types.end(), "sigmoid") != types.end());
}

DEBUG_TEST_F(integration_fixture, operator_registry_is_registered) {
    DEBUG_EXPECT_FALSE(registry::OperatorRegistry::is_registered("conv2d"));

    registry::OperatorRegistry::register_operator("conv2d",
        []() { return std::make_unique<MockConv2dOperator>(); });

    DEBUG_EXPECT_TRUE(registry::OperatorRegistry::is_registered("conv2d"));
}

DEBUG_TEST_F(integration_fixture, operator_registry_duplicate_register) {
    auto r1 = registry::OperatorRegistry::register_operator("conv2d",
        []() { return std::make_unique<MockConv2dOperator>(); });
    DEBUG_EXPECT_TRUE(r1.ok());

    auto r2 = registry::OperatorRegistry::register_operator("conv2d",
        []() { return std::make_unique<MockConv2dOperator>(); });
    DEBUG_EXPECT_FALSE(r2.ok());
}

DEBUG_TEST_F(integration_fixture, operator_registry_created_instance_independent) {
    registry::OperatorRegistry::register_operator("relu",
        []() { return std::make_unique<MockReluOperator>(); });

    auto r1 = registry::OperatorRegistry::create("relu");
    auto r2 = registry::OperatorRegistry::create("relu");
    DEBUG_EXPECT_TRUE(r1.ok());
    DEBUG_EXPECT_TRUE(r2.ok());
    // 每次创建都是独立实例
    DEBUG_EXPECT_TRUE(r1.value().get() != r2.value().get());
    // 但类型相同
    DEBUG_EXPECT_STREQ(r1.value()->type().c_str(), "relu");
    DEBUG_EXPECT_STREQ(r2.value()->type().c_str(), "relu");
}

// ==============================================================================
// 损失函数注册表集成测试
// ==============================================================================

DEBUG_TEST_F(integration_fixture, loss_registry_register_and_create) {
    register_default_losses();

    auto result = registry::LossRegistry::create("mse");
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_STREQ(result.value()->type().c_str(), "mse");
}

DEBUG_TEST_F(integration_fixture, loss_registry_create_unregistered) {
    auto result = registry::LossRegistry::create("unknown_loss");
    DEBUG_EXPECT_FALSE(result.ok());
}

DEBUG_TEST_F(integration_fixture, loss_registry_query_types) {
    register_default_losses();

    auto types = registry::LossRegistry::registered_types();
    DEBUG_EXPECT_EQ(types.size(), static_cast<size_t>(2));

    DEBUG_EXPECT_TRUE(std::find(types.begin(), types.end(), "mse") != types.end());
    DEBUG_EXPECT_TRUE(std::find(types.begin(), types.end(), "cross_entropy") != types.end());
}

DEBUG_TEST_F(integration_fixture, loss_registry_is_registered) {
    DEBUG_EXPECT_FALSE(registry::LossRegistry::is_registered("mse"));

    registry::LossRegistry::register_loss("mse",
        []() { return std::make_unique<MockMSELoss>(); });

    DEBUG_EXPECT_TRUE(registry::LossRegistry::is_registered("mse"));
}

DEBUG_TEST_F(integration_fixture, loss_registry_can_compute_after_create) {
    registry::LossRegistry::register_loss("mse",
        []() { return std::make_unique<MockMSELoss>(); });

    auto result = registry::LossRegistry::create("mse");
    DEBUG_EXPECT_TRUE(result.ok());

    Tensor pred, target;
    auto compute_result = result.value()->compute(pred, target);
    DEBUG_EXPECT_TRUE(compute_result.ok());
    DEBUG_EXPECT_FLOAT_EQ(compute_result.value(), 0.5f, 1e-6);
}

// ==============================================================================
// 端到端集成测试：配置解析 + 注册表联合验证
// ==============================================================================

DEBUG_TEST_F(integration_fixture, e2e_parse_config_then_verify_registries) {
    // 步骤1：解析 JSON 配置
    std::string json = R"({
        "name": "e2e_test",
        "version": "1.0",
        "operators": [
            {"type": "conv2d", "name": "conv1"},
            {"type": "relu", "name": "relu1"},
            {"type": "dense", "name": "fc1"}
        ],
        "connections": [
            {"from": "input", "to": "conv1"},
            {"from": "conv1", "to": "relu1"},
            {"from": "relu1", "to": "fc1"},
            {"from": "fc1", "to": "output"}
        ],
        "loss": {"type": "cross_entropy"}
    })";

    auto parse_result = ConfigParser::parse_json(json);
    DEBUG_EXPECT_TRUE(parse_result.ok());

    // 步骤2：验证配置
    auto& config = parse_result.value();
    auto validate_result = ConfigParser::validate(config);
    DEBUG_EXPECT_TRUE(validate_result.ok());

    // 步骤3：注册所有需要的算子和损失函数类型
    register_default_operators();
    register_default_losses();

    // 步骤4：验证配置中引用的每种算子类型都在注册表中
    for (const auto& op_config : config.operators) {
        DEBUG_EXPECT_TRUE(registry::OperatorRegistry::is_registered(op_config.type));
    }

    // 步骤5：验证配置中引用的损失函数类型在注册表中
    if (!config.loss.type.empty()) {
        DEBUG_EXPECT_TRUE(registry::LossRegistry::is_registered(config.loss.type));
    }

    // 步骤6：从注册表创建所有算子实例
    for (const auto& op_config : config.operators) {
        auto op = registry::OperatorRegistry::create(op_config.type);
        DEBUG_EXPECT_TRUE(op.ok());
        DEBUG_EXPECT_STREQ(op.value()->type().c_str(), op_config.type.c_str());
    }

    // 步骤7：从注册表创建损失函数实例
    auto loss = registry::LossRegistry::create(config.loss.type);
    DEBUG_EXPECT_TRUE(loss.ok());
    DEBUG_EXPECT_STREQ(loss.value()->type().c_str(), config.loss.type.c_str());
}

DEBUG_TEST_F(integration_fixture, e2e_full_pipeline_network_builder_to_registries) {
    // 端到端：NetworkBuilder 构建网络 → 解析同配置 → 注册表验证
    std::string json = R"({
        "name": "pipeline_test",
        "version": "2.0",
        "operators": [
            {"type": "conv2d", "name": "conv1", "params": {"in_channels": 3, "out_channels": 32}},
            {"type": "relu", "name": "relu1"},
            {"type": "dense", "name": "fc1", "params": {"in_features": 32, "out_features": 10}}
        ],
        "connections": [
            {"from": "input", "to": "conv1"},
            {"from": "conv1", "to": "relu1"},
            {"from": "relu1", "to": "fc1"}
        ],
        "loss": {"type": "cross_entropy"}
    })";

    // 构建网络
    auto build_result = builder::NetworkBuilder::from_json(json);
    DEBUG_EXPECT_TRUE(build_result.ok());
    DEBUG_EXPECT_STREQ(build_result.value()->name().c_str(), "pipeline_test");
    DEBUG_EXPECT_EQ(build_result.value()->operator_count(), static_cast<size_t>(3));

    // 用相同 JSON 验证配置解析
    auto parse_result = ConfigParser::parse_json(json);
    DEBUG_EXPECT_TRUE(parse_result.ok());

    // 注册算子和损失函数
    register_default_operators();
    register_default_losses();

    // 验证网络中每种类型都已注册
    auto& config = parse_result.value();
    for (const auto& op : config.operators) {
        auto created = registry::OperatorRegistry::create(op.type);
        DEBUG_EXPECT_TRUE(created.ok());
    }
    auto loss = registry::LossRegistry::create(config.loss.type);
    DEBUG_EXPECT_TRUE(loss.ok());
}

// ==============================================================================
// 配置解析器集成测试：复杂参数
// ==============================================================================

DEBUG_TEST_F(integration_fixture, config_parse_complex_params) {
    std::string json = R"({
        "name": "param_test",
        "version": "1.0",
        "operators": [
            {
                "type": "conv2d",
                "name": "conv1",
                "params": {
                    "in_channels": 3,
                    "out_channels": 64,
                    "kernel_size": 3,
                    "stride": 2,
                    "padding": 1,
                    "learning_rate": 0.001,
                    "use_bias": true
                }
            }
        ],
        "connections": [
            {"from": "input", "to": "conv1"}
        ],
        "loss": {
            "type": "mse",
            "params": {"reduction": "mean"}
        }
    })";

    auto result = ConfigParser::parse_json(json);
    DEBUG_EXPECT_TRUE(result.ok());

    auto& config = result.value();
    // 验证混合参数类型被正确解析
    DEBUG_EXPECT_EQ(config.operators[0].params.size(), static_cast<size_t>(7));
}

// ==============================================================================
// 错误传播集成测试
// ==============================================================================

DEBUG_TEST_F(integration_fixture, error_propagation_parse_to_build) {
    // 解析失败时，NetworkBuilder 也应失败
    auto result = builder::NetworkBuilder::from_json("{{invalid}}");
    DEBUG_EXPECT_FALSE(result.ok());
}

DEBUG_TEST_F(integration_fixture, error_propagation_registry_unregistered) {
    // 未注册的类型创建应失败
    auto result = registry::OperatorRegistry::create("nonexistent");
    DEBUG_EXPECT_FALSE(result.ok());

    auto loss_result = registry::LossRegistry::create("nonexistent");
    DEBUG_EXPECT_FALSE(loss_result.ok());
}

// ==============================================================================
// 基础网络直接测试
// ==============================================================================

DEBUG_TEST_F(integration_fixture, basic_network_direct_construction) {
    BasicNetwork net("direct_test", "1.0");
    DEBUG_EXPECT_STREQ(net.name().c_str(), "direct_test");
    DEBUG_EXPECT_STREQ(net.version().c_str(), "1.0");
    DEBUG_EXPECT_EQ(net.operator_count(), static_cast<size_t>(0));
}

DEBUG_TEST_F(integration_fixture, basic_network_add_operators) {
    BasicNetwork net("multi_test", "1.0");

    OperatorConfig op1;
    op1.type = "conv2d";
    op1.name = "conv1";
    auto r1 = net.add_operator(op1);
    DEBUG_EXPECT_TRUE(r1.ok());

    OperatorConfig op2;
    op2.type = "relu";
    op2.name = "relu1";
    auto r2 = net.add_operator(op2);
    DEBUG_EXPECT_TRUE(r2.ok());

    DEBUG_EXPECT_EQ(net.operator_count(), static_cast<size_t>(2));
}

DEBUG_TEST_F(integration_fixture, basic_network_set_loss) {
    BasicNetwork net("loss_test", "1.0");

    LossConfig loss;
    loss.type = "mse";
    auto r = net.set_loss(loss);
    DEBUG_EXPECT_TRUE(r.ok());
}

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
