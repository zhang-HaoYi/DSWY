# 第五章 模型/训练/推理 API

本章覆盖 `include/AI/network/api/` 下的统一 API 层。

---

## 5.1 网络抽象基类 (`network_base.h`)

### 5.1.1 network_base

```cpp
class network_base {
public:
    virtual ~network_base() = default;
    
    // ── 网络结构 ──
    virtual void add_layer(std::unique_ptr<layer_base> layer) = 0;
    virtual size_t layer_count() const = 0;
    virtual void clear() = 0;
    
    // ── 前向/反向 ──
    virtual tensor_data& forward(const tensor_data& input) = 0;
    virtual tensor_data& backward(const tensor_data& grad_output) = 0;
    
    // ── 训练 ──
    virtual void train() = 0;      // 切换到训练模式（影响 BN/Dropout）
    virtual void eval() = 0;       // 切换到推理模式
    virtual void zero_grad() = 0;
    virtual void update_weights(const std::vector<tensor_data*>& grads) = 0;
    
    // ── 参数管理 ──
    virtual std::vector<tensor_data*> parameters() = 0;
    virtual size_t param_count() const = 0;
    virtual std::string name() const = 0;
    
    // ── 持久化 ──
    virtual void save(const std::string& path) const = 0;
    virtual bool load(const std::string& path) = 0;
    virtual json to_json() const = 0;
    virtual bool from_json(const json& j) = 0;
};
```

**注意**: `network_base` 不管理优化器/损失函数——这些由上层 `trainer` 或 `network` 管理。这样可以保持基类简洁，允许不同的训练策略。

### 5.1.2 network_factory

```cpp
class network_factory {
public:
    static network_factory& instance();
    
    bool register_network(const std::string& name, creator_fn creator);
    std::unique_ptr<network_base> create(const std::string& name);
    std::vector<std::string> available_networks() const;
    bool exists(const std::string& name) const;
};

// 注册宏
#define REGISTER_NETWORK(name, class_name) 
```

**当前注册的网络**:

| 注册名 | 类 | 说明 |
|--------|-----|------|
| `"mlp"` | `native_network` | 多层感知器（默认） |

### 5.1.3 layer_base

```cpp
class layer_base {
public:
    virtual ~layer_base() = default;
    virtual tensor_data& forward(const tensor_data& input) = 0;
    virtual tensor_data& backward(const tensor_data& grad_output, float lr) = 0;
    virtual size_t param_count() const = 0;
    virtual json to_json() const = 0;
    virtual bool from_json(const json& j) = 0;
    virtual std::string layer_type() const = 0;
};
```

---

## 5.2 native_network (`native_network.h`)

`native_network` 是 `ann_network` 到 `network_base` 的 Adapter，也是目前唯一的注册实现。

```cpp
class native_network : public network_base {
public:
    native_network();
    explicit native_network(const tensor_shape& input_shape);
    
    // ── 网络构建 ──
    void add_dense_layer(size_t units, activation act, weight_init_type init = XAVIER);
    void add_conv2d_layer(size_t out_channels, size_t kernel_size,
                          size_t stride, size_t padding, activation act);
    void add_max_pool2d_layer(size_t kernel_size, size_t stride = 0);
    void add_avg_pool2d_layer(size_t kernel_size, size_t stride = 0);
    void add_flatten_layer();
    void add_batch_norm_layer(float momentum = 0.9f);
    void add_dropout_layer(float rate = 0.5f);
    void add_layer(std::unique_ptr<layer_base> layer) override;
    
    // ── 前向/反向 ──
    tensor_data& forward(const tensor_data& input) override;
    tensor_data& backward(const tensor_data& grad_output) override;
    
    // ── 损失与优化 ──
    float compute_loss(const tensor_data& predicted, const tensor_data& target, loss loss_fn);
    void set_optimizer(optimizer_type type, float lr);
    
    // ── 序列化 ──
    void save(const std::string& path) const override;
    bool load(const std::string& path) override;
    json to_json() const override;
    bool from_json(const json& j) override;
    
    // ── 元数据 ──
    std::string name() const override { return "native_network"; }
    size_t param_count() const override;
    std::vector<tensor_data*> parameters() override;

private:
    ann_network m_impl;                      // 底层 MLP 实现
    std::unique_ptr<optimizer_base> m_optimizer;
    std::vector<tensor_data*> m_parameters;  // 参数指针缓存
    loss m_loss_fn = loss::MSE;
};
```

### 构建流程

