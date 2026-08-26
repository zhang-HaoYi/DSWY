# 第八章 反模式与常见错误

---

## 8.1 P0 阻断性反模式

### 8.1.1 构建后未调用 configure() 就训练

**错误**:
```cpp
network net = network::build(10, 2)
    .add_dense(64, activation::RELU)
    .add_dense(2, activation::SIGMOID)
    // 忘记调用 .configure()
    ;

training_history hist = net.fit(X, Y, cfg);  // ❌ 未定义行为
```

**正确**:
```cpp
network net = network::build(10, 2)
    .add_dense(64, activation::RELU)
    .add_dense(2, activation::SIGMOID)
    .configure(optimizer::ADAM, loss::BCE, 0.001);  // ✅
```

**原因**: `configure()` 内部创建优化器并初始化权重。未配置时 `m_impl` 优化器为空指针。

**检测**: 当前 `trainer::train()` 未做空指针检查，将来应添加断言。

---

### 8.1.2 输入/输出形状不匹配

**错误**:
```cpp
network net = network::build(784, 10)
    .add_dense(64, activation::RELU)
    .add_dense(10, activation::SIGMOID)
    .configure(optimizer::ADAM, loss::CROSS_ENTROPY, 0.001);

tensor_data X({100, 784});
tensor_data Y({100, 1});   // ❌ 应为 {100, 10} 或 {100} (标签索引)
```

**正确**:
```cpp
// 分类：one-hot 编码
tensor_data Y({100, 10});

// 或标签索引（配合 sparse CCE）
tensor_data Y({100});
```

**原因**: 损失函数要求预测和目标的形状一致（`CROSS_ENTROPY` 要求相同形状）。

---

### 8.1.3 forward/backward 调用顺序错误

**错误**:
```cpp
// 直接调用底层接口时需要按顺序
net.base()->backward(grad_input);  // ❌ 先 backward 再 forward
```

**正确**:
```cpp
auto& output = net.base()->forward(input);
net.base()->zero_grad();
net.base()->backward(grad_output);
net.base()->update_weights(parameters);
```

**原因**: 反向传播依赖前向缓存（`m_input_cache`, `m_output_cache`）。

---

## 8.2 P1 高优先反模式

### 8.2.1 GPU 资源泄漏

**错误**:
```cpp
{
    network net = build_network();
    net.fit(X, Y, cfg);
    // 析构时 gpu_backend 可能已 shutdown
}

gpu_backend::instance().shutdown();  // ❌ 顺序错误
```

**正确**:
```cpp
gpu_backend::instance().shutdown();  // ✅ 先释放所有 GPU 资源
// 再析构 network（此时 GPU 已不可用，但 network 已释放 GPU 缓冲区）
// 或更好的做法：
{
    network net = build_network();
    net.fit(X, Y, cfg);
    // net 在此析构，确保所有 GPU 缓冲区释放
}
gpu_backend::instance().shutdown();  // ✅ 安全
```

**原因**: `gpu_buffer` 持有 RHI 资源句柄，必须在前于 RHI device 销毁前释放。

---

### 8.2.2 tensor_data 浅拷贝导致的意外共享

**错误**:
```cpp
tensor_data a({3, 3});
a.fill(1.0f);

tensor_data b = a;  // 浅拷贝，共享数据
b.at(0, 0) = 42.0f;

// a.at(0, 0) 也变为了 42.0f ❌
```

**正确**:
```cpp
tensor_data b = a.clone();         // ✅ 深度拷贝
tensor_data b(a.shape());
std::memcpy(b.data(), a.data(), a.size() * sizeof(float));  // ✅ 手动拷贝
```

**原因**: `tensor_data` 拷贝构造函数设计为浅拷贝（类似 Python 引用语义）。需要显式 `clone()` 进行深度拷贝。

---

### 8.2.3 训练时忘记调用 zero_grad()

**错误**:
```cpp
for (auto& [batch_X, batch_Y] : loader) {
    auto& output = net.base()->forward(batch_X);
    auto grad = compute_loss_gradient(output, batch_Y, loss::MSE);
    net.base()->backward(grad);
    net.base()->update_weights(net.base()->parameters());
    // ❸ 没有 zero_grad()，梯度持续累积
}
```

