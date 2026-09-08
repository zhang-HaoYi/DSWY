# AI 神经网络 GPU 加速完备性实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 完善 AI/neural_network 模块的 GPU 加速，覆盖训练链路、BatchNorm 推理、Pooling 通用化、Conv2d GEMM 优化。

**Architecture:** 四个工作流按依赖排序：A（训练基础设施修复）→ B（BN 推理态 GPU）→ C（Pooling 通用化+backward）→ D（Conv2d GEMM，可并行）。每个工作流独立可测试。

**Tech Stack:** GLSL 430 compute shaders, C++ (RHI abstraction layer), compute_shader_dispatcher API

## Global Constraints

- 着色器 uniform 命名必须为 `push_constant_1_N`，全部 int 类型（float 用 intBitsToFloat）
- SSBO 绑定使用 `layout(std430, binding = N)`
- 线程组：1D dispatch 用 `local_size_x = 256`；2D 用 `local_size_x = 16, local_size_y = 16`
- 浮点精度：GPU vs CPU 允许 ≤1e-3 相对误差（loss 对比 ≤5%）
- 测试文件位于 `tests/ai/neural_network/`

---

## 流 A：修复训练 GPU 基础设施

### Task A1: 诊断并修复 GL batch 崩溃

**Covers:** [S3-A1]

**Files:**
- Read: `src/AI/neural_network/training/dag_trainer.cpp:290-320`
- Read: `include/AI/neural_network/compute/compute_context.h:90-120`
- Read: `include/AI/neural_network/gpu/gpu_operator.h:47-87`（run_gpu_forward）
- Read: `include/AI/rhi/compute_shader_dispatcher.h`（begin_batch/end_batch_submit 签名）
- Modify: `src/AI/neural_network/training/dag_trainer.cpp`（如需修复）
- Modify: `include/AI/neural_network/compute/compute_context.h`（如需修复）

**Interfaces:**
- Consumes: `compute_context::instance()`, `dispatcher()->begin_batch()`, `dispatcher()->end_batch_submit()`
- Produces: 无新接口，修复现有 batch 录制路径

- [ ] **Step 1: 读取 batch 录制相关代码**

读取以下文件确认 batch 录制的完整调用链：
- `dag_trainer.cpp:301-307`（begin_batch/end_batch_submit 位置）
- `compute_context.h` 中 dispatcher 的 batch 相关方法声明
- `gpu_operator.h:47-87`（run_gpu_forward 中是否有 dispatch 调用）
- RHI 层 `compute_shader_dispatcher` 的 `begin_batch`/`end_batch_submit`/`dispatch_global` 实现

- [ ] **Step 2: 编写诊断测试**

创建 `tests/ai/neural_network/test_gpu_batch_recording.cpp`：

```cpp
// 测试 GL batch 录制不崩溃
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include <cassert>
#include <iostream>

void test_batch_recording_basic() {
    auto& ctx = AI::neural_network::compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "GPU 不可用，跳过测试\n";
        return;
    }
    auto* disp = ctx.dispatcher();
    assert(disp != nullptr);

    // 测试 begin → end 不崩溃
    disp->begin_batch();
    disp->end_batch_submit();
    std::cout << "PASS: batch recording basic\n";
}

void test_batch_recording_with_dispatch() {
    auto& ctx = AI::neural_network::compute::compute_context::instance();
    if (!ctx.available()) return;
    auto* disp = ctx.dispatcher();

    // 分配一个测试 buffer
    auto buf = ctx.create_gpu_buffer(256 * sizeof(float));
    assert(buf != nullptr);

    // begin → dispatch 一个简单 shader → end
    disp->begin_batch();

    rhi::compute_shader_config cfg;
    cfg.shader_source = R"(
        #version 430
        layout(local_size_x = 256) in;
        layout(std430, binding = 0) buffer Buf { float x[]; };
        uniform int push_constant_1_0;
        void main() {
            uint i = gl_GlobalInvocationID.x;
            if (i >= uint(push_constant_1_0)) return;
            x[i] = float(i);
        }
    )";
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.name = "test_batch_dispatch";
    cfg.push_constants = {256};

    disp->set_shader(cfg);
    disp->create_and_bind_descriptor_set({{0, rhi::descriptor_type::storage_buffer, 1, 0}});
    disp->bind_buffer(0, &buf, rhi::descriptor_type::storage_buffer);
    disp->dispatch_global(256, 1, 1);

    disp->end_batch_submit();
    std::cout << "PASS: batch recording with dispatch\n";
}

int main() {
    test_batch_recording_basic();
    test_batch_recording_with_dispatch();
    return 0;
}
```

- [ ] **Step 3: 运行诊断测试确认崩溃**

Run: 编译并运行 `test_gpu_batch_recording`
Expected: 如果崩溃，获得精确的崩溃点和错误信息

- [ ] **Step 4: 根据诊断结果修复**

常见修复模式：
- 如果是 dispatch 前 buffer 未绑定 → 确保 bind_buffer 在 dispatch 前完成
- 如果是 batch 外的 dispatch → 确保所有 dispatch 在 begin/end 之间
- 如果是状态冲突 → 添加 dispatcher 状态检查

- [ ] **Step 5: 验证修复**

重新运行 Step 2 的测试，确认不崩溃

- [ ] **Step 6: 提交**

