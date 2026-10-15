# confusion_matrix_calculator

> 模块文件：include/AI/neural_network/training/confusion_matrix_calculator.h（全部方法 inline，无对应 .cpp）
> 职责：静态计算器，基于 IoU 贪心匹配产出混淆矩阵、PR 曲线（含 AP）与 F1 曲线（含最优阈值）。
> 交叉链接：[../README.md](../README.md)、[training_metrics_collector.md](./training_metrics_collector.md)、[dag_trainer.md](./dag_trainer.md)、[training_visualizer.md](./training_visualizer.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

ConfusionMatrixCalculator 把 [training_metrics_collector.md](./training_metrics_collector.md) 攒下的检测结果和 GT 算成三类评估数据。类内全是静态方法，无状态，结果类型直接取自 TrainResult 的嵌套结构。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| IoU、混淆矩阵、PR、F1 计算 | 本模块 | 纯函数，输入只读 |
| 检测与 GT 的累积 | [training_metrics_collector.md](./training_metrics_collector.md) | 本模块不存数据 |
| 结果容器 | TrainResult（[dag_trainer.md](./dag_trainer.md)） | 嵌套结构体定义处 |
| 曲线绘制 | [training_visualizer.md](./training_visualizer.md) | 消费方 |

设计口径（头文件注释）：混淆矩阵 matrix[i][j] 表示 GT 类别 i 被预测为类别 j 的数量；PR 曲线按均匀阈值采样，每个阈值独立做 IoU 匹配；F1 逐点从 PR 算出，取最大值为 best_f1。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/training/confusion_matrix_calculator.h"
```

头文件引入树：

```text
confusion_matrix_calculator.h
├── #include "AI/neural_network/training/dag_trainer.h"               → TrainResult 嵌套结构
├── #include "AI/neural_network/training/training_metrics_collector.h" → DetectionResult / GroundTruth
└── <vector> <string> <algorithm> <numeric> <cmath>
```

Header-only，无独立编译单元。链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

命名空间 `AI::neural_network::training`。

| 类型 | 定义位置 | 说明 |
|---|---|---|
| ConfusionMatrixCalculator | 本模块 | 静态工具类，不可实例化使用 |
| DetectionResult / GroundTruth | [training_metrics_collector.md](./training_metrics_collector.md) | 输入结构 |
| TrainResult::ConfusionMatrix | [dag_trainer.md](./dag_trainer.md) | matrix、class_names、TP/FP/FN/TN |
| TrainResult::PrCurveData | [dag_trainer.md](./dag_trainer.md) | thresholds、precision、recall、average_precision |
| TrainResult::F1CurveData | [dag_trainer.md](./dag_trainer.md) | thresholds、f1_scores、best_f1、best_threshold |

## 4. API 参考

### 4.1 compute_iou（静态）

```cpp
static float compute_iou(float a_l, float a_t, float a_r, float a_b,
                         float b_l, float b_t, float b_r, float b_b);
```

| 参数 | 说明 |
|---|---|
| a_* / b_* | 两个 ltrb 框的左/上/右/下坐标 |

返回 [0,1] 的 IoU。交集宽高按 max(0,·) 截断，两框面积为负尺寸按 0 计，并集 <= 0 时返回 0。无失败分支。

### 4.2 compute_confusion_matrix（静态）

```cpp
static TrainResult::ConfusionMatrix compute_confusion_matrix(
    const std::vector<DetectionResult>& detections,
    const std::vector<GroundTruth>& ground_truths,
    int num_classes,
    float iou_threshold = 0.5f);
```

| 参数 | 说明 |
|---|---|
| detections | 检测结果，内部拷贝后按 confidence 降序排列 |
| ground_truths | GT 列表，内部拷贝以标记匹配状态 |
| num_classes | 矩阵维度，同时限定类别 ID 合法范围 |
| iou_threshold | 匹配阈值，默认 0.5 |

算法（与实现一致）：

1. 建 num_classes × num_classes 全零矩阵，class_names 自动生成 `"class_<i>"`。
2. 检测按 confidence 降序（std::sort，平局顺序不保证）。
3. 每个检测在同类别、未匹配的 GT 里找 IoU 最高的；IoU >= iou_threshold 记 TP 并占用该 GT，否则记 FP。
4. 剩余未匹配 GT 记 FN；TN 恒为 0（目标检测无此概念）。

返回填好计数的 ConfusionMatrix。无失败分支。

### 4.3 compute_pr_curve（静态）

```cpp
static TrainResult::PrCurveData compute_pr_curve(
    const std::vector<DetectionResult>& detections,
    const std::vector<GroundTruth>& ground_truths,
    int num_classes,
    int num_thresholds = 101,
    float iou_threshold = 0.5f);
```

| 参数 | 说明 |
|---|---|
| detections / ground_truths | 输入数据，匹配口径同 §4.2 |
| num_classes | 保留参数，当前实现不使用（(void) 弃值，预留给按类别分开计算） |
| num_thresholds | 采样点数，默认 101 |
| iou_threshold | 匹配阈值，默认 0.5 |

阈值生成：`thresholds[i] = 1 - i / (num_thresholds - 1)`，即从 1.0 均匀降到 0.0，含两端。每个阈值独立重置匹配状态，筛出 confidence >= threshold 的检测（检测已降序，低置信度段直接 break）贪心匹配，得 tp/fp：

```text
precision = tp / (tp + fp)   （tp+fp 为 0 时取 0）
recall    = tp / total_gt    （total_gt 为 0 时走空数据分支）
```

AP 用梯形法累加 `Δrecall × (precision[i]+precision[i-1])/2`，最后 `max(0, ap)`。无失败分支。

### 4.4 compute_f1_curve（静态）

```cpp
static TrainResult::F1CurveData compute_f1_curve(
    const TrainResult::PrCurveData& pr_curve_data);
```

| 参数 | 说明 |
|---|---|
| pr_curve_data | compute_pr_curve 的输出 |

逐点 `F1 = 2pr/(p+r)`（p+r <= 0 时取 0），严格大于当前 best_f1 才更新，平局保留先出现的点。best_threshold 取最优 F1 对应的阈值。无失败分支。

## 5. 行为详解

### 5.1 错误码对照

| 接口 | 失败分支 |
|---|---|
| 全部接口 | 无，均为纯计算返回结构体 |

输入非法（空列表、类别越界、阈值怪值）都走 §5.4 的边界行为，不报错。

### 5.2 匹配口径

三处计算共用同一套贪心口径：

| 规则 | 说明 |
|---|---|
| 同类别匹配 | class_id 不同的 GT 与检测之间不做匹配 |
| 每检测一个 GT | 取未匹配 GT 中 IoU 最高者，达标即占用 |
| 每 GT 只被占一次 | 后续检测只能找剩下的 GT |
| 优先级 | confidence 高的检测先挑 |

⚠️ 混淆矩阵的非对角元：匹配限定同类别，matrix[gt_cls][det_cls] 只会落在对角线上，分类错误不会体现在非对角格。矩阵目前的价值是对角线计数与 TP/FP/FN 汇总，"GT 类别 i 被预测为 j"的注释语义在当前算法下不成立，列入待确认清单。

### 5.3 计数一致性

| 计数 | 口径 |
|---|---|
| true_positives | 检测匹配达标次数。类别 ID 越界时计数照加，但不写入矩阵 |
| false_positives | 未匹配或 IoU 不足的检测数 |
| false_negatives | 未匹配的 GT 数 |
| true_negatives | 恒 0 |

矩阵格子的总和可能小于 true_positives，差值来自类别越界的输入。

### 5.4 边界行为

| 情况 | 行为 |
|---|---|
| 空检测或空 GT（PR 计算） | thresholds 整段填 0.0f（不是均匀斜坡），precision/recall 全 0，AP = 0 |
| num_thresholds == 1 | 阈值公式除零，thresholds[0] 为 NaN，后续比较行为未定义，传值应 >= 2 |
| num_thresholds <= 0 | 空曲线，AP 计算循环不执行，AP = 0 |
| num_classes <= 0 | 矩阵 0 行，TP/FP/FN 照常统计 |
| PR 三数组长度不一致 | compute_f1_curve 按 thresholds.size() 取下标，precision/recall 更短会越界读，调用方保证三者同长（compute_pr_curve 的输出天然同长） |
| best_f1 全为 0 | best_threshold 保持初始值 0.0f |

### 5.5 数值细节

compute_iou 与 [task_aligned_assigner.md](./task_aligned_assigner.md) 的私有 IoU 不同：这里面积不设 1e-9 下限，并集 <= 0 直接返回 0。AP 的梯形法按 recall 差分累加，阈值从 1.0 递减时 recall 单调不减，Δrecall 一般非负，最终仍钳到 0 以上。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 混淆矩阵

```cpp
#include "AI/neural_network/training/confusion_matrix_calculator.h"
#include "AI/neural_network/training/training_metrics_collector.h"

#include <vector>

using AI::neural_network::training::ConfusionMatrixCalculator;
using AI::neural_network::training::DetectionResult;
using AI::neural_network::training::GroundTruth;

int count_tp() {
    DetectionResult det;
    det.class_id = 1;
    det.confidence = 0.9f;
    det.l = 0; det.t = 0; det.r = 10; det.b = 10;

    GroundTruth gt;
    gt.class_id = 1;
    gt.l = 0; gt.t = 0; gt.r = 10; gt.b = 10;

    auto cm = ConfusionMatrixCalculator::compute_confusion_matrix(
        {det}, {gt}, 2, 0.5f);
    return cm.true_positives;   // 1
}
```

### 6.2 PR 与 F1 曲线

```cpp
#include "AI/neural_network/training/confusion_matrix_calculator.h"
#include "AI/neural_network/training/training_metrics_collector.h"

#include <vector>

using AI::neural_network::training::ConfusionMatrixCalculator;
using AI::neural_network::training::DetectionResult;
using AI::neural_network::training::GroundTruth;

float best_f1_threshold(const std::vector<DetectionResult>& dets,
                        const std::vector<GroundTruth>& gts) {
    auto pr = ConfusionMatrixCalculator::compute_pr_curve(dets, gts, 2, 101, 0.5f);
    auto f1 = ConfusionMatrixCalculator::compute_f1_curve(pr);
    return f1.best_threshold;
}
```

## 7. 常见问题

**Q：混淆矩阵的非对角线为什么全是 0？**

匹配阶段限定同类别 GT 与检测配对，落进矩阵的 (gt_cls, det_cls) 永远相等。错分类型不会进非对角格，这是当前算法的既定行为，不是数据问题。

**Q：class_names 能自定义吗？**

compute_confusion_matrix 固定生成 "class_0、class_1..."。[training_metrics_collector.md](./training_metrics_collector.md) 的 set_class_names 不参与这里的计算，要显示自定义名得在消费端替换标签。

**Q：TN 为什么恒为 0？**

目标检测里"正确地没检测出东西"没有可数的对象，计数无从谈起，代码直接置 0。

**Q：num_thresholds 传 1 或 0 会怎样？**

传 1 会除零，阈值数组出现 NaN，不要这么用。传 0 或负数得到空曲线、AP=0。稳妥区间是 2 起步，常规用 101。

**Q：AP 是标准 mAP 吗？**

不是多类平均。这里是单组检测与 GT 的单类聚合 AP，梯形法近似 PR 曲线下面积，不做 VOC 的 11 点插值或 COCO 的多 IoU 平均。类别平均要在上层按类分别算再平均。

**Q：compute_f1_curve 的输入可以手拼吗？**

可以，但 thresholds、precision、recall 三个数组必须一样长，实现按下标一一对应取值，长度不齐会越界读。
