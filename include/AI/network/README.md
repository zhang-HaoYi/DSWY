# AI Network 模块

神经网络计算模块，提供完整的深度学习基础设施，包括网络层、激活函数、损失函数、优化器、GPU 加速、强化学习支持、YOLOv8 兼容层、GGUF 模型支持、HTTP 连接池和统一 API（PyTorch/Keras 风格）。

## 模块概述

本模块提供以下核心能力：

- **网络层**：全连接层、卷积层、池化层、归一化层
- **激活函数**：ReLU、Sigmoid、Tanh、LeakyReLU、SiLU
- **损失函数**：MSE、交叉熵、Huber、MAE
- **优化器**：SGD、Momentum、Adam、AdamW
- **学习率调度器**：固定、阶梯衰减、指数衰减、余弦退火、预热+余弦退火
- **GPU 加速**：DirectX 12 / OpenGL 计算着色器
- **强化学习**：Q-Learning 算法
- **兼容层**：YOLOv8、GGUF 模型格式
- **统一 API**：PyTorch/Keras 风格的链式接口
- **AI 调度器**：纯策略层，封装物理线程池，Inter-op/Intra-op 并行策略管理
- **AI 黑盒推理框架**：`AI::inference` 命名空间，`from()` 链式 API + 类型安全结果 + 文件→适配器黑盒路由（详见下方「AI 黑盒推理框架」）

## 目录结构

```
network/
├── network.h              # 模块统一入口头文件
├── core/                  # 核心组件
│   ├── error.h            # 统一错误处理 (mylib::result<T, network_error>)
│   ├── activate.h         # 激活函数（ReLU、Sigmoid、Tanh、LeakyReLU）
│   ├── loss.h             # 损失函数（MSE、交叉熵、Huber 等）
│   ├── optimizer.h        # 优化器（SGD、Adam、AdamW）及学习率调度器
│   ├── tensor.h           # 张量数据结构与操作
│   ├── quantization.h     # 量化类型定义
│   ├── parallel.h         # 并行计算（线程池、并行算法）
│   ├── binary_parser.h    # 二进制模型解析
│   ├── model_metadata.h   # 模型元数据
│   ├── task.h             # AI调度器任务结构体（uid生成器、task_tag）
│   ├── stealing_deque.h   # Work-Stealing双端队列（无锁并发）
│   ├── bitmap_manager.h   # 位图管理器（事件驱动线程角色调整）
│   ├── scheduler.h        # AI调度器（Inter-op/Intra-op分离）
│   └── image_save_router.h # 图像保存路由（BMP/损失曲线/Batch训练集预览）
├── client/                # HTTP客户端工具
│   └── http_connection_pool.h  # HTTP连接池（线程安全、健康检查、自动重连）
├── gpu/                   # GPU 加速
│   ├── gpu_backend.h      # GPU 计算后端（DX12/OpenGL）
│   └── compute_shaders.h  # 计算着色器（矩阵乘法、卷积、激活函数、反向传播）
├── layers/                # 网络层
│   ├── dense_layer.h      # 全连接层（支持 GPU）
│   ├── conv_layer.h       # 卷积层、池化层、展平层
│   └── norm_layer.h       # 归一化层（BatchNorm、Dropout）
├── models/                # 网络模型
│   └── ann_network.h      # 人工神经网络（MLP）
├── rl/                    # 强化学习
│   └── q_learning.h       # Q-Learning 算法
├── Compatible/            # 兼容层
│   ├── compatible_base.h  # 基类接口
│   ├── operator_evaluator.h # 算子评估器
│   ├── component_merger.h # 组件合并器
│   ├── compatible_gpu_backend.h # GPU 后端管理器
│   ├── gpu_dispatch.h     # GPU dispatcher 封装
│   ├── gguf/              # GGUF 模型格式支持
│   │   ├── gguf_parser.h  # GGUF 解析器
│   │   ├── gguf_inference.h # GGUF 推理
│   │   ├── gguf_gpu_backend.h # GGUF GPU 后端
│   │   └── gguf_quant.h   # GGUF 量化
│   ├── gpu/               # GPU 着色器
│   │   ├── activation_shaders.h  # 激活函数着色器
│   │   ├── elementwise_shaders.h # 逐元素运算着色器
│   │   ├── pooling_shaders.h     # 池化着色器
│   │   ├── backward_shaders.h    # 反向传播着色器（conv2d/pool/norm/concat/dfl）
│   │   └── ...            # 其他着色器
│   └── yolov8/            # YOLOv8 专用兼容层
│       ├── yolov8.h       # 统一入口
│       ├── core/          # 核心组件（SiLU、边界框工具、NMS）
│       ├── layers/        # YOLOv8 特有层（C2f、SPPF、检测头）
│       │   ├── detect_head.h  # 检测头声明（头/源分离后 669 行）
│       │   ├── detect_head.cpp # 检测头实现（2035 行，src/ 下）
│       │   ├── c2f_layer.h    # C2f 模块
│       │   └── sppf_layer.h   # SPPF 模块
│       ├── yolov8_network.h  # 网络主体（含 export_onnx/load_onnx）
│       └── parser/        # YAML 解析器（yaml_parser.h 已移至核心层）
└── api/                   # 统一 API（PyTorch/Keras 风格）
    ├── api.h              # API 统一入口
    ├── network_base.h     # 抽象基类 + 工厂模式
    ├── network.h          # 继承 network_base 的统一网络类
    ├── native_network.h   # 原生网络适配器
    ├── trainer.h          # 训练器与训练配置
    ├── inference.h        # 推理器与推理配置
    ├── data_loader.h      # 数据加载器（仿 PyTorch DataLoader）
    ├── streaming_dataset.h # 流式数据集（按需加载+LRU缓存，支持按 split 字段过滤；头/源分离，实现见 src/ai_network/api/streaming_dataset.cpp）
    ├── model_io.h         # 模型序列化（头/源分离后 557 行）
    ├── model_config_loader.h # 模型配置加载器（YAML→model_config，核心层）
    ├── metrics.h          # 性能指标
    ├── training_types.h   # 训练配置 + full_training_config + save_format 枚举
    ├── training_visualizer.h # 训练可视化
    ├── visualization_charts.h # 可视化图表（混淆矩阵、ROC、PR曲线）
    ├── full_trainer.h     # 黑盒式完整训练器
    ├── ndjson_converter.h # NDJSON 数据集转换器
    ├── dataset_paths.h    # 数据集路径工具
    └── yolo_dataset.h     # YOLO 数据集适配器
```

