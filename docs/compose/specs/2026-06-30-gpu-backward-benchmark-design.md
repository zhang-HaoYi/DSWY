# GPU反向传播完整实现 + 性能基准测试

> **日期**: 2026-06-30
> **状态**: 已批准

## [S1] 问题

当前GPU反向传播仅实现2个着色器（matmul_backward, activation_backward仅覆盖ReLU/LeakyReLU/Sigmoid/Tanh），且无C++ dispatch调用。Conv2d、MaxPool、AvgPool、BatchNorm、LayerNorm、Concat、DFL等核心层的backward全部运行在CPU上。性能基准测试仅覆盖dense层前向吞吐量，无CPU vs GPU backward对比。

> **2026-07-07 更新**: 已修复 dispatch 维度错误（MaxPool/AvgPool/Conv2d grad_weights 从 1D→3D）、OpenGL push constants 类型/命名不匹配、NVIDIA atomicAdd(float) 驱动兼容问题。Conv2d backward 正确性测试通过。

## [S2] 方案概述

自底向上5阶段实施：编译修复 → 补齐着色器 → dispatch调用 → 基准测试 → 正确性测试。

## [S3] Phase 1: 编译修复

修复 `compatible_gpu_backend.h` 中 `m_dispatcher` 的头文件依赖链。`gpu_dispatch.h` → `gpu_backend.h` → `rhi/compute_shader.h` 链路中可能有前向声明不完整导致编译失败。

**文件**: `include/AI/network/Compatible/compatible_gpu_backend.h`, `include/AI/network/Compatible/gpu_dispatch.h`

## [S4] Phase 2: 补齐GPU backward着色器

在 `include/AI/network/gpu/compute_shaders.h` 中新增GLSL着色器：

| 着色器 | 核心算法 | 依赖 |
|--------|---------|------|
| `conv2d_backward_shader` | im2col梯度回传 + 卷积核梯度 | matmul_backward |
| `maxpool_backward_shader` | argmax索引回传 | pool_shaders |
| `avgpool_backward_shader` | 等分梯度到窗口 | pool_shaders |
| `batchnorm_backward_shader` | γ/β梯度 + 输入梯度 | norm_shaders |
| `layer_norm_backward_shader` | 逐样本归一化反向 | norm_shaders |
| `concat_backward_shader` | 通道维度梯度切分 | concat |
| `dfl_decode_backward_shader` | softmax梯度 + 索引回传 | DFL |
| 补充activation: silu/swish/mish/elu/softplus | 各自导数公式 | activation_backward |

## [S5] Phase 3: C++ dispatch调用

在 `gpu_dispatch.h` / `compatible_gpu_backend.h` 中添加dispatch方法，每个方法包含：
1. 输入/输出buffer准备
2. uniform参数上传（kernel_size, stride, padding, channels等）
3. shader dispatch
4. 梯度buffer回读

## [S6] Phase 4: 性能基准测试

扩展 `bench_mode.h`，新增 `--mode gpu-backward`：
- Dense/Conv2d/Pool/Norm 全层 CPU vs GPU forward + backward 吞吐量
- 输出对比表格（ms/op）

## [S7] Phase 5: 正确性测试

为每个backward着色器编写测试：GPU结果 vs CPU结果对比，误差阈值1e-5。

## [S8] 交付标准

1. 所有着色器编译通过（GLSL）
2. dispatch调用零错误
3. 基准测试输出完整对比表格
4. 正确性测试全部通过
