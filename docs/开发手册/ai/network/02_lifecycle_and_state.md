# 第二章 生命周期与状态管理

## 2.1 总体生命周期

AI/network 模块的对象生命周期分为四个阶段：

```
构建阶段 ──► 初始化阶段 ──► 运行阶段 ──► 销毁阶段
  注册        配置/创建    训练/推理/持久化   清理
```

---

## 2.2 network 对象生命周期

### 2.2.1 构建 (Construction)

`AI::network::network` 通过两种方式创建：

**方式一：静态工厂加载**
```cpp
network net = network::load("model.json");
// 内部: network_factory -> create("mlp") -> native_network -> from_json()
```

**方式二：链式构建器**
```cpp
network net = network::build(3, 2)  // 创建 builder，指定输入/输出维度
    .add_dense(64, activation::RELU)     // 添加全连接层
    .add_dense(32, activation::RELU)
    .add_dense(2, activation::SIGMOID)
    .configure(optimizer::ADAM, loss::BCE, 0.001);  // 配置优化器
// 构建器内部: make_unique<native_network> -> 添加层 -> 初始化权重
```

**状态转换**:

```
[未构建] ──► build(N,M) ──► [构建中] ──► add_dense()*n ──► [已配置]
               │                                               │
               │ configure(...)                                │ configure(...)
               ▼                                               ▼
           [就绪] ─────────────────────────────────────────► [就绪]
```

### 2.2.2 配置 (Configuration)

在 `configure()` 调用前调用 `fit()`/`predict()` 是未定义行为。配置状态通过 `training_config` 结构体传递：

```cpp
struct training_config {
    int epochs = 10;
    int batch_size = 32;
    float learning_rate = 0.001f;
    float validation_split = 0.0f;       // 验证集比例
    int verbosity = 1;                   // 日志详细度
    early_stopping_config early_stopping; // 早停配置
    lr_scheduler_config lr_scheduler;     // LR 调度器配置
    // ...
};
```

### 2.2.3 训练 (Training)

训练由 `trainer` 类管理，`network::fit()` 是高层入口：

```cpp
training_history hist = net.fit(X, Y, cfg);
// 内部流程:
// 1. trainer.initialize(net_base, cfg)
// 2. for epoch in 0..epochs:
//    a. lr_scheduler.on_epoch_begin(epoch)
//    b. data_loader.shuffle() + 分批
//    c. for each batch: forward -> loss -> backward -> optimizer.update
//    d. 验证集评估
//    e. early_stopping.on_epoch_end(val_loss)
//    f. 记录 history
// 3. return history
```

**训练中间可以调用 `save()`**（建议 checkpoint 模式）。

### 2.2.3.1 YOLOv8 DAG 训练流程

YOLOv8 训练使用 DAG 调度器实现三阶段全并行：

```
for each batch:
    1. forward_batch()     ← DAG 并行：算子间并行 + 算子内通道级并行
    2. backward_dag()      ← DAG 并行：反向依赖图调度
    3. weight_update_dag() ← DAG 并行：所有层独立并行更新
```

每个阶段的内部流程：
1. `dag_scheduler_.reset()` → `dag_scheduler_.init(nodes, deps)` → 注册节点 → `execute()` → `wait()`
2. forward：prepare_fn 收集输入 → subtask_fn 按 batch 分片并行
3. backward：收集消费者梯度 → 计算 grad_input → 路由到前置层
4. weight_update：按输出通道切片并行更新权重

关键约束：backward 的梯度路由必须使用三参数重载 `route_gradient_to_prereqs(li, batch_size, grad_input)`，避免 grad_buffers_ 覆盖。

### 2.2.4 推理 (Inference)

```cpp
tensor_data output = net.predict(input);
// 内部:
// 1. inference_engine.preprocess(input) — 可选
// 2. network_base.forward(input)
// 3. inference_engine.postprocess(output) — 可选
// 4. 记录 inference_stats
```

推理不会修改网络权重，是 const 语义（但当前接口未强制 const）。

### 2.2.5 序列化 (Serialization)

`network_base` 定义持久化虚方法：

```cpp
class network_base {
public:
    virtual void save(const std::string& path) const = 0;
    virtual bool load(const std::string& path) = 0;
    virtual json to_json() const = 0;
    virtual bool from_json(const json& j) = 0;
};
```

`model_io` 提供额外的序列化工具：

| 功能 | 类 | 格式 |
|------|-----|------|
| 标准 JSON 序列化 | `model_serializer` | JSON (可读) |
| 二进制序列化 | `model_serializer` | Binary (紧凑) |
| 检查点 (含优化器状态) | `model_serializer` | Binary + JSON |
| ONNX 导出 | `model_exporter` | ONNX protobuf |
| 模型管理 | `model_manager` | 版本控制/对比 |

### 2.2.6 销毁 (Destruction)

```cpp
// network 析构时:
// 1. 析构 network_base (unique_ptr)
// 2. native_network 析构时先释放 GPU 资源 (gpu_layer_data)
// 3. ann_network 析构时释放所有层
// 4. 各层析构确保释放 tensor_data (引用计数归零)
```

注意：GPU 缓冲区 (`gpu_buffer`) 通过 RHI 资源系统管理，必须在 RHI device 销毁前释放。确保 `gpu_compute_manager::instance().shutdown()` 在程序退出前调用。

---

## 2.3 网络层生命周期

### 2.3.1 统一 dense_layer

`dense_layer` 是 CPU/GPU 双后端的统一层实现：