## 核心组件说明

### AI调度器 (core/scheduler.h)

AI调度器作为 `thread::pool` 的纯策略层封装，管理 Inter-op/Intra-op 并行策略：

```cpp
#include "AI/network/core/scheduler.h"

// 获取调度器单例
auto& scheduler = AI::network::core::ai_scheduler::get_instance();

// 初始化（必须先初始化物理线程池）
auto& pool = thread::get_pool();
pool.init();  // 使用默认参数：hardware_concurrency() 核心线程
scheduler.init();

// 提交 Inter-op 任务（网络层级别的调度节点）
auto inter_token = scheduler.submit_inter([&]() {
    // 执行网络层调度
});

// 提交 Intra-op 任务（算子内并行片段）
auto intra_token = scheduler.submit_intra([&]() {
    // 执行 GEMM 切片等算子内并行任务
});

// 等待所有任务完成
scheduler.wait_all();
```

**核心组件：**
- `ai_task_token<T>`：任务令牌，包装 `thread::task_token<T>`，接口保持兼容
- `bitmap_manager`：位图管理器，纯负载监控（追踪 pending_intra_tasks，提供 `pending_intra_avg()` 滑动窗口均值和 `decide_subtask_count()` 负载感知切片决策）

**设计原则：**
- **纯策略层**：不创建任何线程，所有任务委托给 `thread::pool.submit()`
- **负载感知**：bitmap_manager 根据 pending_intra 堆积程度（滑动窗口均值平滑）动态调整切片数，削减用均值（稳），恢复用瞬时值（快）
- **非阻塞**：dag_scheduler 使用 CAS 门控 + 局部计数器，提交后立即返回
- **无角色隔离**：所有任务平等提交到物理线程池，工作线程自然分流

### DAG 调度器 (core/dag_scheduler.h)

DAG 调度器实现非阻塞 Continuation 模式，支持算子间并行（Inter-op）：

```cpp
#include "AI/network/core/dag_scheduler.h"

dag_scheduler sched;
sched.init(num_nodes, dependencies);

// 设置节点执行函数
sched.set_node_fn(node_index,
    prepare_fn,   // 准备函数（im2col 等同步操作）
    subtask_fn,   // 子任务函数（GEMM 切片等）
    num_subtasks  // 子任务数量
);

// 关联位图管理器（用于动态微调）
sched.set_bitmap(&bitmap_manager_instance);

// 执行 DAG
sched.execute();
sched.wait();
```