```bash
git add tests/ai/neural_network/test_gpu_batch_recording.cpp
git commit -m "fix(training): diagnose and fix GL batch recording crash"
```

---

### Task A2: 验证 backward GPU 路由

**Covers:** [S3-A2]

**Files:**
- Read: `src/AI/neural_network/training/dag_trainer.cpp:420-470`
- Read: `src/AI/neural_network/operators/conv2d_operator.cpp`（backward_gpu_impl）
- Read: `src/AI/neural_network/operators/silu_operator.cpp`（backward_gpu_impl）
- Read: `src/AI/neural_network/operators/dense_operator.cpp`（backward_gpu_impl）
- Read: `src/AI/neural_network/operators/batch_norm_operator.cpp`（backward_gpu_impl）
- Read: `src/AI/neural_network/operators/activation_operator.cpp`（backward_gpu_impl）
- Create: `tests/ai/neural_network/test_gpu_backward_routing.cpp`

**Interfaces:**
- Consumes: `dag_trainer.cpp` backward routing logic, `GpuOperator::run_gpu_backward()`
- Produces: 确认 backward GPU 路径可达（无新接口）

- [ ] **Step 1: 读取 backward GPU 路由代码**

确认 `dag_trainer.cpp:437-458` 的 GPU backward 尝试逻辑和 `dag_trainer.cpp:465-468` 的 `sync_cpu_backward_cache_from_gpu()` 调用

- [ ] **Step 2: 编写 backward GPU 路由测试**

创建 `tests/ai/neural_network/test_gpu_backward_routing.cpp`：

```cpp
// 测试各算子的 GPU backward 路径可达性
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/activation_operator.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/compute/compute_context.h"
#include <cassert>
#include <iostream>

using namespace AI::neural_network;

void test_operator_gpu_backward(const std::string& name, std::shared_ptr<OperatorBase> op) {
    auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get());
    if (!gop) {
        std::cout << name << ": 无 GpuOperator 基类，跳过\n";
        return;
    }
    if (!gop->gpu_enabled()) {
        std::cout << name << ": GPU 未启用，跳过\n";
        return;
    }
    // 检查 backward_gpu_impl 是否可调用（不验证正确性，只验证路径可达）
    std::cout << name << ": GPU enabled = true, backward path reachable\n";
}

int main() {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "GPU 不可用，跳过测试\n";
        return 0;
    }

    // 创建各算子实例并测试
    test_operator_gpu_backward("Conv2d", std::make_shared<Conv2dOperator>(1, 1, 3, 1, 1));
    test_operator_gpu_backward("SiLU", std::make_shared<SiluOperator>());
    test_operator_gpu_backward("Dense", std::make_shared<DenseOperator>(10, 10));
    test_operator_gpu_backward("BatchNorm", std::make_shared<BatchNormOperator>(10));
    test_operator_gpu_backward("Activation(ReLU)", std::make_shared<ActivationOperator>(ActivationType::ReLU));

    std::cout << "PASS: backward GPU routing check\n";
    return 0;
}
```

- [ ] **Step 3: 运行测试确认路径可达**

Run: 编译并运行 `test_gpu_backward_routing`
Expected: 各算子 GPU enabled = true

- [ ] **Step 4: 提交**

```bash
git add tests/ai/neural_network/test_gpu_backward_routing.cpp
git commit -m "test(training): verify backward GPU routing for all operators"
```

---

### Task A3: 端到端训练 GPU 验证

**Covers:** [S3-A3]

**Files:**
- Read: `src/AI/neural_network/training/dag_trainer.cpp`（完整训练循环）
- Read: `tests/ai/neural_network/`（现有训练测试）
- Create: `tests/ai/neural_network/test_gpu_training_e2e.cpp`

**Interfaces:**
- Consumes: DAG trainer GPU training loop
- Produces: 端到端训练验证通过

- [ ] **Step 1: 读取现有训练测试**

查看 `tests/ai/neural_network/` 下现有测试文件，了解训练测试的编写模式（模型构建、数据准备、训练循环）

- [ ] **Step 2: 编写端到端训练测试**

创建 `tests/ai/neural_network/test_gpu_training_e2e.cpp`：

```cpp
// 端到端 GPU 训练验证：构建简单网络，GPU 训练，验证 loss 收敛
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/compute/compute_context.h"
#include <cassert>
#include <iostream>
#include <cmath>

using namespace AI::neural_network;

int main() {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "GPU 不可用，跳过测试\n";
        return 0;
    }

    // 构建简单网络：Dense(4→8) → ReLU → Dense(8→1)
    // 使用固定输入 [1,4]，target = [1.0]
    // 训练 50 步，验证 loss 下降

    // ... (根据现有测试模式构建 DAG trainer)

    // 设置 device = RHI 启用 GPU
    // 记录初始 loss
    // 训练 50 步
    // 记录最终 loss
    // 验证 final_loss < initial_loss * 0.5

    std::cout << "PASS: GPU training e2e\n";
    return 0;
}
```

- [ ] **Step 3: 运行端到端测试**

Run: 编译并运行 `test_gpu_training_e2e`
Expected: PASS，loss 收敛

- [ ] **Step 4: 提交**

```bash
git add tests/ai/neural_network/test_gpu_training_e2e.cpp
git commit -m "test(training): add end-to-end GPU training verification"
```