```
native_network()
    │
    ├─ add_dense_layer(64, RELU)
    │    └─ dense_layer(input_dim, 64, RELU) → init_weights(XAVIER)
    │
    ├─ add_dense_layer(32, RELU)
    │    └─ dense_layer(64, 32, RELU) → init_weights(XAVIER)
    │
    ├─ add_dense_layer(10, SOFTMAX)  // 注意: native_network 内部使用 SIGMOID,
    │                                 //       对外映射为 SOFTMAX
    │
    └─ set_optimizer(ADAM, 0.001)
         └─ create adam_optimizer(0.001)
```

---

## 5.3 统一 network 入口 (`network.h`)

`network` 是最高层的用户 API，提供 Python Keras 风格的链式构建接口。

```cpp
namespace AI::network {

class network {
public:
    // ── 构造 ──
    network() = default;
    explicit network(std::unique_ptr<network_base> impl);
    
    // ── 构建器（静态工厂）──
    static network_builder build(size_t input_size, size_t output_size);
    static network load(const std::string& path);
    
    // ── 训练 ──
    training_history fit(tensor_data& X, tensor_data& Y, const training_config& cfg = {});
    
    // ── 推理 ──
    tensor_data predict(const tensor_data& input);
    
    // ── 评估 ──
    float evaluate(tensor_data& X, tensor_data& Y);
    classification_metrics classify(tensor_data& X, tensor_data& Y, int num_classes);
    regression_metrics regress(tensor_data& X, tensor_data& Y);
    
    // ── 持久化 ──
    void save(const std::string& path);
    bool load_model(const std::string& path);  // 从现有文件加载
    
    // ── 底层访问 ──
    network_base* base() { return m_impl.get(); }
    const network_base* base() const { return m_impl.get(); }
    
    // ── 内部 ──
    void set_impl(std::unique_ptr<network_base> impl);
    operator bool() const { return m_impl != nullptr; }

private:
    std::unique_ptr<network_base> m_impl;
    std::unique_ptr<trainer> m_trainer;
    std::unique_ptr<inference_engine> m_inference;
};

// ── 构建器 ──
class network_builder {
public:
    network_builder& add_dense(size_t units, activation act,
                               weight_init_type init = weight_init_type::XAVIER);
    network_builder& add_conv2d(size_t out_channels, size_t kernel_size,
                                 size_t stride = 1, size_t padding = 0,
                                 activation act = activation::RELU);
    network_builder& add_max_pool2d(size_t kernel_size, size_t stride = 0);
    network_builder& add_avg_pool2d(size_t kernel_size, size_t stride = 0);
    network_builder& add_flatten();
    network_builder& add_batch_norm(float momentum = 0.9f);
    network_builder& add_dropout(float rate = 0.5f);
    
    network_builder& configure(optimizer_type opt, loss loss_fn, float lr);
    network operator()();  // 完成构建
    operator network();    // 隐式转换
};

} // namespace AI::network
```

### 使用示例

```cpp
using namespace AI::network;

// 回归模型
network regressor = network::build(10, 1)
    .add_dense(64, activation::RELU)
    .add_dense(32, activation::RELU)
    .add_dense(1, activation::LINEAR)
    .configure(optimizer::ADAM, loss::MSE, 0.001);

// 分类模型
network classifier = network::build(784, 10)
    .add_dense(256, activation::RELU)
    .add_dropout(0.5)
    .add_dense(128, activation::RELU)
    .add_dense(10, activation::SIGMOID)
    .configure(optimizer::ADAM, loss::CROSS_ENTROPY, 0.001);

// CNN 模型
network cnn = network::build(1, 10)  // 输入维度
    .add_conv2d(32, 3, 1, 1, activation::RELU)
    .add_max_pool2d(2)
    .add_conv2d(64, 3, 1, 1, activation::RELU)
    .add_max_pool2d(2)
    .add_flatten()
    .add_dense(128, activation::RELU)
    .add_dense(10, activation::SIGMOID)
    .configure(optimizer::ADAM, loss::CROSS_ENTROPY, 0.001);
```

---

## 5.4 训练器 (`trainer.h`)

```cpp
class trainer {
public:
    training_history train(network_base& net,
                           tensor_data& X, tensor_data& Y,
                           const training_config& cfg);
    
    training_history train_with_loader(network_base& net,
                                       data_loader& loader,
                                       data_loader* val_loader,
                                       const training_config& cfg);
    
    // 提前停止
    void set_early_stopping(const early_stopping_config& cfg);
    const early_stopping_config& get_early_stopping() const;
    
    // 回调
    using epoch_callback = std::function<void(int epoch, const training_history&)>;
    void set_epoch_callback(epoch_callback cb);
    void set_batch_callback(std::function<void(int batch, float loss)> cb);

private:
    early_stopping_config m_early_stop;
    lr_scheduler_config m_lr_sched_cfg;
    std::unique_ptr<lr_scheduler> m_lr_scheduler;
    epoch_callback m_epoch_cb;
    std::function<void(int, float)> m_batch_cb;
    
    // 验证集评估
    float evaluate_validation(network_base& net, data_loader& val_loader, loss loss_fn);
};
```

