# AI Network 模块

神经网络计算模块，提供完整的深度学习基础设施，包括网络层、激活函数、损失函数、优化器、GPU 加速、强化学习支持、YOLOv8 兼容层、HTTP连接池和统一 API（PyTorch/Keras 风格）。

## 目录结构

```
network/
├── network.h              # 模块统一入口头文件
├── core/                  # 核心组件
│   ├── error.h            # 统一错误处理 (result<T> + network_error) [新增]
│   ├── activate.h         # 激活函数（ReLU、Sigmoid、Tanh、LeakyReLU、SiLU等）
│   ├── loss.h/.cpp        # 损失函数（MSE、交叉熵、Huber 等）
│   ├── optimizer.h/.cpp   # 优化器（SGD、Adam、AdamW）及学习率调度器
│   └── parallel.h         # 并行计算（线程池、并行算法）
├── client/                # HTTP客户端工具 [新增]
│   └── http_connection_pool.h  # HTTP连接池（线程安全、健康检查、自动重连）
├── gpu/                   # GPU 加速
│   ├── gpu_backend.h      # GPU 计算后端（DX12/OpenGL）
│   └── compute_shaders.h  # 计算着色器（矩阵乘法、卷积、激活函数）
├── layers/                # 网络层
│   ├── layer.h/.cpp       # 全连接层基类
│   ├── dense_layer.h/.cpp # 全连接层（支持 GPU）
│   ├── conv_layer.h/.cpp  # 卷积层、池化层、展平层 [拆分为.h+.cpp]
│   └── norm_layer.h/.cpp  # 归一化层（BatchNorm、Dropout）[拆分为.h+.cpp]
├── models/                # 网络模型
│   └── ann_network.h/.cpp # 人工神经网络（MLP, Adam bug已修复）
├── rl/                    # 强化学习
│   └── q_learning.h       # Q-Learning 算法
├── Compatible/            # 兼容层（v1.0）
│   ├── compatible_base.h  # 基类接口
│   ├── operator_evaluator.h # 算子评估器
│   ├── component_merger.h # 组件合并器
│   ├── third_party_review.h # 第三方库评审
│   ├── compatible_gpu_backend.h
│   └── yolov8/           # YOLOv8 专用兼容层
│       ├── yolov8.h      # 统一入口
│       ├── core/         # 核心组件（SiLU、边界框工具、NMS）
│       ├── layers/       # YOLOv8 特有层（C2f、SPPF、检测头）
│       └── parser/       # 自有 YAML 解析器
└── api/                   # 统一 API（PyTorch/Keras 风格）
    ├── network_base.h    # 抽象基类 + 工厂模式
    ├── network.h         # 继承 network_base 的统一网络类 [重构]
    ├── native_network.h  # 原生网络适配器（ann_network -> network_base）[新增]
    ├── trainer.h         # 训练器与训练配置（复用 core/optimizer 调度器）
    ├── inference.h       # 推理器与推理配置
    ├── data_loader.h     # 数据加载器（仿 PyTorch DataLoader）
    ├── model_io.h        # 模型序列化
    └── metrics.h         # 性能指标（复用 core/loss 函数）
```

## 核心组件说明

### 激活函数 (core/activate.h)

支持三种基础激活函数：

| 类型 | 枚举值 | 输出范围 | 适用场景 |
|------|--------|----------|----------|
| ReLU | `_RELU` | [0, +∞) | 卷积神经网络、隐藏层 |
| Sigmoid | `_SIGMOID` | (0, 1) | 二分类输出层 |
| Tanh | `_TANH` | (-1, 1) | RNN、隐藏层 |

### 损失函数 (core/loss.h)

| 损失函数 | 函数名 | 适用场景 |
|----------|--------|----------|
| 均方误差 | `mse()` | 回归任务 |
| 交叉熵 | `cross_entropy()` | 多分类任务 |
| 二元交叉熵 | `binary_cross_entropy()` | 二分类任务 |
| 平均绝对误差 | `mae()` | 回归任务（鲁棒） |
| Huber 损失 | `huber_loss()` | 回归任务（对异常值鲁棒） |

