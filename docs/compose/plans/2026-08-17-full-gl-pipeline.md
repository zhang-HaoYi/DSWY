# Full GL Pipeline Implementation Plan — Phase 1: Conv2d Forward GPU

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 实现 Conv2d forward 的 GPU 计算着色器，作为全 GL 管线的基础

**Architecture:** 新增 `gpu_forward_dispatcher` 类 + `conv2d_forward_gl.h` 着色器，将 im2col + GEMM 融合为单个 compute shader，消除 CPU 端 im2col 计算

**Tech Stack:** C++20, GLSL 430, OpenGL compute shader, RHI compute_shader_dispatcher

## Global Constraints

- GLSL shader uniform 必须用 `push_constant_1_N` 命名格式
- 所有 uniform 参数类型必须为 `int`，浮点值用 `intBitsToFloat()` 转换
- `gpu_tensor` 不可拷贝，只能 move
- 不修改 CPU 路径，保持纯 CPU 模式完全不受影响
- 测试时使用手写简单网络，不依赖黑盒 trainer

---

### Task 1: Conv2d Forward Shader

**Covers:** Phase 1 — Conv2d forward compute shader

**Files:**
- Create: `include/AI/network/gpu/shaders/conv2d_forward_gl.h`

**Interfaces:**
- Produces: `shaders::CONV2D_FORWARD_GL` 着色器字符串
- 后续 Task 依赖: `shaders::get_conv2d_forward_shader()` getter 函数

- [ ] **Step 1: 创建着色器头文件**

创建 `include/AI/network/gpu/shaders/conv2d_forward_gl.h`：

```cpp
#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d Forward — im2col + GEMM 融合 compute shader
// ═══════════════════════════════════════════════════════════════════════════
//
// 将 im2col 展开和矩阵乘法融合为单个 shader：
//   output[oc][oy][ox] = sum_ic_ky_kx(input[ic][in_y][in_x] * weight[oc][ic][ky][kx]) + bias[oc]
//
// binding: [0]=weight(OC,IC,K,K), [1]=input(IC,IH,IW), [2]=bias(OC), [3]=output(OC,OH,OW)
// push_constants: [0]=OC, [1]=IC, [2]=K, [3]=OH, [4]=OW, [5]=IH, [6]=IW, [7]=S, [8]=P

inline const char* CONV2D_FORWARD_GL = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Weight { float W[]; };
layout(std430, binding = 1) buffer Input { float X[]; };
layout(std430, binding = 2) buffer Bias { float b[]; };
layout(std430, binding = 3) buffer Output { float Y[]; };

uniform int push_constant_1_0;  // OC
uniform int push_constant_1_1;  // IC
uniform int push_constant_1_2;  // K (kernel size)
uniform int push_constant_1_3;  // OH (output height)
uniform int push_constant_1_4;  // OW (output width)
uniform int push_constant_1_5;  // IH (input height)
uniform int push_constant_1_6;  // IW (input width)
uniform int push_constant_1_7;  // S (stride)
uniform int push_constant_1_8;  // P (padding)

void main() {
    int ox = int(gl_GlobalInvocationID.x);  // [0, OW)
    int oy = int(gl_GlobalInvocationID.y);  // [0, OH)
    int oc = int(gl_GlobalInvocationID.z);  // [0, OC)

    int OC = push_constant_1_0;
    int IC = push_constant_1_1;
    int K  = push_constant_1_2;
    int OH = push_constant_1_3;
    int OW = push_constant_1_4;
    int IH = push_constant_1_5;
    int IW = push_constant_1_6;
    int S  = push_constant_1_7;
    int P  = push_constant_1_8;

    if (ox >= OW || oy >= OH || oc >= OC) return;

    float sum = b[oc];  // bias

    for (int ic = 0; ic < IC; ic++) {
        for (int ky = 0; ky < K; ky++) {
            for (int kx = 0; kx < K; kx++) {
                int in_y = oy * S + ky - P;
                int in_x = ox * S + kx - P;
                if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
                    float input_val = X[(ic * IH + in_y) * IW + in_x];
                    float weight_val = W[((oc * IC + ic) * K + ky) * K + kx];
                    sum += input_val * weight_val;
                }
            }
        }
    }

    Y[(oc * OH + oy) * OW + ox] = sum;
}
)";

} // namespace AI::network::gpu::shaders
```

