// test_gl_layer_consistency.cpp —— 逐层 GL vs CPU 数值一致性矩阵（最终验收测试）
//
// 依据 spec [S6]：逐层对拍各算子 forward/backward 数值（阈值 <1e-4），
// 替代 test_yolov8 作为最终验收；test_yolov8 降级为辅助冒烟测试。
//
// 当前用例：
//   - batchnorm_forward_batch_stats（Task 2）：GL batch stats + normalized + running 更新 vs CPU
//   - activation_backward_relu6（Task 1 占位）：故意失败，驱动 Task 3 修复
//
// 后续任务（P3-P7）将在此文件中逐个添加各算子的 GL vs CPU 对拍用例。

#include <debug/test.hpp>
#include "rhi/force_register_all.h"
#include "AI/network/Compatible/compatible_gpu_backend.h"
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

// ── 占位用例：activation backward（当前预期失败 → 后续任务接入 GPU 实现后修复） ──
DEBUG_TEST_F(consistency_fixture, activation_backward_relu6) {
    // 输入含 x>=6 边界值，验证 ReLU6 上界语义
    std::vector<float> x = { -2.0f, -0.5f, 0.0f, 0.5f, 5.9f, 6.0f, 7.0f };
    std::vector<float> g = { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
    // CPU 参考：activate.h 导数 (y>0 && y<6)?1:0
    std::vector<float> expected = { 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f };
    // 占位：等 activation backward GPU 实现接入后替换为真实对拍断言
    print(MES::_err, "[consistency] activation_backward_relu6 占位：等待 activation backward GPU 实现接入");
    DEBUG_EXPECT_TRUE(false);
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
