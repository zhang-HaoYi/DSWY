# optimizer_registry

> 模块文件：include/AI/neural_network/registry/optimizer_registry.h（声明）+ src/AI/neural_network/registry/optimizer_registry.cpp（实现）
> 职责：优化器全局注册表，注册接收 OptimizerConfig 的优化器工厂，按名创建 training::Optimizer 实例并提供类型查询。
> 交叉链接：[../README.md](../README.md)、[builtin_registry.md](./builtin_registry.md)、[../training/optimizer.md](../training/optimizer.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

OptimizerRegistry 托管优化器工厂映射。它与三个兄弟注册表的差别是工厂带配置参数，注册到 TypeRegistry 的不是优化器实例工厂，而是工厂对象本身。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 工厂注册与带参创建 | 本模块 | 类型名到 OptimizerFactory 的映射 |
| 类型擦除容器 | runtime::registry::TypeRegistry | 存储后端，线程安全 |
| 内置优化器登记 | [builtin_registry.md](./builtin_registry.md) | sgd / adam / adamw 共用 training::Optimizer |
| 优化算法语义 | [../training/optimizer.md](../training/optimizer.md) | 本模块不涉及 |

设计要点：

1. `OptimizerFactory` 是 `std::function<unique_ptr<training::Optimizer>(const training::OptimizerConfig&)>`，本模块自己定义该别名。
2. 注册时把 OptimizerFactory 包装成 `shared_ptr<OptimizerFactory>` 存入 TypeRegistry；create 先取回这个工厂对象，再用入参 config 调用它生成优化器。
3. 每次 create 都是新的优化器实例，config 由工厂决定如何消费（内置三厂复制 config 并改写 `kind`）。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/registry/optimizer_registry.h"
```

头文件内部引入树：

```text
optimizer_registry.h
├── #include "mylib/result.hpp"
├── #include "runtime/registry/type_registry.hpp"
├── #include "AI/neural_network/training/optimizer.h"   → training::Optimizer / OptimizerConfig
└── #include <string> <memory> <vector> <functional>
```

实现文件追加引入 `runtime/registry/type_registry.hpp`。链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

| 类型 | 定义位置 | 说明 |
|---|---|---|
| OptimizerFactory | 本模块头文件 | `std::function<std::unique_ptr<training::Optimizer>(const training::OptimizerConfig&)>` |
| OptimizerRegistry | 本模块 | 静态注册表类 |

内置优化器类型名（sgd / adam / adamw）与 `OptimizerConfig::kind` 的对应关系见 [builtin_registry.md](./builtin_registry.md) §3。

## 4. API 参考

### 4.1 get_registry

```cpp
static runtime::registry::TypeRegistry& get_registry();
```

返回全局 TypeRegistry 引用（函数局部静态，首次调用构造）。无失败分支。

### 4.2 register_optimizer

```cpp
static mylib::result<void> register_optimizer(const std::string& type,
                                              OptimizerFactory factory);
```

| 参数 | 说明 |
|---|---|
| type | 优化器类型名，如 `"adam"` |
| factory | 接收 `OptimizerConfig` 返回 `unique_ptr<training::Optimizer>` 的工厂 |

成功值：登记完成。失败值（转发 TypeRegistry）：

| 失败点 | 返回 |
|---|---|
| 类型名非法 | `invalid_argument` |
| 同名重复注册 | `already_exists` |

处理流程（与实现一致）：把 factory 移入 `shared_ptr<OptimizerFactory>`，作为 `shared_ptr<void>` 交给 `TypeRegistry::register_creator`。

### 4.3 create

```cpp
static mylib::result<std::shared_ptr<training::Optimizer>>
create(const std::string& type, const training::OptimizerConfig& config);
```

| 参数 | 说明 |
|---|---|
| type | 已注册的优化器类型名 |
| config | 传给工厂的优化器配置 |

成功值：`shared_ptr<training::Optimizer>` 新实例。失败值：

| 失败点 | 返回 |
|---|---|
| 类型未注册 | `not_found`（消息 `类型未注册: <type>`） |

处理流程（与实现一致）：

1. `TypeRegistry::create(type)` 取回注册时存的 `shared_ptr<OptimizerFactory>`，失败原样转发。
2. `static_pointer_cast<OptimizerFactory>` 还原后调用 `(*factory_ptr)(config)` 生成 `unique_ptr<Optimizer>`。
3. `release()` 转成 `shared_ptr<Optimizer>` 返回。

> ⚠️ 工厂函数体抛出的异常不在本层捕获，会沿调用栈传播。内置三个工厂只复制 config 并改 `kind`，不抛。

### 4.4 registered_types

```cpp
static std::vector<std::string> registered_types();
```

返回全部已注册类型名（顺序不保证）。无失败分支。

### 4.5 is_registered

```cpp
static bool is_registered(const std::string& type);
```

返回 true 表示已注册。无失败分支。

## 5. 行为详解

### 5.1 两段式创建语义

| 阶段 | TypeRegistry 的角色 |
|---|---|
| register_optimizer | 存 `shared_ptr<OptimizerFactory>`（工厂对象） |
| create | 取回工厂对象，再调用它消费 config 产出优化器 |

与 [operator_registry.md](./operator_registry.md) 的差别：那边工厂直接产出算子，这边工厂的产物是另一个带参工厂。原因是优化器构造需要 `OptimizerConfig`，而 TypeRegistry 的 creator 签名是无参的。

### 5.2 错误码对照

| 错误码 | 触发点 |
|---|---|
| invalid_argument | TypeRegistry 拒绝非法类型名 |
| already_exists | 同名重复注册 |
| not_found | create 查不到类型 |
| （恒 success / bool） | get_registry、registered_types、is_registered 无错误分支 |

### 5.3 并发行为

线程安全由 TypeRegistry 保证。工厂在 create 的调用线程内执行，config 以 const 引用传入，工厂若要修改须自行复制（内置工厂正是这样做的）。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 注册与创建

```cpp
#include "AI/neural_network/registry/optimizer_registry.h"

using AI::neural_network::registry::OptimizerRegistry;
using AI::neural_network::training::OptimizerConfig;
using AI::neural_network::training::Optimizer;
using AI::neural_network::training::OptimizerKind;

int main() {
    auto r = OptimizerRegistry::register_optimizer(
        "sgd",
        [](const OptimizerConfig& config) -> std::unique_ptr<Optimizer> {
            OptimizerConfig cfg = config;
            cfg.kind = OptimizerKind::SGD;
            return std::make_unique<Optimizer>(cfg);
        });
    if (!r.ok()) return 1;

    OptimizerConfig config;
    auto opt = OptimizerRegistry::create("sgd", config);
    return opt.ok() ? 0 : 1;
}
```

### 6.2 错误处理范式

```cpp
#include "AI/neural_network/registry/optimizer_registry.h"
#include "mylib/result.hpp"

std::shared_ptr<AI::neural_network::training::Optimizer>
create_optimizer_or_null(const std::string& name,
                         const AI::neural_network::training::OptimizerConfig& cfg) {
    auto opt = AI::neural_network::registry::OptimizerRegistry::create(name, cfg);
    if (!opt.ok()) {
        if (opt.error() == mylib::error_code::not_found) {
            // 先 ensure_built_in_registered() 或检查类型名
            return nullptr;
        }
        return nullptr;
    }
    return opt.value();
}
```

## 7. 常见问题

**Q：为什么 create 要传 config，兄弟注册表不用？**

优化器构造依赖学习率等运行参数，工厂签名带 `OptimizerConfig`；算子、损失、分配器的构造不带参数。TypeRegistry 的 creator 无参，所以本模块注册的是「工厂的工厂」。

**Q：config 会被注册的工厂改写吗？**

入参是 const 引用，工厂改不了调用方的 config。内置 sgd/adam/adamw 工厂复制一份再改 `kind`，调用方的 config 原样保留。

**Q：同一个类型名能创建多个优化器吗？**

可以。create 每次都调工厂新建实例，注册表只保存工厂。
