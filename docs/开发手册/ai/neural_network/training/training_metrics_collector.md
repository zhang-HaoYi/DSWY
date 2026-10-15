# training_metrics_collector

> 模块文件：include/AI/neural_network/training/training_metrics_collector.h（声明）+ src/AI/neural_network/training/training_metrics_collector.cpp（实现）
> 职责：收集逐 epoch 的 loss/accuracy/lr 与逐批检测结果，算混淆矩阵、PR 曲线、F1 曲线，最后填入 TrainResult。
> 交叉链接：[../README.md](../README.md)、[dag_trainer.md](./dag_trainer.md)、[confusion_matrix_calculator.md](./confusion_matrix_calculator.md)、[training_visualizer.md](./training_visualizer.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

TrainingMetricsCollector 是训练指标的中转站。训练循环往里塞数据，三个 compute_* 把计算委托给 [confusion_matrix_calculator.md](./confusion_matrix_calculator.md)，fill_result 把结果搬进 TrainResult。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 指标收集与缓存 | 本模块 | epoch 曲线、扁平检测列表 |
| 混淆矩阵/PR/F1 计算 | [confusion_matrix_calculator.md](./confusion_matrix_calculator.md) | 本模块只做委托与缓存 |
| 结果容器 | TrainResult（[dag_trainer.md](./dag_trainer.md)） | fill_result 的写入目标 |
| 可视化 | [training_visualizer.md](./training_visualizer.md) | 消费曲线数据，不在本模块 |

构造时拷贝 TrainConfig::VisualizationConfig，但本模块的实现在计算路径上不读它，启用与否由调用方把控。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/training/training_metrics_collector.h"
```

头文件引入树：

```text
training_metrics_collector.h
├── #include "AI/neural_network/training/dag_trainer.h"   → TrainConfig::VisualizationConfig / TrainResult
└── <string> <vector> <map> <memory>
```

实现文件追加引入：

```text
training_metrics_collector.cpp
├── #include "AI/neural_network/training/confusion_matrix_calculator.h"
├── #include "message/print.hpp"     （已引入，实现体内未见调用）
└── <algorithm> <numeric>
```

链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

命名空间 `AI::neural_network::training`。

| 类型 | 定义位置 | 说明 |
|---|---|---|
| DetectionResult | 本模块 | 单个检测结果（含匹配状态） |
| GroundTruth | 本模块 | 单条 GT 标注 |
| TrainingMetricsCollector | 本模块 | 收集器类 |
| TrainResult::ConfusionMatrix / PrCurveData / F1CurveData | [dag_trainer.md](./dag_trainer.md) | 计算结果容器 |

### 3.1 DetectionResult

| 字段 | 默认值 | 说明 |
|---|---|---|
| class_id | -1 | 预测类别 |
| confidence | 0.0f | 置信度 |
| l / t / r / b | 0.0f | 检测框左/上/右/下边界 |
| matched | false | 是否已与某个 GT 匹配 |
| gt_class_id | -1 | 匹配到的 GT 类别，未匹配为 -1 |
| iou | 0.0f | 与匹配 GT 的 IoU |

### 3.2 GroundTruth

| 字段 | 默认值 | 说明 |
|---|---|---|
| class_id | -1 | 真实类别 |
| l / t / r / b | 0.0f | GT 框边界 |

## 4. API 参考

### 4.1 构造函数

```cpp
explicit TrainingMetricsCollector(const TrainConfig::VisualizationConfig& vis_cfg);
```

| 参数 | 说明 |
|---|---|
| vis_cfg | 可视化配置，按值拷贝进 vis_cfg_ |

无失败分支。

### 4.2 record_epoch

```cpp
void record_epoch(int epoch, float loss, float accuracy, float lr);
```

| 参数 | 说明 |
|---|---|
| epoch | 本实现不读取该值，仅按调用顺序追加 |
| loss / accuracy / lr | 追加到 losses_ / accuracies_ / learning_rates_ |

三条曲线按同一调用顺序平行增长。无失败分支。

### 4.3 record_detections

```cpp
void record_detections(std::vector<DetectionResult> detections,
                       std::vector<GroundTruth> ground_truths,
                       int num_classes);
```

| 参数 | 说明 |
|---|---|
| detections | 按值接收，逐个 move 进扁平累积表 |
| ground_truths | 同上 |
| num_classes | 类别总数，含不含背景由数据集定义决定 |

多次调用是追加语义，跨 batch/epoch 累积。num_classes_ 每次被整体覆盖，以最后一次调用为准。无失败分支。

### 4.4 compute_confusion_matrix

```cpp
void compute_confusion_matrix(float iou_threshold);
```

| 参数 | 说明 |
|---|---|
| iou_threshold | 判定检测正确的 IoU 阈值 |

用当前扁平检测与 GT 调 ConfusionMatrixCalculator::compute_confusion_matrix，结果缓存到 confusion_matrix_。无失败分支。

### 4.5 compute_pr_curve

```cpp
void compute_pr_curve(int num_thresholds);
```

| 参数 | 说明 |
|---|---|
| num_thresholds | 置信度采样点数，均匀分布在 [0,1] |

委托 ConfusionMatrixCalculator::compute_pr_curve，结果缓存到 pr_curve_。无失败分支。

### 4.6 compute_f1_curve

```cpp
void compute_f1_curve(int num_thresholds);
```

若 pr_curve_.precision 为空，先用同一个 num_thresholds 调 compute_pr_curve；随后委托 compute_f1_curve(pr_curve_)，结果缓存到 f1_curve_。无失败分支。

### 4.7 访问器与 fill_result

```cpp
const TrainResult::ConfusionMatrix& confusion_matrix() const;
const TrainResult::PrCurveData& pr_curve() const;
const TrainResult::F1CurveData& f1_curve() const;
const std::vector<float>& losses() const;
const std::vector<float>& accuracies() const;
const std::vector<float>& learning_rates() const;
void set_class_names(const std::vector<std::string>& names);
const std::vector<std::string>& class_names() const;
void fill_result(TrainResult& result) const;
```

fill_result 的写入条件（与实现一致）：

| 目标字段 | 条件 |
|---|---|
| result.train_accuracies | accuracies_ 非空 |
| result.learning_rates | learning_rates_ 非空 |
| result.confusion_matrix | matrix.size() > 0 |
| result.pr_curve | precision 非空 |
| result.f1_curve | f1_scores 非空 |

条件不满足时保持 result 原值，不清空。无失败分支。

⚠️ fill_result 不写 losses_。losses_ 只能经 losses() 访问器取，"将收集的指标填充到 TrainResult"的注释与实现不一致，列入待确认清单。

## 5. 行为详解

### 5.1 错误码对照

| 接口 | 失败分支 |
|---|---|
| 全部接口 | 无，均为 void 或 const 引用返回 |

本模块不使用 mylib::result。空数据调用 compute_* 时行为由 ConfusionMatrixCalculator 决定，见 [confusion_matrix_calculator.md](./confusion_matrix_calculator.md)。

### 5.2 数据累积与覆盖

| 操作 | 效果 |
|---|---|
| record_epoch 多次 | 三条曲线各追加一个点，丢失 epoch 编号信息 |
| record_detections 多次 | 检测与 GT 两份扁平表持续追加 |
| record_detections 的 num_classes | 覆盖写，最后一次生效 |
| compute_* 重复调用 | 整体重算并覆盖缓存 |
| fill_result | 只覆盖非空项，不动 result 其他字段 |

### 5.3 缓存依赖

compute_f1_curve 依赖 PR 曲线。pr_curve_ 已有缓存时直接用缓存，此时 num_thresholds 参数不生效；要按新采样点数重算 F1，先显式调 compute_pr_curve 覆盖缓存。

### 5.4 未使用成员

头文件声明的 all_detections_ 与 all_ground_truths_（按批嵌套的列表）在实现里没有任何写入或读取，实际数据走 all_detections_flat_ 与 all_ground_truths_flat_ 两条扁平表。class_names_ 只做存储与回读，本模块不参与任何计算。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 记录并填充结果

```cpp
#include "AI/neural_network/training/training_metrics_collector.h"

#include <vector>

using AI::neural_network::training::DetectionResult;
using AI::neural_network::training::GroundTruth;
using AI::neural_network::training::TrainConfig;
using AI::neural_network::training::TrainResult;
using AI::neural_network::training::TrainingMetricsCollector;

void collect_and_fill(const TrainConfig::VisualizationConfig& vis_cfg,
                      TrainResult& out) {
    TrainingMetricsCollector collector(vis_cfg);
    collector.set_class_names({"cat", "dog"});

    for (int epoch = 0; epoch < 3; ++epoch) {
        collector.record_epoch(epoch, 0.5f - 0.1f * epoch, 0.8f, 1e-3f);
    }

    DetectionResult det;
    det.class_id = 0;
    det.confidence = 0.9f;
    det.l = 0; det.t = 0; det.r = 10; det.b = 10;

    GroundTruth gt;
    gt.class_id = 0;
    gt.l = 0; gt.t = 0; gt.r = 10; gt.b = 10;

    collector.record_detections({det}, {gt}, 2);
    collector.compute_confusion_matrix(0.5f);
    collector.compute_f1_curve(100);
    collector.fill_result(out);
}
```

### 6.2 单独取曲线数据

```cpp
#include "AI/neural_network/training/training_metrics_collector.h"

#include <vector>

using AI::neural_network::training::TrainingMetricsCollector;

std::vector<float> loss_curve(const TrainingMetricsCollector& c) {
    // fill_result 不搬 losses_，训练曲线要从访问器取
    return c.losses();
}
```

## 7. 常见问题

**Q：fill_result 之后 TrainResult 里没有 loss 曲线？**

对。fill_result 只写 train_accuracies、learning_rates、confusion_matrix、pr_curve、f1_curve，losses_ 要用 losses() 访问器自己搬。

**Q：record_epoch 的 epoch 参数有什么用？**

实现不读它，三个曲线按调用顺序追加。曲线横轴的 epoch 编号由消费方按下标还原，中间缺 epoch 时无法从本模块察觉。

**Q：多个 batch 的检测结果怎么合并？**

反复调 record_detections，参数按值接收后 move 进扁平累积表。注意 num_classes 每次覆盖，混批次调用时保持类别总数一致。

**Q：compute_f1_curve 传的 num_thresholds 什么时候生效？**

只在 PR 曲线还没缓存时生效。已有缓存就直接拿去算 F1，想换采样点数要先重新 compute_pr_curve。

**Q：fill_result 会把 TrainResult 的旧数据清掉吗？**

不会。空数据项保持 result 原值，适合分阶段填充；要重算全部指标，先重新 record 与 compute，非空缓存会覆盖 result 对应字段。

**Q：class_names 传进去会被用在哪里？**

本模块只存和回读，混淆矩阵的行列标签由消费方（比如 [training_visualizer.md](./training_visualizer.md)）自行取用。
