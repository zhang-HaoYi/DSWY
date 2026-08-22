// test_bias_shader.cpp - 独立测试 bias shader
// 隔离测试 conv2d_backward_bias_batched 着色器

#include "AI/network/Compatible/compatible_gpu_backend.h"
#include "AI/network/gpu/gpu_backward_dispatcher.h"
#include "AI/network/gpu/shaders/shader_registry.h"
#include "rhi/force_register_all.h"
#include "debug/debug.hpp"
#include <iostream>
#include <vector>
#include <cmath>
#include <random>
#include <iomanip>

using namespace AI::network;

int main() {
    debug::install_default_assert_handler();
    std::cout << "=== Bias Shader Isolation Test ===" << std::endl;

    int n = rhi::force_register_all();
    std::cout << "Registered " << n << " backend(s)" << std::endl;

    compatible::compatible_gpu_config gpu_cfg;
    gpu_cfg.preferred_backend = AI::network::gpu::gpu_backend_type::opengl;
    compatible::compatible_gpu_manager::instance().initialize(gpu_cfg);
    auto& bwd_disp = compatible::compatible_gpu_manager::instance().get_backward_dispatcher();

    // ── 参数：和 crash 时一致 ──
    int OC = 1024;
    int OH = 20, OW = 20;
    int batch = 4;
    int B_OH_OW = batch * OH * OW;  // 1600

    std::cout << "OC=" << OC << " OH=" << OH << " OW=" << OW
              << " B_OH_OW=" << B_OH_OW << std::endl;

    // ── 生成测试数据 ──
    // G 布局: [B_OH_OW, OC]，即 G[pos * OC + oc]
    size_t g_size = static_cast<size_t>(B_OH_OW) * OC;
    std::vector<float> grad_output(g_size);
    std::mt19937 gen(42);
    std::uniform_real_distribution<float> dist(-1.0f, 1.0f);
    for (auto& v : grad_output) v = dist(gen);

    // CPU 参考答案
    std::vector<float> cpu_db(OC, 0.0f);
    for (int oc = 0; oc < OC; oc++) {
        float sum = 0.0f;
        for (int pos = 0; pos < B_OH_OW; pos++) {
            sum += grad_output[pos * OC + oc];
        }
        cpu_db[oc] = sum;
    }

    std::cout << "cpu_db[0..3]: " << cpu_db[0] << " " << cpu_db[1] << " "
              << cpu_db[2] << " " << cpu_db[3] << std::endl;

    // ── 上传到 GPU ──
    auto grad_gpu = bwd_disp.upload_tensor(grad_output);
    if (!grad_gpu.ok()) {
        std::cerr << "upload grad_output 失败: " << grad_gpu.error_string() << std::endl;
        return 1;
    }

    // grad_bias buffer (全零)
    std::vector<float> db_zero(OC, 0.0f);
    auto db_gpu = bwd_disp.upload_tensor(db_zero);
    if (!db_gpu.ok()) {
        std::cerr << "upload grad_bias 失败: " << db_gpu.error_string() << std::endl;
        return 1;
    }

    std::cout << "grad_gpu buffer handle: " << (void*)grad_gpu.value().buffer.get() << std::endl;
    std::cout << "db_gpu buffer handle: " << (void*)db_gpu.value().buffer.get() << std::endl;

    // ── 直接用 execute_shader 调 bias shader ──
    // 通过 gpu_backward_dispatcher 的内部 execute_shader
    // 但它不是 public 的，所以用 dispatch_conv2d_backward_gpu 的路径
    // 改为直接构造 compute_shader_dispatcher

    auto& device_mgr = compatible::compatible_gpu_manager::instance();
    // 使用 backward dispatcher 的内部机制

    // 备选方案：直接用已有的 dispatch_conv2d_backward_gpu，喂小数据
    // 但那个函数会自己创建 buffer，没法控制

    // 最简方案：直接调 GPU 路径，用极小的 OC=4 验证 shader 本身
    std::cout << "\n--- Phase 1: OC=4 minimal test ---" << std::endl;
    {
        int oc_small = 4;
        int b_oh_ow_small = 16;  // 4*2*2
        size_t g_small = static_cast<size_t>(b_oh_ow_small) * oc_small;
        std::vector<float> g_data(g_small);
        for (size_t i = 0; i < g_small; i++) g_data[i] = dist(gen);

        // CPU 参考
        std::vector<float> cpu_db_small(oc_small, 0.0f);
        for (int oc = 0; oc < oc_small; oc++) {
            for (int pos = 0; pos < b_oh_ow_small; pos++) {
                cpu_db_small[oc] += g_data[pos * oc_small + oc];
            }
        }

        std::vector<float> grad_in(1, 0.0f);  // dummy
        std::vector<float> grad_w(1, 0.0f);   // dummy
        std::vector<float> grad_b(oc_small, 0.0f);

        auto r = bwd_disp.dispatch_conv2d_backward(
            std::vector<float>(g_small, 0.0f),  // input (dummy)
            std::vector<float>(1, 1.0f),         // weights (dummy)
            g_data,                               // grad_output
            grad_in, grad_w, grad_b,
            batch, oc_small, oc_small,
            2, 2,     // H, W
            1,        // kernel
            1, 0,     // stride, padding
            2, 2);    // out_H, out_W

        if (!r.ok()) {
            std::cerr << "OC=4 dispatch 失败: " << r.error_string() << std::endl;
        } else {
            float max_diff = 0.0f;
            for (int i = 0; i < oc_small; i++) {
                float d = std::abs(grad_b[i] - cpu_db_small[i]);
                if (d > max_diff) max_diff = d;
            }
            std::cout << "  OC=4 max_diff=" << max_diff
                      << (max_diff < 1e-3f ? " PASS" : " FAIL") << std::endl;
            std::cout << "  gpu_db: ";
            for (int i = 0; i < oc_small; i++) std::cout << grad_b[i] << " ";
            std::cout << std::endl;
            std::cout << "  cpu_db: ";
            for (int i = 0; i < oc_small; i++) std::cout << cpu_db_small[i] << " ";
            std::cout << std::endl;
        }
    }

    // ── Phase 2: 逐步增大 OC，找到 crash 点 ──
    std::cout << "\n--- Phase 2: scale-up test ---" << std::endl;
    for (int oc_test : {16, 64, 256, 512, 1024}) {
        int b_oh_ow_test = 1600;
        size_t g_test_size = static_cast<size_t>(b_oh_ow_test) * oc_test;
        std::vector<float> g_test(g_test_size);
        for (auto& v : g_test) v = dist(gen);

        std::vector<float> grad_in_t(1, 0.0f);
        std::vector<float> grad_w_t(1, 0.0f);
        std::vector<float> grad_b_t(oc_test, 0.0f);

        auto r = bwd_disp.dispatch_conv2d_backward(
            std::vector<float>(g_test_size, 0.0f),
            std::vector<float>(1, 1.0f),
            g_test,
            grad_in_t, grad_w_t, grad_b_t,
            batch, oc_test, oc_test,
            20, 20,
            1, 1, 0,
            20, 20);

        if (!r.ok()) {
            std::cerr << "  OC=" << oc_test << " FAIL: " << r.error_string() << std::endl;
        } else {
            std::cout << "  OC=" << oc_test << " OK" << std::endl;
        }
    }

    std::cout << "\n=== All done ===" << std::endl;
    return 0;
}