### 训练循环细节

```cpp
training_history trainer::train(
    network_base& net, tensor_data& X, tensor_data& Y,
    const training_config& cfg)
{
    training_history hist;
    auto dataset = std::make_shared<memory_dataset>(X, Y);
    data_loader loader(dataset, cfg.batch_size, true);  // shuffle
    
    // LR 调度器
    m_lr_scheduler = std::make_unique<lr_scheduler>(
        cfg.lr_scheduler.type, cfg.learning_rate, cfg.lr_scheduler);
    
    auto start_time = std::chrono::steady_clock::now();
    
    for (int epoch = 0; epoch < cfg.epochs; ++epoch) {
        net.train();  // 训练模式
        float epoch_loss = 0.0f;
        int batch_count = 0;
        
        // 更新学习率
        m_lr_scheduler->on_epoch_begin(epoch);
        hist.learning_rates.push_back(m_lr_scheduler->get_current_lr());
        
        // 遍历 batch
        for (auto& [batch_X, batch_Y] : loader) {
            // 前向
            tensor_data& output = net.forward(batch_X);
            float loss_val = compute_loss(output, batch_Y, cfg.loss_fn);
            epoch_loss += loss_val;
            
            // 反向
            tensor_data grad = compute_loss_gradient(output, batch_Y, cfg.loss_fn);
            net.zero_grad();
            net.backward(grad);
            
            // 更新权重
            net.update_weights(net.parameters());
            
            ++batch_count;
        }
        
        hist.train_loss.push_back(epoch_loss / batch_count);
        
        // 验证集
        if (cfg.validation_split > 0.0f && val_loader) {
            net.eval();
            float val_loss = evaluate_validation(net, *val_loader, cfg.loss_fn);
            hist.val_loss.push_back(val_loss);
            
            // 早停检查
            if (m_early_stop.enabled && m_early_stop.on_epoch_end(val_loss)) {
                break;
            }
        }
        
        // 回调
        if (m_epoch_cb) m_epoch_cb(epoch, hist);
        
        // 打印
        if (cfg.verbosity > 0) {
            // 终端进度条
        }
    }
    
    hist.training_time_sec = std::chrono::duration<float>(
        std::chrono::steady_clock::now() - start_time).count();
    
    return hist;
}
```

---

## 5.5 推理引擎 (`inference.h`)

```cpp
class inference_engine {
public:
    inference_engine();
    explicit inference_engine(std::shared_ptr<network_base> net);
    
    // 设置网络
    void set_network(std::shared_ptr<network_base> net);
    network_base* get_network() const;
    
    // 单样本推理
    tensor_data predict(const tensor_data& input);
    
    // 批量推理
    std::vector<tensor_data> predict_batch(const std::vector<tensor_data>& inputs);
    
    // 预处理/后处理
    void set_preprocessor(std::function<tensor_data(const tensor_data&)> pre);
    void set_postprocessor(std::function<tensor_data(const tensor_data&)> post);
    
    // 统计
    const inference_stats& get_stats() const;
    void reset_stats();

private:
    std::shared_ptr<network_base> m_network;
    std::function<tensor_data(const tensor_data&)> m_preprocess;
    std::function<tensor_data(const tensor_data&)> m_postprocess;
    inference_stats m_stats;
};

// 批量推理管理器
class batch_inference_manager {
public:
    batch_inference_manager(size_t max_batch_size = 32);
    
    void add_request(const tensor_data& input, int id);
    std::vector<std::pair<int, tensor_data>> flush();
    size_t pending_count() const;

private:
    size_t m_max_batch;
    std::vector<std::pair<int, tensor_data>> m_pending;
};

struct inference_stats {
    int total_inferences = 0;
    double total_time_ms = 0.0;
    double avg_time_ms = 0.0;
    size_t total_bytes_processed = 0;
};
```

---

## 5.6 数据加载器 (`data_loader.h`)

### 5.6.1 dataset_base

```cpp
class dataset_base {
public:
    virtual ~dataset_base() = default;
    virtual size_t size() const = 0;
    virtual std::pair<tensor_data, tensor_data> get_item(size_t index) = 0;
    virtual tensor_shape input_shape() const = 0;
    virtual tensor_shape output_shape() const = 0;
};
```

