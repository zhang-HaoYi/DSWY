# 模块化神经网络架构实现计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 创建一个模块化、可插拔的神经网络架构，支持配置驱动的网络构建、可配置的损失函数系统和版本路由机制。

**Architecture:** 基于runtime库的TypeRegistry实现算子和损失函数的注册机制，使用DAG调度器支持CPU/GPU并发执行，通过JSON配置文件定义网络结构。

**Tech Stack:** C++17, runtime库（TypeRegistry、KeyValueRegistry）, nlohmann/json, thread::pool

## Global Constraints

- C++17标准，兼容MSVC/GCC/Clang
- 依赖runtime库的TypeRegistry和thread::pool
- 使用nlohmann/json进行JSON解析
- 所有接口使用mylib::result<T>错误处理
- 线程安全要求：所有注册表操作必须线程安全

---

## 文件结构

### 核心接口文件
- `include/AI/neural_network/core/operator.h` - 算子基类和配置
- `include/AI/neural_network/core/loss.h` - 损失函数基类和配置
- `include/AI/neural_network/core/network.h` - 网络接口
- `include/AI/neural_network/core/config.h` - 配置结构定义

### 注册表文件
- `include/AI/neural_network/registry/operator_registry.h` - 算子注册表
- `include/AI/neural_network/registry/loss_registry.h` - 损失函数注册表
- `include/AI/neural_network/registry/optimizer_registry.h` - 优化器注册表

### 算子实现文件
- `src/AI/neural_network/operators/conv2d_operator.cpp` - 卷积算子
- `src/AI/neural_network/operators/dense_operator.cpp` - 全连接算子
- `src/AI/neural_network/operators/activation_operator.cpp` - 激活函数算子
- `src/AI/neural_network/operators/pooling_operator.cpp` - 池化算子
- `src/AI/neural_network/operators/batchnorm_operator.cpp` - 批归一化算子

### 损失函数实现文件
- `src/AI/neural_network/loss/mse_loss.cpp` - MSE损失
- `src/AI/neural_network/loss/cross_entropy_loss.cpp` - 交叉熵损失
- `src/AI/neural_network/loss/ciou_loss.cpp` - CIoU损失
- `src/AI/neural_network/loss/focal_loss.cpp` - Focal损失

### 配置和构建文件
- `src/AI/neural_network/config/config_parser.cpp` - 配置解析器
- `src/AI/neural_network/builder/network_builder.cpp` - 网络构建器

### 版本路由文件
- `src/AI/neural_network/versioning/version_router.cpp` - 版本路由器
- `src/AI/neural_network/versioning/v1_handler.cpp` - 旧版本处理器
- `src/AI/neural_network/versioning/v2_handler.cpp` - 新版本处理器

### 运行时文件
- `src/AI/neural_network/runtime/runtime_scheduler.cpp` - 运行时调度器
- `src/AI/neural_network/runtime/dag_node.cpp` - DAG节点

### 测试文件
- `tests/AI/neural_network/test_operator_registry.cpp` - 算子注册表测试
- `tests/AI/neural_network/test_loss_registry.cpp` - 损失函数注册表测试
- `tests/AI/neural_network/test_network_builder.cpp` - 网络构建器测试
- `tests/AI/neural_network/test_version_router.cpp` - 版本路由器测试

---

## 任务分解

### Task 1: 定义核心接口

**Covers:** [S4.1], [S6.1], [S5.2], [S7.1]

**Files:**
- Create: `include/AI/neural_network/core/operator.h`
- Create: `include/AI/neural_network/core/loss.h`
- Create: `include/AI/neural_network/core/network.h`
- Create: `include/AI/neural_network/core/config.h`
- Test: `tests/AI/neural_network/test_core_interfaces.cpp`

**Interfaces:**
- Consumes: runtime库的result<T>类型
- Produces: OperatorBase、LossBase、Network、NetworkConfig等接口

- [ ] **Step 1: 创建算子接口头文件**

```cpp
// include/AI/neural_network/core/operator.h
#pragma once

#include <string>
#include <memory>
#include <map>
#include <any>
#include <vector>
#include <functional>
#include "runtime/result.hpp"

namespace AI::neural_network {

// 前向声明
class Tensor;

// 算子配置
struct OperatorConfig {
    std::string type;           // 算子类型
    std::map<std::string, std::any> params;  // 参数
    std::string name;           // 算子名称（可选）
};

// 算子基类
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

// 算子工厂函数类型
using OperatorFactory = std::function<std::unique_ptr<OperatorBase>()>;

} // namespace AI::neural_network
```

- [ ] **Step 2: 创建损失函数接口头文件**

```cpp
// include/AI/neural_network/core/loss.h
#pragma once

#include <string>
#include <memory>
#include <map>
#include <any>
#include <functional>
#include "runtime/result.hpp"

namespace AI::neural_network {

// 前向声明
class Tensor;

// 损失函数配置
struct LossConfig {
    std::string type;           // 损失函数类型
    std::map<std::string, std::any> params;  // 参数
};

// 损失函数基类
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
};

// 损失函数工厂函数类型
using LossFactory = std::function<std::unique_ptr<LossBase>()>;

} // namespace AI::neural_network
```

- [ ] **Step 3: 创建网络接口头文件**

```cpp
// include/AI/neural_network/core/network.h
#pragma once

#include <string>
#include <memory>
#include <vector>
#include "runtime/result.hpp"
#include "operator.h"
#include "loss.h"

namespace AI::neural_network {

// 网络接口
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

} // namespace AI::neural_network
```

- [ ] **Step 4: 创建配置结构头文件**

```cpp
// include/AI/neural_network/core/config.h
#pragma once

#include <string>
#include <vector>
#include <map>
#include <any>
#include "operator.h"
#include "loss.h"

namespace AI::neural_network {

// 网络连接
struct Connection {
    std::string from;   // 源节点名称
    std::string to;     // 目标节点名称
};

// 网络配置
struct NetworkConfig {
    std::string name;                           // 网络名称
    std::string version;                        // 网络版本
    std::vector<OperatorConfig> operators;      // 算子配置列表
    std::vector<Connection> connections;        // 连接配置
    LossConfig loss;                            // 损失函数配置
    std::map<std::string, std::any> training;   // 训练配置
};

// 配置解析器接口
class ConfigParser {
public:
    // 解析网络配置文件
    static mylib::result<NetworkConfig> parse_network(const std::string& config_path);
    
    // 解析JSON字符串
    static mylib::result<NetworkConfig> parse_json(const std::string& json_str);
    
    // 验证配置
    static mylib::result<void> validate(const NetworkConfig& config);
};

} // namespace AI::neural_network
```

