# RHI-GL AI网络Backward GPU加速重构实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 重构RHI-GL设备的AI网络GPU加速逻辑，实现backward阶段GPU加速（forward保持CPU），解决TDR大图挂死问题

**Architecture:** 
- gpu_backend重命名为gpu_device_manager（为多GPU架构做准备）
- 新建gpu_backward_dispatcher实现tiling分块调度
- 所有backward操作通过RHI直连路径执行
- 通用元素数阈值分块策略防止TDR

**Tech Stack:** C++20, RHI (OpenGL), Compute Shaders (GLSL), SSBO, Push Constants

---

## Global Constraints

- 仅考虑OpenGL后端（DX12后续单独处理）
- Forward保持CPU不变
- Backward所有操作均需GPU加速（conv2d, pool, activation, norm, elementwise）
- GPU失败时自动回退CPU并打印MES::_war级日志
- TDR防护：单次dispatch最大元素数 ≤ 16M
- 保持向后兼容：现有调用方无需修改

### 日志规范

- **格式**: `<ModuleName> 日志内容`，允许 `{}` 格式化
- **日志级别**:
  - `MES::_log` - 详细日志，过滤但落盘（如：tiling分块数、每块耗时）
  - `MES::_inf` - 重要信息，仅出现一次（如：初始化成功、后端类型、设备信息）
  - `MES::_war` - 警告，GPU失败回退CPU时使用
  - `MES::_err` - 错误，初始化失败、缓冲区创建失败等
- **模块名称**: `<GPU_Backward_Dispatcher>` 用于dispatcher模块，`<GPU_Device_Manager>` 用于设备管理

---

## 文件结构

| 操作 | 文件路径 | 职责 |
|------|----------|------|
| Modify | `include/AI/network/gpu/gpu_backend.h` | 重命名类为gpu_device_manager，保持接口 |
| Modify | `include/AI/network/gpu/gpu_backend.h` | gpu_buffer重命名为gpu_tensor |
| Create | `include/AI/network/gpu/gpu_backward_dispatcher.h` | 新：backward分块调度器 |
| Create | `include/AI/network/gpu/shaders/` | 新：着色器文件夹 |
| Create | `include/AI/network/gpu/shaders/conv2d_backward_gl.h` | Conv2d backward GLSL |
| Create | `include/AI/network/gpu/shaders/pool_backward_gl.h` | Pool backward GLSL |
| Create | `include/AI/network/gpu/shaders/activation_backward_gl.h` | Activation backward GLSL |
| Create | `include/AI/network/gpu/shaders/norm_backward_gl.h` | Norm backward GLSL |
| Create | `include/AI/network/gpu/shaders/elementwise_gl.h` | Elementwise GLSL |
| Create | `include/AI/network/gpu/shaders/tiling_helpers_gl.h` | Tiling辅助着色器 |
| Modify | `include/AI/network/Compatible/gpu_dispatch.h` | 使用新dispatcher |
| Modify | `include/AI/network/Compatible/compatible_gpu_backend.h` | 集成新dispatcher |
| Create | `tests/test_gpu_backward_tiling.cpp` | tiling单元测试 |

---

### Task 1: 重命名gpu_backend → gpu_device_manager

**Covers:** [S1] 架构重命名

**Files:**
- Modify: `include/AI/network/gpu/gpu_backend.h` (全文)
- Modify: `src/AI/network/gpu/gpu_backend.cpp` (如有)

**Interfaces:**
- Consumes: 无（独立重构）
- Produces: `gpu_device_manager` 类、`gpu_tensor` 类

- [ ] **Step 1: 重命名gpu_backend类**

在 `include/AI/network/gpu/gpu_backend.h` 中：

```cpp
// 旧：
class gpu_backend {
public:
    // ...
};

// 新：
class gpu_device_manager {
public:
    // 保持所有接口不变，仅重命名类
};
```

- [ ] **Step 2: 重命名gpu_buffer类**

```cpp
// 旧：
class gpu_buffer {
    // ...
};

// 新：
class gpu_tensor {
    // 保持所有成员和方法不变
};
```

- [ ] **Step 3: 更新gpu_compute_manager**

```cpp
class gpu_compute_manager {
public:
    gpu_device_manager& get_backend() { return m_backend; }
private:
    gpu_device_manager m_backend;  // 类型更新
};
```

- [ ] **Step 4: 添加向后兼容别名**

```cpp
// 文件末尾
using gpu_backend [[deprecated("Use gpu_device_manager")]] = gpu_device_manager;
using gpu_buffer [[deprecated("Use gpu_tensor")]] = gpu_tensor;
```

- [ ] **Step 5: 编译验证**

Run: `cmake --build build --target My_lib`
Expected: 编译成功，可能有deprecated警告

- [ ] **Step 6: Commit**

```bash
git add include/AI/network/gpu/gpu_backend.h
git commit -m "refactor: rename gpu_backend to gpu_device_manager, gpu_buffer to gpu_tensor"
```

---

### Task 2: 创建着色器文件夹 + 重写所有着色器

**Covers:** [S2] 着色器重构

**Files:**
- Create: `include/AI/network/gpu/shaders/` 文件夹
- Create: `include/AI/network/gpu/shaders/conv2d_backward_gl.h` - Conv2d backward GLSL
- Create: `include/AI/network/gpu/shaders/pool_backward_gl.h` - Pool backward GLSL
- Create: `include/AI/network/gpu/shaders/activation_backward_gl.h` - Activation backward GLSL
- Create: `include/AI/network/gpu/shaders/norm_backward_gl.h` - BatchNorm/LayerNorm backward GLSL
- Create: `include/AI/network/gpu/shaders/elementwise_gl.h` - Elementwise add/mul GLSL
- Create: `include/AI/network/gpu/shaders/tiling_helpers_gl.h` - Tiling辅助着色器
- Create: `include/AI/network/gpu/shaders/shader_registry.h` - 着色器注册表

**Interfaces:**
- Consumes: 无（新着色器）
- Produces: 所有backward着色器，统一通过 `shader_registry` 获取

- [ ] **Step 1: 创建着色器文件夹结构**

```bash
mkdir -p include/AI/network/gpu/shaders
```

- [ ] **Step 2: 创建 conv2d_backward_gl.h**

