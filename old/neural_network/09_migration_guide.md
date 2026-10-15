# 从 ai_network 迁移指南

## 概述

本文档帮助开发者从旧的 `ai_network` 模块迁移到新的 `neural_network` 模块。

## 主要变化

| 特性 | ai_network (旧) | neural_network (新) |
|------|-----------------|---------------------|
| 命名空间 | `AI::network` | `AI::neural_network` |
| 配置方式 | 硬编码 | JSON 配置文件 |
| 算子注册 | 编译时绑定 | 运行时注册 |
| 扩展性 | 需修改核心代码 | 插件式扩展 |
| 错误处理 | 异常 | `mylib::result<T>` |
| 版本管理 | 无 | 版本路由器 |

## 迁移步骤

### 1. 更新命名空间

```cpp
// 旧代码
#include "AI/network/api/network.h"
AI::network::network::train_from_config(cfg);

// 新代码
#include "AI/neural_network/builder/network_builder.h"
#include "AI/neural_network/core/network.h"
AI::neural_network::builder::NetworkBuilder::from_json(json);
```

### 2. 更新网络构建方式

```cpp
// 旧代码：硬编码构建
AI::network::models::ann_network net;
net.add_layer(784, 128, AI::network::core::_RELU);
net.add_layer(128, 10, AI::network::core::_SOFTMAX);

// 新代码：配置驱动构建
std::string json = R"({
    "name": "my_network",
    "operators": [
        {
            "type": "dense",
            "name": "fc1",
            "params": { "in_size": 784, "out_size": 128 }
        },
        {
            "type": "relu",
            "name": "relu1"
        },
        {
            "type": "dense",
            "name": "fc2",
            "params": { "in_size": 128, "out_size": 10 }
        }
    ]
})";
auto result = AI::neural_network::builder::NetworkBuilder::from_json(json);
```

### 3. 更新算子调用

```cpp
// 旧代码
auto conv = std::make_unique<AI::network::layers::conv2d_layer>(3, 64, 3);
conv->forward(input, batch_size);

// 新代码
OperatorConfig config;
config.type = "conv2d";
config.params["in_channels"] = 3;
config.params["out_channels"] = 64;
config.params["kernel_size"] = 3;

auto op = AI::neural_network::registry::OperatorRegistry::create("conv2d");
op->forward(input, config);
```

### 4. 更新损失函数

```cpp
// 旧代码
float loss = AI::network::core::loss::mse(pred, target);
auto grad = AI::network::core::loss::mse_grad(pred, target);

// 新代码
auto loss_fn = AI::neural_network::registry::LossRegistry::create("mse");
float loss = loss_fn->compute(pred, target);
auto grad = loss_fn->gradient(pred, target);
```

### 5. 更新模型保存/加载

```cpp
// 旧代码
net.save_model("model.json");
net.load_model("model.json");

// 新代码
// 保存
auto serialize_result = network->serialize();
if (serialize_result.ok()) {
    std::ofstream file("model.json");
    file << serialize_result.value();
}

// 加载
auto result = AI::neural_network::builder::NetworkBuilder::from_config("model.json");
```

### 6. 更新错误处理

```cpp
// 旧代码：异常处理
try {
    net.save_model("model.json");
} catch (const std::exception& e) {
    std::cerr << "保存失败: " << e.what() << std::endl;
}

// 新代码：result<T> 处理
auto result = network->serialize();
if (!result.ok()) {
    std::cerr << "序列化失败: " << result.message() << std::endl;
}
```

## API 对照表

### 网络构建

| 旧 API | 新 API |
|--------|--------|
| `ann_network::add_layer()` | `NetworkBuilder::from_json()` |
| `ann_network::set_optimizer()` | 配置文件中的 `training.optimizer` |
| `ann_network::forward()` | `RuntimeScheduler::forward()` |
| `ann_network::backward()` | `RuntimeScheduler::backward()` |

### 算子

| 旧 API | 新 API |
|--------|--------|
| `conv2d_layer` | `OperatorRegistry::create("conv2d")` |
| `dense_layer` | `OperatorRegistry::create("dense")` |
| `max_pool2d_layer` | `OperatorRegistry::create("max_pool")` |

### 损失函数

