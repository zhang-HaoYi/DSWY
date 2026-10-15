# model_handler

> **模块文件**：`include/AI/neural_network/versioning/model_handler.h`（header-only 抽象接口，无对应 cpp）
> **职责**：模型处理器抽象基类，定义版本化模型的加载、保存、版本转换统一接口，由 V1Handler / V2Handler 等按版本实现。
> **相关手册**：[v1_handler.md](./v1_handler.md)、[v2_handler.md](./v2_handler.md)、[version_router.md](./version_router.md)、[checkpoint_io.md](./checkpoint_io.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

ModelHandler 是版本化模型文件的抽象入口。它面向"整个 Network 的存取与跨版本转换"，与 [checkpoint_io.md](./checkpoint_io.md) 的"算子权重存取"是两个层次：CheckpointIO 不理解结构只搬权重，ModelHandler 要产出完整的 Network 实例。

工作链路：[version_router.md](./version_router.md) 解析模型文件里的版本号，按版本取出对应 handler，再由 handler 执行 load/save/convert_to。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/versioning/model_handler.h"
```

命名空间：`AI::neural_network::versioning`。

| 依赖 | 用途 |
|------|------|
| `core/config.h` | ModelVersion（major/minor/patch） |
| `core/network.h` | Network 类型 |
| `mylib/result.hpp` | mylib::result |

## 3. 类型定义

本模块只有抽象类 ModelHandler，无其他类型。返回的 `std::unique_ptr<Network>` 由调用方持有，`std::unique_ptr<ModelHandler>` 是 convert_to 产出的目标版本处理器。

## 4. API 参考

```cpp
class ModelHandler {
public:
    virtual ~ModelHandler() = default;

    virtual mylib::result<std::unique_ptr<Network>> load(
        const std::string& model_path) = 0;

    virtual mylib::result<void> save(
        const Network& network, const std::string& model_path) = 0;

    virtual mylib::result<std::unique_ptr<ModelHandler>> convert_to(
        const ModelVersion& target_version) = 0;
};
```

| 方法 | 语义 |
|------|------|
| load | 从 model_path 读入本版本格式的模型文件，返回构建好的 Network |
| save | 把 Network 按本版本格式写到 model_path |
| convert_to | 转换到 target_version，返回目标版本的处理器实例 |

## 5. 行为详解

### 5.1 错误码对照

抽象接口本身不定义错误码，由实现类决定。当前两个实现的失败分支：

| 实现 | 出口 | error_code | message |
|------|------|-----------|---------|
| V1Handler | load/save/convert_to | unsupported | "V1格式加载未实现" / "V1格式保存未实现" / "版本转换未实现" |
| V2Handler | load/save | unsupported | "V2格式加载依赖 NetworkBuilder，待集成" / "V2格式保存未实现" |
| V2Handler | convert_to（目标 major==2） | 无 | success，返回新 V2Handler |
| V2Handler | convert_to（其他） | unsupported | "版本转换未实现" |

### 5.2 实现约定

- 实现类持有一个 ModelVersion 成员记录自身版本，构造时注入。
- 所有方法走 mylib::result，不抛异常，失败信息可经 error_string() 获取。
- convert_to 返回的是"目标版本的处理器"，不是转换后的模型；拿到处理器后再走它的 load/save 执行实际转换。当前实现尚未提供数据迁移能力。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 经路由器获取处理器并加载

```cpp
#include "AI/neural_network/versioning/version_router.h"
#include "AI/neural_network/versioning/v2_handler.h"

#include <memory>

using namespace AI::neural_network::versioning;

std::unique_ptr<Network> load_any(VersionRouter& router,
                                  const std::string& path) {
    auto ver = VersionRouter::parse_version(path);
    if (!ver.ok()) return nullptr;

    auto handler = router.get_handler(ver.value());
    if (!handler.ok()) return nullptr;

    auto net = handler.value()->load(path);
    return net.ok() ? std::move(net.value()) : nullptr;
}
```

## 7. 常见问题

**Q：load 和 CheckpointIO::load_into 用哪个？**
A：两层不同的事。load 要从模型文件构建整个 Network（结构+权重）；load_into 只把权重回填进已建好的算子链。当前 V1/V2 的 load 还是预留接口，实际权重回读走 [checkpoint_io.md](./checkpoint_io.md)。

**Q：为什么 convert_to 返回处理器而不是模型？**
A：接口设计成"先取目标版本处理器，再由它读写"，转换的数据通路由目标处理器实现。目前 V2Handler 只支持转换到自身版本（major==2）并返回新实例，其他转换未实现。

**Q：实现类能被工厂创建吗？**
A：可以，[version_router.md](./version_router.md) 的 HandlerFactory 就是 `std::function<std::unique_ptr<ModelHandler>(const ModelVersion&)>`，注册后按版本取用。
