# Dense/Conv2d/BN GPU 核实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 为 Dense/Conv2d/BN 三个有状态算子实现 GPU forward + backward 核，基于旧框架 GLSL shader 模式，遵循 `push_constant_1_N` + `int` 类型约束。

**Architecture:** 每个算子继承 `OperatorBase + GpuOperator`，override `forward_device`/`forward_gpu_impl`，GPU 不可用时自动回退 CPU。Shader 独立成文件于 `gpu/shaders/`。权重/梯度 GPU buffer 由算子内 `GpuTensor` 持有，复用 `compute_context` 分配。

**Tech Stack:** GLSL 430 compute shader, RHI compute_shader_dispatcher, OpenGL backend (GLSL先行，DX12后补)

## Global Constraints

- 布局约束：算子须遵守 `LayoutKind::image[B,C,H,W]`，GPU buffer 排布/shader 索引须与布局一致
- `【约束】uniform必须命名为push_constant_1_N，全部为int类型`（旧框架硬约束，见 conv2d_forward_gl.h:11）
- float 传参用 `intBitsToFloat()` 转换（epsilon 等浮点 push constant）
- 设备不进入 NetworkConfig，只入 TrainConfig.device / InferenceEngine::set_device
- GPU 逻辑不污染 OperatorBase 抽象层；GpuOperator 基类仅留默认回退钩子
- `compute_shader.h` 为弃用文件，新 shader 独立成文件
- RHI 就繁原则；设备一致性/最少传输（同链零传输、跨边界 ≤1 次上传）

## 文件结构

### 新增
```
include/AI/neural_network/gpu/shaders/
├── dense_shader.h           # Dense forward + backward GLSL
├── batch_norm_shader.h      # BN stats + output + backward GLSL
└── conv2d_shader.h          # Conv2d forward direct + backward GLSL
```

### 修改
```
include/AI/neural_network/operators/dense_operator.h      # +GpuOperator 继承
include/AI/neural_network/operators/conv2d_operator.h     # +GpuOperator 继承
include/AI/neural_network/operators/batch_norm_operator.h # +GpuOperator 继承
src/AI/neural_network/operators/dense_operator.cpp         # GPU forward/backward 实现
src/AI/neural_network/operators/conv2d_operator.cpp        # GPU forward/backward 实现
src/AI/neural_network/operators/batch_norm_operator.cpp    # GPU forward/backward 实现
tests/ai/neural_network/CMakeLists.txt                     # 注册测试
```

### 新增测试
```
tests/ai/neural_network/test_gpu_dense.cpp
tests/ai/neural_network/test_gpu_conv2d.cpp
tests/ai/neural_network/test_gpu_batch_norm.cpp
```

---

## Task 1: Dense GPU 核（forward + backward）

**Covers:** Dense 算子 GPU 化（最简单，复用 matmul 16x16 shared-tile 模式）

**Files:**
- Create: `include/AI/neural_network/gpu/shaders/dense_shader.h`
- Create: `tests/ai/neural_network/test_gpu_dense.cpp`
- Modify: `include/AI/neural_network/operators/dense_operator.h:22` (+GpuOperator)
- Modify: `src/AI/neural_network/operators/dense_operator.cpp` (GPU 实现)
- Modify: `tests/ai/neural_network/CMakeLists.txt` (注册测试)

**Interfaces:**
- Consumes: `GpuOperator` 基类, `compute_context`, `GpuTensor`, `ComputeInput/ComputeOutput`
- Produces: `DenseOperator::forward_device()`, `forward_gpu_impl()`, `backward_gpu_impl()`

### Dense Forward Shader

```glsl
// dense_shader.h — Dense forward: Y = X * W^T + bias
// binding: [0]=input(batch, in_features), [1]=weight(out, in), [2]=bias(out), [3]=output(batch, out)
// push_constants: [0]=batch, [1]=out_features, [2]=in_features
// 线程映射：1D, 每线程处理一个输出元素
// 【约束】uniform必须命名为push_constant_1_N，全部为int类型
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input  { float X[]; };
layout(std430, binding = 1) buffer Weight { float W[]; };
layout(std430, binding = 2) buffer Bias   { float b[]; };
layout(std430, binding = 3) buffer Output { float Y[]; };

uniform int push_constant_1_0;  // batch
uniform int push_constant_1_1;  // out_features
uniform int push_constant_1_2;  // in_features

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int batch = push_constant_1_0;
    int out_f = push_constant_1_1;
    int in_f = push_constant_1_2;
    int total = batch * out_f;
    if (int(idx) >= total) return;

    int row = int(idx) / out_f;  // batch index
    int col = int(idx) % out_f;  // output feature index

    float sum = b[col];
    for (int k = 0; k < in_f; k++) {
        sum += X[row * in_f + k] * W[col * in_f + k];
    }
    Y[idx] = sum;
}
```