### 优化器 (core/optimizer.h)

| 优化器 | 类名 | 特点 |
|--------|------|------|
| SGD | `sgd_optimizer` | 基础随机梯度下降，支持动量 |
| Adam | `adam_optimizer` | 自适应矩估计，收敛快 |
| AdamW | `adamw_optimizer` | 解耦权重衰减，泛化性好 |

**学习率调度器**：
- `constant_lr` - 固定学习率
- `step_lr` - 阶梯衰减
- `exponential_lr` - 指数衰减
- `cosine_annealing_lr` - 余弦退火
- `warmup_cosine_lr` - 预热 + 余弦退火

### 网络层 (layers/)

| 层类型 | 类名 | 功能 |
|--------|------|------|
| 全连接层 | `layer` / `dense_layer` | 基础线性变换 |
| 卷积层 | `conv2d_layer` | 2D 卷积运算 |
| 最大池化 | `max_pool2d_layer` | 下采样 |
| 平均池化 | `avg_pool2d_layer` | 下采样 |
| 批归一化 | `batch_norm_layer` | 加速训练、稳定收敛 |
| Dropout | `dropout_layer` | 正则化、防止过拟合 |
| 展平层 | `flatten_layer` | 维度展平 |

### GPU 加速 (gpu/)

- **计算后端**：支持 DirectX 12 和 OpenGL
- **加速操作**：矩阵乘法、卷积运算、激活函数、池化运算
- **自动回退**：GPU 不可用时自动切换到 CPU
- **RHI调度器集成**：已完成集成，支持计算着色器GPU加速（2026-06-08新增）
- **GPU dispatch**：池化、拼接、DFL解码、激活函数等操作均支持真正的GPU加速

### 强化学习 (rl/)

`q_learning_agent` 模板类提供：
- Q 表管理
- ε-贪心策略
- Q 值更新
- 模型保存/加载

## 使用示例

### 基础 MLP 网络

```cpp
#include "AI/network/network.h"

using namespace AI::network;

// 创建网络
models::ann_network net;

// 添加层：输入784 -> 隐藏256 -> 隐藏128 -> 输出10
net.add_layer(784, 256, core::_RELU);
net.add_layer(256, 128, core::_RELU);
net.add_layer(128, 10, core::_SIGMOID);

// 设置优化器
net.set_optimizer(models::ann_network::_ADAM);

// 初始化权重
net.init_weights();

// 训练循环
std::vector<float> input(784);   // 输入数据
std::vector<float> target(10);   // 目标标签

for (int epoch = 0; epoch < 100; ++epoch) {
    // 前向传播
    auto output = net.forward(input, 1);
    
    // 计算损失梯度
    std::vector<float> loss_grad(10);
    for (int i = 0; i < 10; ++i) {
        loss_grad[i] = output[i] - target[i];
    }
    
    // 反向传播
    net.backward(loss_grad, 1);
    
    // 更新权重
    net.update_weights(0.001f);
}

// 保存模型
net.save_model("model.json");
```

### 使用优化器和学习率调度

```cpp
#include "AI/network/network.h"

using namespace AI::network::core;

// 创建 Adam 优化器
auto optimizer = std::make_unique<adam_optimizer>(0.001f, 0.9f, 0.999f);

// 设置余弦退火学习率调度器
auto scheduler = std::make_shared<warmup_cosine_lr>(
    0.001f,   // 基础学习率
    1000,     // 预热步数
    10000,    // 总步数
    0.0001f   // 最小学习率
);
optimizer->set_scheduler(scheduler);

// 更新参数
param_group group;
group.params = &weights;
group.grads = &gradients;
optimizer->update(group);
optimizer->step();
```

### 卷积神经网络

