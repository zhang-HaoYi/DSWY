// test_operators.cpp - 基础算子单元测试
// 验证 Conv2dOperator、DenseOperator、ActivationOperator 的创建和注册
//
// 测试内容：
// - 通过 OperatorRegistry 创建各算子并验证类型
// - 验证算子的基本接口（serialize/deserialize/param_count）
// - 验证激活函数类型区分（ReLU vs Sigmoid）

#include "debug/test.hpp"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/activation_operator.h"
#include "AI/neural_network/core/tensor.h"

using namespace AI::neural_network;

// ==============================================================================
// 测试夹具
// ==============================================================================

class operators_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// ==============================================================================
// Conv2dOperator 测试
// ==============================================================================

DEBUG_TEST_F(operators_fixture, conv2d_creation) {
    // 注册 Conv2d 算子
    registry::OperatorRegistry::register_operator("conv2d",
        []() { return std::make_unique<operators::Conv2dOperator>(); });

    auto result = registry::OperatorRegistry::create("conv2d");
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_TRUE(result.value() != nullptr);
    DEBUG_EXPECT_STREQ(result.value()->type().c_str(), "conv2d");
}

DEBUG_TEST_F(operators_fixture, conv2d_param_count) {
    // 有状态算子应内建 weight/bias 两个参数
    operators::Conv2dOperator op(3, 8, 3, 1, 1);
    DEBUG_EXPECT_TRUE(op.param_count() > 0);
    DEBUG_EXPECT_EQ(op.param_count(), static_cast<size_t>(2));
}

DEBUG_TEST_F(operators_fixture, conv2d_serialize) {
    operators::Conv2dOperator op;
    auto result = op.serialize();
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_STREQ(result.value().c_str(), "{}");
}

DEBUG_TEST_F(operators_fixture, conv2d_deserialize) {
    operators::Conv2dOperator op;
    auto result = op.deserialize("{}");
    DEBUG_EXPECT_TRUE(result.ok());
}

// ==============================================================================
// DenseOperator 测试
// ==============================================================================

DEBUG_TEST_F(operators_fixture, dense_creation) {
    registry::OperatorRegistry::register_operator("dense",
        []() { return std::make_unique<operators::DenseOperator>(); });

    auto result = registry::OperatorRegistry::create("dense");
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_TRUE(result.value() != nullptr);
    DEBUG_EXPECT_STREQ(result.value()->type().c_str(), "dense");
}

DEBUG_TEST_F(operators_fixture, dense_param_count) {
    // 有状态算子应内建 weight/bias 两个参数
    operators::DenseOperator op(4, 8);
    DEBUG_EXPECT_TRUE(op.param_count() > 0);
    DEBUG_EXPECT_EQ(op.param_count(), static_cast<size_t>(2));
}

DEBUG_TEST_F(operators_fixture, dense_serialize) {
    operators::DenseOperator op;
    auto result = op.serialize();
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_STREQ(result.value().c_str(), "{}");
}

// ==============================================================================
// ActivationOperator 测试（ReLU）
// ==============================================================================

DEBUG_TEST_F(operators_fixture, relu_creation) {
    registry::OperatorRegistry::register_operator("relu",
        []() { return std::make_unique<operators::ActivationOperator>(operators::ActivationType::RELU); });

    auto result = registry::OperatorRegistry::create("relu");
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_TRUE(result.value() != nullptr);
    DEBUG_EXPECT_STREQ(result.value()->type().c_str(), "activation");
}

DEBUG_TEST_F(operators_fixture, relu_activation_type) {
    operators::ActivationOperator op(operators::ActivationType::RELU);
    DEBUG_EXPECT_TRUE(op.activation_type() == operators::ActivationType::RELU);
    DEBUG_EXPECT_STREQ(op.type().c_str(), "activation");
}

// ==============================================================================
// ActivationOperator 测试（Sigmoid）
// ==============================================================================

DEBUG_TEST_F(operators_fixture, sigmoid_creation) {
    registry::OperatorRegistry::register_operator("sigmoid",
        []() { return std::make_unique<operators::ActivationOperator>(operators::ActivationType::SIGMOID); });

    auto result = registry::OperatorRegistry::create("sigmoid");
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_TRUE(result.value() != nullptr);
    DEBUG_EXPECT_STREQ(result.value()->type().c_str(), "activation");
}

DEBUG_TEST_F(operators_fixture, sigmoid_activation_type) {
    operators::ActivationOperator op(operators::ActivationType::SIGMOID);
    DEBUG_EXPECT_TRUE(op.activation_type() == operators::ActivationType::SIGMOID);
}

// ==============================================================================
// OperatorRegistry 测试
// ==============================================================================

DEBUG_TEST_F(operators_fixture, registry_is_registered) {
    // 确保 conv2d 已注册（由上面的测试注册）
    DEBUG_EXPECT_TRUE(registry::OperatorRegistry::is_registered("conv2d"));
    DEBUG_EXPECT_TRUE(registry::OperatorRegistry::is_registered("dense"));
    DEBUG_EXPECT_TRUE(registry::OperatorRegistry::is_registered("relu"));
    DEBUG_EXPECT_TRUE(registry::OperatorRegistry::is_registered("sigmoid"));
}

DEBUG_TEST_F(operators_fixture, registry_registered_types) {
    auto types = registry::OperatorRegistry::registered_types();
    DEBUG_EXPECT_TRUE(types.size() >= 4);
}

DEBUG_TEST_F(operators_fixture, registry_create_unknown) {
    auto result = registry::OperatorRegistry::create("nonexistent_operator");
    DEBUG_EXPECT_TRUE(!result.ok());
}

// ==============================================================================
// Tensor 基本功能测试
// ==============================================================================

DEBUG_TEST_F(operators_fixture, tensor_default_constructor) {
    Tensor t;
    DEBUG_EXPECT_EQ(t.size(), static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(t.ndim(), static_cast<size_t>(0));
}

DEBUG_TEST_F(operators_fixture, tensor_shape_constructor) {
    Tensor t({2, 3, 4});
    DEBUG_EXPECT_EQ(t.ndim(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(t.size(), static_cast<size_t>(24));
    DEBUG_EXPECT_EQ(t.dim(0), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(t.dim(1), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(t.dim(2), static_cast<size_t>(4));
}

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
