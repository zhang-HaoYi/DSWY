# 第七章 高级开发指南

---

## 7.1 自定义网络层

通过继承 `layer_base` 并实现其接口，可以添加自定义网络层。

### 7.1.1 示例：自定义 layer_base 子类

```cpp
#include <AI/network/core/tensor.h>
#include <AI/network/api/network_base.h>

class my_custom_layer : public layer_base {
public:
    my_custom_layer(size_t input_dim, size_t hidden_dim)
        : m_input_dim(input_dim), m_hidden_dim(hidden_dim) {
        m_weights = tensor_data({input_dim, hidden_dim});
        m_weights.randomize(0.0f, 0.01f);
        m_bias = tensor_data({hidden_dim}, 0.0f);
    }
    
    tensor_data& forward(const tensor_data& input) override {
        m_input_cache = input;
        m_output_cache = input.matmul(m_weights);
        m_output_cache = m_output_cache + m_bias;
        // 自定义激活: squared relu
        for (size_t i = 0; i < m_output_cache.size(); ++i) {
            float val = m_output_cache.data()[i];
            m_output_cache.data()[i] = val > 0 ? val * val : 0.0f;
        }
        return m_output_cache;
    }
    
    tensor_data& backward(const tensor_data& grad_output, float lr) override {
        // 手动梯度计算
        tensor_data grad_activation(m_output_cache.shape());
        for (size_t i = 0; i < m_output_cache.size(); ++i) {
            float val = m_output_cache.data()[i];
            grad_activation.data()[i] = val > 0 ? 2.0f * std::sqrt(val) : 0.0f;
        }
        tensor_data grad = grad_output * grad_activation;
        
        m_weight_grad = m_input_cache.transpose().matmul(grad);
        m_bias_grad = grad;
        
        // 更新权重
        for (size_t i = 0; i < m_weights.size(); ++i)
            m_weights.data()[i] -= lr * m_weight_grad.data()[i];
        for (size_t i = 0; i < m_bias.size(); ++i)
            m_bias.data()[i] -= lr * m_bias_grad.data()[i];
        
        // 反向传播梯度
        m_grad_input = grad.matmul(m_weights.transpose());
        return m_grad_input;
    }
    
    size_t param_count() const override {
        return m_input_dim * m_hidden_dim + m_hidden_dim;
    }
    
    json to_json() const override { /* ... */ }
    bool from_json(const json& j) override { /* ... */ }
    std::string layer_type() const override { return "my_custom"; }
    
private:
    size_t m_input_dim, m_hidden_dim;
    tensor_data m_weights, m_bias;
    tensor_data m_weight_grad, m_bias_grad;
    tensor_data m_input_cache, m_output_cache, m_grad_input;
};
```

### 7.1.2 集成到 native_network

```cpp
// 在 native_network 中添加自定义层：
void native_network::add_custom_layer(size_t input_dim, size_t hidden_dim) {
    m_impl.add_layer(std::make_unique<my_custom_layer>(input_dim, hidden_dim));
}

// 或直接使用 network_base 接口：
net.base()->add_layer(std::make_unique<my_custom_layer>(128, 64));
```

---

## 7.2 自定义数据集

### 7.2.1 继承 dataset_base

```cpp
class image_folder_dataset : public dataset_base {
public:
    image_folder_dataset(const std::string& folder_path) {
        // 扫描文件夹，加载图片路径和标签
        for (const auto& entry : std::filesystem::directory_iterator(folder_path)) {
            if (entry.path().extension() == ".jpg") {
                m_images.push_back(entry.path().string());
                m_labels.push_back(extract_label(entry.path()));
            }
        }
    }
    
    size_t size() const override { return m_images.size(); }
    
    std::pair<tensor_data, tensor_data> get_item(size_t index) override {
        // 按需加载图片（避免内存爆炸）
        auto img = load_image(m_images[index]);  // 自定义图片加载
        auto label = one_hot(m_labels[index], 10);
        return {img, label};
    }
    
    tensor_shape input_shape() const override { return {3, 224, 224}; }
    tensor_shape output_shape() const override { return {10}; }

private:
    std::vector<std::string> m_images;
    std::vector<int> m_labels;
};
```

