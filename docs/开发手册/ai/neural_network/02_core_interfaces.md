# 核心接口详解

## 概述

核心接口定义了神经网络模块的基础抽象，包括算子、损失函数、网络和配置等。

## 算子接口 (OperatorBase)

### 接口定义

```cpp
namespace AI::neural_network {

class OperatorBase {
public:
    virtual ~OperatorBase() = default;
    
    // 前向传播
    virtual mylib::result<Tensor> forward(const Tensor& input, const OperatorConfig& config) = 0;
    
    // 反向传播
    virtual mylib::result<Tensor> backward(const Tensor& grad, const OperatorConfig& config) = 0;
    
    // 获取算子类型
    virtual std::string type() const = 0;
    
    // 获取参数数量
    virtual size_t param_count() const = 0;
    
    // 序列化/反序列化
    virtual mylib::result<std::string> serialize() const = 0;
    virtual mylib::result<void> deserialize(const std::string& data) = 0;
};

} // namespace AI::neural_network
```

### 算子配置

```cpp
struct OperatorConfig {
    std::string type;                           // 算子类型（如 "conv2d"）
    std::map<std::string, std::any> params;     // 算子参数
    std::string name;                           // 算子名称（可选）
};
```

### 使用示例

```cpp
// 创建算子配置
OperatorConfig config;
config.type = "conv2d";
config.name = "conv1";
config.params["in_channels"] = 3;
config.params["out_channels"] = 64;
config.params["kernel_size"] = 3;

// 创建算子
auto op = OperatorRegistry::create("conv2d");

// 前向传播
Tensor input = ...;
auto output = op->forward(input, config);
```

## 损失函数接口 (LossBase)

### 接口定义

```cpp
class LossBase {
public:
    virtual ~LossBase() = default;
    
    // 计算损失
    virtual mylib::result<float> compute(const Tensor& pred, const Tensor& target) = 0;
    
    // 计算梯度
    virtual mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) = 0;
    
    // 获取损失函数类型
    virtual std::string type() const = 0;
    
    // 序列化配置
    virtual mylib::result<std::string> serialize_config() const = 0;
    
    // 格式化最近一次损失值
    virtual std::string format_loss() const = 0;
    
    // 配置参数（可选 override：子类从 params 读取权重、num_classes 等）
    virtual mylib::result<void> setup(const std::map<std::string, std::any>& params) {
        return mylib::result<void>::success();
    }
};
```

### 损失函数配置

```cpp
struct LossConfig {
    std::string type;                           // 损失函数类型（如 "mse"）
    std::map<std::string, std::any> params;     // 损失函数参数
};
```

## 网络接口 (Network)

### 接口定义

```cpp
class Network {
public:
    virtual ~Network() = default;
    
    // 添加算子
    virtual mylib::result<void> add_operator(const OperatorConfig& config) = 0;
    
    // 设置损失函数
    virtual mylib::result<void> set_loss(const LossConfig& config) = 0;
    
    // 获取算子数量
    virtual size_t operator_count() const = 0;
    
    // 获取网络名称
    virtual std::string name() const = 0;
    
    // 获取网络版本
    virtual std::string version() const = 0;
    
    // 序列化网络配置
    virtual mylib::result<std::string> serialize() const = 0;
    
    // 反序列化网络配置
    virtual mylib::result<void> deserialize(const std::string& data) = 0;
};
```

## 配置结构 (NetworkConfig)

### 结构定义

```cpp
struct Connection {
    std::string from;   // 源节点名称
    std::string to;     // 目标节点名称
};

struct NetworkConfig {
    std::string name;                           // 网络名称
    std::string version;                        // 网络版本
    std::vector<OperatorConfig> operators;      // 算子配置列表
    std::vector<Connection> connections;        // 连接配置
    LossConfig loss;                            // 损失函数配置
    std::map<std::string, std::any> training;   // 训练配置
};
```

## 张量 (Tensor)

### 类定义

```cpp
class Tensor {
public:
    Tensor() = default;
    Tensor(const std::vector<size_t>& shape);
    Tensor(const std::vector<size_t>& shape, const std::vector<float>& data);
    
    // 形状查询
    size_t ndim() const;
    size_t dim(size_t index) const;
    size_t size() const;
    const std::vector<size_t>& shape() const;
    
    // 数据访问
    float* data();
    const float* data() const;
    
    // 索引访问
    float& operator[](const std::vector<size_t>& indices);
    const float& operator[](const std::vector<size_t>& indices) const;
    
    // 基本操作
    void fill(float value);
    void zero();
};
```

## 错误处理

所有接口使用 `mylib::result<T>` 进行错误处理，避免异常。

```cpp
// 成功示例
auto result = OperatorRegistry::create("conv2d");
if (result.ok()) {
    auto op = result.value();
    // 使用算子...
}

// 错误示例
auto result = OperatorRegistry::create("unknown");
if (!result.ok()) {
    // result.error() 返回错误码
    // result.message() 返回错误信息
    std::cerr << "创建算子失败: " << result.message() << std::endl;
}
```

## 工厂函数

### 算子工厂

```cpp
using OperatorFactory = std::function<std::unique_ptr<OperatorBase>()>;
```

### 损失函数工厂

```cpp
using LossFactory = std::function<std::unique_ptr<LossBase>()>;
```

## 最佳实践

1. **实现接口**：继承 `OperatorBase` 或 `LossBase` 实现自定义算子/损失函数
2. **静态注册**：使用静态注册器在模块加载时自动注册
3. **配置驱动**：通过 `OperatorConfig` 传递参数，避免硬编码
4. **错误处理**：使用 `mylib::result<T>` 返回错误，不要抛出异常
5. **线程安全**：确保算子实现是线程安全的（或明确文档说明）
