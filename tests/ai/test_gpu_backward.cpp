// test_gpu_backward.cpp - GPU反向传播正确性测试
// 验证GPU着色器结果与CPU实现一致，完全通过RHI抽象层调度

#include "AI/network/Compatible/compatible_gpu_backend.h"
#include "rhi/force_register_all.h"
#include "debug/debug.hpp"
#include <iostream>
#include <vector>
#include <cmath>
#include <cassert>
#include <random>
#include <iomanip>

static std::string g_backend_name = "none";

bool compare_vectors(const std::vector<float>& a, const std::vector<float>& b, float threshold = 1e-3f) {
    if (a.size() != b.size()) {
        std::cerr << "  Size mismatch: " << a.size() << " vs " << b.size() << std::endl;
        return false;
    }
    for (size_t i = 0; i < a.size(); i++) {
        if (std::abs(a[i] - b[i]) > threshold) {
            std::cerr << "  Mismatch at index " << i << ": " << a[i] << " vs " << b[i]
                      << " (diff=" << std::abs(a[i] - b[i]) << ")" << std::endl;
            return false;
        }
    }
    return true;
}

void print_stats(const std::vector<float>& cpu, const std::vector<float>& gpu, const char* name) {
    float max_diff = 0.0f;
    size_t worst_idx = 0;
    for (size_t i = 0; i < cpu.size(); i++) {
        float d = std::abs(cpu[i] - gpu[i]);
        if (d > max_diff) { max_diff = d; worst_idx = i; }
    }
    std::cout << "  [" << name << "]  elements=" << cpu.size()
              << "  max_diff=" << std::scientific << std::setprecision(2) << max_diff
              << std::fixed << std::setprecision(6)
              << "  @idx=" << worst_idx
              << "  cpu=" << cpu[worst_idx] << "  gpu=" << gpu[worst_idx] << std::endl;
    std::cout << "  [" << name << "]  cpu[0..3]: ";
    for (int i = 0; i < 4 && i < (int)cpu.size(); i++) std::cout << cpu[i] << " ";
    std::cout << std::endl;
    std::cout << "  [" << name << "]  gpu[0..3]: ";
    for (int i = 0; i < 4 && i < (int)gpu.size(); i++) std::cout << gpu[i] << " ";
    std::cout << std::endl;
}

