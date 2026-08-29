# 模块化神经网络架构设计

## [S1] 问题

当前AI网络模块存在以下问题：
1. **结构模糊**：`ai_network`命名不够清晰，职责不明确
2. **耦合度高**：算子、网络、损失函数之间耦合紧密，难以独立修改
3. **配置不灵活**：网络结构硬编码，难以通过配置文件定义
4. **版本管理困难**：新旧版本模型兼容性处理复杂
5. **扩展性差**：添加新算子或损失函数需要修改核心代码

## [S2] 目标

1. 创建新的`neural_network`模块，替代原有的`ai_network`
2. 实现完全模块化、可插拔的架构
3. 支持配置驱动的网络构建
4. 实现可配置的损失函数系统
5. 支持版本路由，兼容旧版模型
6. 保持与runtime库的集成能力

## [S3] 整体架构

### [S3.1] 新模块定位
- 在`ai/`模块下创建`neural_network/`子模块
- 旧模块保持不变，新旧模块并存，互不影响
- 新模块采用完全模块化、可插拔的架构设计

### [S3.2] 核心组件
1. **算子层（Operators）**：卷积、全连接、激活函数、池化等基础算子
2. **网络层（Layers）**：由算子组合而成的高级网络结构
3. **损失函数（Loss）**：可配置的损失函数模块
4. **优化器（Optimizer）**：可配置的优化器模块
5. **配置管理（Config）**：负责解析配置文件并组装网络
6. **版本路由（Version Router）**：根据模型文件版本号路由到正确的实现
7. **运行时（Runtime）**：DAG调度器和执行引擎

## [S4] 算子接口设计

### [S4.1] 算子基类
```cpp
namespace neural_network::operators {

class OperatorBase {
public:
    virtual ~OperatorBase() = default;
    
    virtual Tensor forward(const Tensor& input, const OperatorConfig& config) = 0;
    virtual Tensor backward(const Tensor& grad, const OperatorConfig& config) = 0;
    virtual std::string type() const = 0;
    virtual size_t param_count() const = 0;
    virtual std::string serialize() const = 0;
    virtual void deserialize(const std::string& data) = 0;
};

struct OperatorConfig {
    std::string type;
    std::map<std::string, std::any> params;
    std::string name;
};

class OperatorFactory {
public:
    virtual std::unique_ptr<OperatorBase> create(const OperatorConfig& config) = 0;
};

}
```

### [S4.2] 具体算子实现
- `Conv2dOperator`：卷积算子
- `DenseOperator`：全连接算子
- `ReLUOperator`、`SigmoidOperator`等：激活函数算子
- `MaxPoolOperator`、`AvgPoolOperator`：池化算子
- `BatchNormOperator`：批归一化算子

## [S5] 配置驱动的网络构建

### [S5.1] 网络配置文件格式（JSON示例）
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
    }
  ],
  "connections": [
    {"from": "input", "to": "backbone_conv1"},
    {"from": "backbone_conv1", "to": "output"}
  ]
}
```

### [S5.2] 网络构建器
```cpp
namespace neural_network::builder {

class NetworkBuilder {
public:
    static std::unique_ptr<Network> from_config(const std::string& config_path);
    static std::unique_ptr<Network> from_json(const std::string& json_str);
    static bool validate_config(const std::string& config_path);
};

}
```

## [S6] Loss类设计

### [S6.1] 损失函数基类
```cpp
namespace neural_network::loss {

class LossBase {
public:
    virtual ~LossBase() = default;
    
    virtual float compute(const Tensor& pred, const Tensor& target) = 0;
    virtual Tensor gradient(const Tensor& pred, const Tensor& target) = 0;
    virtual std::string type() const = 0;
    virtual std::string serialize_config() const = 0;
};

struct LossConfig {
    std::string type;
    std::map<std::string, std::any> params;
};

}
```

### [S6.2] 具体损失函数实现
- `MSELoss`：均方误差
- `CrossEntropyLoss`：交叉熵
- `BinaryCrossEntropyLoss`：二元交叉熵
- `CIOULoss`：CIoU损失（用于YOLOv8）
- `FocalLoss`：Focal损失
- `HuberLoss`：Huber损失

## [S7] 版本路由机制

### [S7.1] 版本路由器
```cpp
namespace neural_network::versioning {

struct ModelVersion {
    int major;
    int minor;
    int patch;
};

class VersionRouter {
public:
    using HandlerFactory = std::function<std::unique_ptr<ModelHandler>(const ModelVersion&)>;
    void register_handler(const ModelVersion& version, HandlerFactory factory);
    std::unique_ptr<ModelHandler> get_handler(const ModelVersion& version);
    static ModelVersion parse_version(const std::string& model_path);
};

class ModelHandler {
public:
    virtual ~ModelHandler() = default;
    virtual std::unique_ptr<Network> load(const std::string& model_path) = 0;
    virtual void save(const Network& network, const std::string& model_path) = 0;
    virtual std::unique_ptr<ModelHandler> convert_to(const ModelVersion& target_version) = 0;
};

}
```

### [S7.2] 版本路由流程
1. 加载模型文件时，先解析版本号
2. 根据版本号从路由器获取对应的处理器
3. 如果版本不匹配，调用转换器进行转换
4. 使用处理器加载/保存模型

## [S8] 运行时并发模型

### [S8.1] 核心设计原则
1. **CPU模式**：DAG位图并发，支持inter-op和intra-op两层并行
2. **GPU模式**：串行执行（内部DAG CPU回退），GPU算子顺序执行
3. **动态负载均衡**：通过位图管理器监控pending任务数，动态调整并行度

### [S8.2] 调度器架构
```cpp
namespace neural_network::runtime {

enum class ExecutionMode {
    CPU_DAG,
    GPU_SERIAL,
    AUTO
};

class RuntimeScheduler {
public:
    void init(ExecutionMode mode, size_t core_threads = 0);
    void build_dag(const Network& network);
    void forward(Network& network, const Tensor& input);
    void backward(Network& network, const Tensor& grad);
    void wait();
};

}
```

### [S8.3] DAG节点设计
```cpp
namespace neural_network::runtime {

class DAGNode {
public:
    std::function<void(int)> prepare_fn;
    std::function<void(int, int)> subtask_fn;
    int num_subtasks;
    int weight;
    std::vector<int> dependencies;
};

}
```

## [S9] 与runtime库的集成

### [S9.1] 注册表机制集成

基于runtime库的`TypeRegistry`实现算子和损失函数的注册机制：

```cpp
namespace neural_network::registry {

// 算子注册表（基于runtime::registry::TypeRegistry）
class OperatorRegistry {
public:
    // 获取全局算子注册表
    static runtime::registry::TypeRegistry& get_registry();
    