```cpp
// conv2d_backward_gl.h - Conv2d反向传播着色器 (GLSL)
#pragma once

namespace AI::network::gpu::shaders {

inline const char* CONV2D_BACKWARD_GL = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Weights { float data_w[]; };
layout(std430, binding = 2) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 3) buffer GradInput { float grad_in[]; };
layout(std430, binding = 4) buffer GradWeights { float grad_w[]; };
layout(std430, binding = 5) buffer GradBias { float grad_b[]; };

uniform int batch, in_channels, out_channels;
uniform int height, width, kernel_size;
uniform int stride, padding;
uniform int out_height, out_width;
uniform int mode; // 0=grad_input, 1=grad_weights, 2=grad_bias

void main() {
    int x = int(gl_GlobalInvocationID.x);
    int y = int(gl_GlobalInvocationID.y);
    int c = int(gl_GlobalInvocationID.z);

    if (mode == 0) {
        // grad_input
        if (x >= width || y >= height || c >= in_channels) return;
        float sum = 0.0;
        for (int oc = 0; oc < out_channels; oc++) {
            for (int ky = 0; ky < kernel_size; ky++) {
                for (int kx = 0; kx < kernel_size; kx++) {
                    int out_y_pos = (y + padding - ky);
                    int out_x_pos = (x + padding - kx);
                    if (out_y_pos >= 0 && out_y_pos % stride == 0 && 
                        out_x_pos >= 0 && out_x_pos % stride == 0) {
                        int oy = out_y_pos / stride;
                        int ox = out_x_pos / stride;
                        if (oy < out_height && ox < out_width) {
                            int go_idx = ((0 * out_channels + oc) * out_height + oy) * out_width + ox;
                            int w_idx = ((oc * in_channels + c) * kernel_size + ky) * kernel_size + kx;
                            sum += grad_out[go_idx] * data_w[w_idx];
                        }
                    }
                }
            }
        }
        int in_idx = ((0 * in_channels + c) * height + y) * width + x;
        grad_in[in_idx] = sum;
    } else if (mode == 1) {
        // grad_weights
        if (x >= kernel_size || y >= kernel_size || c >= out_channels) return;
        for (int ic = 0; ic < in_channels; ic++) {
            float sum = 0.0;
            for (int oy = 0; oy < out_height; oy++) {
                for (int ox = 0; ox < out_width; ox++) {
                    int in_y = oy * stride + y - padding;
                    int in_x = ox * stride + x - padding;
                    if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                        int in_idx = ((0 * in_channels + ic) * height + in_y) * width + in_x;
                        int go_idx = ((0 * out_channels + c) * out_height + oy) * out_width + ox;
                        sum += data_in[in_idx] * grad_out[go_idx];
                    }
                }
            }
            int w_idx = ((c * in_channels + ic) * kernel_size + y) * kernel_size + x;
            grad_w[w_idx] = sum;
        }
    } else if (mode == 2) {
        // grad_bias
        if (x >= out_channels) return;
        float sum = 0.0;
        for (int oy = 0; oy < out_height; oy++) {
            for (int ox = 0; ox < out_width; ox++) {
                int go_idx = ((0 * out_channels + x) * out_height + oy) * out_width + ox;
                sum += grad_out[go_idx];
            }
        }
        grad_b[x] = sum;
    }
}
)";

} // namespace AI::network::gpu::shaders
```

- [ ] **Step 3: 创建 pool_backward_gl.h**

```cpp
// pool_backward_gl.h - Pool反向传播着色器 (GLSL)
#pragma once

namespace AI::network::gpu::shaders {

inline const char* MAXPOOL_BACKWARD_GL = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 2) buffer GradInput { float grad_in[]; };

uniform int channels, height, width;
uniform int pool_size, stride;
uniform int out_height, out_width;
uniform int grad_in_size;

void main() {
    int out_x = int(gl_GlobalInvocationID.x);
    int out_y = int(gl_GlobalInvocationID.y);
    int c = int(gl_GlobalInvocationID.z);

    if (out_x >= out_width || out_y >= out_height || c >= channels) return;

    float max_val = -1e38;
    int max_idx = -1;

    for (int py = 0; py < pool_size; py++) {
        for (int px = 0; px < pool_size; px++) {
            int in_y = out_y * stride + py;
            int in_x = out_x * stride + px;
            if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                int in_idx = (c * height + in_y) * width + in_x;
                if (data_in[in_idx] > max_val) {
                    max_val = data_in[in_idx];
                    max_idx = in_idx;
                }
            }
        }
    }

    int go_idx = (c * out_height + out_y) * out_width + out_x;
    if (max_idx >= 0 && max_idx < grad_in_size) {
        grad_in[max_idx] += grad_out[go_idx];
    }
}
)";

inline const char* AVGPOOL_BACKWARD_GL = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 1) buffer GradInput { float grad_in[]; };

uniform int channels, height, width;
uniform int pool_size, stride;
uniform int out_height, out_width;
uniform int grad_in_size;

void main() {
    int out_x = int(gl_GlobalInvocationID.x);
    int out_y = int(gl_GlobalInvocationID.y);
    int c = int(gl_GlobalInvocationID.z);

    if (out_x >= out_width || out_y >= out_height || c >= channels) return;

    int count = 0;
    for (int py = 0; py < pool_size; py++) {
        for (int px = 0; px < pool_size; px++) {
            int in_y = out_y * stride + py;
            int in_x = out_x * stride + px;
            if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                count++;
            }
        }
    }

    if (count == 0) return;

    float grad_val = grad_out[(c * out_height + out_y) * out_width + out_x] / float(count);

    for (int py = 0; py < pool_size; py++) {
        for (int px = 0; px < pool_size; px++) {
            int in_y = out_y * stride + py;
            int in_x = out_x * stride + px;
            if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                int in_idx = (c * height + in_y) * width + in_x;
                if (in_idx >= 0 && in_idx < grad_in_size) {
                    grad_in[in_idx] += grad_val;
                }
            }
        }
    }
}
)";

} // namespace AI::network::gpu::shaders
```

- [ ] **Step 4: 创建 activation_backward_gl.h**

