// test_gl_layer_consistency.cpp —— 逐层 GL vs CPU 数值一致性矩阵（最终验收测试）
//
// 依据 spec [S6]：逐层对拍各算子 forward/backward 数值（阈值 <1e-4），
// 替代 test_yolov8 作为最终验收；test_yolov8 降级为辅助冒烟测试。
//
// 当前用例：
//   - batchnorm_forward_batch_stats（Task 2）：GL batch stats + normalized + running 更新 vs CPU
//   - conv_gpu_resident_running_stats（Task 2 in-scope 修复）：C2F 常驻路径 conv 级 running stats 更新 + GPU 缓存回传 + 最终激活输出全链对拍
//   - activation_backward_relu6 / silu / 全激活类型（Task 3）：GPU activation backward vs CPU activate_der(y)
//
// 后续任务（P4-P7）将在此文件中逐个添加各算子的 GL vs CPU 对拍用例。

#include <debug/test.hpp>
#include "rhi/force_register_all.h"
#include "AI/network/Compatible/compatible_gpu_backend.h"
#include "AI/network/layers/conv_layer.h"
#include "AI/network/layers/norm_layer.h"
#include "message/print.hpp"
#include <vector>
#include <cmath>
#include <string>
#include <algorithm>
#include <cstdint>

// ── 一致性测试夹具：初始化 GL 上下文（无 GPU 时打印 SKIP 提示，不崩溃） ──
class consistency_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        // 强制 GL 后端（本测试意图是 GL vs CPU 对拍；默认自动选后端会落到 DX12）
        AI::network::compatible::compatible_gpu_config cfg;
        cfg.preferred_backend = AI::network::gpu::gpu_backend_type::opengl;
        AI::network::compatible::compatible_gpu_manager::instance().initialize(cfg);
        gpu_ready_ = AI::network::compatible::compatible_gpu_manager::instance().is_gpu_available();
        if (!gpu_ready_) {
            print(MES::_war, "[consistency] GPU 不可用，GPU 对拍用例将 SKIP（当前仅骨架/占位用例）");
        }
    }

    bool gpu_ready_ = false;
};

namespace {
using namespace AI::network;

// 数值比较：max abs diff + 均方根误差，返回是否 < tolerance
// 失败时报告差值最大元素的下标与两值（便于定位数值偏差来源）
bool gl_consistency_assert_close(const std::vector<float>& actual,
                                 const std::vector<float>& expected,
                                 float tolerance, const std::string& label) {
    if (actual.size() != expected.size()) {
        print(MES::_err, "[consistency] {} 尺寸不匹配: {} vs {}", label, actual.size(), expected.size());
        return false;
    }
    float max_diff = 0.0f, sum_sq = 0.0f;
    size_t max_idx = 0;
    for (size_t i = 0; i < actual.size(); ++i) {
        float d = std::fabs(actual[i] - expected[i]);
        if (d > max_diff) {
            max_diff = d;
            max_idx = i;
        }
        sum_sq += d * d;
    }
    float rmse = std::sqrt(sum_sq / static_cast<float>(actual.size()));
    bool ok = max_diff < tolerance;
    if (!ok) {
        print(MES::_err, "[consistency] {} 超出容差: max_diff={:.6e} rmse={:.6e} (tol={}) idx={} actual={} expected={}",
              label, max_diff, rmse, tolerance, max_idx, actual[max_idx], expected[max_idx]);
    } else {
        print(MES::_log, "[consistency] {} max_diff={:.6e} rmse={:.6e} (tol={})", label, max_diff, rmse, tolerance);
    }
    return ok;
}

// 随机输入生成（固定种子，可复现）
std::vector<float> make_random(size_t n, float scale = 1.0f, uint32_t seed = 42) {
    std::vector<float> v(n);
    uint32_t s = seed;
    for (auto& x : v) {
        s = s * 1664525u + 1013904223u;
        x = scale * (static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f - 0.5f);
    }
    return v;
}
} // namespace

