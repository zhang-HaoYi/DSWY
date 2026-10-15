# loss_operators

> 模块文件：include/AI/neural_network/registry/loss_operators.h（声明）+ src/AI/neural_network/registry/loss_operators.cpp（实现）
> 职责：七个内置损失实现（MseLoss、CrossEntropyLoss、CiouLoss、DflLoss、BinaryCrossEntropyLoss、FocalLoss、HuberLoss），提供损失值计算、梯度计算、配置序列化与损失格式化输出。
> 交叉链接：[../README.md](../README.md)、[../core/loss.md](../core/loss.md)、[loss_registry.md](./loss_registry.md)、[builtin_registry.md](./builtin_registry.md)、[../loss/yolov8_loss.md](../loss/yolov8_loss.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

本模块是 `LossBase` 的内置实现集合，工厂在 [builtin_registry.md](./builtin_registry.md) 注册，训练器经 [loss_registry.md](./loss_registry.md) 创建。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 七个损失的前向/梯度 | 本模块 | 逐元素或逐框计算 |
| 损失基类接口 | [../core/loss.md](../core/loss.md) | compute / gradient / serialize_config / format_loss |
| 检测综合损失 | [../loss/yolov8_loss.md](../loss/yolov8_loss.md) | yolov8 类型名的实现不在本模块 |

设计要点：

1. 所有 compute 返回平均损失（按元素或按框求平均），并写入基类的 `last_value_` 供 `format_loss` 输出。
2. 梯度与损失同尺度：返回的梯度已经除了样本数 `n`，可直接做反向起点。
3. 无超参的损失（mse、cross_entropy、ciou、dfl）序列化恒为 `{"type":...}`；带超参的损失（bce、focal、huber）只在超参非默认时把超参写进 JSON。
4. 全程 `mylib::result`，不抛异常；数值防护（非有限值置 0）只在部分梯度路径上做，见 [5. 行为详解](#5-行为详解)。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/registry/loss_operators.h"
```

头文件内部引入树：

```text
loss_operators.h
└── #include "AI/neural_network/core/loss.h"   → LossBase / Tensor
```

实现文件追加引入：

```text
loss_operators.cpp
├── #include "AI/neural_network/core/tensor.h"
├── #include "AI/neural_network/registry/loss_registry.h"
└── #include <cmath> <algorithm> <vector>
```

链接目标：静态库 `mylib_ai_neural_network`。头文件显式声明类名，便于测试 TU 引用符号触发静态库拉取注册对象。

## 3. 类型定义

七个类都继承 `LossBase`，统一实现五个接口：

| 接口 | 说明 |
|---|---|
| `compute(pred, target) -> result<float>` | 平均损失值 |
| `gradient(pred, target) -> result<Tensor>` | 与 pred 同形状的梯度 |
| `type() const -> std::string` | 类型名 |
| `serialize_config() const -> result<std::string>` | 配置 JSON |
| `format_loss() const -> std::string` | `"loss <last_value_> (<短名>)"` |

类清单与超参：

| 类 | type() | 短名 | 超参（默认值） |
|---|---|---|---|
| MseLoss | mse | mse | 无 |
| CrossEntropyLoss | cross_entropy | cross_entropy | 无 |
| CiouLoss | ciou | ciou | 无 |
| DflLoss | dfl | dfl | 无 |
| BinaryCrossEntropyLoss | binary_cross_entropy | bce | eps(1e-7) |
| FocalLoss | focal | focal | alpha(0.25)、gamma(2.0) |
| HuberLoss | huber | huber | delta(1.0) |

张量约定：

| 类 | pred | target |
|---|---|---|
| MseLoss | 任意形状 | 同元素数 |
| CrossEntropyLoss | `[N]` logits（单样本各类分数） | `[N]` 或标量，取首元素作类别索引 |
| CiouLoss | `[N,4]` 或 `[4]`（cx,cy,w,h） | 同形状 |
| DflLoss | `[N, reg_max]` | `[N,1]`，连续位置 `0..reg_max-1` |
| BinaryCrossEntropyLoss | 任意形状（概率） | 同元素数（0/1 标签） |
| FocalLoss | 任意形状（概率） | 同元素数（0/1 标签） |
| HuberLoss | 任意形状 | 同元素数 |

## 4. API 参考

各类的 `serialize_config` 与 `format_loss` 无失败分支（serialize_config 恒 success）。下面按类给 compute 与 gradient 的行为。

### 4.1 MseLoss

```cpp
mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;
mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;
```

损失：`mean((p - t)^2)`，double 累加后转 float。梯度：`2*(p - t)/n`，与 pred 同形状。

| 失败点 | 返回 |
|---|---|
| compute：`pred.size()==0` 或元素数不等 | `invalid_argument` |
| gradient：元素数不等 | `invalid_argument` |

> ⚠️ gradient 对 `n == 0` 不报错（元素数相等即通过），返回零长张量；compute 对空输入报错。前后向的空输入行为不对称。

### 4.2 CrossEntropyLoss

```cpp
mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;
mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;
```

损失：`-log_softmax(pred)[label]`，数值稳定（减 max 后求 exp）。label 取 `target` 首元素转 long 并 clamp 到 `[0, n-1]`，target 为空时 label 取 0。梯度：`softmax(pred) - onehot(label)`。

| 失败点 | 返回 |
|---|---|
| compute / gradient：pred 为空 | `invalid_argument` |

> ⚠️ 该实现是单样本语义：pred 的长度是类别数，target 的首元素是类别索引。批量训练要自己循环或聚合。

### 4.3 CiouLoss

```cpp
mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;
mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;
```

损失：逐框 `1 - CIoU` 的平均。框格式 (cx, cy, w, h)，内部换算 xyxy 计算交并集、最小外接矩形对角线、中心距离与宽高比项 `v = 4/pi^2 * (atan2(pw,ph) - atan2(tw,th))^2`，`alpha = v / ((1-iou) + v)`。非有限的单框损失置 1.0。

梯度：对每个框的 4 个坐标做中心差分（步长 `h = 1e-3`），`g = (f(x+h) - f(x-h)) / (2h)`，非有限分量置 0，最后除以框数 n。

| 失败点 | 返回 |
|---|---|
| compute / gradient：元素数为空、不相等或不是 4 的倍数 | `invalid_argument` |

> ⚠️ 梯度是数值梯度（有限差分），不是闭式求导。每次 gradient 调用要做 8 次 ciou_forward 计算，训练热路径上的开销比其他损失高。

### 4.4 DflLoss

```cpp
mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;
mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;
```

损失：逐行 softmax 后，对目标连续位置 `tl` 取 `fl = floor(tl)`（clamp 到 `[0, reg_max-1]`）与 `fr = min(fl+1, reg_max-1)`，`frac = clamp(tl - fl, 0, 1)`，交叉熵软标签 `-( (1-frac)*log(p_fl) + frac*log(p_fr) )`，log 的自变量下限 1e-10。按行数 n 平均。

梯度：`softmax - 软标签分布`（软标签把 `1-frac` 放 fl、`frac` 放 fr），除以 n，非有限分量置 0。

| 失败点 | 返回 |
|---|---|
| compute / gradient：pred 为空 | `invalid_argument` |
| compute / gradient：`n==0` 或 `target.size() != n` | `invalid_argument`（消息注明 pred [N,reg_max], target [N,1]） |

`reg_max` 取 `pred.dim(1)`，dim(1) 为 0 时退化为 `pred.size()`（单行）。

> ⚠️ target 语义是连续位置 `0..reg_max-1`。与官方 DFL 的 `0..reg_max` 刻度存在 `reg_max-1` 因子差异，已在 [detect_head_operator.md](../operators/detect_head_operator.md) 的 dfl_decode 处一并列入待研判清单。

### 4.5 BinaryCrossEntropyLoss

```cpp
explicit BinaryCrossEntropyLoss(float eps = 1e-7f);
mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;
mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;
```

损失：`-(t*log(p+eps) + (1-t)*log(1-p+eps))` 的元素平均。梯度：`-(t/(p+eps) - (1-t)/(1-p+eps)) / n`。

| 失败点 | 返回 |
|---|---|
| compute：`n==0` 或元素数不等 | `invalid_argument` |
| gradient：元素数不等 | `invalid_argument` |

`serialize_config` 只在 `eps` 偏离 1e-7 时输出 `"eps"` 键。

### 4.6 FocalLoss

```cpp
FocalLoss(float alpha = 0.25f, float gamma = 2.0f);
mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;
mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;
```

损失：`alpha * (1-pt)^gamma * BCE(p, t)` 的元素平均，`pt = t*p + (1-t)*(1-p)`，`p` 钳制下限 1e-7。

梯度：`focal_weight * (gamma * dpt_dp * log(1-pt) + dBCE_dp) / n`，其中 `dpt_dp = t - (1-t)`，`dBCE_dp = -t/p + (1-t)/(1-p)`（p 与 1-p 都钳到 1e-7），非有限分量置 0。

| 失败点 | 返回 |
|---|---|
| compute：`n==0` 或元素数不等 | `invalid_argument` |
| gradient：元素数不等 | `invalid_argument` |

`serialize_config` 只输出非默认的 `alpha` / `gamma`。

> ⚠️ compute 里的 `log(1-p)` 没有钳制（只有 p 有下限钳制）。`p == 1` 且 `t == 0` 时产生 `log(0)`，损失值为 inf，compute 不会拦。gradient 路径对 `1-p` 有钳制，且非有限梯度置 0。训练输入应保证 p 严格落在 (0,1)。

### 4.7 HuberLoss

```cpp
explicit HuberLoss(float delta = 1.0f);
mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;
mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;
```

损失：`|diff| <= delta` 时 `0.5*diff^2`，否则 `delta*(|diff| - 0.5*delta)`，按元素平均。梯度：`diff/n` 或 `delta*sign(diff)/n`。

| 失败点 | 返回 |
|---|---|
| compute：`n==0` 或元素数不等 | `invalid_argument` |
| gradient：元素数不等 | `invalid_argument` |

`serialize_config` 只在 `delta` 偏离 1.0 时输出 `"delta"` 键。

## 5. 行为详解

### 5.1 失败点总表

| 类 | compute 失败 | gradient 失败 |
|---|---|---|
| MseLoss | 空或元素数不等 | 元素数不等（空输入放行） |
| CrossEntropyLoss | pred 为空 | pred 为空 |
| CiouLoss | 空、不等或非 4 倍数 | 同左 |
| DflLoss | 空、n 为 0、target 数不匹配 | 同左 |
| BinaryCrossEntropyLoss | 空或元素数不等 | 元素数不等 |
| FocalLoss | 空或元素数不等 | 元素数不等 |
| HuberLoss | 空或元素数不等 | 元素数不等 |

全部失败码均为 `invalid_argument`。

### 5.2 数值防护对照

| 类 | compute 防护 | gradient 防护 |
|---|---|---|
| MseLoss | double 累加 | 无 |
| CrossEntropyLoss | max 平移 | 无 |
| CiouLoss | 非有限损失置 1.0 | 差分非有限置 0 |
| DflLoss | log 下限 1e-10 | 非有限置 0 |
| BinaryCrossEntropyLoss | eps 下限 | eps 下限 |
| FocalLoss | 仅 p 下限钳制 | p、1-p 钳制 + 非有限置 0 |
| HuberLoss | 分段无溢出风险 | 无 |

### 5.3 序列化对照

| 类 | 默认 | 非默认超参 |
|---|---|---|
| mse / cross_entropy / ciou / dfl | `{"type":...}` | 不适用 |
| binary_cross_entropy | `{"type":"binary_cross_entropy"}` | 追加 `"eps"` |
| focal | `{"type":"focal"}` | 追加 `"alpha"` / `"gamma"` |
| huber | `{"type":"huber"}` | 追加 `"delta"` |

`format_loss` 统一输出 `"loss " + to_string(last_value_) + " (<短名>)"`，短名见 §3 表。`last_value_` 只在 compute 成功后更新，前向失败后 format_loss 显示的是上一次的值。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 MSE 前向与反向

```cpp
#include "AI/neural_network/registry/loss_operators.h"
#include "AI/neural_network/core/tensor.h"

using AI::neural_network::Tensor;
using AI::neural_network::operators::MseLoss;

int main() {
    MseLoss loss;
    Tensor pred({3}, 0.0f), target({3}, 1.0f);

    auto v = loss.compute(pred, target);      // mean(1,1,1) = 1.0
    if (!v.ok()) return 1;

    auto g = loss.gradient(pred, target);     // 每元素 2*(0-1)/3 = -2/3
    return g.ok() ? 0 : 1;
}
```

### 6.2 DFL 软标签梯度

```cpp
#include "AI/neural_network/registry/loss_operators.h"
#include "AI/neural_network/core/tensor.h"

using AI::neural_network::Tensor;
using AI::neural_network::operators::DflLoss;

void demo() {
    DflLoss loss;
    Tensor pred({1, 4});          // [N=1, reg_max=4]
    Tensor target({1}, 1.5f);     // 连续位置 1.5：fl=1, fr=2, frac=0.5
    auto v = loss.compute(pred, target);
    auto g = loss.gradient(pred, target);
    (void)v; (void)g;
}
```

### 6.3 错误处理范式

```cpp
#include "AI/neural_network/registry/loss_operators.h"
#include "mylib/result.hpp"

float loss_or_nan(MseLoss& loss, const Tensor& p, const Tensor& t) {
    auto v = loss.compute(p, t);
    if (!v.ok()) {
        switch (v.error()) {
            case mylib::error_code::invalid_argument:
                // 空输入或元素数不一致
                return std::numeric_limits<float>::quiet_NaN();
            default:
                return std::numeric_limits<float>::quiet_NaN();
        }
    }
    return v.value();
}
```

## 7. 常见问题

**Q：gradient 返回的梯度要不要再除 batch？**

要按你的损失聚合口径决定。本模块的梯度已经除了元素数（或框数）n，如果训练器按 batch 求和而不是求平均，需要自己再缩放。

**Q：CIoU 的梯度为什么是数值差分？**

CIoU 含 max/min 分段与 alpha 对 iou、v 的耦合，闭式求导容易写错。实现用中心差分保证与前向逐参数一致，代价是每次 gradient 多倍前向计算。

**Q：CrossEntropyLoss 怎么喂批量？**

它是单样本接口，pred 是各类 logits，target 首元素是类别索引（越界会 clamp）。批量循环由调用方完成，或用 [../loss/yolov8_loss.md](../loss/yolov8_loss.md) 的复合损失。

**Q：FocalLoss 的 p 取 1.0 会发生什么？**

gradient 路径安全（1-p 钳到 1e-7，非有限值置 0），compute 路径在 `t == 0` 时会算出 inf。训练时保证预测概率严格小于 1。

**Q：序列化里没有的超参去哪了？**

`serialize_config` 只序列化偏离默认值的超参，反序列化方按缺省补回。要做完整状态存档，超参恢复逻辑要与构造默认值一致。
