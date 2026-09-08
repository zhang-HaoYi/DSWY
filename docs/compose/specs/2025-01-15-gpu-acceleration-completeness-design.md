# AI 神经网络 GPU 加速完备性方案

## [S1] 问题陈述

`AI/neural_network` 模块共 13 种算子，GPU 加速覆盖存在以下缺口：

| 缺口 | 影响 |
|------|------|
| GL batch 录制报 `GL_INVALID_OPERATION` 崩溃 | 训练完全无法使用 GPU |
| 训练 backward GPU 路径未贯通 | 即使 forward 走 GPU，backward 仍回退 CPU |
| BatchNorm 推理态 GPU 核缺失（第460-467行） | 推理时 BN 始终走 CPU，打断 GPU 链路 |
| Pooling 仅支持 2x2/stride=2，无 backward GPU | 非 2x2 池化和训练阶段打断 GPU 链路 |
| Conv2d 使用朴素每像素内积 | 缺少旧框架的共享内存分块 GEMM 优化 |

## [S2] 方案总览

四个独立工作流，按依赖关系排序：

```
流 A：修复训练 GPU 基础设施（GL batch 崩溃 + backward 路由）
    ↓（解锁训练 GPU）
流 B：BatchNorm 推理态 GPU 核
    ↓（完善推理 GPU 链路）
流 C：Pooling 通用 kernel + backward GPU
    ↓（完善训练 GPU 链路）
流 D：Conv2d GEMM 优化（独立，可并行）
```

## [S3] 流 A — 修复训练 GPU 基础设施

### A1：诊断 GL batch 崩溃（`GL_INVALID_OPERATION 0x1282`）

需排查 `dag_trainer.cpp` 第302-307行和 `compute_context.h` 的 batch 录制逻辑。崩溃发生在 `begin_batch()` → 算子 dispatch → `end_batch_submit()` 过程中。可能原因：
- 在无效 batch 作用域内派发计算命令
- dispatch 前 buffer 未绑定
- batch 录制前缺少状态校验

### A2：修复 `dag_trainer.cpp` 中的 backward GPU 路由

当前代码（第428-469行）尝试 GPU backward 但回退 CPU。修复要点：
- 确保 CPU fallback 前正确调用 `sync_cpu_backward_cache_from_gpu()`
- 验证多输入算子处理（Concat 强制 CPU forward → backward 链路断裂）
- 测试所有单输入算子的 backward GPU 路径（Conv2d、Dense、SiLU、Activation、BN）

### A3：端到端训练 GPU 验证

运行 GPU 训练循环，验证：
- forward 阶段所有支持算子走 GPU
- backward 阶段支持算子走 GPU
- loss 收敛与 CPU 基线一致（浮点精度容差内）
- GPU 缓冲管理无内存泄漏

## [S4] 流 B — BatchNorm 推理态 GPU 核

### B1：实现推理态 GPU kernel

文件：`src/AI/neural_network/operators/batch_norm_operator.cpp`（第460-467行）

当前代码返回 `failure("BN 推理态 GPU 核未提供")`。修复方案：
- 推理态使用 running_mean/running_var（非 batch 统计量），单 pass 即可
- 公式：`y = gamma * (x - running_mean) / sqrt(running_var + eps) + beta`
- 在 `batch_norm_shader.h` 中新增 `k_bn_inference_forward_glsl`
- 修改 `forward_gpu_impl()` 处理推理路径

### B2：着色器实现

```glsl
// 新着色器：k_bn_inference_forward_glsl
// 输入：x[N,C,H,W], gamma[C], beta[C], running_mean[C], running_var[C]
// 输出：y[N,C,H,W]
// 每线程处理一个元素，从线性偏移计算通道索引
layout(local_size_x = 256) in;
```

### B3：集成 + 测试

- 更新 `forward_gpu_impl()`，推理态 dispatch 新 kernel
- 新增测试：`test_gpu_batch_norm_inference.cpp`，对比 GPU 与 CPU 输出
- 在 DAG 推理引擎中验证 BN 保持在 GPU 上

## [S5] 流 C — Pooling 通用 kernel + backward GPU