// ── BN forward 一致性：batch stats + normalized + running 更新（Task 2） ──
DEBUG_TEST_F(consistency_fixture, batchnorm_forward_batch_stats) {
    if (!gpu_ready_) return;  // 无 GPU 时 SKIP

    constexpr int B = 2, C = 4, H = 4, W = 4;
    const int spatial = H * W;
    const int count = B * C * spatial;
    const float eps = 1e-5f;
    const float momentum = 0.1f;

    // 随机输入（batch=2, C=4, H=W=4）
    auto input = make_random(count);

    // ── CPU 参考（norm_layer.cpp:42-84）：batch stats + running 指数滑动 ──
    layers::batch_norm_layer bn(C, momentum, eps);
    bn.set_training(true);
    // 记录 running 初始值（forward 内部会用 momentum 更新）
    std::vector<float> init_running_mean(bn.running_mean.begin(), bn.running_mean.end());
    std::vector<float> init_running_var(bn.running_var.begin(), bn.running_var.end());
    core::aligned_vector<float> input_aligned(input.begin(), input.end());
    bn.forward(input_aligned, B, spatial);
    std::vector<float> cpu_normalized(bn.normalized.begin(), bn.normalized.end());
    std::vector<float> cpu_output(bn.output.begin(), bn.output.end());
    std::vector<float> cpu_running_mean(bn.running_mean.begin(), bn.running_mean.end());
    std::vector<float> cpu_running_var(bn.running_var.begin(), bn.running_var.end());

    // ── GL 实际：BATCH_STATS_FORWARD_GL + bn_output 重建 ──
    auto& gpu_mgr = compatible::compatible_gpu_manager::instance();
    auto& fwd = gpu_mgr.get_forward_dispatcher();

    auto input_gpu = fwd.upload_tensor(input);
    auto gamma_gpu = fwd.upload_tensor(std::vector<float>(bn.gamma.begin(), bn.gamma.end()));
    auto beta_gpu = fwd.upload_tensor(std::vector<float>(bn.beta.begin(), bn.beta.end()));
    auto mean_gpu = fwd.upload_tensor(std::vector<float>(C, 0.0f));
    auto var_gpu = fwd.upload_tensor(std::vector<float>(C, 0.0f));
    auto std_gpu = fwd.upload_tensor(std::vector<float>(C, 0.0f));
    auto norm_gpu = fwd.upload_tensor(std::vector<float>(count, 0.0f));
    auto out_gpu = fwd.upload_tensor(std::vector<float>(count, 0.0f));
    DEBUG_EXPECT_TRUE(input_gpu.ok() && gamma_gpu.ok() && beta_gpu.ok() && mean_gpu.ok()
                      && var_gpu.ok() && std_gpu.ok() && norm_gpu.ok() && out_gpu.ok());
    if (!norm_gpu.ok()) return;

    auto stats_r = fwd.dispatch_batch_stats_forward(
        input_gpu.value(), mean_gpu.value(), var_gpu.value(), std_gpu.value(), norm_gpu.value(),
        C, count, spatial, B, eps);
    DEBUG_EXPECT_TRUE(stats_r.ok());
    if (!stats_r.ok()) return;

    auto out_r = fwd.dispatch_bn_output_gpu(
        norm_gpu.value(), gamma_gpu.value(), beta_gpu.value(), out_gpu.value(),
        C, count, spatial);
    DEBUG_EXPECT_TRUE(out_r.ok());
    if (!out_r.ok()) return;

    // ── 下载 GPU 产物 ──
    std::vector<float> gpu_normalized, gpu_output, gpu_mean, gpu_var;
    DEBUG_EXPECT_TRUE(fwd.download_tensor(norm_gpu.value(), gpu_normalized).ok());
    DEBUG_EXPECT_TRUE(fwd.download_tensor(out_gpu.value(), gpu_output).ok());
    DEBUG_EXPECT_TRUE(fwd.download_tensor(mean_gpu.value(), gpu_mean).ok());
    DEBUG_EXPECT_TRUE(fwd.download_tensor(var_gpu.value(), gpu_var).ok());

    // ── 断言 1/2：normalized 与 CPU <1e-4 ──
    DEBUG_EXPECT_TRUE(gl_consistency_assert_close(gpu_normalized, cpu_normalized, 1e-4f, "BN normalized"));
    // 断言：BN 输出（gamma*normalized+beta）与 CPU <1e-4
    DEBUG_EXPECT_TRUE(gl_consistency_assert_close(gpu_output, cpu_output, 1e-4f, "BN output"));

    // ── 断言 3：batch stats（mean/var）与 CPU 逐通道对拍 ──
    std::vector<float> cpu_mean(C, 0.0f), cpu_var(C, 0.0f);
    for (int f = 0; f < C; ++f) {
        float sum = 0.0f;
        for (int b = 0; b < B; ++b)
            for (int s = 0; s < spatial; ++s)
                sum += input[b * C * spatial + f * spatial + s];
        cpu_mean[f] = sum / static_cast<float>(B * spatial);
        float sum_sq = 0.0f;
        for (int b = 0; b < B; ++b)
            for (int s = 0; s < spatial; ++s) {
                float d = input[b * C * spatial + f * spatial + s] - cpu_mean[f];
                sum_sq += d * d;
            }
        cpu_var[f] = sum_sq / static_cast<float>(B * spatial);
    }
    DEBUG_EXPECT_TRUE(gl_consistency_assert_close(gpu_mean, cpu_mean, 1e-4f, "BN batch mean"));
    DEBUG_EXPECT_TRUE(gl_consistency_assert_close(gpu_var, cpu_var, 1e-4f, "BN batch var"));

    // ── 断言 4：running stats 更新值与 CPU <1e-4 ──
    // GPU 侧以初始 running 值 + GPU batch stats 做指数滑动（momentum=0.1），
    // 与 CPU forward 内部的更新（norm_layer.cpp:74-77）完全同时序
    std::vector<float> gpu_running_mean(C), gpu_running_var(C);
    for (int f = 0; f < C; ++f) {
        gpu_running_mean[f] = (1.0f - momentum) * init_running_mean[f] + momentum * gpu_mean[f];
        gpu_running_var[f]  = (1.0f - momentum) * init_running_var[f]  + momentum * gpu_var[f];
    }
    DEBUG_EXPECT_TRUE(gl_consistency_assert_close(gpu_running_mean, cpu_running_mean, 1e-4f, "BN running_mean 更新"));
    DEBUG_EXPECT_TRUE(gl_consistency_assert_close(gpu_running_var, cpu_running_var, 1e-4f, "BN running_var 更新"));
}

