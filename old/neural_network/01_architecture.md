# 架构设计与核心概念

## 设计目标

`neural_network` 模块的设计目标是提供一个模块化、可插拔的神经网络架构，解决旧 `ai_network` 模块的以下问题：

1. **结构模糊**：旧模块命名不够清晰，职责不明确
2. **耦合度高**：算子、网络、损失函数之间耦合紧密
3. **配置不灵活**：网络结构硬编码，难以通过配置文件定义
4. **扩展性差**：添加新算子或损失函数需要修改核心代码

## 架构概览

```
┌─────────────────────────────────────────────────────────────┐
│                    应用层 (Application)                      │
├─────────────────────────────────────────────────────────────┤
│                   构建器 (Builder)                           │
│  ┌─────────────────┐  ┌─────────────────┐                  │
│  │ NetworkBuilder  │  │ ConfigParser    │                  │
│  └─────────────────┘  └─────────────────┘                  │
├─────────────────────────────────────────────────────────────┤
│                   核心层 (Core)                              │
│  ┌─────────────────┐  ┌─────────────────┐  ┌─────────────┐ │
│  │ Network         │  │ OperatorBase    │  │ LossBase    │ │
│  └─────────────────┘  └─────────────────┘  └─────────────┘ │
├─────────────────────────────────────────────────────────────┤
│                   注册表 (Registry)                          │
│  ┌─────────────────┐  ┌─────────────────┐                  │
│  │ OperatorRegistry│  │ LossRegistry    │                  │
│  └─────────────────┘  └─────────────────┘                  │
├─────────────────────────────────────────────────────────────┤
│                   运行时 (Runtime)                           │
│  ┌─────────────────┐  ┌─────────────────┐  ┌─────────────┐ │
│  │ RuntimeScheduler│  │ DAGNode         │  │ BitmapMgr   │ │
│  └─────────────────┘  └─────────────────┘  └─────────────┘ │
├─────────────────────────────────────────────────────────────┤
│                   版本管理 (Versioning)                      │
│  ┌─────────────────┐  ┌─────────────────┐  ┌─────────────┐ │
│  │ VersionRouter   │  │ ModelHandler    │  │ V1/V2Handler│ │
│  └─────────────────┘  └─────────────────┘  └─────────────┘ │
└─────────────────────────────────────────────────────────────┘
```

## 核心概念

### 1. 算子 (Operator)

算子是网络的基本计算单元，每个算子实现一个特定的数学运算（如卷积、激活函数等）。

```cpp
class OperatorBase {
public:
    virtual ~OperatorBase() = default;
    
    // 前向传播
    virtual mylib::result<Tensor> forward(const Tensor& input, const OperatorConfig& config) = 0;
    
    // 反向传播
    virtual mylib::result<Tensor> backward(const Tensor& grad, const OperatorConfig& config) = 0;
    
    // 获取算子类型
    virtual std::string type() const = 0;
};
```

### 2. 网络 (Network)

网络是由多个算子组成的计算图，定义了数据从输入到输出的流动路径。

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
};
```

### 3. 配置 (Configuration)

网络结构通过 JSON 配置文件定义，支持算子类型、参数、连接关系等。

```json
{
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
    ],
    "connections": [
        {"from": "input", "to": "conv1"},
        {"from": "conv1", "to": "output"}
    ]
}
```

### 4. 注册表 (Registry)

基于 `runtime::TypeRegistry` 实现的算子和损失函数注册机制，支持动态加载和插件扩展。

```cpp
// 注册算子
OperatorRegistry::register_operator("conv2d", 
    []() { return std::make_unique<Conv2dOperator>(); });

// 创建算子
auto op = OperatorRegistry::create("conv2d");
```

## 数据流

```
┌─────────────┐    ┌─────────────┐    ┌─────────────┐
│  JSON 配置  │───▶│ ConfigParser│───▶│NetworkConfig│
└─────────────┘    └─────────────┘    └─────────────┘
                                              │
                                              ▼
┌─────────────┐    ┌─────────────┐    ┌─────────────┐
│  Network    │◀───│NetworkBuilder│◀───│             │
└─────────────┘    └─────────────┘    └─────────────┘
       │
       ▼
┌─────────────┐    ┌─────────────┐
│  Forward    │───▶│   Output    │
│  Backward   │◀───│   Gradient  │
└─────────────┘    └─────────────┘
```

## 与旧模块的关系

| 特性 | ai_network (旧) | neural_network (新) |
|------|-----------------|---------------------|
| 配置方式 | 硬编码 | JSON 配置文件 |
| 算子注册 | 编译时绑定 | 运行时注册 |
| 扩展性 | 需修改核心代码 | 插件式扩展 |
| 版本管理 | 无 | 版本路由器 |
| 错误处理 | 异常 | `mylib::result<T>` |

## 未来规划

1. **YAML 配置支持**：集成现有的 `yaml_parser.h`
2. **GPU 算子迁移**：从 `ai_network_gpu` 迁移 GPU 加速算子
3. **更多内置算子**：添加 BatchNorm、MaxPool、AvgPool 等
4. **更多损失函数**：添加 CIOULoss、FocalLoss 等
5. **性能优化**：DAG 并发执行、内存池优化