```cpp
class dense_layer {
    tensor_data m_weights;          // 权重 [fan_in, fan_out]
    tensor_data m_bias;             // 偏置 [fan_out]
    tensor_data m_input_cache;      // 前向缓存的输入（用于反向传播）
    tensor_data m_output_cache;     // 前向缓存的输出
    activation m_activation;        // 激活函数类型
    
    // GPU 数据（可选）
    std::shared_ptr<gpu_layer_data> m_gpu_data;
    
public:
    dense_layer(size_t fan_in, size_t fan_out, activation act);
    
    // 前向/反向传播
    tensor_data& forward(const tensor_data& input);
    tensor_data& backward(const tensor_data& grad_output, float lr);
    
    // 权重初始化
    void init_weights(weight_init_type type = weight_init_type::XAVIER);
    
    // 序列化
    json to_json() const;
    bool from_json(const json& j);
};
```

**前向传播状态机**:

```
[未初始化] ──► init_weights() ──► [就绪] ──► forward() ──► [缓存已填充]
                    │                              │
                    │                              ▼
                    │                    backward() ──► [梯度已更新]
                    │                              │
                    │                              ▼
                    │                         forward() (重新填充缓存)
```

### 2.3.2 batch_norm_layer 生命周期状态

批归一化层有两种模式：

- **训练模式**: 使用当前 batch 的均值和方差，更新 running_mean/running_var
- **推理模式**: 使用累积的 running_mean/running_var

```cpp
class batch_norm_layer {
    tensor_data m_gamma, m_beta;       // 可学习参数
    tensor_data m_running_mean;        // 推理时使用
    tensor_data m_running_var;         // 推理时使用
    float m_momentum = 0.9f;
    bool m_training = true;            // 模式标志
    
public:
    tensor_data& forward(const tensor_data& input);
    tensor_data& backward(const tensor_data& grad_output, float lr);
    void eval() { m_training = false; }
    void train() { m_training = true; }
};
```

### 2.3.3 dropout_layer

Dropout 在训练时随机丢弃神经元，推理时缩放输出（inverted dropout）：

```cpp
class dropout_layer {
    float m_rate = 0.5f;
    tensor_data m_mask;                // 训练时生成的随机 mask
    bool m_training = true;
    
public:
    tensor_data& forward(const tensor_data& input);
    tensor_data& backward(const tensor_data& grad_output, float lr);
    void eval() { m_training = false; }
    void train() { m_training = true; }
};
```

---

## 2.4 training_history 生命周期与数据流

```cpp
struct training_history {
    std::vector<float> train_loss;       // 每个 epoch 的训练 loss
    std::vector<float> val_loss;         // 每个 epoch 的验证 loss
    std::vector<float> train_accuracy;   // 每个 epoch 的训练精度
    std::vector<float> val_accuracy;     // 每个 epoch 的验证精度
    std::vector<float> learning_rates;   // 每个 epoch 的学习率
    int best_epoch;                      // 最佳 epoch
    float best_val_loss;
    float training_time_sec;             // 总训练时间
    training_config config;              // 训练配置副本
};
```

`training_history` 在训练过程中被 `trainer` 持续填充，训练结束后返回给用户。可通过 `training_visualizer` 绘制曲线：

```cpp
training_visualizer viz;
viz.plot_loss(hist);
viz.plot_accuracy(hist);
viz.show();  // 终端可视化
```

---

## 2.5 GPU 资源生命周期

```
程序启动
    │
    ├─ gpu_compute_manager::instance() — 懒初始化
    │    ├─ gpu_backend::initialize() — 创建 RHI device/compute context
    │    └─ 首次 GPU 操作时触发
    │
    ├─ 网络构建
    │    └─ dense_layer 检测 GPU 可用 → 创建 gpu_layer_data
    │         ├─ gpu_buffer::create(weights) — 上传到 GPU
    │         └─ gpu_buffer::create(bias)
    │
    ├─ 训练/推理
    │    └─ gpu_compute_manager::matmul/conv2d/elementwise/activate
    │         └─ RHI compute_shader_dispatcher::dispatch()
    │
    ├─ 网络销毁
    │    └─ gpu_layer_data 析构 → gpu_buffer 析构 → RHI 资源释放
    │
    └─ 程序退出
         └─ gpu_compute_manager::shutdown() — 清理所有 GPU 资源
```

**关键约束**:
- GPU 缓冲区必须在前于 RHI device 销毁前释放
- `gpu_compute_manager::shutdown()` 设计为在 `at_exit` 或模块析构时调用
- 多个 network 实例共享同一个 GPU 后端

---

## 2.6 数据加载器生命周期

```
dataset_base                    data_loader
    │                               │
    ├─ 创建: memory_dataset(X,Y)    ├─ 创建: data_loader(dataset, batch_size)
    │                               │
    ├─ 读取: size() / get_item(i)   ├─ 迭代: begin() / end() 返回 batch
    │                               │   支持 shuffle / 多线程预取
    └─ 销毁: 自动释放数据           └─ 销毁: 复用 dataset 引用
```

`data_loader` 不拥有 data 所有权，`dataset_base` 的 `shared_ptr` 管理数据生命周期。

---

## 2.7 线程安全边界

| 组件 | 线程安全 | 说明 |
|------|----------|------|
| `tensor_data` | 否 | 单线程使用，拷贝时深度复制 |
| `dense_layer` | 否 | 权重复改非原子 |
| `ann_network` | 否 | 整个前向/反向链必须单线程 |
| `trainer` | 否 | 训练循环单线程 |
| `data_loader` | 只读安全 | shuffle 后多线程读取 batch |
| `gpu_compute_manager` | 单线程 | compute dispatch 序列化 |
| `network_factory` | 是 | 注册表线程安全（初始化后只读） |
| `parallel::thread_pool` | 是 | 内部互斥保护 |
| `parallel_for` | 是 | 任务级并行 |
