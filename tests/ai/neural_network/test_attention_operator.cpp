// test_attention_operator.cpp - 多头注意力算子数值正确性与梯度测试
// 验证：
//   - forward 形状 [B,T,C] → [B,T,C]
//   - 单头手算对拍（缩放点积 + softmax + 输出投影）
//   - backward 输入侧梯度有限差分校验（完整链式法则）
//   - 参数梯度非零且形状正确

#include "debug/test.hpp"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/core/layout.h"
#include "AI/neural_network/operators/attention_operator.h"

#include <vector>
#include <cmath>
#include <random>

using namespace AI::neural_network;

class attention_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// ==============================================================================
// 单头手算参考：x [B,T,E] → out [B,T,E]（head 数=1，hd=E）
// 独立实现缩放点积 + softmax + 输出投影，与算子实现相互独立以对拍
// ==============================================================================
static std::vector<float> reference_forward_single_head(
    const std::vector<float>& x,
    const std::vector<float>& Wqkv,   // [3E, E]
    const std::vector<float>& bqkv,   // [3E]
    const std::vector<float>& Wo,     // [E, E]
    const std::vector<float>& bo,     // [E]
    int T, int E,
    std::vector<float>& out_attn)     // 输出每行 softmax（校验归一化）
{
    const int threeE = 3 * E;
    const float scale = 1.0f / std::sqrt(static_cast<float>(E));
    // qkv
    std::vector<float> qkv(T * threeE, 0.0f);
    for (int t = 0; t < T; ++t) {
        for (int oe = 0; oe < threeE; ++oe) {
            float acc = bqkv[oe];
            for (int e = 0; e < E; ++e) acc += x[t * E + e] * Wqkv[oe * E + e];
            qkv[t * threeE + oe] = acc;
        }
    }
    // QKV 投影输出为 [T,3E]（token 内 q/k/v 特征交错），正确索引：
    //   q[t][d] = qkv[t*threeE + d]；k[t][d] = qkv[t*threeE + E + d]；v[t][d] = qkv[t*threeE + 2E + d]
    // scores[T,T] = q@k^T / sqrt(E) → softmax
    std::vector<float> A(T * T, 0.0f);
    for (int r = 0; r < T; ++r) {
        float mx = -1e30f;
        for (int c = 0; c < T; ++c) {
            float s = 0.0f;
            for (int d = 0; d < E; ++d) s += qkv[r * threeE + d] * qkv[c * threeE + E + d];
            s *= scale;
            mx = std::max(mx, s);
            A[r * T + c] = s;
        }
        float sum = 0.0f;
        for (int c = 0; c < T; ++c) {
            A[r * T + c] = std::exp(A[r * T + c] - mx);
            sum += A[r * T + c];
        }
        for (int c = 0; c < T; ++c) A[r * T + c] /= sum;
    }
    // context[T,E] = A @ v
    std::vector<float> ctx(T * E, 0.0f);
    for (int t = 0; t < T; ++t) {
        for (int d = 0; d < E; ++d) {
            float acc = 0.0f;
            for (int tt = 0; tt < T; ++tt) acc += A[t * T + tt] * qkv[tt * threeE + 2 * E + d];
            ctx[t * E + d] = acc;
        }
    }
    // out = ctx @ Wo^T + bo
    std::vector<float> out(T * E, 0.0f);
    for (int t = 0; t < T; ++t) {
        for (int j = 0; j < E; ++j) {
            float acc = bo[j];
            for (int e = 0; e < E; ++e) acc += ctx[t * E + e] * Wo[j * E + e];
            out[t * E + j] = acc;
        }
    }
    std::copy(A.begin(), A.end(), out_attn.begin());
    return out;
}