### 5.6.2 memory_dataset

```cpp
class memory_dataset : public dataset_base {
public:
    memory_dataset(const tensor_data& X, const tensor_data& Y);
    
    size_t size() const override;
    std::pair<tensor_data, tensor_data> get_item(size_t index) override;
    tensor_shape input_shape() const override;
    tensor_shape output_shape() const override;
};
```

### 5.6.3 data_loader（PyTorch 风格迭代器）

```cpp
class data_loader {
public:
    data loader(std::shared_ptr<dataset_base> dataset,
                size_t batch_size = 32, bool shuffle = true);
    
    // 支持范围 for 迭代
    class iterator { ... };
    iterator begin();
    iterator end();
    
    size_t batch_count() const;
    size_t size() const;

private:
    std::shared_ptr<dataset_base> m_dataset;
    size_t m_batch_size;
    bool m_shuffle;
    std::vector<size_t> m_indices;  // 打乱后索引
};
```

### 5.6.4 dataset_loader（数据生成工具）

```cpp
class dataset_loader {
public:
    // CSV 文件加载
    static std::shared_ptr<memory_dataset> from_csv(
        const std::string& path, int label_column, bool has_header = true);
    
    // MNIST 数据集（CSV 格式）
    static std::shared_ptr<memory_dataset> load_mnist(
        const std::string& images_path, const std::string& labels_path);
    
    // 合成数据生成（用于测试）
    static std::shared_ptr<memory_dataset> make_xor(size_t samples = 1000);
    static std::shared_ptr<memory_dataset> make_spiral(size_t samples = 1000, int classes = 3);
    static std::shared_ptr<memory_dataset> make_regression(size_t samples = 1000, size_t features = 10);
    
    // 数据集切分
    static std::pair<memory_dataset, memory_dataset> train_test_split(
        const memory_dataset& dataset, float test_ratio = 0.2, bool shuffle = true);
};
```

---

## 5.7 指标模块 (`metrics.h`)

### 5.7.1 分类指标

```cpp
struct classification_metrics {
    float accuracy;
    float precision;            // macro average
    float recall;               // macro average
    float f1_score;             // macro average
    std::vector<float> per_class_precision;
    std::vector<float> per_class_recall;
    std::vector<float> per_class_f1;
    std::vector<std::vector<int>> confusion_matrix;  // [真实][预测]
    std::vector<float> top_k_accuracy;  // top-1, top-3, top-5
    
    static classification_metrics compute(
        const tensor_data& predicted, const tensor_data& target, int num_classes);
    
    std::string to_string() const;
};
```

### 5.7.2 回归指标

```cpp
struct regression_metrics {
    float mse;       // 均方误差
    float rmse;      // 均方根误差
    float mae;       // 平均绝对误差
    float r2;        // R² 决定系数
    
    static regression_metrics compute(
        const tensor_data& predicted, const tensor_data& target);
    
    std::string to_string() const;
};
```

### 5.7.3 metrics_aggregator

```cpp
class metrics_aggregator {
public:
    void update(const tensor_data& predicted, const tensor_data& target);
    classification_metrics compute_classification(int num_classes) const;
    regression_metrics compute_regression() const;
    void reset();

private:
    std::vector<tensor_data> m_all_predicted;
    std::vector<tensor_data> m_all_targets;
};
```

---

## 5.8 训练可视化 (`training_visualizer.h`)

```cpp
class training_visualizer {
public:
    // 折线图绘制（终端/控制台）
    static void plot_loss(const training_history& hist, int width = 60, int height = 15);
    static void plot_accuracy(const training_history& hist, int width = 60, int height = 15);
    static void plot_learning_rate(const training_history& hist, int width = 60, int height = 10);
    
    // 图表导出
    static std::string to_ascii_art(const std::vector<float>& data,
                                    int width, int height,
                                    const std::string& title = "",
                                    const std::string& y_label = "");
    
    // 集成展示
    static void show_summary(const training_history& hist);
};
```

---

## 5.9 训练配置类型 (`training_types.h`)