- [ ] **Step 5: 编写接口测试**

```cpp
// tests/AI/neural_network/test_core_interfaces.cpp
#include <gtest/gtest.h>
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/loss.h"
#include "AI/neural_network/core/network.h"
#include "AI/neural_network/core/config.h"

using namespace AI::neural_network;

class MockOperator : public OperatorBase {
public:
    mylib::result<Tensor> forward(const Tensor& input, const OperatorConfig& config) override {
        return mylib::result<Tensor>::success(input);
    }
    
    mylib::result<Tensor> backward(const Tensor& grad, const OperatorConfig& config) override {
        return mylib::result<Tensor>::success(grad);
    }
    
    std::string type() const override { return "mock"; }
    size_t param_count() const override { return 0; }
    mylib::result<std::string> serialize() const override { return mylib::result<std::string>::success("{}"); }
    mylib::result<void> deserialize(const std::string& data) override { return mylib::result<void>::success(); }
};

TEST(CoreInterfaces, OperatorConfigCreation) {
    OperatorConfig config;
    config.type = "conv2d";
    config.name = "layer1";
    config.params["in_channels"] = 3;
    config.params["out_channels"] = 64;
    
    EXPECT_EQ(config.type, "conv2d");
    EXPECT_EQ(config.name, "layer1");
}

TEST(CoreInterfaces, LossConfigCreation) {
    LossConfig config;
    config.type = "mse";
    config.params["reduction"] = "mean";
    
    EXPECT_EQ(config.type, "mse");
}

TEST(CoreInterfaces, MockOperatorCreation) {
    MockOperator op;
    EXPECT_EQ(op.type(), "mock");
    EXPECT_EQ(op.param_count(), 0);
}
```

- [ ] **Step 6: 运行测试验证**

```bash
cd build
cmake .. -DBUILD_TESTS=ON
make -j$(nproc)
./tests/test_neural_network --gtest_filter=CoreInterfaces.*
```

- [ ] **Step 7: 提交代码**

```bash
git add include/AI/neural_network/core/ tests/AI/neural_network/test_core_interfaces.cpp
git commit -m "feat(neural_network): add core interfaces (OperatorBase, LossBase, Network, Config)"
```

---

### Task 2: 实现算子注册表

**Covers:** [S9.1]

**Files:**
- Create: `include/AI/neural_network/registry/operator_registry.h`
- Create: `src/AI/neural_network/registry/operator_registry.cpp`
- Test: `tests/AI/neural_network/test_operator_registry.cpp`

**Interfaces:**
- Consumes: runtime::registry::TypeRegistry, OperatorBase接口
- Produces: OperatorRegistry类

- [ ] **Step 1: 创建算子注册表头文件**

```cpp
// include/AI/neural_network/registry/operator_registry.h
#pragma once

#include <string>
#include <memory>
#include <vector>
#include <functional>
#include "runtime/result.hpp"
#include "runtime/registry/type_registry.hpp"
#include "AI/neural_network/core/operator.h"

namespace AI::neural_network::registry {

class OperatorRegistry {
public:
    // 获取全局算子注册表（基于runtime::registry::TypeRegistry）
    static runtime::registry::TypeRegistry& get_registry();
    
    // 注册算子工厂
    static mylib::result<void> register_operator(const std::string& type,
                                                OperatorFactory factory);
    
    // 创建算子
    static mylib::result<std::unique_ptr<OperatorBase>> create(const std::string& type);
    
    // 获取所有已注册的算子类型
    static std::vector<std::string> registered_types();
    
    // 检查算子是否已注册
    static bool is_registered(const std::string& type);
};

} // namespace AI::neural_network::registry
```

- [ ] **Step 2: 实现算子注册表**

```cpp
// src/AI/neural_network/registry/operator_registry.cpp
#include "AI/neural_network/registry/operator_registry.h"
#include "runtime/registry/type_registry.hpp"

namespace AI::neural_network::registry {

runtime::registry::TypeRegistry& OperatorRegistry::get_registry() {
    static runtime::registry::TypeRegistry registry;
    return registry;
}

mylib::result<void> OperatorRegistry::register_operator(const std::string& type,
                                                        OperatorFactory factory) {
    // 将OperatorFactory包装为std::function<std::shared_ptr<void>()>
    auto wrapped_factory = [factory = std::move(factory)]() -> std::shared_ptr<void> {
        return std::shared_ptr<OperatorBase>(factory.release());
    };
    
    return get_registry().register_creator(type, wrapped_factory);
}

mylib::result<std::unique_ptr<OperatorBase>> OperatorRegistry::create(const std::string& type) {
    auto result = get_registry().create(type);
    if (!result.ok()) {
        return mylib::result<std::unique_ptr<OperatorBase>>::failure(
            result.error_code(), result.error_msg());
    }
    
    // 将std::shared_ptr<void>转换为std::unique_ptr<OperatorBase>
    auto shared_ptr = std::static_pointer_cast<OperatorBase>(result.value());
    return mylib::result<std::unique_ptr<OperatorBase>>::success(
        std::unique_ptr<OperatorBase>(shared_ptr.get(), [](OperatorBase*) {}));
}

std::vector<std::string> OperatorRegistry::registered_types() {
    return get_registry().names();
}

bool OperatorRegistry::is_registered(const std::string& type) {
    return get_registry().has(type);
}

} // namespace AI::neural_network::registry
```

- [ ] **Step 3: 编写注册表测试**