### 7.2.2 使用自定义数据集

```cpp
auto dataset = std::make_shared<image_folder_dataset>("data/train");
data_loader loader(dataset, 32, true);

// PyTorch 风格迭代
for (auto& [batch_X, batch_Y] : loader) {
    // batch_X.shape: [32, 3, 224, 224]
    // batch_Y.shape: [32, 10]
}
```

---

## 7.3 注册自定义网络类型

### 7.3.1 实现自定义 network_base

```cpp
class my_cnn_network : public network_base {
public:
    void add_layer(std::unique_ptr<layer_base> layer) override {
        m_layers.push_back(std::move(layer));
    }
    
    tensor_data& forward(const tensor_data& input) override {
        m_current = const_cast<tensor_data&>(&input);
        for (auto& layer : m_layers)
            m_current = &layer->forward(*m_current);
        return *m_current;
    }
    
    void backward(const tensor_data& grad_output) override {
        tensor_data* grad = const_cast<tensor_data*>(&grad_output);
        for (auto it = m_layers.rbegin(); it != m_layers.rend(); ++it)
            grad = &(*it)->backward(*grad, m_current_lr);
    }
    
    // ... 实现其余接口
    
    std::string name() const override { return "my_cnn"; }

private:
    std::vector<std::unique_ptr<layer_base>> m_layers;
    tensor_data* m_current = nullptr;
    float m_current_lr = 0.001f;
};

// 注册到工厂
REGISTER_NETWORK(my_cnn, my_cnn_network);
```

### 7.3.2 使用

```cpp
// 从工厂创建
auto net = network_factory::instance().create("my_cnn");

// 或通过统一 API（需扩展 network_builder）
```

---

## 7.4 模型 Checkpoint 与恢复训练

### 7.4.1 保存 Checkpoint

```cpp
auto& serializer = model_serializer::save_checkpoint(
    *net.base(),          // 网络
    &optimizer,           // 优化器状态（动量/二阶矩等）
    history,              // 训练历史
    "checkpoint_epoch_50.json"
);
```

### 7.4.2 恢复训练

```cpp
network net;  // 先构建网络

// 从 checkpoint 恢复
training_history hist;
std::unique_ptr<optimizer_base> opt = std::make_unique<adam_optimizer>(0.001);

model_serializer::load_checkpoint(
    *net.base(), opt.get(), hist, "checkpoint_epoch_50.json"
);

// 继续训练
training_config cfg;
cfg.epochs = 100;  // 剩余 epoch
hist = net.fit(X, Y, cfg);  // 会追加到已加载的 history 吗？注意：目前是全新返回
```

**注意**: 当前 `network::fit()` 返回新的 `training_history`。如需追加，需手动合并：

```cpp
auto new_hist = net.fit(X, Y, cfg);
hist.train_loss.insert(hist.train_loss.end(),
    new_hist.train_loss.begin(), new_hist.train_loss.end());
// ... 合并其他字段
```

---

## 7.5 批量推理

```cpp
inference_engine engine;
engine.set_network(std::make_shared<native_network>(...));

batch_inference_manager manager(64);  // 最大 batch 64

// 添加请求
for (int i = 0; i < 1000; ++i) {
    tensor_data input({1, 784});
    // ... 填充数据 ...
    manager.add_request(input, i);
}

// 批量执行
while (manager.pending_count() > 0) {
    auto batch = manager.flush();
    // batch 可能小于 max_batch_size
    if (!batch.empty()) {
        // 拼成 batch tensor
        auto [ids, outputs] = process_batch(engine, batch);
    }
}
```

---

## 7.6 训练可视化

### 7.6.1 终端实时绘图

