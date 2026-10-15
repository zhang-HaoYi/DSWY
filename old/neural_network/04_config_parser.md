# 配置解析器

## 概述

配置解析器负责将 JSON 配置文件解析为 `NetworkConfig` 结构，支持网络结构、训练参数等配置。

## 接口定义

```cpp
namespace AI::neural_network {

class ConfigParser {
public:
    // 解析网络配置文件
    static mylib::result<NetworkConfig> parse_network(
        const std::string& config_path);
    
    // 解析 JSON 字符串
    static mylib::result<NetworkConfig> parse_json(
        const std::string& json_str);
    
    // 验证配置
    static mylib::result<void> validate(
        const NetworkConfig& config);
};

} // namespace AI::neural_network
```

## JSON 配置格式

### 完整示例

```json
{
    "name": "yolov8_detection",
    "version": "2.0",
    "operators": [
        {
            "type": "conv2d",
            "name": "backbone_conv1",
            "params": {
                "in_channels": 3,
                "out_channels": 64,
                "kernel_size": 3,
                "stride": 1,
                "padding": 1
            }
        },
        {
            "type": "batch_norm",
            "name": "backbone_bn1",
            "params": {
                "num_features": 64
            }
        },
        {
            "type": "relu",
            "name": "backbone_relu1"
        }
    ],
    "connections": [
        {"from": "input", "to": "backbone_conv1"},
        {"from": "backbone_conv1", "to": "backbone_bn1"},
        {"from": "backbone_bn1", "to": "backbone_relu1"},
        {"from": "backbone_relu1", "to": "output"}
    ],
    "loss": {
        "type": "ciou",
        "params": {
            "IoU_type": "ciou"
        }
    },
    "training": {
        "epochs": 100,
        "batch_size": 32,
        "learning_rate": 0.01,
        "optimizer": "sgd",
        "momentum": 0.9
    }
}
```

### 字段说明

| 字段 | 类型 | 必填 | 说明 |
|------|------|------|------|
| `name` | string | 是 | 网络名称 |
| `version` | string | 否 | 网络版本，默认 "1.0.0" |
| `operators` | array | 否 | 算子配置列表 |
| `connections` | array | 否 | 算子连接关系 |
| `loss` | object | 否 | 损失函数配置 |
| `training` | object | 否 | 训练参数配置 |

### 算子配置

| 字段 | 类型 | 必填 | 说明 |
|------|------|------|------|
| `type` | string | 是 | 算子类型（如 "conv2d"） |
| `name` | string | 否 | 算子名称 |
| `params` | object | 否 | 算子参数 |

### 连接配置

| 字段 | 类型 | 必填 | 说明 |
|------|------|------|------|
| `from` | string | 是 | 源节点名称 |
| `to` | string | 是 | 目标节点名称 |

### 损失函数配置

| 字段 | 类型 | 必填 | 说明 |
|------|------|------|------|
| `type` | string | 是 | 损失函数类型 |
| `params` | object | 否 | 损失函数参数 |

## 使用示例

### 从文件解析

```cpp
auto result = ConfigParser::parse_network("path/to/config.json");
if (result.ok()) {
    auto& config = result.value();
    std::cout << "网络名称: " << config.name << std::endl;
    std::cout << "算子数量: " << config.operators.size() << std::endl;
}
```

### 从字符串解析

```cpp
std::string json = R"({
    "name": "my_network",
    "operators": [...]
})";

auto result = ConfigParser::parse_json(json);
if (result.ok()) {
    // 使用配置...
}
```

### 验证配置

```cpp
auto parse_result = ConfigParser::parse_json(json);
if (parse_result.ok()) {
    auto validate_result = ConfigParser::validate(parse_result.value());
    if (validate_result.ok()) {
        // 配置有效
    } else {
        std::cerr << "配置验证失败: " << validate_result.message() << std::endl;
    }
}
```

## 验证规则

### 必填字段验证

- `name` 不能为空
- `operators` 中的每个算子必须有 `type` 字段

### 类型验证

- `name` 必须是字符串
- `version` 必须是字符串
- `operators` 必须是数组
- `params` 中的值必须是整数、浮点数、字符串或布尔值

## 错误处理

```cpp
auto result = ConfigParser::parse_json(json);
if (!result.ok()) {
    switch (result.error()) {
        case mylib::error_code::parse_error:
            std::cerr << "JSON 解析错误: " << result.message() << std::endl;
            break;
        case mylib::error_code::invalid_argument:
            std::cerr << "配置验证错误: " << result.message() << std::endl;
            break;
        default:
            std::cerr << "未知错误: " << result.message() << std::endl;
    }
}
```

## 扩展配置

### 添加自定义字段

可以通过扩展 `NetworkConfig` 结构添加自定义字段：

```cpp
struct NetworkConfig {
    // ... 现有字段 ...
    
    // 自定义字段
    std::string description;
    std::vector<std::string> tags;
};
```

### 解析自定义字段

在 `json_to_config` 函数中添加解析逻辑：

```cpp
static mylib::result<NetworkConfig> json_to_config(const nlohmann::json& j) {
    NetworkConfig config;
    
    // ... 现有解析逻辑 ...
    
    // 解析自定义字段
    if (j.contains("description") && j["description"].is_string()) {
        config.description = j["description"].get<std::string>();
    }
    
    return mylib::result<NetworkConfig>::success(std::move(config));
}
```
