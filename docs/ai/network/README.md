# AI Network 模块文档

> AI 神经网络计算模块 — 支持训练、推理、GPU 加速

## 文档索引

| # | 文档 | 内容概要 | 适用读者 |
|---|------|----------|----------|
| 1 | [架构与设计](01_architecture_and_design.md) | 五层架构、设计模式、数据流、构建系统 | 架构师 |
| 2 | [核心类型](02_core_types.md) | `tensor_data`、`result<T>`、量化、二进制解析、元数据 | 所有开发者 |
| 3 | [激活与损失](03_activate_and_loss.md) | 激活函数、MSE/CrossEntropy/MAE/Huber | 所有开发者 |
| 4 | [优化器与调度](04_optimizer_and_scheduler.md) | SGD/Adam/AdamW、LR Scheduler、梯度裁剪 | 所有开发者 |
| 5 | [网络层](05_layers.md) | 全连接、卷积、池化、批归一化、Dropout | 所有开发者 |
| 6 | [GPU 加速](06_gpu_acceleration.md) | GPU 后端、缓冲区、计算着色器、着色器缓存 | GPU 开发者 |
| 7 | [统一 API](07_api_layer.md) | `network`/`trainer`/`inference`/`data_loader`/`metrics` | 应用开发者 |
| 8 | [兼容层](08_compatible_layer.md) | `compatible_base`、YOLOv8/GGUF、GPU dispatch | 兼容层开发者 |
| 9 | [强化学习](09_reinforcement_learning.md) | `q_learning_agent` 模板类、Q 表、JSON 持久化 | RL 研究者 |

## Quick Start

### 构建一个简单网络并训练

```cpp
#include "AI/network/network.h"

using namespace AI::network;

// 方式一：链式 API（推荐）
api::network net;
net.add_dense(784, 128, core::_RELU)
   .activate(api::network::activate_type::_RELU)
   .add_dense(128, 10)
   .activate(api::network::activate_type::_SIGMOID)
   .optimizer(api::network::optimizer_type::_ADAM, 0.001f);

// 训练
api::trainer trainer(net);
auto result = trainer.fit(train_data, labels, 100, 32, 0.001f);
std::cout << "最终损失: " << result.final_loss << std::endl;

// 推理
api::inference engine(net);
auto output = engine.predict(test_input);
int predicted_class = engine.argmax(output);
```

### 使用 GPU 加速

```cpp
#include "AI/network/gpu/gpu_backend.h"

// GPU 管理器自动检测最佳后端
gpu::gpu_compute_manager& gpu = gpu::gpu_compute_manager::instance();
gpu.initialize();  // 自动选择 DX12 / OpenGL

// GPU 矩阵乘法
auto A = gpu.get_backend().create_buffer(M * K);
auto B = gpu.get_backend().create_buffer(K * N);
auto C = gpu.get_backend().create_buffer(M * N);
gpu.get_backend().upload_to_gpu(A);
gpu.get_backend().upload_to_gpu(B);
gpu.get_backend().run_matmul(M, N, K, A, B, C);
gpu.get_backend().download_from_gpu(C);
```

### 强化学习

```cpp
#include "AI/network/rl/q_learning.h"

rl::q_learning_agent<int, int> agent;
agent.set_config({.alpha = 0.1f, .gamma = 0.99f, .epsilon = 0.1f});

auto action = agent.choose_action(state, actions);
agent.update(state, action, reward, next_state, next_actions);
```

## 目录结构

```
include/AI/network/
├── network.h                       # 统一入口
├── core/                           # 核心类型与工具
│   ├── error.h                     # 错误码与 result<T>
│   ├── tensor.h                    # 张量形状与数据容器
│   ├── activate.h                  # 激活函数
│   ├── loss.h                      # 损失函数
│   ├── optimizer.h                 # 优化器与 LR 调度器
│   ├── parallel.h                  # 线程池与并行工具
│   ├── quantization.h              # 量化类型（Q4/Q8）
│   ├── binary_parser.h             # 二进制文件读写
│   └── model_metadata.h            # 模型元数据
├── layers/                         # 网络层
│   ├── dense_layer.h               # 全连接层
│   ├── conv_layer.h                # 卷积层、池化层、展平层
│   └── norm_layer.h                # 批归一化、Dropout
├── models/                         # 网络模型
│   └── ann_network.h               # 人工神经网络
├── gpu/                            # GPU 加速
│   ├── gpu_backend.h               # GPU 后端与缓冲区
│   └── compute_shaders.h           # GLSL/HLSL 计算着色器
├── api/                            # 统一 API
│   ├── api.h                       # API 入口
│   ├── network.h                   # 链式网络构建器
│   ├── network_base.h              # 网络抽象基类
│   ├── native_network.h            # 原生网络适配器
│   ├── trainer.h                   # 训练器
│   ├── inference.h                 # 推理器
│   ├── data_loader.h               # 数据加载器
│   ├── model_io.h                  # 模型序列化
│   └── metrics.h                   # 评估指标
├── rl/                             # 强化学习
│   └── q_learning.h                # Q-Learning 智能体
└── Compatible/                     # 兼容层（YOLOv8/GGUF）
    ├── compatible_base.h           # 兼容层基类与工厂
    ├── compatible_gpu_backend.h    # 兼容层 GPU 管理器
    ├── gpu_dispatch.h              # GPU dispatch 辅助
    ├── compatible_types.h          # 兼容层类型定义
    └── gpu_manager.h               # GPU 资源管理

src/ai_network/                     # 源文件实现
├── core/
├── layers/
├── models/
├── gpu/
├── api/
├── rl/
└── Compatible/
```

## 构建系统

### CMake

```cmake
# 主 CMakeLists.txt
option(AI_NETWORK_GPU "启用 GPU 加速" ON)
option(AI_NETWORK_RL  "启用强化学习"  ON)

# 链接
target_link_libraries(your_target PRIVATE mylib_ai_network)

# GPU 后端（可选）
if(AI_NETWORK_GPU)
    target_link_libraries(your_target PRIVATE mylib_rhi)
    if(WIN32)
        target_compile_definitions(your_target PRIVATE AI_NETWORK_GPU_ENABLE AI_NETWORK_DX12_ENABLE)
        target_link_libraries(your_target PRIVATE d3d12 dxgi d3dcompiler)
    else()
        target_compile_definitions(your_target PRIVATE AI_NETWORK_GPU_ENABLE AI_NETWORK_OPENGL_ENABLE)
    endif()
endif()
```

### 依赖项

| 依赖 | 必需 | 用途 |
|------|------|------|
| C++20 标准库 | ✅ | 基础设施 |
| 线程池 (`mylib_thread`) | ✅ | 并行计算 |
| nlohmann_json | ✅ | 模型序列化、RL Q 表持久化 |
| RHI 模块 | 可选 | GPU 后端抽象（DX12/OpenGL） |
| OpenSSL | 可选 | 加密通信（如涉及网络传输） |

### 代码入口

```cpp
// 包含整个网络模块
#include "AI/network/network.h"

// 或按需包含
#include "AI/network/core/tensor.h"
#include "AI/network/layers/dense_layer.h"
#include "AI/network/gpu/gpu_backend.h"
```
