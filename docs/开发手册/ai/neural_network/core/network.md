# network

> 模块文件：声明 `include/AI/neural_network/core/network.h`（纯抽象接口，无对应 `.cpp`）
> 职责：网络抽象基类 `Network`，约定算子链与损失函数的管理、序列化接口。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[operator.md](./operator.md)、[loss.md](./loss.md)、[../basic/basic_network.md](../basic/basic_network.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. API 参考](#3-api-参考)
- [4. 行为详解](#4-行为详解)
- [5. 完整示例](#5-完整示例)
- [6. 常见问题](#6-常见问题)

## 1. 模块定位

`Network` 是纯虚接口，规定任何网络实现（当前为 `BasicNetwork`，见 [../basic/basic_network.md](../basic/basic_network.md)）必须提供的最小能力面：增算子、设损失、查数量、取名与版本、序列化与反序列化。

| 与相邻模块的关系 | 说明 |
|---|---|
| [operator.md](./operator.md) | `add_operator` 接收 `OperatorConfig`，`operator_count` 反映算子链规模 |
| [loss.md](./loss.md) | `set_loss` 接收 `LossConfig` |
| [../basic/basic_network.md](../basic/basic_network.md) | 本接口的实现方 |

设计要点：

1. 所有可失败操作返回 `mylib::result`，接口约定不抛异常。
2. `serialize`/`deserialize` 只处理配置，权重通过算子参数接口（[operator.md](./operator.md) §4.6）管理。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/core/network.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| `<string>` `<memory>` `<vector>` | 标准库 | 接口签名 |
| `mylib/result.hpp` | 基础库 | `mylib::result` 返回值包装 |
| [operator.md](./operator.md) | 本分支模块 | `OperatorConfig` |
| [loss.md](./loss.md) | 本分支模块 | `LossConfig` |
| `mylib_ai_neural_network` | 链接目标 | `src/AI/neural_network/CMakeLists.txt` 中的静态库目标 |

## 3. API 参考

`class Network`（命名空间 `AI::neural_network`），析构函数 `virtual ~Network() = default`。

### 3.1 `add_operator`

```cpp
virtual mylib::result<void> add_operator(const OperatorConfig& config) = 0;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `config` | `const OperatorConfig&` | 算子结构/超参配置，不含学习权重 |

| 返回值 | 说明 |
|---|---|
| 成功 | `result<void>::success()`，算子追加到算子链 |
| 失败 | 由实现方决定错误码（如类型未注册、参数非法），见 [../basic/basic_network.md](../basic/basic_network.md) §4 |

### 3.2 `set_loss`

```cpp
virtual mylib::result<void> set_loss(const LossConfig& config) = 0;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `config` | `const LossConfig&` | 损失类型与参数 |

| 返回值 | 说明 |
|---|---|
| 成功 | 损失函数挂载完成 |
| 失败 | 由实现方决定错误码 |

### 3.3 `operator_count`

```cpp
virtual size_t operator_count() const = 0;
```

| 返回值 | 说明 |
|---|---|
| `size_t` | 当前算子链中的算子数量，恒为成功语义 |

### 3.4 `name` 与 `version`

```cpp
virtual std::string name() const = 0;
virtual std::string version() const = 0;
```

| 返回值 | 说明 |
|---|---|
| `std::string` | 网络名称 / 版本字符串，内容由实现方存储 |

### 3.5 `serialize` 与 `deserialize`

```cpp
virtual mylib::result<std::string> serialize() const = 0;
virtual mylib::result<void> deserialize(const std::string& data) = 0;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `data` | `const std::string&` | `serialize` 输出格式的配置文本 |

| 返回值 | 说明 |
|---|---|
| `serialize` 成功 | 网络配置文本 |
| `deserialize` 成功 | 配置已恢复 |
| 失败 | 由实现方决定错误码（如格式非法） |

## 4. 行为详解

| 约定 | 说明 |
|---|---|
| 异常 | 接口层面全部用 `mylib::result` 报告失败，不抛异常 |
| 权重 | `serialize` 只含配置（结构/超参），学习权重走算子的 `parameters()` 访问 |
| 实现自由度 | 除签名外，存储结构、校验强度、错误码取值由实现方定义 |

## 5. 完整示例

按接口编程，统计一个实现的算子数量：

```cpp
#include <iostream>
#include "AI/neural_network/core/network.h"

size_t count_operators(AI::neural_network::Network& net) {
    // ① 通过抽象接口查询算子数量
    return net.operator_count();
}

int main() {
    // ② 此处应传入具体实现（如 BasicNetwork）的对象
    // size_t n = count_operators(net);
    // ③ 使用返回值
    return 0;
}
```

> 说明：本模块是纯抽象接口，示例给出调用形态。可运行的完整链路见 [../basic/basic_network.md](../basic/basic_network.md) §7。

## 6. 常见问题

**`serialize` 能否用于保存训练权重？**
不能。接口注释明确序列化的是网络配置，权重通过算子参数接口获取（[operator.md](./operator.md) §4.6），检查点读写由 [../versioning/checkpoint_io.md](../versioning/checkpoint_io.md) 负责。

**实现类可以不实现某个纯虚函数吗**
不可以。`add_operator`、`set_loss`、`operator_count`、`name`、`version`、`serialize`、`deserialize` 均为纯虚函数，缺一不能实例化。