```cpp
enum class optimizer_type { SGD, ADAM, ADAMW };
enum class lr_scheduler_type { CONSTANT, STEP, EXPONENTIAL, COSINE, WARMUP_COSINE };

struct early_stopping_config {
    bool enabled = false;
    int patience = 10;
    float min_delta = 0.001f;
    bool restore_best_weights = true;
    
    bool on_epoch_end(float val_loss);
};

struct lr_scheduler_config {
    lr_scheduler_type type = lr_scheduler_type::CONSTANT;
    float gamma = 0.1f;           // STEP/EXPONENTIAL 衰减率
    int step_size = 30;           // STEP 步长（epoch）
    float eta_min = 0.0f;         // COSINE 最小 LR
    int T_max = 100;              // COSINE 周期
    int warmup_epochs = 5;        // WARMUP 预热 epoch 数
    float warmup_start_lr = 0.0f; // WARMUP 初始 LR
};

struct training_config {
    int epochs = 10;
    int batch_size = 32;
    float learning_rate = 0.001f;
    float validation_split = 0.0f;
    int verbosity = 1;
    bool shuffle = true;
    int num_workers = 1;                      // 数据加载线程数
    unsigned int seed = 42;
    
    // 子配置
    early_stopping_config early_stopping;
    lr_scheduler_config lr_scheduler;
    gradient_clipping grad_clip;
    
    // 扩展字段
    std::unordered_map<std::string, std::string> extra;
};

struct training_history {
    std::vector<float> train_loss;
    std::vector<float> val_loss;
    std::vector<float> train_accuracy;
    std::vector<float> val_accuracy;
    std::vector<float> learning_rates;
    int best_epoch = -1;
    float best_val_loss = std::numeric_limits<float>::max();
    float training_time_sec = 0.0f;
    training_config config;
};
```

---

## 5.10 YOLOv8 训练 API（train_batch）

### 5.10.1 架构概述

YOLOv8 训练采用 **train_loop + train_batch** 分层架构：

```
full_trainer::train_loop()          ← epoch 循环 + 流式 batch 加载 + 验证 + 日志
  └─ for each epoch:
       └─ for each batch (流式):
            yolo->train_batch(inputs, targets, lr)   ← 单 batch: forward→loss→backward→update
```

**设计原则**：
- `train_loop` 拥有 epoch 和 batch 循环，控制流式数据加载（防 OOM）
- `train_batch()` 是纯计算方法，不含 epoch 循环和 state 管理
- 旧 `train()` 接口保留（标记 deprecated），内部调 `train_batch()` 循环

### 5.10.2 train_batch API

```cpp
// 单 batch 训练（无 epoch 循环，无 state 管理）
train_result train_batch(
    const std::vector<std::vector<float>>& inputs,   // [batch_size] 个样本
    const std::vector<std::vector<float>>& targets,  // [batch_size] 个目标
    float learning_rate
);
```

**返回值 train_result 新增字段**：

| 字段 | 类型 | 说明 |
|------|------|------|
| `fwd_time_seconds` | float | 前向传播耗时 |
| `bwd_time_seconds` | float | 反向传播 + 权重更新耗时 |
| `total_time_seconds` | float | 总耗时（fwd + loss + bwd + update） |

**内部流程**：
```
1. 前向传播：forward_batch(inputs) → batch_predictions
2. 损失计算：compute_yolov8_loss_batch_with_raw() → loss + grads
3. 梯度裁剪：clip by max_grad_norm_
4. 反向传播：backward_dag(grads)
5. 权重更新：weight_update_dag(lr)
```

### 5.10.3 train_loop 流式架构

```cpp
// full_trainer::train_loop() 核心逻辑
for (int epoch = 0; epoch < cfg.epochs; ++epoch) {
    // 设置全局 epoch 信息（供日志显示）
    yolo->set_epoch_offset(epoch);
    yolo->set_epoch_display_total(cfg.epochs);
    yolo->set_current_epoch(epoch);

    // 流式 batch 训练
    for (size_t bi = 0; bi < dataset_size; bi += cfg.batch_size) {
        auto batch = streaming_ds.get(shuffled_indices[bi]);
        // 每个 batch 加载后刷新训练集预览（动态网格布局）
        core::image_save_router::draw_batch_preview(
            batch_inputs, batch_targets, cfg.img_size);
        res = yolo->train_batch(batch.inputs, batch.targets, current_lr);
        // 日志：[1/15] Epoch 1/6 loss=24.28 fwd=41.0s bwd=51.9s
    }

    // Epoch 汇总
    // 日志：Epoch 1/6 | avg_loss=... | 93.0s | lr=0.01
}
```

**Batch 预览（`image_save_router::draw_batch_preview`）**：

每个 batch 数据加载后、训练前，通过 `core::image_save_router::draw_batch_preview()` 在 OpenCV 窗口中动态展示当前 batch 的所有图片：

- 网格布局：根据 batch 实际图片数量 N 动态计算 `cols = ceil(sqrt(N))`，`rows = ceil(N / cols)`
- 窗口固定 640×640，灰色背景，每张图缩放到单元格大小
- 标注框跟随绘制（cls, cx, cy, w, h 归一化 → 像素坐标）
- OpenCV 不可用时静默跳过（`#ifdef USE_OPENCV`）

