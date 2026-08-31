# 神经网络模块 (neural_network) 开发手册

## 模块概述

`neural_network` 是 AI 模块下的新神经网络架构，提供模块化、可插拔的神经网络实现。与旧的 `ai_network` 模块相比，新模块具有更好的可扩展性和配置驱动能力。

## 架构特点

1. **模块化设计**：算子、损失函数、优化器均为独立模块
2. **配置驱动**：通过 JSON 配置文件定义网络结构（含 `num_classes: "auto"` 自动推断）
3. **插件化架构**：基于 `runtime::TypeRegistry` 实现算子和损失函数的动态注册
4. **版本路由**：支持多版本模型的加载和转换
5. **内存对齐**：运行时动态对齐分配器，根据 CPU 指令集自动选择 64B/32B/16B 对齐
6. **可视化辅助**：`batch_visualizer` 配置驱动的训练批预览，非图片数据集安全跳过

## 目录结构

```
neural_network/
├── core/                   # 核心接口定义
│   ├── operator.h          # 算子基类
│   ├── loss.h              # 损失函数基类
│   ├── network.h           # 网络接口
│   ├── config.h            # 配置结构（NetworkConfig / OperatorConfig / Connection）
│   ├── tensor.h            # 张量类（aligned_vector<float> 动态对齐存储，含 grad_ 梯度、逐元素运算）
│   ├── gemm.h              # 通用矩阵乘法（纯运行时路由，无条件编译）
│   ├── aligned_allocator.h # 运行时动态对齐分配器（AVX-512=64B / AVX2=32B / SSE=16B）
│   └── cpu_dispatch.h      # CPU 运算分发（单例，init 时检测指令集并设置对齐值）
├── registry/               # 注册表
│   ├── operator_registry.h # 算子注册表
│   ├── loss_registry.h     # 损失函数注册表
│   ├── loss_operators.h    # 损失算子组合注册
│   ├── assigner_registry.h # 目标分配器注册表
│   └── optimizer_registry.h# 优化器注册表
├── operators/              # 算子实现
│   ├── conv2d_operator.h   # 2D 卷积算子
│   ├── dense_operator.h    # 全连接算子
│   ├── activation_operator.h # 激活函数算子（ReLU / Sigmoid / Tanh / LeakyReLU）
│   ├── batch_norm_operator.h # 批归一化算子（训练/推理两态）
│   ├── pooling_operator.h  # 池化算子（MaxPool / AvgPool）
│   ├── silu_operator.h     # SiLU 激活函数（x * sigmoid(x)）
│   ├── upsample_operator.h # 上采样算子（nearest / bilinear）
│   ├── concat_operator.h   # 通道拼接算子（多输入支持）
│   ├── composite_operator.h # 复合算子基类（子算子链管理）
│   ├── c2f_operator.h      # YOLOv8 C2f 复合算子（forward/backward 整批 4D）
│   ├── sppf_operator.h     # YOLOv8 SPPF 复合算子（空间金字塔池化 - Fast；整批 4D 反向缓存）
│   └── detect_head_operator.h # YOLOv8 检测头（cls + reg 1x1 Conv2d；strides/block_order 配置化，整批 4D 前向 + backward_multi 重写）
├── builder/                # 网络构建器
│   └── network_builder.h   # 配置驱动的网络构建
├── config/                 # 配置解析
│   ├── config_parser.h     # JSON 配置解析
│   └── yolov8_presets.h    # YOLOv8n/s/m/l/x 预设网络配置
├── basic/                  # 基础实现
│   ├── parameter.h         # 可训练参数容器（权重 + 梯度）
│   └── basic_network.h     # 基础网络实现
├── versioning/             # 版本管理 + 检查点
│   ├── version_router.h    # 版本路由器
│   ├── model_handler.h     # 模型处理器接口
│   ├── v1_handler.h        # 旧版本处理器
│   ├── v2_handler.h        # 新版本处理器
│   └── checkpoint_io.h     # JSON / YAML / ONNX 三格式检查点
├── training/               # 训练框架
│   ├── optimizer.h         # SGD / Adam / AdamW（权重衰减 + 梯度裁剪 + NaN 防御）
│   ├── lr_scheduler.h      # Step / Cosine / Exponential 学习率调度
│   ├── trainer.h           # 训练器（梯度积累 + MSE + 检查点）
│   ├── dag_trainer.h       # DAG 训练器（build 支持 dataset 参数自动解析 num_classes auto）
│   ├── assigner.h          # 目标分配器基类（GT→预测框 正负样本分配）
│   └── task_aligned_assigner.h # Task-Aligned 分配器（TOOD / RTMDet 风格）
├── loss/                   # 损失函数
│   └── yolov8_loss.h       # YOLOv8 联合损失（CIoU + BCE + DFL 加权求和）
├── data/                   # 数据加载
│   ├── dataset.h           # Dataset / Sample / Batch / DataLoader（含 supports_visualization 虚方法）
│   ├── ndjson_dataset.h    # NDJSON 文本数据集
│   ├── ndjson_converter.h  # NDJSON → COCO 格式资源准备器
│   ├── detect_dataset.h    # 检测图像数据集（懒加载真实图像，supports_visualization=true）
│   └── batch_visualizer.h  # 训练批可视化辅助（对齐旧分支 draw_batch_preview，全量 GT 框绘制）
├── inference/
│   └── inference_engine.h  # 推理引擎（前向 / 批量 / softmax+topk / set_training / DAG 模式）
└── runtime/                # 运行时
    ├── runtime_scheduler.h # 运行时调度器（DAG 并发执行引擎）
    ├── dag_node.h          # DAG 节点
    ├── dag_builder.h       # DAG 构建器（拓扑排序 + 算子实例化 + 调度器初始化）
    └── tensor_router.h     # 张量路由表（节点间数据传递）
```

