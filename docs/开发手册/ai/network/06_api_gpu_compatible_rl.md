# 第六章 GPU 加速 / 兼容层 / 强化学习

---

## 6.1 GPU 计算后端 (`gpu/`)

### 6.1.1 架构概览

GPU 加速层使用 My_lib 的 RHI（Render Hardware Interface）计算管线，在运行时透明地加速密集张量运算。

```
                     network 层
                         │
                    dense_layer / conv2d_layer
                         │
                         ▼
              gpu_compute_manager (Singleton)
                         │
                         ▼
                   gpu_backend (抽象)
              ┌──────────┼───────────┐
              ▼          ▼           ▼
         matmul()    conv2d()   activate()
              │          │           │
              ▼          ▼           ▼
         RHI compute_shader_dispatcher
              │          │           │
         ┌────┴──┐  ┌───┴───┐   ┌──┴──┐
         │matmul │  │conv2d │   │relu │ ...
         │shader │  │shader │   │shader│
         └───────┘  └───────┘   └─────┘
```

### 6.1.2 gpu_backend

```cpp
class gpu_backend {
public:
    static gpu_backend& instance();
    
    // 初始化/清理
    bool initialize();          // 创建 RHI device 和 compute context
    void shutdown();            // 释放所有 GPU 资源
    bool is_available() const;
    
    // ── GPU 运算（核心接口）──
    // 矩阵乘法: C = A @ B
    bool matmul(gpu_buffer& A, gpu_buffer& B, gpu_buffer& C,
                size_t M, size_t N, size_t K);
    
    // 二维卷积: output = conv2d(input, kernel)
    bool conv2d(gpu_buffer& input, gpu_buffer& kernel, gpu_buffer& output,
                size_t N, size_t C, size_t H, size_t W,
                size_t K, size_t out_c, size_t stride, size_t pad);
    
    // 逐元素加: C = A + B
    bool elementwise_add(gpu_buffer& A, gpu_buffer& B, gpu_buffer& C, size_t count);
    
    // 逐元素乘: C = A * B
    bool elementwise_mul(gpu_buffer& A, gpu_buffer& B, gpu_buffer& C, size_t count);
    
    // 激活函数
    bool activate(gpu_buffer& input, gpu_buffer& output,
                  activation act, size_t count);
    
    // 激活函数导数
    bool activate_derivative(gpu_buffer& input, gpu_buffer& output,
                             activation act, size_t count);
    
    // 池化
    bool max_pool2d(gpu_buffer& input, gpu_buffer& output,
                    size_t N, size_t C, size_t H, size_t W,
                    size_t k, size_t stride, size_t pad,
                    gpu_buffer& indices);  // max 位置
    
    bool avg_pool2d(gpu_buffer& input, gpu_buffer& output,
                    size_t N, size_t C, size_t H, size_t W,
                    size_t k, size_t stride, size_t pad);
    
    // 逐元素操作:GELU/SiLU/LeakyReLU
    bool gelu(gpu_buffer& input, gpu_buffer& output, size_t count);
    bool silu(gpu_buffer& input, gpu_buffer& output, size_t count);
};
```

### 6.1.3 gpu_buffer

```cpp
class gpu_buffer {
public:
    // 构造
    gpu_buffer();
    ~gpu_buffer();
    
    // 创建缓冲区
    bool create(size_t byte_size, const void* data = nullptr);
    void release();
    
    // 数据传输
    bool upload(const void* data, size_t byte_size, size_t offset = 0);
    bool download(void* data, size_t byte_size, size_t offset = 0);
    
    // 元数据
    size_t byte_size() const;
    bool is_valid() const;
    
    // RHI 内部句柄
    rhi_buffer_handle native_handle() const;
    
    gpu_buffer(const gpu_buffer&) = delete;
    gpu_buffer& operator=(const gpu_buffer&) = delete;
    gpu_buffer(gpu_buffer&& other) noexcept;
};
```

