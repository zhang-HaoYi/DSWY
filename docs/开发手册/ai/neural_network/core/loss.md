# loss

> 模块文件：声明 `include/AI/neural_network/core/loss.h`（接口与基类实现内联，无对应 `.cpp`）
> 职责：损失函数配置 `LossConfig` 与损失抽象基类 `LossBase`，约定损失计算、梯度、格式化与批次聚合口径。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[../registry/loss_registry.md](../registry/loss_registry.md)、[../loss/yolov8_loss.md](../loss/yolov8_loss.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

`LossBase` 是 MSE、CrossEntropy、CIoU、Yolov8Loss 等全部损失实现的公共契约。基类自带最近损失值存储与批次日志聚合口径，训练器打印时不感知具体损失类型。

| 与相邻模块的关系 | 说明 |
|---|---|
| [../registry/loss_registry.md](../registry/loss_registry.md) | `LossFactory` 注册进损失注册表，按 `LossConfig::type` 查找 |
| [../loss/yolov8_loss.md](../loss/yolov8_loss.md) | 带聚合窗口的子类，override `format_loss_batch` 与窗口相关方法 |
| [../training/dag_trainer.md](../training/dag_trainer.md) | 打印点按 `has_loss_report_window` 决定取聚合值还是末次值 |

设计要点：

1. 计算与梯度分离：`compute` 给标量，`gradient` 给对预测的梯度，二者都以预测与目标张量为输入。
2. 批次日志默认是末次值语义。带窗口的子类改为 Σ分子/Σ分母加权聚合，基类用虚函数承载，调用方不做 `dynamic_cast`。
3. 配置参数经 `setup` 注入，基类默认接受任意参数并直接成功。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/core/loss.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| `<string>` `<memory>` `<map>` `<any>` `<functional>` | 标准库 | 配置与工厂签名 |
| `mylib/result.hpp` | 基础库 | `mylib::result` 返回值包装 |
| `Tensor` | 前向声明 | `compute`/`gradient` 参数，定义见 [tensor.md](./tensor.md) |

编译产物并入静态库目标 `mylib_ai_neural_network`。

## 3. 类型定义

### 3.1 `struct LossConfig`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `type` | `std::string` | 空 | 损失类型，注册表查找键 |
| `params` | `std::map<std::string, std::any>` | 空 | 参数（权重、类别数等），经 `setup` 传给损失实例 |

### 3.2 `using LossFactory`

```cpp
using LossFactory = std::function<std::unique_ptr<LossBase>()>;
```

注册表保存的工厂函数类型。

## 4. API 参考

`class LossBase`（命名空间 `AI::neural_network`），析构函数 `virtual ~LossBase() = default`。

### 4.1 `compute`

```cpp
virtual mylib::result<float> compute(const Tensor& pred, const Tensor& target) = 0;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `pred` | `const Tensor&` | 预测张量 |
| `target` | `const Tensor&` | 目标张量 |

| 返回值 | 说明 |
|---|---|
| 成功 | 损失标量 |
| 失败 | 错误码由具体损失决定（形状不匹配等） |

### 4.2 `gradient`

```cpp
virtual mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) = 0;
```

| 返回值 | 说明 |
|---|---|
| 成功 | 损失对 `pred` 的梯度，形状与 `pred` 一致 |
| 失败 | 错误码由具体损失决定 |

### 4.3 `type`

```cpp
virtual std::string type() const = 0;
```

| 返回值 | 说明 |
|---|---|
| `std::string` | 损失类型字符串，与注册键一致 |

### 4.4 `serialize_config`

```cpp
virtual mylib::result<std::string> serialize_config() const = 0;
```

| 返回值 | 说明 |
|---|---|
| 成功 | 配置序列化文本，不含中间状态 |
| 失败 | 由具体损失决定 |

### 4.5 `format_loss`

```cpp
virtual std::string format_loss() const = 0;
```

| 返回值 | 说明 |
|---|---|
| `std::string` | 最近一次损失值的文本形式，内容格式由具体损失决定 |

基类持有 `protected: mutable float last_value_ = 0.0f;` 供子类记录最近一次损失值。

### 4.6 `format_loss_batch`

```cpp
virtual std::string format_loss_batch() const { return format_loss(); }
```

| 返回值 | 说明 |
|---|---|
| 默认 | 回退 `format_loss()`，即末次值语义 |
| override | 带窗口的子类（Yolov8Loss）返回 Σ分子/Σ分母 聚合文本 |

### 4.7 `reset_loss_report_window`

```cpp
virtual void reset_loss_report_window() {}
```

默认 no-op。带聚合窗口的子类在此清空窗口（打印即清窗模式）。

### 4.8 `has_loss_report_window`

```cpp
virtual bool has_loss_report_window() const { return false; }
```

| 返回值 | 说明 |
|---|---|
| `false` | 默认值，无窗口损失（MSE/CE 等）恒为 false |
| `true` | 带窗口子类报告窗口实况，供调用方在清窗后识别空窗 |

空窗时 `format_loss_batch` 会输出全零文本，直接打印会失真，调用方据此回退 `format_loss()`。

### 4.9 `setup`

```cpp
virtual mylib::result<void> setup(const std::map<std::string, std::any>& params);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `params` | `const std::map<std::string, std::any>&` | 配置参数，与 `LossConfig::params` 同源 |

