# 第一章 架构与设计

## 1.1 总体架构

AI/network 模块采用**四层递进架构**，自底向上逐层抽象：

```
┌─────────────────────────────────────────────────────────┐
│                    统一 API 层 (api/)                      │
│  network_base · network · native_network · trainer       │
│  inference · data_loader · model_io · metrics            │
├─────────────────────────────────────────────────────────┤
│                   网络模型层 (models/)                     │
│  ann_network (MLP)                                       │
├─────────────────────────────────────────────────────────┤
│                    网络层系统 (layers/)                    │
│  dense_layer · conv2d_layer · pool_layer                 │
│  flatten_layer · batch_norm_layer · dropout_layer        │
├─────────────────────────────────────────────────────────┤
│                  核心数学基础 (core/)                      │
│  tensor · activate · loss · optimizer · parallel         │
│  quantization · error                                    │
└─────────────────────────────────────────────────────────┘
    ↑ GPU 加速 (gpu/) · 兼容层 (Compatible/) · RL (rl/)
```

### 横向扩展层

除了纵向四层外，还有三个横向扩展模块：

- **GPU 加速层** (`gpu/`): 为各层提供 RHI 计算着色器加速
- **兼容层** (`Compatible/`): YOLOv8、GGUF 等第三方模型格式适配
- **强化学习** (`rl/`): Q-learning Agent 实现

---

## 1.2 核心设计模式

模块广泛运用以下设计模式：

### 1.2.1 Strategy 模式 — 优化器与调度器

```cpp
// optimizer.h
class optimizer_base {
public:
    virtual void update(tensor_data& weight, const tensor_data& grad) = 0;
    virtual std::unique_ptr<optimizer_base> clone() const = 0;
};

class sgd_optimizer : public optimizer_base { ... };
class adam_optimizer : public optimizer_base { ... };
class adamw_optimizer : public optimizer_base { ... };
```

`lr_scheduler` 同样采用 Strategy 模式：

```cpp
class lr_scheduler {
public:
    float get_lr(int epoch);
    // 策略: constant / step / exponential / cosine / warmup_cosine
};
```

### 1.2.2 Adapter 模式 — native_network

`native_network` 将 `ann_network`（具体模型）适配为 `network_base`（抽象接口），使统一 API 层无需感知底层模型实现。

```cpp
class native_network : public network_base {
    ann_network m_impl;  // 被适配对象
public:
    // 实现 network_base 的全部虚方法
    void forward(const tensor_data& input) override { m_impl.forward(input); }
    void backward(const tensor_data& grad) override { m_impl.backward(grad); }
    // ...
};
REGISTER_NETWORK(mlp, native_network);
```

### 1.2.3 Bridge 模式 — network_base / network 双层抽象

- `network_base`: 纯抽象接口（训练/推理/持久化/序列化）
- `network`: 高层统一入口，内部持有 `unique_ptr<network_base>` + 构建器模式

```cpp
class network {
    std::unique_ptr<network_base> m_impl;
    // ... builder methods ...
public:
    network& add_dense(size_t units, activation act);
    training_history fit(tensor_data& X, tensor_data& Y, const training_config& cfg);
    tensor_data predict(const tensor_data& input);
    void save(const std::string& path);
    static network load(const std::string& path);
};
```

### 1.2.4 Factory 模式 — network_factory

```cpp
class network_factory {
    using creator_fn = std::unique_ptr<network_base>(*)();
    std::unordered_map<std::string, creator_fn> m_registry;
public:
    static network_factory& instance();
    bool register_network(const std::string& name, creator_fn fn);
    std::unique_ptr<network_base> create(const std::string& name);
};

#define REGISTER_NETWORK(name, class_name) \
    static bool _registered_##name = \
        network_factory::instance().register_network(#name, \
            []() { return std::make_unique<class_name>(); });
```

### 1.2.5 Singleton 模式 — gpu_compute_manager

```cpp
class gpu_compute_manager {
public:
    static gpu_compute_manager& instance();
    // GPU 计算操作
    void matmul(...);
    void conv2d(...);
    void elementwise_add(...);
    void activate(...);
};
```

### 1.2.6 Template Method 模式 — optimizer_base / lr_scheduler

基类定义骨架算法，子类填充具体策略。例如 `optimizer_base::update()` 调用可覆盖的 `apply_gradient()`。

---

## 1.3 数据流向

### 训练流程

