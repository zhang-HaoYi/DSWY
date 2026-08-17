# Full GL Pipeline Design — 全 GL 前向+反向计算

## [S1] 问题

当前架构是 CPU forward + GPU backward。每次 forward 需要把整个网络的输入输出在 CPU↔GPU 之间传输，GPU 仅用于 backward 加速。目标是让 GL 链完全在 GPU 上执行 forward + backward，消除所有不必要的数据传输。

## [S2] 目标

1. 所有 23 层（conv + c2f + sppf + concat + upsample + detect）的 forward 和 backward 全部在 GPU 上执行
2. 中间 feature maps 保持在 GPU 上，不下载到 CPU
3. 仅在训练结束时下载更新后的权重
4. 保持 CPU 路径作为兜底（纯 CPU 模式不受影响）

## [S3] 架构设计

### 核心概念：GPU Tensor 池

```
┌─────────────────────────────────────────────────┐
│                  GPU Tensor 池                   │
│  ┌─────────┐ ┌─────────┐ ┌─────────┐           │
│  │ weights │ │ features│ │ grads   │           │
│  │ (perman)│ │ (temp)  │ │ (temp)  │           │
│  └─────────┘ └─────────┘ └─────────┘           │
└─────────────────────────────────────────────────┘
```

- **weights**: 永久驻留 GPU，训练期间不下载
- **features**: 中间 feature maps，forward 时分配，backward 时复用
- **grads**: 梯度缓冲区，backward 时分配，weight_update 后释放

### 分层架构

```
yolov8_network::forward_gpu()
  ├─ conv_forward_gpu()      ← 新增：conv2d forward shader
  ├─ c2f_forward_gpu()       ← 组合 conv_forward_gpu + concat
  ├─ sppf_forward_gpu()      ← 组合 conv_forward_gpu + maxpool
  ├─ concat_forward_gpu()    ← 简单拼接 shader
  ├─ upsample_forward_gpu()  ← 插值 shader
  └─ detect_forward_gpu()    ← 检测头 shader
```

### 数据流

```
输入 (CPU) ──upload──→ GPU 输入 tensor
  │
  ├─ [Layer 0] conv_forward_gpu ──→ feature_0 (GPU)
  ├─ [Layer 1] conv_forward_gpu ──→ feature_1 (GPU)
  ├─ [Layer 2] c2f_forward_gpu ──→ feature_2 (GPU)
  │   ├─ cv1.conv_forward_gpu ──→ internal_0 (GPU)
  │   ├─ bottleneck × N ──→ internal_N (GPU)
  │   └─ cv2.conv_forward_gpu ──→ feature_2 (GPU)
  ├─ ...
  └─ [Layer 22] detect ──→ output (GPU)
                                    │
                              download ──→ CPU 输出
```

## [S4] 实现阶段

### Phase 1: Conv2d Forward Shader
- 新增 `conv2d_forward_gl.h`：im2col + GEMM 融合 shader
- `gpu_forward_dispatcher` 类：管理 forward shader 的 dispatch
- 测试：手写 2 层 conv 网络，GPU forward vs CPU forward 数值对比

### Phase 2: Feature Map 管理
- `gpu_tensor_pool`：GPU 内存池，管理中间 feature maps 的分配/释放
- 支持 batch 维度：[N, C, H, W] 布局
- 测试：多层 conv 前向，验证 feature map 在 GPU 上正确传递

### Phase 3: C2F/SPPF Forward GPU
- C2F：组合 conv_forward + concat + split
- SPPF：组合 conv_forward + maxpool × 3 + concat
- 测试：YOLOv8 backbone 前向，GPU vs CPU 数值对比

### Phase 4: 辅助层 GPU 化
- Concat：通道维度拼接 shader
- Upsample：最近邻/双线性插值 shader
- Detect：检测头（卷积 + reshape）
- 测试：完整 YOLOv8 forward，GPU vs CPU

### Phase 5: Backward GPU 化（已有基础）
- 复用现有 backward shaders
- 所有层的 backward 在 GPU 上执行
- 测试：完整 forward + backward，梯度数值对比

### Phase 6: Weight Update GPU 化
- SGD + momentum 在 GPU 上执行
- 仅在训练结束时下载更新后的权重
- 测试：完整训练循环，loss 曲线对比

## [S5] 关键接口

```cpp
// GPU forward 接口（新增）
class gpu_forward_dispatcher {
    bool initialize(gpu_device_manager& device);
    
    // 单层 forward
    result<gpu_tensor> dispatch_conv2d_forward(
        const gpu_tensor& input, const gpu_tensor& weights,
        int batch, int in_channels, int out_channels,
        int height, int width, int kernel_size, int stride, int padding);
    
    // 激活函数
    result<void> dispatch_activation(gpu_tensor& tensor, int act_type);
    
    // Pool
    result<gpu_tensor> dispatch_maxpool(
        const gpu_tensor& input, int pool_size, int stride);
    
    // Concat
    result<gpu_tensor> dispatch_concat(
        const std::vector<gpu_tensor*>& inputs, int dim);
    
    // Upsample
    result<gpu_tensor> dispatch_upsample(
        const gpu_tensor& input, float scale_factor);
};

// GPU tensor 池（新增）
class gpu_tensor_pool {
    gpu_tensor allocate(int batch, int channels, int height, int width);
    void free(gpu_tensor& tensor);
    void clear();  // 释放所有
};
```

## [S6] 测试策略

**不使用黑盒 trainer，手写简单网络测试：**

```cpp
// 测试网络：2 层 conv + ReLU
TEST(gpu_pipeline, simple_conv_network) {
    // 1. 构建网络权重
    gpu_tensor conv1_w = ...;  // [16, 3, 3, 3]
    gpu_tensor conv2_w = ...;  // [32, 16, 3, 3]
    
    // 2. GPU forward
    auto x = pool.allocate(1, 3, 32, 32);
    x = forward_dispatcher.dispatch_conv2d_forward(x, conv1_w, ...);
    forward_dispatcher.dispatch_activation(x, RELU);
    x = forward_dispatcher.dispatch_conv2d_forward(x, conv2_w, ...);
    
    // 3. 下载结果 vs CPU forward
    auto gpu_result = download(x);
    auto cpu_result = cpu_forward(input, conv1_w, conv2_w);
    
    // 4. 数值对比
    EXPECT_NEAR(gpu_result, cpu_result, 1e-5);
}
```

## [S7] 与现有代码的关系

- **不修改** CPU 路径：`conv2d_layer::forward()`、`backward_dag()` 保持不变
- **新增** GPU 路径：`gpu_forward_dispatcher`、`gpu_tensor_pool`
- **修改** `yolov8_network`：根据 `backend_` 选择 CPU 或 GPU 路径
- **复用** 现有 backward shaders（已验证正确）
