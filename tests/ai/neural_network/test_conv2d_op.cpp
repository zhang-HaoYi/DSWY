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
    op.parameters()[0]->value().values().assign(Wmat.begin(), Wmat.end());
    op.parameters()[1]->value().values().assign(bias.begin(), bias.end());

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
    op.parameters()[0]->value().values().assign(Wmat.begin(), Wmat.end());
    op.parameters()[1]->value().values().assign(bias.begin(), bias.end());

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

    DEBUG_EXPECT_EQ(op.get_in_channels(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(op.get_out_channels(), static_cast<size_t>(16));
    DEBUG_EXPECT_EQ(op.get_kernel_size(), static_cast<size_t>(3));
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
// T8-4：单线程前向 im2col 直写 cached_col_ 的全量覆盖（仅公共 API）
// 同一算子连续两次前向（同形状、不同输入），第二次反向必须完全基于第二次输入：
// 若列缓存留下第一次的残留，dW/dX 会与独立朴素参照不符。
// ==============================================================================
DEBUG_TEST_F(conv2d_op_fixture, cached_col_reused_slot_full_overwrite) {
    const size_t N = 2, C = 2, Cout = 3, H = 4, W = 4;
    const int k = 3, s = 1, p = 1;
    const size_t Hout = static_cast<size_t>((static_cast<int>(H) + 2 * p - k) / s + 1);
    const size_t Wout = static_cast<size_t>((static_cast<int>(W) + 2 * p - k) / s + 1);
    const size_t K = C * static_cast<size_t>(k) * static_cast<size_t>(k);

    operators::Conv2dOperator op(C, Cout, k, s, p);
    std::vector<float> wdata(Cout * K), bdata(Cout);
    for (size_t i = 0; i < wdata.size(); ++i) {
        wdata[i] = static_cast<float>((i * 11 + 5) % 23) / 11.0f - 1.0f;
    }
    for (size_t i = 0; i < Cout; ++i) {
        bdata[i] = static_cast<float>((i * 7 + 1) % 9) / 9.0f - 0.4f;
    }
    op.parameters()[0]->value().values().assign(wdata.begin(), wdata.end());
    op.parameters()[1]->value().values().assign(bdata.begin(), bdata.end());

    std::vector<float> xa(N * C * H * W), xb(N * C * H * W);
    for (size_t i = 0; i < xa.size(); ++i) {
        xa[i] = static_cast<float>((i * 17 + 3) % 29) / 13.0f - 1.0f;
        xb[i] = static_cast<float>((i * 19 + 7) % 31) / 15.0f - 1.0f;
    }
    Tensor ina({N, C, H, W}, xa);
    Tensor inb({N, C, H, W}, xb);

    auto fa = op.forward(ina);
    DEBUG_EXPECT_TRUE(fa.ok());
    auto fb = op.forward(inb);
    DEBUG_EXPECT_TRUE(fb.ok());
    auto& out_b = fb.value();
    DEBUG_EXPECT_EQ(out_b.ndim(), static_cast<size_t>(4));

    // 朴素前向（xb）
    for (size_t n = 0; n < N; ++n) {
        for (size_t co = 0; co < Cout; ++co) {
            for (size_t oh = 0; oh < Hout; ++oh) {
                for (size_t ow = 0; ow < Wout; ++ow) {
                    float acc = bdata[co];
                    for (size_t c = 0; c < C; ++c) {
                        for (int kh = 0; kh < k; ++kh) {
                            for (int kw = 0; kw < k; ++kw) {
                                const int im_h = static_cast<int>(oh) * s + kh - p;
                                const int im_w = static_cast<int>(ow) * s + kw - p;
                                if (im_h < 0 || im_h >= static_cast<int>(H) ||
                                    im_w < 0 || im_w >= static_cast<int>(W)) {
                                    continue;
                                }
                                const size_t w_row = co * K + (c * static_cast<size_t>(k) +
                                    static_cast<size_t>(kh)) * static_cast<size_t>(k) +
                                    static_cast<size_t>(kw);
                                acc += wdata[w_row] *
                                    xb[((n * C + c) * H + static_cast<size_t>(im_h)) * W +
                                       static_cast<size_t>(im_w)];
                            }
                        }
                    }
                    const size_t out_idx = ((n * Cout + co) * Hout + oh) * Wout + ow;
                    DEBUG_EXPECT_FLOAT_EQ(acc, out_b.data()[out_idx], 2e-4f);
                }
            }
        }
    }

    // 反向：dW/db/dX 全部对照独立朴素实现的 xb 结果（若 cached_col_ 残留 xa 会不符）
    std::vector<float> gdata(N * Cout * Hout * Wout);
    for (size_t i = 0; i < gdata.size(); ++i) {
        gdata[i] = static_cast<float>((i * 13 + 5) % 19) / 17.0f - 0.5f;
    }
    Tensor grad({N, Cout, Hout, Wout}, gdata);
    auto bw = op.backward(grad);
    DEBUG_EXPECT_TRUE(bw.ok());
    auto& dx = bw.value();
    const auto& dw_got = op.parameters()[0]->grad();
    const auto& db_got = op.parameters()[1]->grad();

    for (size_t co = 0; co < Cout; ++co) {
        float exp_db = 0.0f;
        for (size_t n = 0; n < N; ++n) {
            for (size_t oh = 0; oh < Hout; ++oh) {
                for (size_t ow = 0; ow < Wout; ++ow) {
                    exp_db += gdata[((n * Cout + co) * Hout + oh) * Wout + ow];
                }
            }
        }
        DEBUG_EXPECT_FLOAT_EQ(exp_db, db_got[co], 2e-4f);
    }
    for (size_t co = 0; co < Cout; ++co) {
        for (size_t r = 0; r < K; ++r) {
            const size_t c = r / (static_cast<size_t>(k) * static_cast<size_t>(k));
            const size_t rem = r % (static_cast<size_t>(k) * static_cast<size_t>(k));
            const int kh = static_cast<int>(rem / static_cast<size_t>(k));
            const int kw = static_cast<int>(rem % static_cast<size_t>(k));
            float expected = 0.0f;
            for (size_t n = 0; n < N; ++n) {
                for (size_t oh = 0; oh < Hout; ++oh) {
                    for (size_t ow = 0; ow < Wout; ++ow) {
                        const int im_h = static_cast<int>(oh) * s + kh - p;
                        const int im_w = static_cast<int>(ow) * s + kw - p;
                        if (im_h < 0 || im_h >= static_cast<int>(H) ||
                            im_w < 0 || im_w >= static_cast<int>(W)) {
                            continue;
                        }
                        expected += gdata[((n * Cout + co) * Hout + oh) * Wout + ow] *
                            xb[((n * C + c) * H + static_cast<size_t>(im_h)) * W +
                               static_cast<size_t>(im_w)];
                    }
                }
            }
            DEBUG_EXPECT_FLOAT_EQ(expected, dw_got[co * K + r], 2e-4f);
        }
    }
    for (size_t n = 0; n < N; ++n) {
        for (size_t c = 0; c < C; ++c) {
            for (size_t ih = 0; ih < H; ++ih) {
                for (size_t iw = 0; iw < W; ++iw) {
                    float expected = 0.0f;
                    for (size_t co = 0; co < Cout; ++co) {
                        for (int kh = 0; kh < k; ++kh) {
                            for (int kw = 0; kw < k; ++kw) {
                                const int oh = static_cast<int>(ih) + p - kh;
                                const int ow = static_cast<int>(iw) + p - kw;
                                if (oh < 0 || oh >= static_cast<int>(Hout) ||
                                    ow < 0 || ow >= static_cast<int>(Wout)) {
                                    continue;
                                }
                                const size_t w_row = co * K + (c * static_cast<size_t>(k) +
                                    static_cast<size_t>(kh)) * static_cast<size_t>(k) +
                                    static_cast<size_t>(kw);
                                expected += gdata[((n * Cout + co) * Hout +
                                    static_cast<size_t>(oh)) * Wout + static_cast<size_t>(ow)] *
                                    wdata[w_row];
                            }
                        }
                    }
                    const size_t dx_idx = ((n * C + c) * H + ih) * W + iw;
                    DEBUG_EXPECT_FLOAT_EQ(expected, dx.data()[dx_idx], 2e-4f);
                }
            }
        }
    }
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}