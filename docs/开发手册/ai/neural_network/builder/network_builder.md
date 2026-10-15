# network_builder

> 模块文件：声明 `include/AI/neural_network/builder/network_builder.h` ＋ 实现 `src/AI/neural_network/builder/network_builder.cpp`
> 职责：从配置文件或 JSON 字符串构建 `BasicNetwork` 网络对象，串联解析、校验、装配三步。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[../config/config_parser.md](../config/config_parser.md)、[../basic/basic_network.md](../basic/basic_network.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. API 参考](#3-api-参考)
- [4. 行为详解](#4-行为详解)
- [5. 完整示例](#5-完整示例)
- [6. 常见问题](#6-常见问题)

## 1. 模块定位

`NetworkBuilder` 是“配置文件 → 网络对象”的一步式入口。它不实现新逻辑，只把 [../config/config_parser.md](../config/config_parser.md) 的解析与校验、[../basic/basic_network.md](../basic/basic_network.md) 的装配串起来，并在失败时补上阶段前缀。

| 与相邻模块的关系 | 说明 |
|---|---|
| [../config/config_parser.md](../config/config_parser.md) | 解析与校验的实现方 |
| [../basic/basic_network.md](../basic/basic_network.md) | 产出物类型 `BasicNetwork`（经 `Network` 基类指针返回） |
| [../core/network.md](../core/network.md) | 返回值的静态类型 |

设计要点：

1. 三步固定顺序：解析 → 校验 → 装配；任一步失败即返回，错误码透传。
2. 失败消息在原始消息前加阶段前缀（`解析配置文件失败: ` 等），保留根因。
3. 损失类型为空时跳过 `set_loss`，不算失败。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/builder/network_builder.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| `<string>` `<memory>` | 标准库 | 路径与 `std::unique_ptr` |
| `mylib/result.hpp` | 基础库 | `mylib::result` |
| [../core/network.md](../core/network.md) | 本分支模块 | 返回类型 |
| [../core/config.md](../core/config.md)、[../basic/basic_network.md](../basic/basic_network.md) | 本分支模块 | 实现文件使用 |
| `mylib_ai_neural_network` | 链接目标 | `src/AI/neural_network/CMakeLists.txt` 中的静态库目标 |

## 3. API 参考

`class NetworkBuilder`（命名空间 `AI::neural_network::builder`），三个静态接口。

### 3.1 `from_config`

```cpp
static mylib::result<std::unique_ptr<Network>> from_config(const std::string& config_path);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `config_path` | `const std::string&` | 配置文件路径 |

处理流程（与实现一致）：

1. `ConfigParser::parse_network(config_path)`，失败返回错误码 + 消息 `解析配置文件失败: <原消息>`。
2. `ConfigParser::validate(config)`，失败返回错误码 + 消息 `配置验证失败: <原消息>`。
3. `std::make_unique<BasicNetwork>(config.name, config.version)`。
4. 逐算子 `add_operator`，失败返回错误码 + 消息 `添加算子 "<name>" 失败: <原消息>`。
5. `config.loss.type` 非空时 `set_loss(config.loss)`，失败返回错误码 + 消息 `设置损失函数 "<type>" 失败: <原消息>`。
6. 成功返回网络对象。

### 3.2 `from_json`

```cpp
static mylib::result<std::unique_ptr<Network>> from_json(const std::string& json_str);
```

流程与 `from_config` 一致，差别只在第 1 步改用 `ConfigParser::parse_json`，失败消息前缀为 `解析 JSON 配置失败: `。当前实现里第 2 至 5 步代码与 `from_config` 逐行相同。

### 3.3 `validate_config`

```cpp
static mylib::result<void> validate_config(const std::string& config_path);
```

| 返回值 | 说明 |
|---|---|
| 解析失败 | 透传 `parse_network` 的错误码与消息（不加前缀） |
| 校验失败 | 透传 `validate` 的错误码与消息 |
| 成功 | `success()` |

只解析与校验，不创建网络对象。

## 4. 行为详解

### 4.1 错误消息与错误码

| 失败点 | 错误码 | 消息形态 |
|---|---|---|
| 文件解析失败 | 透传（`io_error` / `parse_error`） | `解析配置文件失败: <根因>` |
| JSON 解析失败 | 透传（`parse_error`） | `解析 JSON 配置失败: <根因>` |
| 校验失败 | 透传（`invalid_argument`） | `配置验证失败: <根因>` |
| `add_operator` 失败 | 透传 | `添加算子 "<name>" 失败: <根因>` |
| `set_loss` 失败 | 透传 | `设置损失函数 "<type>" 失败: <根因>` |

`validate_config` 不加前缀，直接透传根因消息。

### 4.2 边界行为

| 场景 | 行为 |
|---|---|
| `loss.type` 为空 | 跳过 `set_loss`，构建仍然成功 |
| 算子 `name` 为空 | `add_operator` 失败消息里名字为空串（`BasicNetwork::add_operator` 当前恒成功，此分支不会触发） |
| 重复调用 | 每次产生全新 `BasicNetwork`，互不影响 |

> ⚠️ 构建产物是只存配置的 `BasicNetwork`（见 [../basic/basic_network.md](../basic/basic_network.md) §4），不含算子实例与权重。要真正执行前向/训练，还需经 [../runtime/dag_builder.md](../runtime/dag_builder.md) 建 DAG。

## 5. 完整示例

```cpp
#include <iostream>
#include "AI/neural_network/builder/network_builder.h"
#include "AI/neural_network/config/yolov8_presets.h"

int main() {
    using namespace AI::neural_network;

    // ① 用预设 JSON 构建网络
    auto net = builder::NetworkBuilder::from_json(yolov8::presets::YOLOV8N_JSON);
    if (!net.ok()) {
        std::cout << net.message() << "\n";
        return 1;
    }

    // ② 查询
    std::cout << net.value()->name() << " ops=" << net.value()->operator_count() << "\n";

    // ③ 只校验文件
    auto v = builder::NetworkBuilder::validate_config("no_such.json");
    std::cout << v.message() << "\n";
    return 0;
}
```

预期输出：

```text
yolov8n ops=37
无法打开配置文件: no_such.json
```

> 示例未在本环境编译，属源码推导。步骤 ③ 的消息来自 [../config/config_parser.md](../config/config_parser.md) §3.1，`validate_config` 不加前缀。

## 6. 常见问题

**`from_config` 和 `validate_config` 的失败消息为什么不一样？**
`from_config` 在根因前加阶段前缀，`validate_config` 保持根因原样。两者错误码相同，调用方按码分类、按消息展示时注意这个差别。

**返回的 `Network` 能直接 forward 吗？**
不能。返回的是 `BasicNetwork` 配置容器。执行需要 DAG 运行时（[../runtime/dag_builder.md](../runtime/dag_builder.md) 与 [../training/dag_trainer.md](../training/dag_trainer.md)）。
