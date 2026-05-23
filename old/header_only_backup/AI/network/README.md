# AI Network 模块

本模块提供了一个轻量级的 C++ 神经网络框架，支持前向传播、反向传播、多种优化算法和学习率调度，可构建 CNN/RNN/Transformer 等模型架构。

## 目录结构

```
mylib_h/AI/network/
├── network.h              # 统一入口头文件
├── README.md              # 本文档
├── 开发方向.md            # 开发规划文档
├── core/                  # 核心基础组件
│   ├── activate.h         # 激活函数（11种）
│   ├── loss.h             # 损失函数（11种）
│   ├── parallel.h         # 多线程并行与矩阵运算
│   └── optimizer.h        # 独立优化器模块（SGD/Adam/AdamW + 学习率调度）
├── gpu/                   # GPU计算后端（新增）
│   ├── gpu_backend.h      # GPU后端核心实现（设备管理、缓冲区、计算调度）
│   └── compute_shaders.h  # 计算着色器模板（矩阵乘法、卷积、激活函数等）
├── layers/                # 网络层实现
│   ├── layer.h            # 层基类与工厂方法
│   ├── conv_layer.h       # 卷积层（Conv1D/Conv2D）、池化层、Flatten层
│   ├── dense_layer.h      # 独立全连接层
│   └── norm_layer.h       # 归一化层（BN/LN/IN）
├── models/                # 网络模型
│   └── ann_network.h      # 全连接前馈网络
└── rl/                    # 强化学习
    └── q_learning.h       # Q-Learning算法
```

## 命名空间结构

```
AI::network
├── core                        (核心组件)
│   ├── activation              激活函数（activate_type枚举、activate/activate_der）
│   ├── loss                    损失函数（mse/mse_grad/cross_entropy/...）
│   ├── parallel                并行计算（thread_pool/parallel_for/matrix_multiply/...）
│   ├── optimizer               优化器（sgd/adam/adamw + lr_scheduler）
│   │   ├── sgd_optimizer       SGD+Momentum
│   │   ├── adam_optimizer      Adam优化器
│   │   ├── adamw_optimizer     AdamW解耦权重衰减
│   │   └── lr_scheduler        学习率调度（constant/step/exponential/cosine/warmup_cosine）
│   └── 工具函数                clip_grad_norm / clip_grad_value / create_optimizer
├── gpu                         (GPU计算后端)
│   ├── gpu_backend             GPU后端核心（设备管理、缓冲区、计算调度）
│   ├── gpu_buffer              GPU缓冲区（上传/下载数据）
│   ├── gpu_layer_data          层GPU数据（权重/偏置/输入/输出/梯度）
│   ├── gpu_compute_manager     GPU计算管理器（单例、初始化、性能测试）
│   ├── compute_backend         计算后端枚举（CPU/GPU）
│   └── gpu_backend_type        GPU后端类型（DX12/OpenGL/Vulkan/Metal）
├── layers                      (网络层)
│   ├── layer                   层基类（layer_base）与工厂方法（create_layer）
│   ├── conv2d_layer            2D卷积层
│   ├── conv1d_layer            1D卷积层
│   ├── max_pool2d_layer        最大池化层
│   ├── avg_pool2d_layer        平均池化层
│   ├── global_pooling_layer    全局池化层
│   ├── flatten_layer           展平层
│   ├── dense_layer             独立全连接层
│   ├── batch_norm_layer        批归一化
│   ├── layer_norm_layer        层归一化
│   └── instance_norm_layer     实例归一化
└── models                      (网络模型)
    └── ann_network             全连接前馈网络（含训练/推理）
└── rl                          (强化学习)
    ├── q_learning_value        Q值条目（状态-动作-值）
    ├── q_learning              Q表容器
    └── q_learning_agent        Q-Learning智能体（ε-greedy策略、更新、序列化）
```

## 主要特性