**正确**:
```cpp
for (auto& [batch_X, batch_Y] : loader) {
    auto& output = net.base()->forward(batch_X);
    auto grad = compute_loss_gradient(output, batch_Y, loss::MSE);
    net.base()->zero_grad();  // ✅ 清零梯度
    net.base()->backward(grad);
    net.base()->update_weights(net.base()->parameters());
}
```

**原因**: 梯度存储在层内部的 `m_weight_grad` / `m_bias_grad`，不会自动归零。使用高层 `network::fit()` 会自动处理，但直接操作 `network_base` 接口时需要注意。

---

### 8.2.4 backward 函数写 grad_buffers_[li] 后再路由导致梯度覆盖 (P0)

**错误**:
```cpp
// backward 函数中：
this->grad_buffers_[li] = std::move(grad_input);  // 写入 grad_input（in_channels 维度）
this->route_gradient_to_prereqs(li, batch_size);   // 从 grad_buffers_[li] 读取路由
// 但 grad_buffers_[li] 此时已是 grad_input，与消费者梯度 size 不匹配 → 覆盖
```

**正确**:
```cpp
// 直接传 grad_input 路由，不写 grad_buffers_[li]
this->route_gradient_to_prereqs(li, batch_size, grad_input);
```

**根因**: `route_gradient_to_prereqs` 默认从 `grad_buffers_[li]` 读取梯度。但 backward 函数先将 `grad_input`（in_channels 维度）写入 `grad_buffers_[li]`，再调用路由。此时 `grad_buffers_[li]` 的 size 与消费者梯度（out_channels 维度）不匹配，导致前一个消费者的梯度被覆盖丢失。

**修复**: 新增 `route_gradient_to_prereqs(li, batch_size, grad)` 重载，CONV/C2F/SPPF/UPSAMPLE backward 直接传 grad_input 路由。

---

### 8.2.5 线程池 submit_lightweight 并发 push_back (P0)

**错误**:
```cpp
void submit_lightweight(std::function<void()> task) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        tasks_.emplace(std::move(task));
    }
    cv_.notify_one();
    // ...
    lock.unlock();                    // 先释放锁
    temp_workers_.push_back(...);     // ❌ 无锁保护，多线程并发 push_back
}
```

**正确**:
```cpp
void submit_lightweight(std::function<void()> task) {
    // ...
    std::unique_lock<std::mutex> lock(mutex_);
    // ...
    temp_workers_.push_back(...);     // ✅ 在锁保护下执行
    lock.unlock();                    // push_back 完成后才释放
}
```

**根因**: `std::vector::push_back` 不是线程安全的。多个 `submit_lightweight` 调用并发 push_back 会破坏 vector 内部的 data/size/capacity 指针，导致 use-after-free。

---

### 8.2.6 C2F forward_batch_slice 冗余拷贝 (P1)

**错误**:
```cpp
void forward_batch_slice(...) {
    input_ = batch_input;                    // ❌ 完整 batch 拷贝，backward 不使用
    cv1_->full_input = batch_input;          // ❌ 又一次完整 batch 拷贝
    // ...
    std::vector<float> current = block_outputs[1];  // ❌ 值拷贝 split_b
    for (auto& block : blocks_) {
        block.set_full_input(current);       // ❌ 再次值拷贝
        block.forward(current, block_out, ...);
        block.set_full_output(block_out);    // ❌ 冗余，forward 已内部设置
        current = block_outputs.back();      // ❌ 每次迭代值拷贝
    }
    // ...
    std::copy(cv2_->output, batch_output);   // ❌ slice_size==batch_size 时完全冗余
}
```

**正确**:
```cpp
void forward_batch_slice(...) {
    // 移除 input_ = batch_input（backward 不使用）
    cv1_->full_input = batch_input;          // backward 需要，保留
    // ...
    for (size_t bi = 0; bi < blocks_.size(); ++bi) {
        std::vector<float>& current = block_outputs[bi + 1];  // ✅ 引用，零拷贝
        block.forward(current, block_out, ...);  // forward 内部已设置 input_/full_output_
        block_outputs.push_back(std::move(block_out));
    }
    // ...
    if (slice_size == batch_size) {
        batch_output = std::move(cv2_->output);  // ✅ move 代替 copy
    } else {
        std::copy(...);
    }
}
```