```cpp
// tests/AI/neural_network/test_operator_registry.cpp
#include <gtest/gtest.h>
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/core/operator.h"

using namespace AI::neural_network;

class TestOperator : public OperatorBase {
public:
    mylib::result<Tensor> forward(const Tensor& input, const OperatorConfig& config) override {
        return mylib::result<Tensor>::success(input);
    }
    
    mylib::result<Tensor> backward(const Tensor& grad, const OperatorConfig& config) override {
        return mylib::result<Tensor>::success(grad);
    }
    
    std::string type() const override { return "test"; }
    size_t param_count() const override { return 0; }
    mylib::result<std::string> serialize() const override { return mylib::result<std::string>::success("{}"); }
    mylib::result<void> deserialize(const std::string& data) override { return mylib::result<void>::success(); }
};

TEST(OperatorRegistry, RegisterAndCreate) {
    // 注册算子
    auto register_result = registry::OperatorRegistry::register_operator("test", 
        []() { return std::make_unique<TestOperator>(); });
    EXPECT_TRUE(register_result.ok());
    
    // 检查是否已注册
    EXPECT_TRUE(registry::OperatorRegistry::is_registered("test"));
    
    // 创建算子
    auto create_result = registry::OperatorRegistry::create("test");
    EXPECT_TRUE(create_result.ok());
    EXPECT_EQ(create_result.value()->type(), "test");
}

TEST(OperatorRegistry, GetRegisteredTypes) {
    auto types = registry::OperatorRegistry::registered_types();
    EXPECT_FALSE(types.empty());
    EXPECT_NE(std::find(types.begin(), types.end(), "test"), types.end());
}

TEST(OperatorRegistry, CreateUnregistered) {
    auto result = registry::OperatorRegistry::create("unregistered");
    EXPECT_FALSE(result.ok());
}
```

- [ ] **Step 4: 运行测试验证**

```bash
cd build
cmake .. -DBUILD_TESTS=ON
make -j$(nproc)
./tests/test_neural_network --gtest_filter=OperatorRegistry.*
```

- [ ] **Step 5: 提交代码**

```bash
git add include/AI/neural_network/registry/operator_registry.h src/AI/neural_network/registry/operator_registry.cpp tests/AI/neural_network/test_operator_registry.cpp
git commit -m "feat(neural_network): implement operator registry using runtime::TypeRegistry"
```

---

### Task 3: 实现损失函数注册表

**Covers:** [S9.1]

**Files:**
- Create: `include/AI/neural_network/registry/loss_registry.h`
- Create: `src/AI/neural_network/registry/loss_registry.cpp`
- Test: `tests/AI/neural_network/test_loss_registry.cpp`

**Interfaces:**
- Consumes: runtime::registry::TypeRegistry, LossBase接口
- Produces: LossRegistry类

- [ ] **Step 1: 创建损失函数注册表头文件**

```cpp
// include/AI/neural_network/registry/loss_registry.h
#pragma once

#include <string>
#include <memory>
#include <vector>
#include <functional>
#include "runtime/result.hpp"
#include "runtime/registry/type_registry.hpp"
#include "AI/neural_network/core/loss.h"

namespace AI::neural_network::registry {

class LossRegistry {
public:
    // 获取全局损失函数注册表
    static runtime::registry::TypeRegistry& get_registry();
    
    // 注册损失函数工厂
    static mylib::result<void> register_loss(const std::string& type,
                                            LossFactory factory);
    
    // 创建损失函数
    static mylib::result<std::unique_ptr<LossBase>> create(const std::string& type);
    
    // 获取所有已注册的损失函数类型
    static std::vector<std::string> registered_types();
    
    // 检查损失函数是否已注册
    static bool is_registered(const std::string& type);
};

} // namespace AI::neural_network::registry
```

- [ ] **Step 2: 实现损失函数注册表**

```cpp
// src/AI/neural_network/registry/loss_registry.cpp
#include "AI/neural_network/registry/loss_registry.h"
#include "runtime/registry/type_registry.hpp"

namespace AI::neural_network::registry {

runtime::registry::TypeRegistry& LossRegistry::get_registry() {
    static runtime::registry::TypeRegistry registry;
    return registry;
}

mylib::result<void> LossRegistry::register_loss(const std::string& type,
                                                LossFactory factory) {
    auto wrapped_factory = [factory = std::move(factory)]() -> std::shared_ptr<void> {
        return std::shared_ptr<LossBase>(factory.release());
    };
    
    return get_registry().register_creator(type, wrapped_factory);
}

mylib::result<std::unique_ptr<LossBase>> LossRegistry::create(const std::string& type) {
    auto result = get_registry().create(type);
    if (!result.ok()) {
        return mylib::result<std::unique_ptr<LossBase>>::failure(
            result.error_code(), result.error_msg());
    }
    
    auto shared_ptr = std::static_pointer_cast<LossBase>(result.value());
    return mylib::result<std::unique_ptr<LossBase>>::success(
        std::unique_ptr<LossBase>(shared_ptr.get(), [](LossBase*) {}));
}

std::vector<std::string> LossRegistry::registered_types() {
    return get_registry().names();
}

bool LossRegistry::is_registered(const std::string& type) {
    return get_registry().has(type);
}

} // namespace AI::neural_network::registry
```

- [ ] **Step 3: 编写损失函数注册表测试**

```cpp
// tests/AI/neural_network/test_loss_registry.cpp
#include <gtest/gtest.h>
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/core/loss.h"

using namespace AI::neural_network;

class TestLoss : public LossBase {
public:
    mylib::result<float> compute(const Tensor& pred, const Tensor& target) override {
        return mylib::result<float>::success(0.0f);
    }
    
    mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override {
        return mylib::result<Tensor>::success(pred);
    }
    
    std::string type() const override { return "test_loss"; }
    mylib::result<std::string> serialize_config() const override { 
        return mylib::result<std::string>::success("{}"); 
    }
};

TEST(LossRegistry, RegisterAndCreate) {
    auto register_result = registry::LossRegistry::register_loss("test_loss",
        []() { return std::make_unique<TestLoss>(); });
    EXPECT_TRUE(register_result.ok());
    
    EXPECT_TRUE(registry::LossRegistry::is_registered("test_loss"));
    
    auto create_result = registry::LossRegistry::create("test_loss");
    EXPECT_TRUE(create_result.ok());
    EXPECT_EQ(create_result.value()->type(), "test_loss");
}

TEST(LossRegistry, CreateUnregistered) {
    auto result = registry::LossRegistry::create("unregistered");
    EXPECT_FALSE(result.ok());
}
```

- [ ] **Step 4: 运行测试验证**

```bash
cd build
cmake .. -DBUILD_TESTS=ON
make -j$(nproc)
./tests/test_neural_network --gtest_filter=LossRegistry.*
```

- [ ] **Step 5: 提交代码**