**状态管理**：
- `train_loop` 在 epoch 循环前设 `set_training_mode(true)`
- 循环后恢复 `set_training_mode(false)`
- `train_batch()` 不管理 state，由调用方负责

### 5.10.4 旧接口（deprecated）

```cpp
// [deprecated] 请改用 train_batch() + 外部 epoch 循环
[[deprecated("请使用 train_batch() + 外部 epoch 循环")]]
train_result train(inputs, targets, epochs, lr);

// [deprecated] 5 参数版本同理
[[deprecated("请使用 train_batch() + 外部 epoch 循环")]]
train_result train(train_inputs, train_targets, val_inputs, val_targets,
                   epochs, lr, batch_size, on_epoch_end, on_batch_end);
```

旧接口保留供 `network::fit()` 兼容调用，内部用 `#pragma warning` 抑制 deprecated 警告。

---

## 5.11 黑盒训练配置 (`full_training_config`)

`full_training_config` 是 `network::train_from_config()` 的输入参数，调用者只需设置此结构体，网络内部自行完成全部训练流程（数据加载、训练循环、验证、模型保存、可视化）。

```cpp
struct full_training_config {
    // === 数据集 ===
    std::string dataset_path;               // NDJSON 数据集文件路径
    bool download_images = true;            // 是否下载远程图像

    // === 模型 ===
    std::string yaml_path;                  // YOLOv8 YAML 配置文件路径
    std::string model_name = "yolov8";      // 模型名称（用于输出目录命名）

    // === 训练 ===
    int epochs = 50;                        // 训练轮数
    int batch_size = 16;                    // 批次大小
    float learning_rate = 0.01f;            // 学习率（官方默认 0.01）
    int max_samples = 0;                    // 最大训练样本数（0=不限制）
    int warmup_epochs = 0;                  // 学习率预热轮数（0=不预热）
    bool cosine_annealing = true;           // 是否启用余弦退火（false=固定学习率）
    float grad_clip_norm = 100.0f;          // 梯度裁剪阈值（0=禁用）

    // === 设备 ===
    std::string device = "cpu";             // 设备："cpu" / "rhi-dx12" / "rhi-gl"

    // === 后处理（推理） ===
    float conf_threshold = 0.25f;           // 置信度阈值
    float iou_threshold = 0.45f;            // NMS IoU 阈值
    int max_detections = 300;               // 最大检测数（Top-K，0=不限制）

    // === 验证 ===
    int validation_freq = 5;                // 验证间隔（每 N 轮验证一次，0=不验证）
    int val_images = 0;                     // 验证图片数量（0=自动随机抽取）

    // === 输出 ===
    int num_classes = 0;                    // 类别数（由 YAML 的 nc 动态设置，0=未设置）
    std::string output_dir;                 // 输出目录（空=自动）

    // === 模型保存 ===
    save_format model_format = save_format::AUTO;           // 默认保存格式（AUTO=根据网络类型自动选择）
    std::vector<save_format> save_formats;                  // 额外保存格式列表（支持多格式同时保存）
};
```

### 模型保存格式

| 格式 | 扩展名 | 说明 |
|------|--------|------|
| `AUTO` | - | 自动解析：YOLOv8→.onnx，其他→.json（`resolve_auto_save_format`） |
| `ONNX` | `.onnx` | ONNX 格式（魔数+版本+元数据[含config结构]+权重二进制，自包含） |
| `JSON` | `.json` | json 主文件（元数据 + 结构 config + 权重引用）+ 伴生 `.weights.bin`（`model_serializer::save_weights_binary` 二进制权重） |
| `BINARY` | `.bin` | 二进制格式（复合网络走 json 伴生 .weights.bin 路径） |

**黑盒训练器保存规则**（`full_trainer::train_loop`）：
- `cfg.model_format` 为 `AUTO` 时按网络类型解析：YOLOv8→`.onnx`，其他→`.json`。
- 保存格式列表 = 主格式 + `cfg.save_formats`（去重；`ALL` 展开为 JSON+ONNX）。
- 训练产出：`{model_name}_best.{ext}` / `{model_name}_final.{ext}`（每种配置格式各一份），保存于 `res/models/{model_name}/`。