| 返回值 | 说明 |
|---|---|
| 默认 | 直接 `success()`，忽略参数 |
| override | 子类从参数读取权重、`num_classes` 等，参数非法时返回失败 |

## 5. 行为详解

### 5.1 聚合口径矩阵

| 损失类型 | `format_loss_batch` | `has_loss_report_window` | `reset_loss_report_window` | 批次日志语义 |
|---|---|---|---|---|
| 无窗口损失（MSE、CE 等） | 回退 `format_loss()` | `false` | no-op | 末次样本值 |
| Yolov8Loss | Σ分子/Σ分母 聚合 | 窗口实况 | 清空窗口 | 窗口加权平均 |

默认回退链保证无窗口损失的批次日志行为与逐样本调用逐位一致。

> ⚠️ 打印即清窗的调用顺序：先取 `format_loss_batch()`，再调 `reset_loss_report_window()`。清窗后立刻再取 `format_loss_batch()` 会得到空窗文本，应先查 `has_loss_report_window()` 决定是否回退 `format_loss()`。

### 5.2 异常约定

全部接口用 `mylib::result` 报告失败（`format_loss` 系列返回字符串，不失败）。`setup` 默认实现不检查参数内容。

## 6. 完整示例

带固定权重的恒等损失（说明 `setup` 与格式化的最小实现）：

```cpp
#include <iostream>
#include <map>
#include <any>
#include "AI/neural_network/core/loss.h"
#include "AI/neural_network/core/tensor.h"

using namespace AI::neural_network;

class ConstantLoss : public LossBase {
public:
    // ① 从配置读取损失权重
    mylib::result<void> setup(const std::map<std::string, std::any>& params) override {
        auto it = params.find("weight");
        if (it != params.end()) {
            weight_ = std::any_cast<float>(it->second);
        }
        return mylib::result<void>::success();
    }
    mylib::result<float> compute(const Tensor&, const Tensor&) override {
        last_value_ = weight_;                        // ② 记录最近一次损失值
        return mylib::result<float>::success(weight_);
    }
    mylib::result<Tensor> gradient(const Tensor& pred, const Tensor&) override {
        return mylib::result<Tensor>::success(Tensor(pred.shape()));  // ③ 零梯度
    }
    std::string type() const override { return "constant"; }
    mylib::result<std::string> serialize_config() const override {
        return mylib::result<std::string>::success("constant");
    }
    std::string format_loss() const override {
        return std::to_string(last_value_);
    }

private:
    float weight_ = 1.0f;
};

int main() {
    ConstantLoss loss;
    std::map<std::string, std::any> p;
    p["weight"] = 0.5f;
    loss.setup(p);                                    // ④ 注入配置
    Tensor pred({1}), target({1});
    auto v = loss.compute(pred, target);
    std::cout << loss.format_loss() << "\n";          // 输出 0.500000
    return 0;
}
```

预期输出：

```text
0.500000
```

> 示例未在本环境编译，属源码推导；`Tensor` 的构造语义见 [tensor.md](./tensor.md) §4。

## 7. 常见问题

**`compute` 和 `gradient` 会不会各自独立算一遍？**
契约只要求两者都能独立调用。带状态的损失（如 [../loss/yolov8_loss.md](../loss/yolov8_loss.md)）可在 `compute` 中缓存中间量供 `gradient` 复用，具体以各损失手册为准。

**为什么打印出来的批次损失是 0？**
多为清窗后取值：窗口已清空而调用方仍走 `format_loss_batch()`。按 §5.1 的顺序，先取值再清窗，清窗后先查 `has_loss_report_window()`。

**`setup` 不 override 会报参数错误吗**
不会。默认实现接受任何参数并返回成功，参数被忽略。需要校验参数的损失必须 override。
