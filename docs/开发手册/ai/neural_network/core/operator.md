# operator

> 模块文件：声明 `include/AI/neural_network/core/operator.h` ＋ 实现 `src/AI/neural_network/core/operator_base.cpp`（仅含 `forward_multi_device` 默认实现，其余为头文件内联）
> 职责：算子配置结构 `OperatorConfig` 与算子抽象基类 `OperatorBase`，约定有状态可训练算子的前向、反向、参数访问、布局声明与设备感知入口。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[tensor.md](./tensor.md)、[parameter.md](../basic/parameter.md)、[layout.md](./layout.md)、[compute_io.md](../gpu/compute_io.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

`OperatorBase` 是全部具体算子（`operators/` 目录）的公共契约。算子内建可训练参数，配置只承载结构与超参。

| 与相邻模块的关系 | 说明 |
|---|---|
| [tensor.md](./tensor.md) | 前向输入输出、反向梯度都是 `Tensor` |
| [../basic/parameter.md](../basic/parameter.md) | `parameters()` 返回 `Parameter*` 列表，供优化器与检查点访问 |
| [layout.md](./layout.md) | 算子声明 `layout()` 与 `accepted_input_layouts()`，入口用 `check_layout` 校验 |
| [../gpu/compute_io.md](../gpu/compute_io.md) | `forward_device` 的输入输出载体 `gpu::ComputeInput` / `gpu::ComputeOutput` |

设计要点：

1. 有状态可训练：权重由算子内建 `Parameter` 持有，不从 `OperatorConfig` 传入。
2. 全程 `mylib::result`，算子基类不抛异常。
3. 多输入契约（`forward_multi` / `backward_multi`）以虚函数默认退化为单输入，多输入算子自行 override，训练代码无需 `dynamic_cast` 特化。
4. GPU 钩子（`supports_gpu` / `forward_device`）默认回退 CPU，纯 CPU 算子不需要 override。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/core/operator.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| `<string>` `<memory>` `<map>` `<any>` `<vector>` `<random>` `<functional>` | 标准库 | 配置、参数、工厂签名 |
| `mylib/result.hpp` | 基础库 | `mylib::result` 返回值包装 |
| [tensor.md](./tensor.md) | 本分支模块 | 张量类型 |
| [layout.md](./layout.md) | 本分支模块 | 布局枚举与错误信息 |
| [../basic/parameter.md](../basic/parameter.md) | 本分支模块 | 可训练参数容器 |
| [../gpu/compute_io.md](../gpu/compute_io.md) | 本分支模块 | 设备感知 IO |
| [../compute/compute_context.md](../compute/compute_context.md) | 本分支模块 | `operator_base.cpp` 中 GPU 输入下载 |

编译产物并入静态库目标 `mylib_ai_neural_network`（`src/AI/neural_network/CMakeLists.txt`）。

## 3. 类型定义

### 3.1 `struct OperatorConfig`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `type` | `std::string` | 空 | 算子类型，注册表查找键 |
| `params` | `std::map<std::string, std::any>` | 空 | 结构/超参（如 `in`/`out`、`kernel_size`） |
| `name` | `std::string` | 空 | 算子名称，可选 |
| `bias_init_value` | `float` | `0.0f` | bias 初始值覆盖；YOLOv8 分类头应设为 `-log((1-prior)/prior)`，约 `-4.595` |
| `has_bias_init` | `bool` | `false` | 显式标记 `bias_init_value` 是否由调用方设置 |

### 3.2 `using OperatorFactory`

```cpp
using OperatorFactory = std::function<std::unique_ptr<OperatorBase>()>;
```

注册表（见 [../registry/operator_registry.md](../registry/operator_registry.md)）保存的工厂函数类型，调用产生一个新的算子实例。

## 4. API 参考

`class OperatorBase`（命名空间 `AI::neural_network`），析构函数 `virtual ~OperatorBase() = default`。

### 4.1 `forward`

```cpp
virtual mylib::result<Tensor> forward(const Tensor& input) = 0;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `input` | `const Tensor&` | 输入张量 |

| 返回值 | 说明 |
|---|---|
| 成功 | 前向输出张量，计算使用算子内部参数 |
| 失败 | 错误码由具体算子决定（形状不匹配等），见各算子手册 |

### 4.2 `backward`

```cpp
virtual mylib::result<Tensor> backward(const Tensor& grad_output) = 0;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `grad_output` | `const Tensor&` | 输出侧梯度 |

| 返回值 | 说明 |
|---|---|
| 成功 | 输入侧梯度张量；参数梯度回填进 `parameters()` 各 `Parameter` |
| 失败 | 错误码由具体算子决定 |

### 4.3 `forward_multi`

```cpp
virtual mylib::result<Tensor> forward_multi(const std::vector<Tensor>& inputs);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `inputs` | `const std::vector<Tensor>&` | 输入序列 |

处理流程（与实现一致，头文件内联）：

1. `inputs.empty()` 时返回失败，`mylib::error_code::invalid_argument`，消息 `OperatorBase::forward_multi: 输入为空`。
2. 否则退化为单输入前向 `forward(inputs[0])`，透传其结果。
3. 多输入算子（Concat、DetectHead 等）override 本方法。

### 4.4 `backward_multi`

```cpp
virtual mylib::result<std::vector<Tensor>> backward_multi(const Tensor& grad_output);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `grad_output` | `const Tensor&` | 输出侧梯度 |

| 返回值 | 说明 |
|---|---|
| 成功 | 单元素梯度序列，元素为 `backward` 的返回值 |
| 失败 | 透传 `backward` 的错误码与消息 |

返回序列与 `forward_multi` 的输入顺序一一对应，供上游梯度分发。多输入算子 override 后返回多元素序列。

### 4.5 `supports_gpu`

```cpp
virtual bool supports_gpu() const { return false; }
```

| 返回值 | 说明 |
|---|---|
| `false` | 默认值，纯 CPU 算子 |
| `true` | 仅 GPU 算子 override（见 [../gpu/gpu_operator.md](../gpu/gpu_operator.md)） |

### 4.6 `forward_device`

```cpp
virtual mylib::result<gpu::ComputeOutput>
forward_device(const gpu::ComputeInput& in);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `in` | `const gpu::ComputeInput&` | 设备感知输入，携带 CPU 张量、GPU 张量与布局 |

处理流程（与实现一致，头文件内联默认实现）：

1. 输入无 CPU 数据时返回失败，`mylib::error_code::invalid_argument`，消息 `算子不支持 GPU 输入路径（无 forward_device 实现）`。
2. 有 CPU 数据则调用 `forward(in.cpu)`；失败透传错误码与消息。
3. 成功则以 `gpu::ComputeOutput::cpu_result(r.value(), in.layout)` 标记 CPU 结果返回。

### 4.7 `forward_multi_device`

```cpp
virtual mylib::result<gpu::ComputeOutput>
forward_multi_device(const std::vector<gpu::ComputeInput>& inputs);
```

实现位于 `src/AI/neural_network/core/operator_base.cpp`。处理流程（与实现一致）：

1. 任一输入含 GPU 数据时，向 `diagnostics::note_gpu_fallback` 记录一条回退台账，类别为 `type().c_str()`，说明为 `forward_multi_device 默认实现 → GPU 输入下载 CPU`。
2. 逐输入构建 CPU 张量序列：
   - 有 CPU 数据：直接取 `in.cpu`。
   - 仅 GPU 数据：`in.gpu.share_buffer()` 后调用 `compute_context::instance().download_from_gpu`；下载失败返回 `mylib::error_code::internal_error`，消息 `forward_multi_device: GPU 输入下载失败`。下载后若 `copy.has_shape()` 且 shape 非空，按 shape 构造 `Tensor` 并拷贝 `host_data`；否则按 `Tensor({host_data.size()})` 一维构造。
   - 两者皆无：返回 `mylib::error_code::invalid_argument`，消息 `forward_multi_device: 输入无数据`。
3. 调用 `forward_multi(cpu_inputs)`；失败透传错误码与消息。
4. 成功后以 `inputs.empty() ? LayoutKind::image : inputs[0].layout` 作为结果布局，返回 `gpu::ComputeOutput::cpu_result(...)`。

### 4.8 `parameters`

```cpp
virtual const std::vector<Parameter*>& parameters() = 0;
```

| 返回值 | 说明 |
|---|---|
| `const std::vector<Parameter*>&` | 可训练参数列表（权重与偏置），非拥有语义，指针由算子持有 |

### 4.9 `type` 与 `layout`

```cpp
virtual std::string type() const = 0;
virtual LayoutKind layout() const { return LayoutKind::image; }
```

| 返回值 | 说明 |
|---|---|
| `type` | 算子类型字符串，与注册键一致 |
| `layout` | 算子声明布局，默认 `image`；序列算子 override 为 `sequence` |

### 4.10 `accepted_input_layouts`

```cpp
virtual std::vector<LayoutKind> accepted_input_layouts() const;
```

| 返回值 | 说明 |
|---|---|
| 默认 | `{ layout() }`，只接受同布局输入 |
| override | 如 [../operators/attention_operator.md](../operators/attention_operator.md) 返回 `{ LayoutKind::sequence }` |

### 4.11 `check_layout`

```cpp
mylib::result<void> check_layout(const Tensor& input) const;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `input` | `const Tensor&` | 待校验输入，取其 `layout()` |

处理流程（与实现一致）：

1. 取 `input.layout()` 与 `accepted_input_layouts()` 逐项比较，命中任一返回 `success`。
2. 全部不命中返回失败，`mylib::error_code::invalid_argument`，消息为 `"<type>::forward: 输入布局为 <x>，但算子期望 <y>（接受的布局: [列表]）"`。

### 4.12 `set_training`

```cpp
virtual void set_training(bool training) {}
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `training` | `bool` | 训练/推理模式标记 |

默认空实现。[../operators/batch_norm_operator.md](../operators/batch_norm_operator.md) override 以切换统计模式；[../inference/inference_engine.md](../inference/inference_engine.md) 的 `set_training` 会级联调用全部算子。

### 4.13 `param_count`

```cpp
virtual size_t param_count() const;
```

| 返回值 | 说明 |
|---|---|
| `size_t` | 等价 `parameters().size()` |

### 4.14 `init_params`

```cpp
virtual mylib::result<void> init_params(std::mt19937& rng) = 0;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `rng` | `std::mt19937&` | 随机数引擎，供权重初始化 |

### 4.15 `serialize` 与 `deserialize`

```cpp
virtual mylib::result<std::string> serialize() const = 0;
virtual mylib::result<void> deserialize(const std::string& data) = 0;
```

只保存/恢复配置，不含权重。权重通过 `parameters()` 访问，检查点读写见 [../versioning/checkpoint_io.md](../versioning/checkpoint_io.md)。

## 5. 行为详解

### 5.1 默认实现回退矩阵

| 入口 | 子类未 override 时的行为 | 失败错误码 |
|---|---|---|
| `forward_multi` | 取 `inputs[0]` 走 `forward` | 空输入 `invalid_argument` |
| `backward_multi` | 走 `backward`，结果包成单元素序列 | 透传 `backward` |
| `forward_device` | 仅接受 CPU 输入，走 `forward`，结果标 CPU | 无 CPU 输入 `invalid_argument` |
| `forward_multi_device` | GPU 输入下载到 CPU 后走 `forward_multi` | 下载失败 `internal_error`；输入无数据 `invalid_argument` |
| `supports_gpu` | 返回 `false` | 无 |
| `set_training` | 空操作 | 无 |

### 5.2 错误码对照表

| 失败点 | 返回错误码 | 消息 |
|---|---|---|
| `forward_multi` 输入为空 | `mylib::error_code::invalid_argument` | `OperatorBase::forward_multi: 输入为空` |
| `forward_device` 输入无 CPU 数据 | `mylib::error_code::invalid_argument` | `算子不支持 GPU 输入路径（无 forward_device 实现）` |
| `forward_multi_device` GPU 下载失败 | `mylib::error_code::internal_error` | `forward_multi_device: GPU 输入下载失败` |
| `forward_multi_device` 输入无数据 | `mylib::error_code::invalid_argument` | `forward_multi_device: 输入无数据` |
| `check_layout` 布局不匹配 | `mylib::error_code::invalid_argument` | 见 §4.11 |

### 5.3 GPU 回退可见性

默认 `forward_multi_device` 在把 GPU 输入降级到 CPU 前会写一条 `diagnostics::note_gpu_fallback` 台账，使静默 CPU 回退可被观测（见 [../compute/gpu_path_telemetry.md](../compute/gpu_path_telemetry.md)）。

> ⚠️ `forward_multi_device` 的默认实现不保留 GPU 驻留，逐输入下载后仍返回 CPU 结果。需要零传输拼接的多输入算子（Concat、DetectHead）必须 override，GPU 路径见 [../operators/concat_operator.md](../operators/concat_operator.md)。

## 6. 完整示例

自定义算子最小骨架（无参数、恒等映射）：

```cpp
#include <iostream>
#include <random>
#include "AI/neural_network/core/operator.h"

using AI::neural_network::OperatorBase;
using AI::neural_network::OperatorConfig;
using AI::neural_network::Parameter;
using AI::neural_network::Tensor;

class IdentityOp : public OperatorBase {
public:
    mylib::result<Tensor> forward(const Tensor& input) override {
        return mylib::result<Tensor>::success(input);      // ① 恒等输出
    }
    mylib::result<Tensor> backward(const Tensor& g) override {
        return mylib::result<Tensor>::success(g);          // ② 恒等梯度
    }
    const std::vector<Parameter*>& parameters() override {
        static std::vector<Parameter*> none;               // ③ 无参数
        return none;
    }
    std::string type() const override { return "identity"; }
    mylib::result<void> init_params(std::mt19937&) override {
        return mylib::result<void>::success();
    }
    mylib::result<std::string> serialize() const override {
        return mylib::result<std::string>::success("identity");
    }
    mylib::result<void> deserialize(const std::string&) override {
        return mylib::result<void>::success();
    }
};

int main() {
    IdentityOp op;
    Tensor x({1});
    x.data()[0] = 2.5f;
    auto y = op.forward(x);                                 // ④ 调用前向
    std::cout << y.value().data()[0] << "\n";               // 输出 2.5
    return 0;
}
```

预期输出：

```text
2.5
```

> 示例中标注的纯虚函数清单以 [operator.h](file:///E:/文档/work_space/C++/My_lib/include/AI/neural_network/core/operator.h) 为准：`forward`、`backward`、`parameters`、`type`、`init_params`、`serialize`、`deserialize` 七项必须实现。示例未在本环境编译，属源码推导。

## 7. 常见问题

**配置里能直接写权重吗**
不能。`OperatorConfig` 只有结构/超参字段，权重由算子内建 `Parameter` 持有。初始化走 `init_params`，持久化走 [../versioning/checkpoint_io.md](../versioning/checkpoint_io.md)。

**`bias_init_value` 什么时候需要设置**
只有需要非零 bias 初值时才设，并同时把 `has_bias_init` 置 `true`，否则实现方按 `0.0f` 处理。YOLOv8 分类头按注释应设为约 `-4.595`（即 `-log((1-prior)/prior)`）。

**默认 `forward_device` 为什么不报 GPU 不支持而是回退？**
它只在输入全部为 CPU 时回退 `forward` 并标记 CPU 结果；输入含 GPU 数据且算子无 `forward_device` 实现时直接返回 `invalid_argument` 失败，由调用方决定是否改走 CPU 路径。