### 6.1.4 gpu_layer_data

每层的 GPU 数据封装：

```cpp
struct gpu_layer_data {
    gpu_buffer weights;
    gpu_buffer bias;
    gpu_buffer input;       // 输入缓存（GPU 侧）
    gpu_buffer output;      // 输出缓存（GPU 侧）
    gpu_buffer grad_input;  // 梯度（GPU 侧）
    gpu_buffer grad_weight; // 权重梯度（GPU 侧）
    gpu_buffer grad_bias;   // 偏置梯度（GPU 侧）
    
    // 上传权重
    void upload_weights(const tensor_data& w, const tensor_data& b);
    void download_weights(tensor_data& w, tensor_data& b);
    
    // 上传激活
    void upload_activation(const tensor_data& act);
    void download_activation(tensor_data& act);
};
```

### 6.1.5 gpu_compute_manager

```cpp
class gpu_compute_manager {
public:
    static gpu_compute_manager& instance();
    
    // 初始化
    bool initialize();
    void shutdown();
    bool is_initialized() const;
    
    // 状态查询
    std::string device_name() const;
    size_t device_memory() const;
    bool supports_fp16() const;
    bool supports_int8() const;
    
    // GPU 层数据工厂
    std::shared_ptr<gpu_layer_data> create_layer_data(
        size_t weight_bytes, size_t bias_bytes,
        size_t max_activation_bytes);
};
```

---

## 6.2 兼容层 (`Compatible/`)

兼容层负责将 My_lib 网络与第三方框架/格式桥接。

### 6.2.1 架构

```
compatible_factory (Singleton)
    │
    ├── compatible_base (抽象基类)
    │    ├── yolo8_detector
    │    ├── yolo8_classifier
    │    ├── gguf_loader
    │    └── ...
    │
    ├── gpu_dispatcher (GPU 调度包装器)
    ├── operator_evaluator
    └── component_merger
```

### 6.2.2 compatible_base

```cpp
class compatible_base {
public:
    virtual ~compatible_base() = default;
    
    // 执行接口
    virtual tensor_data execute(const tensor_data& input) = 0;
    
    // 元数据
    virtual std::string name() const = 0;
    virtual std::string version() const = 0;
    
    // 序列化
    virtual json to_json() const;
    virtual bool from_json(const json& j);
};

class compatible_factory {
public:
    static compatible_factory& instance();
    
    bool register_compatible(const std::string& name,
                             std::unique_ptr<compatible_base>(*creator)());
    std::unique_ptr<compatible_base> create(const std::string& name);
};

#define REGISTER_COMPATIBLE_LAYER(name, class_name)
```

### 6.2.3 operator_evaluator

用于评估和比较算子在不同实现间的数值精度：

```cpp
struct operator_eval_result {
    double max_abs_error;
    double mean_abs_error;
    double max_rel_error;
    bool within_tolerance;
};

class operator_evaluator {
public:
    static operator_eval_result evaluate_matmul(
        const tensor_data& A, const tensor_data& B,
        const std::string& impl_a = "cpu",
        const std::string& impl_b = "gpu");
    
    static operator_eval_result evaluate_conv2d(
        const tensor_data& input, const tensor_data& kernel,
        size_t stride, size_t padding);
    
    static std::vector<operator_eval_result> compare_all_impls(
        const std::string& op_name, const tensor_data& input);
};
```

### 6.2.4 component_merger

用于多模型集成：

```cpp
struct integration_candidate {
    std::string model_name;
    double confidence;
    tensor_data output;
};

struct integration_result {
    tensor_data final_output;
    std::vector<integration_candidate> candidates;
    bool success;
};

class component_merger {
public:
    integration_result weighted_average(
        const std::vector<integration_candidate>& candidates);
    integration_result max_voting(
        const std::vector<integration_candidate>& candidates);
    integration_result stacking(
        const std::vector<integration_candidate>& candidates,
        std::unique_ptr<network_base> meta_model);
};
```

