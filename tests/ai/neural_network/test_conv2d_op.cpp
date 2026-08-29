// test_conv2d_op.cpp - Conv2d 有状态算子数值正确性与梯度单元测试
// 对标朴素卷积实现，验证：
//   - 前向：im2col+gemm 输出与朴素卷积一致
//   - 反向：dw/db/dx 与朴素回代一致
//   - setup(OperatorConfig) 结构参数路径
//   - init_params 形状保持

#include "debug/test.hpp"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/core/tensor.h"

#include <vector>
#include <cmath>
#include <random>
#include <algorithm>

using namespace AI::neural_network;

// ==============================================================================
// 朴素卷积实现（单样本 [C,H,W]，正方形核，作为对照基准）
// ==============================================================================
struct NaiveConv {
    // 输入/权重/偏置，输出辅助梯度
    std::vector<float> x;    // [C,H,W]
    int C, H, W;
    int k, s, p;

    // 输出尺寸
    int out_h() const { return (H + 2 * p - k) / s + 1; }
    int out_w() const { return (W + 2 * p - k) / s + 1; }

    // 前向：out[co,oh,ow]
    float forward(const std::vector<float>& Wmat, const std::vector<float>& bias,
                  int co, int oh, int ow) const {
        float acc = bias[co];
        int Hout = out_h(), Wout = out_w();
        int K = C * k * k;
        for (int c = 0; c < C; ++c) {
            for (int kh = 0; kh < k; ++kh) {
                for (int kw = 0; kw < k; ++kw) {
                    int im_h = oh * s + kh - p;
                    int im_w = ow * s + kw - p;
                    if (im_h < 0 || im_h >= H || im_w < 0 || im_w >= W) continue;
                    int w_row = co * K + (c * k + kh) * k + kw;
                    acc += Wmat[w_row] * x[(c * H + im_h) * W + im_w];
                }
            }
        }
        return acc;
    }
};

class conv2d_op_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

