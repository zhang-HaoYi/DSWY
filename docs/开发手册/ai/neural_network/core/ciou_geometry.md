# ciou_geometry

> 模块文件：声明 `include/AI/neural_network/core/ciou_geometry.h`（header-only，全部实现内联在头文件中，无对应 `.cpp`）
> 职责：CIoU 中心距平方 ρ² 的单一事实源，供损失前向、损失反向与分配器几何门控共用。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[loss.md](./loss.md)、[../loss/yolov8_loss.md](../loss/yolov8_loss.md)、[../training/cqglw_taa_assigner.md](../training/cqglw_taa_assigner.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. API 参考](#3-api-参考)
- [4. 行为详解](#4-行为详解)
- [5. 完整示例](#5-完整示例)
- [6. 常见问题](#6-常见问题)

## 1. 模块定位

CIoU 中心距平方 ρ² 在三处使用：`ciou_forward` 的距离项、`ciou_grad` 距离项全导数、`CqglwTaaAssigner::geo_weight` 的几何门控分子。本模块把该表达式收敛为一个内联纯函数，三处共用同一实现。

| 使用方 | 用途 |
|---|---|
| 损失侧 `ciou_forward` | 前向距离项 d2/c |
| 损失侧 `ciou_grad` | 距离项全导数里的 d2 |
| `CqglwTaaAssigner::geo_weight` | 几何门控 w_geo 的分子 |

设计要点：

1. 函数体与三处原内联表达式 `(px-tx)*(px-tx)+(py-ty)*(py-ty)` 逐运算相同：先各自相减、再各自平方、最后同序相加。IEEE-754 下结果位模式一致，抽取不移动任何 loss 数值基线。
2. 采用同源纯函数而不是复用运行时产出，因为 `assign()` 先于 loss 的 CIoU 执行，运行时取不回 loss 已算的 ρ²，也没有历史反向通道。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/core/ciou_geometry.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| 无 |  | 头文件不引入任何标准库或其他头 |
| `mylib_ai_neural_network` | 链接目标 | 随 `src/AI/neural_network/CMakeLists.txt` 构建的静态库，本模块无独立编译单元 |

## 3. API 参考

### 3.1 `ciou_center_dist2`

```cpp
inline float ciou_center_dist2(float px, float py, float tx, float ty);
```

命名空间：`AI::neural_network::core`。

| 参数 | 类型 | 说明 |
|---|---|---|
| `px` | `float` | 预测框中心 x |
| `py` | `float` | 预测框中心 y |
| `tx` | `float` | GT 框中心 x |
| `ty` | `float` | GT 框中心 y |

| 返回值 | 说明 |
|---|---|
| `float` | `(px-tx)² + (py-ty)²`，即 ρ²，恒为非负数 |

处理流程（与实现一致）：

1. `dx = px - tx`，`dy = py - ty`。
2. 返回 `dx*dx + dy*dy`。

## 4. 行为详解

| 场景 | 行为 |
|---|---|
| 两框中心重合 | 返回 `0.0f` |
| 输入含 NaN / Inf | 按 IEEE-754 浮点运算传播，函数不做检查 |
| 大坐标差 | 平方运算可能溢出为 `inf`，函数不做缩放 |

> ⚠️ 位级一致是本模块的契约。若要改写表达式（例如换成 `std::pow` 或改变运算顺序），损失与分配器的数值基线会随之移动，必须同步复测 loss 对拍。

## 5. 完整示例

```cpp
#include <iostream>
#include "AI/neural_network/core/ciou_geometry.h"

int main() {
    // ① 计算预测框中心 (3,4) 与 GT 框中心 (0,0) 的 ρ²
    float d2 = AI::neural_network::core::ciou_center_dist2(3.0f, 4.0f, 0.0f, 0.0f);
    // ② 打印结果
    std::cout << d2 << "\n";
    return 0;
}
```

预期输出：

```text
25
```

## 6. 常见问题

**为什么不直接在三个调用点各写一遍加减乘？**
三处曾经各写一份内联表达式，改一处漏两处的风险由人工承担。收敛为单函数后，语义修正只需改一行，且当前实现保证位级一致，不产生数值回归。

**这个函数和 CIoU 损失是什么关系？**
它只提供 ρ² 这一项。完整 CIoU 还包含 IoU 项和宽高比项（v 与 α），在 [../loss/yolov8_loss.md](../loss/yolov8_loss.md) 对应实现中计算。