```cpp
// activation_backward_gl.h - Activation反向传播着色器 (GLSL)
#pragma once

namespace AI::network::gpu::shaders {

inline const char* ACTIVATION_BACKWARD_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 2) buffer GradInput { float grad_in[]; };

uniform int element_count;
uniform int act_type;
uniform float alpha;

float relu_grad(float x, float g) { return (x > 0.0) ? g : 0.0; }
float leaky_relu_grad(float x, float g) { return (x > 0.0) ? g : (alpha * g); }
float sigmoid_grad(float x, float g) { float s = 1.0 / (1.0 + exp(-x)); return s * (1.0 - s) * g; }
float tanh_grad(float x, float g) { float t = tanh(x); return (1.0 - t * t) * g; }
float silu_grad(float x, float g) { float s = 1.0 / (1.0 + exp(-x)); return g * (s + x * s * (1.0 - s)); }
float elu_grad(float x, float g) { return (x > 0.0) ? g : (exp(x) * g); }
float softplus_grad(float x, float g) { float s = 1.0 / (1.0 + exp(-x)); return g * s; }

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= uint(element_count)) return;

    float x = data_in[idx];
    float g = grad_out[idx];
    float grad = g;

    if (act_type == 0) grad = relu_grad(x, g);
    else if (act_type == 3) grad = leaky_relu_grad(x, g);
    else if (act_type == 6) grad = sigmoid_grad(x, g);
    else if (act_type == 2) grad = tanh_grad(x, g);
    else if (act_type == 7) grad = silu_grad(x, g);
    else if (act_type == 10) grad = elu_grad(x, g);
    else if (act_type == 11) grad = softplus_grad(x, g);

    grad_in[idx] = grad;
}
)";

} // namespace AI::network::gpu::shaders
```

- [ ] **Step 5: 创建 norm_backward_gl.h**

```cpp
// norm_backward_gl.h - BatchNorm/LayerNorm反向传播着色器 (GLSL)
#pragma once

namespace AI::network::gpu::shaders {

inline const char* BATCHNORM_BACKWARD_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 2) buffer Gamma { float gamma[]; };
layout(std430, binding = 3) buffer Mean { float mean[]; };
layout(std430, binding = 4) buffer Variance { float variance[]; };
layout(std430, binding = 5) buffer GradInput { float grad_in[]; };
layout(std430, binding = 6) buffer GradGamma { float grad_gamma[]; };
layout(std430, binding = 7) buffer GradBeta { float grad_beta[]; };

uniform int num_features;
uniform int element_count;
uniform float epsilon;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= uint(num_features)) return;

    int f = int(idx);
    int batch_elem = element_count / num_features;

    float m = mean[f];
    float v = variance[f];
    float g = gamma[f];

    float dg = 0.0;
    float db = 0.0;
    for (int i = 0; i < batch_elem; i++) {
        int iidx = i * num_features + f;
        float x_norm = (data_in[iidx] - m) / sqrt(v + epsilon);
        dg += grad_out[iidx] * x_norm;
        db += grad_out[iidx];
    }
    grad_gamma[f] = dg;
    grad_beta[f] = db;

    float sum_grad = 0.0;
    float sum_grad_xhat = 0.0;
    for (int i = 0; i < batch_elem; i++) {
        int iidx = i * num_features + f;
        sum_grad += grad_out[iidx];
        sum_grad_xhat += grad_out[iidx] * (data_in[iidx] - m);
    }

    float inv_std = 1.0 / sqrt(v + epsilon);
    for (int i = 0; i < batch_elem; i++) {
        int iidx = i * num_features + f;
        float x_hat = (data_in[iidx] - m) * inv_std;
        grad_in[iidx] = g * inv_std * (grad_out[iidx] - sum_grad / float(batch_elem) - x_hat * sum_grad_xhat / (float(batch_elem) * (v + epsilon)));
    }
}
)";

} // namespace AI::network::gpu::shaders
```

- [ ] **Step 6: 创建 elementwise_gl.h**

```cpp
// elementwise_gl.h - Elementwise运算着色器 (GLSL)
#pragma once

namespace AI::network::gpu::shaders {

inline const char* ELEMENTWISE_ADD_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer InputA { float data_a[]; };
layout(std430, binding = 1) buffer InputB { float data_b[]; };
layout(std430, binding = 2) buffer Output { float data_out[]; };

uniform int element_count;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(element_count)) {
        data_out[idx] = data_a[idx] + data_b[idx];
    }
}
)";

inline const char* ELEMENTWISE_MUL_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer InputA { float data_a[]; };
layout(std430, binding = 1) buffer InputB { float data_b[]; };
layout(std430, binding = 2) buffer Output { float data_out[]; };

uniform int element_count;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(element_count)) {
        data_out[idx] = data_a[idx] * data_b[idx];
    }
}
)";

} // namespace AI::network::gpu::shaders
```

- [ ] **Step 7: 创建 tiling_helpers_gl.h**

```cpp
// tiling_helpers_gl.h - Tiling辅助着色器 (GLSL)
#pragma once

namespace AI::network::gpu::shaders {

// 按通道切片tensor
inline const char* SPLIT_TENSOR_BY_CHANNELS_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int total_elements;
uniform int channels;
uniform int elements_per_channel;
uniform int start_channel;
uniform int num_channels;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= uint(num_channels * elements_per_channel)) return;
    
    int local_c = int(idx) / elements_per_channel;
    int spatial = int(idx) % elements_per_channel;
    int src_c = start_channel + local_c;
    int src_idx = src_c * elements_per_channel + spatial;
    
    if (src_idx < total_elements) {
        data_out[idx] = data_in[src_idx];
    }
}
)";

// 拼接两个tile
inline const char* CONCAT_TILES_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Tile0 { float tile0[]; };
layout(std430, binding = 1) buffer Tile1 { float tile1[]; };
layout(std430, binding = 2) buffer Output { float data_out[]; };

uniform int tile0_size;
uniform int tile1_size;
uniform int total_output;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= uint(total_output)) return;
    
    if (idx < uint(tile0_size)) {
        data_out[idx] = tile0[idx];
    } else if (idx < uint(tile0_size + tile1_size)) {
        data_out[idx] = tile1[idx - tile0_size];
    }
}
)";

// 复制tensor（用于backward grad_input初始化）
inline const char* COPY_TENSOR_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int element_count;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(element_count)) {
        data_out[idx] = data_in[idx];
    }
}
)";

// 清零tensor
inline const char* FILL_ZERO_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Output { float data_out[]; };

uniform int element_count;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(element_count)) {
        data_out[idx] = 0.0;
    }
}
)";

} // namespace AI::network::gpu::shaders
```

- [ ] **Step 8: 创建 shader_registry.h**

