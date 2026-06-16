# 01 — 架构与设计哲学

> AI Network 模块的整体架构、设计模式与数据流向

## 整体架构（六层）

```
+---------------------------------------------------------------+
|                    Application Layer                            |
|  ai_cli / train / infer / chat / bench / gpu / yolov8         |
+---------------------------------------------------------------+
|                    Unified API Layer                             |
|  network / trainer / inference / data_loader / model_io        |
+---------------------------------------------------------------+
|                    Models Layer                                 |
|  ann_network / q_learning_agent                                |
+---------------------------------------------------------------+
|                    Layers Layer                                 |
|  dense_layer / conv2d_layer / pool2d_layer / batch_norm_layer  |
+---------------------------------------------------------------+
|                    Core Layer                                   |
|  tensor / activate / loss / optimizer / parallel / error /     |
|  quantization / binary_parser / model_metadata                 |
+---------------------------------------------------------------+
|                    GPU Layer                                    |
|  gpu_backend / gpu_buffer / compute_shaders / gpu_dispatcher   |
+---------------------------------------------------------------+
```

## 核心设计模式

### 1. CPU/GPU 双后端

每个网络层通过 `compute_backend` 枚举自动路由到 CPU 或 GPU，GPU 不可用时自动回退。

```cpp
// layers/dense_layer.h
enum class compute_backend { CPU, GPU };

class dense_layer {
    gpu::compute_backend backend = gpu::compute_backend::CPU;
    gpu::gpu_layer_data gpu_data;

    void forward(const std::vector<float>& input, int batch_size) {
        if (backend == gpu::compute_backend::GPU && gpu_data.is_valid()) {
            forward_gpu(input, batch_size);
        } else {
            forward_cpu(input, batch_size);
        }
    }
};
```

### 2. `result<T>` 零异常错误处理

参照 llama.cpp 设计，所有模块内部错误通过 `result<T>` 返回，零异常。

```cpp
// core/error.h
template<typename T>
struct result {
    network_error error = network_error::success;
    std::optional<T> value;
    std::string message;

    bool ok() const;
    const T& value() const;

    static result success(T val);
    static result failure(network_error err, std::string msg = "");
};

// 使用示例
auto shape_result = core::tensor_shape::from_string("(2, 3, 4)");
if (!shape_result.ok()) {
    std::cerr << shape_result.error_string() << std::endl;
    return;
}
auto shape = shape_result.value();
```

### 3. 优化器工厂 + LR Scheduler 组合

优化器通过工厂函数创建，LR 调度器以 `shared_ptr` 注入，可运行时切换。

```cpp
// core/optimizer.h
auto optim = core::create_optimizer(core::optimizer_type::_ADAM, 0.001f);
auto scheduler = std::make_shared<core::warmup_cosine_lr>(0.001f, 100, 10000);
optim->set_scheduler(scheduler);

for (int epoch = 0; epoch < epochs; epoch++) {
    for (auto& group : param_groups) {
        optim->update(group);
    }
    optim->step();   // 调度器更新 lr
    optim->new_epoch();
}
```

### 4. 兼容层注册式工厂

通过 `REGISTER_COMPATIBLE_LAYER` 宏零侵入扩展新模型。

```cpp
// Compatible/compatible_base.h
class compatible_factory {
    static compatible_factory& instance();
    void register_compatible(const std::string& name, creator_func creator);
    std::unique_ptr<compatible_base> create(const std::string& name);
};

// 注册示例
REGISTER_COMPATIBLE_LAYER("yolov8", yolov8_compatible)
```

### 5. GPU 着色器管线缓存

`gpu_backend` 内部缓存编译后的着色器管线，避免重复编译。

```cpp
class gpu_backend {
    std::unordered_map<std::string, std::shared_ptr<rhi::compute_shader_pipeline>> shader_cache;

    void clear_shader_cache();
    size_t get_shader_cache_size() const;
};
```

## 数据流向

### 训练流程

```
Input Data
    ↓
┌──────────────────────────────┐
│  Forward Pass                │
│  input → dense → activate    │
│       → dense → output       │
└──────────────────────────────┘
    ↓
┌──────────────────────────────┐
│  Loss Compute                │
│  loss(output, target)        │
└──────────────────────────────┘
    ↓
┌──────────────────────────────┐
│  Backward Pass               │
│  delta → weight_grad         │
│  → input_grad (chain rule)   │
└──────────────────────────────┘
    ↓
┌──────────────────────────────┐
│  Weight Update               │
│  w -= lr * grad              │
│  (optimizer + scheduler)     │
└──────────────────────────────┘
    ↓
Next Batch
```

### GPU 计算流程

```
Host Data (std::vector<float>)
    ↓ create_buffer()
GPU Buffer (gpu_buffer)
    ↓ upload_to_gpu()
GPU Memory (RHI buffer)
    ↓ set_shader() + dispatch()
GPU Compute (计算着色器执行)
    ↓ download_from_gpu()
GPU Buffer (结果)
    ↓ host_data
Host Data (std::vector<float>)
```

### 推理流程

```
Input → Forward Pass → Output
                           ↓
                    argmax / threshold
                           ↓
                   Predicted Result
```

## 模块层次依赖

```
api/        → models/ → layers/ → core/
                 ↗         ↗         ↗
gpu/         gpu/        gpu/
                ↘
Compatible/ → core/ + gpu/
```

**依赖原则**：
- `core/` 是最底层，不依赖任何其他模块
- `layers/` 依赖 `core/` 和 `gpu/`
- `models/` 依赖 `layers/`
- `api/` 依赖所有层
- `gpu/` 依赖 RHI（外部模块）
- `Compatible/` 可依赖 `core/`、`gpu/`、`api/`

## 构建系统

### 库目标

| 目标 | 类型 | 说明 |
|------|------|------|
| `mylib_ai_network` | STATIC | 主网络库（含 GPU 可选） |

### 编译选项

| 选项 | 默认 | 说明 |
|------|------|------|
| `AI_NETWORK_GPU_ENABLE` | ON | 启用 GPU 加速 |
| `AI_NETWORK_DX12_ENABLE` | ON (Win) | 启用 DirectX 12 后端 |
| `AI_NETWORK_OPENGL_ENABLE` | ON | 启用 OpenGL 后端 |
| `AI_NETWORK_RL_ENABLE` | ON | 启用强化学习模块 |
| `AI_NETWORK_PARALLEL_ENABLE` | ON | 启用多线程并行 |

### 依赖图

```
mylib_ai_network
├── Threads::Threads (并行)
├── nlohmann_json (序列化)
├── RHI (GPU 抽象层，可选)
│   ├── DirectX 12 (Windows)
│   └── OpenGL (跨平台)
└── 标准库 (C++20)
```
