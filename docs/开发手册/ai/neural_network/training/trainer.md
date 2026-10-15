# trainer

> 模块文件：include/AI/neural_network/training/trainer.h（声明）+ src/AI/neural_network/training/trainer.cpp（实现）
> 职责：轻量链式训练器，按配置建算子链，逐样本前向、损失、逆序反向，按批梯度积累后 SGD 更新，支持检查点存取。
> 交叉链接：[../README.md](../README.md)、[dag_trainer.md](./dag_trainer.md)、[optimizer.md](./optimizer.md)、[../registry/loss_registry.md](../registry/loss_registry.md)、[../versioning/checkpoint_io.md](../versioning/checkpoint_io.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

Trainer 是不依赖 BasicNetwork 的算子链训练器。它自己管 `vector<shared_ptr<OperatorBase>>`，损失内置 MSE 兜底，可经 LossRegistry 换成配置驱动损失，更新用 [optimizer.md](./optimizer.md) 的 SGD。与 [dag_trainer.md](./dag_trainer.md) 相比没有 DAG、调度器和 GPU 编排，走单样本纯 CPU 循环。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 算子链构建、训练循环、检查点存取 | 本模块 | 逐样本前向反向 |
| 参数更新 | [optimizer.md](./optimizer.md) | 固定用 SGD |
| 算子创建 | [../registry/operator_registry.md](../registry/operator_registry.md) | 按 cfg.type |
| 损失创建 | [../registry/loss_registry.md](../registry/loss_registry.md) | loss.type 非空时启用 |
| 检查点落盘 | [../versioning/checkpoint_io.md](../versioning/checkpoint_io.md) | save/load 委托 |

⚠️ 名称冲突：trainer.h 与 dag_trainer.h 在同一命名空间 `AI::neural_network::training` 各定义了一套 TrainConfig 与 TrainResult，字段完全不同。两个头文件不能进同一个编译单元，跨编译单元并存也有 ODR 风险。本手册所述 TrainConfig/TrainResult 均为 trainer.h 版本，冲突列入待确认清单。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/training/trainer.h"
```

头文件引入树：

```text
trainer.h
├── #include "mylib/result.hpp"
├── #include "AI/neural_network/core/operator.h"        → OperatorBase / OperatorConfig / Tensor
├── #include "AI/neural_network/data/dataset.h"         → data::Batch
├── #include "AI/neural_network/core/loss.h"            → LossConfig / LossBase
├── #include "AI/neural_network/compute/compute_device.h" → compute::compute_device
└── <string> <vector> <memory>
```

实现文件追加引入 optimizer.h、operator_registry.h、loss_registry.h、checkpoint_io.h、dense/conv2d/batch_norm/silu/upsample/concat/c2f/sppf/detect_head 各算子头、message/print.hpp、`<random>`、`<memory>`。链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

命名空间 `AI::neural_network::training`（trainer.h 版本）。

| 类型 | 说明 |
|---|---|
| TrainConfig | 训练配置 |
| TrainResult | 训练结果 |
| Trainer | 训练器类 |

### 3.1 TrainConfig

| 字段 | 默认值 | 实现是否读取 | 说明 |
|---|---|---|---|
| epochs | 10 | 是 | 训练轮数 |
| batch_size | 32 | 否 | 注释称供分批用，实际批由调用方经 batches 传入 |
| device | compute::compute_device::CPU | 否 | 不参与网络配置，实现未读 |
| gradient_accumulation | 1 | 是 | 累计 N 批后 step 一次，<=0 按 1 |
| learning_rate | 1e-3f | 是 | SGD 学习率 |
| weight_decay | 0.0f | 是 | 权重衰减 |
| max_grad_norm | 0.0f | 是 | 梯度裁剪阈值，0 关闭 |
| save_every | 0 | 是 | 每 N 轮保存检查点，0 关闭 |
| checkpoint_dir | 空 | 是 | 检查点目录，空则不保存 |
| checkpoint_format | "json" | 是 | json/yaml/onnx，未知值按 json |
| shuffle | true | 否 | 实现未读，打乱由调用方完成 |
| seed | 42 | 是 | 参数初始化的 mt19937 种子 |
| loss | LossConfig{} | 是 | type 非空走 LossRegistry，空回退 MSE |

### 3.2 TrainResult

| 字段 | 默认值 | 说明 |
|---|---|---|
| ok | false | 训练是否走完全部 epoch |
| final_loss | 0.0f | 最后一个 epoch 的平均损失 |
| losses | 空 | 逐 epoch 平均损失 |
| message | 空 | 失败原因或告警文本 |

## 4. API 参考

### 4.1 构造函数

```cpp
explicit Trainer(TrainConfig cfg);
```

配置按值移动进 config_。无失败分支。

### 4.2 run

```cpp
mylib::result<TrainResult> run(const std::vector<OperatorConfig>& ops,
                               const std::vector<data::Batch>& batches);
```

| 参数 | 说明 |
|---|---|
| ops | 算子配置列表，按序构成链 |
| batches | 已分好的批，每批含 inputs 与 targets 两个 Tensor 列表 |

⚠️ 返回约定：外层 result 恒为 success，内层 TrainResult::ok 才是成败标志。任何内部错误都转成 `ok=false` 加 message 返回，不走 failure 通道。失败点：

| 失败点 | message 内容 |
|---|---|
| 算子类型未注册 | `Trainer: 算子类型未注册: <type>（<底层消息>）`，错误码统一压成 not_found |
| 算子 setup 失败 | 转发底层消息 |
| 参数初始化失败 | 转发底层消息 |
| 参数注册失败 | 转发底层消息 |
| MSE 路径目标尺寸不匹配 | `Trainer: 样本输出与目标尺寸不一致` |
| 损失计算/梯度失败 | `Trainer: 损失计算失败（…）` / `Trainer: 损失梯度失败（…）` |
| 前向/反向/step 失败 | 转发底层消息 |
| 周期保存失败 | 转发底层消息 |

损失类型未注册不中止训练：message 记 `Trainer: 损失类型未注册 '<type>'，回退 MSE（…）`，随后走 MSE。该告警在训练成功时仍留在 message 里。

### 4.3 save / load

```cpp
mylib::result<void> save(const std::vector<std::shared_ptr<OperatorBase>>& ops,
                         const std::string& path) const;
mylib::result<void> load(std::vector<std::shared_ptr<OperatorBase>>& ops,
                         const std::string& path) const;
```

save 委托 CheckpointIO::save（不带元数据），load 委托 CheckpointIO::load_into。按扩展名路由 json/yaml/onnx，错误码原样转发。ops 须已按相同结构创建。

### 4.4 operators / config

```cpp
const std::vector<std::shared_ptr<OperatorBase>>& operators() const;
const TrainConfig& config() const;
```

operators() 返回最近一次 run 构建的算子链（含训练后的权重）。无失败分支。

## 5. 行为详解

### 5.1 错误码对照

| 通道 | 取值 |
|---|---|
| run 的外层 result | 恒 success |
| run 的 TrainResult::ok | true 表示完成，false 看 message |
| build_chain_（私有） | `not_found`（类型未注册），其余转发 setup/init 错误码 |
| save / load | 转发 CheckpointIO 错误码 |

### 5.2 训练循环

每 epoch 遍历 batches，批内逐样本：

1. forward_chain_ 按序调 `op->forward(x)`。
2. 损失：配置驱动走 `LossBase::compute + gradient`；MSE 兜底先校验 `target.size() == out.size()`，损失 `mean((out-target)^2)`，梯度 `2*(out-target)/N`（N 为输出元素数）。
3. backward_chain_ 逆序调 `op->backward(g)`，输入侧梯度丢弃。

批间按 gradient_accumulation 累计：计数达到 grad_acc 或到最后一张批时 `opt->step()` + `zero_grad()`。梯度积累的计数单位是批，不是样本。

epoch 平均损失 = 该轮总损失 / 样本数，空批集记 0。每轮打印一行 `Epoch e/N 汇总 | avg_loss= …`。

### 5.3 算子链构建

1. ops_ 先 clear，链按 cfgs 顺序重建。
2. 逐个 OperatorRegistry::create(cfg.type)，再按具体类型 dynamic_cast 分发 setup：Dense、Conv2d、BatchNorm、C2f、SPPF、DetectHead 有 setup 并转发其错误；Silu、Upsample、Concat 无 setup 直接成功；其他类型也不报错、直接进链。
3. 全部创建完后统一 `std::mt19937 rng(config_.seed)` 逐算子 `init_params(rng)`，保证同种子可复现。

### 5.4 检查点

| 项 | 行为 |
|---|---|
| 触发条件 | save_every > 0 且 (epoch+1) % save_every == 0 且 checkpoint_dir 非空 |
| 路径 | `checkpoint_dir + "/epoch_" + <轮次> + "." + <格式>` |
| 格式映射 | yaml→yaml，onnx→onnx，其余（含未知值）→json |
| 元数据 | CheckpointMetadata{epoch+1, 本轮平均损失}，结构定义见 [../versioning/checkpoint_io.md](../versioning/checkpoint_io.md) |

### 5.5 与 Optimizer 的接线

固定 OptimizerKind::SGD，learning_rate、weight_decay、max_grad_norm 三项从 TrainConfig 透传。每个算子的 parameters() 按累加语义注册进优化器，重复参数会重复更新，见 [optimizer.md](./optimizer.md) §4.2。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 最小训练流程

```cpp
#include "AI/neural_network/training/trainer.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/core/operator.h"

#include <vector>

using AI::neural_network::OperatorConfig;
using AI::neural_network::data::Batch;
using AI::neural_network::training::TrainConfig;
using AI::neural_network::training::TrainResult;
using AI::neural_network::training::Trainer;

int run_training(const std::vector<OperatorConfig>& ops,
                 const std::vector<Batch>& batches) {
    TrainConfig cfg;
    cfg.epochs = 5;
    cfg.gradient_accumulation = 2;
    cfg.learning_rate = 0.01f;
    cfg.save_every = 1;
    cfg.checkpoint_dir = "ckpt";
    cfg.checkpoint_format = "json";

    Trainer trainer(cfg);
    auto result = trainer.run(ops, batches);
    if (!result.ok()) return 1;          // 传输层失败（当前实现恒 success）

    const TrainResult& r = result.value();
    if (!r.ok) return 2;                 // 业务失败，看 r.message
    return 0;
}
```

### 6.2 保存与加载算子链

```cpp
#include "AI/neural_network/training/trainer.h"
#include "mylib/result.hpp"

#include <memory>
#include <string>
#include <vector>

using AI::neural_network::OperatorBase;
using AI::neural_network::training::Trainer;

bool save_and_reload(const Trainer& t,
                     std::vector<std::shared_ptr<OperatorBase>>& ops) {
    auto s = t.save(ops, "ckpt/final.json");
    if (!s.ok()) return false;
    auto l = t.load(ops, "ckpt/final.json");
    return l.ok();
}
```

## 7. 常见问题

**Q：run 的返回怎么算失败？**

外层 result 永远 success，先看 `result.value().ok`。false 时读 message 定位原因，成功但 message 非空时通常是"损失回退 MSE"的告警。

**Q：这里能用 Adam 吗？**

不能。run 写死 OptimizerKind::SGD，TrainConfig 也没有算法选择字段。要 Adam 得用 [dag_trainer.md](./dag_trainer.md) 那套训练路径。

**Q：batch_size、shuffle、device 字段有用吗？**

当前实现不读这三个字段。批划分、打乱、设备选择都发生在调用方，batches 传什么就训什么。

**Q：gradient_accumulation 按什么计数？**

按批计。连续 N 张批的所有样本都完成反向后才 step 一次；最后一个不满 N 的批组会在批集末尾强制 step。

**Q：和 dag_trainer 的 TrainConfig 是同一个吗？**

不是，同名不同字段，还共用一个命名空间。本文件用 trainer.h 的版本（epochs/batch_size/...），dag_trainer.h 的版本带 ExportConfig、VisualizationConfig 等嵌套配置。两个头文件不要同时包含。

**Q：未知的 checkpoint_format 会报错吗？**

不会。format_extension 只认 yaml 和 onnx，其余一律按 json 写出，文件内容是 CheckpointIO 的 json 序列化。