```cpp
// shader_registry.h - 着色器注册表，统一管理所有着色器获取
#pragma once

#include "conv2d_backward_gl.h"
#include "pool_backward_gl.h"
#include "activation_backward_gl.h"
#include "norm_backward_gl.h"
#include "elementwise_gl.h"
#include "tiling_helpers_gl.h"

namespace AI::network::gpu::shaders {

enum class shader_id {
    // Conv2d
    CONV2D_BACKWARD,
    
    // Pool
    MAXPOOL_BACKWARD,
    AVGPOOL_BACKWARD,
    
    // Activation
    ACTIVATION_BACKWARD,
    
    // Norm
    BATCHNORM_BACKWARD,
    
    // Elementwise
    ELEMENTWISE_ADD,
    ELEMENTWISE_MUL,
    
    // Tiling helpers
    SPLIT_TENSOR_BY_CHANNELS,
    CONCAT_TILES,
    COPY_TENSOR,
    FILL_ZERO
};

// 获取着色器源码（当前仅支持GLSL，DX12后续添加）
inline const char* get_shader(shader_id id) {
    switch (id) {
        case shader_id::CONV2D_BACKWARD: return CONV2D_BACKWARD_GL;
        case shader_id::MAXPOOL_BACKWARD: return MAXPOOL_BACKWARD_GL;
        case shader_id::AVGPOOL_BACKWARD: return AVGPOOL_BACKWARD_GL;
        case shader_id::ACTIVATION_BACKWARD: return ACTIVATION_BACKWARD_GL;
        case shader_id::BATCHNORM_BACKWARD: return BATCHNORM_BACKWARD_GL;
        case shader_id::ELEMENTWISE_ADD: return ELEMENTWISE_ADD_GL;
        case shader_id::ELEMENTWISE_MUL: return ELEMENTWISE_MUL_GL;
        case shader_id::SPLIT_TENSOR_BY_CHANNELS: return SPLIT_TENSOR_BY_CHANNELS_GL;
        case shader_id::CONCAT_TILES: return CONCAT_TILES_GL;
        case shader_id::COPY_TENSOR: return COPY_TENSOR_GL;
        case shader_id::FILL_ZERO: return FILL_ZERO_GL;
        default: return nullptr;
    }
}

// 获取着色器源码（字符串版本，便于缓存key）
inline const char* get_shader(const std::string& name) {
    if (name == "conv2d_backward") return CONV2D_BACKWARD_GL;
    if (name == "maxpool_backward") return MAXPOOL_BACKWARD_GL;
    if (name == "avgpool_backward") return AVGPOOL_BACKWARD_GL;
    if (name == "activation_backward") return ACTIVATION_BACKWARD_GL;
    if (name == "batchnorm_backward") return BATCHNORM_BACKWARD_GL;
    if (name == "elementwise_add") return ELEMENTWISE_ADD_GL;
    if (name == "elementwise_mul") return ELEMENTWISE_MUL_GL;
    if (name == "split_tensor") return SPLIT_TENSOR_BY_CHANNELS_GL;
    if (name == "concat_tiles") return CONCAT_TILES_GL;
    if (name == "copy_tensor") return COPY_TENSOR_GL;
    if (name == "fill_zero") return FILL_ZERO_GL;
    return nullptr;
}

} // namespace AI::network::gpu::shaders
```

- [ ] **Step 9: 编译验证**

Run: `cmake --build build --target My_lib`
Expected: 编译成功

- [ ] **Step 10: Commit**

```bash
git add include/AI/network/gpu/shaders/
git commit -m "refactor: rewrite all shaders into separate files under gpu/shaders/"
```

---

### Task 3: 创建gpu_backward_dispatcher核心类

**Covers:** [S3] Backward分块调度器

**Files:**
- Create: `include/AI/network/gpu/gpu_backward_dispatcher.h`

**Interfaces:**
- Consumes: `gpu_device_manager`, `rhi::compute_shader_dispatcher`
- Produces: `gpu_backward_dispatcher` 类

- [ ] **Step 1: 创建头文件框架**

```cpp
// gpu_backward_dispatcher.h
#pragma once

#include "gpu_backend.h"  // gpu_device_manager, gpu_tensor
#include "shaders/shader_registry.h"  // 着色器注册表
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

class gpu_backward_dispatcher {
public:
    // Tiling配置
    static constexpr size_t MAX_ELEMENTS_PER_TILE = 16 * 1024 * 1024; // 16M元素
    
    gpu_backward_dispatcher() = default;
    ~gpu_backward_dispatcher() = default;
    
    // 初始化
    bool initialize(gpu_device_manager& device_mgr);
    bool is_ready() const { return ready_; }
    
    // ========== Conv2d Backward ==========
    result<void> dispatch_conv2d_backward(
        const std::vector<float>& input,
        const std::vector<float>& weights,
        const std::vector<float>& grad_output,
        std::vector<float>& grad_input,
        std::vector<float>& grad_weights,
        std::vector<float>& grad_bias,
        int batch, int in_channels, int out_channels,
        int height, int width, int kernel_size, int stride, int padding,
        int out_height, int out_width
    );
    
    // ========== Pool Backward ==========
    result<void> dispatch_maxpool_backward(
        const std::vector<float>& input,
        const std::vector<float>& grad_output,
        std::vector<float>& grad_input,
        int channels, int height, int width,
        int pool_size, int stride, int out_height, int out_width
    );
    
    result<void> dispatch_avgpool_backward(
        const std::vector<float>& grad_output,
        std::vector<float>& grad_input,
        int channels, int height, int width,
        int pool_size, int stride, int out_height, int out_width
    );
    
    // ========== Activation Backward ==========
    result<void> dispatch_activation_backward(
        const std::vector<float>& input,
        const std::vector<float>& grad_output,
        std::vector<float>& grad_input,
        int element_count, int act_type, float alpha = 0.01f
    );
    
    // ========== Norm Backward ==========
    result<void> dispatch_batchnorm_backward(
        const std::vector<float>& input,
        const std::vector<float>& grad_output,
        const std::vector<float>& gamma,
        const std::vector<float>& mean,
        const std::vector<float>& variance,
        std::vector<float>& grad_input,
        std::vector<float>& grad_gamma,
        std::vector<float>& grad_beta,
        int num_features, int element_count
    );
    
    result<void> dispatch_layernorm_backward(
        const std::vector<float>& input,
        const std::vector<float>& grad_output,
        const std::vector<float>& gamma,
        const std::vector<float>& mean,
        const std::vector<float>& variance,
        std::vector<float>& grad_input,
        std::vector<float>& grad_gamma,
        std::vector<float>& grad_beta,
        int normalized_shape, int element_count
    );
    
    // ========== Elementwise Backward ==========
    result<void> dispatch_elementwise_add_backward(
        const std::vector<float>& grad_output,
        std::vector<float>& grad_a,
        std::vector<float>& grad_b,
        size_t element_count
    );
    
    // 统计信息
    struct stats {
        size_t total_dispatches = 0;
        size_t total_tiles = 0;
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
    
    // 内部辅助
    result<void> execute_compute_shader(
        const rhi::compute_shader_config& config,
        const std::vector<rhi::descriptor_binding>& bindings,
        const std::vector<gpu_tensor*>& buffers,
        const rhi::compute_dispatch_dims& dims
    );
    
    // 上传缓冲区
    result<gpu_tensor> create_and_upload(const std::vector<float>& data);
};

} // namespace gpu
} // namespace network
} // namespace AI
```