```cpp
#include "AI/network/network.h"

using namespace AI::network::layers;

// 创建卷积层
conv2d_layer conv1(1, 32, 3, 1, 1, core::_RELU);  // 1通道输入，32通道输出，3x3卷积
conv1.set_input_shape(28, 28);  // MNIST 图像尺寸

// 创建池化层
max_pool2d_layer pool1(2, 2);  // 2x2 最大池化
pool1.set_input_shape(32, 28, 28);

// 创建全连接层
dense_layer fc1(32 * 14 * 14, 128, core::_RELU);
dense_layer fc2(128, 10, core::_SIGMOID);

// 前向传播
std::vector<float> input(1 * 28 * 28);
conv1.forward(input, 1);
pool1.forward(conv1.output, 1);

// 展平
flatten_layer flatten;
flatten.set_input_shape(32, 14, 14);
std::vector<float> flat_output;
flatten.forward(pool1.output, 1, flat_output);

// 全连接层
fc1.forward(flat_output, 1);
fc2.forward(fc1.output, 1);
```

### 强化学习 Q-Learning

```cpp
#include "AI/network/network.h"

using namespace AI::network::rl;

// 定义状态和动作类型
using State = int;
using Action = int;

// 创建 Q-Learning 智能体
q_learning_agent<State, Action>::config cfg;
cfg.alpha = 0.1f;       // 学习率
cfg.gamma = 0.99f;      // 折扣因子
cfg.epsilon = 0.1f;     // 探索率

q_learning_agent<State, Action> agent(cfg);

// 设置动作生成器
agent.set_action_generator([](const State& s) {
    return std::vector<Action>{0, 1, 2, 3};  // 可用动作列表
});

// 训练循环
State state = get_current_state();
Action action = agent.choose_action(state);
State next_state = execute_action(action);
float reward = get_reward();

// 更新 Q 值
agent.update(state, action, reward, next_state);

// 衰减探索率
agent.decay_epsilon();

// 保存模型
agent.save("q_table.json");
```

### GPU 加速

```cpp
#include "AI/network/network.h"

using namespace AI::network::gpu;

// 初始化 GPU 计算管理器
auto& manager = gpu_compute_manager::instance();
if (manager.initialize(gpu_backend_type::directx12)) {
    std::cout << manager.get_info() << std::endl;
    
    // 性能测试
    float time_ms = manager.benchmark(1024, 10);
    std::cout << "矩阵乘法 1024x1024 耗时: " << time_ms << " ms" << std::endl;
}

// 使用 GPU 加速的层
layers::dense_layer gpu_layer(784, 256, core::_RELU);
gpu_layer.backend = compute_backend::GPU;
```

### 并行计算

```cpp
#include "AI/network/network.h"

using namespace AI::network::core::parallel;

// 创建线程池
thread_pool pool(4);

// 并行执行任务
auto future1 = pool.enqueue([]() { return compute_task_1(); });
auto future2 = pool.enqueue([]() { return compute_task_2(); });

std::cout << "结果1: " << future1.get() << std::endl;
std::cout << "结果2: " << future2.get() << std::endl;

// 并行 for 循环
std::vector<float> data(10000);
parallel_for(0, data.size(), [&data](size_t i) {
    data[i] = expensive_computation(i);
});

// 并行归约
float sum = parallel_reduce(data, 0.0f, [](float a, float b) {
    return a + b;
});
```

### 统一错误处理 (core/error.h) [新增]

使用 `result<T>` 模式替代异常，提供统一的错误处理机制：

```cpp
#include "AI/network/core/error.h"

using namespace AI::network;

// 函数返回 result<T>
result<float> safe_divide(float a, float b) {
    if (b == 0.0f) {
        return result<float>::failure(
            network_error::invalid_argument,
            "除数不能为零");
    }
    return result<float>::success(a / b);
}

// 使用 result
auto r = safe_divide(10.0f, 2.0f);
if (r.ok()) {
    std::cout << "结果: " << r.value() << std::endl;
} else {
    std::cerr << "错误: " << r.message << std::endl;
}
```