```cpp
training_history hist;

// 训练前注册回调
trainer.set_epoch_callback([&hist](int epoch, const training_history& h) {
    // 每个 epoch 结束时绘制
    if (epoch % 10 == 0) {
        system("cls");  // 清屏
        training_visualizer::plot_loss(h);
        training_visualizer::plot_accuracy(h);
    }
});

hist = trainer.train(net, X, Y, cfg);

// 训练结束后完整展示
training_visualizer::show_summary(hist);
```

---

## 7.7 GPU/CPU 混合精度

GPU 加速可在运行时动态切换：

```cpp
// 全局 GPU 控制
if (gpu_backend::instance().is_available()) {
    gpu_backend::instance().initialize();
} else {
    std::cerr << "GPU 不可用，使用 CPU\n";
}

// 逐层 GPU 控制
dense_layer layer(128, 64, activation::RELU);
layer.init_weights();

if (use_gpu) {
    layer.to_gpu();
} else {
    layer.to_cpu();
}
```

---

## 7.8 并行训练加速

### 7.8.1 两级并行架构

YOLOv8 训练采用**批次级 + 通道级**两级并行：

```
第一级：批次并行（samples × batch_size）
  batch_size=5 → 5个样本同时 forward（线程池提交）

第二级：计算并行（通道级 GEMM 拆分）
  每个样本的 Conv forward → 按输出通道分给 N 个线程
  N = max(1, hardware_concurrency / batch_size)

  例：out_channels=64, 线程池=32, batch_size=5
  → N=6, 每线程算 ~11 个通道的 GEMM
  → 5样本 × 6线程 = 30 并行任务（打满32核）
```

### 7.8.2 Conv 通道级并行

```cpp
// forward_to 按输出通道切片并行 GEMM
void conv2d_layer::forward_to(
    const std::vector<float>& batch_input, int batch_size,
    std::vector<float>& external_output,
    std::vector<float>& external_col_buffer,
    int num_threads = 1  // 通道级并行线程数
);

// backward 权重梯度 GEMM 按输出通道切片并行
void conv2d_layer::backward(
    const std::vector<float>& dout, std::vector<float>* din,
    int batch_size, int num_threads = 1
);
```

**并行策略**：
- im2col 只做一次（所有线程共享只读）
- 权重矩阵 `[out_channels, col_rows]` 按行切片 → 连续内存无竞争
- 输出矩阵 `[out_channels, spatial]` 按行切片 → 每线程写不同区域
- `out_channels < num_threads * 4` 时自动退化为串行
- backward 权重梯度 GEMM 同样按通道并行，`dw` 按行写不同区域无竞争
- 全部走线程池 `pool.submit()`，不直接创建 `std::thread`

### 7.8.3 并行权重更新

```cpp
// 训练循环中23层 update_weights 并行提交到线程池
std::vector<thread::task_token<void>> weight_tokens;
for (auto& lyr : layers_) {
    if (lyr.type == layer_type::CONV) {
        auto conv = std::static_pointer_cast<conv2d_layer>(lyr.layer_ptr);
        weight_tokens.push_back(pool.submit([conv, lr]() {
            conv->update_weights(lr);
        }));
    } else if (lyr.type == layer_type::C2F) {
        auto c2f = std::static_pointer_cast<c2f_layer>(lyr.layer_ptr);
        weight_tokens.push_back(pool.submit([c2f, lr]() {
            c2f->update_weights(lr);
        }));
    }
}
for (auto& t : weight_tokens) t.get();
```

### 7.8.4 线程数自适应

```cpp
// 网络层自动计算通道并行线程数
auto& pool = thread::get_pool();
int total_threads = pool.is_initialized()
    ? static_cast<int>(std::thread::hardware_concurrency()) : 1;
int conv_threads = std::max(1, total_threads / std::max(1, batch_size));

// 反向传播用全部线程（串行逐样本，但每层 GEMM 按通道并行）
int bw_num_threads = static_cast<int>(std::thread::hardware_concurrency());
```

### 7.8.5 并行安全要求

