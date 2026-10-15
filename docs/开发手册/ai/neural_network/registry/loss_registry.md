# loss_registry

> 模块文件：include/AI/neural_network/registry/loss_registry.h（声明）+ src/AI/neural_network/registry/loss_registry.cpp（实现）
> 职责：损失函数全局注册表，基于 runtime::registry::TypeRegistry 提供损失工厂的注册、按名创建与类型查询。
> 交叉链接：[../README.md](../README.md)、[builtin_registry.md](./builtin_registry.md)、[loss_operators.md](./loss_operators.md)、[../core/loss.md](../core/loss.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

LossRegistry 托管 `LossBase` 派生类的工厂映射，供训练器按配置里的损失名创建损失对象。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 工厂注册与创建 | 本模块 | 类型名到 LossFactory 的映射 |
| 类型擦除容器 | runtime::registry::TypeRegistry | 存储后端，线程安全 |
| 内置损失登记 | [builtin_registry.md](./builtin_registry.md) | mse 等 8 种 |
| 具体损失实现 | [loss_operators.md](./loss_operators.md)、[../loss/yolov8_loss.md](../loss/yolov8_loss.md) | 本模块不涉及计算语义 |

设计要点：

1. 全静态接口，全局表由 `get_registry()` 的函数局部静态对象承载。
2. `LossFactory`（返回 `unique_ptr<LossBase>`）包装成 `shared_ptr<void>` 工厂存入 TypeRegistry，创建时静态转型回 `LossBase`。
3. 与 [operator_registry.md](./operator_registry.md) 同构，但没有布局元信息。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/registry/loss_registry.h"
```

头文件内部引入树：

```text
loss_registry.h
├── #include "mylib/result.hpp"
├── #include "runtime/registry/type_registry.hpp"
├── #include "AI/neural_network/core/loss.h"     → LossBase / LossFactory
└── #include <string> <memory> <vector> <functional>
```

实现文件追加引入 `runtime/registry/type_registry.hpp`。链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

| 类型 | 定义位置 | 说明 |
|---|---|---|
| LossRegistry | 本模块 | 静态注册表类 |
| LossFactory | include/AI/neural_network/core/loss.h | 返回 `std::unique_ptr<LossBase>` 的工厂 |

内置损失的类型名清单见 [builtin_registry.md](./builtin_registry.md) §3。

## 4. API 参考

### 4.1 get_registry

```cpp
static runtime::registry::TypeRegistry& get_registry();
```

返回全局 TypeRegistry 引用（函数局部静态，首次调用构造）。无失败分支。

### 4.2 register_loss

```cpp
static mylib::result<void> register_loss(const std::string& type,
                                         LossFactory factory);
```

| 参数 | 说明 |
|---|---|
| type | 损失类型名，如 `"mse"`、`"yolov8"` |
| factory | 返回 `unique_ptr<LossBase>` 的构造工厂 |

成功值：登记完成。失败值（转发 TypeRegistry）：

| 失败点 | 返回 |
|---|---|
| 类型名非法 | `invalid_argument` |
| 同名重复注册 | `already_exists` |

处理流程（与实现一致）：factory 包装为 `shared_ptr<void>` 工厂，调 `TypeRegistry::register_creator` 并返回结果。

### 4.3 create

```cpp
static mylib::result<std::shared_ptr<LossBase>> create(const std::string& type);
```

| 参数 | 说明 |
|---|---|
| type | 已注册的损失类型名 |

成功值：`shared_ptr<LossBase>` 新实例。失败值：

| 失败点 | 返回 |
|---|---|
| 类型未注册 | `not_found`（消息 `类型未注册: <type>`） |

处理流程（与实现一致）：`TypeRegistry::create` 失败原样转发；成功后 `static_pointer_cast<LossBase>` 返回。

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

### 5.1 错误码对照

| 错误码 | 触发点 |
|---|---|
| invalid_argument | TypeRegistry 拒绝非法类型名 |
| already_exists | 同名重复注册 |
| not_found | create 查不到类型 |
| （恒 success / bool） | get_registry、registered_types、is_registered 无错误分支 |

### 5.2 并发行为

线程安全由 TypeRegistry 保证，本模块不额外加锁。工厂函数体在 create 的调用线程内执行。

### 5.3 工厂生命周期

每次 `create` 都新建损失实例，实例之间不共享状态。注册的工厂对象本身长期存活于 TypeRegistry，直到进程结束。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 注册与创建

```cpp
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/registry/loss_operators.h"

using AI::neural_network::registry::LossRegistry;
using AI::neural_network::operators::MseLoss;

int main() {
    auto r = LossRegistry::register_loss(
        "mse",
        []() -> std::unique_ptr<AI::neural_network::LossBase> {
            return std::make_unique<MseLoss>();
        });
    if (!r.ok()) return 1;

    auto loss = LossRegistry::create("mse");
    return loss.ok() ? 0 : 1;
}
```

### 6.2 错误处理范式

```cpp
#include "AI/neural_network/registry/loss_registry.h"
#include "mylib/result.hpp"

std::shared_ptr<AI::neural_network::LossBase>
create_loss_or_null(const std::string& name) {
    auto loss = AI::neural_network::registry::LossRegistry::create(name);
    if (!loss.ok()) {
        if (loss.error() == mylib::error_code::not_found) {
            // 先 ensure_built_in_registered() 或检查类型名
            return nullptr;
        }
        return nullptr;
    }
    return loss.value();
}
```

## 7. 常见问题

**Q：yolov8 损失也在这张表里吗？**

是。类型名 `"yolov8"` 对应 `loss::Yolov8Loss`，在 [builtin_registry.md](./builtin_registry.md) 里与其他损失一起登记，但实现位于 [../loss/yolov8_loss.md](../loss/yolov8_loss.md)。

**Q：`create` 会缓存实例吗？**

不会。每次调用都执行工厂新建实例，多个调用方拿到的对象互不影响。

**Q：注册失败后怎么排查？**

`invalid_argument` 是类型名非法，`already_exists` 是重复注册。返回值必须检查，[builtin_registry.md](./builtin_registry.md) 的批量登记会丢弃这些返回值，手工注册时不要照抄该做法。