**动态切片优化：**
- **静态约束**：`bitmap_manager::decide_subtask_count(out_channels, batch_size, spatial_size)` 根据批次大小和空间尺寸动态调整切片数
- **滑动窗口平滑**：`pending_intra_avg()` 维护 5 次采样的环形缓冲，削减用均值（稳），恢复用瞬时值（快）
- **实时微调**：`submit_node` 中每 8 次提交检查一次 `pending_intra_avg()`，均值超阈值时自动减少切片数
- **去中心化**：每个节点独立决策，`submit_count` + `effective_subtasks` 原子字段

### 线程池初始化规范

**重要**：AI 模块不自动初始化线程池，必须由应用层在最开始初始化：

```cpp
#include "thread/pool.hpp"

// 在 main() 或测试夹具的 set_up() 中
auto& pool = thread::get_pool();
if (!pool.is_initialized()) {
    pool.init();  // 使用默认参数：hardware_concurrency() 核心线程
}

// 然后才能初始化 AI 调度器
auto& sched = AI::network::core::ai_scheduler::get_instance();
sched.init();
```

### 激活函数 (core/activate.h)

支持五种基础激活函数：

| 类型 | 枚举值 | 输出范围 | 适用场景 |
|------|--------|----------|----------|
| ReLU | `_RELU` | [0, +∞) | 卷积神经网络、隐藏层 |
| Sigmoid | `_SIGMOID` | (0, 1) | 二分类输出层 |
| Tanh | `_TANH` | (-1, 1) | RNN、隐藏层 |
| LeakyReLU | `_LEAKY_RELU` | (-∞, +∞) | 避免神经元死亡 |
| Linear | `_LINEAR` | (-∞, +∞) | 无激活（恒等映射） |

### 张量 (core/tensor.h)

张量数据结构，支持多维数据操作：

```cpp
// 创建张量
tensor_data t(tensor_shape({2, 3, 4}));  // 2x3x4 张量
t.zeros();  // 零填充
t.random(rng, -1.0f, 1.0f);  // 随机填充

// 数据访问
float val = t.at({0, 1, 2});  // 多维索引
t.at({0, 1, 2}) = 3.14f;      // 赋值

// 张量操作
auto reshaped = t.reshape(tensor_shape({6, 4}));  // 重塑
auto transposed = t.transpose();  // 转置（2D）
auto slice = t.slice(0, 1);  // 切片

// 数学运算
auto sum = t1 + t2;  // 逐元素加法
auto scaled = t * 2.0f;  // 标量乘法
auto result = t1.matmul(t2);  // 矩阵乘法
```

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

| 调度器 | 类名 | 说明 |
|--------|------|------|
| 固定学习率 | `constant_lr` | 无调度 |
| 阶梯衰减 | `step_lr` | 每隔 N 个 epoch 衰减 |
| 指数衰减 | `exponential_lr` | lr = base_lr * gamma^epoch |
| 余弦退火 | `cosine_annealing_lr` | 余弦曲线衰减 |
| 预热+余弦退火 | `warmup_cosine_lr` | 先预热再余弦衰减 |

### 网络层 (layers/)

| 层类型 | 类名 | 功能 |
|--------|------|------|
| 全连接层 | `dense_layer` | 基础线性变换，支持 GPU |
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
- **RHI 调度器集成**：支持计算着色器 GPU 加速
- **显存缓冲池（RHI buffer_pool）**：GL 与 DX12 后端均已实现统一 `rhi::buffer_pool` 接口（`include/rhi/buffer_pool.h`）——gpu_tensor 分配走池化（acquire 复用空闲缓冲，释放进延迟退役队列，GPU 确认完成后可复用），避免每 dispatch 新建/释放显存。GL 侧为 2 幂分桶 + LRU + 溢出卸载（`gl_buffer_pool.h`）；DX12 侧为精确尺寸分组 + pending 延迟退役（`dx12_buffer_pool`，2026-08-21 落地）
- **GPU dispatch 前向**：
  - 池化操作（MaxPool2d Same）
  - 拼接操作（Concat2）
  - DFL 解码（YOLOv8 检测头）
  - 激活函数（Sigmoid、SiLU）
  - 逐元素运算（ElementwiseAdd）
- **GPU dispatch 反向传播**：
  - Conv2d 反向传播（grad_input/grad_weights/grad_bias）
  - MaxPool2d/AvgPool2d 反向传播
  - BatchNorm/LayerNorm 反向传播
  - Concat 反向传播
  - DFL Decode 反向传播
  - Activation 反向传播（ReLU/LeakyReLU/Sigmoid/Tanh/SiLU/Swish/Mish/ELU/Softplus）
- **性能**：GPU 加速比约 4.1 倍（8.89 GFLOPS vs 2.15 GFLOPS）

### 兼容层 (Compatible/)

#### YOLOv8 兼容层

支持 YOLOv8 模型的加载和推理：

