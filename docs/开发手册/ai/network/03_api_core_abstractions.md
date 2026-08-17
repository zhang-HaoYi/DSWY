# 第三章 核心抽象层 API

核心层为整个模块提供数学基础和计算原语。本章覆盖 `include/AI/network/core/` 下的所有类型。

---

## 3.1 张量系统 (`tensor.h`)

张量是网络模块的基础数据结构，实现参考值语义（深度拷贝赋值）。分为三个层次：

### 3.1.1 tensor_shape

```cpp
struct tensor_shape {
    std::vector<size_t> dims;
    
    size_t ndim() const;                // 维度数
    size_t size() const;                // 元素总数
    size_t dim(size_t i) const;         // 第 i 维大小
    bool operator==(const tensor_shape&) const;
    std::string to_string() const;
    
    // 常用形状构造
    static tensor_shape scalar();        // {}
    static tensor_shape vector(size_t n); // {n}
    static tensor_shape matrix(size_t r, size_t c);  // {r, c}
    static tensor_shape batch(size_t b, size_t r, size_t c); // {b, r, c}
};
```

### 3.1.2 tensor_info

```cpp
struct tensor_info {
    tensor_shape shape;
    tensor_data_type dtype = tensor_data_type::FLOAT32; // FLOAT32/FLOAT64/INT32/INT64
    std::string name;
    bool requires_grad = false;
};
```

### 3.1.3 tensor_data — 主要张量类

```cpp
class tensor_data {
    tensor_shape m_shape;
    std::shared_ptr<float[]> m_data;  // 共享数据指针（引用计数）
    size_t m_offset = 0;              // 切片偏移
    bool m_owns_data = true;          // 是否负责释放
    
public:
    // 构造
    tensor_data() = default;
    explicit tensor_data(const tensor_shape& shape);
    tensor_data(const tensor_shape& shape, float value);  // 统一初始化
    tensor_data(const tensor_shape& shape, const std::vector<float>& values);
    tensor_data(const tensor_data& other);  // 浅拷贝（共享数据）
    tensor_data(tensor_data&& other) noexcept;
    
    // 访问
    float& at(size_t i);
    float& at(size_t i, size_t j);
    float& at(size_t i, size_t j, size_t k);
    const float& at(size_t i, size_t j, size_t k) const;
    float* data();
    const float* data() const;
    
    // 形状
    const tensor_shape& shape() const;
    size_t size() const;
    size_t ndim() const;
    size_t dim(size_t i) const;
    
    // 操作
    tensor_data reshape(const tensor_shape& new_shape) const;
    tensor_data slice(size_t dim, size_t start, size_t end) const;
    tensor_data transpose() const;                    // 二维转置
    tensor_data transpose(const std::vector<int>& axes) const;  // 任意转置
    
    // 运算
    tensor_data matmul(const tensor_data& other) const;  // 矩阵乘法
    tensor_data operator+(const tensor_data& other) const;
    tensor_data operator-(const tensor_data& other) const;
    tensor_data operator*(const tensor_data& other) const;  // 逐元素乘
    tensor_data operator/(const tensor_data& other) const;
    tensor_data operator+(float scalar) const;
    tensor_data operator*(float scalar) const;
    
    // 实用函数
    float sum() const;
    float mean() const;
    std::vector<float> to_vector() const;
    void fill(float value);
    void randomize(float mean = 0.0f, float stddev = 1.0f);
    
    // 序列化
    json to_json() const;
    static tensor_data from_json(const json& j);
};
```

**关键设计决策**:

1. **引用计数的共享语义**: `m_data` 使用 `shared_ptr<float[]>`，赋值操作默认浅拷贝（类似 Python NumPy 的视图语义）。深度拷贝需显式调用 `clone()`。
2. **切片支持**: `m_offset` 允许创建子张量视图而不复制数据，类比 NumPy 的 stride。
3. **float 统一类型**: 当前仅支持 `float`（32位），`tensor_data_type::FLOAT64/INT32` 标记为预留。

### 3.1.4 广播规则 (Broadcasting)

张量运算遵循 NumPy 风格广播规则：

```cpp
// 形状 {3, 1} + {1, 4} → {3, 4}
tensor_data a({3, 1}, 1.0f);
tensor_data b({1, 4}, 2.0f);
tensor_data c = a + b;  // c.shape() == {3, 4}, 全部为 3.0
```

---

## 3.2 32字节对齐内存分配 (`aligned_allocator.h`)

网络模块使用 AVX 指令集进行矩阵运算优化。AVX 的 `_mm256_load_ps`/`_mm256_store_ps` 要求数据地址32字节对齐，而 MSVC 的 `std::vector<float>` 仅保证16字节对齐。为解决此问题，引入了自定义对齐分配器。

### 3.2.1 aligned_allocator 模板

```cpp
template <typename T, size_t Alignment = 32>
class aligned_allocator {
public:
    using value_type = T;
    // ... 标准 allocator 类型别名和 rebind 支持
    
    T* allocate(size_t n);      // _aligned_malloc (Windows) / posix_memalign (POSIX)
    void deallocate(T* ptr, size_t);  // _aligned_free / free
};
```