**YOLOv8 .onnx 文件格式**:
```
┌─────────────────────────────────┐
│  Magic: ONNX (4 bytes)          │
├─────────────────────────────────┤
│  Version (4 bytes)              │
├─────────────────────────────────┤
│  Metadata Length (8 bytes)      │
├─────────────────────────────────┤
│  Metadata JSON:                 │
│  - model_type: "yolov8"         │
│  - num_classes, input_size      │
│  - num_layers, parameter_count  │
│  - config: 网络结构(backbone/head)│ ← 自包含：加载时无需外部 YAML
├─────────────────────────────────┤
│  Parameter Count (8 bytes)      │
├─────────────────────────────────┤
│  Weight Data (binary float)     │
└─────────────────────────────────┘
```

**YOLOv8 .json 文件格式**（AI 模块原生 `model_serializer` 特化）:
```
model.json                     model.weights.bin（伴生）
┌─────────────────────────┐   ┌──────────────────────┐
│ type/num_classes/输入尺寸 │   │ Magic: MLWT          │
│ config: 网络结构          │   │ Version: 1           │
│ weights_file: 引用        │   │ ModelType: "yolov8"  │
└─────────────────────────┘   │ ParameterCount        │
                              │ Weight Data (float)   │
                              └──────────────────────┘
```

### 学习率调度器选择逻辑

```cpp
if (warmup_epochs > 0 && cosine_annealing)  → LINEAR_WARMUP（预热 + 余弦退火）
else if (warmup_epochs > 0)                 → WARMUP_CONSTANT（预热 + 固定学习率）
else if (cosine_annealing)                  → COSINE（纯余弦退火）
else                                        → CONSTANT（固定学习率）
```

### Loss 归一化

`compute_yolov8_loss_batch_with_raw` 返回 `Σ(per_sample_loss) / actual_samples`，
其中 `actual_samples` 是实际加载的样本数（大批次尾部 `cur_bs < batch_size`）。
梯度同样除以 `actual_samples`，单/多样本调用路径一致。

---

## 5.12 模型序列化 (`model_io.h`)

### 5.11.1 model_serializer

```cpp
class model_serializer {
public:
    // JSON 序列化
    static bool save_json(const network_base& net, const std::string& path);
    static bool load_json(network_base& net, const std::string& path);
    static json to_json(const network_base& net);
    static bool from_json(network_base& net, const json& j);
    
    // 二进制序列化
    static bool save_binary(const network_base& net, const std::string& path);
    static bool load_binary(network_base& net, const std::string& path);
    
    // 检查点（包含优化器状态）
    static bool save_checkpoint(const network_base& net, const optimizer_base* opt,
                                const training_history& hist, const std::string& path);
    static bool load_checkpoint(network_base& net, optimizer_base* opt,
                                training_history& hist, const std::string& path);
    
    // 版本检测
    static bool is_compatible(const std::string& path);
    static std::string get_format_version();
};
```

### 5.11.2 model_exporter

```cpp
class model_exporter {
public:
    // JSON 导出（结构 + 权重）
    static bool export_json(const network_base& net, const std::string& path);
    
    // 纯权重导出（不包含结构）
    static bool export_weights(const network_base& net, const std::string& path);
    static bool import_weights(network_base& net, const std::string& path);
    
    // ONNX 导出（已实现：魔数+版本+JSON元数据+扁平化权重）
    static result<void> export_onnx(const std::string& path,
        const std::vector<std::vector<float>>& weights,
        const std::vector<std::vector<float>>& biases,
        const model_metadata& metadata);
    
    // 模型格式转换
    static bool convert(const std::string& src_path, const std::string& dst_path,
                        const std::string& format);
};
```

### 5.11.3 model_manager

```cpp
class model_manager {
public:
    // 模型注册与版本控制
    bool register_model(const std::string& name, const std::string& path);
    bool load_latest(const std::string& name, network_base& net);
    std::vector<std::string> list_versions(const std::string& name) const;
    
    // 模型比较
    struct model_diff {
        std::vector<std::string> added_layers;
        std::vector<std::string> removed_layers;
        std::vector<std::string> modified_layers;
        double weight_change_norm;
    };
    model_diff compare(const network_base& a, const network_base& b);
};
```

### JSON 格式规范

```json
{
    "format_version": "1.0",
    "model": {
        "name": "mlp",
        "metadata": {
            "framework": "My_lib",
            "version": "1.0.0",
            "timestamp": "2026-06-18T10:00:00",
            "description": "3-layer MLP for XOR"
        },
        "architecture": {
            "input_shape": [3],
            "output_shape": [2],
            "layers": [
                {
                    "type": "dense",
                    "fan_in": 3,
                    "fan_out": 64,
                    "activation": "RELU"
                },
                {
                    "type": "dense",
                    "fan_in": 64,
                    "fan_out": 32,
                    "activation": "RELU"
                },
                {
                    "type": "dense",
                    "fan_in": 32,
                    "fan_out": 2,
                    "activation": "SIGMOID"
                }
            ]
        },
        "weights": {
            "layer_0_weight": [[...]],
            "layer_0_bias": [...],
            "layer_1_weight": [[...]],
            "layer_1_bias": [...],
            "layer_2_weight": [[...]],
            "layer_2_bias": [...]
        }
    }
}
```