- **GPU加速计算**：支持Windows(OpenGL)和Linux(OpenGL)后端，DX12后端因UAV与UPLOAD堆冲突暂不支持计算着色器
- **独立优化器**：SGD（含Momentum）、Adam、AdamW，与层类型无关的通用接口
- **学习率调度**：ConstantLR / StepLR / ExponentialLR / CosineAnnealing / WarmupCosine
- **梯度裁剪**：支持范数裁剪（clip_grad_norm）和值裁剪（clip_grad_value）
- **全连接层**：独立的 dense_layer，可选激活函数、He/Xavier初始化、JSON序列化
- **卷积层**：Conv2D、Conv1D、MaxPool2D、AvgPool2D、GlobalPooling、Flatten
- **归一化层**：BatchNorm、LayerNorm、InstanceNorm
- **激活函数**：11种（ReLU / LeakyReLU / ELU / SELU / Swish / Mish / Sigmoid / Tanh / Softmax / Softplus / Linear）
- **损失函数**：11种（MSE / MAE / BinaryCE / CategoricalCE / Huber / SmoothL1 / Focal / KL / Contrastive / Triplet / Hinge）
- **多线程并行**：线程池、并行for循环、并行归约、矩阵运算
- **权重初始化**：He / Xavier / 自定义初始化函数
- **批处理支持**：前向/反向传播均支持批处理
- **参数组机制**：支持不同层使用不同学习率和权重衰减
- **模型持久化**：JSON格式的模型保存与加载
- **强化学习**：Q-Learning算法，支持ε-greedy策略、学习率衰减、JSON序列化
- **Header-only**：零外部依赖（除nlohmann/json），跨平台兼容

## 快速开始

### 方式一：使用统一入口（推荐）

```cpp
#include "AI/network/network.h"

using namespace AI::network;
using namespace AI::network::models;
using namespace AI::network::layers;
using namespace AI::network::core;

// 创建网络
ann_network net;
net.add_layer(784, 128, activate_type::_RELU);
net.add_layer(128, 10, activate_type::_SIGMOID);

// 使用损失函数
float loss_val = loss::mse(pred, target);

// 使用优化器
auto opt = create_optimizer(optimizer_type::_ADAM, 0.001f);
opt->set_scheduler(std::make_shared<cosine_annealing_lr>(0.001f, 100));

// 使用并行计算
parallel::parallel_for(0, 1000, [](size_t i) { /* ... */ });
```

### 方式二：按需包含

```cpp
// 仅使用优化器
#include "AI/network/core/optimizer.h"

// 仅使用全连接层
#include "AI/network/layers/dense_layer.h"

// 仅使用卷积层
#include "AI/network/layers/conv_layer.h"

// 仅使用损失函数
#include "AI/network/core/loss.h"
```

### 1. 创建神经网络

```cpp
#include "AI/network/network.h"

using namespace AI::network::models;
using namespace AI::network::core;

ann_network net;
net.add_layer(784, 128, activate_type::_RELU);    // 输入层 -> 隐藏层1
net.add_layer(128, 64, activate_type::_RELU);     // 隐藏层1 -> 隐藏层2
net.add_layer(64, 10, activate_type::_SIGMOID);   // 隐藏层2 -> 输出层
```

### 2. 初始化权重

```cpp
// 使用默认 He 初始化
net.init_weights();

// 或自定义初始化函数
net.init_weights([](int fan_in, int fan_out) {
    return std::sqrt(2.0f / fan_in);  // He 初始化
});
```

### 3. 前向传播

```cpp
std::vector<float> input = { /* 输入数据，大小为 batch_size * 输入维度 */ };
int batch_size = 32;
std::vector<float> output = net.forward(input, batch_size);
```

### 4. 训练步骤（使用内置优化器）

```cpp
#include "AI/network/network.h"

using namespace AI::network;

// 设置优化器
net.set_optimizer(ann_network::_ADAM);

// 前向传播
std::vector<float> output = net.forward(input, batch_size);

// 计算损失和梯度
float loss = loss::mse(output, target);
std::vector<float> loss_grad = loss::mse_grad(output, target);

// 反向传播
net.backward(loss_grad, batch_size);

// 更新权重
net.update_weights(learning_rate);
```

### 5. 使用独立优化器（推荐）

