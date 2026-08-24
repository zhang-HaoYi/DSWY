// test_backward_batch_split.cpp — 验证 conv2d backward batch>1 切分修复
//
// 测试名称：backward_batch_split_consistency
//
// 测试逻辑：
//   1. 初始化 GPU 后端（DX12 或 GL）
//   2. 创建 conv2d 参数（IC=3→OC=16, 3x3, stride=1, padding=1）
//   3. 构造 batch_size=2 的输入和梯度（固定随机种子）
//   4. 用 GPU dispatch_conv2d_backward_gpu(batch=2) 计算 backward
//   5. 用 CPU 参考实现（逐 batch）计算 backward
//   6. 对比 dw、db、grad_input，验证 GPU batch splitting 结果与 CPU 一致
//
// 用法：
//   test_backward_batch_split

#include "AI/network/gpu/gpu_backend.h"
#include "AI/network/gpu/gpu_backward_dispatcher.h"
#include "AI/network/Compatible/compatible_gpu_backend.h"
#include "rhi/force_register_all.h"
#include <iostream>
#include <vector>
#include <cmath>
#include <random>
#include <iomanip>
#include <cstdio>

using namespace AI::network::gpu;

// ── 辅助：伪随机数据 ──
static void fill_random(std::vector<float>& v, unsigned seed = 42) {
    unsigned state = seed;
    for (auto& x : v) {
        state = state * 1103515245 + 12345;
        x = static_cast<float>(static_cast<int>((state >> 16) & 0x7FFF)) / 32768.0f - 0.5f;
    }
}

// ── 辅助：比较 float 向量（绝对+相对容差）──
static bool approx_equal(const std::vector<float>& a, const std::vector<float>& b,
                          float atol = 1e-3f, float rtol = 1e-3f,
                          const char* name = "") {
    if (a.size() != b.size()) {
        std::cerr << "  [" << name << "] SIZE MISMATCH: " << a.size() << " vs " << b.size() << std::endl;
        return false;
    }
    float max_diff = 0.0f;
    size_t worst_idx = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        float diff = std::abs(a[i] - b[i]);
        float scale = std::max(std::abs(a[i]), std::abs(b[i]));
        if (diff > max_diff) { max_diff = diff; worst_idx = i; }
        if (diff > atol + rtol * scale) {
            std::cerr << "  [" << name << "] MISMATCH @ idx=" << i
                      << " cpu=" << a[i] << " gpu=" << b[i]
                      << " diff=" << diff << " (atol=" << atol << " rtol=" << rtol << ")" << std::endl;
            return false;
        }
    }
    std::cout << "  [" << name << "] PASS  max_diff=" << std::scientific << std::setprecision(4) << max_diff
              << " @idx=" << worst_idx << std::fixed << std::setprecision(6) << std::endl;
    return true;
}