- **核心组件**：SiLU 激活函数、边界框工具、NMS（非极大值抑制）
- **特有层**：C2f 层、SPPF 层、检测头
- **解析器**：YAML 配置解析
- **支持 IoU 类型**：IoU、GIoU、DIoU、CIoU

#### GGUF 模型支持

支持 GGUF 格式模型的加载和推理：

- **解析器**：GGUF 文件格式解析
- **量化支持**：Q4_0、Q4_1、Q5_0、Q5_1、Q8_0 等
- **GPU 推理**：支持 GPU 加速推理

### 强化学习 (rl/)

`q_learning_agent` 模板类提供：

- Q 表管理
- ε-贪心策略
- Q 值更新
- 模型保存/加载

## 核心类/函数

### 网络模型

| 类 | 说明 |
|----|------|
| `ann_network` | 人工神经网络（MLP） |
| `dense_layer` | 全连接层 |
| `conv2d_layer` | 卷积层 |
| `tensor_data` | 张量数据容器 |

### 优化器

| 类 | 说明 |
|----|------|
| `optimizer_base` | 优化器基类 |
| `sgd_optimizer` | SGD 优化器 |
| `adam_optimizer` | Adam 优化器 |
| `adamw_optimizer` | AdamW 优化器 |
| `lr_scheduler` | 学习率调度器基类 |

### API 接口

| 类 | 说明 |
|----|------|
| `network` | 统一网络类（PyTorch/Keras 风格） |
| `network_base` | 网络抽象基类 |
| `trainer` | 训练器 |
| `inference` | 推理器 |
| `data_loader` | 数据加载器 |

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

### YOLOv8 线程架构（单调度器 + 算子内并行）

YOLOv8 兼容层采用"单调度器 + 算子内并行"架构，废除旧的"一个样本一个线程"外层分发模式：

```
┌─────────────────────────────────────────────────────────────────┐
│               单调度器（yolov8_network::train / predict_batch）  │
│   主线程按拓扑序逐层调用，负责 Batch 合并/拆分、loss 累加、回调  │
└───────────────┬─────────────────────────────────────────────────┘
                │ batch_input: [N, C, H, W] 连续内存
                ▼
┌─────────────────────────────────────────────────────────────────┐
│              网络层（conv2d / c2f / sppf / concat / detect）     │
│   各层 forward(batch_input, batch_size, num_threads) 单线程入口 │
└───────────────┬─────────────────────────────────────────────────┘
                │ 内部按输出通道切片提交 GEMM 子任务
                ▼
┌─────────────────────────────────────────────────────────────────┐
│      库内线程池 thread::thread_pool（单例，库内共享）           │
│   核心 + 临时线程模型，通道级切片任务并行执行，结果同步回收      │
└─────────────────────────────────────────────────────────────────┘
```

**关键方法**：

- `yolov8_network::forward_batch(inputs, batch_size, num_threads)`：单调度器入口，将 N 个 `[C, H, W]` 拼接为 `[N, C, H, W]` 连续内存，主线程按拓扑序逐层调用算子 `forward(batch_input, batch_size, num_threads)`，最后按 batch 维度拆分输出
- `yolov8_network::train()`：4 阶段架构（批量前向 → 批量 Loss 与梯度聚合 → 批量反向 → 串行权重更新），采用 Mini-batch SGD 标准做法
- `yolov8_network::predict_batch()`：一次 `forward_batch` 调用处理整个 batch，取代旧的串行循环

**线程安全**：单调度器模式下中间状态保存在各算子成员变量中，无并发访问；权重更新按层串行避免权重矩阵竞争；算子内 fork-join 模式主线程不在线程池中，无死锁风险。

**设计文档**：[docs/compose/plans/2026-07-21-thread-architecture-refactor.md](../../../docs/compose/plans/2026-07-21-thread-architecture-refactor.md)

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

## 黑盒式统一训练 API（推荐）

`network::train_from_config()` 提供一站式训练入口，调用者只需传入配置，网络内部自动完成数据加载、网络构建、训练循环、验证、测试集评估、模型保存、损失曲线生成等全部流程。数据集按 COCO `images[].split` 字段（train/val/test）自动分流：**训练集仅用 train 划分**（无 split 时回退全量）；**验证优先用 val 划分**（无 val 时随机抽全量 fallback）；训练完成后按 `run_test` 在 **test 划分**上流式分批评估（无 test 时跳过，`test_loss=-1`）。NDJSON 未标注 split 且样本数 ≥30 时自动按 7/1/2 划分写入 split 字段。