```cpp
#include "AI/network/network.h"

using namespace AI::network::core;
using namespace AI::network::layers;

// 创建全连接层
dense_layer dense(784, 128, activate_type::_RELU);
dense.init_weights();

// 创建优化器
auto optimizer = create_optimizer(optimizer_type::_ADAM, 0.001f, 0.9f, 0.001f);

// 可选：设置学习率调度
optimizer->set_scheduler(std::make_shared<cosine_annealing_lr>(0.001f, 100));

// 训练循环
for (int epoch = 0; epoch < 100; ++epoch) {
    // 前向传播
    dense.forward(input, batch_size);

    // 反向传播（计算梯度）
    dense.backward(loss_grad, &din, batch_size);

    // 使用独立优化器更新权重
    param_group pg;
    pg.params = &dense.weights;
    pg.grads = &dense.dw;
    pg.lr = optimizer->get_lr();
    pg.weight_decay = 0.001f;
    optimizer->update(pg);
    optimizer->step();

    // 更新偏置
    for (int j = 0; j < dense.out_features; ++j) {
        dense.bias[j] -= pg.lr * dense.db[j];
    }

    optimizer->new_epoch();
}
```

### 5. 使用卷积层

```cpp
#include "AI/network/network.h"

using namespace AI::network::layers;

// 创建卷积层：1输入通道，4输出通道，3x3卷积核
conv2d_layer conv(1, 4, 3, 1, 1);  // (in_ch, out_ch, kernel, stride, padding)
conv.set_input_shape(28, 28);     // 输入尺寸 28x28
conv.init_weights();

// 前向传播
conv.forward(input, batch_size);

// 最大池化
max_pool2d_layer pool(2, 2);        // 2x2池化，步幅2
pool.set_input_shape(4, 28, 28);  // 4通道，28x28
pool.forward(conv.output, batch_size);
```

### 6. 使用批归一化

```cpp
#include "AI/network/network.h"

using namespace AI::network::layers;

batch_norm_layer bn(64);            // 64个特征
bn.set_training(true);
bn.forward(conv.output, batch_size);
```

### 7. 多线程并行

```cpp
#include "AI/network/network.h"

using namespace AI::network::core::parallel;

// 创建线程池
thread_pool pool(4);

// 提交任务
auto future = pool.enqueue([]() {
    return compute_something();
});
int result = future.get();

// 并行for循环
parallel_for(0, 1000, [](size_t i) {
    process_data(i);
}, 4);

// 并行归约
int sum = parallel_reduce(data, 0, [](int a, int b) { return a + b; });
```

### 8. GPU加速计算

```cpp
#include "AI/network/network.h"

using namespace AI::network;
using namespace AI::network::gpu;

// 初始化GPU计算管理器（自动选择最佳后端）
gpu_compute_manager::instance().initialize();

// 查看GPU信息
std::string info = gpu_compute_manager::instance().get_info();
std::cout << info << std::endl;

// 设置dense_layer使用GPU
dense_layer dense(784, 128, activate_type::_RELU);
dense.backend = compute_backend::GPU;

// 初始化权重并上传到GPU
dense.init_weights();
dense.upload_to_gpu();

// 前向传播（自动使用GPU）
dense.forward(input, batch_size);

// 性能基准测试
float time_ms = gpu_compute_manager::instance().benchmark(1024, 10);
std::cout << "矩阵乘法性能: " << time_ms << " ms" << std::endl;

// 关闭GPU后端
gpu_compute_manager::instance().shutdown();
```

### 9. 损失函数

```cpp
#include "AI/network/network.h"

using namespace AI::network::core::loss;

// 均方误差
float mse_loss = mse(prediction, target);
auto mse_grad = mse_grad(prediction, target);

// 交叉熵
float ce_loss = cross_entropy(prediction, target);

// 二元交叉熵
float bce_loss = binary_cross_entropy(prediction, target);

// Softmax交叉熵（用于分类）
float ce_softmax = cross_entropy_softmax(logits, target_class);
auto ce_softmax_grad = cross_entropy_softmax_grad(logits, target_class);

// Huber Loss（对异常值鲁棒）
float huber = huber_loss(prediction, target, 1.0f);
```