### C1：通用 kernel size 池化 GPU kernel

文件：`include/AI/neural_network/gpu/shaders/pooling_shader.h`

当前 `k_pooling_2x2_glsl` 硬编码 2x2 邻域。新方案：
- 新增 `k_pooling_general_glsl`，支持任意 kernel_size × kernel_size
- 2D dispatch（OW, OH），通道批处理
- 每线程通过遍历 kernel 窗口计算一个输出元素
- 更新 `gpu_kernel_supported()`，移除 2x2 限制

### C2：Pooling backward GPU kernel

在 `pooling_shader.h` 中新增：
- `k_maxpool_backward_glsl`：将 grad_input 散射到最大值位置
- `k_avgpool_backward_glsl`：将 grad_output 均匀分配到 kernel 窗口

### C3：算子集成

- 在 `MaxPoolOperator` 和 `AvgPoolOperator` 中 override `backward_gpu_impl()`
- override `sync_cpu_backward_cache_from_gpu()`，lazy 下载输入用于 backward
- 更新 `pooling_operator.cpp` dispatch 新 kernel

### C4：测试

- `test_gpu_pooling_general.cpp`：各种 kernel size（3x3、5x5、7x7）
- `test_gpu_pooling_backward.cpp`：max/avg backward 梯度验证
- 性能基准：不同 kernel size 下 GPU vs CPU

## [S6] 流 D — Conv2d GEMM 优化

### D1：从旧框架移植 im2col + 分块 GEMM

来源：`include/AI/network/gpu/shaders/conv2d_gemm_tiled_gl.h`

策略：
- 移植 `CONV2D_IM2COL_GL`（第33-94行）到新框架着色器规范
- 移植 `CONV2D_GEMM_TILED_GL`（第105-164行），共享内存分块（BM=BN=BK=8）
- 适配 push_constants 和 SSBO 绑定到新框架模式

### D2：新着色器文件

创建 `include/AI/neural_network/gpu/shaders/conv2d_gemm_shader.h`：
- `k_conv2d_im2col_glsl`：im2col 变换
- `k_conv2d_gemm_tiled_glsl`：共享内存分块 GEMM

### D3：算子集成

- 更新 `conv2d_operator.cpp` 的 `forward_gpu_impl()`，大输入时使用 GEMM 路径
- 小输入保留朴素路径（GEMM 开销超过收益时）
- 阈值：当 `IC*K*K * OH*OW > threshold` 时使用 GEMM（经验调优）

### D4：backward GEMM

- 更新 `backward_gpu_impl()` 的 grad_weight/grad_input，在合适时使用 GEMM
- grad_bias 保持简单归约（无需 GEMM）

### D5：测试 + 性能基准

- `test_gpu_conv2d_gemm.cpp`：正确性对比朴素路径
- `test_gpu_conv2d_benchmark.cpp`：性能对比朴素 vs GEMM
- 验证小输入尺寸无回归

## [S7] 测试策略

| 工作流 | 测试文件 | 验证内容 |
|--------|---------|---------|
| A（训练修复） | `test_gpu_training_e2e.cpp` | 训练循环 GPU，loss 收敛 |
| B（BN 推理） | `test_gpu_batch_norm_inference.cpp` | GPU vs CPU 输出一致 |
| C（Pooling） | `test_gpu_pooling_general.cpp`、`test_gpu_pooling_backward.cpp` | 多种尺寸，梯度检查 |
| D（GEMM） | `test_gpu_conv2d_gemm.cpp`、`test_gpu_conv2d_benchmark.cpp` | 正确性 + 性能 |

## [S8] 风险评估

| 风险 | 缓解措施 |
|------|---------|
| GL batch 崩溃根因未知 | 优先排查，可能需要 RHI 后端修复 |
| GEMM 共享内存可能不适配所有 GPU | 保留朴素 fallback，基于阈值选择 |
| Pooling 通用 kernel 对 2x2 性能回退 | 保留 2x2 特殊路径，通用 kernel 用于其他尺寸 |
| BN 推理态 GPU 精度与 CPU 差异 | 测试中设置容差检查，记录浮点差异 |
