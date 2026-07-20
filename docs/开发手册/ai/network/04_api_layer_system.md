# 第四章 网络层系统 API

本章覆盖 `include/AI/network/layers/` 下的所有层类型。

---

## 4.1 统一全连接层 (`dense_layer.h`)

`dense_layer` 是全连接（线性）层的统一实现，集 CPU 计算和 GPU 加速于一体。

### 4.1.1 类接口

```cpp
class dense_layer {
public:
    dense_layer(size_t fan_in, size_t fan_out, activation activation_type);
    
    // ── 前向/反向传播 ──
    tensor_data& forward(const tensor_data& input);
    tensor_data& backward(const tensor_data& grad_output, float learning_rate);
    
    // ── 权重管理 ──
    void init_weights(weight_init_type type = weight_init_type::XAVIER);
    const tensor_data& get_weights() const;
    const tensor_data& get_bias() const;
    void set_weights(const tensor_data& new_weights);
    void set_bias(const tensor_data& new_bias);
    
    // ── GPU 管理 ──
    void to_gpu();
    void to_cpu();
    bool is_gpu() const;
    void sync_weights_from_gpu();
    void sync_weights_to_gpu();
    
    // ── 梯度访问 ──
    const tensor_data& get_weight_gradient() const;
    const tensor_data& get_bias_gradient() const;
    void zero_gradients();
    
    // ── 序列化 ──
    json to_json() const;
    bool from_json(const json& j);
    
    // ── 元数据 ──
    size_t fan_in() const;
    size_t fan_out() const;
    activation activation_type() const;
    size_t param_count() const;

private:
    size_t m_fan_in, m_fan_out;
    activation m_activation;
    tensor_data m_weights;       // [fan_in, fan_out]
    tensor_data m_bias;          // [fan_out]
    tensor_data m_weight_grad;   // 权重梯度
    tensor_data m_bias_grad;     // 偏置梯度
    tensor_data m_input_cache;   // 输入缓存（反向传播需要）
    tensor_data m_output_cache;  // 输出缓存
    bool m_use_gpu = false;
    std::shared_ptr<gpu_layer_data> m_gpu;  // GPU 数据
};
```

### 4.1.2 权重初始化

```cpp
enum class weight_init_type {
    XAVIER,       // Xavier/Glorot: uniform(sqrt(6/(fan_in+fan_out)))
    HE,           // He: normal(0, sqrt(2/fan_in))
    LECUN,        // LeCun: uniform(sqrt(3/fan_in))
    NORMAL,       // normal(0, 0.01)
    UNIFORM,      // uniform(-0.05, 0.05)
    ZEROS,        // 全零
    ONES           // 全一
};
```

### 4.1.3 前向/反向数学

**前向**:
```
output = activate( input @ weights + bias )
```
其中 `@` 表示矩阵乘法。

**反向**:
```
grad_input  = grad_output @ weights^T * activate'(input_cache)
grad_weight = input_cache^T @ grad_output
grad_bias   = sum(grad_output, axis=0)
weight     -= lr * grad_weight
bias        -= lr * grad_bias
```

### 4.1.4 GPU 加速

当 GPU 可用时，`forward()` 和 `backward()` 自动使用 RHI 计算着色器：

```cpp
tensor_data& forward(const tensor_data& input) {
    m_input_cache = input;
    if (m_use_gpu) {
        // GPU 路径
        sync_weights_to_gpu();
        gpu_compute_manager::instance().matmul(m_gpu->weights, m_gpu->input, m_gpu->output);
        gpu_compute_manager::instance().elementwise_add(m_gpu->output, m_gpu->bias);
        gpu_compute_manager::instance().activate(m_gpu->output, m_activation);
        m_gpu->output.download_to(m_output_cache);
    } else {
        // CPU 路径
        m_output_cache = input.matmul(m_weights);
        m_output_cache = m_output_cache + m_bias;
        m_output_cache = activate_forward(m_output_cache, m_activation);
    }
    return m_output_cache;
}
```

---

## 4.2 卷积层 (`conv_layer.h`)

### 4.2.1 conv2d_layer

```cpp
class conv2d_layer {
public:
    conv2d_layer(size_t in_channels, size_t out_channels,
                 size_t kernel_size, size_t stride = 1, size_t padding = 0,
                 activation act = activation::RELU);
    
    tensor_data& forward(const tensor_data& input);   // input: [N, C, H, W]
    tensor_data& backward(const tensor_data& grad_output, float lr);
    
    void init_weights(weight_init_type type = weight_init_type::HE);
    
    // 元数据
    size_t in_channels() const;
    size_t out_channels() const;
    size_t kernel_size() const;
    size_t stride() const;
    size_t padding() const;
    size_t param_count() const;
    
    // 序列化
    json to_json() const;
    bool from_json(const json& j);

private:
    size_t m_in_c, m_out_c, m_k, m_stride, m_pad;
    activation m_activation;
    tensor_data m_weights;           // [out_c, in_c, k, k]
    tensor_data m_bias;              // [out_c]
    tensor_data m_input_cache;
    tensor_data m_output_cache;
    // im2col 优化的临时缓冲区
    tensor_data m_col_buffer;
    bool m_use_im2col = true;       // im2col + GEMM 优化
};
```