```cpp
#include "AI/network/api/network.h"

using namespace AI::network;

// 配置训练参数
api::full_training_config cfg;
cfg.dataset_path = "path/to/data.ndjson";   // NDJSON 数据集
cfg.yaml_path = "res/yolov8.yaml";          // YOLOv8 模型配置
cfg.model_name = "yolov8_cpu";              // 模型名称
cfg.device = "cpu";                         // 设备："cpu" / "rhi-dx12" / "rhi-gl"
cfg.epochs = 50;                            // 训练轮数
cfg.batch_size = 16;                        // 批次大小
cfg.learning_rate = 0.001f;                 // 学习率
cfg.validation_freq = 5;                    // 每5轮验证一次
cfg.val_images = 0;                         // 0=自动随机抽取

// 一键启动训练
auto result = network::train_from_config(cfg);

// 训练完成后获取结果
if (result.success) {
    std::cout << "最终损失: " << result.final_loss << std::endl;
    std::cout << "最佳损失: " << result.best_loss
              << " (epoch " << result.best_epoch + 1 << ")" << std::endl;
    std::cout << "测试集损失: " << result.test_loss << std::endl;  // -1=未执行测试
    std::cout << "模型路径: " << result.model_path << std::endl;
}
```

**full_training_config 参数说明：**

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `dataset_path` | string | - | NDJSON 数据集文件路径 |
| `yaml_path` | string | - | YOLOv8 YAML 配置文件路径 |
| `model_name` | string | "yolov8" | 模型名称（用于输出目录命名） |
| `device` | string | "cpu" | 设备："cpu" / "rhi-dx12" / "rhi-gl" |
| `epochs` | int | 50 | 训练轮数 |
| `batch_size` | int | 16 | 批次大小 |
| `learning_rate` | float | 0.001 | 学习率 |
| `validation_freq` | int | 5 | 验证间隔（每N轮），0=不验证 |
| `val_images` | int | 0 | 验证图片数量，0=自动随机抽取（存在 val split 时取 val 图像数 10%，上限 10） |
| `run_test` | bool | true | 训练完成后是否运行测试集评估（无 test split 时自动跳过，test_loss=-1） |
| `download_images` | bool | true | 是否下载远程图像 |
| `max_samples` | int | 0 | 最大训练样本数，0=不限制 |

**输出产物（自动保存到 `res/models/<model_name>/`）：**
- `<model_name>_best.json` — 最佳模型权重
- `<model_name>_loss_curve.bmp` — 损失曲线图（零依赖 BMP）
- `validation/epoch_N/` — 验证标定图（带类别标签 + 检测框）

**设备强制指定规则：**
- `"cpu"` — 纯 CPU 模式，不初始化任何 GPU 后端
- `"rhi-dx12"` — 强制使用 DirectX 12，失败则报错
- `"rhi-gl"` — 强制使用 OpenGL，失败则报错
- 不允许自动回落到其他设备

## AI 黑盒推理框架（AI::inference）

提供「加载即用、链式调用、结果类型安全」的统一推理入口，命名空间 `AI::inference`，实现并入 `mylib_ai_network` 静态库（源码 `src/ai_network/inference/`）。设计文档见 `docs/compose/specs/2026-08-24-blackbox-inference-framework-design.md`。推理框架独立于训练模块，仅依赖 `network_base::predict()` 等推理侧能力。

### 核心能力

- **统一入口**：`inference::from("model.pt").run(...)` 链式一步推理；`from()` 采用延迟加载（仅做适配器探测，首次 `run()` 才真正加载模型）。
- **黑盒路由**：`model_registry` 按 文件扩展名 → 各适配器 `can_load()`（内容式探测：JSON `type` 字段、`.onnx` 魔数、扩展名覆盖）自动路由模型类型；`REGISTER_MODEL_ADAPTER` 宏静态注册。
- **类型安全结果**：`inference_result` 携带底层 `tensor_data` + 专用包装（`detect_result` / `classify_result`），`as<T>()` / `output<T>()` 提取。
- **设备可选**：`.device("auto"|"cpu"|"rhi-gl"|"rhi-dx")`，自动模式自 `device_selector` 选 RHI 最优后端（Win: DX12，其他: GL）并支持 CPU 回退。
- **预处理可插拔**：`.preprocess(fn)` 覆盖模型内嵌预处理；检测类含 `.conf_threshold()/.iou_threshold()/.max_detections()` 后处理阈值。

### 使用示例（YOLOv8 目标检测）

