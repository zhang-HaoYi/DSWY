# 版本管理

## 概述

版本管理模块负责处理不同版本的模型文件，支持版本路由和模型转换。

## 架构

```
┌─────────────────────────────────────────────────────────────┐
│                    版本管理                                  │
├─────────────────────────────────────────────────────────────┤
│  ┌─────────────────┐                                        │
│  │ VersionRouter   │  版本路由器                            │
│  └────────┬────────┘                                        │
│           │                                                 │
│           ▼                                                 │
│  ┌─────────────────┐    ┌─────────────────┐                │
│  │ V1Handler       │    │ V2Handler       │                │
│  │ (旧版本处理器)   │    │ (新版本处理器)   │                │
│  └─────────────────┘    └─────────────────┘                │
└─────────────────────────────────────────────────────────────┘
```

## 版本路由器 (VersionRouter)

### 接口定义

```cpp
namespace AI::neural_network::versioning {

struct ModelVersion {
    int major;
    int minor;
    int patch;
    
    bool operator<(const ModelVersion& other) const;
    bool operator==(const ModelVersion& other) const;
};

class VersionRouter {
public:
    using HandlerFactory = std::function<std::unique_ptr<ModelHandler>(const ModelVersion&)>;
    
    // 注册版本处理器
    void register_handler(const ModelVersion& version, HandlerFactory factory);
    
    // 获取版本处理器
    mylib::result<std::unique_ptr<ModelHandler>> get_handler(
        const ModelVersion& version);
    
    // 从模型文件解析版本
    static mylib::result<ModelVersion> parse_version(
        const std::string& model_path);
};

} // namespace AI::neural_network::versioning
```

### 使用示例

```cpp
// 创建版本路由器
VersionRouter router;

// 注册处理器
router.register_handler({1, 0, 0}, [](const ModelVersion& v) {
    return std::make_unique<V1Handler>(v);
});

router.register_handler({2, 0, 0}, [](const ModelVersion& v) {
    return std::make_unique<V2Handler>(v);
});

// 解析模型版本
auto version_result = VersionRouter::parse_version("model.json");
if (version_result.ok()) {
    auto version = version_result.value();
    
    // 获取处理器
    auto handler_result = router.get_handler(version);
    if (handler_result.ok()) {
        auto& handler = handler_result.value();
        
        // 加载模型
        auto network = handler->load("model.json");
    }
}
```

## 模型处理器 (ModelHandler)

### 接口定义

```cpp
class ModelHandler {
public:
    virtual ~ModelHandler() = default;
    
    // 加载模型
    virtual mylib::result<std::unique_ptr<Network>> load(
        const std::string& model_path) = 0;
    
    // 保存模型
    virtual mylib::result<void> save(
        const Network& network,
        const std::string& model_path) = 0;
    
    // 转换模型版本
    virtual mylib::result<std::unique_ptr<ModelHandler>> convert_to(
        const ModelVersion& target_version) = 0;
};

} // namespace AI::neural_network::versioning
```

## V1 处理器 (V1Handler)

处理旧版本模型格式。

```cpp
class V1Handler : public ModelHandler {
public:
    V1Handler(const ModelVersion& version);
    
    mylib::result<std::unique_ptr<Network>> load(
        const std::string& model_path) override;
    
    mylib::result<void> save(
        const Network& network,
        const std::string& model_path) override;
    
    mylib::result<std::unique_ptr<ModelHandler>> convert_to(
        const ModelVersion& target_version) override;
    
private:
    ModelVersion version_;
};
```

## V2 处理器 (V2Handler)

处理新版本模型格式（JSON 配置）。

```cpp
class V2Handler : public ModelHandler {
public:
    V2Handler(const ModelVersion& version);
    
    mylib::result<std::unique_ptr<Network>> load(
        const std::string& model_path) override;
    
    mylib::result<void> save(
        const Network& network,
        const std::string& model_path) override;
    
    mylib::result<std::unique_ptr<ModelHandler>> convert_to(
        const ModelVersion& target_version) override;
    
private:
    ModelVersion version_;
};
```

## 版本解析

### 模型文件格式

```json
{
    "metadata": {
        "version": "2.0.0",
        "framework": "neural_network"
    },
    "network": {
        "name": "yolov8",
        "operators": [...]
    }
}
```

### 版本字符串格式

- 完整版本：`"2.0.0"` (major.minor.patch)
- 两部分版本：`"2.0"` (major.minor)
- 单部分版本：`"2"` (major)

## 版本转换

### 转换流程

```
┌─────────────────┐    ┌─────────────────┐    ┌─────────────────┐
│  V1 模型文件    │───▶│  V1Handler      │───▶│  Network        │
└─────────────────┘    │  load()         │    └─────────────────┘
                       └─────────────────┘
                               │
                               ▼
                       ┌─────────────────┐    ┌─────────────────┐
                       │  convert_to()   │───▶│  V2Handler      │
                       └─────────────────┘    └────────┬────────┘
                                                       │
                                                       ▼
                                               ┌─────────────────┐
                                               │  V2 模型文件    │
                                               └─────────────────┘
```

### 转换示例

```cpp
// 从 V1 转换到 V2
auto v1_handler = std::make_unique<V1Handler>(ModelVersion{1, 0, 0});
auto v2_handler_result = v1_handler->convert_to(ModelVersion{2, 0, 0});

if (v2_handler_result.ok()) {
    auto& v2_handler = v2_handler_result.value();
    
    // 保存为 V2 格式
    v2_handler->save(network, "model_v2.json");
}
```

## 扩展版本支持

### 添加新版本处理器

1. 继承 `ModelHandler` 接口
2. 实现加载、保存、转换方法
3. 在版本路由器中注册

```cpp
class V3Handler : public ModelHandler {
public:
    V3Handler(const ModelVersion& version);
    
    mylib::result<std::unique_ptr<Network>> load(
        const std::string& model_path) override;
    
    mylib::result<void> save(
        const Network& network,
        const std::string& model_path) override;
    
    mylib::result<std::unique_ptr<ModelHandler>> convert_to(
        const ModelVersion& target_version) override;
    
private:
    ModelVersion version_;
};

// 注册
router.register_handler({3, 0, 0}, [](const ModelVersion& v) {
    return std::make_unique<V3Handler>(v);
});
```

## 错误处理

```cpp
auto version_result = VersionRouter::parse_version("model.json");
if (!version_result.ok()) {
    switch (version_result.error()) {
        case mylib::error_code::io_error:
            // 文件不存在或无法读取
            break;
        case mylib::error_code::parse_error:
            // JSON 解析错误
            break;
        default:
            // 其他错误
            break;
    }
}

auto handler_result = router.get_handler(version);
if (!handler_result.ok()) {
    if (handler_result.error() == mylib::error_code::not_found) {
        // 未找到对应版本的处理器
    }
}
```