### HTTP 连接池 (client/http_connection_pool.h) [新增]

线程安全的 HTTP 连接池管理器，支持健康检查和自动重连：

```cpp
#include "AI/network/client/http_connection_pool.h"

using namespace AI::network::client;

// 创建连接池
auto pool = create_connection_pool("localhost", 11434, 4);

// RAII 方式获取/归还连接
{
    pooled_connection conn(pool);
    if (conn.valid()) {
        auto res = conn->Get("/api/tags");
        // 自动归还到连接池
    }
}

// 查看更多状态
auto status = pool->get_status();
std::cout << "可用连接: " << status.available << std::endl;
```

### ai_cli 统一CLI工具 [新增]

仿照 llama.cpp 设计的统一命令行工具，位于 `examples/ai_cli/`：

```bash
# 性能基准测试
ai_cli bench --layers 784,256,10 --iterations 1000

# 神经网络训练演示
ai_cli train --dataset xor --epochs 1000 --lr 0.01

# GPU后端测试
ai_cli gpu --backend opengl --test all

# YOLOv8兼容层测试
ai_cli yolov8 --test-layers --test-nms --test-silu

# LLM客户端对话
ai_cli chat --backend ollama --model llama3 --stream
```

## 依赖关系

### 外部依赖

| 库 | 用途 | 头文件 |
|----|------|--------|
| nlohmann/json | JSON 序列化 | `<nlohmann/json.hpp>` |
| httplib | HTTP 客户端 | `<httplib.h>` |
| C++ 标准库 | 线程、算法等 | `<vector>`, `<thread>`, `<cmath>` 等 |

### 内部依赖

```
network.h (统一入口)
    │
    ├── core/
    │   ├── error.h        (无外部依赖)
    │   ├── activate.h    (无依赖)
    │   ├── loss.h        → message/print.hpp
    │   ├── optimizer.h   → message/print.hpp
    │   └── parallel.h    → message/print.hpp
    │
    ├── client/             [新增]
    │   └── http_connection_pool.h → httplib.h
    │
    ├── gpu/
    │   ├── gpu_backend.h → rhi/rhi.h, core/parallel.h, message/print.hpp
    │   └── compute_shaders.h (无依赖)
    │
    ├── layers/
    │   ├── layer.h/.cpp   → core/activate.h, message/print.hpp
    │   ├── dense_layer.h/.cpp → core/activate.h, gpu/gpu_backend.h, message/print.hpp
    │   ├── conv_layer.h/.cpp → core/activate.h, gpu/gpu_backend.h, message/print.hpp
    │   └── norm_layer.h/.cpp → message/print.hpp
    │
    ├── models/
    │   └── ann_network.h/.cpp → core/activate.h, layers/layer.h
    │
    ├── rl/
    │   └── q_learning.h  → nlohmann/json.hpp
    │
    ├── Compatible/         # v1.0
    │   ├── compatible_base.h → message/print.hpp
    │   ├── operator_evaluator.h → compatible_base.h
    │   ├── component_merger.h → compatible_base.h
    │   ├── third_party_review.h → message/print.hpp
    │   └── yolov8/
    │       ├── yolov8.h → 以上全部 + core/* + layers/*
    │       ├── core/silu.h (无外部依赖)
    │       ├── core/bbox_utils.h (无外部依赖)
    │       ├── core/nms.h → bbox_utils.h
    │       ├── layers/*.h → core/* + layers/conv_layer.h
    │       └── parser/yaml_parser.h (无外部依赖)
    │
    └── api/                # v1.0 [重构]
        ├── network_base.h → message/print.hpp (需 #undef ERROR for Windows)
        ├── native_network.h → network_base.h, models/ann_network.h [新增]
        ├── network.h → network_base.h + native_network.h + trainer.h + inference.h
        ├── trainer.h → core/optimizer.h (复用调度器)
        ├── inference.h → message/print.hpp
        ├── data_loader.h → message/print.hpp
        ├── model_io.h → nlohmann/json.hpp
        └── metrics.h → core/loss.h (复用损失函数)
```