```cpp
#include "AI/inference/inference.h"
using namespace AI::inference;

// HWC 像素数据 + 宽高
auto res = from("yolov8n.pt")
    .device("auto")
    .conf_threshold(0.25f)
    .iou_threshold(0.45f)
    .run(image_data, w, h);

if (res.ok()) {
    auto det = res.output<detect_result>();   // 坐标已映射回原图
    for (auto& d : det.detections)
        std::cout << d.label << ": " << d.confidence << "\n";
}

// 直接输入模型张量
auto out = from("model.pt").run(input_tensor).output<tensor_data>();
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

A: YOLOv8 支持 `.pt` 与 `.json` 两种格式（按扩展名路由），均自包含（含网络结构 + 权重）：
- **`.pt`（PyTorch 风格）**：魔数 `YOLOV8PT` + 元数据 JSON（含 `model_config` 结构）+ 权重二进制。加载时无需外部 YAML，空网络直接 load 即可就地重建。
- **`.json`（AI 模块原生序列化）**：json 主文件（元数据 + 结构 config + 权重文件引用）+ 伴生 `.weights.bin`（`model_serializer::save_weights_binary` 二进制权重）。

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

### v2.10 (2026-08-26) — AI 黑盒推理框架（核心已实施）
- **新增 `AI::inference` 模块**（头文件 `include/AI/inference/` + 源码 `src/ai_network/inference/`）：`model_adapter_base` 适配器基类、`model_registry` 文件→适配器黑盒路由（`REGISTER_MODEL_ADAPTER` 宏）、`device_selector` 设备选择（auto/cpu/rhi-gl/rhi-dx，RHI 最优 + CPU 回退）、`inference_builder` 链式 API（`from()`/`device()`/`preprocess()`/`conf_threshold()`/`iou_threshold()`/`max_detections()`/`run()`/`meta()`）、`inference_result` 类型安全结果（`tensor_data`/`detect_result`/`classify_result`，`as<T>()`/`output<T>()`）
- **`yolo_adapter`**：复用 `yolov8_network::load/predict` + `parse_detections`，自实现 letterbox(640) 预处理 + 逆映射回原图后处理；内含式识别 .pt/.json 的 `type="yolov8"` 与 .onnx 的 `ONNX` 魔数；`REGISTER_MODEL_ADAPTER` 置于头文件末尾规避静态库注册对象被丢弃的链接问题
- **CMake**：`src/ai_network/CMakeLists.txt` 的 `mylib_ai_network` 源列表新增 5 个 .cpp（inference_result/device_selector/model_registry/inference_builder/adapters/yolo_adapter）
- **测试**：新增 `tests/ai/test_inference_framework.cpp`（debug::test 框架，6 项全部通过），已注册入 `tests/ai/CMakeLists.txt` 并加入 `test_ai` 聚合目标
- 设计文档状态 Draft → 核心已实施（`docs/compose/specs/2026-08-24-blackbox-inference-framework-design.md`）

### v2.9 (2026-08-25) — full_trainer 头/源分离 + 训练 val/test 分流 + NDJSON 自动分流
- **full_trainer 头/源分离**：`network.h` 中 full_trainer 全部方法实现（`load_dataset`/`build_network`/`run`/`train_loop`/`generate_mlp_synthetic_data`/`train_loop_mlp`/`run_validation`）迁移至新文件 `src/ai_network/api/full_trainer.cpp`（去 inline，保留完整签名），原位置替换为迁移说明注释；CMakeLists 登记 `api/streaming_dataset.cpp` + `api/full_trainer.cpp`
- **streaming_dataset 头/源分离 + split 支持**：`streaming_dataset.h` 改纯声明，实现迁移至 `src/ai_network/api/streaming_dataset.cpp`；`coco_image_entry` 新增 `split` 字段；`load_from_ndjson`/`load_coco` 新增 `split_filter` 参数（空串=不过滤）；新增 `count_splits()` 统计各 split 图像数
- **类型扩展（training_types.h / full_trainer.h）**：`full_train_result::test_loss`（-1=未执行）；`training_history::test_loss` + `to_csv` 新增 test_loss 列；`full_training_config::run_test`（默认 true）
- **修复**：add_epoch 级联 bug（val_loss 误填 train_acc 参数位致 history.val_loss 永远为空）；CSV 表头 13 列 vs 写入 10 列不匹配（补全 `val_backend`/`val_saved_images`/`val_labels` + 新增 test_loss 列）
- **val 分流**：`run_validation` 存在 `split=="val"` 时仅从 val 图像抽样（val_count 默认取 val 图像数 10% 上限 10），无 val 保留随机抽全量 fallback
- **test 评估**：训练完成后 `run_test=true` 且存在 `split=="test"` 时流式加载 + 分批推理计算 `test_loss`，写入 result/history；无 test 或 run_test=false 时跳过（-1）
- **NDJSON 自动分流**：`ndjson_converter` 无 split 字段且样本数 ≥30 时固定 seed 42 打乱按 7/1/2 划分 train/val/test 写入 COCO `images[].split`；<30 不划分走 fallback；触发日志 `<AI_ndjson>未检测到分流标签，自动分流，{}张train，{}张val，{}张test。`
- **训练集仅用 train split**：`train_loop` 检测到 `"train"` 划分时仅加载 train 照片训练（val/test 隔离，不混入训练）；无 split（小数据集）回退全量；`load_coco` 加载完成后日志追加各 split 照片数（`COCO 加载完成: {} 张图像，{}张train，{}张val，{}张test`）

### v2.8 (2026-08-22) — 模型保存逻辑重构
- **`.pt` 自包含化**：`yolov8_network::save_pytorch` 元数据内嵌 `model_config` 结构；`load_pytorch` 网络未构建时经 `init_from_config()` 就地重建（无需外部 YAML）。
- **`.json` 配套二进制权重**：`model_serializer` 新增 `save_weights_binary`/`load_weights_binary`；YOLOv8 `.json` = json 主文件（元数据+config+权重引用）+ 伴生 `.weights.bin`。
- **黑盒训练器多格式保存**：`train_loop` 实际使用 `cfg.model_format`/`cfg.save_formats`（此前硬编码 `.json` 且无权重）；AUTO 按网络类型解析（YOLOv8→`.pt`/其他→`.json`）。
- **修复**：`save_pytorch` 跨容器迭代器断言（get_parameters() 双调用）。
- **验证**：test_model_save 4/4（含 4700 万参数权重一致回环）；test_yolov8/test_network_minimal 编译通过。

### v2.7 (2026-08-21) — DX12 显存缓冲池接入
- **gpu_backend DX12 分支接入缓冲池**：`initialize()` 为 `gpu_backend_type::directx12` 创建 `dx12_buffer_pool` 并 `set_pool_linkage`（与 GL 分支对称），AI 训练 DX12 路径的 `create_buffer` 走池化分配（不再回退直接创建）
- **新增测试**：`tests/rhi/test_dx12_buffer_pool.cpp`（3 用例，真实 NVIDIA GPU 通过）
- **已知**：DX12 GLSL→HLSL 翻译器不完善，DX12 计算着色器直接写 HLSL

### v2.6 (2026-07-21) — YOLOv8 线程架构重构：单调度器 + 算子内并行
- **废除"一个样本一个线程"外层分发**：删除旧 `train()` 中为每个样本提交 `thread::pool` 任务的逻辑，避免与算子内通道级并行叠加导致线程数倍数膨胀
- **新增 `forward_batch()` 单调度器入口**：将 N 个 `[C, H, W]` 样本拼接为 `[N, C, H, W]` 连续内存块，主线程按拓扑序逐层调用算子 `forward(batch_input, batch_size, num_threads)`
- **Batch 降维**：独立 Batch 维度整合为 Tensor 物理维度，确保数据连续性，提升 GEMM 大矩阵访存局部性
- **Intra-op 并行**：算子内部通过库内 `thread::thread_pool` 做通道级切片 GEMM（fork-join 模式，无死锁风险）
- **Mini-batch SGD**：累加 batch 梯度后取平均，一次权重更新（取代旧的逐步 SGD）
- **`predict_batch()` 重构**：删除串行循环，调用 `forward_batch` 一次处理整个 batch
- **接口不变**：`network_base::train()` / `predict_batch()` 等虚函数签名保持不变
- **最小侵入**：仅修改 `yolov8_network` 实现；算子层已支持 `batch_size > 1`，无需修改
- **架构设计文档**：`docs/compose/plans/2026-07-21-thread-architecture-refactor.md`（含模块划分、核心类图、时序图、线程交互模型）

### v2.5 (2026-07-19) — Network 统一训练 API
- **full_training_config 结构体**：封装所有训练参数（数据集路径、YAML配置、设备、轮数、验证间隔等）
- **full_trainer 黑盒训练器**：`full_trainer::run()` 一站式完成数据加载→网络构建→训练→验证→模型保存→损失曲线生成
- **network::train_from_config()**：统一对外 API，调用者只需传入配置即可完成全部训练流程
- **自动验证**：训练过程中定期验证，未检测到测试集时自动随机抽取训练图片绘制检测框标定图
- **自动保存最佳模型**：训练过程中自动追踪并保存损失最低的模型（仅结束时保存一次）
- **损失曲线 BMP**：零依赖手绘 BMP 损失曲线图
- **设备严格指定**：按配置字符串（"cpu"/"rhi-dx12"/"rhi-gl"）使用设备，不允许回落
- **验证标定图带标签**：从 NDJSON 元数据加载类别名，5x7 位图字体绘制在检测框上方
- **test_yolov8.cpp 简化**：从1141行精简为约130行，仅作为三后端训练对比入口
- **NDJSON 类别名加载**：`load_class_names()` 从 NDJSON 第一行解析 class_names 字段
- **圆形依赖解决**：`full_trainer.h` 仅前向声明 `network`，实现放在 `network.h` 中

### v2.4 (2026-07-19) — NDJSON 训练集兼容
- **NDJSON 格式支持**：新增 `ndjson_converter` 实现 YOLO 格式 NDJSON 训练集解析
  - 完整的 NDJSON 行解析（metadata + image records）
  - YOLO 归一化坐标（中心点+宽高）自动转换为 COCO 像素坐标（左上角+宽高）
  - 智能缓存机制：首次转换保存 COCO JSON，后续加载直接复用
- **数据集路径管理**：新增 `dataset_paths` 工具类
  - 自动从 NDJSON 文件名提取数据集名称
  - 标准化目录结构：`<exe_dir>/res/datasets/<dataset_name>/`
- **图像下载**：支持从 URL 下载图像到本地（并发、进度回调、重试）
- **测试覆盖**：新增 `tests/ai/test_ndjson.cpp`，5 项测试全部通过

### v2.3 (2026-06-12) — 兼容层全面优化
- **GPU Dispatcher 修复**：修复 `gpu_dispatch.h` 中 `device_` 始终为空导致 GPU 加速永远回退 CPU 的关键问题，通过新增 `gpu_backend::get_device_shared()` 接口提供 `shared_ptr<device>` 给 `compute_shader_dispatcher`
- **HLSL 着色器补充**：补齐 `concat_n_shader_hlsl` 和 `dfl_complete_decode_shader_hlsl` 缺失的 HLSL 版本，实现 GLSL/HLSL 双后端完全覆盖
- **GGUF 推理引擎完成**：`gguf_inference.h` 从占位实现全面升级为完整的 Transformer 推理引擎，支持：
  - 文本生成（`generate()`）与多轮对话（`chat()`）
  - 完整的 RMS LayerNorm、SiLU 激活、因果多头注意力、FFN（Gate+Up+Down）前向传播
  - Top-K 采样、温度控制、上下文管理
  - 词嵌入提取（`get_embeddings()`）
  - 模型信息解析（`parse_model_info()`）
- **GGUF GPU 反量化**：`dequantize_gpu()` 实现 GPU 着色器反量化逻辑，支持 Q4_0/Q4_1/Q5_0/Q5_1/Q8_0 格式
- **线程安全**：`compatible_base`、`operator_evaluator`、`component_merger`、`third_party_review` 添加 `std::mutex` 保护，`compatible_gpu_manager` 使用 `std::recursive_mutex` 确保所有公共方法线程安全
- **组件合并器**：`component_merger` 实现实际的文件操作、适配器代码生成、图形化 JSON 配置输出等合并逻辑
- **YOLOv8 模型构建**：`yolov8.h` 添加 `run_inference()` 完整推理管线、模型缩放辅助函数、`inference_config/result` 结构体
- **命名空间修复**：修复 `image_utils.h` 中错误的 `AI::network::yolov8::utils` 为 `AI::network::compatible::yolov8::utils`
- **示例程序**：新增 `test_ai_network.cpp`（8 个测试模块覆盖兼容层全部接口）和 `test_yolov8.cpp`（8 个测试模块覆盖 YOLOv8 兼容层全部功能）

### v2.1 (2026-06-08)
- **RHI 调度器集成完成**：实现计算着色器与 RHI 管线的完整集成
- **GPU dispatch 实现**：池化、拼接、DFL 解码、激活函数等操作均支持真正的 GPU 加速
- **性能提升**：GPU 加速比约 4.1 倍
- **新增文件**：`Compatible/gpu_dispatch.h` - GPU dispatch 辅助类
- **更新文件**：`Compatible/compatible_gpu_backend.h` - 集成 RHI 调度器

### v2.0 (2026-06)
- 统一 API 接口重构（PyTorch/Keras 风格）
- Adam 优化器 Bug 修复
- 新增 HTTP 连接池支持
- 新增可视化图表（混淆矩阵、ROC、PR 曲线）
- 新增 ai-cli 统一命令行工具
- 模块化拆分（conv_layer、norm_layer 等）

### v1.0
- 基础神经网络实现
- GPU 加速支持
- YOLOv8 兼容层
- 强化学习 Q-Learning