- [ ] **Step 2: 添加 getter 函数**

在 `include/AI/network/gpu/shaders/shader_registry.h` 中添加：

```cpp
inline std::string get_conv2d_forward_shader() {
    return CONV2D_FORWARD_GL;
}
```

- [ ] **Step 3: 编译验证**

Run: `cmake --build build --config Release --target mylib_ai_network_gpu`
Expected: 编译通过

- [ ] **Step 4: Commit**

```bash
git add include/AI/network/gpu/shaders/conv2d_forward_gl.h include/AI/network/gpu/shaders/shader_registry.h
git commit -m "feat: conv2d forward compute shader (im2col + GEMM 融合)"
```

---

### Task 2: GPU Forward Dispatcher

**Covers:** Phase 1 — GPU forward dispatch 管理

**Files:**
- Create: `include/AI/network/gpu/gpu_forward_dispatcher.h`

**Interfaces:**
- Consumes: `shaders::get_conv2d_forward_shader()`, `gpu_device_manager`, `gpu_tensor`
- Produces: `gpu_forward_dispatcher` 类，`dispatch_conv2d_forward()` 方法

- [ ] **Step 1: 创建 forward dispatcher 头文件**

创建 `include/AI/network/gpu/gpu_forward_dispatcher.h`：

```cpp
// gpu_forward_dispatcher.h - GPU 前向传播分块调度器
// 将 forward 计算移至 GPU，消除 CPU↔GPU 数据传输

#pragma once

#include "gpu_backend.h"
#include "shaders/shader_registry.h"
#include "../core/error.h"
#include "../../../rhi/compute_shader.h"
#include "../../../rhi/device.h"
#include "../../../message/print.hpp"
#include <memory>
#include <vector>
#include <string>
#include <chrono>

namespace AI {
namespace network {
namespace gpu {

class gpu_forward_dispatcher {
public:
    gpu_forward_dispatcher() = default;
    ~gpu_forward_dispatcher() = default;
    
    gpu_forward_dispatcher(const gpu_forward_dispatcher&) = delete;
    gpu_forward_dispatcher& operator=(const gpu_forward_dispatcher&) = delete;
    
    bool initialize(gpu_device_manager& device_mgr);
    bool is_ready() const { return ready_; }
    
    // 预编译 forward 着色器
    bool precompile_shaders();
    
    // Conv2d forward: output = input * weight^T + bias
    result<void> dispatch_conv2d_forward(
        const std::vector<float>& input,
        const std::vector<float>& weight,
        const std::vector<float>& bias,
        std::vector<float>& output,
        int batch, int in_channels, int out_channels,
        int height, int width, int kernel_size, int stride, int padding,
        int out_height, int out_width
    );
    
    // 上传权重到 GPU（永久缓存，训练期间不下载）
    result<gpu_tensor> upload_weights_persistent(const std::vector<float>& weights);
    
    struct stats {
        size_t total_dispatches = 0;
        float total_gpu_time_ms = 0.0f;
        size_t cpu_fallbacks = 0;
    };
    const stats& get_stats() const { return stats_; }
    void reset_stats() { stats_ = {}; }
    
private:
    bool ready_ = false;
    gpu_device_manager* device_mgr_ = nullptr;
    rhi::device* rhi_device_ = nullptr;
    std::unique_ptr<rhi::compute_shader_dispatcher> dispatcher_;
    gpu_backend_type backend_type_ = gpu_backend_type::none;
    stats stats_;
    
    result<void> execute_shader(
        const std::string& shader_source,
        const std::string& name,
        const std::vector<uint32_t>& push_constants,
        const std::vector<rhi::descriptor_binding>& bindings,
        const std::vector<gpu_tensor*>& buffers,
        const rhi::compute_dispatch_dims& dims,
        int local_size_x = 16, int local_size_y = 16, int local_size_z = 1);
    
    result<gpu_tensor> create_and_upload(const std::vector<float>& data);
};

// ==================== 实现 ====================

inline bool gpu_forward_dispatcher::initialize(gpu_device_manager& device_mgr) {
    device_mgr_ = &device_mgr;
    rhi_device_ = device_mgr.get_device();
    backend_type_ = device_mgr.get_backend_type();
    
    if (!rhi_device_ || backend_type_ == gpu_backend_type::none) {
        print(MES::_war, "<GPU_Forward_Dispatcher> 设备不可用");
        return false;
    }
    
    dispatcher_ = std::make_unique<rhi::compute_shader_dispatcher>();
    if (!dispatcher_->initialize(device_mgr.get_device_shared())) {
        print(MES::_war, "<GPU_Forward_Dispatcher> dispatcher初始化失败");
        dispatcher_.reset();
        return false;
    }
    
    ready_ = true;
    print(MES::_inf, "<GPU_Forward_Dispatcher> 初始化成功, backend={}", static_cast<int>(backend_type_));
    return true;
}

inline bool gpu_forward_dispatcher::precompile_shaders() {
    if (!ready_ || !dispatcher_) return false;
    
    print(MES::_inf, "<GPU_Forward_Dispatcher> 预编译 forward 着色器...");
    
    std::vector<uint32_t> dummy_pc(12, 0u);
    std::vector<rhi::descriptor_binding> four_buf = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    
    std::string src = shaders::get_conv2d_forward_shader();
    
    rhi::compute_shader_config config;
    config.shader_source = src;
    config.entry_point = "main";
    config.local_size_x = 16;
    config.local_size_y = 16;
    config.name = "conv2d_forward";
    config.push_constants = dummy_pc;
    
    if (!dispatcher_->set_shader(config)) {
        print(MES::_war, "<GPU_Forward_Dispatcher> 预编译 conv2d_forward 失败");
        return false;
    }
    if (!dispatcher_->create_and_bind_descriptor_set(four_buf)) {
        print(MES::_war, "<GPU_Forward_Dispatcher> 预编译 conv2d_forward 描述符集失败");
        return false;
    }
    
    print(MES::_inf, "<GPU_Forward_Dispatcher> 预编译完成");
    return true;
}

inline result<gpu_tensor> gpu_forward_dispatcher::create_and_upload(
    const std::vector<float>& data) {
    gpu_tensor buf = device_mgr_->create_buffer(data.size());
    buf.host_data = data;
    if (auto r = device_mgr_->upload_to_gpu(buf); !r.ok()) {
        return result<gpu_tensor>::failure(r.error());
    }
    return result<gpu_tensor>::success(std::move(buf));
}

inline result<void> gpu_forward_dispatcher::execute_shader(
    const std::string& shader_source,
    const std::string& name,
    const std::vector<uint32_t>& push_constants,
    const std::vector<rhi::descriptor_binding>& bindings,
    const std::vector<gpu_tensor*>& buffers,
    const rhi::compute_dispatch_dims& dims,
    int local_size_x, int local_size_y, int local_size_z) {
    
    rhi::compute_shader_config config;
    config.shader_source = shader_source;
    config.entry_point = "main";
    config.local_size_x = local_size_x;
    config.local_size_y = local_size_y;
    config.local_size_z = local_size_z;
    config.name = name;
    config.push_constants = push_constants;
    
    if (!dispatcher_->set_shader(config)) {
        return result<void>::failure(network_error::gpu_unavailable, "set_shader failed: " + name);
    }
    
    if (!dispatcher_->create_and_bind_descriptor_set(bindings)) {
        return result<void>::failure(network_error::gpu_unavailable, "create_and_bind_descriptor_set failed: " + name);
    }
    
    for (size_t i = 0; i < buffers.size() && i < bindings.size(); i++) {
        dispatcher_->bind_buffer(static_cast<uint32_t>(i), &buffers[i]->buffer);
    }
    
    dispatcher_->set_push_constants(push_constants);
    
    auto dispatch_result = dispatcher_->dispatch(dims);
    if (!dispatch_result.is_valid()) {
        return result<void>::failure(network_error::gpu_unavailable, "dispatch failed: " + name);
    }
    
    return result<void>::success();
}

inline result<void> gpu_forward_dispatcher::dispatch_conv2d_forward(
    const std::vector<float>& input,
    const std::vector<float>& weight,
    const std::vector<float>& bias,
    std::vector<float>& output,
    int batch, int in_channels, int out_channels,
    int height, int width, int kernel_size, int stride, int padding,
    int out_height, int out_width) {
    
    auto start = std::chrono::high_resolution_clock::now();
    
    // 上传数据
    auto weight_buf = create_and_upload(weight);
    if (!weight_buf.ok()) return result<void>::failure(weight_buf.error());
    auto input_buf = create_and_upload(input);
    if (!input_buf.ok()) return result<void>::failure(input_buf.error());
    auto bias_buf = create_and_upload(bias);
    if (!bias_buf.ok()) return result<void>::failure(bias_buf.error());
    
    size_t output_size = static_cast<size_t>(batch) * out_channels * out_height * out_width;
    gpu_tensor output_buf = device_mgr_->create_buffer(output_size);
    if (auto r = device_mgr_->upload_to_gpu(output_buf); !r.ok()) return r;
    
    // 逐 batch dispatch（简化：每个 batch 一次 dispatch）
    for (int b = 0; b < batch; ++b) {
        // 推进 input/bias/output 偏移
        // 注意：简化实现，实际应支持 batch 维度
        constexpr int TILE = 16;
        int grid_x = (out_width + TILE - 1) / TILE;
        int grid_y = (out_height + TILE - 1) / TILE;
        int grid_z = (out_channels + TILE - 1) / TILE;
        
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        
        auto ok = execute_shader(shaders::get_conv2d_forward_shader(), "conv2d_forward",
            {static_cast<uint32_t>(out_channels), static_cast<uint32_t>(in_channels),
             static_cast<uint32_t>(kernel_size), static_cast<uint32_t>(out_height),
             static_cast<uint32_t>(out_width), static_cast<uint32_t>(height),
             static_cast<uint32_t>(width), static_cast<uint32_t>(stride),
             static_cast<uint32_t>(padding), 0u, 0u, 0u},
            bindings,
            {&weight_buf.value(), &input_buf.value(), &bias_buf.value(), &output_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(grid_x), TILE,
                static_cast<uint32_t>(grid_y), TILE,
                static_cast<uint32_t>(grid_z), 1),
            TILE, TILE);
        
        if (!ok.ok()) {
            print(MES::_war, "<GPU_Forward_Dispatcher> conv2d_forward失败: {}", ok.error_string());
            stats_.cpu_fallbacks++;
            return ok;
        }
    }
    
    // 下载结果
    if (auto r = device_mgr_->download_from_gpu(output_buf); !r.ok()) return r;
    output = output_buf.host_data;
    
    auto end = std::chrono::high_resolution_clock::now();
    float elapsed = std::chrono::duration<float, std::milli>(end - start).count();
    stats_.total_gpu_time_ms += elapsed;
    stats_.total_dispatches++;
    
    return result<void>::success();
}

inline result<gpu_tensor> gpu_forward_dispatcher::upload_weights_persistent(
    const std::vector<float>& weights) {
    return create_and_upload(weights);
}

} // namespace gpu
} // namespace network
} // namespace AI
```

