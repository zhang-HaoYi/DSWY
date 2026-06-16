# 06 — GPU 加速

> `gpu_backend`、`gpu_buffer`、计算着色器、着色器缓存、GPU 管理器

## 设计理念

GPU 加速模块基于 RHI（渲染硬件接口）抽象层，支持 DirectX 12 和 OpenGL 双后端。
每个网络层自动检测 GPU 可用性，不可用时回退到 CPU。

```
gpu_backend (抽象层)
    ├── DirectX 12 后端 (Windows)
    └── OpenGL 后端 (跨平台)
         ↕
    RHI (rendering hardware interface)
         ↕
    compute_shader_dispatcher
```

---

## GPU 类型定义

**头文件**: `gpu/gpu_backend.h`
**命名空间**: `AI::network::gpu`

### `compute_backend` — 计算后端

```cpp
enum class compute_backend { CPU, GPU };
```

### `gpu_backend_type` — GPU 后端类型

```cpp
enum class gpu_backend_type {
    none,       // 无 GPU
    directx12,  // DirectX 12 (Windows)
    opengl,     // OpenGL (跨平台)
    vulkan,     // Vulkan (预留)
    metal,      // Metal (macOS，预留)
};
```

### `gpu_device_info` — GPU 设备信息

```cpp
struct gpu_device_info {
    gpu_backend_type backend = gpu_backend_type::none;
    std::string device_name;
    size_t vram_mb = 0;
    uint32_t compute_units = 0;
    uint32_t max_work_group_size = 0;
    bool is_initialized = false;
};
```

### 后端选择工具

| 函数 | 说明 |
|------|------|
| `get_platform_priority()` | 获取当前平台的后端优先级列表 |
| `is_backend_available(type)` | 检查指定后端是否可用 |
| `select_best_backend()` | 选择最佳可用后端 |

```cpp
// 自动选择最佳后端
auto best = gpu::select_best_backend();
if (best != gpu::gpu_backend_type::none) {
    gpu_manager.initialize(best);
}
```

---

## GPU 缓冲区

### `gpu_buffer` — GPU 数据缓冲区

```cpp
class gpu_buffer {
public:
    std::unique_ptr<rhi::buffer> buffer;    // RHI 缓冲区
    size_t element_count = 0;                // 元素数量
    std::vector<float> host_data;            // 主机端数据

    gpu_buffer() = default;
    gpu_buffer(gpu_buffer&& other) noexcept;
    gpu_buffer& operator=(gpu_buffer&& other) noexcept;

    size_t size_bytes() const;  // element_count * sizeof(float)
};
```

**生命周期管理**:

```
create_buffer(N)
    ↓
gpu_buffer { host_data: N floats, buffer: null }
    ↓ upload_to_gpu()
gpu_buffer { host_data: N floats, buffer: rhi_buffer }
    ↓ GPU 计算
gpu_buffer { host_data: N floats, buffer: rhi_buffer (结果) }
    ↓ download_from_gpu()
gpu_buffer { host_data: 结果, buffer: rhi_buffer }
```

---

## GPU 后端

### `gpu_backend` — 核心 GPU 接口

```cpp
class gpu_backend {
public:
    // 初始化/关闭
    bool initialize(gpu_backend_type preferred = gpu_backend_type::none);
    void shutdown();

    // 状态查询
    bool is_initialized() const;
    gpu_backend_type get_backend_type() const;
    rhi::device* get_device() const;
    std::shared_ptr<rhi::device> get_device_shared() const;
    const gpu_device_info& get_device_info() const;

    // 缓冲区操作
    gpu_buffer create_buffer(size_t element_count);
    bool upload_to_gpu(gpu_buffer& buf);
    bool download_from_gpu(gpu_buffer& buf);

    // 矩阵运算
    bool run_matmul(int M, int N, int K,
                    gpu_buffer& A, gpu_buffer& B, gpu_buffer& C);

    // 逐元素运算
    bool run_elementwise_add(size_t count,
                             gpu_buffer& A, gpu_buffer& B, gpu_buffer& C);
    bool run_elementwise_mul(size_t count,
                             gpu_buffer& A, gpu_buffer& B, gpu_buffer& C);

    // 激活函数
    bool run_activation(size_t count,
                        gpu_buffer& input, gpu_buffer& output, int act_type);

    // 卷积
    bool run_conv2d(int batch, int in_channels, int out_channels,
                    int height, int width, int kernel_size,
                    int stride, int padding,
                    gpu_buffer& input, gpu_buffer& weights,
                    gpu_buffer& bias, gpu_buffer& output);

    // 性能测试
    float benchmark_matmul(int size, int iterations = 10);
    std::string get_backend_summary() const;

    // 着色器缓存
    void clear_shader_cache();
    size_t get_shader_cache_size() const;
};
```

**使用示例**:

```cpp
gpu::gpu_backend backend;
backend.initialize();  // 自动选择最佳后端

// 矩阵乘法 C = A * B
int M = 256, N = 256, K = 256;
auto A = backend.create_buffer(M * K);
auto B = backend.create_buffer(K * N);
auto C = backend.create_buffer(M * N);

// 填充数据
for (size_t i = 0; i < A.host_data.size(); i++) A.host_data[i] = 1.0f;
for (size_t i = 0; i < B.host_data.size(); i++) B.host_data[i] = 1.0f;

// 上传 → 计算 → 下载
backend.upload_to_gpu(A);
backend.upload_to_gpu(B);
backend.run_matmul(M, N, K, A, B, C);
backend.download_from_gpu(C);

// C.host_data[0] 应该等于 K (256)
```