### 9. 模型保存与加载

```cpp
// 保存模型（默认路径：程序所在目录/res/model/ann/model.json）
net.save_model();

// 或指定文件名（保存在默认目录）
net.save_model("my_model.json");

// 或指定完整路径
net.save_model("E:/models/my_model.json");

// 加载模型
ann_network net2;
net2.load_model("my_model.json");
```

## API 参考

### ann_network 类 (AI::network::models)

#### 成员函数

| 函数 | 说明 |
|------|------|
| `add_layer(int in_size, int out_size, core::activate_type act)` | 添加全连接层 |
| `forward(const std::vector<float>& input, int batch_size)` | 前向传播 |
| `backward(const std::vector<float>& loss_grad, int batch_size)` | 反向传播 |
| `update_weights(float learning_rate, ...)` | 更新权重参数 |
| `set_optimizer(optimizer_type opt)` | 设置优化器 |
| `init_weights(std::function<float(int, int)> initializer)` | 初始化权重 |
| `get_layer_count()` | 获取层数 |
| `get_total_params()` | 获取总参数数量 |
| `print_structure()` | 打印网络结构 |
| `save_model(const std::string& filename)` | 保存模型到 JSON 文件 |
| `load_model(const std::string& filename)` | 从 JSON 文件加载模型 |

#### 枚举类型

- `optimizer_type`: `_SGD`, `_MOMENTUM`, `_ADAM`, `_ADAMW`
- `core::activate_type`: `_RELU`, `_SIGMOID`, `_TANH`, `_LEAKY_RELU`, `_ELU`, `_SELU`, `_SWISH`, `_MISH`, `_SOFTMAX`, `_SOFTPLUS`, `_LINEAR`

### GPU计算后端 (gpu/gpu_backend.h)

| 类/枚举 | 说明 |
|------|------|
| `gpu::gpu_compute_manager` | GPU计算管理器（单例）|
| `gpu::gpu_backend` | GPU后端核心类 |
| `gpu::gpu_buffer` | GPU缓冲区封装 |
| `gpu::gpu_layer_data` | 层GPU数据结构 |
| `gpu::compute_backend` | 计算后端枚举（CPU/GPU）|
| `gpu::gpu_backend_type` | GPU后端类型枚举 |

#### gpu_compute_manager 成员函数

| 函数 | 说明 |
|------|------|
| `initialize(preferred_backend)` | 初始化GPU管理器，自动选择最佳后端 |
| `shutdown()` | 关闭GPU管理器 |
| `is_initialized()` | 检查是否已初始化 |
| `get_backend()` | 获取GPU后端引用 |
| `get_info()` | 获取GPU设备信息字符串 |
| `benchmark(matmul_size, iterations)` | 性能基准测试 |

#### gpu_backend 成员函数

| 函数 | 说明 |
|------|------|
| `create_buffer(size)` | 创建GPU缓冲区 |
| `upload_to_gpu(buffer)` | 上传数据到GPU |
| `download_from_gpu(buffer)` | 从GPU下载数据 |
| `run_matmul(M, N, K, A, B, C)` | 执行GPU矩阵乘法 |
| `run_elementwise_add(count, A, B, C)` | 执行元素级加法 |
| `run_elementwise_mul(count, A, B, C)` | 执行元素级乘法 |
| `run_activation(count, input, output, type)` | 执行激活函数 |
| `run_conv2d(...)` | 执行2D卷积计算 |

### 优化器 (core/optimizer.h)

| 类/函数 | 说明 |
|------|------|
| `core::sgd_optimizer(lr, momentum, weight_decay)` | SGD+Momentum优化器 |
| `core::adam_optimizer(lr, beta1, beta2, epsilon, weight_decay)` | Adam优化器 |
| `core::adamw_optimizer(lr, beta1, beta2, epsilon, weight_decay)` | AdamW优化器（解耦权重衰减） |
| `core::create_optimizer(type, lr, momentum, weight_decay)` | 工厂函数创建优化器 |
| `optimizer->update(param_group)` | 更新参数组 |
| `optimizer->set_scheduler(scheduler)` | 设置学习率调度器 |
| `optimizer->step()` | 步进（更新学习率） |
| `optimizer->new_epoch()` | 新 epoch 标记 |
| `core::clip_grad_norm(grads, max_norm)` | 梯度范数裁剪 |
| `core::clip_grad_value(grads, clip_value)` | 梯度值裁剪 |

