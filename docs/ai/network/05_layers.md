# 05 — 网络层

> `dense_layer`、`conv2d_layer`、`pool2d`、`batch_norm_layer`、`dropout_layer`

## 全连接层

**头文件**: `layers/dense_layer.h`
**命名空间**: `AI::network::layers`

```cpp
class dense_layer {
public:
    // 层参数
    int in_size;                   // 输入维度
    int out_size;                  // 输出维度
    core::activate_type act_type;  // 激活函数类型
    bool use_bias;                 // 是否使用偏置
    bool apply_activation;         // 是否应用激活函数

    // 权重和偏置
    std::vector<float> weights;    // [in_size * out_size]
    std::vector<float> bias;       // [out_size]

    // 前向传播缓存
    std::vector<float> input, output, pre_activation, delta;

    // 梯度缓存
    std::vector<float> dw;         // 权重梯度
    std::vector<float> db;         // 偏置梯度

    // GPU 支持
    gpu::compute_backend backend;  // CPU 或 GPU
    gpu::gpu_layer_data gpu_data;  // GPU 数据

    // 构造函数
    dense_layer();
    dense_layer(int in, int out,
                core::activate_type act = core::_RELU,
                bool use_bias = true);

    // 前向传播
    virtual void forward(const std::vector<float>& batch_input, int batch_size);
    void forward_cpu(const std::vector<float>& batch_input, int batch_size);
    void forward_gpu(const std::vector<float>& batch_input, int batch_size);

    // 反向传播
    virtual void backward(const std::vector<float>& dout, std::vector<float>* din,
                          int batch_size, bool accumulated_gradient = false);

    // 权重初始化
    void init_weights(std::function<float(int, int)> initializer = nullptr);

    // 其他
    int param_count() const;
    std::string to_json() const;
    bool from_json(const std::string& json_str);
};

using layer = dense_layer;  // 向后兼容别名
```

**使用示例**:

```cpp
// 创建全连接层
layers::dense_layer fc1(784, 256, core::_RELU);
layers::dense_layer fc2(256, 128, core::_RELU);
layers::dense_layer fc3(128, 10, core::_SIGMOID);

// Xavier 初始化
fc1.init_weights([](int fan_in, int fan_out) {
    float limit = std::sqrt(6.0f / (fan_in + fan_out));
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_real_distribution<> dis(-limit, limit);
    return dis(gen);
});

// 前向传播
fc1.forward(input, batch_size);
fc2.forward(fc1.output, batch_size);
fc3.forward(fc2.output, batch_size);

// 反向传播
fc3.backward(loss_grad, &fc2_delta, batch_size);
fc2.backward(fc2_delta, &fc1_delta, batch_size);
fc1.backward(fc1_delta, nullptr, batch_size);

// 参数量
std::cout << "总参数: "
          << fc1.param_count() + fc2.param_count() + fc3.param_count()
          << std::endl;
```

---

## 卷积层

**头文件**: `layers/conv_layer.h`
**命名空间**: `AI::network::layers`

### `conv2d_layer` — 2D 卷积

```cpp
class conv2d_layer {
public:
    int in_channels, out_channels, kernel_size, stride, padding;
    int input_height, input_width, output_height, output_width;
    std::vector<float> weights, bias, input, output, col_buffer, dw, db;
    core::activate_type act_type;
    gpu::compute_backend backend;
    gpu::gpu_layer_data gpu_data;

    conv2d_layer(int in_ch, int out_ch, int ksize,
                 int strd = 1, int pad = 0,
                 core::activate_type act = core::_RELU);

    void set_input_shape(int height, int width);
    void forward(const std::vector<float>& batch_input, int batch_size);
    void forward_cpu(const std::vector<float>& batch_input, int batch_size);
    void forward_gpu(const std::vector<float>& batch_input, int batch_size);
    void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size);
    void update_weights(float learning_rate);
    void init_weights(std::function<float(int, int)> initializer = nullptr);
};
```

**输出尺寸公式**:

```
H_out = (H_in + 2*padding - kernel_size) / stride + 1
W_out = (W_in + 2*padding - kernel_size) / stride + 1
```

### `max_pool2d_layer` — 最大池化