// ── conv 级 GPU 常驻 forward：running stats 更新 + GPU 缓存回传（Spec S3.1 修复） ──
// 覆盖 C2F GPU 常驻路径（conv2d_layer::forward_gpu_resident，c2f_layer.h 调用）：
// 训练语义下 forward 后必须与 CPU 同时序更新 bn->running_mean/var（momentum 取自该层 BN），
// 并原地回传该层 GPU 缓存的 running mean/var（yolov8_network.h:2321-2339 同机制）
// 注：batch=1（与 test_yolov8 验收配置一致）；batch>1 时 conv fused shader 缺少 batch 维度
//     属既有缺陷（仅计算 batch 0），不在本次 running stats 修复范围内
DEBUG_TEST_F(consistency_fixture, conv_gpu_resident_running_stats) {
    if (!gpu_ready_) return;  // 无 GPU 时 SKIP

    constexpr int B = 1, IC = 2, OC = 3, H = 4, W = 4;
    const float eps = 1e-5f;
    const float momentum = 0.1f;

    // 确定性权重/gamma/beta（避免 init_weights 的随机设备影响可复现性）
    auto weight_data = make_random(static_cast<size_t>(OC) * IC, 0.3f, 123);
    auto gamma_data = make_random(OC, 0.5f, 456);
    auto beta_data = make_random(OC, 0.5f, 789);

    // GPU 目标 conv（1x1 conv + BN，训练语义）
    layers::conv2d_layer conv(IC, OC, 1, 1, 0, core::_RELU);
    conv.set_input_shape(H, W);
    conv.enable_bn(momentum, eps);
    conv.bn->set_training(true);
    std::copy(weight_data.begin(), weight_data.end(), conv.weights.begin());
    std::copy(gamma_data.begin(), gamma_data.end(), conv.bn->gamma.begin());
    std::copy(beta_data.begin(), beta_data.end(), conv.bn->beta.begin());
    // running 初始值（构造函数默认 mean=0/var=1），记录供 CPU 参考层复用
    std::vector<float> init_running_mean(conv.bn->running_mean.begin(), conv.bn->running_mean.end());
    std::vector<float> init_running_var(conv.bn->running_var.begin(), conv.bn->running_var.end());

    // CPU 参考 conv（同权重/同 gamma/beta/同初始 running）
    layers::conv2d_layer ref(IC, OC, 1, 1, 0, core::_RELU);
    ref.set_input_shape(H, W);
    ref.enable_bn(momentum, eps);
    ref.bn->set_training(true);
    std::copy(weight_data.begin(), weight_data.end(), ref.weights.begin());
    std::copy(gamma_data.begin(), gamma_data.end(), ref.bn->gamma.begin());
    std::copy(beta_data.begin(), beta_data.end(), ref.bn->beta.begin());
    std::copy(init_running_mean.begin(), init_running_mean.end(), ref.bn->running_mean.begin());
    std::copy(init_running_var.begin(), init_running_var.end(), ref.bn->running_var.begin());

    auto& gpu_mgr = compatible::compatible_gpu_manager::instance();
    auto& fwd = gpu_mgr.get_forward_dispatcher();

    auto input = make_random(B * IC * H * W, 1.0f, 321);
    auto input_gpu = fwd.upload_tensor(input);
    auto w_gpu = fwd.upload_tensor(std::vector<float>(conv.weights.begin(), conv.weights.end()));
    auto b_gpu = fwd.upload_tensor(std::vector<float>(conv.bias.begin(), conv.bias.end()));  // BN 幽灵参数全 0
    auto g_gpu = fwd.upload_tensor(std::vector<float>(conv.bn->gamma.begin(), conv.bn->gamma.end()));
    auto bt_gpu = fwd.upload_tensor(std::vector<float>(conv.bn->beta.begin(), conv.bn->beta.end()));
    auto mean_gpu = fwd.upload_tensor(init_running_mean);  // 该层 running mean 的 GPU 缓存
    auto var_gpu = fwd.upload_tensor(init_running_var);    // 该层 running var 的 GPU 缓存
    DEBUG_EXPECT_TRUE(input_gpu.ok() && w_gpu.ok() && b_gpu.ok() && g_gpu.ok()
                      && bt_gpu.ok() && mean_gpu.ok() && var_gpu.ok());
    if (!mean_gpu.ok()) return;

    auto out_gpu = conv.forward_gpu_resident(
        input_gpu.value(), B, fwd, w_gpu.value(), b_gpu.value(),
        true, g_gpu.value(), bt_gpu.value(), mean_gpu.value(), var_gpu.value(), eps);
    DEBUG_EXPECT_TRUE(out_gpu.ok());
    if (!out_gpu.ok()) return;

    // CPU 参考 forward（训练语义：内部更新 running stats）
    core::aligned_vector<float> input_aligned(input.begin(), input.end());
    ref.forward_cpu(input_aligned, B, 1);

    // 断言 1：GPU pre-BN GEMM 输出与 CPU GEMM 一致（1x1 conv，无 bias）
    std::vector<float> gpu_gemm;
    DEBUG_EXPECT_TRUE(fwd.download_tensor(conv.gemm_pre_bn_gpu, gpu_gemm).ok());
    std::vector<float> cpu_gemm(B * OC * H * W, 0.0f);
    for (int b = 0; b < B; ++b)
        for (int oc = 0; oc < OC; ++oc)
            for (int s = 0; s < H * W; ++s) {
                float sum = 0.0f;
                for (int ic = 0; ic < IC; ++ic)
                    sum += conv.weights[oc * IC + ic] * input[b * IC * H * W + ic * H * W + s];
                cpu_gemm[b * OC * H * W + oc * H * W + s] = sum;
            }
    DEBUG_EXPECT_TRUE(gl_consistency_assert_close(gpu_gemm, cpu_gemm, 1e-4f, "conv_gpu pre-BN GEMM"));

    // 断言 2：GPU 路径更新后的 running_mean/var 与 CPU 同时序 <1e-4
    std::vector<float> gpu_running_mean(conv.bn->running_mean.begin(), conv.bn->running_mean.end());
    std::vector<float> gpu_running_var(conv.bn->running_var.begin(), conv.bn->running_var.end());
    std::vector<float> cpu_running_mean(ref.bn->running_mean.begin(), ref.bn->running_mean.end());
    std::vector<float> cpu_running_var(ref.bn->running_var.begin(), ref.bn->running_var.end());
    DEBUG_EXPECT_TRUE(gl_consistency_assert_close(gpu_running_mean, cpu_running_mean, 1e-4f, "conv_gpu running_mean 更新"));
    DEBUG_EXPECT_TRUE(gl_consistency_assert_close(gpu_running_var, cpu_running_var, 1e-4f, "conv_gpu running_var 更新"));

    // 断言 3：GPU 缓存 running mean/var 已原地回传（与层内 running 完全一致）
    std::vector<float> cache_mean, cache_var;
    DEBUG_EXPECT_TRUE(fwd.download_tensor(mean_gpu.value(), cache_mean).ok());
    DEBUG_EXPECT_TRUE(fwd.download_tensor(var_gpu.value(), cache_var).ok());
    DEBUG_EXPECT_TRUE(gl_consistency_assert_close(cache_mean, gpu_running_mean, 1e-5f, "conv_gpu running_mean GPU缓存回传"));
    DEBUG_EXPECT_TRUE(gl_consistency_assert_close(cache_var, gpu_running_var, 1e-5f, "conv_gpu running_var GPU缓存回传"));

    // 断言 4：最终激活输出（GEMM→BN(batch stats)→ReLU 全链）与 CPU forward 一致
    // 若 pass3 归一化误绑 running stats（本类 bug 的典型形态），batch stats 与 running
    // 初始值（mean=0/var=1）差异显著，此断言立即捕获；gemm/running 断言不覆盖该环节
    std::vector<float> gpu_output;
    DEBUG_EXPECT_TRUE(fwd.download_tensor(out_gpu.value(), gpu_output).ok());
    std::vector<float> ref_output(ref.output.begin(), ref.output.end());
    DEBUG_EXPECT_TRUE(gl_consistency_assert_close(gpu_output, ref_output, 1e-4f, "conv_gpu 最终激活输出"));
}

