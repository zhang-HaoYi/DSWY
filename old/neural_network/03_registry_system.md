# 注册表系统

## 概述

注册表系统基于 `runtime::TypeRegistry` 实现，提供算子和损失函数的动态注册和创建能力。

## 架构

```
┌─────────────────────────────────────────────────────────────┐
│                    注册表系统                                │
├─────────────────────────────────────────────────────────────┤
│  ┌─────────────────┐          ┌─────────────────┐          │
│  │OperatorRegistry │          │  LossRegistry   │          │
│  │  (算子注册表)    │          │ (损失函数注册表) │          │
│  └────────┬────────┘          └────────┬────────┘          │
│           │                            │                    │
│           ▼                            ▼                    │
│  ┌─────────────────┐          ┌─────────────────┐          │
│  │ runtime::       │          │ runtime::       │          │
│  │ TypeRegistry    │          │ TypeRegistry    │          │
│  └─────────────────┘          └─────────────────┘          │
└─────────────────────────────────────────────────────────────┘
```

## 算子注册表 (OperatorRegistry)

### 接口定义

```cpp
namespace AI::neural_network::registry {

class OperatorRegistry {
public:
    // 获取全局算子注册表
    static runtime::registry::TypeRegistry& get_registry();
    
    // 注册算子工厂
    static mylib::result<void> register_operator(
        const std::string& type,
        OperatorFactory factory);
    
    // 创建算子
    static mylib::result<std::unique_ptr<OperatorBase>> create(
        const std::string& type);
    
    // 获取所有已注册的算子类型
    static std::vector<std::string> registered_types();
    
    // 检查算子是否已注册
    static bool is_registered(const std::string& type);
};

} // namespace AI::neural_network::registry
```

### 使用示例

```cpp
// 注册算子
auto result = OperatorRegistry::register_operator("conv2d",
    []() { return std::make_unique<Conv2dOperator>(); });

// 创建算子
auto op = OperatorRegistry::create("conv2d");
if (op.ok()) {
    // 使用算子...
}

// 检查是否已注册
bool registered = OperatorRegistry::is_registered("conv2d");

// 获取所有已注册类型
auto types = OperatorRegistry::registered_types();
```

## 损失函数注册表 (LossRegistry)

### 接口定义

```cpp
class LossRegistry {
public:
    // 获取全局损失函数注册表
    static runtime::registry::TypeRegistry& get_registry();
    
    // 注册损失函数工厂
    static mylib::result<void> register_loss(
        const std::string& type,
        LossFactory factory);
    
    // 创建损失函数
    static mylib::result<std::unique_ptr<LossBase>> create(
        const std::string& type);
    
    // 获取所有已注册的损失函数类型
    static std::vector<std::string> registered_types();
    
    // 检查损失函数是否已注册
    static bool is_registered(const std::string& type);
};
```

## 静态注册机制

### 问题

在静态库中，如果算子通过静态对象注册，链接器可能会剥离未被引用的代码，导致算子无法注册。

### 解决方案

1. **测试中显式注册**：在测试代码中显式注册算子
2. **使用链接器选项**：使用 `/WHOLEARCHIVE` 链接整个库
3. **动态库**：使用动态库（DLL/SO）确保静态对象初始化

### 示例

```cpp
// 在算子实现文件中定义静态注册器
struct Conv2dRegistrar {
    Conv2dRegistrar() {
        OperatorRegistry::register_operator("conv2d",
            []() { return std::make_unique<Conv2dOperator>(); });
    }
};

static Conv2dRegistrar conv2d_registrar;

// 在测试中显式注册（避免链接器剥离）
TEST(Operators, Conv2dCreation) {
    // 显式注册
    Conv2dRegistrar::instance();  // 或直接调用注册函数
    
    auto result = OperatorRegistry::create("conv2d");
    EXPECT_TRUE(result.ok());
}
```

## 线程安全

所有注册表操作都是线程安全的，基于 `runtime::TypeRegistry` 的互斥锁保护。

## 内置注册表

### 内置算子

| 算子类型 | 说明 |
|----------|------|
| `conv2d` | 2D 卷积算子 |
| `dense` | 全连接算子 |
| `relu` | ReLU 激活函数 |
| `sigmoid` | Sigmoid 激活函数 |

### 内置损失函数

| 损失函数类型 | 说明 |
|--------------|------|
| `mse` | 均方误差 |
| `cross_entropy` | 交叉熵 |

## 扩展指南

### 添加新算子

1. 实现 `OperatorBase` 接口
2. 创建静态注册器
3. 在 CMakeLists.txt 中添加源文件

```cpp
// my_operator.h
class MyOperator : public OperatorBase {
public:
    mylib::result<Tensor> forward(const Tensor& input, const OperatorConfig& config) override;
    mylib::result<Tensor> backward(const Tensor& grad, const OperatorConfig& config) override;
    std::string type() const override { return "my_operator"; }
    size_t param_count() const override { return 0; }
    mylib::result<std::string> serialize() const override;
    mylib::result<void> deserialize(const std::string& data) override;
};

// my_operator.cpp
struct MyOperatorRegistrar {
    MyOperatorRegistrar() {
        OperatorRegistry::register_operator("my_operator",
            []() { return std::make_unique<MyOperator>(); });
    }
};
static MyOperatorRegistrar registrar;
```

### 添加新损失函数

1. 实现 `LossBase` 接口
2. 创建静态注册器
3. 在 CMakeLists.txt 中添加源文件

```cpp
// my_loss.h
class MyLoss : public LossBase {
public:
    mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;
    mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;
    std::string type() const override { return "my_loss"; }
    mylib::result<std::string> serialize_config() const override;
};

// my_loss.cpp
struct MyLossRegistrar {
    MyLossRegistrar() {
        LossRegistry::register_loss("my_loss",
            []() { return std::make_unique<MyLoss>(); });
    }
};
static MyLossRegistrar registrar;
```
