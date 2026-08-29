// test_core_interfaces.cpp - 核心接口单元测试
// 验证 OperatorBase、LossBase、Network、Config 等接口定义的正确性
//
// 测试内容：
// - OperatorConfig / LossConfig / NetworkConfig 结构创建与字段访问
// - MockOperator / MockLoss 模拟实现验证接口契约
// - OperatorFactory / LossFactory 工厂类型可用性
// - ModelVersion 结构体字段访问

#include "debug/test.hpp"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/loss.h"
#include "AI/neural_network/core/network.h"
#include "AI/neural_network/core/config.h"

#include <string>
#include <memory>
#include <map>
#include <any>

using namespace AI::neural_network;

// ==============================================================================
// 测试用 Mock 实现
// ==============================================================================

// 用于测试的 Tensor 占位类型（真正的 Tensor 实现在后续任务中定义）
// 这里仅提供接口测试所需的最小类型
namespace AI::neural_network {

class Tensor {
public:
    Tensor() = default;
    explicit Tensor(int /*unused*/) {}
};

} // namespace AI::neural_network

// Mock 算子：验证 OperatorBase 接口契约
class MockOperator : public OperatorBase {
public:
    mylib::result<Tensor> forward(const Tensor& input, const OperatorConfig& /*config*/) override {
        return mylib::result<Tensor>::success(input);
    }

    mylib::result<Tensor> backward(const Tensor& grad, const OperatorConfig& /*config*/) override {
        return mylib::result<Tensor>::success(grad);
    }

    std::string type() const override { return "mock"; }
    size_t param_count() const override { return 0; }
    mylib::result<std::string> serialize() const override {
        return mylib::result<std::string>::success("{}");
    }
    mylib::result<void> deserialize(const std::string& /*data*/) override {
        return mylib::result<void>::success();
    }
};

// Mock 损失函数：验证 LossBase 接口契约
class MockLoss : public LossBase {
public:
    mylib::result<float> compute(const Tensor& /*pred*/, const Tensor& /*target*/) override {
        return mylib::result<float>::success(0.0f);
    }

    mylib::result<Tensor> gradient(const Tensor& /*pred*/, const Tensor& /*target*/) override {
        return mylib::result<Tensor>::success(Tensor());
    }

    std::string type() const override { return "mock_loss"; }
    mylib::result<std::string> serialize_config() const override {
        return mylib::result<std::string>::success("{}");
    }
};

// ==============================================================================
// 测试夹具
// ==============================================================================

class core_interfaces_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// ==============================================================================
// OperatorConfig 测试
// ==============================================================================

DEBUG_TEST_F(core_interfaces_fixture, operator_config_creation) {
    OperatorConfig config;
    config.type = "conv2d";
    config.name = "layer1";
    config.params["in_channels"] = 3;
    config.params["out_channels"] = 64;

    DEBUG_EXPECT_STREQ(config.type.c_str(), "conv2d");
    DEBUG_EXPECT_STREQ(config.name.c_str(), "layer1");
    DEBUG_EXPECT_TRUE(config.params.size() == 2);
}

DEBUG_TEST_F(core_interfaces_fixture, operator_config_default) {
    OperatorConfig config;
    DEBUG_EXPECT_TRUE(config.type.empty());
    DEBUG_EXPECT_TRUE(config.name.empty());
    DEBUG_EXPECT_TRUE(config.params.empty());
}

// ==============================================================================
// LossConfig 测试
// ==============================================================================

DEBUG_TEST_F(core_interfaces_fixture, loss_config_creation) {
    LossConfig config;
    config.type = "mse";
    config.params["reduction"] = std::string("mean");

    DEBUG_EXPECT_STREQ(config.type.c_str(), "mse");
    DEBUG_EXPECT_TRUE(config.params.size() == 1);
}

DEBUG_TEST_F(core_interfaces_fixture, loss_config_default) {
    LossConfig config;
    DEBUG_EXPECT_TRUE(config.type.empty());
    DEBUG_EXPECT_TRUE(config.params.empty());
}

// ==============================================================================
// MockOperator 接口契约测试
// ==============================================================================

DEBUG_TEST_F(core_interfaces_fixture, mock_operator_type) {
    MockOperator op;
    DEBUG_EXPECT_STREQ(op.type().c_str(), "mock");
}

DEBUG_TEST_F(core_interfaces_fixture, mock_operator_param_count) {
    MockOperator op;
    DEBUG_EXPECT_EQ(op.param_count(), static_cast<size_t>(0));
}

DEBUG_TEST_F(core_interfaces_fixture, mock_operator_serialize) {
    MockOperator op;
    auto result = op.serialize();
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_STREQ(result.value().c_str(), "{}");
}

DEBUG_TEST_F(core_interfaces_fixture, mock_operator_deserialize) {
    MockOperator op;
    auto result = op.deserialize("{}");
    DEBUG_EXPECT_TRUE(result.ok());
}