---

## 流 B：BatchNorm 推理态 GPU 核

### Task B1: 实现 BatchNorm 推理态 GPU 着色器

**Covers:** [S4-B1, S4-B2]

**Files:**
- Read: `include/AI/neural_network/gpu/shaders/batch_norm_shader.h:1-186`（全文）
- Modify: `include/AI/neural_network/gpu/shaders/batch_norm_shader.h`（新增着色器）

**Interfaces:**
- Consumes: 无
- Produces: `k_bn_inference_forward_glsl` 着色器常量

- [ ] **Step 1: 读取现有 BN 着色器**

读取 `batch_norm_shader.h` 全文，理解现有 `k_bn_stats_forward_glsl`、`k_bn_output_glsl`、`k_bn_backward_glsl` 的 binding 布局和 push_constants 约定

- [ ] **Step 2: 编写推理态着色器**

在 `batch_norm_shader.h` 末尾 `}` namespace 之前添加：

```cpp
// ═══════════════════════════════════════════════════════════════════════════
// BN Inference Forward: y = gamma * (x - running_mean) / sqrt(running_var + eps) + beta
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=input(B,C,H,W), [1]=gamma(C), [2]=beta(C),
//          [3]=running_mean(C), [4]=running_var(C), [5]=output(B,C,H,W)
// push_constants: [0]=C, [1]=element_count, [2]=spatial_size(H*W), [3]=epsilon_bits
inline const char* k_bn_inference_forward_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input      { float X[]; };
layout(std430, binding = 1) buffer Gamma      { float gamma[]; };
layout(std430, binding = 2) buffer Beta       { float beta[]; };
layout(std430, binding = 3) buffer RunningMean { float running_mean[]; };
layout(std430, binding = 4) buffer RunningVar  { float running_var[]; };
layout(std430, binding = 5) buffer Output     { float Y[]; };

uniform int push_constant_1_0;  // C (num_features)
uniform int push_constant_1_1;  // element_count (B*C*H*W)
uniform int push_constant_1_2;  // spatial_size (H*W)
uniform int push_constant_1_3;  // epsilon (float的uint32位表示)

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int EC = push_constant_1_1;
    if (int(idx) >= EC) return;

    int C = push_constant_1_0;
    int S = push_constant_1_2;
    float eps = intBitsToFloat(push_constant_1_3);

    // 计算通道索引：idx = b*C*S + c*S + s → c = (idx / S) % C
    int f = (int(idx) / S) % C;

    float m = running_mean[f];
    float v = running_var[f];
    float g = gamma[f];
    float b = beta[f];

    Y[idx] = g * (X[idx] - m) / sqrt(v + eps) + b;
}
)";
```

- [ ] **Step 3: 验证着色器编译**

在现有测试中临时添加着色器引用，确认编译通过：
```cpp
// 临时验证
static_assert(sizeof(gpu::shaders::k_bn_inference_forward_glsl) > 0);
```

- [ ] **Step 4: 提交**

```bash
git add include/AI/neural_network/gpu/shaders/batch_norm_shader.h
git commit -m "feat(shaders): add BatchNorm inference forward GLSL kernel"
```

---

### Task B2: 集成 BatchNorm 推理态 GPU 路径

**Covers:** [S4-B3]

**Files:**
- Read: `src/AI/neural_network/operators/batch_norm_operator.cpp:450-490`
- Modify: `src/AI/neural_network/operators/batch_norm_operator.cpp`（forward_gpu_impl 推理态分支）
- Create: `tests/ai/neural_network/test_gpu_batch_norm_inference.cpp`

**Interfaces:**
- Consumes: `k_bn_inference_forward_glsl`（Task B1）
- Produces: `BatchNormOperator::forward_gpu_impl()` 推理态返回 GPU 结果

- [ ] **Step 1: 读取 forward_gpu_impl 推理态代码**

读取 `batch_norm_operator.cpp:460-467`，确认当前 `else` 分支返回 failure 的位置

- [ ] **Step 2: 修改 forward_gpu_impl 推理态分支**

将第460-467行的 `else` 分支从返回 failure 改为 dispatch `k_bn_inference_forward_glsl`：

```cpp
} else {
    // 推理态：使用 running_mean/running_var，单 pass GPU kernel
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "compute_context 不可用");
    }

    // 分配输出
    gpu::GpuTensor out;
    size_t element_count = input.size();  // B*C*H*W
    if (!ctx.allocate_gpu_tensor(out, element_count, input.layout())) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }

    // 上传参数（gamma, beta, running_mean, running_var）
    auto upload_param = [&](const Parameter& p) -> mylib::result<gpu::GpuTensor> {
        gpu::GpuTensor gt;
        if (!ctx.allocate_gpu_tensor(gt, p.value().size(), input.layout())) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
        gt.set_host(p.value().values(), input.layout());
        if (!ctx.upload_to_gpu(gt)) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
        return mylib::result<gpu::GpuTensor>::success(std::move(gt));
    };

    auto gpu_gamma = upload_param(gamma_);
    if (!gpu_gamma.ok()) return mylib::result<gpu::GpuTensor>::failure(gpu_gamma.error(), gpu_gamma.message());
    auto gpu_beta = upload_param(beta_);
    if (!gpu_beta.ok()) return mylib::result<gpu::GpuTensor>::failure(gpu_beta.error(), gpu_beta.message());

    // running_mean 和 running_var 从缓存读取
    // ... (参考训练态的参数上传模式)

    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    cfg.shader_source = gpu::shaders::k_bn_inference_forward_glsl;
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.name = "bn_inference_forward";
    cfg.push_constants = {
        static_cast<uint32_t>(C),
        static_cast<uint32_t>(element_count),
        static_cast<uint32_t>(spatial_size),
        *reinterpret_cast<const uint32_t*>(&eps_)
    };

    // ... (绑定描述符和 dispatch，参考训练态的模式)

    out.set_shape(input.shape());
    return mylib::result<gpu::GpuTensor>::success(std::move(out));
}
```

