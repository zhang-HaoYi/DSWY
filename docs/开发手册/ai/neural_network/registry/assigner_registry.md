# assigner_registry

> 模块文件：include/AI/neural_network/registry/assigner_registry.h（声明）+ src/AI/neural_network/registry/assigner_registry.cpp（实现）
> 职责：目标分配器全局注册表，基于 runtime::registry::TypeRegistry 提供分配器工厂的注册、按名创建与类型查询。
> 交叉链接：[../README.md](../README.md)、[builtin_registry.md](./builtin_registry.md)、[../training/assigner.md](../training/assigner.md)、[../training/task_aligned_assigner.md](../training/task_aligned_assigner.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

AssignerRegistry 是训练侧目标分配器（Assigner）的插件化入口，与 [operator_registry.md](./operator_registry.md) 同构，只是托管的基类换成 `training::AssignerBase`。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 工厂注册与创建 | 本模块 | 类型名到 AssignerFactory 的映射 |
| 类型擦除容器 | runtime::registry::TypeRegistry | 存储后端，线程安全 |
| 内置分配器登记 | [builtin_registry.md](./builtin_registry.md) | `task_aligned` 与 `cqglw_taa` |
| 分配语义 | [../training/assigner.md](../training/assigner.md) 及具体实现 | 本模块不涉及 |

设计要点：

1. 全静态接口，全局表由 `get_registry()` 的函数局部静态对象承载。
2. `AssignerFactory`（返回 `unique_ptr<AssignerBase>`）包装成 TypeRegistry 需要的 `shared_ptr<void>` 工厂，创建时 `static_pointer_cast` 转回。
3. 与 loss_registry 的同名查询接口命名不同：这里是 `has_assigner`，不是 `is_registered`。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/registry/assigner_registry.h"
```

头文件内部引入树：

```text
assigner_registry.h
├── #include "mylib/result.hpp"
├── #include "runtime/registry/type_registry.hpp"
├── #include "AI/neural_network/training/assigner.h"   → AssignerBase / AssignerFactory
└── #include <string> <memory> <vector> <functional>
```

实现文件追加引入 `runtime/registry/type_registry.hpp`。链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

| 类型 | 定义位置 | 说明 |
|---|---|---|
| AssignerRegistry | 本模块 | 静态注册表类 |
| AssignerFactory | include/AI/neural_network/training/assigner.h | 返回 `std::unique_ptr<training::AssignerBase>` 的工厂 |

## 4. API 参考

### 4.1 get_registry

```cpp
static runtime::registry::TypeRegistry& get_registry();
```

返回全局 TypeRegistry 引用（函数局部静态，首次调用构造）。无失败分支。

### 4.2 register_assigner

```cpp
static mylib::result<void> register_assigner(const std::string& type,
                                             training::AssignerFactory factory);
```

| 参数 | 说明 |
|---|---|
| type | 分配器类型名，如 `"task_aligned"` |
| factory | 返回 `unique_ptr<AssignerBase>` 的构造工厂 |

成功值：登记完成。失败值（转发 TypeRegistry）：

| 失败点 | 返回 |
|---|---|
| 类型名非法 | `invalid_argument` |
| 同名重复注册 | `already_exists` |

处理流程（与实现一致）：把 factory 包装为返回 `shared_ptr<void>` 的 lambda（内部 `ptr.release()` 转 shared_ptr），调 `TypeRegistry::register_creator` 并返回结果。

### 4.3 create

```cpp
static mylib::result<std::shared_ptr<training::AssignerBase>> create(const std::string& type);
```

| 参数 | 说明 |
|---|---|
| type | 已注册的分配器类型名 |

成功值：`shared_ptr<training::AssignerBase>` 新实例。失败值：

| 失败点 | 返回 |
|---|---|
| 类型未注册 | `not_found`（消息 `类型未注册: <type>`） |

处理流程（与实现一致）：`TypeRegistry::create` 失败原样转发错误；成功后 `static_pointer_cast<AssignerBase>` 返回。

### 4.4 has_assigner

```cpp
static bool has_assigner(const std::string& type);
```

返回 true 表示已注册。无失败分支。

### 4.5 registered_types

```cpp
static std::vector<std::string> registered_types();
```

返回全部已注册类型名（顺序不保证）。无失败分支。

## 5. 行为详解

### 5.1 错误码对照

| 错误码 | 触发点 |
|---|---|
| invalid_argument | TypeRegistry 拒绝非法类型名 |
| already_exists | 同名重复注册 |
| not_found | create 查不到类型 |
| （恒 success / bool） | get_registry、has_assigner、registered_types 无错误分支 |

### 5.2 并发行为

注册、创建与查询都在 TypeRegistry 自身的线程安全约束下执行，本模块不额外加锁。工厂函数体在 create 调用线程内执行，工厂实现的线程安全由具体分配器负责。

### 5.3 与兄弟注册表的差异

| 注册表 | 查询接口 | 创建签名 |
|---|---|---|
| 本模块 | `has_assigner` | `create(type)` |
| [loss_registry.md](./loss_registry.md) | `is_registered` | `create(type)` |
| [optimizer_registry.md](./optimizer_registry.md) | `is_registered` | `create(type, config)` |
| [operator_registry.md](./operator_registry.md) | `is_registered` | `create(type)`，另有布局查询 |

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 注册与创建

```cpp
#include "AI/neural_network/registry/assigner_registry.h"
#include "AI/neural_network/training/task_aligned_assigner.h"

using AI::neural_network::registry::AssignerRegistry;
using AI::neural_network::training::TaskAlignedAssigner;

int main() {
    auto r = AssignerRegistry::register_assigner(
        "task_aligned",
        []() -> std::unique_ptr<AI::neural_network::training::AssignerBase> {
            return std::make_unique<TaskAlignedAssigner>();
        });
    if (!r.ok()) return 1;

    auto a = AssignerRegistry::create("task_aligned");
    return a.ok() ? 0 : 1;
}
```

### 6.2 查询

```cpp
#include "AI/neural_network/registry/assigner_registry.h"

bool has_tal() {
    return AI::neural_network::registry::AssignerRegistry::has_assigner("cqglw_taa");
}
```

## 7. 常见问题

**Q：查询接口为什么叫 `has_assigner` 而不是 `is_registered`？**

四个注册表的接口命名不完全统一，本模块用 `has_assigner`，loss/optimizer/operator 用 `is_registered`。调用时按各自头文件为准。

**Q：重复注册会覆盖吗？**

不会。TypeRegistry 返回 `already_exists`，保留先注册的工厂。

**Q：内置分配器在哪里登记？**

在 [builtin_registry.md](./builtin_registry.md) 的 `ensure_built_in_registered()` 里，类型名 `task_aligned` 与 `cqglw_taa`。