#### 学习率调度器

| 类 | 说明 |
|------|------|
| `constant_lr(base_lr)` | 固定学习率 |
| `step_lr(base_lr, step_size, gamma)` | 阶梯衰减 |
| `exponential_lr(base_lr, gamma)` | 指数衰减 |
| `cosine_annealing_lr(base_lr, max_epochs, min_lr)` | 余弦退火 |
| `warmup_cosine_lr(base_lr, warmup_steps, total_steps, min_lr)` | 预热+余弦退火 |

#### 参数组 (param_group)

| 字段 | 类型 | 说明 |
|------|------|------|
| `params` | `std::vector<float>*` | 参数指针 |
| `grads` | `std::vector<float>*` | 梯度指针 |
| `lr` | `float` | 学习率 |
| `weight_decay` | `float` | 权重衰减系数 |

### dense_layer 类 (AI::network::layers)

| 函数 | 说明 |
|------|------|
| `dense_layer(in, out, act, use_bias)` | 构造全连接层 |
| `forward(input, batch_size)` | 前向传播 |
| `backward(dout, din, batch_size)` | 反向传播 |
| `init_weights(initializer)` | 初始化权重（默认He） |
| `param_count()` | 获取参数量 |
| `to_json()` / `from_json(str)` | JSON序列化/反序列化 |

### conv2d_layer 类 (AI::network::layers)

| 函数 | 说明 |
|------|------|
| `conv2d_layer(in_ch, out_ch, kernel, stride, padding, act)` | 构造卷积层 |
| `set_input_shape(height, width)` | 设置输入尺寸 |
| `forward(input, batch_size)` | 前向传播 |
| `backward(dout, din, batch_size)` | 反向传播 |
| `update_weights(learning_rate)` | 更新权重 |
| `init_weights(initializer)` | 初始化权重 |

### max_pool2d_layer / avg_pool2d_layer 类 (AI::network::layers)

| 函数 | 说明 |
|------|------|
| `set_input_shape(channels, height, width)` | 设置输入尺寸 |
| `forward(input, batch_size)` | 前向传播 |
| `backward(dout, din, batch_size)` | 反向传播 |

### 归一化层 (norm_layer.h)

| 类 | 说明 |
|------|------|
| `batch_norm_layer(num_features, momentum, epsilon)` | 批归一化 |
| `layer_norm_layer(num_features, epsilon)` | 层归一化 |
| `instance_norm_layer(num_features, epsilon)` | 实例归一化 |
| 所有归一化层支持 `set_training(bool)` / `forward()` / `backward()` / `update_weights()` | |

### 损失函数 (core/loss.h)

| 函数 | 说明 |
|------|------|
| `core::loss::mse(pred, target)` | 均方误差 |
| `core::loss::mse_grad(pred, target)` | MSE梯度 |
| `core::loss::cross_entropy(pred, target)` | 交叉熵 |
| `core::loss::cross_entropy_grad(pred, target)` | 交叉熵梯度 |
| `core::loss::cross_entropy_softmax(logits, target_class)` | Softmax交叉熵 |
| `core::loss::cross_entropy_softmax_grad(logits, target_class)` | Softmax交叉熵梯度 |
| `core::loss::binary_cross_entropy(pred, target)` | 二元交叉熵 |
| `core::loss::binary_cross_entropy_grad(pred, target)` | BCE梯度 |
| `core::loss::mae(pred, target)` | 平均绝对误差 |
| `core::loss::mae_grad(pred, target)` | MAE梯度 |
| `core::loss::huber_loss(pred, target, delta)` | Huber损失 |
| `core::loss::huber_loss_grad(pred, target, delta)` | Huber梯度 |

### 并行模块 (core/parallel.h)