---

## 5.13 YOLOv8 训练 Loss 说明

### 当前实现（v1.13.2+）

YOLOv8 训练的 Loss 计算使用 **统一 decode+loss 流程**，位于 `detect_head.h::compute_yolov8_loss_with_raw()`。

**当前方案**：完整 CIoU + BCE + DFL 多任务损失 + TaskAlignedAssigner

```cpp
// 统一损失计算（替代旧的两阶段 decode + MSE）
// actual_samples: 实际加载样本数（大批次尾部可能 < batch_size）
float batch_loss = layers::detect_head::compute_yolov8_loss_batch_with_raw(
    batch_predictions,       // forward_training 原始特征图
    detect_input_shapes,     // 三尺度形状
    detect_strides,          // [8, 16, 32]
    num_classes_,
    detect_reg_max,          // 16
    batch_targets,
    current_box_weight,      // 动态权重（warmup 1.0→7.5）
    current_cls_weight,      // 1.0
    current_dfl_weight,      // 1.5
    batch_grads,
    loss_cfg.small_obj_cfg,
    actual_samples           // 实际加载样本数（默认 0 = 用 batch_raw_output.size()）
);
// 返回值: Σ(per_sample_loss) / actual_samples（per-sample 平均）
// 梯度: batch_grad[i] 同样除以 actual_samples
```

**核心组件**：

| 组件 | 说明 | 位置 |
|------|------|------|
| TaskAlignedAssigner | Top-K=13，`sqrt(IoU × cls_score)` 对齐度，归一化权重 | `target_assigner.h` |
| `ciou_loss()` | 完整 CIoU 梯度（含 αv 宽高比链式求导） | `detect_head.h:366-421` |
| `bce_loss()` | Sigmoid + BCE 二分类损失 | `detect_head.h:463-469` |
| `dfl_loss()` | Softmax + Dirac Delta CE 分布训练 | `detect_head.h:425-460` |

### 数据流

```
forward_training() → raw feature map (3 scales flat concat)
  ↓ compute_yolov8_loss_raw()
  ├── decode DFL → [x1,y1,x2,y2] + class scores  (内部 decode)
  ├── TaskAlignedAssigner (Top-K 分配正负样本)
  ├── CIoU loss (完整梯度链式回传至 DFL logits)
  ├── DFL loss (目标偏移→分布 CE)
  └── BCE loss (sigmoid + BCE)
  ↓
grad on raw_output (直写，尺寸匹配 detect::backward)
```

### Loss 结构

```
total_loss = box_weight * mean(ciou * wf * weight_taa)
           + dfl_weight * mean(dfl * wf * weight_taa)
           + cls_weight * mean(bce) / total_anchors
```

- **box_weight**: 动态调度（warmup 10 epoch 从 1.0→7.5）
- **dfl_weight**: 固定 1.5
- **cls_weight**: 固定 1.0
- **wf**: 小目标增强（<32px 则 1.5x）
- **weight_taa**: TaskAlignedAssigner 样本权重（Σ=1）

### Loss 值范围

- **初始训练阶段**：通常在 5-15 范围内（含 box_weight=7.5）
- **收敛后**：应在 0.1-1.0 范围内
- **验证 Loss**：使用与训练相同的损失函数，直接可比

### 梯度归一化

- Box/DFL 梯度：除以 `num_pos`（正样本数）
- Cls 梯度：除以 `total_anchors`（全部 anchor 数）
- CIoU 梯度通过链式求导回传至 DFL logits：

```
loss → CIoU → (cx,cy,w,h) → (x1,y1,x2,y2) → DFL offset → DFL logit
                                                          ↘ d(logit) = softmax(k) * (k - decoded_val)
 ```

### 历史版本

| 版本 | 方案 | 问题 |
|------|------|------|
| < v1.5.0 | 逐元素 MSE | DFL 不训练、分配简单、验证不可比 |
| v1.5.0+ | CIoU + BCE + DFL + TAA | 上述问题全部修复 |

### 注意事项

- **并发控制层不可修改**：线程池、调度器、底层算子保持原样
- **梯度计算一致性**：Loss 梯度使用链式求导从 box 坐标→DFL logits
- **数值稳定性**：`dfl_loss()` 内已添加 `std::clamp()` 防止 log(0)
```