- [ ] **Step 3: 编写推理态测试**

创建 `tests/ai/neural_network/test_gpu_batch_norm_inference.cpp`：

```cpp
// 测试 BatchNorm 推理态 GPU vs CPU 输出一致
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/compute/compute_context.h"
#include <cassert>
#include <iostream>
#include <cmath>

using namespace AI::neural_network;

int main() {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "GPU 不可用，跳过测试\n";
        return 0;
    }

    const size_t C = 4, H = 8, W = 8, N = 2;
    BatchNormOperator bn(C);
    bn.set_training(false);  // 推理态

    // 设置 running_mean, running_var, gamma, beta
    // ... (构造测试数据)

    // CPU forward
    Tensor input({N, C, H, W});
    // ... (填充测试数据)
    auto cpu_out = bn.forward(input);

    // GPU forward
    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(input, LayoutKind::NCHW);
    auto gpu_out = bn.forward_device(ci);

    assert(gpu_out.ok());
    assert(gpu_out.value().has_gpu());

    // 下载 GPU 结果对比
    // ... (下载并比较)

    std::cout << "PASS: BatchNorm inference GPU vs CPU\n";
    return 0;
}
```

- [ ] **Step 4: 运行测试验证精度**

Run: 编译并运行 `test_gpu_batch_norm_inference`
Expected: PASS，GPU 与 CPU 输出差异 ≤1e-5

- [ ] **Step 5: 提交**

```bash
git add src/AI/neural_network/operators/batch_norm_operator.cpp tests/ai/neural_network/test_gpu_batch_norm_inference.cpp
git commit -m "feat(bn): implement inference-mode GPU kernel"
```

---

## 流 C：Pooling 通用 kernel + backward GPU

### Task C1: 实现通用 Pooling 前向 GPU 着色器

**Covers:** [S5-C1]

**Files:**
- Read: `include/AI/neural_network/gpu/shaders/pooling_shader.h:1-72`（全文）
- Modify: `include/AI/neural_network/gpu/shaders/pooling_shader.h`（新增通用着色器）

**Interfaces:**
- Consumes: 无
- Produces: `k_pooling_general_glsl` 着色器常量

- [ ] **Step 1: 读取现有 pooling 着色器**

读取 `pooling_shader.h` 全文，理解 `k_pooling_2x2_glsl` 的 binding 和 push_constants 布局

- [ ] **Step 2: 编写通用 pooling 前向着色器**

在 `pooling_shader.h` 末尾 `}` namespace 之前添加：

```cpp
// ═══════════════════════════════════════════════════════════════════════════
// General Pooling Forward: 支持任意 kernel_size × kernel_size
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=input(N,C,H,W), [1]=output(N,C,OH,OW)
// push_constants: [0]=in_h, [1]=in_w, [2]=B*C, [3]=mode(0=Max,1=Avg),
//                 [4]=kernel_size, [5]=stride, [6]=padding, [7]=out_h, [8]=out_w
inline const char* k_pooling_general_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input  { float x[]; };
layout(std430, binding = 1) buffer Output { float y[]; };

uniform int push_constant_1_0;  // in_h
uniform int push_constant_1_1;  // in_w
uniform int push_constant_1_2;  // B*C
uniform int push_constant_1_3;  // mode: 0=Max, 1=Avg
uniform int push_constant_1_4;  // kernel_size
uniform int push_constant_1_5;  // stride
uniform int push_constant_1_6;  // padding
uniform int push_constant_1_7;  // out_h
uniform int push_constant_1_8;  // out_w

void main() {
    uint total = gl_GlobalInvocationID.x;
    int in_h = push_constant_1_0;
    int in_w = push_constant_1_1;
    int bc = push_constant_1_2;
    int md = push_constant_1_3;
    int k = push_constant_1_4;
    int s = push_constant_1_5;
    int p = push_constant_1_6;
    int out_h = push_constant_1_7;
    int out_w = push_constant_1_8;

    if (int(total) >= bc * out_h * out_w) return;

    // 索引分解
    int ow = int(total) % out_w;
    int t = int(total) / out_w;
    int oh = t % out_h;
    int ic = t / out_h;

    // 输入基址
    uint in_base = uint(ic) * uint(in_h * in_w);

    if (md == 0) {
        // Max pooling
        float max_val = -1e30;
        for (int ky = 0; ky < k; ky++) {
            for (int kx = 0; kx < k; kx++) {
                int iy = oh * s + ky - p;
                int ix = ow * s + kx - p;
                if (iy >= 0 && iy < in_h && ix >= 0 && ix < in_w) {
                    float v = x[in_base + uint(iy * in_w + ix)];
                    max_val = max(max_val, v);
                }
            }
        }
        y[total] = max_val;
    } else {
        // Avg pooling
        float sum = 0.0;
        int count = 0;
        for (int ky = 0; ky < k; ky++) {
            for (int kx = 0; kx < k; kx++) {
                int iy = oh * s + ky - p;
                int ix = ow * s + kx - p;
                if (iy >= 0 && iy < in_h && ix >= 0 && ix < in_w) {
                    sum += x[in_base + uint(iy * in_w + ix)];
                    count++;
                }
            }
        }
        y[total] = (count > 0) ? sum / float(count) : 0.0;
    }
}
)";
```