**影响**: 对 batch=16, 640×640 输入，冗余拷贝累计 ~1GB。消除后 forward 性能显著提升。

---

## 8.3 P2 中级反模式

### 8.3.1 使用错误的损失函数

```cpp
// 回归任务用分类损失 ❌
network net = network::build(10, 1)
    .add_dense(1, activation::LINEAR)
    .configure(optimizer::ADAM, loss::CROSS_ENTROPY, 0.001);

// 多分类任务用 BCE ❌
network net = network::build(784, 10)
    .add_dense(10, activation::SIGMOID)
    .configure(optimizer::ADAM, loss::BCE, 0.001);
// 注意: 多分类应用 CROSS_ENTROPY，二分类应用 BCE
```

**规则**:
| 任务 | 输出激活 | 损失函数 |
|------|----------|----------|
| 回归 | LINEAR | MSE / MAE / HUBER |
| 二分类 | SIGMOID | BCE |
| 多分类 | SIGMOID (多标签) 或 SOFTMAX (单标签) | CROSS_ENTROPY |

---

### 8.3.2 批量大小为 0 或负数

```cpp
training_config cfg;
cfg.batch_size = 0;   // ❌ 除零错误
cfg.batch_size = -1;  // ❌ 无意义
cfg.batch_size = 10001;  // ⚠️ 可能超过数据集大小
```

**建议**: `batch_size` 应小于等于数据集大小且为正整数。`data_loader` 在 batch 超过时会自动截断至最后一个完整 batch。

---

### 8.3.3 learning_rate 设置过大或过小

```cpp
cfg.learning_rate = 10.0f;     // ❌ 梯度爆炸，loss → NaN
cfg.learning_rate = 1e-10f;    // ❌ 几乎不收敛
```

**建议范围**: `[1e-5, 1.0]`，推荐起始值 `0.001`（Adam）或 `0.01`（SGD）。

---

### 8.3.4 推理时未切换到 eval 模式

```cpp
// 训练后直接推理
auto& output = net.base()->forward(input);  // ⚠️ BN/Dropout 还会使用训练模式行为

// 正确做法
net.base()->eval();  // ✅ 关闭 Dropout、使用 running stats
auto& output = net.base()->forward(input);
net.base()->train();  // 如需继续训练
```

**影响**: Dropout 在推理时不丢弃神经元，BN 使用 running mean/var 而非 batch stats。

---

### 8.3.5 所有权混淆 — 共享 network_base 指针

```cpp
auto base = std::make_unique<native_network>();
network net1(std::move(base));

network net2;
net2.set_impl(std::move(base));  // ❌ base 已为空
```

**正确**:
```cpp
auto base = std::make_unique<native_network>();
network net1(std::move(base));      // net1 接管所有权
// base 现在是 nullptr

// 如需共享：使用 shared_ptr
auto shared_base = std::make_shared<native_network>();
inference_engine engine(shared_base);
// engine 和 trainer 可以共享同一个网络实例（注意线程安全）
```

---

## 8.4 P3 低优先但常见反模式

### 8.4.1 未处理文件加载失败

```cpp
network net = network::load("model.json");  // ❌ 文件不存在时抛异常，未捕获
```

**正确**:
```cpp
try {
    network net = network::load("model.json");
} catch (const network_error& e) {
    std::cerr << "加载失败: " << e.what() << "\n";
    // fallback 处理
}
```

---

### 8.4.2 线程池误用

```cpp
thread_pool pool(4);
std::vector<std::future<tensor_data>> futures;

for (int i = 0; i < 100; ++i) {
    futures.push_back(pool.enqueue([&]() {
        return some_operation(mutable_global_tensor);  // ❌ 数据竞争
    }));
}
```

**正确**: 确保每个任务操作独立的数据副本，或使用互斥保护共享数据。

---

### 8.4.3 忽略验证集