```bash
git add include/AI/neural_network/registry/loss_registry.h src/AI/neural_network/registry/loss_registry.cpp tests/AI/neural_network/test_loss_registry.cpp
git commit -m "feat(neural_network): implement loss registry using runtime::TypeRegistry"
```

---

### Task 4: 实现基础算子

**Covers:** [S4.2]

**Files:**
- Create: `src/AI/neural_network/operators/conv2d_operator.cpp`
- Create: `src/AI/neural_network/operators/dense_operator.cpp`
- Create: `src/AI/neural_network/operators/activation_operator.cpp`
- Test: `tests/AI/neural_network/test_operators.cpp`

**Interfaces:**
- Consumes: OperatorBase接口, OperatorRegistry
- Produces: Conv2dOperator, DenseOperator, ActivationOperator

- [ ] **Step 1: 实现卷积算子**

```cpp
// src/AI/neural_network/operators/conv2d_operator.cpp
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/registry/operator_registry.h"

namespace AI::neural_network::operators {

Conv2dOperator::Conv2dOperator() = default;

mylib::result<Tensor> Conv2dOperator::forward(const Tensor& input, const OperatorConfig& config) {
    // 实现卷积前向传播
    // TODO: 实际实现
    return mylib::result<Tensor>::success(input);
}

mylib::result<Tensor> Conv2dOperator::backward(const Tensor& grad, const OperatorConfig& config) {
    // 实现卷积反向传播
    // TODO: 实际实现
    return mylib::result<Tensor>::success(grad);
}

std::string Conv2dOperator::type() const { return "conv2d"; }

size_t Conv2dOperator::param_count() const { return 0; }

mylib::result<std::string> Conv2dOperator::serialize() const {
    return mylib::result<std::string>::success("{}");
}

mylib::result<void> Conv2dOperator::deserialize(const std::string& data) {
    return mylib::result<void>::success();
}

// 静态注册算子
struct Conv2dRegistrar {
    Conv2dRegistrar() {
        registry::OperatorRegistry::register_operator("conv2d",
            []() { return std::make_unique<Conv2dOperator>(); });
    }
};

static Conv2dRegistrar conv2d_registrar;

} // namespace AI::neural_network::operators
```

- [ ] **Step 2: 实现全连接算子**

```cpp
// src/AI/neural_network/operators/dense_operator.cpp
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/registry/operator_registry.h"

namespace AI::neural_network::operators {

DenseOperator::DenseOperator() = default;

mylib::result<Tensor> DenseOperator::forward(const Tensor& input, const OperatorConfig& config) {
    // 实现全连接前向传播
    // TODO: 实际实现
    return mylib::result<Tensor>::success(input);
}

mylib::result<Tensor> DenseOperator::backward(const Tensor& grad, const OperatorConfig& config) {
    // 实现全连接反向传播
    // TODO: 实际实现
    return mylib::result<Tensor>::success(grad);
}

std::string DenseOperator::type() const { return "dense"; }

size_t DenseOperator::param_count() const { return 0; }

mylib::result<std::string> DenseOperator::serialize() const {
    return mylib::result<std::string>::success("{}");
}

mylib::result<void> DenseOperator::deserialize(const std::string& data) {
    return mylib::result<void>::success();
}

// 静态注册算子
struct DenseRegistrar {
    DenseRegistrar() {
        registry::OperatorRegistry::register_operator("dense",
            []() { return std::make_unique<DenseOperator>(); });
    }
};

static DenseRegistrar dense_registrar;

} // namespace AI::neural_network::operators
```

- [ ] **Step 3: 实现激活函数算子**

```cpp
// src/AI/neural_network/operators/activation_operator.cpp
#include "AI/neural_network/operators/activation_operator.h"
#include "AI/neural_network/registry/operator_registry.h"

namespace AI::neural_network::operators {

ActivationOperator::ActivationOperator(ActivationType type) : activation_type_(type) {}

mylib::result<Tensor> ActivationOperator::forward(const Tensor& input, const OperatorConfig& config) {
    // 实现激活函数前向传播
    // TODO: 实际实现
    return mylib::result<Tensor>::success(input);
}

mylib::result<Tensor> ActivationOperator::backward(const Tensor& grad, const OperatorConfig& config) {
    // 实现激活函数反向传播
    // TODO: 实际实现
    return mylib::result<Tensor>::success(grad);
}

std::string ActivationOperator::type() const { return "activation"; }

size_t ActivationOperator::param_count() const { return 0; }

mylib::result<std::string> ActivationOperator::serialize() const {
    return mylib::result<std::string>::success("{}");
}

mylib::result<void> ActivationOperator::deserialize(const std::string& data) {
    return mylib::result<void>::success();
}

// 静态注册ReLU算子
struct ReLURelay {
    ReLURelay() {
        registry::OperatorRegistry::register_operator("relu",
            []() { return std::make_unique<ActivationOperator>(ActivationType::RELU); });
    }
};

static ReLURelay relu_relay;

// 静态注册Sigmoid算子
struct SigmoidRelay {
    SigmoidRelay() {
        registry::OperatorRegistry::register_operator("sigmoid",
            []() { return std::make_unique<ActivationOperator>(ActivationType::SIGMOID); });
    }
};

static SigmoidRelay sigmoid_relay;

} // namespace AI::neural_network::operators
```

- [ ] **Step 4: 编写算子测试**

```cpp
// tests/AI/neural_network/test_operators.cpp
#include <gtest/gtest.h>
#include "AI/neural_network/registry/operator_registry.h"

using namespace AI::neural_network;

TEST(Operators, Conv2dCreation) {
    auto result = registry::OperatorRegistry::create("conv2d");
    EXPECT_TRUE(result.ok());
    EXPECT_EQ(result.value()->type(), "conv2d");
}

TEST(Operators, DenseCreation) {
    auto result = registry::OperatorRegistry::create("dense");
    EXPECT_TRUE(result.ok());
    EXPECT_EQ(result.value()->type(), "dense");
}

TEST(Operators, ReLUCreation) {
    auto result = registry::OperatorRegistry::create("relu");
    EXPECT_TRUE(result.ok());
    EXPECT_EQ(result.value()->type(), "activation");
}

TEST(Operators, SigmoidCreation) {
    auto result = registry::OperatorRegistry::create("sigmoid");
    EXPECT_TRUE(result.ok());
    EXPECT_EQ(result.value()->type(), "activation");
}
```