> 算子已迁移为**有状态可训练**契约（`forward(input)` / `backward(grad_output)` / `parameters()` / `init_params`），Tensor 增强梯度与逐元素/归约运算，详见 [10_training_inference.md](10_training_inference.md)。

## 运行时 DAG 并发调度

`runtime/` 下 `RuntimeScheduler`（`runtime_scheduler.{h,cpp}`）的 `build_dag` / `forward` / `backward` 已由空壳桩实现为完整 DAG 并发执行引擎：

- **`build_dag(const Network&)`**：从各 `DAGNode` 的 `dependencies` 真正编译依赖图，构建 `prereq`（前驱）/`dependents`（后继），校验依赖索引与自依赖，失败置 `last_error`。
- **`forward` / `backward`**：各触发一次 DAG 执行并 `wait` 完成。
- **并发模型（非阻塞 Continuation）**：`CPU_DAG` / `AUTO` 异步入线程池（inter-op 执行 `prepare_fn` 后分发 intra-op 子任务，最后一个子任务触发 `on_node_complete` 并按权重优先派生就绪下游）；`GPU_SERIAL` 拓扑序串行。
- **接口**：`wait()` 阻塞至全部节点完成；新增 `last_error()` 返回最近一次执行的首个错误；异常在节点回调内捕获不崩溃。

实现参考了旧 `dag_scheduler` 的非阻塞 Continuation 算法但独立实现，不依赖旧分支 `bitmap_manager`。配套测试见 [08_runtime.md](08_runtime.md)，`test_runtime_scheduler` 共 23 项全绿。

## GEMM 运行时路由与内存对齐

### 路由架构

所有 SIMD 实现（SSE/AVX2/AVX-512）**始终编译**，不使用 `#ifdef` 条件编译。`CPUDispatch::init()` 在网络初始化时通过 `runtime::device::CpuProbe` 检测 CPU 指令集并缓存最佳路径：

```
AVX-512 (64B对齐, 8×16微核) → AVX2+FMA (32B对齐, 4×8微核) → SSE (16B对齐, 2×4微核) → NAIVE (标量)
```

每次 `gemm()` 调用直接读取缓存的路由结果，无分支预测开销。

### 动态对齐分配器

`aligned_allocator.h` 提供运行时动态对齐的 `std::vector` 替代品：

```cpp
// CPUDispatch::init() 根据 CPU 能力设置对齐值
if (has_avx512_) set_current_alignment(64);   // AVX-512: 64字节
else if (has_avx2_) set_current_alignment(32); // AVX2: 32字节
else set_current_alignment(16);                 // SSE: 16字节

// Tensor 内部使用 aligned_vector<float>
core::aligned_vector<float> data_;  // 每次 allocate 查询 current_alignment()
```

GEMM 微核的 `_mm*_load_ps` 对齐 fast path 命中率从 0% 提升到 100%，AVX-512 性能提升约 13%。

## 快速开始

### 1. 从 JSON 配置构建网络

```cpp
#include "AI/neural_network/builder/network_builder.h"

std::string json = R"({
    "name": "my_network",
    "version": "1.0",
    "operators": [
        {
            "type": "conv2d",
            "name": "conv1",
            "params": {
                "in_channels": 3,
                "out_channels": 64,
                "kernel_size": 3
            }
        },
        {
            "type": "relu",
            "name": "relu1"
        }
    ],
    "connections": [
        {"from": "input", "to": "conv1"},
        {"from": "conv1", "to": "relu1"},
        {"from": "relu1", "to": "output"}
    ]
})";

auto result = AI::neural_network::builder::NetworkBuilder::from_json(json);
if (result.ok()) {
    auto& network = result.value();
    // 使用网络...
}
```

### 2. 使用 DAGTrainer 训练检测模型