```cpp
class max_pool2d_layer {
public:
    int pool_size, stride, padding;
    int channels, input_height, input_width, output_height, output_width;
    std::vector<float> input, output;
    std::vector<int> max_indices;  // 记录最大值位置（反向传播用）

    max_pool2d_layer(int pool_sz, int strd = 0, int pad = 0);
    void set_input_shape(int ch, int height, int width);
    void forward(const std::vector<float>& batch_input, int batch_size);
    void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size);
};
```

### `avg_pool2d_layer` — 平均池化

```cpp
class avg_pool2d_layer {
public:
    int pool_size, stride, padding;
    int channels, input_height, input_width, output_height, output_width;
    std::vector<float> input, output;

    avg_pool2d_layer(int pool_sz, int strd = 0, int pad = 0);
    void set_input_shape(int ch, int height, int width);
    void forward(const std::vector<float>& batch_input, int batch_size);
    void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size);
};
```

### `flatten_layer` — 展平层

```cpp
class flatten_layer {
public:
    int input_channels, input_height, input_width, output_size;

    flatten_layer();
    void set_input_shape(int ch, int height, int width);
    void forward(const std::vector<float>& batch_input, int batch_size,
                 std::vector<float>& output);
    void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size);
};
```

**CNN 使用示例**:

```cpp
// 简单 CNN：输入 3×32×32 → 输出 10
layers::conv2d_layer conv1(3, 16, 3, 1, 1, core::_RELU);     // 3→16, 3×3, padding=1
layers::max_pool2d_layer pool1(2, 2, 0);                       // 2×2 最大池化
layers::conv2d_layer conv2(16, 32, 3, 1, 1, core::_RELU);    // 16→32
layers::max_pool2d_layer pool2(2, 2, 0);
layers::flatten_layer flatten;
layers::dense_layer fc(32 * 8 * 8, 10, core::_LINEAR);       // 全连接到 10 类

// 设置输入形状
conv1.set_input_shape(32, 32);  // H=32, W=32
pool1.set_input_shape(16, 32, 32);
conv2.set_input_shape(16, 16);
pool2.set_input_shape(32, 16, 16);
flatten.set_input_shape(32, 8, 8);

// 前向传播
conv1.forward(input, batch_size);
pool1.forward(conv1.output, batch_size);
conv2.forward(pool1.output, batch_size);
pool2.forward(conv2.output, batch_size);
flatten.forward(pool2.output, batch_size, flat_output);
fc.forward(flat_output, batch_size);
```

---

## 归一化与正则化

**头文件**: `layers/norm_layer.h`
**命名空间**: `AI::network::layers`

### `batch_norm_layer` — 批归一化

```cpp
class batch_norm_layer {
public:
    int num_features;
    float momentum, epsilon;
    std::vector<float> gamma, beta;           // 可学习参数
    std::vector<float> running_mean, running_var;  // 运行统计量
    std::vector<float> dgamma, dbeta;         // 梯度
    std::vector<float> input, output, normalized, std_dev;
    bool training;                            // 训练/推理模式
    int spatial_size;

    batch_norm_layer(int features, float mom = 0.1f, float eps = 1e-5f);
    void set_training(bool mode);
    void forward(const std::vector<float>& batch_input, int batch_size, int spatial = 1);
    void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size);
    void update_weights(float learning_rate);
};
```

**归一化流程**:
1. 计算 batch 均值 μ 和方差 σ²
2. 归一化：x̂ = (x - μ) / √(σ² + ε)
3. 缩放与偏移：y = γ * x̂ + β
4. 更新 running_mean 和 running_var

### `dropout_layer` — Dropout 正则化

```cpp
class dropout_layer {
public:
    float drop_rate;       // 丢弃概率 (0, 1)
    bool training;         // 训练/推理模式
    std::vector<float> mask, output;

    dropout_layer(float rate = 0.5f);
    void set_training(bool mode);
    void forward(const std::vector<float>& batch_input, int batch_size);
    void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size);
};
```

**Dropout 注意事项**:
- 训练时：随机丢弃神经元，保留的神经元按 `1/(1-rate)` 缩放
- 推理时：不丢弃，直接通过
- 推荐值：隐藏层 0.5，卷积层 0.1-0.3

**归一化使用示例**:

```cpp
// 训练模式
bn1.set_training(true);
drop1.set_training(true);

bn1.forward(fc1.output, batch_size);
drop1.forward(bn1.output, batch_size);

// 推理模式
bn1.set_training(false);
drop1.set_training(false);

bn1.forward(fc1.output, batch_size);
drop1.forward(bn1.output, batch_size);  // 无随机丢弃
```