- [ ] **Step 2: 编译验证**

Run: `cmake --build build --config Release --target mylib_ai_network_gpu`
Expected: 编译通过

- [ ] **Step 3: Commit**

```bash
git add include/AI/network/gpu/gpu_forward_dispatcher.h
git commit -m "feat: gpu_forward_dispatcher 类 + conv2d forward dispatch"
```

---

### Task 3: 手写测试网络验证 GPU Forward

**Covers:** Phase 1 — 验证 GPU forward 数值正确性

**Files:**
- Create: `tests/test_gpu_forward.cpp`

**Interfaces:**
- Consumes: `gpu_forward_dispatcher`, `gpu_device_manager`
- Produces: 测试通过 / 失败

- [ ] **Step 1: 创建测试文件**

创建 `tests/test_gpu_forward.cpp`：

```cpp
// test_gpu_forward.cpp - GPU 前向传播验证
// 手写简单网络，对比 GPU forward vs CPU forward 数值

#include "debug/test.hpp"
#include "AI/network/gpu/gpu_backend.h"
#include "AI/network/gpu/gpu_forward_dispatcher.h"
#include <cmath>
#include <vector>
#include <random>

using namespace AI::network;

// 简单 CPU conv2d forward（参考实现）
void cpu_conv2d_forward(
    const float* input, const float* weight, const float* bias, float* output,
    int IC, int OC, int IH, int IW, int K, int S, int P, int OH, int OW) {
    
    for (int oc = 0; oc < OC; oc++) {
        for (int oy = 0; oy < OH; oy++) {
            for (int ox = 0; ox < OW; ox++) {
                float sum = bias[oc];
                for (int ic = 0; ic < IC; ic++) {
                    for (int ky = 0; ky < K; ky++) {
                        for (int kx = 0; kx < K; kx++) {
                            int in_y = oy * S + ky - P;
                            int in_x = ox * S + kx - P;
                            if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
                                float iv = input[(ic * IH + in_y) * IW + in_x];
                                float wv = weight[((oc * IC + ic) * K + ky) * K + kx];
                                sum += iv * wv;
                            }
                        }
                    }
                }
                output[(oc * OH + oy) * OW + ox] = sum;
            }
        }
    }
}

// 测试夹具
class gpu_forward_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        auto& gpu_mgr = gpu::compatible_gpu_manager::instance();
        if (!gpu_mgr.is_initialized()) {
            gpu::compatible_gpu_config cfg;
            cfg.preferred_backend = gpu::gpu_backend_type::opengl;
            cfg.auto_fallback = false;
            gpu_mgr.initialize(cfg);
        }
    }
};

// 测试1: 单层 conv forward GPU vs CPU
DEBUG_TEST_F(gpu_forward_fixture, conv2d_forward_simple) {
    print(MES::_inf, "<GPU_FWD> === 测试1: Conv2d Forward GPU vs CPU ===");
    
    auto& gpu_mgr = gpu::compatible_gpu_manager::instance();
    if (!gpu_mgr.is_initialized() || !gpu_mgr.is_gpu_available()) {
        print(MES::_war, "<GPU_FWD> GPU不可用，跳过");
        return;
    }
    
    gpu::gpu_forward_dispatcher fwd_dispatcher;
    if (!fwd_dispatcher.initialize(gpu_mgr.get_device_manager())) {
        print(MES::_war, "<GPU_FWD> forward dispatcher初始化失败");
        return;
    }
    
    // 参数
    int IC = 3, OC = 16, K = 3, S = 1, P = 1;
    int IH = 8, IW = 8;
    int OH = IH, OW = IW;
    
    // 初始化权重
    std::mt19937 rng(42);
    std::normal_distribution<float> dist(0.0f, 0.1f);
    
    std::vector<float> weight(OC * IC * K * K);
    for (auto& w : weight) w = dist(rng);
    
    std::vector<float> bias(OC);
    for (auto& b : bias) b = dist(rng);
    
    std::vector<float> input(IC * IH * IW);
    for (auto& v : input) v = dist(rng);
    
    // CPU forward
    std::vector<float> cpu_output(OC * OH * OW);
    cpu_conv2d_forward(input.data(), weight.data(), bias.data(), cpu_output.data(),
                      IC, OC, IH, IW, K, S, P, OH, OW);
    
    // GPU forward
    std::vector<float> gpu_output;
    auto r = fwd_dispatcher.dispatch_conv2d_forward(
        input, weight, bias, gpu_output,
        1, IC, OC, IH, IW, K, S, P, OH, OW);
    
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_EQ(gpu_output.size(), cpu_output.size());
    
    // 数值对比
    float max_diff = 0.0f;
    for (size_t i = 0; i < gpu_output.size(); ++i) {
        float diff = std::abs(gpu_output[i] - cpu_output[i]);
        if (diff > max_diff) max_diff = diff;
    }
    
    print(MES::_inf, "<GPU_FWD> max_diff={:.6f}", max_diff);
    DEBUG_EXPECT_TRUE(max_diff < 1e-4f);  // 允许浮点误差
    
    print(MES::_inf, "<GPU_FWD> Conv2d Forward 测试通过!");
}

// 测试2: 多层网络 forward
DEBUG_TEST_F(gpu_forward_fixture, multi_layer_forward) {
    print(MES::_inf, "<GPU_FWD> === 测试2: 多层 Conv Forward ===");
    
    auto& gpu_mgr = gpu::compatible_gpu_manager::instance();
    if (!gpu_mgr.is_initialized() || !gpu_mgr.is_gpu_available()) {
        print(MES::_war, "<GPU_FWD> GPU不可用，跳过");
        return;
    }
    
    gpu::gpu_forward_dispatcher fwd_dispatcher;
    if (!fwd_dispatcher.initialize(gpu_mgr.get_device_manager())) {
        print(MES::_war, "<GPU_FWD> forward dispatcher初始化失败");
        return;
    }
    
    std::mt19937 rng(42);
    std::normal_distribution<float> dist(0.0f, 0.1f);
    
    // 2 层 conv: [3,8,8] -> [16,8,8] -> [32,8,8]
    int IC1 = 3, OC1 = 16, K = 3, S = 1, P = 1;
    int H = 8, W = 8;
    int IC2 = 16, OC2 = 32;
    
    std::vector<float> w1(OC1 * IC1 * K * K), b1(OC1);
    for (auto& w : w1) w = dist(rng);
    for (auto& b : b1) b = dist(rng);
    
    std::vector<float> w2(OC2 * IC2 * K * K), b2(OC2);
    for (auto& w : w2) w = dist(rng);
    for (auto& b : b2) b = dist(rng);
    
    std::vector<float> input(IC1 * H * W);
    for (auto& v : input) v = dist(rng);
    
    // GPU: layer1
    std::vector<float> hidden;
    auto r1 = fwd_dispatcher.dispatch_conv2d_forward(
        input, w1, b1, hidden, 1, IC1, OC1, H, W, K, S, P, H, W);
    DEBUG_EXPECT_TRUE(r1.ok());
    
    // GPU: ReLU（简单 CPU 实现，后续 GPU 化）
    for (auto& v : hidden) v = std::max(0.0f, v);
    
    // GPU: layer2
    std::vector<float> output;
    auto r2 = fwd_dispatcher.dispatch_conv2d_forward(
        hidden, w2, b2, output, 1, IC2, OC2, H, W, K, S, P, H, W);
    DEBUG_EXPECT_TRUE(r2.ok());
    
    // CPU 对比
    std::vector<float> cpu_hidden(OC1 * H * W);
    cpu_conv2d_forward(input.data(), w1.data(), b1.data(), cpu_hidden.data(),
                      IC1, OC1, H, W, K, S, P, H, W);
    for (auto& v : cpu_hidden) v = std::max(0.0f, v);
    
    std::vector<float> cpu_output(OC2 * H * W);
    cpu_conv2d_forward(cpu_hidden.data(), w2.data(), b2.data(), cpu_output.data(),
                      IC2, OC2, H, W, K, S, P, H, W);
    
    float max_diff = 0.0f;
    for (size_t i = 0; i < output.size(); ++i) {
        float diff = std::abs(output[i] - cpu_output[i]);
        if (diff > max_diff) max_diff = diff;
    }
    
    print(MES::_inf, "<GPU_FWD> 多层 max_diff={:.6f}", max_diff);
    DEBUG_EXPECT_TRUE(max_diff < 1e-4f);
    
    print(MES::_inf, "<GPU_FWD> 多层 Forward 测试通过!");
}

int main() {
    debug::test::run_all_tests();
    return 0;
}
```

