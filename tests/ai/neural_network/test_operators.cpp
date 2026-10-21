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
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/activation_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/pooling_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/runtime/tensor_router.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include <cmath>

using namespace AI::neural_network;

// ==============================================================================
// 测试夹具
// ==============================================================================

class operators_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        // 内置算子注册收敛为显式惰性注册（builtin_registry，幂等）——
        // 本文件旧依赖「静态 registrar 自动注册」的 upsample/c2f/batch_norm/silu
        // 在该收敛后失联（目标自 2026-10-10 RHI 注册宏起不可链接故未暴露）；
        // 与 R3「ensure_built_in_registered 3 处」同款测试侧修复
        ensure_built_in_registered();
    }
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
// MaxPoolOperator 测试
// ==============================================================================

DEBUG_TEST_F(operators_fixture, max_pool_creation) {
    registry::OperatorRegistry::register_operator("max_pool2d",
        []() { return std::make_unique<operators::MaxPoolOperator>(); });

    auto result = registry::OperatorRegistry::create("max_pool2d");
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_TRUE(result.value() != nullptr);
    DEBUG_EXPECT_STREQ(result.value()->type().c_str(), "max_pool2d");
}

DEBUG_TEST_F(operators_fixture, max_pool_no_params) {
    operators::MaxPoolOperator op;
    DEBUG_EXPECT_EQ(op.param_count(), static_cast<size_t>(0));
    DEBUG_EXPECT_TRUE(op.parameters().empty());
}