| 类/函数 | 说明 |
|------|------|
| `core::parallel::thread_pool(num_threads)` | 线程池 |
| `pool.enqueue(func)` | 提交任务 |
| `pool.wait_all()` | 等待所有任务完成 |
| `core::parallel::parallel_for(start, end, func, num_threads)` | 并行for循环 |
| `core::parallel::parallel_for_each(data, func, num_threads)` | 并行遍历 |
| `core::parallel::parallel_transform(input, func, num_threads)` | 并行变换 |
| `core::parallel::parallel_reduce(data, init, reduce_func, num_threads)` | 并行归约 |

### Q-Learning (rl/q_learning.h)

| 类/函数 | 说明 |
|------|------|
| `rl::q_learning_value<State, Action>` | Q值条目（状态-动作-值） |
| `rl::q_learning<State, Action>` | Q表容器 |
| `rl::q_learning_agent<State, Action>` | Q-Learning智能体 |
| `agent.get_q(state, action)` | 查询Q值 |
| `agent.set_q(state, action, value)` | 设置Q值 |
| `agent.choose_action(state, actions)` | ε-greedy策略选择动作 |
| `agent.update(state, action, reward, next_state, next_actions)` | Q-Learning更新 |
| `agent.update_terminal(state, action, reward)` | 终止状态更新 |
| `agent.best_action(state, actions)` | 贪婪选择最优动作 |
| `agent.decay_epsilon()` | 衰减探索率 |
| `agent.save(filename)` / `agent.load(filename)` | 序列化 |

#### 使用示例

```cpp
#include "AI/network/network.h"

using namespace AI::network::rl;

// 定义状态和动作类型
using State = int;
using Action = int;

// 创建Q-Learning智能体
q_learning_agent<State, Action>::config cfg;
cfg.alpha = 0.1f;          // 学习率
cfg.gamma = 0.99f;         // 折扣因子
cfg.epsilon = 0.2f;        // 探索率
cfg.epsilon_decay = 0.995f; // 探索率衰减

q_learning_agent<State, Action> agent(cfg);

// 设置动作生成器（可选）
agent.set_action_generator([](const State& s) {
    return std::vector<Action>{0, 1, 2, 3}; // 返回可用动作
});

// 训练循环
for (int episode = 0; episode < 1000; ++episode) {
    State state = env.reset();
    std::vector<Action> actions = {0, 1, 2, 3};
    
    while (!env.is_done()) {
        // 选择动作（ε-greedy）
        Action action = agent.choose_action(state, actions);
        
        // 执行动作
        auto [next_state, reward, done] = env.step(action);
        
        // 更新Q值
        if (done) {
            agent.update_terminal(state, action, reward);
        } else {
            agent.update(state, action, reward, next_state, actions);
        }
        
        state = next_state;
    }
    
    // 衰减探索率
    agent.decay_epsilon();
}

// 保存Q表
agent.save("q_table.json");
```

## 模型文件格式

模型以 JSON 格式保存，包含以下结构：

```json
{
    "metadata": {
        "framework": "mylib_ann",
        "version": "1.0",
        "layer_count": 3,
        "optimizer": 0
    },
    "layers": [
        {
            "in_size": 4,
            "out_size": 8,
            "act_type": 0,
            "weights": [0.1, 0.2, ...],
            "bias": [0.0, 0.0, ...]
        },
        ...
    ]
}
```

## 设计原则

- **标准库优先**：所有核心功能使用C++标准库实现，避免第三方依赖
- **Header-only**：保持轻量级设计，便于集成
- **跨平台兼容**：使用标准C++20特性，确保跨平台可移植性
- **零外部依赖**：除必要的nlohmann/json外，不依赖其他第三方库
- **GPU加速可选**：通过RHI模块间接依赖，不影响纯CPU使用场景

## 依赖

- C++20 或更高版本
- 标准库：`<vector>`, `<cmath>`, `<algorithm>`, `<random>`, `<functional>`, `<string>`, `<fstream>`, `<filesystem>`, `<thread>`, `<mutex>`, `<condition_variable>`, `<atomic>`
- nlohmann/json（通过 vcpkg 管理）
- RHI模块（仅GPU模式需要）：提供计算着色器和多GPU支持
