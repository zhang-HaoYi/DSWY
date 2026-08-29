// test_bn_op.cpp - BatchNorm 有状态算子数值正确性与梯度单元测试
// 验证：
//   - 训练态前向：batch 归一化 + 仿射，与朴素实现一致
//   - 反向：dx/dgamma/dbeta（不除以 batch 数，纯累积）
//   - 推理态：使用 running 统计
//   - setup(OperatorConfig) 与 init_params（gamma=1,beta=0）

#include "debug/test.hpp"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/core/tensor.h"

#include <vector>
#include <cmath>

using namespace AI::neural_network;

class bn_op_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

DEBUG_TEST_F(bn_op_fixture, forward_training_correctness) {
    // 特征数 3，输入 [2, 3]（N=2, C=3）
    const size_t C = 3;
    operators::BatchNormOperator op(C);

    std::vector<float> xdata = {1.0f, 2.0f, 3.0f,
                                4.0f, 5.0f, 6.0f};
    Tensor input({2, C}, xdata);

    auto out_res = op.forward(input);
    DEBUG_EXPECT_TRUE(out_res.ok());
    auto& out = out_res.value();
    DEBUG_EXPECT_EQ(out.dim(0), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(out.dim(1), static_cast<size_t>(3));

    const float eps = 1e-5f;
    // 对照朴素：每通道 mean/var
    for (size_t c = 0; c < C; ++c) {
        float m = 0.0f;
        for (size_t n = 0; n < 2; ++n) m += xdata[n * C + c];
        m /= 2.0f;
        float v = 0.0f;
        for (size_t n = 0; n < 2; ++n) {
            float d = xdata[n * C + c] - m;
            v += d * d;
        }
        v /= 2.0f;
        float inv_std = 1.0f / std::sqrt(v + eps);
        // gamma=1, beta=0（allocate_params 初始化），故 out == xhat
        for (size_t n = 0; n < 2; ++n) {
            float expected = (xdata[n * C + c] - m) * inv_std;
            DEBUG_EXPECT_FLOAT_EQ(expected, out.data()[n * C + c], 1e-5f);
        }
    }
}

DEBUG_TEST_F(bn_op_fixture, backward_gradients) {
    const size_t C = 3;
    operators::BatchNormOperator op(C);

    std::vector<float> xdata = {1.0f, 2.0f, 3.0f,
                                4.0f, 5.0f, 6.0f};
    Tensor input({2, C}, xdata);
    auto fwd = op.forward(input);
    DEBUG_EXPECT_TRUE(fwd.ok());

    // 上游梯度 [2, 3]
    std::vector<float> gdata = {0.5f, -0.2f, 0.1f,
                                1.0f, 0.3f, -0.8f};
    Tensor grad({2, C}, gdata);
    auto dx_res = op.backward(grad);
    DEBUG_EXPECT_TRUE(dx_res.ok());
    auto& dx = dx_res.value();

    const auto& dgamma = op.parameters()[0]->grad();
    const auto& dbeta = op.parameters()[1]->grad();
    const float eps = 1e-5f;

    // 计算朴素 xhat 与 inv_std
    std::vector<float> xhat(6), inv_std(C);
    for (size_t c = 0; c < C; ++c) {
        float m = (xdata[c] + xdata[3 + c]) / 2.0f;
        float v = ((xdata[c] - m) * (xdata[c] - m) + (xdata[3 + c] - m) * (xdata[3 + c] - m)) / 2.0f;
        inv_std[c] = 1.0f / std::sqrt(v + eps);
        xhat[c] = (xdata[c] - m) * inv_std[c];
        xhat[3 + c] = (xdata[3 + c] - m) * inv_std[c];
    }

    // gamma=1，故哑层梯度 dL/dxhat = gamma*grad
    for (size_t c = 0; c < C; ++c) {
        // dgamma = sum g*xhat；dbeta = sum g
        float exp_gamma = 0.0f, exp_beta = 0.0f;
        for (size_t n = 0; n < 2; ++n) {
            size_t idx = n * C + c;
            exp_gamma += gdata[idx] * xhat[idx];
            exp_beta += gdata[idx];
        }
        DEBUG_EXPECT_FLOAT_EQ(exp_gamma, dgamma[c], 1e-5f);
        DEBUG_EXPECT_FLOAT_EQ(exp_beta, dbeta[c], 1e-5f);

        float sum_g = exp_beta, sum_gx = exp_gamma;
        // dx = gamma*inv_std*(g - sum_g - xhat*sum_gx)，不除以 batch 数
        for (size_t n = 0; n < 2; ++n) {
            size_t idx = n * C + c;
            float expected = inv_std[c] * (gdata[idx] - sum_g - xhat[idx] * sum_gx);
            DEBUG_EXPECT_FLOAT_EQ(expected, dx.data()[idx], 1e-4f);
        }
    }
}

DEBUG_TEST_F(bn_op_fixture, inference_mode) {
    const size_t C = 2;
    operators::BatchNormOperator op(C);
    // 推理态：running_mean=0, running_var=1（初始），out = gamma*xhat + beta，
    // gamma=1, beta=0，故 out = x/sqrt(1+eps)
    op.set_training(false);

    std::vector<float> xdata = {10.0f, -5.0f,
                                2.0f, 7.0f};
    Tensor input({2, C}, xdata);
    auto out_res = op.forward(input);
    DEBUG_EXPECT_TRUE(out_res.ok());
    auto& out = out_res.value();

    const float eps = 1e-5f;
    float scale = 1.0f / std::sqrt(1.0f + eps);
    for (size_t i = 0; i < xdata.size(); ++i) {
        DEBUG_EXPECT_FLOAT_EQ(xdata[i] * scale, out.data()[i], 1e-5f);
    }
}

DEBUG_TEST_F(bn_op_fixture, setup_and_init_params) {
    // setup(OperatorConfig) 读取特征数
    OperatorConfig config;
    config.type = "batch_norm";
    config.params["num_features"] = 4;

    operators::BatchNormOperator op;
    auto r = op.setup(config);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_EQ(op.param_count(), static_cast<size_t>(2));

    // init_params：gamma=1, beta=0
    std::mt19937 rng(42);
    auto ir = op.init_params(rng);
    DEBUG_EXPECT_TRUE(ir.ok());
    DEBUG_EXPECT_EQ(op.parameters()[0]->value().size(), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(op.parameters()[1]->value().size(), static_cast<size_t>(4));
    for (size_t i = 0; i < 4; ++i) {
        DEBUG_EXPECT_FLOAT_EQ(1.0f, op.parameters()[0]->value().data()[i], 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(0.0f, op.parameters()[1]->value().data()[i], 1e-6f);
    }
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}