- [ ] **Step 2: 实现initialize方法**

```cpp
inline bool gpu_backward_dispatcher::initialize(gpu_device_manager& device_mgr) {
    device_mgr_ = &device_mgr;
    rhi_device_ = device_mgr.get_device();
    backend_type_ = device_mgr.get_backend_type();
    
    if (!rhi_device_ || backend_type_ == gpu_backend_type::none) {
        print(MES::_war, "<GPU_Backward_Dispatcher> 设备不可用");
        return false;
    }
    
    dispatcher_ = std::make_unique<rhi::compute_shader_dispatcher>();
    if (!dispatcher_->initialize(device_mgr.get_device_shared())) {
        print(MES::_war, "<GPU_Backward_Dispatcher> dispatcher初始化失败");
        dispatcher_.reset();
        return false;
    }
    
    ready_ = true;
    print(MES::_inf, "<GPU_Backward_Dispatcher> 初始化成功, backend={}", static_cast<int>(backend_type_));
    return true;
}
```

- [ ] **Step 3: 实现辅助方法**

```cpp
inline result<gpu_tensor> gpu_backward_dispatcher::create_and_upload(
    const std::vector<float>& data) {
    gpu_tensor buf = device_mgr_->create_buffer(data.size());
    buf.host_data = data;
    if (auto r = device_mgr_->upload_to_gpu(buf); !r.ok()) {
        return r.error();
    }
    return buf;
}

inline result<void> gpu_backward_dispatcher::execute_compute_shader(
    const rhi::compute_shader_config& config,
    const std::vector<rhi::descriptor_binding>& bindings,
    const std::vector<gpu_tensor*>& buffers,
    const rhi::compute_dispatch_dims& dims) {
    
    // 转换为rhi::buffer指针数组
    std::vector<rhi::buffer*> rhi_buffers;
    for (auto* buf : buffers) {
        rhi_buffers.push_back(buf->buffer.get());
    }
    
    return dispatcher_->dispatch(config, bindings, rhi_buffers, dims);
}
```

- [ ] **Step 4: 编译验证**

Run: `cmake --build build --target My_lib`
Expected: 编译成功（方法体待后续task实现）

- [ ] **Step 5: Commit**

```bash
git add include/AI/network/gpu/gpu_backward_dispatcher.h
git commit -m "feat: create gpu_backward_dispatcher with tiling support"
```

---

### Task 4: 实现Conv2d Backward分块调度

**Covers:** [S3.1] Conv2d backward tiling

**Files:**
- Modify: `include/AI/network/gpu/gpu_backward_dispatcher.h` (追加实现)

**Interfaces:**
- Consumes: `dispatch_conv2d_backward` 接口声明
- Produces: 完整的Conv2d backward tiling实现

- [ ] **Step 1: 实现Conv2d backward分块逻辑**

在 `gpu_backward_dispatcher.h` 中实现 `dispatch_conv2d_backward`：

```cpp
inline result<void> gpu_backward_dispatcher::dispatch_conv2d_backward(
    const std::vector<float>& input,
    const std::vector<float>& weights,
    const std::vector<float>& grad_output,
    std::vector<float>& grad_input,
    std::vector<float>& grad_weights,
    std::vector<float>& grad_bias,
    int batch, int in_channels, int out_channels,
    int height, int width, int kernel_size, int stride, int padding,
    int out_height, int out_width) {
    
    auto start = std::chrono::high_resolution_clock::now();
    
    // 1. 上传共享数据
    auto input_buf = create_and_upload(input);
    if (!input_buf.ok()) return input_buf.error();
    
    auto weights_buf = create_and_upload(weights);
    if (!weights_buf.ok()) return weights_buf.error();
    
    auto grad_out_buf = create_and_upload(grad_output);
    if (!grad_out_buf.ok()) return grad_out_buf.error();
    
    // 2. 分配输出缓冲区
    gpu_tensor grad_in_buf = device_mgr_->create_buffer(grad_input.size());
    gpu_tensor grad_w_buf = device_mgr_->create_buffer(grad_weights.size());
    gpu_tensor grad_b_buf = device_mgr_->create_buffer(grad_bias.size());
    
    // 3. 获取着色器
    const char* shader_code = shaders::get_shader(shaders::shader_id::CONV2D_BACKWARD);
    
    // 4. grad_input (mode=0) - 按输入通道分片
    {
        int total_elements = width * height * in_channels;
        int tile_size = std::min(
            static_cast<int>(MAX_ELEMENTS_PER_TILE),
            total_elements
        );
        int num_tiles = (total_elements + tile_size - 1) / tile_size;
        
        print(MES::_log, "<GPU_Backward_Dispatcher> conv2d grad_input tiling: {} tiles", num_tiles);
        
        for (int tile = 0; tile < num_tiles; tile++) {
            int tile_elements = std::min(tile_size, total_elements - tile * tile_size);
            // ... 实现分块dispatch逻辑
        }
    }
    
    // 5. grad_weights (mode=1) - 按输出通道分片
    // ... 类似分块逻辑
    
    // 6. grad_bias (mode=2) - 一次完成（out_channels通常较小）
    // ... 直接dispatch
    
    auto end = std::chrono::high_resolution_clock::now();
    float elapsed = std::chrono::duration<float, std::milli>(end - start).count();
    stats_.total_gpu_time_ms += elapsed;
    stats_.total_dispatches++;
    stats_.total_tiles += num_tiles;
    
    return result<void>::success();
}
```

- [ ] **Step 2: 实现grad_input分块dispatch**