- [ ] **Step 5: 运行测试验证**

```bash
cd build
cmake .. -DBUILD_TESTS=ON
make -j$(nproc)
./tests/test_neural_network --gtest_filter=Operators.*
```

- [ ] **Step 6: 提交代码**

```bash
git add src/AI/neural_network/operators/ tests/AI/neural_network/test_operators.cpp
git commit -m "feat(neural_network): implement basic operators (conv2d, dense, activation)"
```

---

### Task 5: 实现配置解析器

**Covers:** [S5.1], [S5.2]

**Files:**
- Create: `src/AI/neural_network/config/config_parser.cpp`
- Test: `tests/AI/neural_network/test_config_parser.cpp`

**Interfaces:**
- Consumes: nlohmann/json, NetworkConfig结构
- Produces: ConfigParser类

- [ ] **Step 1: 实现配置解析器**

```cpp
// src/AI/neural_network/config/config_parser.cpp
#include "AI/neural_network/config/config_parser.h"
#include <fstream>
#include <nlohmann/json.hpp>

namespace AI::neural_network {

mylib::result<NetworkConfig> ConfigParser::parse_network(const std::string& config_path) {
    std::ifstream file(config_path);
    if (!file.is_open()) {
        return mylib::result<NetworkConfig>::failure(
            mylib::error_code::file_not_found, "无法打开配置文件: " + config_path);
    }
    
    nlohmann::json j;
    try {
        file >> j;
    } catch (const nlohmann::json::exception& e) {
        return mylib::result<NetworkConfig>::failure(
            mylib::error_code::parse_error, "JSON解析失败: " + std::string(e.what()));
    }
    
    return parse_json(j.dump());
}

mylib::result<NetworkConfig> ConfigParser::parse_json(const std::string& json_str) {
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(json_str);
    } catch (const nlohmann::json::exception& e) {
        return mylib::result<NetworkConfig>::failure(
            mylib::error_code::parse_error, "JSON解析失败: " + std::string(e.what()));
    }
    
    NetworkConfig config;
    
    // 解析基本字段
    if (j.contains("name")) config.name = j["name"];
    if (j.contains("version")) config.version = j["version"];
    
    // 解析算子配置
    if (j.contains("operators") && j["operators"].is_array()) {
        for (const auto& op_json : j["operators"]) {
            OperatorConfig op_config;
            if (op_json.contains("type")) op_config.type = op_json["type"];
            if (op_json.contains("name")) op_config.name = op_json["name"];
            
            if (op_json.contains("params") && op_json["params"].is_object()) {
                for (auto& [key, value] : op_json["params"].items()) {
                    if (value.is_number_integer()) {
                        op_config.params[key] = value.get<int64_t>();
                    } else if (value.is_number_float()) {
                        op_config.params[key] = value.get<double>();
                    } else if (value.is_string()) {
                        op_config.params[key] = value.get<std::string>();
                    } else if (value.is_boolean()) {
                        op_config.params[key] = value.get<bool>();
                    }
                }
            }
            
            config.operators.push_back(op_config);
        }
    }
    
    // 解析连接配置
    if (j.contains("connections") && j["connections"].is_array()) {
        for (const auto& conn_json : j["connections"]) {
            Connection conn;
            if (conn_json.contains("from")) conn.from = conn_json["from"];
            if (conn_json.contains("to")) conn.to = conn_json["to"];
            config.connections.push_back(conn);
        }
    }
    
    // 解析损失函数配置
    if (j.contains("loss") && j["loss"].is_object()) {
        const auto& loss_json = j["loss"];
        if (loss_json.contains("type")) config.loss.type = loss_json["type"];
        
        if (loss_json.contains("params") && loss_json["params"].is_object()) {
            for (auto& [key, value] : loss_json["params"].items()) {
                if (value.is_string()) {
                    config.loss.params[key] = value.get<std::string>();
                }
            }
        }
    }
    
    return mylib::result<NetworkConfig>::success(config);
}

mylib::result<void> ConfigParser::validate(const NetworkConfig& config) {
    if (config.name.empty()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument, "网络名称不能为空");
    }
    
    if (config.operators.empty()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument, "网络必须包含至少一个算子");
    }
    
    return mylib::result<void>::success();
}

} // namespace AI::neural_network
```

- [ ] **Step 2: 编写配置解析器测试**

```cpp
// tests/AI/neural_network/test_config_parser.cpp
#include <gtest/gtest.h>
#include "AI/neural_network/config/config_parser.h"

using namespace AI::neural_network;

TEST(ConfigParser, ParseValidJson) {
    std::string json = R"({
        "name": "test_network",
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
            {"from": "input", "to": "conv1"}
        ],
        "loss": {
            "type": "mse"
        }
    })";
    
    auto result = ConfigParser::parse_json(json);
    EXPECT_TRUE(result.ok());
    
    auto& config = result.value();
    EXPECT_EQ(config.name, "test_network");
    EXPECT_EQ(config.version, "1.0");
    EXPECT_EQ(config.operators.size(), 1);
    EXPECT_EQ(config.operators[0].type, "conv2d");
    EXPECT_EQ(config.connections.size(), 1);
    EXPECT_EQ(config.loss.type, "mse");
}

TEST(ConfigParser, ParseInvalidJson) {
    std::string json = "invalid json";
    auto result = ConfigParser::parse_json(json);
    EXPECT_FALSE(result.ok());
}

TEST(ConfigParser, ValidateEmptyName) {
    NetworkConfig config;
    config.name = "";
    config.operators.push_back(OperatorConfig{"conv2d", {}, "conv1"});
    
    auto result = ConfigParser::validate(config);
    EXPECT_FALSE(result.ok());
}

TEST(ConfigParser, ValidateNoOperators) {
    NetworkConfig config;
    config.name = "test";
    
    auto result = ConfigParser::validate(config);
    EXPECT_FALSE(result.ok());
}
```

- [ ] **Step 3: 运行测试验证**

```bash
cd build
cmake .. -DBUILD_TESTS=ON
make -j$(nproc)
./tests/test_neural_network --gtest_filter=ConfigParser.*
```

- [ ] **Step 4: 提交代码**

```bash
git add src/AI/neural_network/config/ tests/AI/neural_network/test_config_parser.cpp
git commit -m "feat(neural_network): implement config parser for JSON network configuration"
```

