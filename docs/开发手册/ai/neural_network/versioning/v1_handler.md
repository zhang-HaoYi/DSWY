# v1_handler

> **模块文件**：`include/AI/neural_network/versioning/v1_handler.h` + `src/AI/neural_network/versioning/v1_handler.cpp`
> **职责**：V1 版本模型处理器，接口已定义、实现预留，load/save/convert_to 当前全部返回 unsupported。
> **相关手册**：[model_handler.md](./model_handler.md)、[v2_handler.md](./v2_handler.md)、[version_router.md](./version_router.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

V1Handler 是 [model_handler.md](./model_handler.md) 抽象接口的第一个实现占位，面向 V1 格式模型文件。当前状态是预留接口：三个方法都返回 `unsupported` 错误，没有实际的读写逻辑。它的存在价值是把版本路由的槽位先占住，V1 格式语义确定后在原接口下补实现。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/versioning/v1_handler.h"
```

命名空间：`AI::neural_network::versioning`。依赖 `core/config.h`（ModelVersion）、`core/network.h`（Network）、`mylib/result.hpp`。

## 3. 类型定义

无独立类型。私有成员 `ModelVersion version_` 记录构造时注入的版本号，当前实现未使用。

## 4. API 参考

```cpp
class V1Handler : public ModelHandler {
public:
    explicit V1Handler(const ModelVersion& version);
    ~V1Handler() override = default;

    mylib::result<std::unique_ptr<Network>> load(const std::string& model_path) override;
    mylib::result<void> save(const Network& network, const std::string& model_path) override;
    mylib::result<std::unique_ptr<ModelHandler>> convert_to(
        const ModelVersion& target_version) override;
};
```

| 方法 | 当前行为 |
|------|---------|
| 构造 | 存下 version，无其他动作 |
| load | failure(unsupported, "V1格式加载未实现")，不读 model_path |
| save | failure(unsupported, "V1格式保存未实现")，不写 model_path |
| convert_to | failure(unsupported, "版本转换未实现")，忽略 target_version |

## 5. 行为详解

### 5.1 错误码对照

| 出口 | error_code | message |
|------|-----------|---------|
| load | unsupported | "V1格式加载未实现" |
| save | unsupported | "V1格式保存未实现" |
| convert_to | unsupported | "版本转换未实现" |

三个失败分支都是无条件返回，不做文件检查，也不区分参数好坏。调用方不能把成功当作可能结果处理。

### 5.2 与 V2Handler 的差异

V2Handler 的 convert_to 对目标 major==2 会返回新处理器实例（自身转换可用），V1Handler 的 convert_to 连自身转换也没有。两者 load/save 都是占位。对照见 [v2_handler.md](./v2_handler.md)。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 检测到未实现的处理

```cpp
#include "AI/neural_network/versioning/v1_handler.h"

#include <cstdio>

using namespace AI::neural_network;
using namespace AI::neural_network::versioning;

void try_load(const std::string& path) {
    V1Handler handler(ModelVersion{1, 0, 0});
    auto res = handler.load(path);
    if (!res.ok()) {
        // 当前恒走到这里：unsupported / "V1格式加载未实现"
        std::printf("load 不可用: %s\n", res.error_string().c_str());
    }
}
```

## 7. 常见问题

**Q：V1 格式文件现在能读吗？**
A：不能。load 恒返回 unsupported。需要回读权重的场景走 [checkpoint_io.md](./checkpoint_io.md) 的多格式通道。

**Q：接口补齐时需要改调用方吗？**
A：不需要。三个方法签名是 [model_handler.md](./model_handler.md) 定义的稳定接口，实现补齐后错误分支自然消失，调用方按 result 判断的代码不变。
