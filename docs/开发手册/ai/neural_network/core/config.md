# config

> 模块文件：声明 `include/AI/neural_network/core/config.h`（纯数据结构与解析器声明，无对应 `.cpp`）
> 职责：网络配置结构（连接、算子列表、损失、数据集）与 `ConfigParser` 声明、模型版本结构。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[operator.md](./operator.md)、[loss.md](./loss.md)、[../config/config_parser.md](../config/config_parser.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

配置是网络构建的输入：算子列表定义节点，`connections` 定义边，损失与数据集配置分别供训练器和数据集注册表消费。本头只放数据结构与接口声明，解析实现见 [../config/config_parser.md](../config/config_parser.md)。

| 与相邻模块的关系 | 说明 |
|---|---|
| [operator.md](./operator.md) | `NetworkConfig::operators` 元素类型是 `OperatorConfig` |
| [loss.md](./loss.md) | `NetworkConfig::loss` 类型是 `LossConfig` |
| [../config/config_parser.md](../config/config_parser.md) | `ConfigParser` 的实现，JSON 字段映射规则在该手册 |
| [../runtime/dag_builder.md](../runtime/dag_builder.md) | `connections` 与 `operator_fusion` 供 DAG 构建器消费 |
| [../versioning/version_router.md](../versioning/version_router.md) | `ModelVersion` 供版本路由使用 |

设计要点：

1. 连接引用的是算子 `name` 字段而不是 `type`；`input`、`output` 是保留端点节点。
2. `input_index` 支持多输入算子的输入位次，`-1` 表示按出现顺序自动分配。
3. 算子融合开关 `operator_fusion` 默认开启，由 DAG 构建器的融合 pass 消费。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/core/config.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| `<string>` `<vector>` `<map>` `<any>` | 标准库 | 字段类型 |
| [operator.md](./operator.md) | 本分支模块 | `OperatorConfig` |
| [loss.md](./loss.md) | 本分支模块 | `LossConfig` |
| `mylib/result.hpp` | 基础库 | `ConfigParser` 返回值包装 |
| `mylib_ai_neural_network` | 链接目标 | `src/AI/neural_network/CMakeLists.txt` 中的静态库目标 |

## 3. 类型定义

### 3.1 `data::DatasetConfig`

命名空间 `AI::neural_network::data`。

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `type` | `std::string` | `"ndjson"` | 数据集类型（ndjson / coco） |
| `fallback` | `std::vector<std::string>` | 空 | 回退类型列表，主类型失败时依次尝试 |
| `path` | `std::string` | 空 | 数据集文件路径（NDJSON 或 COCO JSON） |
| `images_dir` | `std::string` | 空 | 图像目录 |
| `img_size` | `int` | `1024` | letterbox 目标尺寸 |
| `cache_size` | `int` | `8` | LRU 缓存容量 |
| `download_images` | `bool` | `true` | 是否自动下载图像 |

### 3.2 `struct Connection`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `from` | `std::string` | 空 | 源节点名称 |
| `to` | `std::string` | 空 | 目标节点名称 |
| `input_index` | `int` | `-1` | 多输入时的输入索引，`-1` = 自动按出现顺序 |

### 3.3 `struct NetworkConfig`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | 空 | 网络名称 |
| `version` | `std::string` | 空 | 网络版本 |
| `operators` | `std::vector<OperatorConfig>` | 空 | 算子配置列表 |
| `connections` | `std::vector<Connection>` | 空 | 连接配置 |
| `loss` | `LossConfig` | 默认构造 | 损失函数配置 |
| `dataset` | `data::DatasetConfig` | 默认构造 | 数据集配置 |
| `operator_fusion` | `bool` | `true` | 是否启用算子自动融合 pass；关闭则保留原始独立算子，供训练态走各自 GPU forward+backward |

### 3.4 `struct ModelVersion`

| 字段 | 类型 | 说明 |
|---|---|---|
| `major` | `int` | 主版本号，无默认值（聚合初始化） |
| `minor` | `int` | 次版本号 |
| `patch` | `int` | 修订号 |

## 4. API 参考

### 4.1 `ConfigParser`

```cpp
class ConfigParser {
public:
    static mylib::result<NetworkConfig> parse_network(const std::string& config_path);
    static mylib::result<NetworkConfig> parse_json(const std::string& json_str);
    static mylib::result<void> validate(const NetworkConfig& config);
};
```

声明在本头，实现在 `src/AI/neural_network/config/config_parser.cpp`。三个静态接口的完整行为、JSON 字段映射与错误消息见 [../config/config_parser.md](../config/config_parser.md) §4。

| 接口 | 一句话语义 |
|---|---|
| `parse_network` | 从文件路径读 JSON 并转成 `NetworkConfig` |
| `parse_json` | 从 JSON 字符串转成 `NetworkConfig` |
| `validate` | 校验名称、算子注册与连接合法性 |

## 5. 行为详解

| 约定 | 说明 |
|---|---|
| JSON 覆盖范围 | `name`、`version`、`operators`、`connections`、`loss`、`dataset` 六段有 JSON 映射 |
| 无 JSON 映射的字段 | `operator_fusion`、`OperatorConfig::bias_init_value`、`has_bias_init` 不从 JSON 读取，保持默认值，只能在代码里改 |
| 连接引用 | 用算子 `name`；`input`、`output` 为保留端点 |
| 异常 | 全部接口返回 `mylib::result`，解析器内部捕获 nlohmann 异常 |

> ⚠️ `connections` 引用 `name` 而不是 `type`。算子没有 `name` 时无法被连接引用，DAG 构建与校验都会失败。

## 6. 完整示例

构造一份内存配置并校验：

```cpp
#include <iostream>
#include "AI/neural_network/core/config.h"

using namespace AI::neural_network;

int main() {
    // ① 填网络、算子、连接
    NetworkConfig cfg;
    cfg.name = "tiny";
    OperatorConfig op;
    op.type = "dense";
    op.name = "fc1";
    cfg.operators.push_back(op);
    Connection c;
    c.from = "input";
    c.to = "fc1";
    cfg.connections.push_back(c);

    // ② 校验
    auto r = ConfigParser::validate(cfg);
    std::cout << (r.ok() ? "valid" : r.message()) << "\n";

    // ③ 连接引用不存在的节点
    cfg.connections[0].to = "ghost";
    auto bad = ConfigParser::validate(cfg);
    std::cout << bad.message() << "\n";
    return 0;
}
```

预期输出（`dense` 已注册时）：

```text
valid
连接引用的目标节点不存在: ghost。可用的算子名称: fc1（以及保留节点: input, output）
```

> 示例未在本环境编译，属源码推导；校验细节以 [../config/config_parser.md](../config/config_parser.md) §4.3 为准。

## 7. 常见问题

**`operator_fusion` 能写进 JSON 吗**
不能。JSON 解析不覆盖该字段，永远是默认 `true`。要关闭融合，在代码里改 `NetworkConfig::operator_fusion`。

**`ModelVersion` 有默认值吗**
没有。三个字段都是 `int` 聚合成员，未初始化前是不确定值，使用前必须显式赋值。

**数据集配置里 `fallback` 什么时候生效？**
主 `type` 创建失败时按顺序尝试 `fallback` 中的类型，消费方是 [../registry/dataset_registry.md](../registry/dataset_registry.md)。