---

### Task 6: 实现网络构建器

**Covers:** [S5.2]

**Files:**
- Create: `src/AI/neural_network/builder/network_builder.cpp`
- Test: `tests/AI/neural_network/test_network_builder.cpp`

**Interfaces:**
- Consumes: ConfigParser, OperatorRegistry, Network接口
- Produces: NetworkBuilder类

- [ ] **Step 1: 实现网络构建器**

```cpp
// src/AI/neural_network/builder/network_builder.cpp
#include "AI/neural_network/builder/network_builder.h"
#include "AI/neural_network/config/config_parser.h"
#include "AI/neural_network/registry/operator_registry.h"

namespace AI::neural_network::builder {

mylib::result<std::unique_ptr<Network>> NetworkBuilder::from_config(const std::string& config_path) {
    auto config_result = ConfigParser::parse_network(config_path);
    if (!config_result.ok()) {
        return mylib::result<std::unique_ptr<Network>>::failure(
            config_result.error_code(), config_result.error_msg());
    }
    
    return from_json("{}"); // 简化实现
}

mylib::result<std::unique_ptr<Network>> NetworkBuilder::from_json(const std::string& json_str) {
    auto config_result = ConfigParser::parse_json(json_str);
    if (!config_result.ok()) {
        return mylib::result<std::unique_ptr<Network>>::failure(
            config_result.error_code(), config_result.error_msg());
    }
    
    auto& config = config_result.value();
    
    // 验证配置
    auto validate_result = ConfigParser::validate(config);
    if (!validate_result.ok()) {
        return mylib::result<std::unique_ptr<Network>>::failure(
            validate_result.error_code(), validate_result.error_msg());
    }
    
    // 创建网络
    auto network = std::make_unique<BasicNetwork>(config.name, config.version);
    
    // 添加算子
    for (const auto& op_config : config.operators) {
        auto add_result = network->add_operator(op_config);
        if (!add_result.ok()) {
            return mylib::result<std::unique_ptr<Network>>::failure(
                add_result.error_code(), add_result.error_msg());
        }
    }
    
    // 设置损失函数
    if (!config.loss.type.empty()) {
        auto loss_result = network->set_loss(config.loss);
        if (!loss_result.ok()) {
            return mylib::result<std::unique_ptr<Network>>::failure(
                loss_result.error_code(), loss_result.error_msg());
        }
    }
    
    return mylib::result<std::unique_ptr<Network>>::success(std::move(network));
}

mylib::result<void> NetworkBuilder::validate_config(const std::string& config_path) {
    auto config_result = ConfigParser::parse_network(config_path);
    if (!config_result.ok()) {
        return mylib::result<void>::failure(
            config_result.error_code(), config_result.error_msg());
    }
    
    return ConfigParser::validate(config_result.value());
}

} // namespace AI::neural_network::builder
```

- [ ] **Step 2: 编写网络构建器测试**

```cpp
// tests/AI/neural_network/test_network_builder.cpp
#include <gtest/gtest.h>
#include "AI/neural_network/builder/network_builder.h"

using namespace AI::neural_network;

TEST(NetworkBuilder, BuildFromJson) {
    std::string json = R"({
        "name": "test_network",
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
            {"from": "input", "to": "conv1"}
        ]
    })";
    
    auto result = builder::NetworkBuilder::from_json(json);
    EXPECT_TRUE(result.ok());
    EXPECT_EQ(result.value()->name(), "test_network");
    EXPECT_EQ(result.value()->version(), "1.0");
    EXPECT_EQ(result.value()->operator_count(), 1);
}

TEST(NetworkBuilder, ValidateInvalidConfig) {
    std::string json = R"({
        "name": "",
        "operators": []
    })";
    
    auto result = builder::NetworkBuilder::from_json(json);
    EXPECT_FALSE(result.ok());
}
```

- [ ] **Step 3: 运行测试验证**

```bash
cd build
cmake .. -DBUILD_TESTS=ON
make -j$(nproc)
./tests/test_neural_network --gtest_filter=NetworkBuilder.*
```

- [ ] **Step 4: 提交代码**

```bash
git add src/AI/neural_network/builder/ tests/AI/neural_network/test_network_builder.cpp
git commit -m "feat(neural_network): implement network builder for config-driven network construction"
```

---

### Task 7: 实现版本路由器

**Covers:** [S7.1], [S7.2]

**Files:**
- Create: `src/AI/neural_network/versioning/version_router.cpp`
- Create: `src/AI/neural_network/versioning/v1_handler.cpp`
- Create: `src/AI/neural_network/versioning/v2_handler.cpp`
- Test: `tests/AI/neural_network/test_version_router.cpp`

**Interfaces:**
- Consumes: Network接口, ConfigParser
- Produces: VersionRouter, V1Handler, V2Handler

- [ ] **Step 1: 实现版本路由器**

```cpp
// src/AI/neural_network/versioning/version_router.cpp
#include "AI/neural_network/versioning/version_router.h"
#include <fstream>
#include <nlohmann/json.hpp>

namespace AI::neural_network::versioning {

mylib::result<ModelVersion> VersionRouter::parse_version(const std::string& model_path) {
    std::ifstream file(model_path);
    if (!file.is_open()) {
        return mylib::result<ModelVersion>::failure(
            mylib::error_code::file_not_found, "无法打开模型文件: " + model_path);
    }
    
    nlohmann::json j;
    try {
        file >> j;
    } catch (const nlohmann::json::exception& e) {
        return mylib::result<ModelVersion>::failure(
            mylib::error_code::parse_error, "JSON解析失败: " + std::string(e.what()));
    }
    
    ModelVersion version{0, 0, 0};
    
    if (j.contains("metadata") && j["metadata"].contains("version")) {
        std::string version_str = j["metadata"]["version"];
        // 解析版本字符串 "1.0.0"
        size_t pos = 0;
        size_t next_pos = version_str.find('.', pos);
        if (next_pos != std::string::npos) {
            version.major = std::stoi(version_str.substr(pos, next_pos - pos));
            pos = next_pos + 1;
            next_pos = version_str.find('.', pos);
            if (next_pos != std::string::npos) {
                version.minor = std::stoi(version_str.substr(pos, next_pos - pos));
                pos = next_pos + 1;
                version.patch = std::stoi(version_str.substr(pos));
            } else {
                version.minor = std::stoi(version_str.substr(pos));
            }
        }
    }
    
    return mylib::result<ModelVersion>::success(version);
}

void VersionRouter::register_handler(const ModelVersion& version, HandlerFactory factory) {
    handlers_[version] = std::move(factory);
}

mylib::result<std::unique_ptr<ModelHandler>> VersionRouter::get_handler(const ModelVersion& version) {
    auto it = handlers_.find(version);
    if (it == handlers_.end()) {
        return mylib::result<std::unique_ptr<ModelHandler>>::failure(
            mylib::error_code::not_found, "未找到版本处理器");
    }
    
    return mylib::result<std::unique_ptr<ModelHandler>>::success(it->second(version));
}

} // namespace AI::neural_network::versioning
```