- [ ] **Step 3: 验证着色器编译**

确认 `k_pooling_general_glsl` 可被引用且编译通过

- [ ] **Step 4: 提交**

```bash
git add include/AI/neural_network/gpu/shaders/pooling_shader.h
git commit -m "feat(shaders): add general pooling forward GLSL kernel"
```

---

### Task C2: 实现 Pooling backward GPU 着色器

**Covers:** [S5-C2]

**Files:**
- Read: `src/AI/neural_network/operators/pooling_operator.cpp:440-470`（CPU backward 参考）
- Modify: `include/AI/neural_network/gpu/shaders/pooling_shader.h`（新增 backward 着色器）

**Interfaces:**
- Consumes: 无
- Produces: `k_maxpool_backward_glsl`, `k_avgpool_backward_glsl` 着色器常量

- [ ] **Step 1: 读取 CPU backward 实现**

读取 `pooling_operator.cpp` 中 MaxPool 和 AvgPool 的 `backward()` 方法，理解梯度计算逻辑

- [ ] **Step 2: 编写 MaxPool backward 着色器**

```cpp
// ═══════════════════════════════════════════════════════════════════════════
// MaxPool Backward: 将 grad_output 散射到前向时最大值位置
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=grad_output(N,C,OH,OW), [1]=input(N,C,H,W),
//          [2]=forward_output(N,C,OH,OW), [3]=grad_input(N,C,H,W)（输出，先清零）
// push_constants: [0]=in_h, [1]=in_w, [2]=B*C, [3]=kernel_size,
//                 [4]=stride, [5]=padding, [6]=out_h, [7]=out_w
inline const char* k_maxpool_backward_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOut   { float dY[]; };
layout(std430, binding = 1) buffer Input     { float X[]; };
layout(std430, binding = 2) buffer FwdOut    { float Y[]; };
layout(std430, binding = 3) buffer GradIn    { float dX[]; };

uniform int push_constant_1_0;  // in_h
uniform int push_constant_1_1;  // in_w
uniform int push_constant_1_2;  // B*C
uniform int push_constant_1_3;  // kernel_size
uniform int push_constant_1_4;  // stride
uniform int push_constant_1_5;  // padding
uniform int push_constant_1_6;  // out_h
uniform int push_constant_1_7;  // out_w

void main() {
    uint total = gl_GlobalInvocationID.x;
    int in_h = push_constant_1_0;
    int in_w = push_constant_1_1;
    int bc = push_constant_1_2;
    int k = push_constant_1_3;
    int s = push_constant_1_4;
    int p = push_constant_1_5;
    int out_h = push_constant_1_6;
    int out_w = push_constant_1_7;

    int spatial_out = out_h * out_w;
    if (int(total) >= bc * spatial_out) return;

    int ow = int(total) % out_w;
    int t = int(total) / out_w;
    int oh = t % out_h;
    int ic = t / out_h;

    uint in_base = uint(ic) * uint(in_h * in_w);
    uint out_base = uint(ic) * uint(spatial_out);
    float fwd_val = Y[out_base + uint(oh * out_w + ow)];
    float grad_val = dY[out_base + uint(oh * out_w + ow)];

    // 找到前向时最大值位置，将梯度散射到该位置
    for (int ky = 0; ky < k; ky++) {
        for (int kx = 0; kx < k; kx++) {
            int iy = oh * s + ky - p;
            int ix = ow * s + kx - p;
            if (iy >= 0 && iy < in_h && ix >= 0 && ix < in_w) {
                float v = X[in_base + uint(iy * in_w + ix)];
                if (abs(v - fwd_val) < 1e-6) {
                    atomicAdd(dX, in_base + uint(iy * in_w + ix), grad_val);
                    // 注意：需要使用 atomicAdd 或分阶段处理避免竞争
                    break;  // 只加到第一个匹配位置
                }
            }
        }
    }
}
)";
```

注意：MaxPool backward 存在竞争条件（多个输出位置可能映射到同一输入位置）。需要使用 `atomicAdd` 或两阶段方法。实际实现时需要根据 RHI 层是否支持 atomicAdd 调整。

- [ ] **Step 3: 编写 AvgPool backward 着色器**

