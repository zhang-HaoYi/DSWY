// test_bn_op.cpp - BatchNorm 有状态算子数值正确性与梯度单元测试
// 验证：
//   - 训练态前向：batch 归一化 + 仿射，与朴素实现一致
//   - 反向：dx/dgamma/dbeta（不除以 batch 数，纯累积）
//   - 推理态：使用 running 统计
//   - setup(OperatorConfig) 与 init_params（gamma=1,beta=0）

#include "debug/test.hpp"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/core/cpu_dispatch.h"

#include <vector>
#include <cmath>
#include <string>
#include <cstring>
#include <cstdint>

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
        // dx = gamma*inv_std*(g - mean(g) - xhat*mean(g*xhat))
        //（算子实现对 sum 除以 per_chan=N·spatial——与官方 BN 反向一致；
        //  本用例旧期望未除，系长期未可跑（链接断+2D 除零）期间算子演进后的陈旧值）
        const float inv_n = 1.0f / 2.0f;
        for (size_t n = 0; n < 2; ++n) {
            size_t idx = n * C + c;
            float expected = inv_std[c] * (gdata[idx] - sum_g * inv_n - xhat[idx] * sum_gx * inv_n);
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

DEBUG_TEST_F(bn_op_fixture, sync_cpu_backward_cache_fast_path) {
    // 验证：CPU 前向已填充反向缓存时，sync_cpu_backward_cache_from_gpu 命中快速路径
    const size_t C = 3;
    operators::BatchNormOperator op(C);

    std::vector<float> xdata = {1.0f, 2.0f, 3.0f,
                                4.0f, 5.0f, 6.0f};
    Tensor input({2, C}, xdata);
    auto fwd = op.forward(input);
    DEBUG_EXPECT_TRUE(fwd.ok());

    // CPU 前向已填充 cached_xhat_ / cached_inv_std_，sync 应直接返回 true
    bool result = op.sync_cpu_backward_cache_from_gpu();
    DEBUG_EXPECT_TRUE(result);
}

DEBUG_TEST_F(bn_op_fixture, sync_cpu_backward_cache_no_gpu) {
    // 验证：无 GPU 输入缓存时，sync 返回 true（算子未配置或无 GPU 源，安全回退）
    const size_t C = 3;
    operators::BatchNormOperator op(C);
    // 未执行前向，缓存为空；无 GPU 输入缓存 → sync 检查 num_features_ 非零但无 GPU 源
    // 无 GPU 上下文时 gpu_input_cache_ 无 buffer，应安全返回（不崩溃）
    bool result = op.sync_cpu_backward_cache_from_gpu();
    // 无 GPU 输入缓存且无 GPU 上下文：返回 false（无法取回）
    // 但若无 GPU 上下文，ctx.available() 为 false → 返回 true（安全回退）
    // 具体行为取决于运行环境，此处仅验证不崩溃
    (void)result;
}

// ==============================================================================
// T8-4：训练态 4D 统计/归一化循环与多步训练数值（独立标量参照）
// ==============================================================================
namespace {

// 与算子同遍历顺序（通道 -> 样本 -> 空间）的独立标量参照；用于验证 T8-4 的
// 通道连续统计循环与归一化向量化路径（8 宽 + 尾部）在登记容差内等价。
void bn_scalar_reference(const std::vector<float>& x, size_t N, size_t C, size_t spatial,
                         const std::vector<float>& gamma, const std::vector<float>& beta,
                         float eps, std::vector<float>& mean, std::vector<float>& var,
                         std::vector<float>& inv_std, std::vector<float>& xhat,
                         std::vector<float>& y) {
    const size_t per_chan = N * spatial;
    mean.assign(C, 0.0f);
    var.assign(C, 0.0f);
    inv_std.assign(C, 0.0f);
    xhat.assign(x.size(), 0.0f);
    y.assign(x.size(), 0.0f);
    for (size_t c = 0; c < C; ++c) {
        float acc = 0.0f;
        for (size_t n = 0; n < N; ++n) {
            const float* xp = x.data() + (n * C + c) * spatial;
            for (size_t s = 0; s < spatial; ++s) acc += xp[s];
        }
        mean[c] = acc / static_cast<float>(per_chan);
    }
    for (size_t c = 0; c < C; ++c) {
        const float mc = mean[c];
        float acc = 0.0f;
        for (size_t n = 0; n < N; ++n) {
            const float* xp = x.data() + (n * C + c) * spatial;
            for (size_t s = 0; s < spatial; ++s) {
                const float d = xp[s] - mc;
                acc += d * d;
            }
        }
        var[c] = acc / static_cast<float>(per_chan);
        inv_std[c] = 1.0f / std::sqrt(var[c] + eps);
    }
    for (size_t c = 0; c < C; ++c) {
        for (size_t n = 0; n < N; ++n) {
            const size_t base = (n * C + c) * spatial;
            for (size_t s = 0; s < spatial; ++s) {
                const float xh = (x[base + s] - mean[c]) * inv_std[c];
                xhat[base + s] = xh;
                y[base + s] = gamma[c] * xh + beta[c];
            }
        }
    }
}

} // namespace

DEBUG_TEST_F(bn_op_fixture, training_4d_forward_parity) {
    // C=4, N=2, H=3, W=5 => spatial=15（8 宽向量块 + 7 元素尾部）
    const size_t N = 2, C = 4, H = 3, W = 5;
    const size_t spatial = H * W;
    operators::BatchNormOperator op(C);
    const std::vector<float> gamma = {1.1f, -0.5f, 2.0f, 0.25f};
    const std::vector<float> beta = {0.1f, -0.2f, 0.3f, -0.4f};
    op.parameters()[0]->value().values().assign(gamma.begin(), gamma.end());
    op.parameters()[1]->value().values().assign(beta.begin(), beta.end());

    std::vector<float> x(N * C * spatial);
    for (size_t i = 0; i < x.size(); ++i) {
        x[i] = static_cast<float>((i * 37 + 11) % 23) / 11.0f - 1.0f;
    }
    Tensor input({N, C, H, W}, x);
    auto out_res = op.forward(input);
    DEBUG_EXPECT_TRUE(out_res.ok());
    auto& out = out_res.value();
    DEBUG_EXPECT_EQ(out.ndim(), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(out.dim(0), N);
    DEBUG_EXPECT_EQ(out.dim(1), C);

    std::vector<float> mean, var, inv_std, xhat, y;
    bn_scalar_reference(x, N, C, spatial, gamma, beta, op.eps(), mean, var, inv_std, xhat, y);
    for (size_t i = 0; i < y.size(); ++i) {
        DEBUG_EXPECT_FLOAT_EQ(y[i], out.data()[i], 1e-5f);
    }
    // running 统计按 EMA 更新一次（每训练态前向恰一次）
    DEBUG_EXPECT_EQ(op.running_update_count(), static_cast<std::uint64_t>(1));
    for (size_t c = 0; c < C; ++c) {
        const float exp_rm = (1.0f - op.momentum()) * 0.0f + op.momentum() * mean[c];
        const float exp_rv = (1.0f - op.momentum()) * 1.0f + op.momentum() * var[c];
        DEBUG_EXPECT_FLOAT_EQ(exp_rm, op.running_mean()[c], 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(exp_rv, op.running_var()[c], 1e-6f);
    }
}

DEBUG_TEST_F(bn_op_fixture, training_4d_backward_multi_step) {
    // 连续 3 步训练：每步前向 + 反向，核对 dx/dgamma/dbeta 与 running EMA 累计
    const size_t N = 2, C = 3, H = 4, W = 5;
    const size_t spatial = H * W;
    const size_t per_chan = N * spatial;
    operators::BatchNormOperator op(C);
    const std::vector<float> gamma = {0.8f, 1.3f, -0.6f};
    const std::vector<float> beta = {0.05f, -0.15f, 0.25f};
    op.parameters()[0]->value().values().assign(gamma.begin(), gamma.end());
    op.parameters()[1]->value().values().assign(beta.begin(), beta.end());

    std::vector<float> cum_dgamma(C, 0.0f), cum_dbeta(C, 0.0f);
    std::vector<float> exp_rm(C, 0.0f), exp_rv(C, 1.0f);
    for (size_t step = 0; step < 3; ++step) {
        std::vector<float> x(N * C * spatial), g(N * C * spatial);
        for (size_t i = 0; i < x.size(); ++i) {
            const size_t k = i + step * 7;
            x[i] = static_cast<float>((k * 29 + 5) % 19) / 9.0f - 1.0f;
            g[i] = static_cast<float>((k * 13 + 3) % 17) / 17.0f - 0.5f;
        }
        Tensor input({N, C, H, W}, x);
        auto fw = op.forward(input);
        DEBUG_EXPECT_TRUE(fw.ok());
        std::vector<float> mean, var, inv_std, xhat, y;
        bn_scalar_reference(x, N, C, spatial, gamma, beta, op.eps(), mean, var, inv_std, xhat, y);
        for (size_t i = 0; i < y.size(); ++i) {
            DEBUG_EXPECT_FLOAT_EQ(y[i], fw.value().data()[i], 1e-5f);
        }
        for (size_t c = 0; c < C; ++c) {
            exp_rm[c] = (1.0f - op.momentum()) * exp_rm[c] + op.momentum() * mean[c];
            exp_rv[c] = (1.0f - op.momentum()) * exp_rv[c] + op.momentum() * var[c];
            DEBUG_EXPECT_FLOAT_EQ(exp_rm[c], op.running_mean()[c], 2e-5f);
            DEBUG_EXPECT_FLOAT_EQ(exp_rv[c], op.running_var()[c], 2e-5f);
        }

        Tensor grad({N, C, H, W}, g);
        auto bw = op.backward(grad);
        DEBUG_EXPECT_TRUE(bw.ok());
        auto& dx = bw.value();

        // 参照：dgamma/dbeta 纯累积；dx = gamma*inv_std*(g - mean_g - xhat*mean_gx)
        const float inv_per_chan = 1.0f / static_cast<float>(per_chan);
        for (size_t c = 0; c < C; ++c) {
            float sg = 0.0f, sgx = 0.0f;
            for (size_t n = 0; n < N; ++n) {
                const size_t base = (n * C + c) * spatial;
                for (size_t s = 0; s < spatial; ++s) {
                    sg += g[base + s];
                    sgx += g[base + s] * xhat[base + s];
                }
            }
            cum_dbeta[c] += sg;
            cum_dgamma[c] += sgx;
            const float sum_g = sg * inv_per_chan;
            const float sum_gx = sgx * inv_per_chan;
            for (size_t n = 0; n < N; ++n) {
                const size_t base = (n * C + c) * spatial;
                for (size_t s = 0; s < spatial; ++s) {
                    const size_t idx = base + s;
                    const float expected = gamma[c] * inv_std[c] *
                        (g[idx] - sum_g - xhat[idx] * sum_gx);
                    DEBUG_EXPECT_FLOAT_EQ(expected, dx.data()[idx], 1e-4f);
                }
            }
            DEBUG_EXPECT_FLOAT_EQ(cum_dgamma[c], op.parameters()[0]->grad()[c], 2e-4f);
            DEBUG_EXPECT_FLOAT_EQ(cum_dbeta[c], op.parameters()[1]->grad()[c], 2e-4f);
        }
    }
}

// ==============================================================================
// T8-6：BN 归一化内核的运行时自动分派（标量 / AVX2 / AVX-512 位级对拍）
// ==============================================================================
namespace {

struct bn_kernel_input {
    size_t N = 0, C = 0, spatial = 0;
    std::vector<float> x, mean, var, gamma, beta;
    float eps = 1e-5f;
};

bn_kernel_input make_bn_kernel_input(size_t N, size_t C, size_t spatial) {
    bn_kernel_input in;
    in.N = N;
    in.C = C;
    in.spatial = spatial;
    in.x.resize(N * C * spatial);
    uint32_t state = 0x12345678u;
    auto next = [&state]() {
        state = state * 1664525u + 1013904223u;
        return state;
    };
    for (size_t i = 0; i < in.x.size(); ++i) {
        const int32_t v = static_cast<int32_t>(next() & 0xFFFFu) - 32768;
        in.x[i] = static_cast<float>(v) / 4096.0f;
    }
    in.mean.resize(C);
    in.var.resize(C);
    in.gamma.resize(C);
    in.beta.resize(C);
    for (size_t c = 0; c < C; ++c) {
        const uint32_t r = next();
        in.mean[c] = (static_cast<float>(static_cast<int32_t>(r & 0xFFu)) - 128.0f) / 100.0f;
        in.var[c] = 0.25f + static_cast<float>((r >> 8) & 0xFFu) / 64.0f;
        in.gamma[c] = 0.5f + static_cast<float>((r >> 16) & 0x7Fu) / 64.0f;
        in.beta[c] = (static_cast<float>(static_cast<int32_t>((r >> 23) & 0x7Fu)) - 64.0f) / 50.0f;
    }
    return in;
}

void run_bn_kernel(core::BnNormImpl impl, const bn_kernel_input& in,
                   std::vector<float>& xhat, std::vector<float>& y,
                   std::vector<float>& inv_std) {
    xhat.assign(in.x.size(), 0.0f);
    y.assign(in.x.size(), 0.0f);
    inv_std.assign(in.C, 0.0f);
    core::bn_normalize_affine_with_impl(impl, in.x.data(), xhat.data(), y.data(),
                                        in.N, in.C, in.spatial,
                                        in.mean.data(), in.var.data(),
                                        in.gamma.data(), in.beta.data(),
                                        in.eps, inv_std.data());
}

bool float_bits_equal(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return false;
    if (a.empty()) return true;
    return std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}

} // namespace

DEBUG_TEST_F(bn_op_fixture, simd_dispatch_resolves_by_cpu_capability) {
    auto& cpu = core::CPUDispatch::instance();
    DEBUG_EXPECT_TRUE(cpu.is_initialized());
    const core::BnNormImpl resolved = core::bn_normalize_affine_resolve_impl();
    if (cpu.has_avx512()) {
        DEBUG_EXPECT_EQ(static_cast<int>(resolved),
                        static_cast<int>(core::BnNormImpl::AVX512));
    } else if (cpu.has_avx2()) {
        DEBUG_EXPECT_EQ(static_cast<int>(resolved),
                        static_cast<int>(core::BnNormImpl::AVX2));
    } else {
        DEBUG_EXPECT_EQ(static_cast<int>(resolved),
                        static_cast<int>(core::BnNormImpl::SCALAR));
    }
    DEBUG_EXPECT_TRUE(std::string(core::bn_norm_impl_to_string(core::BnNormImpl::AUTO)) == "AUTO");
    DEBUG_EXPECT_TRUE(std::string(core::bn_norm_impl_to_string(core::BnNormImpl::AVX512)) == "AVX-512");
    DEBUG_EXPECT_TRUE(std::string(core::bn_norm_impl_to_string(core::BnNormImpl::AVX2)) == "AVX2");
    DEBUG_EXPECT_TRUE(std::string(core::bn_norm_impl_to_string(core::BnNormImpl::SCALAR)) == "SCALAR");
}

DEBUG_TEST_F(bn_op_fixture, simd_kernel_paths_bitwise_identical) {
    auto& cpu = core::CPUDispatch::instance();
    DEBUG_EXPECT_TRUE(cpu.is_initialized());
    // spatial 覆盖 16 宽/8 宽完整块与尾部（1/7/8/9/15/16/17/37/64），N 与 C 非 1
    const size_t spatials[] = {1, 7, 8, 9, 15, 16, 17, 37, 64};
    for (size_t si = 0; si < sizeof(spatials) / sizeof(spatials[0]); ++si) {
        const bn_kernel_input in = make_bn_kernel_input(2, 5, spatials[si]);
        std::vector<float> ref_xhat, ref_y, ref_inv;
        run_bn_kernel(core::BnNormImpl::SCALAR, in, ref_xhat, ref_y, ref_inv);

        std::vector<float> auto_xhat, auto_y, auto_inv;
        run_bn_kernel(core::BnNormImpl::AUTO, in, auto_xhat, auto_y, auto_inv);
        DEBUG_EXPECT_TRUE(float_bits_equal(ref_xhat, auto_xhat));
        DEBUG_EXPECT_TRUE(float_bits_equal(ref_y, auto_y));
        DEBUG_EXPECT_TRUE(float_bits_equal(ref_inv, auto_inv));

#if defined(__AVX2__) || (defined(_MSC_VER) && defined(__AVX__))
        if (cpu.has_avx2()) {
            std::vector<float> vxhat, vy, vinv;
            run_bn_kernel(core::BnNormImpl::AVX2, in, vxhat, vy, vinv);
            DEBUG_EXPECT_TRUE(float_bits_equal(ref_xhat, vxhat));
            DEBUG_EXPECT_TRUE(float_bits_equal(ref_y, vy));
            DEBUG_EXPECT_TRUE(float_bits_equal(ref_inv, vinv));
        }
#endif
#if defined(_MSC_VER) || defined(__AVX512F__)
        if (cpu.has_avx512()) {
            std::vector<float> vxhat, vy, vinv;
            run_bn_kernel(core::BnNormImpl::AVX512, in, vxhat, vy, vinv);
            DEBUG_EXPECT_TRUE(float_bits_equal(ref_xhat, vxhat));
            DEBUG_EXPECT_TRUE(float_bits_equal(ref_y, vy));
            DEBUG_EXPECT_TRUE(float_bits_equal(ref_inv, vinv));
        }
#endif
    }

    // 特殊有限值：负零、次正规、大幅值；三路结果逐位一致
    bn_kernel_input special = make_bn_kernel_input(1, 4, 33);
    special.x[0] = -0.0f;
    special.x[1] = 1.0e-40f;
    special.x[2] = 1.0e30f;
    special.x[3] = -1.0e30f;
    special.x[4] = 0.0f;
    special.x[32] = -1.0e-38f;
    std::vector<float> ref_xhat, ref_y, ref_inv;
    run_bn_kernel(core::BnNormImpl::SCALAR, special, ref_xhat, ref_y, ref_inv);
    std::vector<float> auto_xhat, auto_y, auto_inv;
    run_bn_kernel(core::BnNormImpl::AUTO, special, auto_xhat, auto_y, auto_inv);
    DEBUG_EXPECT_TRUE(float_bits_equal(ref_xhat, auto_xhat));
    DEBUG_EXPECT_TRUE(float_bits_equal(ref_y, auto_y));
#if defined(__AVX2__) || (defined(_MSC_VER) && defined(__AVX__))
    if (cpu.has_avx2()) {
        std::vector<float> vxhat, vy, vinv;
        run_bn_kernel(core::BnNormImpl::AVX2, special, vxhat, vy, vinv);
        DEBUG_EXPECT_TRUE(float_bits_equal(ref_xhat, vxhat));
        DEBUG_EXPECT_TRUE(float_bits_equal(ref_y, vy));
    }
#endif
#if defined(_MSC_VER) || defined(__AVX512F__)
    if (cpu.has_avx512()) {
        std::vector<float> vxhat, vy, vinv;
        run_bn_kernel(core::BnNormImpl::AVX512, special, vxhat, vy, vinv);
        DEBUG_EXPECT_TRUE(float_bits_equal(ref_xhat, vxhat));
        DEBUG_EXPECT_TRUE(float_bits_equal(ref_y, vy));
    }
#endif
}

DEBUG_TEST_F(bn_op_fixture, simd_kernel_guards_deterministic) {
    // 空维度 / 空指针静默返回（不触碰输出）
    std::vector<float> xhat(4, 1.0f), y(4, 2.0f), inv(2, 3.0f);
    const float x[4] = {1.0f, 2.0f, 3.0f, 4.0f};
    const float mean[2] = {0.0f, 0.0f};
    const float var[2] = {1.0f, 1.0f};
    const float gamma[2] = {1.0f, 1.0f};
    const float beta[2] = {0.0f, 0.0f};
    core::bn_normalize_affine(x, xhat.data(), y.data(), 0, 2, 2,
                              mean, var, gamma, beta, 1e-5f, inv.data());
    DEBUG_EXPECT_FLOAT_EQ(xhat[0], 1.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(y[0], 2.0f, 0.0f);
    core::bn_normalize_affine(x, nullptr, y.data(), 1, 2, 2,
                              mean, var, gamma, beta, 1e-5f, inv.data());
    DEBUG_EXPECT_FLOAT_EQ(y[0], 2.0f, 0.0f);
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    // T8-6：初始化运行时 CPU 能力缓存，使 BN 归一化内核走自动分派路径
    AI::neural_network::core::CPUDispatch::instance().init();
    return debug::test::run_all_tests();
}