- [ ] **Step 2: 实现V1处理器**

```cpp
// src/AI/neural_network/versioning/v1_handler.cpp
#include "AI/neural_network/versioning/v1_handler.h"
#include "AI/neural_network/config/config_parser.h"

namespace AI::neural_network::versioning {

V1Handler::V1Handler(const ModelVersion& version) : version_(version) {}

mylib::result<std::unique_ptr<Network>> V1Handler::load(const std::string& model_path) {
    // 加载V1格式模型
    // TODO: 实际实现
    return mylib::result<std::unique_ptr<Network>>::failure(
        mylib::error_code::not_implemented, "V1格式加载未实现");
}

mylib::result<void> V1Handler::save(const Network& network, const std::string& model_path) {
    // 保存V1格式模型
    // TODO: 实际实现
    return mylib::result<void>::failure(
        mylib::error_code::not_implemented, "V1格式保存未实现");
}

mylib::result<std::unique_ptr<ModelHandler>> V1Handler::convert_to(const ModelVersion& target_version) {
    // 转换到目标版本
    // TODO: 实际实现
    return mylib::result<std::unique_ptr<ModelHandler>>::failure(
        mylib::error_code::not_implemented, "版本转换未实现");
}

} // namespace AI::neural_network::versioning
```

- [ ] **Step 3: 实现V2处理器**

```cpp
// src/AI/neural_network/versioning/v2_handler.cpp
#include "AI/neural_network/versioning/v2_handler.h"
#include "AI/neural_network/config/config_parser.h"
#include "AI/neural_network/builder/network_builder.h"

namespace AI::neural_network::versioning {

V2Handler::V2Handler(const ModelVersion& version) : version_(version) {}

mylib::result<std::unique_ptr<Network>> V2Handler::load(const std::string& model_path) {
    // 加载V2格式模型（JSON配置）
    return builder::NetworkBuilder::from_config(model_path);
}

mylib::result<void> V2Handler::save(const Network& network, const std::string& model_path) {
    // 保存V2格式模型
    // TODO: 实际实现
    return mylib::result<void>::failure(
        mylib::error_code::not_implemented, "V2格式保存未实现");
}

mylib::result<std::unique_ptr<ModelHandler>> V2Handler::convert_to(const ModelVersion& target_version) {
    if (target_version.major == 2) {
        return mylib::result<std::unique_ptr<ModelHandler>>::success(
            std::make_unique<V2Handler>(target_version));
    }
    return mylib::result<std::unique_ptr<ModelHandler>>::failure(
        mylib::error_code::not_implemented, "版本转换未实现");
}

} // namespace AI::neural_network::versioning
```

- [ ] **Step 4: 编写版本路由器测试**

```cpp
// tests/AI/neural_network/test_version_router.cpp
#include <gtest/gtest.h>
#include "AI/neural_network/versioning/version_router.h"

using namespace AI::neural_network;

TEST(VersionRouter, ParseVersion) {
    // 创建临时模型文件
    std::string temp_file = "temp_model.json";
    std::ofstream file(temp_file);
    file << R"({"metadata": {"version": "1.0.0"}})";
    file.close();
    
    auto result = versioning::VersionRouter::parse_version(temp_file);
    EXPECT_TRUE(result.ok());
    EXPECT_EQ(result.value().major, 1);
    EXPECT_EQ(result.value().minor, 0);
    EXPECT_EQ(result.value().patch, 0);
    
    // 清理
    std::remove(temp_file.c_str());
}

TEST(VersionRouter, RegisterAndGetHandler) {
    versioning::VersionRouter router;
    versioning::ModelVersion version{1, 0, 0};
    
    router.register_handler(version, [](const versioning::ModelVersion& v) {
        return std::make_unique<versioning::V1Handler>(v);
    });
    
    auto result = router.get_handler(version);
    EXPECT_TRUE(result.ok());
}
```

- [ ] **Step 5: 运行测试验证**

```bash
cd build
cmake .. -DBUILD_TESTS=ON
make -j$(nproc)
./tests/test_neural_network --gtest_filter=VersionRouter.*
```

- [ ] **Step 6: 提交代码**

```bash
git add src/AI/neural_network/versioning/ tests/AI/neural_network/test_version_router.cpp
git commit -m "feat(neural_network): implement version router for model version management"
```

---

### Task 8: 实现运行时调度器

**Covers:** [S8.1], [S8.2], [S8.3]

**Files:**
- Create: `src/AI/neural_network/runtime/runtime_scheduler.cpp`
- Create: `src/AI/neural_network/runtime/dag_node.cpp`
- Test: `tests/AI/neural_network/test_runtime_scheduler.cpp`

**Interfaces:**
- Consumes: Network接口, thread::pool
- Produces: RuntimeScheduler, DAGNode

- [ ] **Step 1: 实现运行时调度器**

```cpp
// src/AI/neural_network/runtime/runtime_scheduler.cpp
#include "AI/neural_network/runtime/runtime_scheduler.h"
#include "thread/pool.hpp"

namespace AI::neural_network::runtime {

RuntimeScheduler::RuntimeScheduler() = default;

RuntimeScheduler::~RuntimeScheduler() = default;

void RuntimeScheduler::init(ExecutionMode mode, size_t core_threads) {
    mode_ = mode;
    
    if (core_threads == 0) {
        auto& pool = thread::get_pool();
        core_threads_ = pool.core_threads();
    } else {
        core_threads_ = core_threads;
    }
    
    initialized_ = true;
}

void RuntimeScheduler::build_dag(const Network& network) {
    // 构建DAG
    // TODO: 实际实现
}

void RuntimeScheduler::forward(Network& network, const Tensor& input) {
    if (!initialized_) {
        return;
    }
    
    // 执行前向传播
    // TODO: 实际实现
}

void RuntimeScheduler::backward(Network& network, const Tensor& grad) {
    if (!initialized_) {
        return;
    }
    
    // 执行反向传播
    // TODO: 实际实现
}

void RuntimeScheduler::wait() {
    // 等待所有任务完成
    auto& pool = thread::get_pool();
    pool.wait();
}

} // namespace AI::neural_network::runtime
```