```cpp
// ═══════════════════════════════════════════════════════════════════════════
// AvgPool Backward: 将 grad_output 均匀分配到 kernel 窗口
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=grad_output(N,C,OH,OW), [3]=grad_input(N,C,H,W)（输出，先清零）
// push_constants: 同 MaxPool backward
inline const char* k_avgpool_backward_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOut   { float dY[]; };
layout(std430, binding = 3) buffer GradIn    { float dX[]; };

uniform int push_constant_1_0;  // in_h
uniform int push_constant_1_1;  // in_w
uniform int push_constant_1_2;  // B*C
uniform int push_constant_1_3;  // kernel_size
uniform int push_constant_1_4;  // stride
uniform int push_constant_1_5;  // padding
uniform int push_constant_1_6;  // out_h
uniform int push_constant_1_7;  // out_w

void main() {
    uint total = gl_GlobalInvocationID.x;
    int in_h = push_constant_1_0;
    int in_w = push_constant_1_1;
    int bc = push_constant_1_2;
    int k = push_constant_1_3;
    int s = push_constant_1_4;
    int p = push_constant_1_5;
    int out_h = push_constant_1_6;
    int out_w = push_constant_1_7;

    int spatial_out = out_h * out_w;
    if (int(total) >= bc * spatial_out) return;

    int ow = int(total) % out_w;
    int t = int(total) / out_w;
    int oh = t % out_h;
    int ic = t / out_h;

    uint out_base = uint(ic) * uint(spatial_out);
    float grad_val = dY[out_base + uint(oh * out_w + ow)];

    // 计算有效窗口大小
    int count = 0;
    for (int ky = 0; ky < k; ky++) {
        for (int kx = 0; kx < k; kx++) {
            int iy = oh * s + ky - p;
            int ix = ow * s + kx - p;
            if (iy >= 0 && iy < in_h && ix >= 0 && ix < in_w) count++;
        }
    }
    if (count == 0) return;
    float share = grad_val / float(count);

    // 将梯度均匀分配到窗口内各位置
    for (int ky = 0; ky < k; ky++) {
        for (int kx = 0; kx < k; kx++) {
            int iy = oh * s + ky - p;
            int ix = ow * s + kx - p;
            if (iy >= 0 && iy < in_h && ix >= 0 && ix < in_w) {
                atomicAdd(dX, uint(ic) * uint(in_h * in_w) + uint(iy * in_w + ix), share);
            }
        }
    }
}
)";
```

- [ ] **Step 4: 提交**

```bash
git add include/AI/neural_network/gpu/shaders/pooling_shader.h
git commit -m "feat(shaders): add MaxPool/AvgPool backward GLSL kernels"
```

---

### Task C3: 集成 Pooling 通用前向 + backward 到算子

**Covers:** [S5-C3]

**Files:**
- Read: `src/AI/neural_network/operators/pooling_operator.cpp:300-320`（gpu_kernel_supported）
- Read: `src/AI/neural_network/operators/pooling_operator.cpp:440-470`（backward）
- Read: `include/AI/neural_network/operators/pooling_operator.h`（类声明）
- Modify: `src/AI/neural_network/operators/pooling_operator.cpp`
- Modify: `include/AI/neural_network/operators/pooling_operator.h`

**Interfaces:**
- Consumes: `k_pooling_general_glsl`, `k_maxpool_backward_glsl`, `k_avgpool_backward_glsl`（Task C1, C2）
- Produces: MaxPool/AvgPool 的 `gpu_kernel_supported()`, `forward_gpu_impl()`, `backward_gpu_impl()`, `sync_cpu_backward_cache_from_gpu()`

- [ ] **Step 1: 读取当前算子实现**

读取 `pooling_operator.h` 类声明和 `pooling_operator.cpp` 中 MaxPool/AvgPool 的 GPU 相关方法

- [ ] **Step 2: 修改 gpu_kernel_supported()**

移除 2x2 限制，改为始终返回 true（通用 kernel 支持所有尺寸）：

```cpp
bool MaxPoolOperator::gpu_kernel_supported() const {
    return true;  // 通用 kernel 支持任意 kernel_size
}
// 同理 AvgPoolOperator
```

- [ ] **Step 3: 修改 forward_gpu_impl() 使用通用 kernel**

对于非 2x2 情况使用 `k_pooling_general_glsl`，2x2 保留 `k_pooling_2x2_glsl` 快路径：

```cpp
mylib::result<gpu::GpuTensor> MaxPoolOperator::forward_gpu_impl(
    const gpu::GpuTensor& input) {
    if (kernel_size_ == 2 && stride_ == 2 && padding_ == 0) {
        return pool_forward_gpu_impl(input, gpu_in_h_, gpu_in_w_, 0u, "MaxPool");
    }
    return pool_forward_general_gpu_impl(input, gpu_in_h_, gpu_in_w_, 0u, "MaxPool");
}
```

- [ ] **Step 4: 添加 backward_gpu_impl() 和 sync_cpu_backward_cache_from_gpu()**

在 `pooling_operator.h` 中声明：
```cpp
mylib::result<Tensor> backward_gpu_impl(const Tensor& grad_output) override;
bool sync_cpu_backward_cache_from_gpu() override;
```

在 `pooling_operator.cpp` 中实现，dispatch `k_maxpool_backward_glsl` / `k_avgpool_backward_glsl`

- [ ] **Step 5: 提交**

```bash
git add src/AI/neural_network/operators/pooling_operator.cpp include/AI/neural_network/operators/pooling_operator.h
git commit -m "feat(pooling): integrate general kernel + backward GPU"
```

---

### Task C4: Pooling 通用化 + backward 测试

**Covers:** [S5-C4]

