# operator_registry

> 模块文件：include/AI/neural_network/registry/operator_registry.h（声明）+ src/AI/neural_network/registry/operator_registry.cpp（实现）
> 职责：算子全局注册表，基于 runtime::registry::TypeRegistry 做类型擦除存储，提供算子工厂的注册、按名创建、类型查询与布局元信息查询。
> 交叉链接：[../README.md](../README.md)、[../core/operator.md](../core/operator.md)、[../core/layout.md](../core/layout.md)、[builtin_registry.md](./builtin_registry.md)、[../operators/composite_operator.md](../operators/composite_operator.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

OperatorRegistry 是算子层的插件化入口，网络构建方按类型名创建算子，注册方在 [builtin_registry.md](./builtin_registry.md) 里集中登记内置算子工厂。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 工厂注册与创建 | 本模块 | 类型名到工厂的映射 |
| 布局元信息 | 本模块 | 注册时声明 LayoutKind，注册表为唯一可信来源 |
| 类型擦除容器 | runtime::registry::TypeRegistry | 本模块的存储后端 |
| 内置算子登记 | [builtin_registry.md](./builtin_registry.md) | 具体算子的注册调用 |
| create_sub 链 | [../operators/composite_operator.md](../operators/composite_operator.md) | 复合算子经本表构造子算子 |

设计要点：

1. 全部接口是静态成员，实例由 `get_registry()` 内的函数局部静态对象承载，首次调用时构造。
2. 注册工厂返回 `std::unique_ptr<OperatorBase>`（`OperatorFactory`），内部包装成 TypeRegistry 需要的 `shared_ptr<void>` 工厂，创建时再 `static_pointer_cast` 回 `OperatorBase`。
3. 布局声明是注册时的硬约束元信息，单独存一张 `unordered_map`，由独立互斥锁保护。
4. 无布局声明的注册回退为 `LayoutKind::image`。

> ⚠️ src/AI/neural_network/operators/operator_registry.cpp 是旧 API 的遗留文件（`instance()` 单例、`unique_ptr` 创建、`has_operator`/`clear`），与当前头文件签名不匹配，且未被 src/AI/neural_network/CMakeLists.txt 收录（构建只列 registry/operator_registry.cpp）。以 registry/ 下的实现为准。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/registry/operator_registry.h"
```

头文件内部引入树：

```text
operator_registry.h
├── #include "mylib/result.hpp"                        → mylib::result / error_code
├── #include "runtime/registry/type_registry.hpp"      → TypeRegistry
├── #include "AI/neural_network/core/operator.h"       → OperatorBase / OperatorFactory
├── #include "AI/neural_network/core/layout.h"         → LayoutKind
└── #include <string> <memory> <vector> <functional>
```

实现文件追加引入：

```text
operator_registry.cpp
├── #include "runtime/registry/type_registry.hpp"
└── #include <mutex> <unordered_map>
```

链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

本模块只定义 `OperatorRegistry` 静态类。依赖的两个外部类型：

| 类型 | 定义位置 | 说明 |
|---|---|---|
| OperatorFactory | include/AI/neural_network/core/operator.h | 返回 `std::unique_ptr<OperatorBase>` 的工厂函数 |
| LayoutKind | include/AI/neural_network/core/layout.h | 布局枚举，image 为缺省值 |

实现内部的两个文件级静态（非公开 API）：

| 对象 | 类型 | 说明 |
|---|---|---|
| layout_mutex() | `std::mutex&` | 保护布局映射 |
| layout_map() | `std::unordered_map<std::string, LayoutKind>&` | 类型名到布局的映射 |

## 4. API 参考

### 4.1 get_registry

```cpp
static runtime::registry::TypeRegistry& get_registry();
```

无参数。返回全局 TypeRegistry 引用（函数局部静态，首次调用构造）。无失败分支。

### 4.2 register_operator

```cpp
static mylib::result<void> register_operator(const std::string& type,
                                             OperatorFactory factory);
static mylib::result<void> register_operator(const std::string& type,
                                             OperatorFactory factory,
                                             LayoutKind layout);
```

| 参数 | 说明 |
|---|---|
| type | 算子类型名，如 `"conv2d"`、`"max_pool2d"` |
| factory | 返回 `unique_ptr<OperatorBase>` 的构造工厂 |
| layout | 注册时声明的布局；两参重载缺省为 `LayoutKind::image` |

成功值：工厂与布局登记完成。失败值（转发 TypeRegistry 的错误码）：

| 失败点 | 返回 |
|---|---|
| 类型名非法（TypeRegistry 判定为空名等） | `invalid_argument` |
| 同名类型重复注册 | `already_exists` |

处理流程（与实现一致）：

1. 两参重载转发到三参重载，layout 传 `LayoutKind::image`。
2. 把 `OperatorFactory` 包装为返回 `shared_ptr<void>` 的工厂（内部 `ptr.release()` 转 shared_ptr）。
3. 调 `TypeRegistry::register_creator`；成功后加锁把 `type → layout` 写入 `layout_map()`。
4. 返回 TypeRegistry 的结果。

> ⚠️ 注册失败时不写布局映射，但布局映射与工厂表是两套存储。先注册失败（如重复名）再 `get_layout` 拿到的是第一次注册时声明的布局。

### 4.3 create

```cpp
static mylib::result<std::shared_ptr<OperatorBase>> create(const std::string& type);
```

| 参数 | 说明 |
|---|---|
| type | 已注册的算子类型名 |

成功值：`shared_ptr<OperatorBase>` 新实例。失败值：

| 失败点 | 返回 |
|---|---|
| 类型未注册 | `not_found`（消息为 `类型未注册: <type>`，源自 TypeRegistry） |

处理流程（与实现一致）：

1. 调 `TypeRegistry::create(type)`，失败时原样转发错误码与消息。
2. 成功时把 `shared_ptr<void>` 静态转型为 `shared_ptr<OperatorBase>` 返回。

工厂内部抛出的异常不在本层捕获，会沿调用栈传播（本仓库工厂实现均不抛）。

### 4.4 registered_types

```cpp
static std::vector<std::string> registered_types();
```

无参数。返回当前全部已注册类型名（顺序为 TypeRegistry 的枚举顺序，不保证与注册顺序一致）。无失败分支。

### 4.5 is_registered

```cpp
static bool is_registered(const std::string& type);
```

| 参数 | 说明 |
|---|---|
| type | 类型名 |

返回 true 表示已注册，false 表示未注册。无失败分支。

### 4.6 get_layout

```cpp
static mylib::result<LayoutKind> get_layout(const std::string& type);
```

| 参数 | 说明 |
|---|---|
| type | 类型名 |

成功值：注册时声明的布局；未登记过布局的类型返回 `LayoutKind::image`。无失败分支（恒返回 success）。

> ⚠️ 对完全未注册的类型调用 `get_layout` 也返回 `success(image)`，不会报 `not_found`。需要区分「已注册的 image 算子」与「根本没注册」时，先调 `is_registered`。

## 5. 行为详解

### 5.1 错误码对照

| 错误码 | 触发点 |
|---|---|
| invalid_argument | TypeRegistry 拒绝非法类型名 |
| already_exists | 同名类型重复注册 |
| not_found | create 查不到类型 |
| （恒 success） | get_layout、registered_types、is_registered 无错误分支 |

### 5.2 并发行为

| 资源 | 保护方式 |
|---|---|
| TypeRegistry 工厂表 | TypeRegistry 自身线程安全（头文件设计约束） |
| layout_map | 独立 `std::mutex`，写（register_operator）与读（get_layout）都加锁 |

### 5.3 布局元信息语义

布局在注册时定稿，创建与查询都以注册表为唯一可信来源。`get_layout` 的返回值供网络构建方决定张量布局与插入布局转换算子（见 [../operators/layout_adaptor_operator.md](../operators/layout_adaptor_operator.md)）。两参注册的缺省 image 覆盖了历史行为，新增显式布局的算子一律用三参重载。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 注册与创建

```cpp
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/operators/pooling_operator.h"

using AI::neural_network::registry::OperatorRegistry;
using AI::neural_network::operators::MaxPoolOperator;
using AI::neural_network::LayoutKind;

int main() {
    // 注册工厂，显式声明 image 布局
    auto r = OperatorRegistry::register_operator(
        "max_pool2d",
        []() -> std::unique_ptr<AI::neural_network::OperatorBase> {
            return std::make_unique<MaxPoolOperator>();
        },
        LayoutKind::image);
    if (!r.ok()) return 1;                  // already_exists 等

    auto op = OperatorRegistry::create("max_pool2d");
    if (!op.ok()) return 1;                 // not_found

    return op.value()->type() == "max_pool2d" ? 0 : 1;
}
```

### 6.2 查询与布局

```cpp
#include "AI/neural_network/registry/operator_registry.h"

using AI::neural_network::registry::OperatorRegistry;

bool check(const std::string& name) {
    if (!OperatorRegistry::is_registered(name)) return false;
    auto lay = OperatorRegistry::get_layout(name);   // 恒 success
    return lay.ok();
}
```

### 6.3 错误处理范式

```cpp
#include "AI/neural_network/registry/operator_registry.h"
#include "mylib/result.hpp"

std::shared_ptr<AI::neural_network::OperatorBase>
create_or_null(const std::string& name) {
    auto op = OperatorRegistry::create(name);
    if (!op.ok()) {
        switch (op.error()) {
            case mylib::error_code::not_found:
                // 先走 builtin_registry 注册或检查类型名拼写
                return nullptr;
            case mylib::error_code::invalid_argument:
                return nullptr;
            default:
                return nullptr;
        }
    }
    return op.value();
}
```

## 7. 常见问题

**Q：重复注册同一类型会覆盖旧工厂吗？**

不会。TypeRegistry 对已存在的名字返回 `already_exists`，注册表不写入新工厂，布局映射也保持第一次注册的值。

**Q：`create` 返回的是 shared_ptr，工厂却是 unique_ptr，转换在哪发生？**

注册时把 `OperatorFactory` 包装成返回 `shared_ptr<void>` 的 lambda（`unique_ptr::release()` 转 shared_ptr），创建时 `static_pointer_cast<OperatorBase>` 转回。调用方拿到的 `shared_ptr` 语义与 TypeRegistry 一致。

**Q：`get_layout` 对未注册类型返回什么？**

返回 `success(LayoutKind::image)`，不报错。判断类型是否存在要用 `is_registered` 或直接 `create`。

**Q：src/AI/neural_network/operators/operator_registry.cpp 要用吗？**

不要。它是旧 API 遗留文件，未进 CMakeLists 构建，与当前头文件签名不匹配。构建收录的是 src/AI/neural_network/registry/operator_registry.cpp。