// ── 辅助：GPU activation backward 对拍 CPU activate_der（输入为激活后输出 y） ──
// 调用 gpu_backward_dispatcher::dispatch_activation_backward(y, g, grad_in, n, act_type)，
// 与 CPU activate_der(y)（activate.h:36-55）逐元素对拍（grad_output 全 1）
bool run_activation_backward_check(AI::network::gpu::gpu_backward_dispatcher& bwd,
                                   const std::vector<float>& y,
                                   int act_type,
                                   const std::vector<float>& expected,
                                   const std::string& label) {
    std::vector<float> grad_out(y.size(), 1.0f);
    std::vector<float> grad_in;
    auto r = bwd.dispatch_activation_backward(y, grad_out, grad_in,
                                              static_cast<int>(y.size()), act_type);
    if (!r.ok()) {
        print(MES::_err, "[consistency] {} GPU dispatch 失败: {}", label, r.error_string());
        return false;
    }
    return gl_consistency_assert_close(grad_in, expected, 1e-6f, label);
}

// ── activation backward：ReLU6 上界语义（Task 3） ──
// CPU activate.h:38 导数 (y>0 && y<6)?1:0；输入为激活后输出 y（含 y>=6 上界边界）
DEBUG_TEST_F(consistency_fixture, activation_backward_relu6) {
    if (!gpu_ready_) return;  // 无 GPU 时 SKIP

    auto& bwd = compatible::compatible_gpu_manager::instance().get_backward_dispatcher();
    std::vector<float> y = { -2.0f, -0.5f, 0.0f, 0.5f, 5.9f, 6.0f, 7.0f };
    std::vector<float> expected = { 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f };
    DEBUG_EXPECT_TRUE(run_activation_backward_check(bwd, y, static_cast<int>(core::_RELU),
                                                    expected, "activation_backward relu6"));
}