```cpp
// 在grad_input分块循环内
{
    // 计算本tile的通道范围
    int channels_per_tile = tile_size / (width * height);
    int start_ch = tile * channels_per_tile;
    int end_ch = std::min(start_ch + channels_per_tile, in_channels);
    int actual_channels = end_ch - start_ch;
    
    // 配置dispatch
    rhi::compute_shader_config config;
    config.shader_source = shader_code;
    config.entry_point = "main";
    config.local_size_x = 16;
    config.local_size_y = 16;
    config.name = "conv2d_backward_input_tile" + std::to_string(tile);
    config.push_constants = {
        static_cast<uint32_t>(batch),
        static_cast<uint32_t>(in_channels),
        static_cast<uint32_t>(out_channels),
        static_cast<uint32_t>(height),
        static_cast<uint32_t>(width),
        static_cast<uint32_t>(kernel_size),
        static_cast<uint32_t>(stride),
        static_cast<uint32_t>(padding),
        static_cast<uint32_t>(out_height),
        static_cast<uint32_t>(out_width),
        0u  // mode = grad_input
    };
    
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {4, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {5, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    
    auto ok = execute_compute_shader(config, bindings,
        {&input_buf.value(), &weights_buf.value(), &grad_out_buf.value(),
         &grad_in_buf, &grad_w_buf, &grad_b_buf},
        rhi::compute_dispatch_dims::from_global(
            static_cast<uint32_t>(width), config.local_size_x,
            static_cast<uint32_t>(height), config.local_size_y,
            static_cast<uint32_t>(actual_channels), 1));
    
    if (!ok.ok()) {
        print(MES::_war, "<GPU_Backward_Dispatcher> conv2d grad_input tile dispatch失败: {}", ok.error_string());
        stats_.cpu_fallbacks++;
        // 回退到CPU计算本tile
        // ... CPU fallback实现
    }
}
```

- [ ] **Step 3: 编译验证**

Run: `cmake --build build --target My_lib`
Expected: 编译成功

- [ ] **Step 4: Commit**

```bash
git add include/AI/network/gpu/gpu_backward_dispatcher.h
git commit -m "feat: implement conv2d backward tiling dispatch"
```

---

### Task 5: 实现Pool/Activation/Norm Backward分块调度

**Covers:** [S3.2-S3.4] Pool, Activation, Norm backward tiling

**Files:**
- Modify: `include/AI/network/gpu/gpu_backward_dispatcher.h` (追加实现)

**Interfaces:**
- Consumes: 各backward方法声明
- Produces: 完整的Pool/Activation/Norm backward实现

- [ ] **Step 1: 实现MaxPool backward**

```cpp
inline result<void> gpu_backward_dispatcher::dispatch_maxpool_backward(
    const std::vector<float>& input,
    const std::vector<float>& grad_output,
    std::vector<float>& grad_input,
    int channels, int height, int width,
    int pool_size, int stride, int out_height, int out_width) {
    
    auto start = std::chrono::high_resolution_clock::now();
    
    // 上传数据
    auto input_buf = create_and_upload(input);
    if (!input_buf.ok()) return input_buf.error();
    
    auto grad_out_buf = create_and_upload(grad_output);
    if (!grad_out_buf.ok()) return grad_out_buf.error();
    
    // 分配grad_input并清零
    gpu_tensor grad_in_buf = device_mgr_->create_buffer(grad_input.size());
    std::fill(grad_in_buf.host_data.begin(), grad_in_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(grad_in_buf); !r.ok()) return r;
    
    // 获取着色器
    const char* shader_code = shaders::get_shader(shaders::shader_id::MAXPOOL_BACKWARD);
    
    // 计算分块
    int total_elements = channels * out_height * out_width;
    int tile_size = std::min(static_cast<int>(MAX_ELEMENTS_PER_TILE), total_elements);
    int num_tiles = (total_elements + tile_size - 1) / tile_size;
    
    print(MES::_log, "<GPU_Backward_Dispatcher> maxpool tiling: {} tiles", num_tiles);
    
    for (int tile = 0; tile < num_tiles; tile++) {
        int tile_elements = std::min(tile_size, total_elements - tile * tile_size);
        
        rhi::compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 16;
        config.local_size_y = 16;
        config.name = "maxpool_backward_tile" + std::to_string(tile);
        config.push_constants = {
            static_cast<uint32_t>(channels),
            static_cast<uint32_t>(height),
            static_cast<uint32_t>(width),
            static_cast<uint32_t>(pool_size),
            static_cast<uint32_t>(stride),
            static_cast<uint32_t>(out_height),
            static_cast<uint32_t>(out_width),
            static_cast<uint32_t>(grad_input.size())
        };
        
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        
        auto ok = execute_compute_shader(config, bindings,
            {&input_buf.value(), &grad_out_buf.value(), &grad_in_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(out_width), config.local_size_x,
                static_cast<uint32_t>(out_height), config.local_size_y,
                static_cast<uint32_t>(channels), 1));
        
        if (!ok.ok()) {
            print(MES::_war, "<GPU_Backward_Dispatcher> maxpool tile dispatch失败，回退CPU");
            stats_.cpu_fallbacks++;
            // CPU fallback
            break;
        }
    }
    
    // 下载结果
    if (auto r = device_mgr_->download_from_gpu(grad_in_buf); !r.ok()) return r;
    grad_input = grad_in_buf.host_data;
    
    auto end = std::chrono::high_resolution_clock::now();
    float elapsed = std::chrono::duration<float, std::milli>(end - start).count();
    stats_.total_gpu_time_ms += elapsed;
    
    return result<void>::success();
}
```

- [ ] **Step 2: 实现AvgPool backward**

类似MaxPool，但使用 `shaders::get_shader(shaders::shader_id::AVGPOOL_BACKWARD)`.

- [ ] **Step 3: 实现Activation backward**

```cpp
inline result<void> gpu_backward_dispatcher::dispatch_activation_backward(
    const std::vector<float>& input,
    const std::vector<float>& grad_output,
    std::vector<float>& grad_input,
    int element_count, int act_type, float alpha) {
    
    // Activation backward是element-wise操作，直接分块
    int tile_size = std::min(static_cast<int>(MAX_ELEMENTS_PER_TILE), element_count);
    int num_tiles = (element_count + tile_size - 1) / tile_size;
    
    // 上传输入和梯度
    auto input_buf = create_and_upload(input);
    auto grad_out_buf = create_and_upload(grad_output);
    gpu_tensor grad_in_buf = device_mgr_->create_buffer(element_count);
    
    const char* shader_code = shaders::get_shader(shaders::shader_id::ACTIVATION_BACKWARD);
    
    for (int tile = 0; tile < num_tiles; tile++) {
        int offset = tile * tile_size;
        int current_tile = std::min(tile_size, element_count - offset);
        
        rhi::compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 256;
        config.name = "activation_backward_tile" + std::to_string(tile);
        config.push_constants = {
            static_cast<uint32_t>(current_tile),
            static_cast<uint32_t>(act_type),
            *reinterpret_cast<const uint32_t*>(&alpha),
            0u
        };
        
        // ... dispatch逻辑
        
        // 注意：activation backward需要偏移输入/输出指针
        // 或者使用SSBO偏移（更高效）
    }
    
    // 下载结果
    if (auto r = device_mgr_->download_from_gpu(grad_in_buf); !r.ok()) return r;
    grad_input = grad_in_buf.host_data;
    
    return result<void>::success();
}
```

