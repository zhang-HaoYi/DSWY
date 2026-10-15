# version_router

> **模块文件**：`include/AI/neural_network/versioning/version_router.h` + `src/AI/neural_network/versioning/version_router.cpp`
> **职责**：版本路由器，提供 ModelVersion 比较器、版本到处理器工厂的注册与获取，以及从模型文件解析版本号。
> **相关手册**：[model_handler.md](./model_handler.md)、[v1_handler.md](./v1_handler.md)、[v2_handler.md](./v2_handler.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

VersionRouter 位于版本化模型链路的入口：先用 `parse_version` 从模型文件读出版本号，再用 `get_handler` 取到对应版本的 [model_handler.md](./model_handler.md) 实例。注册表是 `std::map<ModelVersion, HandlerFactory>`，比较按 major → minor → patch。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/versioning/version_router.h"
```

命名空间：`AI::neural_network::versioning`。

| 依赖 | 用途 |
|------|------|
| `core/config.h` | ModelVersion |
| `model_handler.h` | ModelHandler 抽象 |
| `nlohmann/json.hpp` | parse_version 的 JSON 解析（cpp 内，注意与项目自研 parser::json 不同） |
| `mylib/result.hpp` | mylib::result |

## 3. 类型定义

### 3.1 ModelVersionLess 与比较运算符

```cpp
struct ModelVersionLess {
    bool operator()(const ModelVersion& a, const ModelVersion& b) const;
};
inline bool operator<(const ModelVersion& a, const ModelVersion& b);
inline bool operator==(const ModelVersion& a, const ModelVersion& b);
```

比较顺序 major → minor → patch，可直接用作 std::map 的键比较器。

### 3.2 HandlerFactory

```cpp
using HandlerFactory =
    std::function<std::unique_ptr<ModelHandler>(const ModelVersion&)>;
```

工厂接受目标版本号，产出对应处理器（如 V1Handler / V2Handler）。

## 4. API 参考

```cpp
void register_handler(const ModelVersion& version, HandlerFactory factory);
mylib::result<std::unique_ptr<ModelHandler>> get_handler(const ModelVersion& version);
static mylib::result<ModelVersion> parse_version(const std::string& model_path);
```

| 方法 | 行为 |
|------|------|
| register_handler | 注册/覆盖该版本的工厂，无返回值 |
| get_handler | 查表并调工厂建处理器；查不到返回 not_found："未找到版本处理器" |
| parse_version | 打开模型 JSON 文件，读 `metadata.version` 字符串解析为三段版本号 |

## 5. 行为详解

### 5.1 错误码对照（parse_version）

| 条件 | error_code | message |
|------|-----------|---------|
| 文件打不开 | io_error | "无法打开模型文件: <path>" |
| JSON 解析抛异常 | parse_error | "JSON解析失败: <what>" |
| 版本段非数字 | parse_error | "版本号格式无效: <what>" |
| 版本段超出 int 范围 | parse_error | "版本号数值超出范围: <what>" |

get_handler 的失败分支只有 not_found（"未找到版本处理器"）。

### 5.2 版本串解析规则

`metadata.version` 是点分字符串，逐段 stoi：

| 输入 | 结果 |
|------|------|
| "1.2.3" | {1, 2, 3} |
| "1.2" | {1, 2, 0} |
| "1" | {1, 0, 0} |
| metadata 或 version 键缺失 | success {0, 0, 0}（静默默认） |
| "a.b.c" | parse_error "版本号格式无效" |

⚠️ 缺失版本键时返回 {0,0,0} 而不报错，调用方应把 0.0.0 当"未标注版本"处理而不是 V0 格式。

### 5.3 注册与获取的边界

- 同版本重复注册是静默覆盖（`handlers_[version] = factory`），后注册者生效。
- get_handler 不校验工厂返回值。⚠️ 工厂返回 nullptr 时 result 是 success 但携带空指针，调用方使用前需判空（对比 [../inference/post_processor.md](../inference/post_processor.md) 的注册表会对空工厂报 internal_error，两处约定不同）。
- 解析依赖 nlohmann::json 的 `get<std::string>`：⚠️ 若 version 值是数字而非字符串，该类型不匹配异常不在捕获范围内（现有 try/catch 只包 stoi），可能向外抛出。模型文件的 version 请保持字符串写法 `"version": "1.0.0"`。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 注册处理器并按文件路由

```cpp
#include "AI/neural_network/versioning/version_router.h"
#include "AI/neural_network/versioning/v2_handler.h"

#include <cstdio>

using namespace AI::neural_network;
using namespace AI::neural_network::versioning;

void route(const std::string& model_path) {
    VersionRouter router;
    router.register_handler(ModelVersion{2, 0, 0},
        [](const ModelVersion& v) -> std::unique_ptr<ModelHandler> {
            return std::make_unique<V2Handler>(v);
        });

    auto ver = VersionRouter::parse_version(model_path);
    if (!ver.ok()) {
        std::printf("版本解析失败: %s\n", ver.error_string().c_str());
        return;
    }
    auto handler = router.get_handler(ver.value());
    if (!handler.ok() || !handler.value()) return;
    // handler.value()->load(model_path)
}
```

## 7. 常见问题

**Q：模型文件没有 metadata.version 会报错吗？**
A：不会，返回 success 且版本 {0,0,0}。需要严格校验时先检查文件内容再调用。

**Q：注册了 1.0.0，请求 1.0.1 会命中吗？**
A：不会。map 按三段精确匹配，不存在"最近版本"回退。要支持版本范围需在工厂或路由层自行扩展。

**Q：parse_version 能解析 ONNX 文件吗？**
A：不能，它按 JSON 读取（nlohmann）。标准 ONNX 是二进制 protobuf，需要版本信息时从 metadata_props 取（[checkpoint_io.md §5.4](./checkpoint_io.md)）。

**Q：为什么和 PostProcessorRegistry 的空工厂处理不一样？**
A：本模块是轻量 map 包装，没有对工厂返回值做防御。使用时判空即可；两处约定差异已在 §5.3 注明。
