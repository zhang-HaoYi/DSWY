# v2_handler

> **模块文件**：`include/AI/neural_network/versioning/v2_handler.h` + `src/AI/neural_network/versioning/v2_handler.cpp`
> **职责**：V2 版本模型处理器（基于 JSON 配置），load 依赖 NetworkBuilder 待集成，save 预留，convert_to 支持转换到 major==2 的自身版本。
> **相关手册**：[model_handler.md](./model_handler.md)、[v1_handler.md](./v1_handler.md)、[version_router.md](./version_router.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

V2Handler 面向 V2 格式（JSON 配置驱动的模型文件），是 [model_handler.md](./model_handler.md) 的第二个实现。设计上 load 应经 NetworkBuilder 从 JSON 配置构建网络，该依赖尚未集成，因此当前三个方法里只有 convert_to 的自身转换分支是可用的。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/versioning/v2_handler.h"
```

命名空间：`AI::neural_network::versioning`。依赖 `core/config.h`（ModelVersion）、`core/network.h`（Network）、`mylib/result.hpp`。load 的目标依赖 NetworkBuilder::from_config（规划中）。

## 3. 类型定义

无独立类型。私有成员 `ModelVersion version_` 记录构造时注入的版本号。

## 4. API 参考

```cpp
class V2Handler : public ModelHandler {
public:
    explicit V2Handler(const ModelVersion& version);
    ~V2Handler() override = default;

    mylib::result<std::unique_ptr<Network>> load(const std::string& model_path) override;
    mylib::result<void> save(const Network& network, const std::string& model_path) override;
    mylib::result<std::unique_ptr<ModelHandler>> convert_to(
        const ModelVersion& target_version) override;
};
```

| 方法 | 当前行为 |
|------|---------|
| 构造 | 存下 version，无其他动作 |
| load | failure(unsupported, "V2格式加载依赖 NetworkBuilder，待集成")，不读 model_path |
| save | failure(unsupported, "V2格式保存未实现")，不写 model_path |
| convert_to | target_version.major==2 时 success，返回 `make_unique<V2Handler>(target_version)`；否则 failure(unsupported, "版本转换未实现") |

## 5. 行为详解

### 5.1 错误码对照

| 出口 | 条件 | error_code | message |
|------|------|-----------|---------|
| load | 恒 | unsupported | "V2格式加载依赖 NetworkBuilder，待集成" |
| save | 恒 | unsupported | "V2格式保存未实现" |
| convert_to | target.major != 2 | unsupported | "版本转换未实现" |
| convert_to | target.major == 2 | 无 | success（返回新 V2Handler） |

### 5.2 convert_to 的语义边界

目标 major 为 2 时返回的是携带 target_version 的新 V2Handler 实例，minor/patch 差异不做数据迁移检查。返回的处理器再调 load/save 仍会落到未实现分支，因此"转换成功"目前只表示拿到了正确版本的处理器，不表示模型数据已转换。跨 major（2→1）直接 unsupported。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 自版本转换

```cpp
#include "AI/neural_network/versioning/v2_handler.h"

#include <cstdio>

using namespace AI::neural_network;
using namespace AI::neural_network::versioning;

void convert_self() {
    V2Handler handler(ModelVersion{2, 0, 0});
    auto res = handler.convert_to(ModelVersion{2, 1, 0});
    if (res.ok()) {
        // 拿到 V2Handler{2,1,0}；其 load/save 仍是未实现分支
        std::printf("已获得目标版本处理器\n");
    } else {
        std::printf("转换不可用: %s\n", res.error_string().c_str());
    }
}
```

## 7. 常见问题

**Q：V2 的 JSON 模型文件现在能加载吗？**
A：不能，load 等 NetworkBuilder::from_config 集成。当前需要建网络的场景走 NetworkConfig + DAGBuilder（[../training/dag_trainer.md](../training/dag_trainer.md) 的 build 流程）。

**Q：convert_to 返回成功后能直接存模型吗？**
A：不能，save 仍是占位。转换链路完整可用需要等 load/save 实现补齐。

**Q：和 V1Handler 相比多了什么？**
A：convert_to 支持目标 major==2 的自身转换分支，其余行为一致（load/save 占位）。对照见 [v1_handler.md](./v1_handler.md)。