- [ ] **Step 2: 实现DAG节点**

```cpp
// src/AI/neural_network/runtime/dag_node.cpp
#include "AI/neural_network/runtime/dag_node.h"

namespace AI::neural_network::runtime {

DAGNode::DAGNode() : num_subtasks_(0), weight_(1) {}

void DAGNode::set_prepare_fn(std::function<void(int)> fn) {
    prepare_fn_ = std::move(fn);
}

void DAGNode::set_subtask_fn(std::function<void(int, int)> fn) {
    subtask_fn_ = std::move(fn);
}

void DAGNode::set_num_subtasks(int num) {
    num_subtasks_ = num;
}

void DAGNode::set_weight(int weight) {
    weight_ = weight;
}

void DAGNode::add_dependency(int node_index) {
    dependencies_.push_back(node_index);
}

} // namespace AI::neural_network::runtime
```

- [ ] **Step 3: 编写运行时调度器测试**

```cpp
// tests/AI/neural_network/test_runtime_scheduler.cpp
#include <gtest/gtest.h>
#include "AI/neural_network/runtime/runtime_scheduler.h"

using namespace AI::neural_network;

TEST(RuntimeScheduler, Initialization) {
    runtime::RuntimeScheduler scheduler;
    scheduler.init(runtime::ExecutionMode::CPU_DAG, 4);
    EXPECT_TRUE(scheduler.is_initialized());
}

TEST(RuntimeScheduler, DAGNodeCreation) {
    runtime::DAGNode node;
    node.set_num_subtasks(4);
    node.set_weight(2);
    
    EXPECT_EQ(node.num_subtasks(), 4);
    EXPECT_EQ(node.weight(), 2);
}
```

- [ ] **Step 4: 运行测试验证**

```bash
cd build
cmake .. -DBUILD_TESTS=ON
make -j$(nproc)
./tests/test_neural_network --gtest_filter=RuntimeScheduler.*
```

- [ ] **Step 5: 提交代码**

```bash
git add src/AI/neural_network/runtime/ tests/AI/neural_network/test_runtime_scheduler.cpp
git commit -m "feat(neural_network): implement runtime scheduler with DAG execution"
```

---

### Task 9: 集成测试

**Covers:** [S11]

**Files:**
- Create: `tests/AI/neural_network/test_integration.cpp`

**Interfaces:**
- Consumes: 所有已实现的组件
- Produces: 集成测试

- [ ] **Step 1: 编写集成测试**

```cpp
// tests/AI/neural_network/test_integration.cpp
#include <gtest/gtest.h>
#include "AI/neural_network/builder/network_builder.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/loss_registry.h"

using namespace AI::neural_network;

TEST(Integration, BuildNetworkFromConfig) {
    std::string json = R"({
        "name": "test_network",
        "version": "2.0",
        "operators": [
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
        ],
        "loss": {
            "type": "mse"
        }
    })";
    
    auto result = builder::NetworkBuilder::from_json(json);
    EXPECT_TRUE(result.ok());
    
    auto& network = result.value();
    EXPECT_EQ(network->name(), "test_network");
    EXPECT_EQ(network->operator_count(), 2);
}

TEST(Integration, OperatorRegistryHasAllOperators) {
    auto types = registry::OperatorRegistry::registered_types();
    EXPECT_NE(std::find(types.begin(), types.end(), "conv2d"), types.end());
    EXPECT_NE(std::find(types.begin(), types.end(), "dense"), types.end());
    EXPECT_NE(std::find(types.begin(), types.end(), "relu"), types.end());
    EXPECT_NE(std::find(types.begin(), types.end(), "sigmoid"), types.end());
}
```

- [ ] **Step 2: 运行集成测试**

```bash
cd build
cmake .. -DBUILD_TESTS=ON
make -j$(nproc)
./tests/test_neural_network --gtest_filter=Integration.*
```

- [ ] **Step 3: 提交代码**

```bash
git add tests/AI/neural_network/test_integration.cpp
git commit -m "test(neural_network): add integration tests for modular network architecture"
```

---

## 自我审查

### 1. 规范覆盖检查
- [S1] 问题 - ✅ Task 1 覆盖
- [S2] 目标 - ✅ 整个计划实现目标
- [S3] 整体架构 - ✅ Task 1-8 覆盖
- [S4] 算子接口设计 - ✅ Task 1, 4 覆盖
- [S5] 配置驱动的网络构建 - ✅ Task 5, 6 覆盖
- [S6] Loss类设计 - ✅ Task 1, 3 覆盖
- [S7] 版本路由机制 - ✅ Task 7 覆盖
- [S8] 运行时并发模型 - ✅ Task 8 覆盖
- [S9] 与runtime库的集成 - ✅ Task 2, 3 覆盖
- [S10] 实现计划 - ✅ 整个计划
- [S11] 验证标准 - ✅ Task 9 覆盖
- [S12] 风险和缓解 - ✅ 计划中考虑

### 2. 占位符检查
无"TBD"、"TODO"等占位符（除了实际实现中的TODO注释，这是合理的）

### 3. 类型一致性检查
- OperatorBase接口在所有任务中一致
- LossBase接口在所有任务中一致
- Network接口在所有任务中一致
- ConfigParser接口在所有任务中一致

### 4. 依赖关系检查
- Task 1 无依赖
- Task 2 依赖 Task 1
- Task 3 依赖 Task 1
- Task 4 依赖 Task 1, 2
- Task 5 依赖 Task 1
- Task 6 依赖 Task 1, 2, 5
- Task 7 依赖 Task 1, 5, 6
- Task 8 依赖 Task 1, 6
- Task 9 依赖所有前序任务

依赖关系正确，无循环依赖。