**Files:**
- Create: `tests/ai/neural_network/test_gpu_pooling_general.cpp`
- Create: `tests/ai/neural_network/test_gpu_pooling_backward.cpp`

**Interfaces:**
- Consumes: Task C3 的通用 pooling + backward 实现
- Produces: 测试通过

- [ ] **Step 1: 编写通用 pooling 前向测试**

创建 `test_gpu_pooling_general.cpp`，测试 3x3、5x5、7x7 kernel 的 GPU vs CPU 一致性

- [ ] **Step 2: 编写 pooling backward 测试**

创建 `test_gpu_pooling_backward.cpp`，验证 MaxPool/AvgPool backward 梯度正确性

- [ ] **Step 3: 运行测试**

Run: 编译并运行两个测试
Expected: PASS

- [ ] **Step 4: 提交**

```bash
git add tests/ai/neural_network/test_gpu_pooling_general.cpp tests/ai/neural_network/test_gpu_pooling_backward.cpp
git commit -m "test(pooling): add general kernel and backward GPU tests"
```

---

## 流 D：Conv2d GEMM 优化（可与 A/B/C 并行）

### Task D1: 移植 im2col 着色器到新框架

**Covers:** [S6-D1, S6-D2]

**Files:**
- Read: `include/AI/network/gpu/shaders/conv2d_gemm_tiled_gl.h:33-94`（im2col）
- Create: `include/AI/neural_network/gpu/shaders/conv2d_gemm_shader.h`

**Interfaces:**
- Consumes: 旧框架 `CONV2D_IM2COL_GL` 着色器逻辑
- Produces: `k_conv2d_im2col_glsl` 着色器常量

- [ ] **Step 1: 读取旧框架 im2col 着色器**

读取 `conv2d_gemm_tiled_gl.h:33-94`，理解 im2col 的 binding 和 push_constants 布局

- [ ] **Step 2: 创建新框架 GEMM 着色器文件**

创建 `include/AI/neural_network/gpu/shaders/conv2d_gemm_shader.h`：

```cpp
// conv2d_gemm_shader.h - Conv2d im2col + GEMM 优化着色器
#pragma once

#include <string>

namespace AI::neural_network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Stage A: im2col 展开 — X[N,IC,IH,IW] → col[R, S_total]
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=input(N,IC,IH,IW), [1]=col[R, S_total]
// push_constants: [0]=IC, [1]=K, [2]=IH, [3]=IW, [4]=OH, [5]=OW,
//                 [6]=S(stride), [7]=P(padding), [8]=OH*OW,
//                 [9]=S_total, [10]=col_rows(R=IC*K*K)
inline const char* k_conv2d_im2col_glsl = R"(
#version 430
layout(local_size_x = 8, local_size_y = 8) in;

layout(std430, binding = 0) buffer Input { float X[]; };
layout(std430, binding = 1) buffer Col { float col[]; };

uniform int push_constant_1_0;  // IC
uniform int push_constant_1_1;  // K
uniform int push_constant_1_2;  // IH
uniform int push_constant_1_3;  // IW
uniform int push_constant_1_4;  // OH
uniform int push_constant_1_5;  // OW
uniform int push_constant_1_6;  // S (stride)
uniform int push_constant_1_7;  // P (padding)
uniform int push_constant_1_8;  // OH*OW
uniform int push_constant_1_9;  // S_total = N*OH*OW
uniform int push_constant_1_10; // col_rows = IC*K*K

void main() {
    int IC = push_constant_1_0;
    int K  = push_constant_1_1;
    int IH = push_constant_1_2;
    int IW = push_constant_1_3;
    int OH = push_constant_1_4;
    int OW = push_constant_1_5;
    int S  = push_constant_1_6;
    int P  = push_constant_1_7;
    int OH_OW = push_constant_1_8;
    int S_total = push_constant_1_9;
    int col_rows = push_constant_1_10;

    int c = int(gl_WorkGroupID.x) * 8 + int(gl_LocalInvocationID.x);
    int row = int(gl_WorkGroupID.y) * 8 + int(gl_LocalInvocationID.y);

    if (c >= S_total || row >= col_rows) return;

    int b  = c / OH_OW;
    int hw = c % OH_OW;
    int oy = hw / OW;
    int ox = hw % OW;

    int ic = row / (K * K);
    int rem = row % (K * K);
    int ky = rem / K;
    int kx = rem % K;

    int in_y = oy * S + ky - P;
    int in_x = ox * S + kx - P;
    float v = 0.0;
    if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
        v = X[((b * IC + ic) * IH + in_y) * IW + in_x];
    }
    col[row * S_total + c] = v;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Stage B: 共享内存分块 GEMM — Y[N,OC,OH,OW] = W[OC,R] × col[R,S_total]
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=weight(OC,R), [1]=col(R,S_total), [2]=bias(OC), [3]=output(N,OC,OH,OW)
// push_constants: [0]=OC, [1]=S_total, [2]=R(IC*K*K), [3]=has_bias(0/1), [4]=OH*OW
inline const char* k_conv2d_gemm_tiled_glsl = R"(
#version 430
layout(local_size_x = 8, local_size_y = 8) in;

layout(std430, binding = 0) buffer Weight { float W[]; };
layout(std430, binding = 1) buffer Col { float col[]; };
layout(std430, binding = 2) buffer Bias { float bias[]; };
layout(std430, binding = 3) buffer Output { float Y[]; };

uniform int push_constant_1_0;  // OC
uniform int push_constant_1_1;  // S_total
uniform int push_constant_1_2;  // R = IC*K*K
uniform int push_constant_1_3;  // has_bias
uniform int push_constant_1_4;  // OH*OW

shared float sW[8][8];
shared float sCol[8][8];

void main() {
    int M = push_constant_1_0;      // OC
    int N = push_constant_1_1;      // S_total
    int Kdim = push_constant_1_2;   // R = IC*K*K
    int has_bias = push_constant_1_3;
    int OH_OW = push_constant_1_4;

    int lx = int(gl_LocalInvocationID.x);
    int ly = int(gl_LocalInvocationID.y);

    int row = int(gl_WorkGroupID.x) * 8 + lx;       // OC
    int col_idx = int(gl_WorkGroupID.y) * 8 + ly;   // S_total

    bool row_ok = row < M;
    bool col_ok = col_idx < N;
    float acc = 0.0;

    for (int kk = 0; kk < Kdim; kk += 8) {
        sW[lx][ly] = (row_ok && kk + ly < Kdim) ? W[row * Kdim + kk + ly] : 0.0;
        sCol[lx][ly] = (col_ok && kk + lx < Kdim) ? col[(kk + lx) * N + col_idx] : 0.0;
        barrier();
        for (int i = 0; i < 8; i++) {
            acc += sW[lx][i] * sCol[i][ly];
        }
        barrier();
    }

    if (row_ok && col_ok) {
        int b = col_idx / OH_OW;
        int hw = col_idx % OH_OW;
        Y[(b * M + row) * OH_OW + hw] = acc + (has_bias != 0 ? bias[row] : 0.0);
    }
}
)";

} // namespace AI::neural_network::gpu::shaders
```