并行 forward 路径中的关键约束：
- **`forward_to` 不写成员变量**：所有层（Conv/C2f/SPPF/Upsample）的 `forward_to` 只写外部缓冲区，不碰 `input_`/`output_` 等成员 → 多线程安全
- **`set_input_shapes` 只在初始化调用**：CONCAT/DETECT 的 shapes 在 `compute_layer_shapes()` 时一次性设好，并行 forward 只读 → 无竞争
- **`detect_head::forward_training` 不写成员变量**：并行 forward 时多个样本同时调用，不写 `feature_map_sizes_`/`training_output_` → 无竞争。backward 改用 `input_shapes_` 直接计算
- **backward 串行**：C2f/SPPF 的 backward 会修改内部 conv 的成员变量，无法并行多个样本 → 保持串行
- **weight update 每层独立**：不同层的 `update_weights` 修改不同对象 → 无竞争

**多 GPU 训练**（预留，当前尚未实现）：

```cpp
// 未来可能的 API：
// data_parallel_trainer ddp_trainer;
// ddp_trainer.train(net, dataset, cfg, num_gpus=2);
```

---

## 7.9 调试与诊断

### 7.9.1 梯度 NaN 检测

```cpp
void debug_check_gradients(const network_base& net) {
    for (auto* param : net.parameters()) {
        for (size_t i = 0; i < param->size(); ++i) {
            if (std::isnan(param->data()[i])) {
                throw network_error(network_error_code::GRADIENT_NAN,
                    "NaN detected in gradient");
            }
        }
    }
}
```

### 7.9.2 中间层输出检查

```cpp
// 在 native_network 中添加调试回调
void native_network::set_layer_callback(
    std::function<void(int idx, const std::string& type,
                       const tensor_data& output)> cb) {
    m_layer_cb = std::move(cb);
}

// 在 forward 中调用
for (int i = 0; i < m_layers.size(); ++i) {
    auto& output = m_layers[i]->forward(current_input);
    if (m_layer_cb) m_layer_cb(i, m_layers[i]->layer_type(), output);
    current_input = output;
}
```

---

## 7.10 指标聚合与早停

### 7.10.1 自定义早停策略

```cpp
class custom_early_stopping {
public:
    custom_early_stopping(int patience, float min_delta, float target_loss)
        : m_patience(patience), m_min_delta(min_delta), m_target_loss(target_loss) {}
    
    bool on_epoch_end(float val_loss) {
        if (val_loss < m_target_loss) {
            std::cout << "达到目标 loss，提前停止\n";
            return true;
        }
        
        if (val_loss < m_best_loss - m_min_delta) {
            m_best_loss = val_loss;
            m_wait = 0;
        } else {
            ++m_wait;
        }
        
        if (m_wait >= m_patience) {
            std::cout << "早停触发: " << m_patience
                      << " epochs 无改善\n";
            return true;
        }
        return false;
    }

private:
    float m_best_loss = std::numeric_limits<float>::max();
    int m_wait = 0;
    int m_patience;
    float m_min_delta;
    float m_target_loss;
};
```

### 7.10.2 组合多个指标

```cpp
class metrics_collector {
public:
    void update(const tensor_data& pred, const tensor_data& target) {
        m_aggregator.update(pred, target);
    }
    
    classification_metrics get_classification(int num_classes) {
        auto cm = m_aggregator.compute_classification(num_classes);
        // 额外记录
        m_history.push_back(cm.accuracy);
        return cm;
    }
    
    // 检查精度是否已收敛
    bool has_converged(float threshold = 0.001f, int window = 10) {
        if (m_history.size() < size_t(window + 1)) return false;
        float recent_avg = std::accumulate(
            m_history.end() - window, m_history.end(), 0.0f) / window;
        float older_avg = std::accumulate(
            m_history.end() - 2 * window, m_history.end() - window, 0.0f) / window;
        return std::abs(recent_avg - older_avg) < threshold;
    }

private:
    metrics_aggregator m_aggregator;
    std::vector<float> m_history;
};
```

---

## 7.11 序列化扩展

### 7.11.1 自定义序列化格式