### Dense Backward Shader (grad_input)

```glsl
// grad_input: dX = dY * W  (batch, out) x (out, in) → (batch, in)
// binding: [0]=grad_out(batch, out), [1]=weight(out, in), [2]=grad_in(batch, in)
// push_constants: [0]=batch, [1]=out_features, [2]=in_features
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOut  { float dY[]; };
layout(std430, binding = 1) buffer Weight   { float W[]; };
layout(std430, binding = 2) buffer GradIn   { float dX[]; };

uniform int push_constant_1_0;  // batch
uniform int push_constant_1_1;  // out_features
uniform int push_constant_1_2;  // in_features

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int batch = push_constant_1_0;
    int out_f = push_constant_1_1;
    int in_f = push_constant_1_2;
    if (int(idx) >= batch * in_f) return;

    int row = int(idx) / in_f;
    int col = int(idx) % in_f;

    float sum = 0.0;
    for (int j = 0; j < out_f; j++) {
        sum += dY[row * out_f + j] * W[j * in_f + col];
    }
    dX[idx] = sum;
}
```

### Dense Backward Shader (grad_weights + grad_bias)

```glsl
// grad_weights: dW = dY^T * X → (out, in)
// grad_bias: db = sum_over_batch(dY) → (out)
// 合并为一个 shader，每个线程处理一个 dW 元素；db 用单独 pass（简单 reduce）
// binding: [0]=grad_out(batch, out), [1]=input(batch, in), [2]=dW(out, in), [3]=db(out)
// push_constants: [0]=batch, [1]=out_features, [2]=in_features
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOut { float dY[]; };
layout(std430, binding = 1) buffer Input  { float X[]; };
layout(std430, binding = 2) buffer GradW  { float dW[]; };
layout(std430, binding = 3) buffer GradB  { float db[]; };

uniform int push_constant_1_0;  // batch
uniform int push_constant_1_1;  // out_features
uniform int push_constant_1_2;  // in_features

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int B = push_constant_1_0;
    int OF = push_constant_1_1;
    int IF = push_constant_1_2;
    int total = OF * IF;

    if (int(idx) < total) {
        // dW element
        int oc = int(idx) / IF;
        int ic = int(idx) % IF;
        float sum = 0.0;
        for (int b = 0; b < B; b++) {
            sum += dY[b * OF + oc] * X[b * IF + ic];
        }
        dW[idx] = sum;
    }

    // db: 用另一个 dispatch 或同一 dispatch 的后半段
    // 简化：单独 dispatch，每线程一个 oc
}
```

### 实现步骤

- [ ] **Step 1:** 创建 `dense_shader.h`，写入 forward + grad_input + grad_weights 三个 GLSL shader
- [ ] **Step 2:** 修改 `dense_operator.h`，添加 `GpuOperator` 继承和 GPU 钩子声明
- [ ] **Step 3:** 在 `dense_operator.cpp` 中实现 `forward_gpu_impl` / `backward_gpu_impl` / `forward_device`
- [ ] **Step 4:** 编写 `test_gpu_dense.cpp`（forward 对拍 + backward 对拍 + CPU 回退）
- [ ] **Step 5:** CMakeLists.txt 注册测试，编译运行验证
- [ ] **Step 6:** Commit

---

## Task 2: BatchNorm GPU 核

**Covers:** BN 算子 GPU 化（训练统计 + 输出重建 + backward）

**Files:**
- Create: `include/AI/neural_network/gpu/shaders/batch_norm_shader.h`
- Create: `tests/ai/neural_network/test_gpu_batch_norm.cpp`
- Modify: `include/AI/neural_network/operators/batch_norm_operator.h:23` (+GpuOperator)
- Modify: `src/AI/neural_network/operators/batch_norm_operator.cpp` (GPU 实现)
- Modify: `tests/ai/neural_network/CMakeLists.txt`

**Interfaces:**
- Consumes: `GpuOperator` 基类, `compute_context`, `GpuTensor`, `ComputeInput/ComputeOutput`
- Produces: `BatchNormOperator::forward_device()`, `forward_gpu_impl()`, `backward_gpu_impl()`

### BN Shader 拆分（仿旧框架 3 shader 模式）

1. **batch_stats_forward**: 训练态计算 mean/var/std_dev/normalized
   - binding: [0]=input, [1]=mean(C), [2]=var(C), [3]=std_dev(C), [4]=normalized
   - push: [0]=C, [1]=element_count, [2]=spatial_size, [3]=batch_size, [4]=epsilon_bits
   - 每线程处理一个 channel，串行遍历 N*S 元素

2. **bn_output**: 重建输出 = gamma * normalized + beta
   - binding: [0]=normalized, [1]=gamma(C), [2]=beta(C), [3]=output
   - push: [0]=C, [1]=element_count, [2]=spatial_size