### 6.2.5 gpu_dispatcher

GPU 调度包装器，提供高层 GPU 运算接口供 Compatible 子模块使用：

```cpp
class gpu_dispatcher {
public:
    gpu_dispatcher();
    ~gpu_dispatcher();
    
    // 初始化
    bool initialize();
    bool is_initialized() const;
    
    // 池化操作
    tensor_data max_pool2d(const tensor_data& input, int kernel_size, int stride);
    tensor_data avg_pool2d(const tensor_data& input, int kernel_size, int stride);
    
    // 拼接
    tensor_data concat(const std::vector<tensor_data>& tensors, int axis);
    
    // DFL 解码（YOLOv8 特定）
    tensor_data dfl_decode(const tensor_data& input);
    
    // 通用激活
    tensor_data apply_activation(const tensor_data& input, activation act);
    
    // 逐元素操作
    tensor_data elementwise_add(const tensor_data& a, const tensor_data& b);
    tensor_data elementwise_mul(const tensor_data& a, const tensor_data& b);

private:
    std::shared_ptr<compute_shader_dispatcher> m_dispatcher;
    bool m_initialized = false;
};
```

---

## 6.3 强化学习 (`rl/`)

### 6.3.1 q_learning_agent

```cpp
template<typename State, typename Action>
class q_learning_agent {
public:
    q_learning_agent(
        const std::vector<Action>& actions,
        float learning_rate = 0.1f,
        float discount_factor = 0.99f,
        float exploration_rate = 1.0f,
        float exploration_decay = 0.995f,
        float min_exploration_rate = 0.01f
    );
    
    // ── 核心接口 ──
    Action choose_action(const State& state);
    void update(const State& state, const Action& action,
                float reward, const State& next_state, bool done);
    
    // ── 探索策略 ──
    Action greedy_action(const State& state);   // 贪心（纯 exploit）
    void set_exploration_rate(float rate);
    float get_exploration_rate() const;
    
    // ── Q 表操作 ──
    float get_q_value(const State& state, const Action& action) const;
    void set_q_value(const State& state, const Action& action, float value);
    void clear_q_table();
    size_t q_table_size() const;
    
    // ── 序列化 ──
    json to_json() const;
    bool from_json(const json& j);
    void save(const std::string& path) const;
    bool load(const std::string& path);
    
private:
    std::map<State, std::map<Action, float>> m_q_table;
    float m_lr, m_discount, m_exploration, m_exploration_decay, m_min_exploration;
    std::vector<Action> m_actions;
    
    // ε-贪心策略实现
    Action epsilon_greedy(const State& state);
    
    // Q-learning 更新公式
    // Q(s,a) ← Q(s,a) + α * [r + γ * max_a' Q(s',a') - Q(s,a)]
};
```

### 6.3.2 使用示例

```cpp
enum class GridAction { UP, DOWN, LEFT, RIGHT };

using Agent = q_learning_agent<std::pair<int,int>, GridAction>;

Agent agent({GridAction::UP, GridAction::DOWN,
             GridAction::LEFT, GridAction::RIGHT},
            0.1f, 0.99f, 1.0f, 0.995f, 0.01f);

for (int episode = 0; episode < 1000; ++episode) {
    std::pair<int,int> state = {0, 0};  // 起始位置
    bool done = false;
    
    while (!done) {
        GridAction action = agent.choose_action(state);
        auto [next_state, reward, done] = step(state, action);
        agent.update(state, action, reward, next_state, done);
        state = next_state;
    }
    
    if (episode % 100 == 0) {
        std::cout << "Episode " << episode
                  << ", ε = " << agent.get_exploration_rate() << "\n";
    }
}

// 使用训练后的策略
agent.set_exploration_rate(0.0f);  // 关闭探索
auto best_action = agent.choose_action(current_state);
```
