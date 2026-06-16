# 08 — 兼容层

> `compatible_base`、YOLOv8/GGUF 兼容、GPU dispatch、兼容工厂

## 设计理念

兼容层提供统一的模型适配接口，将第三方模型（YOLOv8、GGUF 等）无缝集成到 mylib 网络框架中。
通过注册式工厂 + GPU dispatch，实现零侵入扩展。

---

## 兼容层基类

**头文件**: `Compatible/compatible_base.h`
**命名空间**: `AI::network::compatible`

### `compatible_status` — 兼容层状态

```cpp
enum class compatible_status {
    NOT_EVALUATED,   // 未评估
    EVALUATING,      // 评估中
    EVALUATED,       // 已评估
    INTEGRATING,     // 整合中
    INTEGRATED,      // 已整合
    FAILED           // 失败
};
```

### `compatible_base` — 兼容层抽象基类

```cpp
class compatible_base {
public:
    virtual ~compatible_base() = default;

    virtual std::string name() const = 0;
    virtual std::string version() const;                    // "1.0.0"
    virtual compatible_status status() const = 0;

    virtual std::vector<operator_eval_result> evaluate_operators() = 0;
    virtual std::vector<integration_candidate> identify_universal_components() = 0;
    virtual integration_result integrate_to_core() = 0;
    virtual bool verify_integration() = 0;
    virtual std::string generate_report() const = 0;

    void set_config(const compatible_config& config);
    const compatible_config& get_config() const;
    std::vector<std::string> get_supported_operators() const;
    std::vector<std::string> get_unsupported_operators() const;
};
```

### `compatible_config` — 兼容配置

```cpp
struct compatible_config {
    bool enable_gpu = true;                      // 启用 GPU 加速
    bool auto_integrate = false;                 // 自动整合
    std::string backend_preference = "auto";     // GPU 后端偏好
    std::map<std::string, std::string> extra;    // 自定义配置
};
```

### `operator_eval_result` — 算子评估结果

```cpp
struct operator_eval_result {
    std::string operator_name;
    bool is_supported;
    float performance_score;     // 0-1，性能评分
    std::string notes;
};
```

### `integration_candidate` — 整合候选

```cpp
struct integration_candidate {
    std::string component_name;
    std::string target_module;    // 目标模块
    float compatibility_score;    // 0-1，兼容性评分
    std::string integration_plan;
};
```

### `integration_result` — 整合结果

```cpp
struct integration_result {
    bool success;
    std::vector<std::string> integrated_components;
    std::vector<std::string> failed_components;
    std::string report;
};
```

---

## 兼容层工厂

### `compatible_factory` — 注册式工厂（单例）

```cpp
class compatible_factory {
public:
    using creator_func = std::function<std::unique_ptr<compatible_base>()>;

    static compatible_factory& instance();
    void register_compatible(const std::string& name, creator_func creator);
    std::unique_ptr<compatible_base> create(const std::string& name);
    std::vector<std::string> get_registered_names() const;
};
```

### 注册宏

```cpp
// 零侵入注册
REGISTER_COMPATIBLE_LAYER("yolov8", yolov8_compatible)
REGISTER_COMPATIBLE_LAYER("gguf", gguf_compatible)
```

**使用示例**:

```cpp
// 注册（通常在源文件静态初始化时）
REGISTER_COMPATIBLE_LAYER("yolov8", yolov8_compatible)

// 使用
auto factory = compatible_factory::instance();
auto yolov8 = factory.create("yolov8");

// 评估算子
auto results = yolov8->evaluate_operators();
for (auto& r : results) {
    std::cout << r.operator_name << ": "
              << (r.is_supported ? "支持" : "不支持")
              << " (性能: " << r.performance_score << ")" << std::endl;
}

// 识别可整合组件
auto candidates = yolov8->identify_universal_components();

// 整合到核心
auto result = yolov8->integrate_to_core();
if (result.success) {
    std::cout << "整合成功: " << result.integrated_components.size() << " 个组件" << std::endl;
}

// 验证
bool ok = yolov8->verify_integration();

// 报告
std::string report = yolov8->generate_report();
```

---

## 兼容层 GPU 管理器

**头文件**: `Compatible/compatible_gpu_backend.h`
**命名空间**: `AI::network::compatible`

### `compatible_gpu_config` — GPU 配置

```cpp
struct compatible_gpu_config {
    gpu::gpu_backend_type preferred_backend = gpu::gpu_backend_type::none;
    bool auto_fallback = true;                   // GPU 不可用时自动回退 CPU
    size_t buffer_pool_size = 64;                // 缓冲池大小
    bool enable_profiling = false;               // 启用性能分析
};
```

### `gpu_op_stats` — GPU 操作统计