## 命名空间

```cpp
AI::network::core              // 核心组件（+ error.h）
AI::network::core::loss        // 损失函数
AI::network::core::parallel    // 并行计算
AI::network::client            // HTTP客户端工具 [新增]
AI::network::gpu               // GPU 加速
AI::network::gpu::shaders      // 计算着色器
AI::network::layers            // 网络层
AI::network::models            // 网络模型
AI::network::rl                // 强化学习
AI::network::compatible        // 兼容层
AI::network::compatible::yolov8  // YOLOv8 兼容层
AI::network::api               // 统一 API [重构]
```

## 重构变更记录 (v2.0)

| 变更项 | 说明 |
|--------|------|
| Adam 优化器 Bug 修复 | 分母使用二阶矩 `v` 而非一阶矩 `mw` |
| network 继承 network_base | 支持 NATIVE/BLACKBOX/HYBRID 网络 |
| 统一错误处理 | `result<T>` + `network_error` 替代异常 |
| 重复代码消除 | layer 合并、复用 core 优化器/损失函数 |
| 模块化拆分 | conv_layer/norm_layer 等拆分为 .h + .cpp |
| HTTP 连接池 | 线程安全、健康检查、自动重连 |
| ai_cli 统一CLI | 仿 llama.cpp 的子命令设计 |

## YOLOv8 兼容层使用

```cpp
#include "AI/network/Compatible/yolov8/yolov8.h"

using namespace AI::network::compatible::yolov8;

// 初始化模块
initialize();

// 从 YAML 加载配置
auto config = load_config_from_yaml("yolov8n.yaml");

// 核心组件
float val = core::silu(1.0f);           // SiLU 激活
float iou_val = core::iou(box1, box2);   // IoU 计算
auto nms_result = core::nms_by_class(boxes, 0.5f, core::iou_type::CIOU);

// 获取模块信息
std::cout << get_module_info() << std::endl;
```

## 统一 API 使用

```cpp
#include "AI/network/api/api.h"

using namespace AI::network;

// 链式 API 创建网络
auto model = network::mlp({784, 256, 128, 10})
    .activate(activate_type::_RELU)
    .optimizer(optimizer_type::_ADAM, 0.001f)
    .build();

// 训练
auto result = model.fit(train_data, labels, epochs=100, batch_size=32);

// 推理
auto output = model.predict(input_data);

// 评估
auto metrics = model.evaluate(test_data, test_labels);

// 保存/加载
model.save("my_model.json");
model.load("my_model.json");
```

## 快速开始

1. 包含主头文件：
   ```cpp
   #include "AI/network/network.h"
   ```

2. 创建网络并训练：
   ```cpp
   AI::network::models::ann_network net;
   net.add_layer(784, 128, AI::network::core::_RELU);
   net.add_layer(128, 10, AI::network::core::_SIGMOID);
   net.init_weights();
   ```

3. 编译链接：
   - 需要链接 `nlohmann_json` 库
   - GPU 支持需要 RHI 模块

## 示例应用

本模块提供官方示例程序 **ai-cli**，演示了AI网络模块的全部核心功能。该示例程序位于 `examples/ai_cli/` 目录，是学习和测试AI网络模块的最佳实践。

### 示例程序功能

ai-cli 提供以下功能演示：