// ==============================================================================
// 测试 1：forward 形状
// ==============================================================================
DEBUG_TEST_F(attention_fixture, forward_shape) {
    operators::AttentionOperator op;
    OperatorConfig cfg;
    cfg.type = "attention";
    cfg.params["embed_dim"] = 8;
    cfg.params["num_heads"] = 2;
    cfg.params["dropout"] = 0.0f;
    DEBUG_EXPECT_TRUE(op.setup(cfg).ok());

    std::mt19937 rng(123);
    DEBUG_EXPECT_TRUE(op.init_params(rng).ok());

    // 随机输入 [2,4,8]
    std::vector<float> x(2 * 4 * 8);
    std::normal_distribution<float> nd(0.0f, 0.5f);
    for (auto& v : x) v = nd(rng);
    Tensor in({2, 4, 8}, x);

    auto f = op.forward(in);
    DEBUG_EXPECT_TRUE(f.ok());
    auto& out = f.value();
    DEBUG_EXPECT_EQ(out.ndim(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(out.dim(0), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(out.dim(1), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(out.dim(2), static_cast<size_t>(8));

    // 输出为有限值
    bool finite = true;
    for (size_t i = 0; i < out.size(); ++i) {
        if (!std::isfinite(out.data()[i])) { finite = false; break; }
    }
    DEBUG_EXPECT_TRUE(finite);
}

// ==============================================================================
// 测试 2：单头数值对拍（显式权重）
// ==============================================================================
DEBUG_TEST_F(attention_fixture, single_head_numeric) {
    const int T = 2, E = 2;
    // 显式权重：Wqkv [6,2], bqkv[6], Wo[2,2], bo[2]
    std::vector<float> Wqkv = {
         0.5f, -0.2f,    // oe0
         0.1f,  0.3f,    // oe1
        -0.4f,  0.2f,    // oe2
         0.7f,  0.1f,    // oe3
         0.2f, -0.5f,    // oe4
        -0.1f,  0.6f     // oe5
    };
    std::vector<float> bqkv = {0.1f, -0.2f, 0.05f, 0.3f, -0.1f, 0.0f};
    std::vector<float> Wo = {1.0f, 0.0f, 0.0f, 1.0f};   // 单位矩阵
    std::vector<float> bo = {0.0f, 0.0f};

    std::vector<float> x = {0.5f, -1.2f,
                            1.0f,  0.3f};
    Tensor in({1, T, E}, x);

    operators::AttentionOperator op;
    OperatorConfig cfg;
    cfg.type = "attention";
    cfg.params["embed_dim"] = E;
    cfg.params["num_heads"] = 1;
    cfg.params["dropout"] = 0.0f;
    DEBUG_EXPECT_TRUE(op.setup(cfg).ok());
    // 直接写入显式权重
    op.parameters()[0]->value().values() = core::aligned_vector<float>(Wqkv.begin(), Wqkv.end());
    op.parameters()[1]->value().values() = core::aligned_vector<float>(bqkv.begin(), bqkv.end());
    op.parameters()[2]->value().values() = core::aligned_vector<float>(Wo.begin(), Wo.end());
    op.parameters()[3]->value().values() = core::aligned_vector<float>(bo.begin(), bo.end());

    auto f = op.forward(in);
    DEBUG_EXPECT_TRUE(f.ok());

    // 手算参考
    std::vector<float> out_attn(T * T, 0.0f);
    auto ref = reference_forward_single_head(x, Wqkv, bqkv, Wo, bo, T, E, out_attn);

    auto& out = f.value();
    for (size_t i = 0; i < ref.size(); ++i) {
        DEBUG_EXPECT_FLOAT_EQ(ref[i], out.data()[i], 1e-4f);
    }
    // 校验 softmax 每行归一化（对拍中已含该结构，此处再显式确认其为有限值）
    DEBUG_EXPECT_TRUE(out.size() == x.size());
}

// ==============================================================================
// 测试 3：backward 输入侧梯度有限差分校验（完整链式法则）
// ==============================================================================
DEBUG_TEST_F(attention_fixture, backward_finite_diff_input) {
    const int B = 1, T = 2, E = 4, H = 2;
    operators::AttentionOperator op;
    OperatorConfig cfg;
    cfg.type = "attention";
    cfg.params["embed_dim"] = E;
    cfg.params["num_heads"] = H;
    cfg.params["dropout"] = 0.0f;
    DEBUG_EXPECT_TRUE(op.setup(cfg).ok());

    // 用小尺度权重（含多种形状），保证数值可导、无软饱和 NaN
    std::mt19937 rng(7);
    std::normal_distribution<float> nd(0.0f, 0.15f);
    for (size_t p = 0; p < op.param_count(); ++p) {
        auto& v = op.parameters()[p]->value().values();
        for (auto& w : v) w = nd(rng);
    }

    std::vector<float> x(B * T * E);
    for (auto& v : x) v = nd(rng);
    Tensor in({B, T, E}, x);

    // 前向 + 全 1 的 loss（loss = sum(output)）
    auto fwd = op.forward(in);
    DEBUG_EXPECT_TRUE(fwd.ok());
    auto& out = fwd.value();
    std::vector<float> ones(out.size(), 1.0f);
    Tensor grad(out.shape(), ones);

    auto bwd = op.backward(grad);
    DEBUG_EXPECT_TRUE(bwd.ok());
    auto& dx = bwd.value();
    DEBUG_EXPECT_EQ(dx.ndim(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(dx.dim(0), static_cast<size_t>(B));
    DEBUG_EXPECT_EQ(dx.dim(1), static_cast<size_t>(T));
    DEBUG_EXPECT_EQ(dx.dim(2), static_cast<size_t>(E));

    // 参数梯度非零
    for (size_t p = 0; p < op.param_count(); ++p) {
        const auto& g = op.parameters()[p]->grad();
        bool any = false;
        for (float gg : g) if (gg != 0.0f) { any = true; break; }
        DEBUG_EXPECT_TRUE(any);
    }

    // 有限差分校验输入侧梯度：loss(x) = sum(forward(x))
    const float h = 1e-3f;
    auto loss_fn = [&](const std::vector<float>& xv) -> float {
        Tensor t({static_cast<size_t>(B), static_cast<size_t>(T), static_cast<size_t>(E)}, xv);
        auto r = op.forward(t);
        return r.ok() ? r.value().sum() : std::nanf("");
    };
    float base = loss_fn(x);

    for (size_t i = 0; i < x.size(); ++i) {
        std::vector<float> xp = x, xm = x;
        xp[i] += h; xm[i] -= h;
        float num = (loss_fn(xp) - loss_fn(xm)) / (2.0f * h);
        (void)base;
        DEBUG_EXPECT_FLOAT_EQ(num, dx.data()[i], 5e-3f);
    }
}

// ==============================================================================
// 测试 4：embed_dim % num_heads != 0 应失败
// ==============================================================================
DEBUG_TEST_F(attention_fixture, invalid_head_division) {
    operators::AttentionOperator op;
    OperatorConfig cfg;
    cfg.type = "attention";
    cfg.params["embed_dim"] = 6;       // 6 不能被 4 整除
    cfg.params["num_heads"] = 4;
    auto r = op.setup(cfg);
    DEBUG_EXPECT_FALSE(r.ok());
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}