# 神经网络模块 (neural_network) 开发手册

## 模块概述

`neural_network` 是 AI 模块下的新神经网络架构，提供模块化、可插拔的神经网络实现。与旧的 `ai_network` 模块相比，新模块具有更好的可扩展性和配置驱动能力。

## 架构特点

1. **模块化设计**：算子、损失函数、优化器均为独立模块
2. **配置驱动**：通过 JSON 配置文件定义网络结构
3. **插件化架构**：基于 `runtime::TypeRegistry` 实现算子和损失函数的动态注册
4. **版本路由**：支持多版本模型的加载和转换

## 目录结构

```
neural_network/
├── core/                   # 核心接口定义
│   ├── operator.h          # 算子基类
│   ├── loss.h              # 损失函数基类
│   ├── network.h           # 网络接口
│   ├── config.h            # 配置结构
│   └── tensor.h            # 张量类
├── registry/               # 注册表
│   ├── operator_registry.h # 算子注册表
│   └── loss_registry.h     # 损失函数注册表
├── operators/              # 算子实现
│   ├── conv2d_operator.h   # 卷积算子
│   ├── dense_operator.h    # 全连接算子
│   └── activation_operator.h # 激活函数算子
├── builder/                # 网络构建器
│   └── network_builder.h   # 配置驱动的网络构建
├── config/                 # 配置解析
│   └── config_parser.h     # JSON 配置解析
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
│   └── trainer.h           # 训练器（梯度积累 + MSE + 检查点）
├── data/                   # 数据加载
│   ├── dataset.h           # Dataset / Sample / Batch / DataLoader
│   └── ndjson_dataset.h    # NDJSON 文本数据集
├── inference/
│   └── inference_engine.h  # 推理引擎（前向 / 批量 / softmax+topk / set_training）
└── runtime/                # 运行时
    ├── runtime_scheduler.h # 运行时调度器
    └── dag_node.h          # DAG 节点
```

> 算子已迁移为**有状态可训练**契约（`forward(input)` / `backward(grad_output)` / `parameters()` / `init_params`），Tensor 增强梯度与逐元素/归约运算，详见 [10_training_inference.md](10_training_inference.md)。

## 运行时 DAG 并发调度

`runtime/` 下 `RuntimeScheduler`（`runtime_scheduler.{h,cpp}`）的 `build_dag` / `forward` / `backward` 已由空壳桩实现为完整 DAG 并发执行引擎：

- **`build_dag(const Network&)`**：从各 `DAGNode` 的 `dependencies` 真正编译依赖图，构建 `prereq`（前驱）/`dependents`（后继），校验依赖索引与自依赖，失败置 `last_error`。
- **`forward` / `backward`**：各触发一次 DAG 执行并 `wait` 完成。
- **并发模型（非阻塞 Continuation）**：`CPU_DAG` / `AUTO` 异步入线程池（inter-op 执行 `prepare_fn` 后分发 intra-op 子任务，最后一个子任务触发 `on_node_complete` 并按权重优先派生就绪下游）；`GPU_SERIAL` 拓扑序串行。
- **接口**：`wait()` 阻塞至全部节点完成；新增 `last_error()` 返回最近一次执行的首个错误；异常在节点回调内捕获不崩溃。

实现参考了旧 `dag_scheduler` 的非阻塞 Continuation 算法但独立实现，不依赖旧分支 `bitmap_manager`。配套测试见 [08_runtime.md](08_runtime.md)，`test_runtime_scheduler` 共 23 项全绿。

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

### 2. 注册自定义算子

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
| [10_training_inference.md](10_training_inference.md) | 训练与推理框架（Optimizer/Trainer/DataLoader/InferenceEngine/CheckpointIO 与有状态化改造） |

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
cmake --build build --target test_neural_network_core
cmake --build build --target test_operator_registry
cmake --build build --target test_config_parser
cmake --build build --target test_network_builder
cmake --build build --target test_network_integration

# 运行测试
./build/tests/Debug/neural_network/test_neural_network_core
./build/tests/Debug/neural_network/test_network_integration
```