### 3.2.2 aligned_vector 类型别名

```cpp
template <typename T>
using aligned_vector = std::vector<T, aligned_allocator<T, 32>>;

// 用法
core::aligned_vector<float> weights(1024);  // 32字节对齐
float* ptr = weights.data();  // 可安全传给 _mm256_load_ps
```

### 3.2.3 设计要点

1. **全面替换**：AI网络模块所有计算向量（权重、偏置、激活值、梯度、col_buffer）均使用 `aligned_vector<float>`
2. **GEMM/im2col 对齐检测**：运行时检测数据对齐状态，对齐时使用 `_mm256_load_ps`/`_mm256_store_ps`，否则回退到 `_mm256_loadu_ps`/`_mm256_storeu_ps`
3. **GPU路径边界转换**：`compatible_gpu_manager` API 仍使用 `std::vector<float>`，在 GPU 路径边界使用 `.assign()` 进行临时复制
4. **API兼容**：`network_base` 虚函数接口保持 `std::vector<float>`，在边界处进行显式转换

---

## 3.3 激活函数 (`activate.h`)

```cpp
enum class activation {
    RELU,
    SIGMOID,
    TANH,
    LEAKY_RELU,
    LINEAR
};

// 前向计算
tensor_data activate_forward(const tensor_data& input, activation act);

// 导数计算（用于反向传播）
tensor_data activate_derivative(const tensor_data& input, activation act);

// 名称转换
std::string activation_to_string(activation act);
activation string_to_activation(const std::string& str);
```

### 函数定义

| 激活函数 | `forward` | `derivative` | 范围 |
|----------|-----------|--------------|------|
| RELU | max(0, x) | x > 0 ? 1 : 0 | [0, +inf) |
| SIGMOID | 1/(1+e^(-x)) | f(x)*(1-f(x)) | (0, 1) |
| TANH | (e^x-e^(-x))/(e^x+e^(-x)) | 1-f(x)^2 | (-1, 1) |
| LEAKY_RELU | x >= 0 ? x : 0.01x | x >= 0 ? 1 : 0.01 | (-inf, +inf) |
| LINEAR | x | 1 | (-inf, +inf) |

---

## 3.4 损失函数 (`loss.h`)

```cpp
enum class loss {
    MSE,
    CROSS_ENTROPY,
    BINARY_CROSS_ENTROPY,
    MAE,
    HUBER
};

// 损失计算
float compute_loss(const tensor_data& predicted, const tensor_data& target, loss type);

// 梯度计算（用于反向传播）
tensor_data compute_loss_gradient(const tensor_data& predicted, const tensor_data& target, loss type);

// 名称转换
std::string loss_to_string(loss type);
loss string_to_loss(const std::string& str);
```

### 损失函数定义

| 损失 | `compute_loss` | `gradient` | 适用场景 |
|------|----------------|------------|----------|
| MSE | mean((y - ŷ)²) | 2*(ŷ - y)/N | 回归 |
| CROSS_ENTROPY | -sum(y*log(ŷ)) | ŷ - y | 多分类 |
| BCE | -mean(y*log(ŷ)+(1-y)*log(1-ŷ)) | (ŷ - y)/(ŷ*(1-ŷ)) | 二分类 |
| MAE | mean(|y - ŷ|) | sign(ŷ - y)/N | 回归（鲁棒） |
| HUBER | delta=1: 0.5*(y-ŷ)² if |...|<1 else |y-ŷ|-0.5 | 逐段 | 回归（抗异常值） |

---

## 3.5 优化器 (`optimizer.h`)

### 3.4.1 优化器基类与实现

```cpp
class optimizer_base {
public:
    virtual ~optimizer_base() = default;
    virtual void update(tensor_data& weight, const tensor_data& grad, const std::string& name) = 0;
    virtual void reset() = 0;
    virtual std::unique_ptr<optimizer_base> clone() const = 0;
    void set_lr(float lr);
    float get_lr() const;
protected:
    float m_lr = 0.001f;
};

enum class optimizer_type { SGD, ADAM, ADAMW };

class sgd_optimizer : public optimizer_base {     // SGD + momentum + nesterov
    float m_momentum = 0.0f;
    bool m_nesterov = false;
    std::unordered_map<std::string, tensor_data> m_velocity;  // 动量缓存
};

class adam_optimizer : public optimizer_base {     // Adam
    float m_beta1 = 0.9f, m_beta2 = 0.999f, m_epsilon = 1e-8f;
    int m_t = 0;
    std::unordered_map<std::string, tensor_data> m_m, m_v;    // 一阶/二阶矩
};

class adamw_optimizer : public optimizer_base {    // Adam with decoupled weight decay
    float m_beta1 = 0.9f, m_beta2 = 0.999f, m_epsilon = 1e-8f;
    float m_weight_decay = 0.01f;
    int m_t = 0;
};
```