3. **batchnorm_backward**: 计算 grad_input/grad_gamma/grad_beta
   - binding: [0]=input, [1]=grad_out, [2]=gamma, [3]=mean, [4]=var, [5]=grad_in, [6]=grad_gamma, [7]=grad_beta
   - push: [0]=C, [1]=element_count, [2]=epsilon_bits, [3]=spatial_size

### 实现步骤

- [ ] **Step 1:** 创建 `batch_norm_shader.h`，写入 3 个 GLSL shader（复用旧框架源码，改命名空间）
- [ ] **Step 2:** 修改 `batch_norm_operator.h`，添加 `GpuOperator` 继承
- [ ] **Step 3:** 实现 `forward_gpu_impl`（训练：batch_stats → bn_output；推理：直接用 running stats 做 bn_output）和 `backward_gpu_impl`
- [ ] **Step 4:** 编写 `test_gpu_batch_norm.cpp`（训练态 forward + 推理态 forward + backward 对拍）
- [ ] **Step 5:** CMakeLists.txt 注册，编译运行验证
- [ ] **Step 6:** Commit

---

## Task 3: Conv2d GPU 核

**Covers:** Conv2d 算子 GPU 化（直卷 forward + backward 3 步）

**Files:**
- Create: `include/AI/neural_network/gpu/shaders/conv2d_shader.h`
- Create: `tests/ai/neural_network/test_gpu_conv2d.cpp`
- Modify: `include/AI/neural_network/operators/conv2d_operator.h:23` (+GpuOperator)
- Modify: `src/AI/neural_network/operators/conv2d_operator.cpp` (GPU 实现)
- Modify: `tests/ai/neural_network/CMakeLists.txt`

**Interfaces:**
- Consumes: `GpuOperator` 基类, `compute_context`, `GpuTensor`, `ComputeInput/ComputeOutput`
- Produces: `Conv2dOperator::forward_device()`, `forward_gpu_impl()`, `backward_gpu_impl()`

### Conv2d Shader 拆分（直卷路径，仿旧框架）

1. **conv2d_forward_direct**: 每线程一个输出像素，三重循环 IC*K*K
   - binding: [0]=weight(OC,IC,K,K), [1]=input(N,IC,IH,IW), [2]=bias(OC), [3]=output(N,OC,OH,OW)
   - push: [0]=OC,[1]=IC,[2]=K,[3]=OH,[4]=OW,[5]=IH,[6]=IW,[7]=S,[8]=P,[12]=N
   - local_size = (16, 16, 1)，dispatch = (OW, OH, N*OC)

2. **conv2d_grad_input**: C = W^T * G（融合 col2im）
   - binding: [0]=W, [1]=G(grad_out), [2]=C(grad_in)
   - push: [0]=IC,[1]=OC,[2]=K,[3]=OH,[4]=OW,[5]=OC*K*K,[6]=S,[7]=P,[8]=IH,[9]=IW

3. **conv2d_grad_weights**: dW = G^T * X_im2col（融合 im2col）
   - binding: [0]=G, [1]=X, [2]=dW
   - push: [0]=OC,[1]=IC,[2]=K,[3]=OH,[4]=OW,[5]=IC*K*K,[6]=S,[7]=P,[8]=IH,[9]=IW

4. **conv2d_grad_bias**: db = sum_spatial(G)
   - binding: [0]=G, [1]=db
   - push: [0]=OC,[1]=OH,[2]=OW,[3]=batch*OH*OW

### 实现步骤

- [ ] **Step 1:** 创建 `conv2d_shader.h`，写入 4 个 GLSL shader
- [ ] **Step 2:** 修改 `conv2d_operator.h`，添加 `GpuOperator` 继承
- [ ] **Step 3:** 实现 `forward_gpu_impl`（直卷路径）和 `backward_gpu_impl`（3 步 dispatch）
- [ ] **Step 4:** 编写 `test_gpu_conv2d.cpp`（forward 对拍 + backward 3 步对拍 + 回退）
- [ ] **Step 5:** CMakeLists.txt 注册，编译运行验证
- [ ] **Step 6:** Commit

---

## Task 4: 端到端验证 + CPU 回归

**Covers:** 确保 GPU 改动不破坏 CPU 路径，batch_train 仍 PASSED

- [ ] **Step 1:** 运行全部 GPU 对拍测试（test_gpu_activation, test_gpu_pooling, test_gpu_dense, test_gpu_conv2d, test_gpu_batch_norm）
- [ ] **Step 2:** 运行 batch_train CPU 回归测试
- [ ] **Step 3:** 运行已有的 test_operators / test_conv2d_op / test_bn_op 确认无回归
- [ ] **Step 4:** 最终 Commit + 更新 CONTEXT.md / CHANGELOG.md