| 子命令 | 功能说明 | 演示内容 |
|--------|----------|----------|
| `bench` | 性能基准测试 | 前向/反向传播吞吐量、延迟统计 |
| `train` | 神经网络训练 | MLP/CNN训练、优化器配置、数据集加载 |
| `gpu` | GPU后端测试 | GPU初始化、缓冲区操作、矩阵乘法加速 |
| `yolov8` | YOLOv8兼容层测试 | 算子评估、层测试、NMS算法验证 |
| `chat` | LLM客户端对话 | 多后端对话、流式输出、对话历史管理 |
| `infer` | 模型推理 | 原生网络/YOLOv8推理 |
| `model` | 模型管理 | 模型列表、信息查看、格式转换 |
| `image` | 图像处理 | 图像放大、帧插值 |
| `camera` | 相机操作 | 设备列表、图像采集、实时推理流 |

### 快速体验

```bash
# 构建示例程序
cmake --build build --target ai_cli

# 运行性能基准测试
./build/examples/ai_cli bench --layers 784,256,10 --iterations 100

# 训练XOR示例
./build/examples/ai_cli train --dataset xor --epochs 1000 --lr 0.01

# 测试GPU后端
./build/examples/ai_cli gpu --backend opengl --test all

# 测试YOLOv8兼容层
./build/examples/ai_cli yolov8 --test-layers --test-nms

# LLM对话（需要配置后端）
./build/examples/ai_cli chat --backend ollama --model llama3 --stream
```

### 详细文档

完整的示例程序文档请参阅：**[ai-cli 示例程序文档](../../../examples/ai_cli/README.md)**

## 常见问题

### Q: 如何选择优化器？

A: 根据任务特点选择：
- **SGD**：简单任务，易于调试，需配合学习率调度
- **Adam**：通用场景，收敛快，默认推荐
- **AdamW**：大规模模型，泛化性能更好

### Q: GPU加速如何启用？

A: 需要满足以下条件：
1. 编译时定义 `AI_GPU_ENABLED` 宏
2. 链接 RHI 模块（DirectX12 或 OpenGL）
3. 系统支持对应的图形API

### Q: 如何处理训练不收敛？

A: 建议检查：
1. 学习率是否过大（尝试减小10倍）
2. 数据是否归一化（建议归一化到[-1,1]或[0,1]）
3. 激活函数是否合适（避免梯度消失）
4. 网络结构是否合理（避免过深或过窄）

### Q: 模型保存格式是什么？

A: 使用JSON格式保存，包含：
- 网络结构信息
- 权重参数
- 优化器状态
- 训练配置

### Q: 如何扩展自定义层？

A: 继承 `layer_base` 类并实现：
- `forward()` - 前向传播
- `backward()` - 反向传播
- `update_weights()` - 参数更新

## 注意事项

1. **GPU 支持**：GPU 加速功能依赖 RHI 模块，若不可用会自动回退到 CPU
2. **线程安全**：`thread_pool` 是线程安全的，但网络层实例不应跨线程共享
3. **内存管理**：大规模网络建议使用批处理减少内存分配开销
4. **数值稳定性**：损失函数内部已做数值稳定性处理，无需额外处理
5. **编译要求**：需要 C++20 标准，CMake 3.20+，以及 nlohmann/json 库

## 更新日志

### v2.1 (2026-06-08)
- **RHI调度器集成完成**：实现计算着色器与RHI管线的完整集成
- **GPU dispatch实现**：池化、拼接、DFL解码、激活函数等操作均支持真正的GPU加速
- **性能提升**：预期加速比10-50倍（相比纯CPU实现）
- **新增文件**：`Compatible/gpu_dispatch.h` - GPU dispatch辅助类
- **更新文件**：`Compatible/compatible_gpu_backend.h` - 集成RHI调度器

### v2.0 (2026-06)
- 统一API接口重构（PyTorch/Keras风格）
- Adam优化器Bug修复
- 新增HTTP连接池支持
- 新增可视化图表（混淆矩阵、ROC、PR曲线）
- 新增ai-cli统一命令行工具
- 模块化拆分（conv_layer、norm_layer等）

### v1.0
- 基础神经网络实现
- GPU加速支持
- YOLOv8兼容层
- 强化学习Q-Learning
