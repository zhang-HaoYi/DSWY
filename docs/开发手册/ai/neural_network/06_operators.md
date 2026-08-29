# 内置算子

## 概述

`neural_network` 模块提供以下内置算子，可通过注册表动态创建。

## 算子列表

| 算子类型 | 说明 | 参数 |
|----------|------|------|
| `conv2d` | 2D 卷积算子 | in_channels, out_channels, kernel_size, stride, padding |
| `dense` | 全连接算子 | in_size, out_size, use_bias |
| `relu` | ReLU 激活函数 | 无 |
| `sigmoid` | Sigmoid 激活函数 | 无 |

## 卷积算子 (Conv2dOperator)

### 参数

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `in_channels` | int | - | 输入通道数 |
| `out_channels` | int | - | 输出通道数 |
| `kernel_size` | int | - | 卷积核大小 |
| `stride` | int | 1 | 步幅 |
| `padding` | int | 0 | 填充 |

### 使用示例

```json
{
    "type": "conv2d",
    "name": "conv1",
    "params": {
        "in_channels": 3,
        "out_channels": 64,
        "kernel_size": 3,
        "stride": 1,
        "padding": 1
    }
}
```

### 实现

```cpp
class Conv2dOperator : public OperatorBase {
public:
    mylib::result<Tensor> forward(const Tensor& input, const OperatorConfig& config) override {
        // 实现卷积前向传播...
    }
    
    mylib::result<Tensor> backward(const Tensor& grad, const OperatorConfig& config) override {
        // 实现卷积反向传播...
    }
    
    std::string type() const override { return "conv2d"; }
    size_t param_count() const override { return 0; }  // 实际参数在 weights 中
};
```

## 全连接算子 (DenseOperator)

### 参数

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `in_size` | int | - | 输入大小 |
| `out_size` | int | - | 输出大小 |
| `use_bias` | bool | true | 是否使用偏置 |

### 使用示例

```json
{
    "type": "dense",
    "name": "fc1",
    "params": {
        "in_size": 512,
        "out_size": 10,
        "use_bias": true
    }
}
```

### 实现

```cpp
class DenseOperator : public OperatorBase {
public:
    mylib::result<Tensor> forward(const Tensor& input, const OperatorConfig& config) override {
        // 实现全连接前向传播...
    }
    
    mylib::result<Tensor> backward(const Tensor& grad, const OperatorConfig& config) override {
        // 实现全连接反向传播...
    }
    
    std::string type() const override { return "dense"; }
    size_t param_count() const override { return 0; }
};
```

## ReLU 激活函数 (ActivationOperator)

### 参数

无额外参数。

### 使用示例

```json
{
    "type": "relu",
    "name": "relu1"
}
```

### 实现

```cpp
class ActivationOperator : public OperatorBase {
public:
    enum class ActivationType {
        RELU,
        SIGMOID,
        TANH,
        LEAKY_RELU
    };
    
    ActivationOperator(ActivationType type);
    
    mylib::result<Tensor> forward(const Tensor& input, const OperatorConfig& config) override {
        // 实现激活函数前向传播...
    }
    
    mylib::result<Tensor> backward(const Tensor& grad, const OperatorConfig& config) override {
        // 实现激活函数反向传播...
    }
    
    std::string type() const override { return "activation"; }
    size_t param_count() const override { return 0; }
    
private:
    ActivationType activation_type_;
};
```

## Sigmoid 激活函数

### 参数

无额外参数。

### 使用示例

```json
{
    "type": "sigmoid",
    "name": "sigmoid1"
}
```

## 批归一化算子 (BatchNormOperator)

### 参数

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `num_features` | int | - | 特征数 |
| `epsilon` | float | 1e-5 | 数值稳定性 |
| `momentum` | float | 0.1 | 动量 |

### 使用示例

```json
{
    "type": "batch_norm",
    "name": "bn1",
    "params": {
        "num_features": 64
    }
}
```

## 最大池化算子 (MaxPoolOperator)

### 参数

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `pool_size` | int | - | 池化窗口大小 |
| `stride` | int | pool_size | 步幅 |
| `padding` | int | 0 | 填充 |

### 使用示例

```json
{
    "type": "max_pool",
    "name": "pool1",
    "params": {
        "pool_size": 2,
        "stride": 2
    }
}
```

## 平均池化算子 (AvgPoolOperator)

### 参数

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `pool_size` | int | - | 池化窗口大小 |
| `stride` | int | pool_size | 步幅 |
| `padding` | int | 0 | 填充 |

### 使用示例

```json
{
    "type": "avg_pool",
    "name": "pool1",
    "params": {
        "pool_size": 2,
        "stride": 2
    }
}
```

## 添加自定义算子

### 步骤

1. 实现 `OperatorBase` 接口
2. 创建静态注册器
3. 在 CMakeLists.txt 中添加源文件

### 示例

```cpp
// my_custom_operator.h
#pragma once

#include "AI/neural_network/core/operator.h"

namespace AI::neural_network::operators {

class MyCustomOperator : public OperatorBase {
public:
    mylib::result<Tensor> forward(const Tensor& input, const OperatorConfig& config) override;
    mylib::result<Tensor> backward(const Tensor& grad, const OperatorConfig& config) override;
    std::string type() const override { return "my_custom"; }
    size_t param_count() const override { return 0; }
    mylib::result<std::string> serialize() const override;
    mylib::result<void> deserialize(const std::string& data) override;
};

} // namespace AI::neural_network::operators
```

```cpp
// my_custom_operator.cpp
#include "my_custom_operator.h"
#include "AI/neural_network/registry/operator_registry.h"

namespace AI::neural_network::operators {

// ... 实现方法 ...

// 静态注册
struct MyCustomRegistrar {
    MyCustomRegistrar() {
        registry::OperatorRegistry::register_operator("my_custom",
            []() { return std::make_unique<MyCustomOperator>(); });
    }
};

static MyCustomRegistrar registrar;

} // namespace AI::neural_network::operators
```

## 算子组合示例

```json
{
    "name": "simple_cnn",
    "version": "1.0",
    "operators": [
        {
            "type": "conv2d",
            "name": "conv1",
            "params": {
                "in_channels": 3,
                "out_channels": 32,
                "kernel_size": 3,
                "padding": 1
            }
        },
        {
            "type": "batch_norm",
            "name": "bn1",
            "params": {
                "num_features": 32
            }
        },
        {
            "type": "relu",
            "name": "relu1"
        },
        {
            "type": "max_pool",
            "name": "pool1",
            "params": {
                "pool_size": 2
            }
        },
        {
            "type": "dense",
            "name": "fc1",
            "params": {
                "in_size": 32 * 16 * 16,
                "out_size": 10
            }
        }
    ],
    "connections": [
        {"from": "input", "to": "conv1"},
        {"from": "conv1", "to": "bn1"},
        {"from": "bn1", "to": "relu1"},
        {"from": "relu1", "to": "pool1"},
        {"from": "pool1", "to": "fc1"},
        {"from": "fc1", "to": "output"}
    ]
}
```
