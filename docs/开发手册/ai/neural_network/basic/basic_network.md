# basic_network

> 模块文件：声明 `include/AI/neural_network/basic/basic_network.h` ＋ 实现 `src/AI/neural_network/basic/basic_network.cpp`
> 职责：`Network` 接口的直接实现，持有算子配置列表与损失配置，做配置驱动的网络构建与序列化。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[../core/network.md](../core/network.md)、[../builder/network_builder.md](../builder/network_builder.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. API 参考](#3-api-参考)
- [4. 行为详解](#4-行为详解)
- [5. 完整示例](#5-完整示例)
- [6. 常见问题](#6-常见问题)

## 1. 模块定位

`BasicNetwork` 只存配置、不做实际计算。它是 [../builder/network_builder.md](../builder/network_builder.md) 的产出物类型，训练与推理真正执行的是 DAG 结构（[../runtime/dag_builder.md](../runtime/dag_builder.md)）。

| 与相邻模块的关系 | 说明 |
|---|---|
| [../core/network.md](../core/network.md) | 实现该纯虚接口 |
| [../builder/network_builder.md](../builder/network_builder.md) | 构建器创建 `BasicNetwork` 并填入算子与损失 |
| [../core/config.md](../core/config.md) | 存储的字段与 `NetworkConfig` 对应 |

设计要点：

1. `add_operator` / `set_loss` 永远成功，不校验类型是否注册。
2. `serialize` 用 `nlohmann::json` 生成（避免字符串拼接注入），只输出算子的 `type` 与 `name`。
3. `deserialize` 未实现，调用返回 `unsupported`。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/basic/basic_network.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| `<string>` `<vector>` | 标准库 | 存储 |
| `nlohmann/json.hpp` | 第三方 | `serialize` 输出 JSON |
| [../core/network.md](../core/network.md) | 本分支模块 | 基类 |
| `mylib_ai_neural_network` | 链接目标 | `src/AI/neural_network/CMakeLists.txt` 中的静态库目标 |

## 3. API 参考

`class BasicNetwork : public Network`（命名空间 `AI::neural_network`）。

### 3.1 构造函数

```cpp
explicit BasicNetwork(std::string name, std::string version);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `name` | `std::string` | 网络名，移动进成员 `name_` |
| `version` | `std::string` | 版本串，移动进成员 `version_` |

### 3.2 `add_operator` / `set_loss`

```cpp
mylib::result<void> add_operator(const OperatorConfig& config) override;
mylib::result<void> set_loss(const LossConfig& config) override;
```

| 接口 | 行为 | 返回 |
|---|---|---|
| `add_operator` | 配置追加进 `operators_` | 恒 `success()` |
| `set_loss` | 覆写 `loss_` | 恒 `success()` |

### 3.3 查询接口

```cpp
size_t operator_count() const override;
std::string name() const override;
std::string version() const override;
```

| 接口 | 返回 |
|---|---|
| `operator_count` | `operators_.size()` |
| `name` / `version` | 构造时传入的字符串 |

### 3.4 `serialize`

```cpp
mylib::result<std::string> serialize() const override;
```

输出 `nlohmann::json::dump(4)`（4 空格缩进），结构：

```json
{
    "name": "mlp",
    "version": "1.0.0",
    "operator_count": 1,
    "operators": [
        {"type": "dense", "name": "fc1"}
    ],
    "loss": {"type": "mse"}
}
```

| 字段 | 来源 | 说明 |
|---|---|---|
| `name` / `version` | 成员 | |
| `operator_count` | `operators_.size()` | 冗余字段，便于校对 |
| `operators[]` | 每算子 `type`、`name` | 不含 `params` 与 bias 初值 |
| `loss` | `loss_.type` | 仅当 `loss_.type` 非空时输出，不含 `params` |

永远返回 `success`。

### 3.5 `deserialize`

```cpp
mylib::result<void> deserialize(const std::string& data) override;
```

| 返回值 | 说明 |
|---|---|
| 失败 | `mylib::error_code::unsupported`，消息 `BasicNetwork::deserialize 尚未实现` |

参数被忽略。

## 4. 行为详解

| 场景 | 行为 |
|---|---|
| 重复 `set_loss` | 后者覆盖前者 |
| `add_operator` 传入重复 `name` | 不检查，照存 |
| 序列化含 `params` | 不支持，结构/超参不进 `serialize` 输出 |
| 反序列化 | 不支持，`unsupported` |

> ⚠️ `serialize` 输出不是 `ConfigParser::parse_json` 的输入超集：算子 `params` 与损失 `params` 都丢了，`operator_count` 又是解析器忽略的字段。要完整往返网络配置，用 [../core/config.md](../core/config.md) 的 `NetworkConfig` 自行序列化或直接保留原始 JSON。

## 5. 完整示例

```cpp
#include <iostream>
#include "AI/neural_network/basic/basic_network.h"

using namespace AI::neural_network;

int main() {
    // ① 创建网络
    BasicNetwork net("mlp", "1.0.0");

    // ② 加算子与损失（均恒成功）
    OperatorConfig op;
    op.type = "dense";
    op.name = "fc1";
    net.add_operator(op);
    LossConfig loss;
    loss.type = "mse";
    net.set_loss(loss);

    // ③ 查询与序列化
    std::cout << net.name() << " " << net.operator_count() << "\n";
    std::cout << net.serialize().value() << "\n";

    // ④ 反序列化未实现
    std::cout << net.deserialize("{}").message() << "\n";
    return 0;
}
```

预期输出形态：

```text
mlp 1
{
    "loss": {
        "type": "mse"
    },
    "name": "mlp",
    "operator_count": 1,
    "operators": [
        {
            "name": "fc1",
            "type": "dense"
        }
    ],
    "version": "1.0.0"
}
BasicNetwork::deserialize 尚未实现
```

> 示例未在本环境编译，属源码推导。`nlohmann::json` 默认按键字典序输出，字段顺序以实际 dump 为准。

## 6. 常见问题

**`add_operator` 会拒绝未注册的算子类型吗**
不会。本类只存配置，类型校验在 [../config/config_parser.md](../config/config_parser.md) §3.3 的 `validate`。

**序列化后能重建网络吗**
当前不能。`deserialize` 未实现，`serialize` 也丢参数。需要重建时保留原始 `NetworkConfig` JSON。