| 旧 API | 新 API |
|--------|--------|
| `loss::mse()` | `LossRegistry::create("mse")` |
| `loss::cross_entropy()` | `LossRegistry::create("cross_entropy")` |
| `loss::binary_cross_entropy()` | `LossRegistry::create("binary_cross_entropy")` |

### 优化器

| 旧 API | 新 API |
|--------|--------|
| `optimizer_type::_SGD` | 配置文件中的 `"optimizer": "sgd"` |
| `optimizer_type::_ADAM` | 配置文件中的 `"optimizer": "adam"` |

## 配置文件示例

### 旧代码对应的 JSON 配置

```cpp
// 旧代码
AI::network::models::ann_network net;
net.add_layer(784, 128, AI::network::core::_RELU);
net.add_layer(128, 64, AI::network::core::_RELU);
net.add_layer(64, 10, AI::network::core::_SOFTMAX);
net.set_optimizer(AI::network::models::ann_network::_ADAM);
```

```json
{
    "name": "mlp_classifier",
    "version": "1.0",
    "operators": [
        {
            "type": "dense",
            "name": "fc1",
            "params": {
                "in_size": 784,
                "out_size": 128
            }
        },
        {
            "type": "relu",
            "name": "relu1"
        },
        {
            "type": "dense",
            "name": "fc2",
            "params": {
                "in_size": 128,
                "out_size": 64
            }
        },
        {
            "type": "relu",
            "name": "relu2"
        },
        {
            "type": "dense",
            "name": "fc3",
            "params": {
                "in_size": 64,
                "out_size": 10
            }
        }
    ],
    "connections": [
        {"from": "input", "to": "fc1"},
        {"from": "fc1", "to": "relu1"},
        {"from": "relu1", "to": "fc2"},
        {"from": "fc2", "to": "relu2"},
        {"from": "relu2", "to": "fc3"},
        {"from": "fc3", "to": "output"}
    ],
    "loss": {
        "type": "cross_entropy"
    },
    "training": {
        "optimizer": "adam",
        "learning_rate": 0.001,
        "epochs": 100,
        "batch_size": 32
    }
}
```

## 常见问题

### Q1: 如何添加自定义算子？

A1: 继承 `OperatorBase` 接口，实现静态注册：

```cpp
class MyOperator : public OperatorBase {
    // 实现接口...
};

struct MyRegistrar {
    MyRegistrar() {
        OperatorRegistry::register_operator("my_op",
            []() { return std::make_unique<MyOperator>(); });
    }
};
static MyRegistrar registrar;
```

### Q2: 如何使用 GPU 加速？

A2: 目前 GPU 算子尚未迁移到新模块。可以使用 `ExecutionMode::GPU_SERIAL` 模式，等待 GPU 算子迁移完成。

### Q3: 如何处理旧版本模型？

A3: 使用版本路由器加载旧版本模型：

```cpp
VersionRouter router;
router.register_handler({1, 0, 0}, [](const ModelVersion& v) {
    return std::make_unique<V1Handler>(v);
});

auto version = VersionRouter::parse_version("old_model.json");
auto handler = router.get_handler(version.value());
auto network = handler->load("old_model.json");
```

### Q4: 如何调试网络构建？

A4: 使用配置验证和序列化：

```cpp
// 验证配置
auto validate_result = ConfigParser::validate(config);
if (!validate_result.ok()) {
    std::cerr << "配置错误: " << validate_result.message() << std::endl;
}

// 序列化网络
auto serialize_result = network->serialize();
std::cout << "网络配置: " << serialize_result.value() << std::endl;
```

## 迁移检查清单

- [ ] 更新命名空间
- [ ] 更新网络构建方式
- [ ] 更新算子调用
- [ ] 更新损失函数
- [ ] 更新模型保存/加载
- [ ] 更新错误处理
- [ ] 创建 JSON 配置文件
- [ ] 测试新模块功能
- [ ] 移除旧模块依赖

## 获取帮助

如有问题，请查看：
- [架构设计](01_architecture.md)
- [核心接口](02_core_interfaces.md)
- [注册表系统](03_registry_system.md)
- [配置解析器](04_config_parser.md)
- [网络构建器](05_network_builder.md)