- [ ] **Step 4: 实现BatchNorm/LayerNorm backward**

Norm backward按特征数分块，每个feature独立计算。

- [ ] **Step 5: 实现Elementwise Add backward**

```cpp
inline result<void> gpu_backward_dispatcher::dispatch_elementwise_add_backward(
    const std::vector<float>& grad_output,
    std::vector<float>& grad_a,
    std::vector<float>& grad_b,
    size_t element_count) {
    
    // Elementwise add的backward就是复制梯度到两个输入
    // grad_a = grad_output, grad_b = grad_output
    
    auto grad_out_buf = create_and_upload(grad_output);
    gpu_tensor grad_a_buf = device_mgr_->create_buffer(element_count);
    gpu_tensor grad_b_buf = device_mgr_->create_buffer(element_count);
    
    // 使用elementwise_add_shader，input=grad_output, output=grad_a
    // 然后复制到grad_b
    
    // ... 实现
}
```

- [ ] **Step 6: 编译验证**

Run: `cmake --build build --target My_lib`
Expected: 编译成功

- [ ] **Step 7: Commit**

```bash
git add include/AI/network/gpu/gpu_backward_dispatcher.h
git commit -m "feat: implement pool/activation/norm backward tiling"
```

---

### Task 6: 修改compatible_gpu_backend集成新dispatcher

**Covers:** [S4] 集成层修改

**Files:**
- Modify: `include/AI/network/Compatible/compatible_gpu_backend.h`

**Interfaces:**
- Consumes: `gpu_backward_dispatcher`
- Produces: 更新后的backward方法使用新dispatcher

- [ ] **Step 1: 添加新dispatcher成员**

```cpp
class compatible_gpu_manager {
private:
    // 旧的（保留用于forward）
    std::unique_ptr<gpu::gpu_dispatcher> m_dispatcher;
    
    // 新的（用于backward）
    gpu::gpu_backward_dispatcher m_backward_dispatcher;
};
```

- [ ] **Step 2: 修改initialize方法**

```cpp
result<void> initialize(...) {
    // ... 现有初始化逻辑
    
    // 初始化backward dispatcher
    if (m_gpu_available) {
        if (m_backward_dispatcher.initialize(m_gpu_backend)) {
            print(MES::_inf, "<Compatible_GPU> backward GPU加速已启用");
        } else {
            print(MES::_war, "<Compatible_GPU> backward GPU加速初始化失败，使用CPU");
        }
    }
    
    return result<void>::success();
}
```

- [ ] **Step 3: 修改backward方法使用新dispatcher**

```cpp
result<void> run_conv2d_backward(...) {
    std::lock_guard<std::recursive_mutex> lock(mtx_);
    m_stats.total_ops++;
    
    auto start = std::chrono::high_resolution_clock::now();
    
    bool use_gpu = m_gpu_available && m_backward_dispatcher.is_ready();
    bool success = false;
    
    if (use_gpu) {
        auto r = m_backward_dispatcher.dispatch_conv2d_backward(
            input, weights, grad_output,
            grad_input, grad_weights, grad_bias,
            batch, in_channels, out_channels, height, width,
            kernel_size, stride, padding, out_height, out_width);
        success = r.ok();
        if (!success) {
            print(MES::_war, "<Compatible_GPU> Conv2d backward GPU失败: {}", r.error_string());
        }
    }
    
    if (!success) {
        // CPU回退
        m_stats.cpu_fallbacks++;
        cpu_conv2d_backward(...);
    } else {
        m_stats.gpu_ops++;
    }
    
    // ... 计时逻辑
}
```

- [ ] **Step 4: 为其他backward方法做类似修改**

- `run_maxpool_backward` → 使用 `m_backward_dispatcher.dispatch_maxpool_backward`
- `run_avgpool_backward` → 使用 `m_backward_dispatcher.dispatch_avgpool_backward`
- `run_activation_backward` → 使用 `m_backward_dispatcher.dispatch_activation_backward`
- 添加 `run_batchnorm_backward`, `run_layernorm_backward`, `run_elementwise_add_backward`

- [ ] **Step 5: 编译验证**

Run: `cmake --build build --target My_lib`
Expected: 编译成功

- [ ] **Step 6: Commit**

```bash
git add include/AI/network/Compatible/compatible_gpu_backend.h
git commit -m "feat: integrate gpu_backward_dispatcher into compatible layer"
```

---

### Task 7: 单元测试

**Covers:** [S5] 测试验证

**Files:**
- Create: `tests/test_gpu_backward_tiling.cpp`

**Interfaces:**
- Consumes: `gpu_backward_dispatcher`, `compatible_gpu_manager`
- Produces: 测试通过

- [ ] **Step 1: 创建测试文件**