DEBUG_TEST_F(operators_fixture, max_pool_config) {
    operators::MaxPoolOperator op(3, 2, 1);
    DEBUG_EXPECT_EQ(op.kernel_size(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(op.stride(), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(op.padding(), static_cast<size_t>(1));
}

DEBUG_TEST_F(operators_fixture, max_pool_forward_shape) {
    operators::MaxPoolOperator op(2, 2, 0);
    Tensor input({1, 4, 4});
    // 填充测试数据
    for (size_t i = 0; i < 16; ++i) {
        input.data()[i] = static_cast<float>(i);
    }
    auto result = op.forward(input);
    DEBUG_EXPECT_TRUE(result.ok());
    Tensor& out = result.value();
    DEBUG_EXPECT_EQ(out.ndim(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(out.dim(0), static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(out.dim(1), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(out.dim(2), static_cast<size_t>(2));
    // 验证 max pooling 值：每个 2x2 窗口取最大值
    DEBUG_EXPECT_TRUE(out.data()[0] == 5.0f);   // max(0,1,4,5) = 5
    DEBUG_EXPECT_TRUE(out.data()[1] == 7.0f);   // max(2,3,6,7) = 7
    DEBUG_EXPECT_TRUE(out.data()[2] == 13.0f);  // max(8,9,12,13) = 13
    DEBUG_EXPECT_TRUE(out.data()[3] == 15.0f);  // max(10,11,14,15) = 15
}

DEBUG_TEST_F(operators_fixture, max_pool_backward) {
    operators::MaxPoolOperator op(2, 2, 0);
    Tensor input({1, 4, 4});
    for (size_t i = 0; i < 16; ++i) {
        input.data()[i] = static_cast<float>(i);
    }
    auto fwd = op.forward(input);
    DEBUG_EXPECT_TRUE(fwd.ok());

    Tensor grad_output({1, 2, 2});
    grad_output.data()[0] = 1.0f;
    grad_output.data()[1] = 2.0f;
    grad_output.data()[2] = 3.0f;
    grad_output.data()[3] = 4.0f;

    auto bwd = op.backward(grad_output);
    DEBUG_EXPECT_TRUE(bwd.ok());
    Tensor& grad_input = bwd.value();
    DEBUG_EXPECT_EQ(grad_input.ndim(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(grad_input.dim(0), static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(grad_input.dim(1), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(grad_input.dim(2), static_cast<size_t>(4));
    // 梯度应回传到最大值所在位置
    DEBUG_EXPECT_TRUE(grad_input.data()[5] == 1.0f);   // max of (0,1,4,5) is at index 5
    DEBUG_EXPECT_TRUE(grad_input.data()[7] == 2.0f);   // max of (2,3,6,7) is at index 7
    DEBUG_EXPECT_TRUE(grad_input.data()[13] == 3.0f);  // max of (8,9,12,13) is at index 13
    DEBUG_EXPECT_TRUE(grad_input.data()[15] == 4.0f);  // max of (10,11,14,15) is at index 15
}

DEBUG_TEST_F(operators_fixture, max_pool_serialize) {
    operators::MaxPoolOperator op(3, 1, 1);
    auto result = op.serialize();
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_TRUE(result.value().find("kernel_size") != std::string::npos);
}

// ==============================================================================
// AvgPoolOperator 测试
// ==============================================================================

DEBUG_TEST_F(operators_fixture, avg_pool_creation) {
    registry::OperatorRegistry::register_operator("avg_pool2d",
        []() { return std::make_unique<operators::AvgPoolOperator>(); });

    auto result = registry::OperatorRegistry::create("avg_pool2d");
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_TRUE(result.value() != nullptr);
    DEBUG_EXPECT_STREQ(result.value()->type().c_str(), "avg_pool2d");
}

DEBUG_TEST_F(operators_fixture, avg_pool_no_params) {
    operators::AvgPoolOperator op;
    DEBUG_EXPECT_EQ(op.param_count(), static_cast<size_t>(0));
    DEBUG_EXPECT_TRUE(op.parameters().empty());
}

DEBUG_TEST_F(operators_fixture, avg_pool_config) {
    operators::AvgPoolOperator op(3, 2, 1);
    DEBUG_EXPECT_EQ(op.kernel_size(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(op.stride(), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(op.padding(), static_cast<size_t>(1));
}

DEBUG_TEST_F(operators_fixture, avg_pool_forward_shape) {
    operators::AvgPoolOperator op(2, 2, 0);
    Tensor input({1, 4, 4});
    for (size_t i = 0; i < 16; ++i) {
        input.data()[i] = static_cast<float>(i);
    }
    auto result = op.forward(input);
    DEBUG_EXPECT_TRUE(result.ok());
    Tensor& out = result.value();
    DEBUG_EXPECT_EQ(out.ndim(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(out.dim(0), static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(out.dim(1), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(out.dim(2), static_cast<size_t>(2));
    // 验证 avg pooling 值
    DEBUG_EXPECT_TRUE(out.data()[0] == 2.5f);   // avg(0,1,4,5) = 2.5
    DEBUG_EXPECT_TRUE(out.data()[1] == 4.5f);   // avg(2,3,6,7) = 4.5
    DEBUG_EXPECT_TRUE(out.data()[2] == 10.5f);  // avg(8,9,12,13) = 10.5
    DEBUG_EXPECT_TRUE(out.data()[3] == 12.5f);  // avg(10,11,14,15) = 12.5
}

DEBUG_TEST_F(operators_fixture, avg_pool_backward) {
    operators::AvgPoolOperator op(2, 2, 0);
    Tensor input({1, 4, 4});
    for (size_t i = 0; i < 16; ++i) {
        input.data()[i] = static_cast<float>(i);
    }
    auto fwd = op.forward(input);
    DEBUG_EXPECT_TRUE(fwd.ok());

    Tensor grad_output({1, 2, 2});
    grad_output.data()[0] = 4.0f;
    grad_output.data()[1] = 0.0f;
    grad_output.data()[2] = 0.0f;
    grad_output.data()[3] = 0.0f;

    auto bwd = op.backward(grad_output);
    DEBUG_EXPECT_TRUE(bwd.ok());
    Tensor& grad_input = bwd.value();
    DEBUG_EXPECT_EQ(grad_input.ndim(), static_cast<size_t>(3));
    // 梯度应均匀分回窗口内的每个位置
    // grad_output[0] = 4.0 应分到 (0,1,4,5) 四个位置各 1.0
    DEBUG_EXPECT_TRUE(grad_input.data()[0] == 1.0f);
    DEBUG_EXPECT_TRUE(grad_input.data()[1] == 1.0f);
    DEBUG_EXPECT_TRUE(grad_input.data()[4] == 1.0f);
    DEBUG_EXPECT_TRUE(grad_input.data()[5] == 1.0f);
}

DEBUG_TEST_F(operators_fixture, avg_pool_serialize) {
    operators::AvgPoolOperator op(3, 1, 1);
    auto result = op.serialize();
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_TRUE(result.value().find("kernel_size") != std::string::npos);
}

DEBUG_TEST_F(operators_fixture, avg_pool_deserialize) {
    operators::AvgPoolOperator op;
    auto ser_result = op.serialize();
    DEBUG_EXPECT_TRUE(ser_result.ok());
    operators::AvgPoolOperator op2;
    auto deser_result = op2.deserialize(ser_result.value());
    DEBUG_EXPECT_TRUE(deser_result.ok());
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
// SiluOperator 测试
// ==============================================================================

DEBUG_TEST_F(operators_fixture, silu_forward_backward) {
    operators::SiluOperator op;

    // 构造输入 x = [-2, -1, 0, 1, 2]
    Tensor input({5});
    input.data()[0] = -2.0f;
    input.data()[1] = -1.0f;
    input.data()[2] =  0.0f;
    input.data()[3] =  1.0f;
    input.data()[4] =  2.0f;

    // 前向传播
    auto fwd_result = op.forward(input);
    DEBUG_EXPECT_TRUE(fwd_result.ok());
    Tensor& out = fwd_result.value();

    // 验证 forward 值：y = x * sigmoid(x)
    for (size_t i = 0; i < 5; ++i) {
        float x = input.data()[i];
        float sig = 1.0f / (1.0f + std::exp(-x));
        float expected = x * sig;
        DEBUG_EXPECT_FLOAT_EQ(out.data()[i], expected, 1e-5f);
    }

    // 反向传播：grad_output 全 1
    Tensor grad_output({5});
    for (size_t i = 0; i < 5; ++i) {
        grad_output.data()[i] = 1.0f;
    }
    auto bwd_result = op.backward(grad_output);
    DEBUG_EXPECT_TRUE(bwd_result.ok());
    Tensor& dx = bwd_result.value();

    // 验证 backward 梯度：dx = dy * (sig + y * (1 - sig))
    for (size_t i = 0; i < 5; ++i) {
        float x = input.data()[i];
        float sig = 1.0f / (1.0f + std::exp(-x));
        float y = x * sig;
        float expected_dx = sig + y * (1.0f - sig);
        DEBUG_EXPECT_FLOAT_EQ(dx.data()[i], expected_dx, 1e-5f);
    }
}

DEBUG_TEST_F(operators_fixture, silu_type_and_param_count) {
    operators::SiluOperator op;
    DEBUG_EXPECT_STREQ(op.type().c_str(), "silu");
    DEBUG_EXPECT_EQ(op.param_count(), static_cast<size_t>(0));
    DEBUG_EXPECT_TRUE(op.parameters().empty());
}

DEBUG_TEST_F(operators_fixture, silu_serialize_deserialize) {
    operators::SiluOperator op;

    // 序列化
    auto ser_result = op.serialize();
    DEBUG_EXPECT_TRUE(ser_result.ok());
    DEBUG_EXPECT_STREQ(ser_result.value().c_str(), "{}");

    // 反序列化
    auto deser_result = op.deserialize(ser_result.value());
    DEBUG_EXPECT_TRUE(deser_result.ok());

    // 反序列化后功能不变
    operators::SiluOperator op2;
    auto deser_result2 = op2.deserialize(ser_result.value());
    DEBUG_EXPECT_TRUE(deser_result2.ok());
    DEBUG_EXPECT_STREQ(op2.type().c_str(), "silu");
}

// ==============================================================================
// ConcatOperator 测试
// ==============================================================================

DEBUG_TEST_F(operators_fixture, concat_forward_along_channel) {
    // 两个 [1,2,3] 沿 dim=0 拼接 → [2,2,3]
    operators::ConcatOperator op(0);

    Tensor a({1, 2, 3});
    Tensor b({1, 2, 3});
    // a: [[1,2,3],[4,5,6]]
    a.data()[0] = 1.0f; a.data()[1] = 2.0f; a.data()[2] = 3.0f;
    a.data()[3] = 4.0f; a.data()[4] = 5.0f; a.data()[5] = 6.0f;
    // b: [[7,8,9],[10,11,12]]
    b.data()[0] = 7.0f;  b.data()[1] = 8.0f;  b.data()[2] = 9.0f;
    b.data()[3] = 10.0f; b.data()[4] = 11.0f; b.data()[5] = 12.0f;

    std::vector<Tensor> inputs = {a, b};
    auto result = op.forward_multi(inputs);
    DEBUG_EXPECT_TRUE(result.ok());

    Tensor& out = result.value();
    // 输出形状 [2,2,3]
    DEBUG_EXPECT_EQ(out.ndim(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(out.dim(0), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(out.dim(1), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(out.dim(2), static_cast<size_t>(3));

    // 验证拼接后的数据
    DEBUG_EXPECT_TRUE(out.data()[0] == 1.0f);
    DEBUG_EXPECT_TRUE(out.data()[1] == 2.0f);
    DEBUG_EXPECT_TRUE(out.data()[2] == 3.0f);
    DEBUG_EXPECT_TRUE(out.data()[3] == 4.0f);
    DEBUG_EXPECT_TRUE(out.data()[4] == 5.0f);
    DEBUG_EXPECT_TRUE(out.data()[5] == 6.0f);
    DEBUG_EXPECT_TRUE(out.data()[6] == 7.0f);
    DEBUG_EXPECT_TRUE(out.data()[7] == 8.0f);
    DEBUG_EXPECT_TRUE(out.data()[8] == 9.0f);
    DEBUG_EXPECT_TRUE(out.data()[9] == 10.0f);
    DEBUG_EXPECT_TRUE(out.data()[10] == 11.0f);
    DEBUG_EXPECT_TRUE(out.data()[11] == 12.0f);
}

DEBUG_TEST_F(operators_fixture, concat_backward_split) {
    // 12 个 1.0 梯度 split 后每个 6 个 1.0
    operators::ConcatOperator op(0);

    Tensor a({1, 2, 3});
    Tensor b({1, 2, 3});
    a.data()[0] = 1.0f; a.data()[1] = 2.0f; a.data()[2] = 3.0f;
    a.data()[3] = 4.0f; a.data()[4] = 5.0f; a.data()[5] = 6.0f;
    b.data()[0] = 7.0f; b.data()[1] = 8.0f; b.data()[2] = 9.0f;
    b.data()[3] = 10.0f; b.data()[4] = 11.0f; b.data()[5] = 12.0f;

    std::vector<Tensor> inputs = {a, b};
    auto fwd = op.forward_multi(inputs);
    DEBUG_EXPECT_TRUE(fwd.ok());

    // 梯度：12 个 1.0
    Tensor grad_output({2, 2, 3});
    for (size_t i = 0; i < 12; ++i) {
        grad_output.data()[i] = 1.0f;
    }

    auto bwd = op.backward_multi(grad_output);
    DEBUG_EXPECT_TRUE(bwd.ok());

    auto& grads = bwd.value();
    DEBUG_EXPECT_EQ(grads.size(), static_cast<size_t>(2));

    // 第一个梯度 [1,2,3]
    DEBUG_EXPECT_EQ(grads[0].dim(0), static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(grads[0].dim(1), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(grads[0].dim(2), static_cast<size_t>(3));
    for (size_t i = 0; i < 6; ++i) {
        DEBUG_EXPECT_TRUE(grads[0].data()[i] == 1.0f);
    }

    // 第二个梯度 [1,2,3]
    DEBUG_EXPECT_EQ(grads[1].dim(0), static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(grads[1].dim(1), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(grads[1].dim(2), static_cast<size_t>(3));
    for (size_t i = 0; i < 6; ++i) {
        DEBUG_EXPECT_TRUE(grads[1].data()[i] == 1.0f);
    }
}

DEBUG_TEST_F(operators_fixture, concat_type_and_serialize) {
    operators::ConcatOperator op;
    // type() 返回 "concat"
    DEBUG_EXPECT_STREQ(op.type().c_str(), "concat");

    // 序列化包含 dim 信息
    auto ser = op.serialize();
    DEBUG_EXPECT_TRUE(ser.ok());
    DEBUG_EXPECT_TRUE(ser.value().find("\"dim\"") != std::string::npos);

    // 反序列化
    operators::ConcatOperator op2;
    auto deser = op2.deserialize(ser.value());
    DEBUG_EXPECT_TRUE(deser.ok());
    DEBUG_EXPECT_EQ(op2.dim(), 1);

    // 指定 dim=0 构造
    operators::ConcatOperator op3(0);
    auto ser3 = op3.serialize();
    DEBUG_EXPECT_TRUE(ser3.ok());
    operators::ConcatOperator op4;
    op4.deserialize(ser3.value());
    DEBUG_EXPECT_EQ(op4.dim(), 0);
}

// ==============================================================================
// UpsampleOperator 测试
// ==============================================================================

DEBUG_TEST_F(operators_fixture, NearestForward2x) {
    // 2x2 输入 [1, 2, 2] -> 4x4 输出 [1, 4, 4] nearest 上采样
    operators::UpsampleOperator op(2, "nearest");
    Tensor input({1, 2, 2});
    // 填充测试数据：
    // [[0, 1],
    //  [2, 3]]
    input.data()[0] = 0.0f;
    input.data()[1] = 1.0f;
    input.data()[2] = 2.0f;
    input.data()[3] = 3.0f;

    auto result = op.forward(input);
    DEBUG_EXPECT_TRUE(result.ok());
    Tensor& out = result.value();
    DEBUG_EXPECT_EQ(out.ndim(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(out.dim(0), static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(out.dim(1), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(out.dim(2), static_cast<size_t>(4));

    // nearest 2x 上采样后：
    // [[0, 0, 1, 1],
    //  [0, 0, 1, 1],
    //  [2, 2, 3, 3],
    //  [2, 2, 3, 3]]
    DEBUG_EXPECT_TRUE(out.data()[0]  == 0.0f);  // [0,0]
    DEBUG_EXPECT_TRUE(out.data()[1]  == 0.0f);  // [0,1]
    DEBUG_EXPECT_TRUE(out.data()[2]  == 1.0f);  // [0,2]
    DEBUG_EXPECT_TRUE(out.data()[3]  == 1.0f);  // [0,3]
    DEBUG_EXPECT_TRUE(out.data()[4]  == 0.0f);  // [1,0]
    DEBUG_EXPECT_TRUE(out.data()[5]  == 0.0f);  // [1,1]
    DEBUG_EXPECT_TRUE(out.data()[6]  == 1.0f);  // [1,2]
    DEBUG_EXPECT_TRUE(out.data()[7]  == 1.0f);  // [1,3]
    DEBUG_EXPECT_TRUE(out.data()[8]  == 2.0f);  // [2,0]
    DEBUG_EXPECT_TRUE(out.data()[9]  == 2.0f);  // [2,1]
    DEBUG_EXPECT_TRUE(out.data()[10] == 3.0f);  // [2,2]
    DEBUG_EXPECT_TRUE(out.data()[11] == 3.0f);  // [2,3]
    DEBUG_EXPECT_TRUE(out.data()[12] == 2.0f);  // [3,0]
    DEBUG_EXPECT_TRUE(out.data()[13] == 2.0f);  // [3,1]
    DEBUG_EXPECT_TRUE(out.data()[14] == 3.0f);  // [3,2]
    DEBUG_EXPECT_TRUE(out.data()[15] == 3.0f);  // [3,3]
}

DEBUG_TEST_F(operators_fixture, BackwardNearest) {
    // 4x4 梯度 [1, 4, 4] -> 2x2 还原 [1, 2, 2]，每个块求和
    operators::UpsampleOperator op(2, "nearest");

    // 先执行 forward 以缓存输入形状
    Tensor input({1, 2, 2});
    input.data()[0] = 0.0f;
    input.data()[1] = 1.0f;
    input.data()[2] = 2.0f;
    input.data()[3] = 3.0f;
    auto fwd = op.forward(input);
    DEBUG_EXPECT_TRUE(fwd.ok());

    // 构造 4x4 梯度
    Tensor grad_output({1, 4, 4});
    // [[1, 2, 3, 4],
    //  [5, 6, 7, 8],
    //  [9,10,11,12],
    //  [13,14,15,16]]
    for (int i = 0; i < 16; ++i) {
        grad_output.data()[i] = static_cast<float>(i + 1);
    }

    auto bwd = op.backward(grad_output);
    DEBUG_EXPECT_TRUE(bwd.ok());
    Tensor& grad_input = bwd.value();
    DEBUG_EXPECT_EQ(grad_input.ndim(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(grad_input.dim(0), static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(grad_input.dim(1), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(grad_input.dim(2), static_cast<size_t>(2));

    // 每个 2x2 块求和：
    // [0,0] 块: 1+2+5+6 = 14
    // [0,1] 块: 3+4+7+8 = 22
    // [1,0] 块: 9+10+13+14 = 46
    // [1,1] 块: 11+12+15+16 = 54
    DEBUG_EXPECT_TRUE(grad_input.data()[0] == 14.0f);
    DEBUG_EXPECT_TRUE(grad_input.data()[1] == 22.0f);
    DEBUG_EXPECT_TRUE(grad_input.data()[2] == 46.0f);
    DEBUG_EXPECT_TRUE(grad_input.data()[3] == 54.0f);
}

DEBUG_TEST_F(operators_fixture, TypeAndSerialize) {
    operators::UpsampleOperator op(3, "nearest");

    // type 验证
    DEBUG_EXPECT_STREQ(op.type().c_str(), "upsample");

    // 参数验证
    DEBUG_EXPECT_EQ(op.scale_factor(), 3);
    DEBUG_EXPECT_STREQ(op.mode().c_str(), "nearest");

    // serialize 验证
    auto ser_result = op.serialize();
    DEBUG_EXPECT_TRUE(ser_result.ok());
    DEBUG_EXPECT_TRUE(ser_result.value().find("scale_factor") != std::string::npos);
    DEBUG_EXPECT_TRUE(ser_result.value().find("mode") != std::string::npos);

    // deserialize 验证
    operators::UpsampleOperator op2;
    auto deser_result = op2.deserialize(ser_result.value());
    DEBUG_EXPECT_TRUE(deser_result.ok());
    DEBUG_EXPECT_EQ(op2.scale_factor(), 3);
    DEBUG_EXPECT_STREQ(op2.mode().c_str(), "nearest");

    // 通过 registry 创建验证
    auto create_result = registry::OperatorRegistry::create("upsample");
    DEBUG_EXPECT_TRUE(create_result.ok());
    DEBUG_EXPECT_TRUE(create_result.value() != nullptr);
    DEBUG_EXPECT_STREQ(create_result.value()->type().c_str(), "upsample");
}

// ==============================================================================
// SPPFOperator 测试（Spatial Pyramid Pooling - Fast）
// ==============================================================================

DEBUG_TEST_F(operators_fixture, sppf_forward_shape) {
    // 注册 SPPF 算子
    registry::OperatorRegistry::register_operator("sppf",
        []() { return std::make_unique<operators::SPPFOperator>(); });

    Tensor input({1, 256, 8, 8}, std::vector<float>(1 * 256 * 8 * 8, 1.0f));
    operators::SPPFOperator sppf;
    OperatorConfig cfg;
    cfg.type = "sppf";
    cfg.params["in_channels"] = 256;
    cfg.params["out_channels"] = 128;
    cfg.params["kernel_size"] = 5;
    auto setup_result = sppf.setup(cfg);
    DEBUG_ASSERT_TRUE(setup_result.ok());
    auto fwd = sppf.forward(input);
    DEBUG_ASSERT_TRUE(fwd.ok());
    DEBUG_ASSERT_EQ(fwd.value().shape()[0], static_cast<size_t>(1));
    DEBUG_ASSERT_EQ(fwd.value().shape()[1], static_cast<size_t>(128));
    DEBUG_ASSERT_EQ(fwd.value().shape()[2], static_cast<size_t>(8));
    DEBUG_ASSERT_EQ(fwd.value().shape()[3], static_cast<size_t>(8));
}

DEBUG_TEST_F(operators_fixture, sppf_type) {
    operators::SPPFOperator sppf;
    DEBUG_EXPECT_STREQ(sppf.type().c_str(), "sppf");
}

DEBUG_TEST_F(operators_fixture, sppf_registry_creation) {
    auto result = registry::OperatorRegistry::create("sppf");
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_TRUE(result.value() != nullptr);
    DEBUG_EXPECT_STREQ(result.value()->type().c_str(), "sppf");
}

// ==============================================================================
// C2fOperator 测试
// ==============================================================================

DEBUG_TEST_F(operators_fixture, c2f_forward_shape) {
    Tensor input({1, 32, 4, 4}, std::vector<float>(1 * 32 * 4 * 4, 1.0f));
    operators::C2fOperator c2f;

    OperatorConfig cfg;
    cfg.type = "c2f";
    cfg.params["in_channels"] = 32;
    cfg.params["out_channels"] = 64;
    cfg.params["n"] = 1;
    cfg.params["shortcut"] = true;
    auto setup_result = c2f.setup(cfg);
    DEBUG_ASSERT_TRUE(setup_result.ok());

    auto fwd = c2f.forward(input);
    DEBUG_ASSERT_TRUE(fwd.ok());
    DEBUG_ASSERT_EQ(fwd.value().shape()[0], static_cast<size_t>(1));
    DEBUG_ASSERT_EQ(fwd.value().shape()[1], static_cast<size_t>(64));
    DEBUG_ASSERT_EQ(fwd.value().shape()[2], static_cast<size_t>(4));
    DEBUG_ASSERT_EQ(fwd.value().shape()[3], static_cast<size_t>(4));
}

DEBUG_TEST_F(operators_fixture, c2f_type_and_serialize) {
    operators::C2fOperator c2f;
    DEBUG_EXPECT_STREQ(c2f.type().c_str(), "c2f");
}

DEBUG_TEST_F(operators_fixture, c2f_registry_creation) {
    auto result = registry::OperatorRegistry::create("c2f");
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_TRUE(result.value() != nullptr);
    DEBUG_EXPECT_STREQ(result.value()->type().c_str(), "c2f");
}

// ==============================================================================
// P1-3：运行期布局断言测试
// ==============================================================================

DEBUG_TEST_F(operators_fixture, check_layout_conv2d_rejects_sequence) {
    // Conv2dOperator 声明 image 布局，输入 sequence 布局应失败
    operators::Conv2dOperator op(3, 8, 3, 1, 1);
    Tensor input({1, 3, 8, 8});
    input.set_layout(LayoutKind::sequence);  // 标记为 sequence 布局
    auto result = op.forward(input);
    DEBUG_EXPECT_TRUE(!result.ok());
}

DEBUG_TEST_F(operators_fixture, check_layout_dense_rejects_sequence) {
    // DenseOperator 声明 image 布局，输入 sequence 布局应失败
    operators::DenseOperator op(4, 8);
    Tensor input({2, 4});
    input.set_layout(LayoutKind::sequence);
    auto result = op.forward(input);
    DEBUG_EXPECT_TRUE(!result.ok());
}

DEBUG_TEST_F(operators_fixture, check_layout_batchnorm_rejects_sequence) {
    // BatchNormOperator 声明 image 布局，输入 sequence 布局应失败
    operators::BatchNormOperator op(3);
    Tensor input({1, 3, 4, 4});
    input.set_layout(LayoutKind::sequence);
    auto result = op.forward(input);
    DEBUG_EXPECT_TRUE(!result.ok());
}

DEBUG_TEST_F(operators_fixture, check_layout_accepts_matching_layout) {
    // image 算子接受 image 布局（默认）
    operators::Conv2dOperator op(3, 8, 3, 1, 1);
    Tensor input({1, 3, 8, 8});
    // 默认就是 image 布局
    auto result = op.forward(input);
    DEBUG_EXPECT_TRUE(result.ok());
}

// ==============================================================================
// TensorRouter 张量路由表测试
// ==============================================================================

DEBUG_TEST(TensorRouterTest, StoreAndGet) {
    AI::neural_network::runtime::TensorRouter router;
    Tensor t({2, 2}, {1, 2, 3, 4});
    router.store("conv1", t);
    DEBUG_EXPECT_TRUE(router.has("conv1"));
    DEBUG_EXPECT_FLOAT_EQ(router.get("conv1").data()[0], 1.0f, 1e-6);
}

DEBUG_TEST(TensorRouterTest, GetMulti) {
    AI::neural_network::runtime::TensorRouter router;
    router.store("a", Tensor({1}, {1.0f}));
    router.store("b", Tensor({1}, {2.0f}));
    auto result = router.get_multi({"a", "b"});
    DEBUG_EXPECT_EQ(result.size(), 2u);
}

DEBUG_TEST(TensorRouterTest, Clear) {
    AI::neural_network::runtime::TensorRouter router;
    router.store("x", Tensor({1}, {1.0f}));
    router.clear();
    DEBUG_EXPECT_FALSE(router.has("x"));
}

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