// ── CPU 参考 backward 实现（标准 im2col-free 版本，处理所有 batch）──
static void cpu_conv2d_backward(
    const std::vector<float>& input,      // [B, IC, IH, IW]
    const std::vector<float>& weights,    // [OC, IC, K, K]
    const std::vector<float>& grad_output, // [B, OC, OH, OW]
    std::vector<float>& grad_input,       // [B, IC, IH, IW]  output
    std::vector<float>& grad_weights,     // [OC, IC, K, K]   output
    std::vector<float>& grad_bias,        // [OC]              output
    int batch, int in_channels, int out_channels,
    int height, int width, int kernel_size, int stride, int padding,
    int out_height, int out_width)
{
    grad_input.assign(batch * in_channels * height * width, 0.0f);
    grad_weights.assign(out_channels * in_channels * kernel_size * kernel_size, 0.0f);
    grad_bias.assign(out_channels, 0.0f);

    for (int b = 0; b < batch; ++b) {
        for (int oc = 0; oc < out_channels; ++oc) {
            for (int oy = 0; oy < out_height; ++oy) {
                for (int ox = 0; ox < out_width; ++ox) {
                    float g = grad_output[((b * out_channels + oc) * out_height + oy) * out_width + ox];

                    // grad_bias
                    grad_bias[oc] += g;

                    for (int ic = 0; ic < in_channels; ++ic) {
                        for (int ky = 0; ky < kernel_size; ++ky) {
                            for (int kx = 0; kx < kernel_size; ++kx) {
                                int in_y = oy * stride + ky - padding;
                                int in_x = ox * stride + kx - padding;
                                if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                                    int in_idx = ((b * in_channels + ic) * height + in_y) * width + in_x;
                                    int w_idx = ((oc * in_channels + ic) * kernel_size + ky) * kernel_size + kx;
                                    // grad_input
                                    grad_input[in_idx] += g * weights[w_idx];
                                    // grad_weights
                                    grad_weights[w_idx] += input[in_idx] * g;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    // 平均梯度（与 GPU batch-split 路径一致）
    for (auto& v : grad_weights) v /= static_cast<float>(batch);
    for (auto& v : grad_bias) v /= static_cast<float>(batch);
}

// ══════════════════════════════════════════════════════════════════════════════
// 测试：backward_batch_split_consistency
// ══════════════════════════════════════════════════════════════════════════════

static int test_backward_batch_split_consistency() {
    std::cout << "\n=== backward_batch_split_consistency ===" << std::endl;
    int failures = 0;

    // conv2d 参数
    const int IC = 3, OC = 16, K = 3, S = 1, P = 1;
    const int H = 8, W = 8;
    const int OH = H, OW = W;  // stride=1, padding=1 → SAME
    const int batch_size = 2;

    // 生成随机数据
    std::vector<float> input(batch_size * IC * H * W);
    std::vector<float> weights(OC * IC * K * K);
    std::vector<float> grad_output(batch_size * OC * OH * OW);
    fill_random(input, 42);
    fill_random(weights, 123);
    fill_random(grad_output, 456);

    // CPU 参考
    std::vector<float> cpu_din, cpu_dw, cpu_db;
    cpu_conv2d_backward(input, weights, grad_output,
                        cpu_din, cpu_dw, cpu_db,
                        batch_size, IC, OC, H, W, K, S, P, OH, OW);

    std::cout << "  CPU reference computed. "
              << "  din_size=" << cpu_din.size()
              << "  dw_size=" << cpu_dw.size()
              << "  db_size=" << cpu_db.size() << std::endl;

    // GPU（通过 compatible_gpu_manager + backward dispatcher）
    auto& gpu_mgr = AI::network::compatible::compatible_gpu_manager::instance();
    if (!gpu_mgr.is_initialized()) {
        std::cout << "  GPU not available, SKIP" << std::endl;
        return 0;
    }

    auto& bwd_disp = gpu_mgr.get_backward_dispatcher();
    if (!bwd_disp.is_ready()) {
        std::cout << "  GPU backward dispatcher not ready, SKIP" << std::endl;
        return 0;
    }

    // 创建 GPU tensor 并上传
    auto input_buf = bwd_disp.create_and_upload_cached(input);
    auto weights_buf = bwd_disp.create_and_upload_cached(weights);
    auto grad_out_buf = bwd_disp.create_and_upload_cached(grad_output);

    if (!input_buf.ok() || !weights_buf.ok() || !grad_out_buf.ok()) {
        std::cout << "  GPU upload failed, SKIP" << std::endl;
        return 0;
    }

    // 调用 dispatch_conv2d_backward_gpu(batch=2) — 触发 batch 切分
    std::cout << "  Dispatching GPU backward with batch=" << batch_size << " (should trigger batch splitting)..." << std::endl;

    auto result = bwd_disp.dispatch_conv2d_backward_gpu(
        input_buf.value(), weights_buf.value(), grad_out_buf.value(),
        batch_size, IC, OC, H, W, K, S, P, OH, OW);

    if (!result.ok()) {
        std::cerr << "  GPU backward failed: " << result.error_string() << std::endl;
        return 1;
    }

    // 下载 GPU 结果
    std::vector<float> gpu_din, gpu_dw, gpu_db;
    bwd_disp.download_tensor(result.value().grad_input, gpu_din);
    bwd_disp.download_tensor(result.value().grad_weights, gpu_dw);
    bwd_disp.download_tensor(result.value().grad_bias, gpu_db);

    std::cout << "  GPU result downloaded. "
              << "  din_size=" << gpu_din.size()
              << "  dw_size=" << gpu_dw.size()
              << "  db_size=" << gpu_db.size() << std::endl;

    // 对比 grad_input
    std::cout << "\n  --- grad_input ---" << std::endl;
    if (!approx_equal(cpu_din, gpu_din, 1e-3f, 1e-2f, "grad_input")) {
        failures++;
    }

    // 对比 grad_weights
    std::cout << "\n  --- grad_weights ---" << std::endl;
    if (!approx_equal(cpu_dw, gpu_dw, 1e-3f, 1e-2f, "grad_weights")) {
        failures++;
    }

    // 对比 grad_bias
    std::cout << "\n  --- grad_bias ---" << std::endl;
    if (!approx_equal(cpu_db, gpu_db, 1e-3f, 1e-2f, "grad_bias")) {
        failures++;
    }

    // ── 补充测试：batch=1 行为不变 ──
    std::cout << "\n  --- batch=1 regression ---" << std::endl;
    {
        std::vector<float> input_b1(IC * H * W);
        std::vector<float> grad_b1(OH * OW);
        std::fill(input_b1.begin(), input_b1.end(), 0.5f);
        std::fill(grad_b1.begin(), grad_b1.end(), 1.0f);

        std::vector<float> cpu_din_b1, cpu_dw_b1, cpu_db_b1;
        cpu_conv2d_backward(input_b1, weights, grad_b1,
                            cpu_din_b1, cpu_dw_b1, cpu_db_b1,
                            1, IC, OC, H, W, K, S, P, OH, OW);

        auto in_buf_b1 = bwd_disp.create_and_upload_cached(input_b1);
        auto grad_buf_b1 = bwd_disp.create_and_upload_cached(grad_b1);
        auto r = bwd_disp.dispatch_conv2d_backward_gpu(
            in_buf_b1.value(), weights_buf.value(), grad_buf_b1.value(),
            1, IC, OC, H, W, K, S, P, OH, OW);
        if (r.ok()) {
            std::vector<float> gpu_din_b1, gpu_dw_b1, gpu_db_b1;
            bwd_disp.download_tensor(r.value().grad_input, gpu_din_b1);
            bwd_disp.download_tensor(r.value().grad_weights, gpu_dw_b1);
            bwd_disp.download_tensor(r.value().grad_bias, gpu_db_b1);

            if (!approx_equal(cpu_din_b1, gpu_din_b1, 1e-3f, 1e-2f, "din_b1")) failures++;
            if (!approx_equal(cpu_dw_b1, gpu_dw_b1, 1e-3f, 1e-2f, "dw_b1")) failures++;
            if (!approx_equal(cpu_db_b1, gpu_db_b1, 1e-3f, 1e-2f, "db_b1")) failures++;
        } else {
            std::cerr << "  batch=1 backward failed: " << r.error_string() << std::endl;
            failures++;
        }
    }

    // ── 补充测试：batch=3 不等分一致性 ──
    std::cout << "\n  --- batch=3 consistency ---" << std::endl;
    {
        const int B3 = 3;
        std::vector<float> input_b3(B3 * IC * H * W);
        std::vector<float> grad_b3(B3 * OC * OH * OW);
        fill_random(input_b3, 789);
        fill_random(grad_b3, 321);

        std::vector<float> cpu_din_b3, cpu_dw_b3, cpu_db_b3;
        cpu_conv2d_backward(input_b3, weights, grad_b3,
                            cpu_din_b3, cpu_dw_b3, cpu_db_b3,
                            B3, IC, OC, H, W, K, S, P, OH, OW);

        auto in_buf_b3 = bwd_disp.create_and_upload_cached(input_b3);
        auto grad_buf_b3 = bwd_disp.create_and_upload_cached(grad_b3);
        auto r = bwd_disp.dispatch_conv2d_backward_gpu(
            in_buf_b3.value(), weights_buf.value(), grad_buf_b3.value(),
            B3, IC, OC, H, W, K, S, P, OH, OW);
        if (r.ok()) {
            std::vector<float> gpu_din_b3, gpu_dw_b3, gpu_db_b3;
            bwd_disp.download_tensor(r.value().grad_input, gpu_din_b3);
            bwd_disp.download_tensor(r.value().grad_weights, gpu_dw_b3);
            bwd_disp.download_tensor(r.value().grad_bias, gpu_db_b3);

            if (!approx_equal(cpu_din_b3, gpu_din_b3, 1e-3f, 1e-2f, "din_b3")) failures++;
            if (!approx_equal(cpu_dw_b3, gpu_dw_b3, 1e-3f, 1e-2f, "dw_b3")) failures++;
            if (!approx_equal(cpu_db_b3, gpu_db_b3, 1e-3f, 1e-2f, "db_b3")) failures++;
        } else {
            std::cerr << "  batch=3 backward failed: " << r.error_string() << std::endl;
            failures++;
        }
    }

    std::cout << "\n=== RESULT: " << (failures == 0 ? "ALL PASS" : "FAILURES: " + std::to_string(failures)) << " ===" << std::endl;
    return failures;
}

// ══════════════════════════════════════════════════════════════════════════════

int main() {
    std::cout << "=== Backward Batch Split Test ===" << std::endl;

    // 注册所有可用后端
    int n = rhi::force_register_all();
    std::cout << "Registered " << n << " backend(s)" << std::endl;

    // 初始化 GPU
    auto& gpu_mgr = AI::network::compatible::compatible_gpu_manager::instance();
    gpu_mgr.initialize();

    auto bt = gpu_mgr.get_backend_type();
    switch (bt) {
        case gpu_backend_type::opengl:    std::cout << "Backend: OpenGL" << std::endl; break;
        case gpu_backend_type::directx12: std::cout << "Backend: DirectX12" << std::endl; break;
        default: std::cout << "Backend: none (CPU fallback)" << std::endl; break;
    }

    int failures = test_backward_batch_split_consistency();

    std::cout << "\n===========================================================" << std::endl;
    std::cout << "All tests completed. Failures: " << failures << std::endl;
    return failures;
}