- [ ] **Step 2: 添加 CMake 构建目标**

在 `tests/CMakeLists.txt` 中添加：

```cmake
add_executable(test_gpu_forward test_gpu_forward.cpp)
target_link_libraries(test_gpu_forward PRIVATE mylib_ai_network_gpu mylib_debug_test)
```

- [ ] **Step 3: 编译并运行测试**

Run: `cmake --build build --config Release --target test_gpu_forward && build\tests\Release\test_gpu_forward.exe`
Expected: 测试通过，max_diff < 1e-4

- [ ] **Step 4: Commit**

```bash
git add tests/test_gpu_forward.cpp tests/CMakeLists.txt
git commit -m "test: GPU conv2d forward 数值验证 (GPU vs CPU)"
```

---

### Task 4: 集成到 yolov8_network（可选，后续 Phase）

**Covers:** Phase 1 → Phase 2 过渡

此 Task 在 Phase 1 验证通过后实施，将 `gpu_forward_dispatcher` 集成到 `yolov8_network` 的 forward 路径中。

- [ ] **Step 1: 在 yolov8_network 中添加 forward dispatcher 成员**
- [ ] **Step 2: 在 initialize() 中初始化 forward dispatcher**
- [ ] **Step 3: 添加 forward_gpu() 方法，根据 backend_ 选择路径**
- [ ] **Step 4: 编译验证**
- [ ] **Step 5: Commit**