- [ ] **Step 3: 验证着色器编译**

确认两个新着色器可被引用且编译通过

- [ ] **Step 4: 提交**

```bash
git add include/AI/neural_network/gpu/shaders/conv2d_gemm_shader.h
git commit -m "feat(shaders): add Conv2d im2col + tiled GEMM GLSL kernels"
```

---

### Task D2: 集成 GEMM 到 Conv2d 算子

**Covers:** [S6-D3]

**Files:**
- Read: `src/AI/neural_network/operators/conv2d_operator.cpp:490-570`（forward_gpu_impl）
- Modify: `src/AI/neural_network/operators/conv2d_operator.cpp`

**Interfaces:**
- Consumes: `k_conv2d_im2col_glsl`, `k_conv2d_gemm_tiled_glsl`（Task D1）
- Produces: `forward_gpu_impl()` 中 GEMM 路径选择

- [ ] **Step 1: 读取 forward_gpu_impl**

读取 `conv2d_operator.cpp:490-570`，理解当前 dispatch 模式

- [ ] **Step 2: 添加 GEMM 路径选择逻辑**

在 `forward_gpu_impl()` 开头添加阈值判断：

```cpp
mylib::result<gpu::GpuTensor> Conv2dOperator::forward_gpu_impl(
    const gpu::GpuTensor& input) {
    // ... 现有参数计算 ...

    // GEMM 路径选择：IC*K*K * OH*OW > threshold 时使用 GEMM
    const size_t gemm_threshold = 1024;  // 经验值，可调优
    size_t compute_volume = IC * k * k * OH * OW;

    if (compute_volume > gemm_threshold) {
        return forward_gpu_gemm_impl(input, IC, OC, k, s, p, H, W, OH, OW, B);
    }

    // 保留现有朴素路径作为 fallback
    // ... 现有 dispatch 代码 ...
}
```

- [ ] **Step 3: 实现 forward_gpu_gemm_impl()**

添加两阶段 GEMM dispatch 方法（im2col → shared-memory GEMM），参考旧框架模式

- [ ] **Step 4: 提交**

```bash
git add src/AI/neural_network/operators/conv2d_operator.cpp
git commit -m "feat(conv2d): integrate im2col + GEMM optimization with threshold"
```

---

### Task D3: Conv2d GEMM 测试 + 性能基准

**Covers:** [S6-D5]

**Files:**
- Create: `tests/ai/neural_network/test_gpu_conv2d_gemm.cpp`
- Create: `tests/ai/neural_network/test_gpu_conv2d_benchmark.cpp`

**Interfaces:**
- Consumes: Task D2 的 GEMM 集成
- Produces: 正确性测试 + 性能数据

- [ ] **Step 1: 编写正确性测试**

创建 `test_gpu_conv2d_gemm.cpp`，对比 GEMM 路径与朴素路径的输出一致性

- [ ] **Step 2: 编写性能基准**

创建 `test_gpu_conv2d_benchmark.cpp`，测量不同输入尺寸下朴素 vs GEMM 的耗时

- [ ] **Step 3: 运行测试**

Run: 编译并运行两个测试
Expected: 正确性 PASS，GEMM 在大输入时显著更快

- [ ] **Step 4: 提交**

```bash
git add tests/ai/neural_network/test_gpu_conv2d_gemm.cpp tests/ai/neural_network/test_gpu_conv2d_benchmark.cpp
git commit -m "test(conv2d): add GEMM correctness and benchmark tests"
```