```
用户代码                    统一 API 层                 模型层              核心层
    │                          │                        │                   │
    ├─ network::fit() ────────►│                        │                   │
    │                          ├─ trainer.train()       │                   │
    │                          │    ├─ data_loader 批次  │                   │
    │                          │    ├─ network_base.fwd─►│                   │
    │                          │    │                    ├─ layer[i].fwd───►│
    │                          │    │                    │                   ├─ tensor.matmul
    │                          │    │                    │                   ├─ activate::fn
    │                          │    │                    │                   ├─ loss::compute
    │                          │    │                    │◄──────────────────┤
    │                          │    │                    ├─ layer[i].back◄──┤
    │                          │    │                    │                   ├─ activate::deriv
    │                          │    │                    │                   ├─ loss::gradient
    │                          │    ├─ optimizer.update──►                   ├─ optimizer.step
    │                          │    ├─ lr_scheduler.next─►                   │
    │                          │    └─ 记录 history─────►                    │
    │◄──── training_history────┤                        │                   │
```

### 推理流程

```
用户代码                    统一 API 层                 模型层              核心层
    │                          │                        │                   │
    ├─ network::predict() ────►│                        │                   │
    │                          ├─ inference_engine      │                   │
    │                          │    ├─ 数据预处理         │                   │
    │                          │    ├─ network_base.fwd─►│                   │
    │                          │    │                    ├─ layer[i].fwd───► tensor ops
    │                          │    ├─ 后处理            │                   │
    │◄──── tensor_data ────────┤                        │                   │
```

---

## 1.4 工厂注册体系

模块包含两个并行的工厂体系：

| 工厂 | 注册对象 | 注册宏 |
|------|----------|--------|
| `network_factory` | `network_base` 子类 | `REGISTER_NETWORK(name, class)` |
| `compatible_factory` | `compatible_base` 子类 | `REGISTER_COMPATIBLE_LAYER(name, class)` |

工厂在静态初始化阶段自动注册，无需手动添加代码。网络类型通过字符串 `"mlp"` 等名称路由。

---

## 1.5 GPU 加速架构

```
gpu_compute_manager (Singleton)
    │
    ├─ gpu_backend — RHI 抽象
    │    ├─ matmul (GPU: compute matmul)
    │    ├─ conv2d (GPU: compute conv2d)
    │    ├─ elementwise_add/gelu/silu
    │    └─ activate (RELU/SIGMOID/TANH)
    │
    ├─ gpu_layer_data — 每层的 GPU 缓冲区
    │    ├─ weights GPU buffer
    │    ├─ bias GPU buffer
    │    └─ activations GPU buffer
    │
    └─ gpu_dispatcher (Compatible 层)
         ├─ pooling_ops
         ├─ concat_ops
         ├─ dfl_decode_ops
         └─ generic_activation
```

GPU 加速在 dense/conv 层内部透明集成：运行时检测 GPU 可用性，自动选择 CPU/GPU 路径。

---

## 1.6 构建系统

```cmake
# src/AI/CMakeLists.txt
add_library(mylib_AI STATIC
    # client 实现文件
    client/llm_http_client.cpp
    client/llm_sse_parser.cpp
    ...
)
target_include_directories(mylib_AI PUBLIC ../../include)
target_link_libraries(mylib_AI PUBLIC
    mylib_message mylib_config mylib_file mylib_network
    nlohmann_json::nlohmann_json
    httplib::httplib
    OpenSSL::SSL OpenSSL::Crypto
)
```

`mylib_AI` 为 STATIC 库，硬性要求 `httplib+OpenSSL`。GPU 加速通过 RHI 模块可选集成，在 dense_layer 内部通过 `#ifdef MYLIB_USE_RHI` 开关控制。

---

## 1.7 模块依赖图

```
mylib_AI
  ├── mylib_message (日志/消息)
  ├── mylib_config (配置)
  ├── mylib_file (文件 I/O)
  ├── mylib_network (基础网络工具)
  ├── nlohmann_json (JSON 序列化)
  ├── httplib + OpenSSL (LLM 客户端)
  └── [optional] mylib_rhi (GPU 加速)
```

注意：`mylib_AI` 不依赖 `mylib_thread` 直接（但内部 `parallel.h` 使用 `std::thread` 实现的线程池）。`mylib_cv_frame` 的 `image_hash` 子模块依赖 `mylib_AI` 中的线程池，但反过来不成立。