```cpp
// 添加自定义格式导出器
class my_custom_exporter {
public:
    static bool export_hdf5(const network_base& net, const std::string& path) {
        // HDF5 格式导出
        return false;  // 待实现
    }
    
    static bool export_protobuf(const network_base& net, const std::string& path) {
        // Protocol Buffers 格式导出
        return false;  // 待实现
    }
};
```

### 7.11.2 模型版本兼容性

```cpp
// 模型文件包含 format_version 字段
// model_serializer 当加载不兼容版本时抛异常：
if (!is_compatible(path)) {
    throw network_error(network_error_code::LOAD_FAILED,
        "模型格式版本不兼容，需要格式 v" + get_format_version());
}
```

---

## 7.12 调试模式

编译时切换：

```cmake
# CMake
target_compile_definitions(mylib_AI PRIVATE MYLIB_NETWORK_DEBUG)
```

```cpp
#ifdef MYLIB_NETWORK_DEBUG
    #define NET_DEBUG_LOG(msg) std::cerr << "[NET_DEBUG] " << msg << "\n"
    #define NET_ASSERT_SHAPE(tensor, expected) \
        if (tensor.shape() != expected) { \
            throw network_error(network_error_code::SHAPE_MISMATCH, \
                #tensor "形状不匹配"); \
        }
#else
    #define NET_DEBUG_LOG(msg) ((void)0)
    #define NET_ASSERT_SHAPE(tensor, expected) ((void)0)
#endif
```

---

## 7.13 DAG 调度最佳实践

### 7.13.1 新增 DAG 节点

为新层类型添加 DAG 支持的步骤：

1. **forward 注册**：在 `register_dag_forward_xxx()` 中调用 `dag_scheduler_.set_node_fn(li, prepare_fn, subtask_fn, num_subtasks)`
2. **backward 注册**：在 `backward_dag()` 的 switch-case 中注册 backward 节点
3. **梯度路由**：backward 函数必须使用 `route_gradient_to_prereqs(li, batch_size, grad_input)` 三参数重载，直接传 grad_input 路由

```cpp
// forward 注册示例
dag_scheduler_.set_node_fn(li,
    [this, layer, li, &layer_outputs, batch_size](int) {
        // prepare_fn: 收集输入
        auto input = collect_layer_input(layer, li, layer_outputs);
    },
    [this, layer, li, &layer_outputs, batch_size](int slice_id, int total) {
        // subtask_fn: 执行计算
        int b0 = slice_id * batch_size / total;
        int b1 = (slice_id + 1) * batch_size / total;
        layer->forward_batch_slice(input, output, batch_size, b0, b1);
    },
    num_subtasks);

// backward 注册示例
dag_scheduler_.set_node_fn(li,
    [this, layer, li, batch_size](int) {
        std::vector<float> dout = collect_backward_gradient(li, batch_size);
        std::vector<float> grad_input;
        layer->backward(dout, grad_input, batch_size);
        // ✅ 直接传 grad_input 路由，不写 grad_buffers_[li]
        route_gradient_to_prereqs(li, batch_size, grad_input);
    },
    nullptr, 0);
```

### 7.13.2 梯度缓冲区管理

- `grad_buffers_[li]` 仅用于 `collect_backward_gradient()` 读取消费者梯度
- backward 函数**不要**写 `grad_buffers_[li]`，否则后续消费者的梯度会被覆盖
- 使用 `route_gradient_to_prereqs(li, batch_size, grad)` 三参数重载直接路由

### 7.13.3 负载感知切片

```cpp
// 根据当前 intra-op 堆积动态调整切片数
auto& sched = AI::network::core::ai_scheduler::get_instance();
int slices = sched.bitmap().decide_subtask_count(out_channels);
// out_channels < num_threads * 4 时自动退回串行
```

### 7.13.4 避免线程池调度开销

- `scheduler.submit_intra()` 有微秒级开销（lambda 堆分配 + mutex + condition_variable）
- 小 workload（out_channels < 64, spatial < 32×32）不要使用通道级并行
- DAG 算子间并行已足够，不要在 `forward_cpu` 内部再加 `submit_intra`