### 3.4.2 学习率调度器

```cpp
enum class lr_scheduler_type { CONSTANT, STEP, EXPONENTIAL, COSINE, WARMUP_COSINE };

class lr_scheduler {
public:
    lr_scheduler(lr_scheduler_type type, float initial_lr, const lr_scheduler_config& cfg = {});
    
    void on_epoch_begin(int epoch);  // 返回当前 epoch 的学习率
    float get_current_lr() const;
    lr_scheduler_type get_type() const;
    
private:
    float m_initial_lr;
    lr_scheduler_type m_type;
    float m_current_lr;
    // 各策略参数:
    //  STEP:       gamma=0.1, step_size=30
    //  EXPONENTIAL: gamma=0.95
    //  COSINE:     T_max=100, eta_min=0
    //  WARMUP_COSINE: warmup_epochs=5, T_max=100, eta_min=0
};
```

### 3.4.3 梯度裁剪工具

```cpp
struct gradient_clipping {
    bool enabled = false;
    float max_norm = 1.0f;
    clip_type type = clip_type::GLOBAL_NORM;  // GLOBAL_NORM / VALUE
    
    void apply(std::vector<tensor_data*>& params, std::vector<tensor_data*>& grads);
};
```

---

## 3.6 并行计算 (`parallel.h`)

```cpp
class thread_pool {
public:
    explicit thread_pool(size_t num_threads = std::thread::hardware_concurrency());
    ~thread_pool();
    
    template<class F>
    auto enqueue(F&& f) -> std::future<decltype(f())>;
    
    size_t thread_count() const;
};

// 并行算法（免费函数）
template<typename Func>
void parallel_for(size_t start, size_t end, Func&& func, size_t num_threads = 0);

template<typename Iter, typename Func>
void parallel_for_each(Iter begin, Iter end, Func&& func, size_t num_threads = 0);

template<typename Iter, typename Func, typename T>
T parallel_reduce(Iter begin, Iter end, T init, Func&& func, size_t num_threads = 0);

template<typename Iter, typename Func>
std::vector<decltype(Func()(Iter()))> parallel_transform(
    Iter begin, Iter end, Func&& func, size_t num_threads = 0);
```

### 使用示例

```cpp
// 并行矩阵逐元素运算
parallel_for(0, N, [&](size_t i) {
    for (size_t j = 0; j < M; ++j) {
        C->at(i, j) = A->at(i, j) + B->at(i, j);
    }
});

// 并行 reduce（求和）
float total = parallel_reduce(data.begin(), data.end(), 0.0f,
    [](float acc, float val) { return acc + val; });
```

---

## 3.7 量化 (`quantization.h`)

```cpp
// 均匀量化
tensor_data quantize_linear(const tensor_data& input, int bits = 8);
tensor_data dequantize_linear(const tensor_data& quantized, float scale, float zero_point);

// 对称量化
tensor_data quantize_symmetric(const tensor_data& input, int bits = 8);
float get_scale(const tensor_data& input, int bits = 8);

// 量化感知训练工具
class quantization_observer {
    float m_min, m_max;       // 统计范围
    void observe(const tensor_data& tensor);
    float get_scale() const;
    float get_zero_point() const;
};
```

---

## 3.8 错误处理 (`error.h`)

```cpp
enum class network_error_code {
    SHAPE_MISMATCH,       // 张量形状不匹配
    INVALID_LAYER,        // 无效的层类型
    NOT_INITIALIZED,      // 网络未初始化
    LOAD_FAILED,          // 模型加载失败
    GPU_UNAVAILABLE,      // GPU 不可用
    NOT_IMPLEMENTED,      // 功能未实现
    UNSUPPORTED_ACTIVATION, // 不支持的激活函数
    DIMENSION_MISMATCH,   // 维度不匹配
    GRADIENT_NAN,         // 梯度出现 NaN
    VALUE_ERROR           // 值错误
};

class network_error : public std::runtime_error {
public:
    network_error_code code;
    network_error(network_error_code code, const std::string& msg);
};
```

---

## 3.9 二进制解析 (`binary_parser.h`)

模型二进制格式的低级读写工具：

```cpp
class binary_parser {
public:
    static std::vector<char> serialize(const tensor_data& tensor);
    static tensor_data deserialize(const std::vector<char>& data);
    static std::vector<char> pack(const std::vector<tensor_data>& tensors);
    static std::vector<tensor_data> unpack(const std::vector<char>& packed_data);
};
```

---

## 3.10 模型元数据 (`model_metadata.h`)

```cpp
struct model_metadata {
    std::string model_name;
    std::string version;
    std::string framework = "My_lib";
    std::string description;
    tensor_shape input_shape;
    tensor_shape output_shape;
    std::vector<std::string> layer_names;
    std::unordered_map<std::string, std::string> custom_tags;
    std::string timestamp;
    
    json to_json() const;
    static model_metadata from_json(const json& j);
};
```