**实现方式**: 使用 im2col 将卷积转为矩阵乘法，利用 `tensor_data::matmul()` 计算。

**通道级并行**（2026-07-20 新增）:
- `forward_to` / `backward` 支持 `num_threads` 参数，按输出通道切片并行 GEMM
- im2col 只做一次（所有线程共享），GEMM 按通道切片（权重矩阵行主序按行切片 → 连续内存无竞争）
- 自适应退化：`out_channels < num_threads * 4` 时自动退化为串行
- 线程数由网络层动态计算：`conv_threads = max(1, hardware_concurrency / batch_size)`
- backward 权重梯度 GEMM 同样按通道并行（`dw` 按行写不同区域无竞争）
- 全部走线程池 `pool.submit()`，不直接创建 `std::thread`

### 4.2.2 max_pool2d_layer

```cpp
class max_pool2d_layer {
public:
    max_pool2d_layer(size_t kernel_size, size_t stride = 0, size_t padding = 0);
    // stride 默认为 kernel_size
    
    tensor_data& forward(const tensor_data& input);
    tensor_data& backward(const tensor_data& grad_output, float lr);
    
    size_t kernel_size() const;
    size_t stride() const;
    size_t padding() const;

private:
    size_t m_k, m_stride, m_pad;
    tensor_data m_input_cache;
    tensor_data m_max_indices;   // 记录最大值位置用于反向传播
};
```

### 4.2.3 avg_pool2d_layer

```cpp
class avg_pool2d_layer {
public:
    avg_pool2d_layer(size_t kernel_size, size_t stride = 0, size_t padding = 0);
    
    tensor_data& forward(const tensor_data& input);
    tensor_data& backward(const tensor_data& grad_output, float lr);
};
```

### 4.2.4 flatten_layer

```cpp
class flatten_layer {
public:
    flatten_layer();
    
    tensor_data& forward(const tensor_data& input);
    tensor_data& backward(const tensor_data& grad_output, float lr);
    
    // 展平后的特征维度
    size_t flattened_size() const;
};
```

---

## 4.3 归一化层 (`norm_layer.h`)

### 4.3.1 batch_norm_layer

```cpp
class batch_norm_layer {
public:
    batch_norm_layer(size_t num_features, float momentum = 0.9f, float epsilon = 1e-5f);
    
    tensor_data& forward(const tensor_data& input);
    tensor_data& backward(const tensor_data& grad_output, float lr);
    
    void eval();   // 切换到推理模式
    void train();  // 切换到训练模式
    
    // 序列化
    json to_json() const;
    bool from_json(const json& j);

private:
    size_t m_num_features;
    float m_momentum, m_epsilon;
    bool m_training = true;
    
    // 可学习参数
    tensor_data m_gamma;             // 缩放 [num_features]
    tensor_data m_beta;              // 偏移 [num_features]
    
    // 运行时统计（推理使用）
    tensor_data m_running_mean;
    tensor_data m_running_var;
    
    // 缓存（反向传播使用）
    tensor_data m_input_cache;
    tensor_data m_normalized;
    tensor_data m_batch_mean;
    tensor_data m_batch_var;
};
```

**前向数学（训练模式）**:
```
batch_mean  = mean(input, axis=0)
batch_var   = var(input, axis=0)
normalized  = (input - batch_mean) / sqrt(batch_var + epsilon)
output      = gamma * normalized + beta

# 更新 running 统计
running_mean = momentum * running_mean + (1 - momentum) * batch_mean
running_var  = momentum * running_var + (1 - momentum) * batch_var
```

**推理模式**:
```
normalized = (input - running_mean) / sqrt(running_var + epsilon)
output     = gamma * normalized + beta
```

### 4.3.2 dropout_layer

```cpp
class dropout_layer {
public:
    explicit dropout_layer(float rate = 0.5f);
    
    tensor_data& forward(const tensor_data& input);
    tensor_data& backward(const tensor_data& grad_output, float lr);
    
    void eval();
    void train();
    float rate() const;

private:
    float m_rate;            // 丢弃概率 p
    bool m_training = true;
    tensor_data m_mask;      // 二值 mask（训练时生成）
    float m_scale;           // inverted dropout 缩放因子 = 1/(1-p)
};
```

**Inverted Dropout**:
```
训练: output = (input * mask) / (1 - rate)    # mask ~ Bernoulli(1-rate)
推理: output = input                           # 无缩放
```