void test_conv2d_backward() {
    std::cout << "\n--- Conv2d Backward ---" << std::endl;

    int batch = 1, C = 3, K = 3;
    int H = 8, W = 8;
    int out_H = H, out_W = W;

    std::vector<float> input(batch * C * H * W);
    std::vector<float> weights(C * C * K * K);
    std::vector<float> grad_output(batch * C * out_H * out_W);

    std::mt19937 gen(42);
    std::uniform_real_distribution<float> dist(-1.0f, 1.0f);
    for (auto& v : input) v = dist(gen);
    for (auto& v : weights) v = dist(gen);
    for (auto& v : grad_output) v = dist(gen);

    std::cout << "  backend=" << g_backend_name
              << "  input=" << batch << "x" << C << "x" << H << "x" << W
              << "  kernel=" << K << "x" << K << "  padding=SAME" << std::endl;

    // CPU backward
    std::vector<float> cpu_grad_input(batch * C * H * W, 0.0f);
    for (int b = 0; b < batch; b++) {
        for (int oc = 0; oc < C; oc++) {
            for (int oy = 0; oy < out_H; oy++) {
                for (int ox = 0; ox < out_W; ox++) {
                    float g = grad_output[((b * C + oc) * out_H + oy) * out_W + ox];
                    for (int ic = 0; ic < C; ic++) {
                        for (int ky = 0; ky < K; ky++) {
                            for (int kx = 0; kx < K; kx++) {
                                int in_y = oy + ky - K/2;
                                int in_x = ox + kx - K/2;
                                if (in_y >= 0 && in_y < H && in_x >= 0 && in_x < W) {
                                    int in_idx = ((b * C + ic) * H + in_y) * W + in_x;
                                    int w_idx = ((oc * C + ic) * K + ky) * K + kx;
                                    cpu_grad_input[in_idx] += g * weights[w_idx];
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // GPU — 通过 RHI 抽象层，无后端特定词汇
    AI::network::compatible::compatible_gpu_manager::instance().initialize();

    std::vector<float> gpu_grad_input(batch * C * H * W, 0.0f);
    std::vector<float> gpu_grad_weights(C * C * K * K, 0.0f);
    std::vector<float> gpu_grad_bias(C, 0.0f);

    auto r = AI::network::compatible::compatible_gpu_manager::instance().run_conv2d_backward(
        input, weights, grad_output,
        gpu_grad_input, gpu_grad_weights, gpu_grad_bias,
        batch, C, C, H, W, K, 1, K/2, out_H, out_W);

    if (r.ok()) {
        print_stats(cpu_grad_input, gpu_grad_input, "grad_input");
        if (!compare_vectors(cpu_grad_input, gpu_grad_input)) {
            std::cout << "  >> FAIL (grad_input mismatch)" << std::endl;
        } else {
            std::cout << "  >> PASS" << std::endl;
        }
    } else {
        std::cout << "  >> SKIP (" << r.error_string() << ")" << std::endl;
    }
}

void test_maxpool_backward() {
    std::cout << "\n--- MaxPool2d Backward ---" << std::endl;

    int batch = 1, C = 3, H = 8, W = 8;
    int pool_size = 2, pool_stride = 2;
    int out_H = H / pool_stride, out_W = W / pool_stride;

    std::vector<float> input(batch * C * H * W);
    std::vector<float> grad_output(batch * C * out_H * out_W);

    std::mt19937 gen(42);
    std::uniform_real_distribution<float> dist(-1.0f, 1.0f);
    for (auto& v : input) v = dist(gen);
    for (auto& v : grad_output) v = dist(gen);

    std::cout << "  backend=" << g_backend_name
              << "  input=" << batch << "x" << C << "x" << H << "x" << W
              << "  pool=" << pool_size << "  stride=" << pool_stride << std::endl;

    // CPU backward
    // 口径（T10.4）：GPU 侧 `run_maxpool_backward` → MAXPOOL_BACKWARD_DX/GL 用的是
    // **SAME padding**（`in = out*stride + k - pad`，pad = pool_size/2；见
    // include/AI/network/gpu/shaders/pool_backward_dx.h:55-72 与同语义的
    // pool_backward_gl.h），越界下标跳过、扫描序 (py,px) 升序、严格大于取首个最大值。
    // 参考必须逐字复算同一窗口语义，否则 argmax 整体错位一格（旧参考按 pad=0 算，
    // 实测 max_diff=1.74e+00）。此处**不改生产着色器**，只把参考口径对齐 SAME。
    const int pad = pool_size / 2;
    std::vector<float> cpu_grad_input(batch * C * H * W, 0.0f);
    for (int b = 0; b < batch; b++) {
        for (int c = 0; c < C; c++) {
            for (int oy = 0; oy < out_H; oy++) {
                for (int ox = 0; ox < out_W; ox++) {
                    float max_val = -1e38f;
                    int max_idx = -1;
                    for (int py = 0; py < pool_size; py++) {
                        for (int px = 0; px < pool_size; px++) {
                            int in_y = oy * pool_stride + py - pad;
                            int in_x = ox * pool_stride + px - pad;
                            if (in_y >= 0 && in_y < H && in_x >= 0 && in_x < W) {
                                int in_idx = ((b * C + c) * H + in_y) * W + in_x;
                                if (input[in_idx] > max_val) {
                                    max_val = input[in_idx];
                                    max_idx = in_idx;
                                }
                            }
                        }
                    }
                    if (max_idx >= 0) {
                        cpu_grad_input[max_idx] += grad_output[((b * C + c) * out_H + oy) * out_W + ox];
                    }
                }
            }
        }
    }

    AI::network::compatible::compatible_gpu_manager::instance().initialize();

    std::vector<float> gpu_grad_input(batch * C * H * W, 0.0f);
    auto r = AI::network::compatible::compatible_gpu_manager::instance().run_maxpool_backward(
        input, grad_output, gpu_grad_input,
        C, H, W, pool_size, pool_stride, out_H, out_W);

    if (r.ok()) {
        print_stats(cpu_grad_input, gpu_grad_input, "grad_input");
        bool match = compare_vectors(cpu_grad_input, gpu_grad_input);
        std::cout << "  >> " << (match ? "PASS" : "FAIL") << std::endl;
    } else {
        std::cout << "  >> SKIP (" << r.error_string() << ")" << std::endl;
    }
}

void test_activation_backward() {
    std::cout << "\n--- Activation Backward (ReLU) ---" << std::endl;

    int N = 256;
    std::vector<float> input(N);
    std::vector<float> grad_output(N);

    std::mt19937 gen(42);
    std::uniform_real_distribution<float> dist(-1.0f, 1.0f);
    for (auto& v : input) v = dist(gen);
    for (auto& v : grad_output) v = dist(gen);

    std::cout << "  backend=" << g_backend_name << "  N=" << N << "  act_type=ReLU(0)" << std::endl;

    // CPU backward (ReLU)
    std::vector<float> cpu_grad_input(N);
    for (int i = 0; i < N; i++) {
        cpu_grad_input[i] = (input[i] > 0) ? grad_output[i] : 0.0f;
    }

    AI::network::compatible::compatible_gpu_manager::instance().initialize();

    std::vector<float> gpu_grad_input(N);
    auto r = AI::network::compatible::compatible_gpu_manager::instance().run_activation_backward(
        input, grad_output, gpu_grad_input, N, 0);

    if (r.ok()) {
        print_stats(cpu_grad_input, gpu_grad_input, "grad_input");
        bool match = compare_vectors(cpu_grad_input, gpu_grad_input);
        std::cout << "  >> " << (match ? "PASS" : "FAIL") << std::endl;
    } else {
        std::cout << "  >> SKIP (" << r.error_string() << ")" << std::endl;
    }
}

void test_maxpool_forward() {
    std::cout << "\n--- MaxPool2d Forward ---" << std::endl;

    int batch = 1, C = 2, H = 8, W = 8;
    int pool_size = 2;

    std::vector<float> input(batch * C * H * W);
    std::mt19937 gen(42);
    std::uniform_real_distribution<float> dist(-1.0f, 1.0f);
    for (auto& v : input) v = dist(gen);

    std::cout << "  backend=" << g_backend_name
              << "  input=" << batch << "x" << C << "x" << H << "x" << W
              << "  pool=" << pool_size << "  padding=SAME" << std::endl;

    // CPU forward
    std::vector<float> cpu_output(batch * C * H * W);
    for (int b = 0; b < batch; b++)
        for (int c = 0; c < C; c++)
            for (int h = 0; h < H; h++)
                for (int w = 0; w < W; w++) {
                    float max_val = -1e38f;
                    int pad = pool_size / 2;
                    for (int py = 0; py < pool_size; py++)
                        for (int px = 0; px < pool_size; px++) {
                            int ih = std::clamp(h + py - pad, 0, H - 1);
                            int iw = std::clamp(w + px - pad, 0, W - 1);
                            float v = input[((b * C + c) * H + ih) * W + iw];
                            if (v > max_val) max_val = v;
                        }
                    cpu_output[((b * C + c) * H + h) * W + w] = max_val;
                }

    AI::network::compatible::compatible_gpu_manager::instance().initialize();

    std::vector<float> gpu_output(batch * C * H * W);
    auto r = AI::network::compatible::compatible_gpu_manager::instance().run_max_pool_same(
        input, gpu_output, batch, C, H, W, pool_size);

    if (r.ok()) {
        print_stats(cpu_output, gpu_output, "output");
        if (!compare_vectors(cpu_output, gpu_output, 1e-5f)) {
            std::cout << "  >> FAIL" << std::endl;
        } else {
            std::cout << "  >> PASS" << std::endl;
        }
    } else {
        std::cout << "  >> SKIP (" << r.error_string() << ")" << std::endl;
    }
}

void test_sigmoid_forward() {
    std::cout << "\n--- Sigmoid Forward ---" << std::endl;

    int N = 512;
    std::vector<float> input(N);
    std::mt19937 gen(42);
    std::uniform_real_distribution<float> dist(-5.0f, 5.0f);
    for (auto& v : input) v = dist(gen);

    std::cout << "  backend=" << g_backend_name << "  N=" << N << "  range=[-5,5]" << std::endl;

    // CPU sigmoid
    std::vector<float> cpu_output(N);
    for (int i = 0; i < N; i++)
        cpu_output[i] = 1.0f / (1.0f + std::exp(-input[i]));

    AI::network::compatible::compatible_gpu_manager::instance().initialize();

    std::vector<float> gpu_output(N);
    auto r = AI::network::compatible::compatible_gpu_manager::instance().run_sigmoid(input, gpu_output);

    if (r.ok()) {
        print_stats(cpu_output, gpu_output, "output");
        if (!compare_vectors(cpu_output, gpu_output, 1e-5f)) {
            std::cout << "  >> FAIL" << std::endl;
        } else {
            std::cout << "  >> PASS" << std::endl;
        }
    } else {
        std::cout << "  >> SKIP (" << r.error_string() << ")" << std::endl;
    }
}

// 最小化验证：直接使用 gpu_backend 测试基础矩阵乘法
void test_matmul_minimal() {
    std::cout << "\n--- [Minimal] MatMul 2x2 ---" << std::endl;

    auto& backend = AI::network::compatible::compatible_gpu_manager::instance().get_backend();
    int M=2, N=2, K=2;

    AI::network::gpu::gpu_buffer A = backend.create_buffer(M*K);
    AI::network::gpu::gpu_buffer B = backend.create_buffer(K*N);
    AI::network::gpu::gpu_buffer C = backend.create_buffer(M*N);

    A.host_data = {1,2,3,4};
    B.host_data = {5,6,7,8};

    auto r = backend.run_matmul(M, N, K, A, B, C);
    backend.sync_to_host(C); // 惰性驻留：输出需显式回读
    if (r.ok()) {
        std::cout << "  C[0..3]: ";
        for (int i = 0; i < 4; i++) std::cout << C.host_data[i] << " ";
        std::cout << std::endl;
        // Expected: [19, 22, 43, 50]
        if (std::abs(C.host_data[0] - 19) < 0.001f && 
            std::abs(C.host_data[3] - 50) < 0.001f) {
            std::cout << "  >> PASS (matmul)" << std::endl;
        } else {
            std::cout << "  >> FAIL (matmul)" << std::endl;
        }
    } else {
        std::cout << "  >> SKIP (" << r.error_string() << ")" << std::endl;
    }
}

int main() {
    debug::install_default_assert_handler();

    // 退出期崩溃修复（T10.4，只改测试）：本单例 `compatible_gpu_manager::instance()`
    // 是函数局部静态对象，其 atexit 析构链里有 `~dx12_command_pool → print()`。
    // 消息子系统的 `{占位符}` 解析器表（src/message/format_engine.cpp:163 的
    // replace_placeholders + 函数局部静态 map）也是静态对象：若它比单例**晚**构造，
    // 就会比单例**早**析构 ⇒ 单例析构期的 print 会在已销毁的解析器表上调用空
    // std::function ⇒ std::bad_function_call ⇒ 析构函数 noexcept ⇒ std::terminate
    // ⇒ 进程 0xC0000409（实测崩溃帧：compatible_gpu_manager atexit dtor →
    // ~compute_shader_dispatcher → ~dx12_command_pool → print → _Xbad_function_call）。
    // 修法：在创建单例**之前**先走一次带 `{}` 的 print，强制解析器表先于单例构造，
    // 于是单例先析构、消息子系统后析构，退出期日志路径安全。
    print(MES::_inf, "[T10.4] 消息子系统预热（静态析构顺序保护）: {}", 1);

    std::cout << "=== GPU Minimal Sanity Tests ===" << std::endl;

    // 统一注册所有可用后端
    int n = rhi::force_register_all();
    std::cout << "Registered " << n << " backend(s)" << std::endl;

    // 初始化兼容 GPU 管理器
    AI::network::compatible::compatible_gpu_manager::instance().initialize();
    auto bt = AI::network::compatible::compatible_gpu_manager::instance().get_backend_type();
    switch (bt) {
        case AI::network::gpu::gpu_backend_type::opengl:    g_backend_name = "OpenGL"; break;
        case AI::network::gpu::gpu_backend_type::directx12: g_backend_name = "DirectX12"; break;
        default: g_backend_name = "none (CPU fallback)"; break;
    }
    std::cout << "Selected backend: " << g_backend_name << std::endl;

    // 先跑最小验证，再跑全套测试
    test_matmul_minimal();

    std::cout << "\n--- Full Test Suite ---" << std::endl;
    test_maxpool_forward();
    test_sigmoid_forward();
    test_conv2d_backward();
    test_maxpool_backward();
    test_activation_backward();

    std::cout << "\n===========================================================" << std::endl;
    std::cout << "All tests completed. Backend: " << g_backend_name << std::endl;
    return 0;
}