```cpp
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/config/yolov8_presets.h"

using namespace AI::neural_network;

// 1. 加载预设配置（num_classes 设为 "auto" 自动推断）
auto* json = yolov8::presets::YOLOV8N_JSON;

// 2. 解析为 NetworkConfig
auto cfg_result = builder::ConfigParser::parse(json);
if (!cfg_result.ok()) return;
auto& net_cfg = cfg_result.value();

// 3. 准备数据集（num_classes 从 annotations 推断）
auto ds = data::DetectDataset::create(ndjson_path, 640, 32, true);
if (!ds.ok()) return;

// 4. 构建 DAG（传入 dataset 自动解析 auto num_classes）
training::DAGTrainer trainer;
auto build_result = trainer.build(net_cfg, &ds.value());
if (!build_result.ok()) return;

// 5. 配置训练参数
training::TrainConfig train_cfg;
train_cfg.epochs = 100;
train_cfg.batch_size = 16;
train_cfg.optimizer = "sgd";
train_cfg.learning_rate = 0.01f;
train_cfg.visualize = true;        // 启用训练可视化
train_cfg.visualize_every = 5;     // 每 5 epoch 保存预览

// 6. 执行训练循环
auto result = trainer.run(ds.value(), train_cfg).value();
```

### 3. 注册自定义算子

```cpp
#include "AI/neural_network/registry/operator_registry.h"

class MyCustomOperator : public AI::neural_network::OperatorBase {
    // 实现接口...
};

// 静态注册
struct MyOperatorRegistrar {
    MyOperatorRegistrar() {
        AI::neural_network::registry::OperatorRegistry::register_operator(
            "my_custom_op",
            []() { return std::make_unique<MyCustomOperator>(); }
        );
    }
};
static MyOperatorRegistrar registrar;
```

### 4. 使用 YOLOv8 预设配置

```cpp
#include "AI/neural_network/config/yolov8_presets.h"

// 直接使用预设 JSON 构建网络
const char* json = AI::neural_network::yolov8::presets::YOLOV8N_JSON;
auto result = AI::neural_network::builder::NetworkBuilder::from_json(json);

// 或通过规模名获取
const char* json2 = AI::neural_network::yolov8::presets::get_preset("m");

// 支持的规模: "n"(nano), "s"(small), "m"(medium), "l"(large), "x"(xlarge)
```

## 文档列表

| 文档 | 说明 |
|------|------|
| [01_architecture.md](01_architecture.md) | 架构设计与核心概念 |
| [02_core_interfaces.md](02_core_interfaces.md) | 核心接口详解 |
| [03_registry_system.md](03_registry_system.md) | 注册表系统 |
| [04_config_parser.md](04_config_parser.md) | 配置解析器 |
| [05_network_builder.md](05_network_builder.md) | 网络构建器 |
| [06_operators.md](06_operators.md) | 内置算子 |
| [07_versioning.md](07_versioning.md) | 版本管理 |
| [08_runtime.md](08_runtime.md) | 运行时调度 |
| [09_migration_guide.md](09_migration_guide.md) | 从 ai_network 迁移指南 |
| [10_training_inference.md](10_training_inference.md) | 训练与推理框架（Optimizer/Trainer/DAGTrainer/DataLoader/InferenceEngine/CheckpointIO/Assigner/Yolov8Loss 与有状态化改造） |
| [11_yolov8_4d_config_driven.md](11_yolov8_4d_config_driven.md) | YOLOv8 训练路径统一 4D + 配置驱动化实施方案（Phase0-4 已全部落地：基类多输入契约 / 布局配置化 / DetectHead 反向重写 / 损失数学移植+TAA接入 / 整批 [B,C,H,W] 批化+标准 BN 语义） |

## 依赖关系

- `runtime` 模块：提供 `TypeRegistry`、`result<T>` 等基础能力
- `nlohmann/json`：JSON 解析（通过 vcpkg）
- `thread` 模块：线程池支持

## 编译配置

在 CMakeLists.txt 中添加：

```cmake
# 神经网络模块
add_subdirectory(src/AI/neural_network)

# 测试（可选）
if(BUILD_TESTS)
    add_subdirectory(tests/ai/neural_network)
endif()
```

## 测试

```bash
# 构建所有测试
cmake --build build --config Release --target test_gemm           # GEMM SIMD 正确性 + 路由 + 性能
cmake --build build --config Release --target test_operators       # 算子前向/反向
cmake --build build --config Release --target test_config_parser   # 配置解析 + 验证
cmake --build build --config Release --target test_network_builder # 网络构建器
cmake --build build --config Release --target test_network_integration
cmake --build build --config Release --target test_dag_trainer     # DAG 训练器
cmake --build build --config Release --target test_yolov8_e2e      # YOLOv8 端到端
cmake --build build --config Release --target test_detect_head     # 检测头
cmake --build build --config Release --target test_assigner        # 目标分配器
cmake --build build --config Release --target test_yolov8_loss     # YOLOv8 损失
cmake --build build --config Release --target test_yolov8_real_train  # 真实训练
cmake --build build --config Release --target test_yolov8_batch_train  # 整批 [B,C,H,W] 训练（Phase4）
```
