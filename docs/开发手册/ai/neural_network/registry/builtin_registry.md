# builtin_registry

> 模块文件：include/AI/neural_network/registry/builtin_registry.h（声明）+ src/AI/neural_network/registry/builtin_registry.cpp（实现）
> 职责：内置组件的统一一次性注册入口，`ensure_built_in_registered()` 把内置算子、损失、优化器、分配器登记到各注册表，幂等可重复调用。
> 交叉链接：[../README.md](../README.md)、[operator_registry.md](./operator_registry.md)、[loss_registry.md](./loss_registry.md)、[optimizer_registry.md](./optimizer_registry.md)、[dataset_registry.md](./dataset_registry.md)、[assigner_registry.md](./assigner_registry.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

配置解析入口调用 `ensure_built_in_registered()`，替代各算子 .cpp 里分散的静态 registrar 与调用方手写的 `force_register()`。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 内置组件批量登记 | 本模块 | 算子、损失、优化器、分配器 |
| 单个工厂注册/创建 | [operator_registry.md](./operator_registry.md) 及同目录各 registry | 本模块只做登记调用 |
| 数据集登记 | [dataset_registry.md](./dataset_registry.md) | ndjson / coco 的工厂保留在 dataset_registry.cpp 的静态 Registrar |
| 插件与外部自定义算子 | 调用方 | 仍需手动 `register_operator`，本模块不覆盖 |

设计要点：

1. 全部登记动作收敛在一个 `std::call_once` 里，首次调用执行，之后无副作用。
2. 内置算子注册都显式声明布局，绝大多数为 image，注意力与布局适配器按张量语义声明 sequence。
3. 优化器三兄弟（sgd/adam/adamw）共用 `training::Optimizer` 类，工厂只改 `OptimizerConfig::kind`。
4. 注册调用的返回值被丢弃，函数本身无返回值。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/registry/builtin_registry.h"
```

头文件只声明 `ensure_built_in_registered()`，无内部引入。实现文件引入树（节选）：

```text
builtin_registry.cpp
├── operator_registry.h / loss_registry.h / optimizer_registry.h / dataset_registry.h / assigner_registry.h
├── operators/*.h（17 个算子头：conv2d、dense、activation、silu、pooling、batch_norm、upsample、
│                  concat、composite、c2f、sppf、detect_head、conv_bn_silu、attention、
│                  layout_adaptor、channel_slice、elementwise_add）
├── registry/loss_operators.h + loss/yolov8_loss.h
├── training/optimizer.h
├── training/task_aligned_assigner.h + training/cqglw_taa_assigner.h
└── <mutex>
```

链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

本模块不定义类型。登记项一览：

内置算子（[operator_registry.md](./operator_registry.md)）：

| 类型名 | 实现类 | 声明布局 |
|---|---|---|
| conv2d | Conv2dOperator | image |
| dense | DenseOperator | image |
| relu | ActivationOperator(RELU) | image |
| sigmoid | ActivationOperator(SIGMOID) | image |
| silu | SiluOperator | image |
| leaky_relu | ActivationOperator(LEAKY_RELU) | image |
| max_pool2d | MaxPoolOperator | image |
| avg_pool2d | AvgPoolOperator | image |
| batch_norm | BatchNormOperator | image |
| upsample | UpsampleOperator | image |
| concat | ConcatOperator | image |
| composite | CompositeOperator | image |
| c2f | C2fOperator | image |
| sppf | SPPFOperator | image |
| detect_head | DetectHeadOperator | image |
| conv_bn_silu | ConvBnSiLUOperator | image |
| attention | AttentionOperator | sequence |
| _layout_adaptor_image_to_seq | LayoutAdaptorOperator(IMAGE_TO_SEQ) | sequence |
| _layout_adaptor_seq_to_image | LayoutAdaptorOperator(SEQ_TO_IMAGE) | image |
| _channel_slice | ChannelSliceOperator | image |
| _elementwise_add | ElementwiseAddOperator | image |

内置损失（[loss_registry.md](./loss_registry.md)）：

| 类型名 | 实现类 |
|---|---|
| mse | MseLoss |
| cross_entropy | CrossEntropyLoss |
| ciou | CiouLoss |
| dfl | DflLoss |
| binary_cross_entropy | BinaryCrossEntropyLoss |
| focal | FocalLoss |
| huber | HuberLoss |
| yolov8 | loss::Yolov8Loss |

内置优化器（[optimizer_registry.md](./optimizer_registry.md)）：

| 类型名 | 实现类 | kind |
|---|---|---|
| sgd | training::Optimizer | SGD |
| adam | training::Optimizer | Adam |
| adamw | training::Optimizer | AdamW |

内置分配器（[assigner_registry.md](./assigner_registry.md)）：

| 类型名 | 实现类 | 说明 |
|---|---|---|
| task_aligned | TaskAlignedAssigner | 标准 TAL |
| cqglw_taa | CqglwTaaAssigner | 两阶段状态机（几何门控选 + 对齐得分选） |

## 4. API 参考

### 4.1 ensure_built_in_registered

```cpp
void ensure_built_in_registered();
```

无参数，无返回值，不抛异常（登记调用的 `mylib::result` 返回值被丢弃）。

处理流程（与实现一致）：

1. `std::once_flag` + `std::call_once` 保证只执行一次。
2. 依次调用 OperatorRegistry 注册 21 个算子类型（全部显式声明布局）。
3. 调 LossRegistry 注册 8 个损失类型。
4. 调 OptimizerRegistry 注册 3 个优化器类型（工厂内复制入参 config 并改写 `kind`）。
5. 调 AssignerRegistry 注册 2 个分配器类型。
6. 数据集不在本函数登记，ndjson 与 coco 保留在 dataset_registry.cpp 的静态 Registrar。

## 5. 行为详解

### 5.1 幂等性

| 调用次数 | 行为 |
|---|---|
| 首次 | 执行全部登记 |
| 之后任意次 | call_once 跳过，无副作用 |

### 5.2 错误处理语义

各 register 调用的 `mylib::result` 被丢弃。若某类型已在别处注册过（返回 `already_exists`），本函数不感知也不报错，注册表保留先注册的工厂。这使「外部插件先注册同名算子再进配置解析」的行为是先到先得，后到的内置登记被静默忽略。

### 5.3 布局锚点语义

布局声明来自 [operator_registry.md](./operator_registry.md) 的三参注册。`attention` 声明 sequence，`_layout_adaptor_image_to_seq` 声明 sequence，其余声明 image。布局不兼容的边上由 [../builder/network_builder.md](../builder/network_builder.md) 自动插入布局适配器。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 配置解析前登记

```cpp
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/operator_registry.h"

using namespace AI::neural_network;

int main() {
    ensure_built_in_registered();                  // ① 幂等登记
    ensure_built_in_registered();                  // ② 重复调用安全

    auto op = registry::OperatorRegistry::create("conv2d");   // ③ 已登记可创建
    return op.ok() ? 0 : 1;
}
```

### 6.2 查询登记结果

```cpp
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/operator_registry.h"

bool has_attention() {
    AI::neural_network::ensure_built_in_registered();
    return AI::neural_network::registry::OperatorRegistry::is_registered("attention");
}
```

## 7. 常见问题

**Q：为什么调用 `create` 前要先 `ensure_built_in_registered()`？**

内置算子不再依赖各 .cpp 的静态 registrar，不调用本函数时注册表为空，`create` 会返回 `not_found`。配置解析入口（ConfigParser::parse）已锚定该调用，手工建算子的代码要自己调。

**Q：自定义算子会被本函数覆盖吗？**

先注册的先得。`register_operator` 对重复名字返回 `already_exists`，本函数丢弃该结果，注册表保留你的工厂。反过来先执行本函数再注册同名则你的注册失败。

**Q：数据集为什么不在这里登记？**

ndjson 与 coco 的工厂涉及 DetectDataset 与 ndjson_converter 的复杂逻辑，保留在 dataset_registry.cpp 的静态 Registrar 中，与本函数的职责边界一致。

**Q：三张布局声明表里 attention 为什么是 sequence？**

注意力按 `[B,T,C]` 序列语义计算，是 sequence 布局的锚点算子，前后布局不兼容的边由布局适配器衔接。