```cpp
training_config cfg;
cfg.validation_split = 0.0f;  // 默认无验证集
// 训练结束无法判断是否过拟合
```

**建议**: 至少设置 `validation_split = 0.1` 或 `validation_split = 0.2`。

---

### 8.4.4 持久化格式混用

```cpp
net.save("model.bin");  // 二进制格式（紧凑）
// 然后尝试用 JSON 加载
network net2 = network::load("model.json");  // ❌ 格式混用
```

**建议**: `save()` 根据扩展名选择格式（`.json` → JSON, `.bin` → Binary）。明确指定路径一致。

---

## 8.5 架构层面的设计反模式

### 8.5.1 绕过统一 API 直接操作底层

```cpp
// ❌ 反模式：绕过多层抽象
ann_network raw_net;
raw_net.add_dense_layer(64, activation::RELU);
raw_net.forward(input);
// 失去了序列化、trainer、集成 GPU 等能力
```

**建议**: 始终使用 `network` + `network_builder` 统一 API。

### 8.5.2 在 training_history 中存储裸指针

```cpp
training_history bad_hist;
bad_hist.user_data = &some_local_var;  // ❌ 悬垂指针风险
```

**建议**: 使用 `training_config::extra` 扩展字段（`std::unordered_map<std::string, std::string>`）。

### 8.5.3 在 GPU 操作期间修改 CPU 权重

```cpp
layer.to_gpu();
layer.get_weights().at(0, 0) = 42.0f;  // ❌ 修改了 CPU 副本，GPU 未同步
layer.sync_weights_to_gpu();            // 需要显式同步
```

**建议**: GPU 模式下，所有权重修改后需调用 `sync_weights_to_gpu()`。

---

## 8.6 性能反模式

### 8.6.1 过小的 batch_size

```cpp
cfg.batch_size = 1;   // ⚠️ 权重更新频繁，训练不稳定，GPU 利用率低
```

**建议**: 通常 `[16, 512]`，默认 32。

### 8.6.2 不必要的 tensor_data 拷贝

```cpp
// ❌ 不必要拷贝
tensor_data output = layer.forward(input);  // 拷贝一份

// ✅ 引用复用
tensor_data& output = layer.forward(input);  // 引用
```

### 8.6.3 训练时迭代复杂数据结构

```cpp
// ❌ 每次迭代重新构造 vector
for (int epoch = 0; epoch < 100; ++epoch) {
    for (int batch = 0; batch < num_batches; ++batch) {
        std::vector<size_t> indices(batch_size);
        std::iota(indices.begin(), indices.end(), batch * batch_size);
        // ...
    }
}

// ✅ 一次构造，复用
std::vector<size_t> indices(batch_size);
for (int epoch = 0; epoch < 100; ++epoch) {
    for (int batch = 0; batch < num_batches; ++batch) {
        std::iota(indices.begin(), indices.end(), batch * batch_size);
    }
}
```

---

## 8.7 文档与代码不一致的检查清单

在修改 AI/network 模块后，请检查以下一致性：

1. [ ] `network::build()` 输入/输出参数顺序与文档一致？
2. [ ] 新增的枚举值（`activation`, `loss`, `optimizer_type`）在所有 switch 中已处理？
3. [ ] 新增的网络层 `REGISTER_NETWORK` 已注册？
4. [ ] `to_json()` / `from_json()` 字段名一致（JSON key 大小写）？
5. [ ] 训练配置默认值与文档一致？
6. [ ] GPU 路径和 CPU 路径输出数值一致（精度 ε < 1e-5）？
7. [ ] `eval()` / `train()` 模式切换了所有相关层？
8. [ ] 数据集带 split 划分时，训练集仅加载 `split=="train"` 的样本（val/test 隔离，避免数据泄漏进训练集）？
9. [ ] 新增的 `full_training_config` 字段（如 `run_test`）与 `full_train_result`/`training_history` 新增指标（如 `test_loss`）在 `to_csv` 输出与序列化中均已处理？
10. [ ] `load_from_ndjson`/`load_coco` 使用 `split_filter` 时，空串=不过滤、非空=精确匹配的语义与调用方一致？