DEBUG_TEST_F(core_interfaces_fixture, mock_operator_forward) {
    MockOperator op;
    Tensor input(42);
    OperatorConfig config;
    config.type = "mock";

    auto result = op.forward(input, config);
    DEBUG_EXPECT_TRUE(result.ok());
}

DEBUG_TEST_F(core_interfaces_fixture, mock_operator_backward) {
    MockOperator op;
    Tensor grad(1);
    OperatorConfig config;
    config.type = "mock";

    auto result = op.backward(grad, config);
    DEBUG_EXPECT_TRUE(result.ok());
}

// ==============================================================================
// MockLoss 接口契约测试
// ==============================================================================

DEBUG_TEST_F(core_interfaces_fixture, mock_loss_type) {
    MockLoss loss;
    DEBUG_EXPECT_STREQ(loss.type().c_str(), "mock_loss");
}

DEBUG_TEST_F(core_interfaces_fixture, mock_loss_compute) {
    MockLoss loss;
    Tensor pred, target;

    auto result = loss.compute(pred, target);
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_FLOAT_EQ(result.value(), 0.0f, 1e-6);
}

DEBUG_TEST_F(core_interfaces_fixture, mock_loss_gradient) {
    MockLoss loss;
    Tensor pred, target;

    auto result = loss.gradient(pred, target);
    DEBUG_EXPECT_TRUE(result.ok());
}

DEBUG_TEST_F(core_interfaces_fixture, mock_loss_serialize_config) {
    MockLoss loss;
    auto result = loss.serialize_config();
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_STREQ(result.value().c_str(), "{}");
}

// ==============================================================================
// OperatorFactory / LossFactory 工厂类型测试
// ==============================================================================

DEBUG_TEST_F(core_interfaces_fixture, operator_factory) {
    OperatorFactory factory = []() -> std::unique_ptr<OperatorBase> {
        return std::make_unique<MockOperator>();
    };

    auto op = factory();
    DEBUG_EXPECT_TRUE(op != nullptr);
    DEBUG_EXPECT_STREQ(op->type().c_str(), "mock");
}

DEBUG_TEST_F(core_interfaces_fixture, loss_factory) {
    LossFactory factory = []() -> std::unique_ptr<LossBase> {
        return std::make_unique<MockLoss>();
    };

    auto loss = factory();
    DEBUG_EXPECT_TRUE(loss != nullptr);
    DEBUG_EXPECT_STREQ(loss->type().c_str(), "mock_loss");
}

// ==============================================================================
// NetworkConfig 结构测试
// ==============================================================================

DEBUG_TEST_F(core_interfaces_fixture, network_config_creation) {
    NetworkConfig config;
    config.name = "test_network";
    config.version = "1.0.0";

    // 添加算子
    OperatorConfig op1;
    op1.type = "dense";
    op1.name = "fc1";
    config.operators.push_back(op1);

    OperatorConfig op2;
    op2.type = "dense";
    op2.name = "fc2";
    config.operators.push_back(op2);

    // 添加连接
    Connection conn;
    conn.from = "fc1";
    conn.to = "fc2";
    config.connections.push_back(conn);

    // 设置损失函数
    config.loss.type = "mse";

    DEBUG_EXPECT_STREQ(config.name.c_str(), "test_network");
    DEBUG_EXPECT_STREQ(config.version.c_str(), "1.0.0");
    DEBUG_EXPECT_EQ(config.operators.size(), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(config.connections.size(), static_cast<size_t>(1));
    DEBUG_EXPECT_STREQ(config.loss.type.c_str(), "mse");
}

DEBUG_TEST_F(core_interfaces_fixture, connection_fields) {
    Connection conn;
    conn.from = "source_node";
    conn.to = "target_node";

    DEBUG_EXPECT_STREQ(conn.from.c_str(), "source_node");
    DEBUG_EXPECT_STREQ(conn.to.c_str(), "target_node");
}

// ==============================================================================
// ModelVersion 结构测试
// ==============================================================================

DEBUG_TEST_F(core_interfaces_fixture, model_version_creation) {
    ModelVersion ver;
    ver.major = 1;
    ver.minor = 2;
    ver.patch = 3;

    DEBUG_EXPECT_EQ(ver.major, 1);
    DEBUG_EXPECT_EQ(ver.minor, 2);
    DEBUG_EXPECT_EQ(ver.patch, 3);
}

// ==============================================================================
// Result 类型集成测试
// ==============================================================================

DEBUG_TEST_F(core_interfaces_fixture, result_success_void) {
    auto result = mylib::result<void>::success();
    DEBUG_EXPECT_TRUE(result.ok());
}

DEBUG_TEST_F(core_interfaces_fixture, result_failure) {
    auto result = mylib::result<int>::failure(
        mylib::error_code::invalid_argument, "test error");
    DEBUG_EXPECT_TRUE(!result.ok());
    DEBUG_EXPECT_STREQ(result.error_string().c_str(), "test error");
}

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
