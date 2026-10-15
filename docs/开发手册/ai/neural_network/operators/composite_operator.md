# composite_operator

> 模块文件：include/AI/neural_network/operators/composite_operator.h（声明）+ src/AI/neural_network/operators/composite_operator.cpp（实现）
> 职责：复合算子基类，管理子算子链，提供按序 forward、逆序 backward、递归参数收集与递归初始化。
> 交叉链接：[../README.md](../README.md)、[../core/operator.md](../core/operator.md)、[../basic/parameter.md](../basic/parameter.md)、[../registry/operator_registry.md](../registry/operator_registry.md)、[c2f_operator.md](c2f_operator.md)、[sppf_operator.md](sppf_operator.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

CompositeOperator 是线性子算子链的容器基类。子类在 `setup()` 里用 `add_sub_operator` / `create_sub` 搭链，基类给出默认的顺序执行语义。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 子算子链管理 | 本模块 | `subs_` 顺序容器，`add_sub_operator` 追加 |
| 默认顺序前反向 | 本模块 | forward 顺序、backward 逆序 |
| 参数递归收集 | 本模块 | 首次调用缓存，追加子算子后失效重收 |
| 子算子构造 | [../registry/operator_registry.md](../registry/operator_registry.md) | `create_sub` 走 `OperatorRegistry::create` |
| 自定义拓扑 | 子类 | C2f 覆写 forward/backward，SPPF 覆写 GPU 链遍历 |

设计要点：

1. 默认 forward 把前一个子算子的输出当下一个的输入，backward 完全逆序回传。
2. `parameters()` 汇总 `subs_` 中全部子算子的参数指针，供优化器统一持有。
3. `set_training` / `init_params` 递归下推到所有子算子。
4. 复合算子不直接序列化，`serialize` / `deserialize` 恒返回 `unsupported`。
5. 全程 `mylib::result`，不抛异常。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/operators/composite_operator.h"
```

头文件内部引入树：

```text
composite_operator.h
├── #include "AI/neural_network/core/operator.h"    → OperatorBase / OperatorConfig
├── #include "AI/neural_network/core/tensor.h"      → Tensor
├── #include "AI/neural_network/basic/parameter.h"  → Parameter
└── #include <vector> <memory> <string> <random>
```

实现文件追加引入：

```text
composite_operator.cpp
├── #include "AI/neural_network/operators/composite_operator.h"
├── #include "AI/neural_network/registry/operator_registry.h"
├── #include "AI/neural_network/operators/conv2d_operator.h"
├── #include "AI/neural_network/operators/dense_operator.h"
├── #include "AI/neural_network/operators/batch_norm_operator.h"
└── #include <string> <random>
```

后三个头文件供 `create_sub` 的 `dynamic_cast` + `setup(config)` 使用。链接目标为静态库 `mylib_ai_neural_network`。

## 3. 类型定义

本模块不定义独立类型。内部状态：

| 成员 | 类型 | 说明 |
|---|---|---|
| `subs_` | `std::vector<std::shared_ptr<OperatorBase>>` | 子算子链，protected，复合子类可直接访问 |
| `all_params_` | `std::vector<Parameter*>` | 汇总参数缓存 |
| `params_collected_` | `bool` | 缓存有效标志，`add_sub_operator` 置 false |

`type()` 返回 `"composite"`，具体子类各自覆写。

## 4. API 参考

### 4.1 子算子管理

```cpp
const std::vector<std::shared_ptr<OperatorBase>>& sub_operators() const;
protected: void add_sub_operator(std::shared_ptr<OperatorBase> op);
protected: mylib::result<std::shared_ptr<OperatorBase>> create_sub(
    const std::string& type, const OperatorConfig& config);
```

`add_sub_operator` 追加到 `subs_` 尾部并把 `params_collected_` 置 false。`create_sub` 处理流程：

1. `OperatorRegistry::create(type)` 构造算子，失败透传错误码，消息 "CompositeOperator::create_sub: 创建算子 [type] 失败: …"。
2. 仅对 `conv2d`、`batch_norm`、`dense` 三种类型 `dynamic_cast` 后调用 `setup(config)`，setup 失败透传错误码，消息 "CompositeOperator::create_sub: conv2d setup 失败: …" 等。
3. 其余类型（relu、sigmoid、silu、max_pool2d、avg_pool2d、upsample、concat 等）使用默认构造参数，config 被忽略。
4. 返回算子指针。

> ⚠️ `create_sub` 的 setup 转发是硬编码类型列表。列表外的类型即使提供 config 也会被静默丢弃，例如 `"_channel_slice"` 必须显式调 `set_slice()`，见 [channel_slice_operator.md](channel_slice_operator.md)。

### 4.2 forward

```cpp
mylib::result<Tensor> forward(const Tensor& input) override;
```

空链时直接成功返回输入副本。否则 `subs_[0] → subs_[1] → … → subs_[n-1]` 顺序执行。任一子算子失败即返回其错误码，消息 "CompositeOperator::forward: 子算子[type] forward 失败: …"。

### 4.3 backward

```cpp
mylib::result<Tensor> backward(const Tensor& grad_output) override;
```

空链时直接成功返回梯度副本。否则 `subs_[n-1] → … → subs_[0]` 逆序执行。失败消息 "CompositeOperator::backward: 子算子[type] backward 失败: …"。

### 4.4 parameters / set_training / init_params

```cpp
const std::vector<Parameter*>& parameters() override;
void set_training(bool training) override;
mylib::result<void> init_params(std::mt19937& rng) override;
```

`parameters()` 首次调用遍历 `subs_` 逐个取 `op->parameters()` 顺序拼接并缓存，之后直接返回缓存；`add_sub_operator` 会使缓存失效。`set_training` 与 `init_params` 逐个下推，`init_params` 首个失败即返回，消息 "CompositeOperator::init_params: 子算子[type] 初始化失败: …"。

### 4.5 serialize / deserialize

```cpp
mylib::result<std::string> serialize() const override;
mylib::result<void> deserialize(const std::string& data) override;
```

两个接口都恒失败：`unsupported`，消息 "CompositeOperator::serialize: 复合算子不支持直接序列化" / "CompositeOperator::deserialize: 复合算子不支持直接反序列化"。持久化走子算子参数与 checkpoint 路径，见 [../versioning/checkpoint_io.md](../versioning/checkpoint_io.md)。

## 5. 行为详解

### 5.1 错误码对照表

| 失败点 | 返回错误码 | 说明 |
|---|---|---|
| `create_sub` 注册表创建失败 | 透传 registry 错误码 | 未注册类型串 |
| `create_sub` 子算子 setup 失败 | 透传子算子错误码 | 仅 conv2d / batch_norm / dense |
| forward / backward 子算子失败 | 透传子算子错误码 | 消息带子算子 type |
| `init_params` 子算子失败 | 透传子算子错误码 | 首错即停 |
| serialize / deserialize | `unsupported` | 恒失败 |
| 空链 forward / backward | 无失败路径 | 返回输入/梯度副本 |

### 5.2 空链语义

| 接口 | 空链行为 |
|---|---|
| forward | 成功，返回输入副本 |
| backward | 成功，返回梯度副本 |
| parameters() | 成功，空列表 |
| init_params | 成功，无操作 |

空链不是错误，恒等映射是预期语义。

### 5.3 参数缓存时序

| 动作 | `params_collected_` |
|---|---|
| 首次 `parameters()` | 收集并置 true |
| `add_sub_operator` | 置 false，下次重收 |
| 子算子自身参数变动 | 不触发重收 |

缓存的是参数指针列表，指针指向的 `Parameter` 内容实时有效。若子类在收集后替换了自己的 `parameters_` 容器而不调用 `add_sub_operator`，缓存不会自动失效。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 子类搭链

```cpp
#include "AI/neural_network/operators/composite_operator.h"

using namespace AI::neural_network;

class MyBlock : public operators::CompositeOperator {
public:
    mylib::result<void> setup() {
        // ① 经注册表构造 conv2d 并转发 config
        core::OperatorConfig cfg;
        cfg.params["in_channels"]  = 8;
        cfg.params["out_channels"] = 8;
        cfg.params["kernel_size"]  = 3;
        cfg.params["stride"]       = 1;
        cfg.params["padding"]      = 1;
        auto r = create_sub("conv2d", cfg);
        if (!r.ok()) return mylib::result<void>::failure(r.error(), r.error_string());
        add_sub_operator(r.value());

        // ② 无需 setup 的子算子直接挂链
        auto s = create_sub("silu", core::OperatorConfig{});
        if (!s.ok()) return mylib::result<void>::failure(s.error(), s.error_string());
        add_sub_operator(s.value());
        return mylib::result<void>::success();
    }
};
```

### 6.2 默认顺序前反向

```cpp
MyBlock block;
block.setup();
std::mt19937 rng(0);
block.init_params(rng);

core::Tensor x({1, 8, 4, 4});
auto fr = block.forward(x);   // 顺序执行 conv2d → silu
if (fr.success) {
    core::Tensor g(fr.value().shape());
    auto br = block.backward(g);   // 逆序 silu → conv2d
    return br.success ? 0 : 1;
}
return 1;
```

### 6.3 序列化恒失败

```cpp
auto sr = block.serialize();
// sr.success == false
// sr.error == mylib::error_code::unsupported
// sr.error_msg == "CompositeOperator::serialize: 复合算子不支持直接序列化"
```

## 7. 常见问题

**create_sub 传了 config 但子算子没生效？**

`create_sub` 只对 conv2d、batch_norm、dense 转发 config，其他类型静默忽略。需要配置的内部原语要走自己的入口，例如 `_channel_slice` 的 `set_slice()`。

**add_sub_operator 之后参数列表会自动更新吗？**

会。追加子算子使参数缓存失效，下次 `parameters()` 重收。但注意历史调用方若已保存返回的 vector 引用，内容会被重收清空重建。

**空链 forward 是错误吗？**

不是。空链按恒等映射处理，forward 返回输入副本，backward 返回梯度副本，都算成功。

**为什么 serialize 不支持？**

复合算子的结构由子类 setup 决定，权重在子算子的 `Parameter` 里。基类不承载可序列化状态，两个接口恒返回 `unsupported`。