    // 注册算子工厂
    static mylib::result<void> register_operator(const std::string& type,
                                                std::function<std::unique_ptr<operators::OperatorBase>()> factory);
    
    // 创建算子
    static mylib::result<std::unique_ptr<operators::OperatorBase>> create(const std::string& type);
    
    // 获取所有已注册的算子类型
    static std::vector<std::string> registered_types();
};

// 损失函数注册表（基于runtime::registry::TypeRegistry）
class LossRegistry {
public:
    // 获取全局损失函数注册表
    static runtime::registry::TypeRegistry& get_registry();
    
    // 注册损失函数工厂
    static mylib::result<void> register_loss(const std::string& type,
                                            std::function<std::unique_ptr<loss::LossBase>()> factory);
    
    // 创建损失函数
    static mylib::result<std::unique_ptr<loss::LossBase>> create(const std::string& type);
    
    // 获取所有已注册的损失函数类型
    static std::vector<std::string> registered_types();
};

// 优化器注册表（基于runtime::registry::TypeRegistry）
class OptimizerRegistry {
public:
    static runtime::registry::TypeRegistry& get_registry();
    static mylib::result<void> register_optimizer(const std::string& type,
                                                 std::function<std::unique_ptr<optimizer::OptimizerBase>()> factory);
    static mylib::result<std::unique_ptr<optimizer::OptimizerBase>> create(const std::string& type);
    static std::vector<std::string> registered_types();
};

}
```

### [S9.2] runtime库集成优势
1. **线程安全**：runtime库的`TypeRegistry`已实现线程安全
2. **类型擦除**：支持存储任意类型的工厂函数
3. **错误处理**：使用`mylib::result<T>`统一错误处理
4. **全局/线程局部**：支持全局和线程局部注册表

### [S9.3] 集成策略
1. 直接使用`runtime::registry::TypeRegistry`作为底层实现
2. 提供类型安全的包装接口（OperatorRegistry、LossRegistry等）
3. 在模块初始化时自动注册所有内置算子和损失函数
4. 支持插件式扩展（通过外部注册新算子）

## [S10] 实现计划

### [S10.1] 第一阶段：接口定义
1. 定义算子接口（OperatorBase、OperatorConfig、OperatorFactory）
2. 定义损失函数接口（LossBase、LossConfig）
3. 定义网络接口（Network、NetworkBuilder）
4. 定义版本路由接口（VersionRouter、ModelHandler）
5. 定义运行时接口（RuntimeScheduler、DAGNode）

### [S10.2] 第二阶段：基础实现
1. 实现基础算子（Conv2d、Dense、ReLU等）
2. 实现基础损失函数（MSE、CrossEntropy等）
3. 实现配置解析器（ConfigParser）
4. 实现网络构建器（NetworkBuilder）

### [S10.3] 第三阶段：高级功能
1. 实现版本路由器（VersionRouter）
2. 实现运行时调度器（RuntimeScheduler）
3. 集成位图管理器（BitmapManager）
4. 实现动态负载均衡

### [S10.4] 第四阶段：集成测试
1. 单元测试各个组件
2. 集成测试完整流程
3. 性能测试和优化
4. 文档编写

## [S11] 验证标准

1. **功能完整性**：所有接口和核心功能实现
2. **配置驱动**：网络结构完全由配置文件定义
3. **版本兼容**：支持旧版模型的转换和加载
4. **性能要求**：DAG并发性能不低于当前实现
5. **代码质量**：通过代码审查和静态分析
6. **测试覆盖**：核心功能测试覆盖率 > 80%

## [S12] 风险和缓解

### [S12.1] 技术风险
1. **runtime库依赖**：注册表机制尚未完成
   - 缓解：先定义接口，未来集成
2. **DAG调度器复杂性**：位图管理器实现复杂
   - 缓解：复用当前实现，保持核心逻辑
3. **性能回归**：新架构可能影响性能
   - 缓解：性能测试和优化

### [S12.2] 项目风险
1. **范围蔓延**：需求不断扩展
   - 缓解：严格遵循设计文档，控制范围
2. **时间延误**：实现时间超出预期
   - 缓解：分阶段实现，优先核心功能
3. **集成困难**：与现有代码集成困难
   - 缓解：保持接口稳定，渐进式迁移