```cpp
// test_gpu_backward_tiling.cpp
#include "debug/test.hpp"
#include "AI/network/gpu/gpu_backward_dispatcher.h"
#include "AI/network/Compatible/compatible_gpu_backend.h"
#include <vector>
#include <cmath>

using namespace AI::network;

TEST(GPU_Backward_Tiling, Conv2d_backward_basic) {
    // 1. 初始化
    gpu::gpu_device_manager device_mgr;
    auto init_result = device_mgr.initialize(gpu::gpu_backend_type::opengl);
    if (!init_result.ok()) {
        print(MES::_war, "<GPU_Backward_Test> GPU不可用，跳过测试");
        return;
    }
    
    gpu::gpu_backward_dispatcher dispatcher;
    ASSERT_TRUE(dispatcher.initialize(device_mgr));
    
    // 2. 测试数据
    int batch = 1, in_ch = 3, out_ch = 16;
    int h = 32, w = 32, k = 3, s = 1, p = 1;
    int out_h = h, out_w = w;
    
    std::vector<float> input(batch * in_ch * h * w, 1.0f);
    std::vector<float> weights(out_ch * in_ch * k * k, 0.1f);
    std::vector<float> grad_output(batch * out_ch * out_h * out_w, 1.0f);
    
    std::vector<float> grad_input(input.size(), 0.0f);
    std::vector<float> grad_weights(weights.size(), 0.0f);
    std::vector<float> grad_bias(out_ch, 0.0f);
    
    // 3. 执行backward
    auto result = dispatcher.dispatch_conv2d_backward(
        input, weights, grad_output,
        grad_input, grad_weights, grad_bias,
        batch, in_ch, out_ch, h, w, k, s, p, out_h, out_w);
    
    ASSERT_TRUE(result.ok());
    
    // 4. 验证结果非零
    float grad_input_sum = 0.0f;
    for (auto v : grad_input) grad_input_sum += std::abs(v);
    EXPECT_GT(grad_input_sum, 0.0f);
    
    float grad_weights_sum = 0.0f;
    for (auto v : grad_weights) grad_weights_sum += std::abs(v);
    EXPECT_GT(grad_weights_sum, 0.0f);
    
    // 5. 打印统计
    auto& stats = dispatcher.get_stats();
    print(MES::_inf, "<GPU_Backward_Test> Conv2d backward tiling统计:");
    print(MES::_inf, "<GPU_Backward_Test>   dispatches: {}", stats.total_dispatches);
    print(MES::_inf, "<GPU_Backward_Test>   tiles: {}", stats.total_tiles);
    print(MES::_inf, "<GPU_Backward_Test>   gpu_time: {:.2f} ms", stats.total_gpu_time_ms);
}

TEST(GPU_Backward_Tiling, MaxPool_backward_basic) {
    gpu::gpu_device_manager device_mgr;
    if (!device_mgr.initialize(gpu::gpu_backend_type::opengl).ok()) return;
    
    gpu::gpu_backward_dispatcher dispatcher;
    if (!dispatcher.initialize(device_mgr)) return;
    
    int channels = 16, h = 64, w = 64;
    int pool_size = 2, stride = 2;
    int out_h = h / stride, out_w = w / stride;
    
    std::vector<float> input(channels * h * w, 1.0f);
    std::vector<float> grad_output(channels * out_h * out_w, 1.0f);
    std::vector<float> grad_input(input.size(), 0.0f);
    
    auto result = dispatcher.dispatch_maxpool_backward(
        input, grad_output, grad_input,
        channels, h, w, pool_size, stride, out_h, out_w);
    
    ASSERT_TRUE(result.ok());
    
    float sum = 0.0f;
    for (auto v : grad_input) sum += std::abs(v);
    EXPECT_GT(sum, 0.0f);
}

TEST(GPU_Backward_Tiling, Activation_backward_basic) {
    gpu::gpu_device_manager device_mgr;
    if (!device_mgr.initialize(gpu::gpu_backend_type::opengl).ok()) return;
    
    gpu::gpu_backward_dispatcher dispatcher;
    if (!dispatcher.initialize(device_mgr)) return;
    
    int element_count = 1024 * 1024; // 1M元素
    std::vector<float> input(element_count, 1.0f);
    std::vector<float> grad_output(element_count, 1.0f);
    std::vector<float> grad_input(element_count, 0.0f);
    
    auto result = dispatcher.dispatch_activation_backward(
        input, grad_output, grad_input, element_count, 0, 0.01f); // ReLU
    
    ASSERT_TRUE(result.ok());
    
    float sum = 0.0f;
    for (auto v : grad_input) sum += std::abs(v);
    EXPECT_GT(sum, 0.0f);
}

TEST(GPU_Backward_Tiling, Large_image_no_TDR) {
    // 测试大图像不会触发TDR
    gpu::gpu_device_manager device_mgr;
    if (!device_mgr.initialize(gpu::gpu_backend_type::opengl).ok()) return;
    
    gpu::gpu_backward_dispatcher dispatcher;
    if (!dispatcher.initialize(device_mgr)) return;
    
    // 1920x1080, 3通道
    int channels = 3, h = 1080, w = 1920;
    int pool_size = 2, stride = 2;
    int out_h = h / stride, out_w = w / stride;
    
    std::vector<float> input(channels * h * w);
    std::vector<float> grad_output(channels * out_h * out_w, 1.0f);
    std::vector<float> grad_input(input.size(), 0.0f);
    
    // 填充随机值
    for (auto& v : input) v = static_cast<float>(rand()) / RAND_MAX;
    
    auto result = dispatcher.dispatch_maxpool_backward(
        input, grad_output, grad_input,
        channels, h, w, pool_size, stride, out_h, out_w);
    
    // 应该成功，不应超时
    ASSERT_TRUE(result.ok());
    
    auto& stats = dispatcher.get_stats();
    print(MES::_inf, "<GPU_Backward_Test> 大图像测试统计:");
    print(MES::_inf, "<GPU_Backward_Test>   tiles: {}", stats.total_tiles);
    print(MES::_inf, "<GPU_Backward_Test>   gpu_time: {:.2f} ms", stats.total_gpu_time_ms);
}

int main() {
    return debug::test::run_all();
}
```

- [ ] **Step 2: 添加测试到CMake**

在 `tests/CMakeLists.txt` 中添加：
```cmake
add_executable(test_gpu_backward_tiling test_gpu_backward_tiling.cpp)
target_link_libraries(test_gpu_backward_tiling PRIVATE My_lib)
```

- [ ] **Step 3: 运行测试**

Run: `cmake --build build && ./build/tests/test_gpu_backward_tiling`
Expected: 所有测试PASS

- [ ] **Step 4: Commit**

```bash
git add tests/test_gpu_backward_tiling.cpp tests/CMakeLists.txt
git commit -m "test: add GPU backward tiling unit tests"
```

---

### Task 8: 文档更新

**Covers:** [S6] 文档

**Files:**
- Modify: `CHANGELOG.md`
- Modify: `CONTEXT.md`

- [ ] **Step 1: 更新CHANGELOG**

```markdown
## [2026-08-11] - RHI-GL AI网络Backward GPU加速重构

### 🚀 新功能
- **gpu_backward_dispatcher**：新建backward分块调度器，支持所有backward操作GPU加速
- **TDR防护**：通用元素数阈值分块策略（16M元素/块），防止大图计算超时
- **向后兼容**：gpu_backend重命名为gpu_device_manager，保留deprecated别名

### 🐛 Bug 修复
- **TDR大图挂死**：大图backward计算通过tiling分块避免Windows TDR重置GPU

### 🔧 代码改进
- **RHI直连路径**：backward dispatcher直接使用RHI设备和compute_shader_dispatcher
- **CPU自动回退**：GPU失败时自动回退CPU并打印MES::_war级日志
- **统一分块策略**：conv/pool/activation/norm/elementwise均使用相同tiling框架
```

- [ ] **Step 2: 更新CONTEXT.md**

更新里程碑表和已知问题部分。

- [ ] **Step 3: Commit**

```bash
git add CHANGELOG.md CONTEXT.md
git commit -m "docs: update CHANGELOG and CONTEXT for backward GPU acceleration"
```

---

## 执行方式

此计划包含8个Task，建议使用 **Subagent** 方式执行（每个Task独立subagent + 两阶段审查）。

如需执行，请使用：
- `compose:subagent` - 每个Task独立subagent
- 或 `compose:execute` - 内联批量执行