```cpp
struct gpu_op_stats {
    size_t total_dispatches = 0;       // 总调度次数
    size_t gpu_dispatches = 0;         // GPU 调度次数
    size_t cpu_fallbacks = 0;          // CPU 回退次数
    float avg_gpu_time_ms = 0.0f;      // 平均 GPU 耗时
    float avg_cpu_time_ms = 0.0f;      // 平均 CPU 耗时
};
```

### `compatible_gpu_manager` — GPU 管理器（单例）

```cpp
class compatible_gpu_manager {
public:
    static compatible_gpu_manager& instance();

    // 初始化/关闭
    bool initialize(const compatible_gpu_config& config = {});
    void shutdown();

    // 状态
    bool is_initialized() const;
    bool is_gpu_available() const;
    gpu::gpu_backend_type get_backend_type() const;
    gpu::gpu_backend& get_backend();
    const gpu_op_stats& get_stats() const;
    void reset_stats();

    // 缓冲区管理（带池化）
    gpu::gpu_buffer create_buffer(size_t element_count);
    void return_buffer(gpu::gpu_buffer&& buf);
    bool upload(gpu::gpu_buffer& buf);
    bool download(gpu::gpu_buffer& buf);

    // YOLOv8 专用 GPU 操作（GPU 加速 + CPU 自动回退）
    bool run_max_pool_same(const float* input, float* output,
                           int batch, int channels, int h, int w, int pool_size);
    bool run_concat_2(const float* tensor_a, const float* tensor_b, float* output,
                      int batch, int ch_a, int ch_b, int h, int w);
    bool run_dfl_decode(const float* feature_map, float* decoded,
                        int batch, int h, int w, int channels, int reg_max, int stride);
    bool run_sigmoid(const float* input, float* output, size_t count);
    bool run_silu(const float* input, float* output, size_t count);
    bool run_elementwise_add(const float* a, const float* b, float* output, size_t count);

    // 性能测试
    std::string benchmark();
    std::string get_status() const;
};
```

### 便捷函数

```cpp
bool initialize_compatible_gpu(const compatible_gpu_config& config = {});
void shutdown_compatible_gpu();
bool is_compatible_gpu_available();
```

**使用示例**:

```cpp
// 初始化
compatible_gpu_manager::instance().initialize({
    .preferred_backend = gpu::gpu_backend_type::directx12,
    .auto_fallback = true,
    .buffer_pool_size = 128
});

// YOLOv8 GPU 操作
auto& mgr = compatible_gpu_manager::instance();
mgr.run_max_pool_same(input, output, 1, 64, 80, 80, 2);
mgr.run_sigmoid(input, output, count);
mgr.run_dfl_decode(feature, decoded, 1, 80, 80, 64, 16, 8);

// 统计
auto stats = mgr.get_stats();
std::cout << "GPU 调度: " << stats.gpu_dispatches
          << " / " << stats.total_dispatches << std::endl;

// 状态
std::cout << mgr.get_status() << std::endl;
```

---

## GPU Dispatch 辅助类

**头文件**: `Compatible/gpu_dispatch.h`
**命名空间**: `AI::network::compatible`

```cpp
class gpu_dispatcher {
public:
    bool initialize(gpu::gpu_backend& backend);

    // 池化
    bool dispatch_max_pool2d_same(const float* input, float* output,
                                  int batch, int channels, int h, int w, int pool_size);

    // 拼接
    bool dispatch_concat_2(const float* tensor_a, const float* tensor_b, float* output,
                           int batch, int ch_a, int ch_b, int h, int w);

    // DFL 解码
    bool dispatch_dfl_decode(const float* feature_map, float* decoded,
                             int batch, int h, int w, int channels, int reg_max, int stride);

    // 激活函数
    bool dispatch_sigmoid(const float* input, float* output, size_t count);
    bool dispatch_silu(const float* input, float* output, size_t count);

    // 逐元素
    bool dispatch_elementwise_add(const float* a, const float* b, float* output, size_t count);

    // 状态
    bool is_ready() const;
    gpu::gpu_backend_type get_backend_type() const;
};
```

**使用示例**:

```cpp
gpu::gpu_backend backend;
backend.initialize();

gpu_dispatcher dispatcher;
dispatcher.initialize(backend);

// DFL 解码
dispatcher.dispatch_dfl_decode(
    feature_map, decoded,
    batch=1, h=80, w=80, channels=64, reg_max=16, stride=8
);
```

---

## 集成流程

```
1. 注册兼容层
   REGISTER_COMPATIBLE_LAYER("yolov8", yolov8_compatible)

2. 创建实例
   auto layer = factory.create("yolov8");

3. 评估算子
   auto results = layer->evaluate_operators();

4. 识别可整合组件
   auto candidates = layer->identify_universal_components();

5. 整合到核心
   auto result = layer->integrate_to_core();

6. 验证
   bool ok = layer->verify_integration();

7. 生成报告
   std::string report = layer->generate_report();
```
