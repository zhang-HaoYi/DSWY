# 网络构建器

## 概述

网络构建器负责根据配置构建神经网络实例，支持从 JSON 配置文件或字符串构建。

## 接口定义

```cpp
namespace AI::neural_network::builder {

class NetworkBuilder {
public:
    // 从配置文件构建网络
    static mylib::result<std::unique_ptr<Network>> from_config(
        const std::string& config_path);
    
    // 从 JSON 字符串构建网络
    static mylib::result<std::unique_ptr<Network>> from_json(
        const std::string& json_str);
    
    // 验证配置文件
    static mylib::result<void> validate_config(
        const std::string& config_path);
};

} // namespace AI::neural_network::builder
```

## 使用示例

### 从配置文件构建

```cpp
auto result = NetworkBuilder::from_config("path/to/yolov8.json");
if (result.ok()) {
    auto& network = result.value();
    std::cout << "网络名称: " << network->name() << std::endl;
    std::cout << "算子数量: " << network->operator_count() << std::endl;
    
    // 使用网络...
}
```

### 从 JSON 字符串构建

```cpp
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
        }
    ]
})";

auto result = NetworkBuilder::from_json(json);
if (result.ok()) {
    auto& network = result.value();
    // 使用网络...
}
```

## 构建流程

```
┌─────────────────┐
│  JSON 配置      │
└────────┬────────┘
         │
         ▼
┌─────────────────┐
│  ConfigParser   │  解析 JSON
└────────┬────────┘
         │
         ▼
┌─────────────────┐
│  NetworkConfig  │  验证配置
└────────┬────────┘
         │
         ▼
┌─────────────────┐
│  BasicNetwork   │  创建网络实例
└────────┬────────┘
         │
         ▼
┌─────────────────┐
│  添加算子       │  根据配置添加算子
└────────┬────────┘
         │
         ▼
┌─────────────────┐
│  设置损失函数   │  配置损失函数
└────────┬────────┘
         │
         ▼
┌─────────────────┐
│  Network        │  返回网络实例
└─────────────────┘
```

## 实现细节

### BasicNetwork

`BasicNetwork` 是 `Network` 接口的基础实现：

```cpp
class BasicNetwork : public Network {
public:
    BasicNetwork(std::string name, std::string version);
    
    mylib::result<void> add_operator(const OperatorConfig& config) override;
    mylib::result<void> set_loss(const LossConfig& config) override;
    size_t operator_count() const override;
    std::string name() const override;
    std::string version() const override;
    mylib::result<std::string> serialize() const override;
    mylib::result<void> deserialize(const std::string& data) override;
    
private:
    std::string name_;
    std::string version_;
    std::vector<OperatorConfig> operators_;
    LossConfig loss_;
};
```

### 算子添加

```cpp
mylib::result<void> BasicNetwork::add_operator(const OperatorConfig& config) {
    // 验证算子类型已注册
    if (!OperatorRegistry::is_registered(config.type)) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "算子类型未注册: " + config.type);
    }
    
    operators_.push_back(config);
    return mylib::result<void>::success();
}
```

## 错误处理

### 构建错误

```cpp
auto result = NetworkBuilder::from_json(json);
if (!result.ok()) {
    switch (result.error()) {
        case mylib::error_code::parse_error:
            // JSON 解析错误
            break;
        case mylib::error_code::invalid_argument:
            // 配置验证错误
            break;
        case mylib::error_code::not_found:
            // 算子类型未注册
            break;
        default:
            // 其他错误
            break;
    }
}
```

## 序列化

网络支持序列化为 JSON 格式：

```cpp
auto& network = result.value();
auto serialize_result = network->serialize();
if (serialize_result.ok()) {
    std::string json = serialize_result.value();
    // 保存到文件...
}
```

## 最佳实践

1. **配置验证**：在构建前验证配置的有效性
2. **错误处理**：检查每个步骤的返回值
3. **算子注册**：确保所有使用的算子已注册
4. **版本管理**：使用版本字段管理网络配置
5. **序列化**：保存网络配置以便后续加载

## 扩展

### 添加自定义网络实现

继承 `Network` 接口实现自定义网络：

```cpp
class MyCustomNetwork : public Network {
public:
    // 实现所有接口方法...
};

class MyNetworkBuilder {
public:
    static mylib::result<std::unique_ptr<Network>> build(const NetworkConfig& config) {
        auto network = std::make_unique<MyCustomNetwork>();
        // 根据配置构建网络...
        return mylib::result<std::unique_ptr<Network>>::success(std::move(network));
    }
};
```