---

## GPU 计算管理器（单例）

```cpp
class gpu_compute_manager {
public:
    static gpu_compute_manager& instance();  // 全局单例

    bool initialize(gpu_backend_type preferred = gpu_backend_type::none);
    void shutdown();
    gpu_backend& get_backend();
    bool is_initialized() const;
    std::string get_info() const;
    float benchmark(int matmul_size = 1024, int iterations = 10);
};

// 全局便捷函数
bool initialize_gpu(gpu_backend_type preferred = gpu_backend_type::none);
void shutdown_gpu();
bool is_gpu_available();
```

**使用示例**:

```cpp
// 全局初始化（程序启动时）
gpu::gpu_compute_manager::instance().initialize();

// 获取后端
auto& backend = gpu::gpu_compute_manager::instance().get_backend();

// 性能测试
float gflops = gpu::gpu_compute_manager::instance().benchmark(1024, 100);
std::cout << "GPU 性能: " << gflops << " GFLOPS" << std::endl;

// 程序退出时
gpu::gpu_compute_manager::instance().shutdown();
```

---

## GPU 层数据

### `gpu_layer_data` — 网络层 GPU 数据

```cpp
class gpu_layer_data {
public:
    gpu_buffer weights, bias, input, output;
    gpu_buffer gradients, weight_gradients, bias_gradients;
    size_t input_size = 0, output_size = 0, weight_size = 0;

    void upload_weights(gpu_backend& backend);
    void download_output(gpu_backend& backend);
    void download_gradients(gpu_backend& backend);
};
```

网络层内部自动管理 `gpu_layer_data`，开发者无需直接操作。

---

## 计算着色器

**头文件**: `gpu/compute_shaders.h`
**命名空间**: `AI::network::gpu::shaders`

### 着色器类型

| 类别 | 着色器 | 说明 |
|------|--------|------|
| 矩阵运算 | `matmul_compute_shader` | 16×16 tiling，共享内存优化 |
| 逐元素 | `elementwise_add_shader` | 逐元素加法 |
| 逐元素 | `elementwise_mul_shader` | 逐元素乘法 |
| 激活函数 | `relu_activation_shader` | ReLU |
| 激活函数 | `leaky_relu_activation_shader` | Leaky ReLU |
| 激活函数 | `sigmoid_activation_shader` | Sigmoid |
| 激活函数 | `tanh_activation_shader` | Tanh |
| 激活函数 | `elu_activation_shader` | ELU |
| 激活函数 | `selu_activation_shader` | SELU |
| 激活函数 | `swish_activation_shader` | Swish |
| 激活函数 | `mish_activation_shader` | Mish |
| 激活函数 | `softmax_activation_shader` | Softmax |
| 激活函数 | `softplus_activation_shader` | Softplus |
| 卷积 | `conv2d_compute_shader` | 2D 卷积 |
| 池化 | `max_pool2d_compute_shader` | 最大池化 |
| 池化 | `avg_pool2d_compute_shader` | 平均池化 |
| 归一化 | `batch_norm_compute_shader` | 批归一化 |
| 归一化 | `layer_norm_compute_shader` | 层归一化 |
| 反向传播 | `matmul_backward_shader` | 矩阵乘法反向 |
| 反向传播 | `activation_backward_shader` | 激活反向 |

### 着色器选择函数

```cpp
// 按后端获取着色器
std::string get_matmul_shader(gpu_backend_type backend);
std::string get_elementwise_add_shader(gpu_backend_type backend);
std::string get_elementwise_mul_shader(gpu_backend_type backend);
std::string get_conv2d_shader(gpu_backend_type backend);

// 按激活类型获取着色器
std::string get_activation_shader_by_type(int act_type, gpu_backend_type backend);

// 按操作类型获取着色器
std::string get_pooling_shader(bool is_max, gpu_backend_type backend);
std::string get_norm_shader(bool is_batch_norm, gpu_backend_type backend);
```

### 着色器架构

```
GLSL 着色器 (OpenGL)
    ↓ 转换
HLSL 着色器 (DirectX 12)
    ↓ 编译
计算着色器管线 (compute_shader_pipeline)
    ↓ 缓存
着色器缓存 (shader_cache)
```

每个着色器同时提供 GLSL 和 HLSL 版本：
- GLSL: `#version 430`, `layout(local_size_x=256) in`
- HLSL: `[numthreads(256, 1, 1)]`

---

## GPU 自动回退

网络层在前向/反向传播时自动检测 GPU 可用性：

```cpp
// layers/dense_layer.h
void dense_layer::forward(const std::vector<float>& input, int batch_size) {
    if (backend == gpu::compute_backend::GPU && gpu_data.is_valid()) {
        forward_gpu(input, batch_size);  // GPU 加速路径
    } else {
        forward_cpu(input, batch_size);  // CPU 回退
    }
}
```

**启用 GPU 加速**:

```cpp
// 方式一：全局初始化
gpu::initialize_gpu();

// 方式二：指定后端
gpu::initialize_gpu(gpu::gpu_backend_type::directx12);

// 方式三：通过管理器
gpu::gpu_compute_manager::instance().initialize();
```