// ── activation backward：SiLU 近似导数（Task 3） ──
// CPU activate.h:43-52 近似：|y|<1e-6 → 0.5，否则 → 1.0；输入为激活后输出 y（含 |y|<1e-6 边界）
DEBUG_TEST_F(consistency_fixture, activation_backward_silu) {
    if (!gpu_ready_) return;  // 无 GPU 时 SKIP

    auto& bwd = compatible::compatible_gpu_manager::instance().get_backward_dispatcher();
    // |y| < 1e-6 → 0.5（y=-1e-7/0/+1e-7），其余 → 1.0
    std::vector<float> y = { -1e-7f, 0.0f, 1e-7f, 0.5f, 5.0f, -3.0f };
    std::vector<float> expected = { 0.5f, 0.5f, 0.5f, 1.0f, 1.0f, 1.0f };
    DEBUG_EXPECT_TRUE(run_activation_backward_check(bwd, y, static_cast<int>(core::_SWISH),
                                                    expected, "activation_backward silu"));
}

// ── activation backward：全激活类型对拍 CPU activate_der ──
// SIGMOID/TANH/LEAKY/LINEAR 输入同样为激活后输出 y（CPU activate.h:39-41 语义）
DEBUG_TEST_F(consistency_fixture, activation_backward_all_types) {
    if (!gpu_ready_) return;  // 无 GPU 时 SKIP

    auto& bwd = compatible::compatible_gpu_manager::instance().get_backward_dispatcher();

    // SIGMOID: y*(1-y)，y∈(0,1)
    {
        std::vector<float> y = { 0.1f, 0.5f, 0.9f };
        std::vector<float> expected = { 0.09f, 0.25f, 0.09f };
        DEBUG_EXPECT_TRUE(run_activation_backward_check(bwd, y, static_cast<int>(core::_SIGMOID),
                                                        expected, "activation_backward sigmoid"));
    }
    // TANH: 1-y*y，y∈(-1,1)
    {
        std::vector<float> y = { -0.9f, 0.0f, 0.9f };
        std::vector<float> expected = { 0.19f, 1.0f, 0.19f };
        DEBUG_EXPECT_TRUE(run_activation_backward_check(bwd, y, static_cast<int>(core::_TANH),
                                                        expected, "activation_backward tanh"));
    }
    // LEAKY_RELU: y>0 → 1，否则 → alpha(0.01)
    {
        std::vector<float> y = { 1.0f, -0.5f, 0.0f };
        std::vector<float> expected = { 1.0f, 0.01f, 0.01f };
        DEBUG_EXPECT_TRUE(run_activation_backward_check(bwd, y, static_cast<int>(core::_LEAKY_RELU),
                                                        expected, "activation_backward leaky_relu"));
    }
    // LINEAR: 梯度直通
    {
        std::vector<float> y = { -2.0f, 3.0f, 7.0f };
        std::vector<float> expected = { 1.0f, 1.0f, 1.0f };
        DEBUG_EXPECT_TRUE(run_activation_backward_check(bwd, y, static_cast<int>(core::_LINEAR),
                                                        expected, "activation_backward linear"));
    }
}

// ── 主函数：解析框架参数并运行全部用例 ──
int main(int argc, char** argv) {
    // 统一注册所有可用 RHI 后端（OpenGL / DirectX12）
    int n = rhi::force_register_all();
    print(MES::_inf, "[consistency] 已注册 {} 个 GPU 后端", n);

    auto config = debug::test::init(&argc, argv);
    print(MES::_inf, "=== GL 逐层一致性测试矩阵（骨架） ===");
    return debug::test::run_all_tests(config);
}