DEBUG_TEST_F(conv2d_op_fixture, forward_correctness) {
    // 结构：Cin=1, Cout=2, k=2, s=1, p=0，输入 3x3 → 输出 2x2
    const int C = 1, H = 3, W = 3, k = 2, s = 1, p = 0;
    const int cout_ = 2;

    operators::Conv2dOperator op(C, cout_, k, s, p);

    // 填充显式权重/偏置
    std::vector<float> Wmat = {1.0f, 2.0f, 3.0f, 4.0f,      // cout0 的 2x2 核
                               -1.0f, 0.5f, 2.0f, 1.5f};    // cout1 的 2x2 核
    std::vector<float> bias = {0.5f, -1.0f};
    op.parameters()[0]->value().values() = Wmat;
    op.parameters()[1]->value().values() = bias;

    // 输入 3x3 数据
    std::vector<float> xdata = {1, 2, 3,
                                4, 5, 6,
                                7, 8, 9};
    Tensor input({1, 3, 3}, xdata);

    auto out_res = op.forward(input);
    DEBUG_EXPECT_TRUE(out_res.ok());
    auto& out = out_res.value();

    // 输出形状 [2, 2, 2]
    DEBUG_EXPECT_EQ(out.ndim(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(out.dim(0), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(out.dim(1), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(out.dim(2), static_cast<size_t>(2));

    // 对照朴素实现
    NaiveConv naive{xdata, 1, 3, 3, 2, 1, 0};
    for (int co = 0; co < cout_; ++co) {
        for (int oh = 0; oh < naive.out_h(); ++oh) {
            for (int ow = 0; ow < naive.out_w(); ++ow) {
                float expected = naive.forward(Wmat, bias, co, oh, ow);
                float got = out.data()[(co * naive.out_h() + oh) * naive.out_w() + ow];
                DEBUG_EXPECT_FLOAT_EQ(expected, got, 1e-4f);
            }
        }
    }
}

DEBUG_TEST_F(conv2d_op_fixture, backward_gradients) {
    // 同前结构；反向验证 dw/db/dx
    const int C = 1, H = 3, W = 3, k = 2, s = 1, p = 0;
    const int cout_ = 2;
    const int Hout = (H + 2 * p - k) / s + 1;   // 2
    const int Wout = (W + 2 * p - k) / s + 1;   // 2
    const int K = C * k * k;                     // 4

    operators::Conv2dOperator op(C, cout_, k, s, p);

    std::vector<float> Wmat = {1.0f, -1.0f, 0.5f, 2.0f,
                               0.3f, 1.2f, -0.7f, 0.4f};
    std::vector<float> bias = {0.1f, -0.2f};
    op.parameters()[0]->value().values() = Wmat;
    op.parameters()[1]->value().values() = bias;

    std::vector<float> xdata = {0.5f, -1.0f, 2.0f,
                                1.5f, 3.0f, -2.0f,
                                0.0f, 1.0f, 2.5f};
    Tensor input({1, 3, 3}, xdata);
    auto fwd = op.forward(input);
    DEBUG_EXPECT_TRUE(fwd.ok());

    // 构造上游梯度 [Cout, Hout, Wout]
    std::vector<float> gdata(Hout * Wout * cout_);
    for (size_t i = 0; i < gdata.size(); ++i) gdata[i] = static_cast<float>(i + 1) * 0.1f;
    Tensor grad({2, Hout, Wout}, gdata);

    auto dx_res = op.backward(grad);
    DEBUG_EXPECT_TRUE(dx_res.ok());
    auto& dx = dx_res.value();

    // 读取 op 累积的参数梯度（一次反向后即等于 dw/db）
    const auto& dw = op.parameters()[0]->grad();
    const auto& db = op.parameters()[1]->grad();

    NaiveConv naive{xdata, 1, 3, 3, 2, 1, 0};

    // ---- 校验 db ----
    for (int co = 0; co < cout_; ++co) {
        float expected_db = 0.0f;
        for (int oh = 0; oh < Hout; ++oh)
            for (int ow = 0; ow < Wout; ++ow)
                expected_db += grad.data()[(co * Hout + oh) * Wout + ow];
        DEBUG_EXPECT_FLOAT_EQ(expected_db, db[co], 1e-4f);
    }

    // ---- 校验 dw ----
    for (int co = 0; co < cout_; ++co) {
        for (int r = 0; r < K; ++r) {
            int c = r / (k * k), rem = r % (k * k), kh = rem / k, kw = rem % k;
            float expected = 0.0f;
            for (int oh = 0; oh < Hout; ++oh) {
                for (int ow = 0; ow < Wout; ++ow) {
                    int im_h = oh * s + kh - p, im_w = ow * s + kw - p;
                    if (im_h < 0 || im_h >= H || im_w < 0 || im_w >= W) continue;
                    expected += grad.data()[(co * Hout + oh) * Wout + ow] *
                                xdata[(c * H + im_h) * W + im_w];
                }
            }
            DEBUG_EXPECT_FLOAT_EQ(expected, dw[co * K + r], 1e-4f);
        }
    }

    // ---- 校验 dx ----
    for (int c = 0; c < C; ++c) {
        for (int ih = 0; ih < H; ++ih) {
            for (int iw = 0; iw < W; ++iw) {
                float expected = 0.0f;
                for (int co = 0; co < cout_; ++co) {
                    for (int kh = 0; kh < k; ++kh) {
                        for (int kw = 0; kw < k; ++kw) {
                            // 找到能覆盖 (ih,iw) 的输出位置
                            int oh = ih - kh + p;
                            int ow = iw - kw + p;
                            if (oh < 0 || oh >= Hout || ow < 0 || ow >= Wout) continue;
                            if ((ih + p - kh) % s != 0 || (iw + p - kw) % s != 0) continue;
                            int w_row = co * K + (c * k + kh) * k + kw;
                            expected += grad.data()[(co * Hout + oh) * Wout + ow] * Wmat[w_row];
                        }
                    }
                }
                DEBUG_EXPECT_FLOAT_EQ(expected, dx.data()[(c * H + ih) * W + iw], 1e-4f);
            }
        }
    }
}

DEBUG_TEST_F(conv2d_op_fixture, setup_from_config) {
    // 通过 OperatorConfig 提供结构参数
    OperatorConfig config;
    config.type = "conv2d";
    config.params["in_channels"] = 3;
    config.params["out_channels"] = 16;
    config.params["kernel_size"] = 3;
    config.params["stride"] = 1;
    config.params["padding"] = 1;

    operators::Conv2dOperator op;
    auto r = op.setup(config);
    DEBUG_EXPECT_TRUE(r.ok());

    DEBUG_EXPECT_EQ(op.in_channels(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(op.out_channels(), static_cast<size_t>(16));
    DEBUG_EXPECT_EQ(op.kernel_size(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(op.param_count(), static_cast<size_t>(2));

    // 权重形状 [16, 3*3*3=27]
    auto& wshape = op.parameters()[0]->value().shape();
    DEBUG_EXPECT_EQ(wshape.size(), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(wshape[0], static_cast<size_t>(16));
    DEBUG_EXPECT_EQ(wshape[1], static_cast<size_t>(27));
}

DEBUG_TEST_F(conv2d_op_fixture, init_params_shape_preserved) {
    operators::Conv2dOperator op(2, 4, 3, 1, 1);
    std::mt19937 rng(123);
    auto r = op.init_params(rng);
    DEBUG_EXPECT_TRUE(r.ok());
    // 权重形状保持 [4, 2*9=18] 且非全零，偏置为全零
    DEBUG_EXPECT_EQ(op.parameters()[0]->value().size(), static_cast<size_t>(4 * 18));
    DEBUG_EXPECT_EQ(op.parameters()[1]->value().size(), static_cast<size_t>(4));

    const auto& wval = op.parameters()[0]->value().values();
    bool all_zero = true;
    for (float v : wval) if (v != 0.0f) { all_zero = false; break; }
    DEBUG_EXPECT_FALSE(all_zero);
    const auto& bval = op.parameters()[1]->value().values();
    bool bias_zero = std::all_of(bval.begin(), bval.end(), [](float v) { return v == 0.0f; });
    DEBUG_EXPECT_TRUE(bias_zero);
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}