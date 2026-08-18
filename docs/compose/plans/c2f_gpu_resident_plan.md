# C2F GPU 常驻路径实施计划

## 目标
让C2F内部的conv在GPU上常驻计算，中间数据留在GPU，仅入口/出口点upload/download。

## 改动范围

### 1. conv2d_layer (conv_layer.h)
新增方法：
```cpp
// GPU常驻前向：输入输出都是gpu_tensor，结果留在GPU
result<gpu_tensor> forward_gpu_resident(
    const gpu::gpu_tensor& input,
    int batch_size,
    gpu::gpu_forward_dispatcher& dispatcher,
    const gpu::gpu_tensor& weight_gpu,
    const gpu::gpu_tensor& bias_gpu,
    const gpu::gpu_tensor& gamma_gpu = {},
    const gpu::gpu_tensor& beta_gpu = {},
    const gpu::gpu_tensor& mean_gpu = {},
    const gpu::gpu_tensor& var_gpu = {}
);
```

### 2. bottleneck_block (c2f_layer.h)
新增方法：
```cpp
// GPU常驻前向：CV1→CV2→residual，数据留在GPU
result<gpu::gpu_tensor> forward_gpu_resident(
    const gpu::gpu_tensor& input,
    int batch_size,
    gpu::gpu_forward_dispatcher& dispatcher,
    // CV1 权重
    const gpu::gpu_tensor& cv1_weight,
    const gpu::gpu_tensor& cv1_bias,
    const gpu::gpu_tensor& cv1_gamma, const gpu::gpu_tensor& cv1_beta,
    const gpu::gpu_tensor& cv1_mean, const gpu::gpu_tensor& cv1_var,
    // CV2 权重
    const gpu::gpu_tensor& cv2_weight,
    const gpu::gpu_tensor& cv2_bias,
    const gpu::gpu_tensor& cv2_gamma, const gpu::gpu_tensor& cv2_beta,
    const gpu::gpu_tensor& cv2_mean, const gpu::gpu_tensor& cv2_var,
    bool use_shortcut
);
```

### 3. c2f_layer (c2f_layer.h)
新增方法：
```cpp
// GPU常驻前向：整个C2F前向在GPU上执行
result<gpu::gpu_tensor> forward_gpu_resident(
    const gpu::gpu_tensor& input,
    int batch_size,
    gpu::gpu_forward_dispatcher& dispatcher,
    // 所有conv的权重缓存引用
    c2f_gpu_weight_cache& weights
);
```

### 4. yolov8_network (yolov8_network.h)
修改 `forward_gpu_sequential` 的C2F分支：
```cpp
case layer_type::C2F: {
    // 调用GPU常驻版本
    auto result = c2f->forward_gpu_resident(gpu_data, ...);
    if (result.ok()) {
        gpu_data = result.value();
        // 保存CPU副本供backward
        saved_layer_outputs_.push_back(download(result.value()));
    } else {
        // 回退CPU
    }
}
```

## 权重缓存设计
在yolov8_network中添加C2F权重的GPU缓存：
```cpp
struct c2f_gpu_weights {
    // CV1
    gpu_tensor cv1_weight, cv1_bias;
    gpu_tensor cv1_gamma, cv1_beta, cv1_mean, cv1_var;
    // Bottleneck blocks
    struct block_weights {
        gpu_tensor cv1_weight, cv1_bias;
        gpu_tensor cv1_gamma, cv1_beta, cv1_mean, cv1_var;
        gpu_tensor cv2_weight, cv2_bias;
        gpu_tensor cv2_gamma, cv2_beta, cv2_mean, cv2_var;
    };
    std::vector<block_weights> blocks;
    // CV2
    gpu_tensor cv2_weight, cv2_bias;
    gpu_tensor cv2_gamma, cv2_beta, cv2_mean, cv2_var;
};
std::unordered_map<int, c2f_gpu_weights> c2f_weights_cache_;
```

## 实施步骤

1. [ ] conv2d_layer 添加 forward_gpu_resident()
2. [ ] bottleneck_block 添加 forward_gpu_resident()
3. [ ] c2f_layer 添加 forward_gpu_resident() + 权重上传辅助
4. [ ] yolov8_network 添加 c2f_weights_cache_ + 上传逻辑
5. [ ] forward_gpu_sequential C2F分支调用GPU常驻版本

## 关键约束
- CPU路径完全不变，forward_cpu 保持原样
- GPU路径通过 backend_ 或 dispatcher_ 是否就绪来判断
- 非GPU环境下所有GPU变量不初始化
