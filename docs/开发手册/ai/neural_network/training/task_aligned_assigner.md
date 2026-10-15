# task_aligned_assigner

> 模块文件：include/AI/neural_network/training/task_aligned_assigner.h（声明）+ src/AI/neural_network/training/task_aligned_assigner.cpp（实现）
> 职责：Task-Aligned 目标分配，按 score^α × IoU^β 的对齐度为每个 GT 选 top-k 正样本并产出归一化软标签。
> 交叉链接：[../README.md](../README.md)、[assigner.md](./assigner.md)、[cqglw_taa_assigner.md](./cqglw_taa_assigner.md)、[../registry/assigner_registry.md](../registry/assigner_registry.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

TaskAlignedAssigner 派生自 [assigner.md](./assigner.md) 的 AssignerBase，实现 TOOD / RTMDet / Ultralytics YOLOv8 一系的 Task-Aligned 分配策略，语义对齐旧分支 `AI::network::compatible::yolov8::task_aligned_assigner`（生产验证）。

分配流程三步：算候选的 IoU 与对齐度，每 GT 取 top-k，最后归一化软标签。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 对齐度分配算法 | 本模块 | center-in-GT 过滤、topk 选择、软标签归一化 |
| 分配接口与结果结构 | [assigner.md](./assigner.md) | Target、AssignerResult |
| GT 张量解析 | 本模块 parse_tensor_targets | [N,5] Tensor → Target 列表 |
| 注册与按名创建 | [../registry/assigner_registry.md](../registry/assigner_registry.md) | 类型名 `"task_aligned"` |

⚠️ 坐标口径：本实现把 pred_boxes 的四个值当 ltrb 边界用（compute_iou 与中心回退都按角点解释），与 [assigner.md](./assigner.md) §5.2 记录的 xcycwh 注释口径冲突。以代码为准，调用时传 ltrb，该冲突已列入待确认清单。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/training/task_aligned_assigner.h"
```

头文件引入树：

```text
task_aligned_assigner.h
├── #include "AI/neural_network/training/assigner.h"   → AssignerBase / Target / AssignerResult
├── #include "AI/neural_network/core/tensor.h"         → Tensor
└── <vector> <array> <utility> <string> <map> <any>
```

实现文件追加引入 `<algorithm>`、`<cmath>`。链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

命名空间 `AI::neural_network::training`。

| 类型 | 定义位置 | 说明 |
|---|---|---|
| TaskAlignedAssigner | 本模块 | AssignerBase 派生类 |
| Target / AssignerResult | [assigner.md](./assigner.md) | GT 框与分配结果 |
| Tensor | [../core/tensor.md](../core/tensor.md) | parse_tensor_targets 的输入 |

超参四个，全部是私有成员：

| 成员 | 默认值 | 构造参数 | configure 键 |
|---|---|---|---|
| topk_ | 13 | topk | `"topk"` |
| alpha_ | 0.5f | alpha | `"alpha"` |
| beta_ | 6.0f | beta | `"beta"` |
| eps_ | 1e-9f | 无（仅 configure 可改） | `"eps"` |

## 4. API 参考

### 4.1 构造函数

```cpp
TaskAlignedAssigner(int topk = 13, float alpha = 0.5f, float beta = 6.0f);
```

| 参数 | 说明 |
|---|---|
| topk | 每个 GT 选取的正样本数，默认 13（官方值） |
| alpha | 分类分数指数，默认 0.5 |
| beta | IoU 指数，默认 6.0 |

eps_ 固定 1e-9f 初始化。构造不校验取值。无失败分支。

### 4.2 assign

```cpp
mylib::result<AssignerResult> assign(
    const std::vector<std::pair<float, float>>& anchor_centers,
    const std::vector<std::array<float, 4>>& pred_boxes,
    const std::vector<std::vector<float>>& pred_scores,
    const std::vector<Target>& gt_targets) const override;
```

| 参数 | 说明 |
|---|---|
| anchor_centers | 锚点固定网格中心；长度不足时缺失项回退到预测框中心 |
| pred_boxes | 逐锚点预测框，本实现按 ltrb 解释（见 §1 的口径提示） |
| pred_scores | 逐锚点各类别得分，内部做 sigmoid |
| gt_targets | GT 列表（Target，ltrb） |

输出长度以 pred_boxes.size() 为准。空 GT、空预测或类别维为 0 时直接返回全负样本。本接口没有失败分支，恒返回 success。

### 4.3 configure

```cpp
void configure(const std::map<std::string, std::any>& params) override;
```

| 键 | 期望类型 | 说明 |
|---|---|---|
| `"topk"` | int 或 double | double 会截断成 int（JSON 数字路径） |
| `"alpha"` | double 或 float | 先试 double 再试 float（config_parser 存 JSON number 为 double） |
| `"beta"` | double 或 float | 同上 |
| `"eps"` | double 或 float | 同上 |

缺键保持原值；类型不匹配或 any_cast 抛异常时静默忽略，无错误反馈。无返回值。

### 4.4 parse_tensor_targets（静态）

```cpp
static std::vector<Target> parse_tensor_targets(const Tensor& target_tensor);
```

| 参数 | 说明 |
|---|---|
| target_tensor | 期望形状 [N, 5]，每行 `[class_id, l, t, r, b]` |

成功返回 Target 列表。形状不是二维、第二维不是 5、或张量为空时返回空 vector，不报错。

### 4.5 type / 参数访问器

```cpp
std::string type() const override;   // 恒返回 "task_aligned"
int topk() const;
float alpha() const;
float beta() const;
```

无失败分支。

### 4.6 私有工具

| 方法 | 说明 |
|---|---|
| compute_iou | 两个 ltrb 框的 IoU，面积下限 1e-9，并集 ≤ 1e-9 时返回 0 |
| sigmoid_ | 输入先钳到 [-100, 100] 再算 1/(1+exp(-x)) |

## 5. 行为详解

### 5.1 错误码对照

| 接口 | 失败分支 |
|---|---|
| assign | 无，恒 success（空输入返回全负样本） |
| configure | 无（void，坏参静默忽略） |
| parse_tensor_targets | 无（形状不符返回空列表） |
| 构造、type、访问器 | 无 |

### 5.2 分配流程

1. 候选筛选：anchor 中心（anchor_centers 优先，缺失回退预测框中心）落在 GT 的 ltrb 内，且与 GT 的 IoU > 0，才进入候选。只有候选参与对齐度计算与最佳值统计，非候选的 align 恒为 0。
2. 对齐度：`align = (sigmoid(score) + eps)^alpha × (iou + eps)^beta`，score 取 pred_scores[i][gt.class_id]。
3. top-k：每个 GT 把候选按 align 降序（std::sort，平局顺序不保证）取前 topk 个；锚点一旦分配给前面的 GT 就跳过，被占的名额不补给后续候选，但计入 taken 之前先查重。
4. 软标签：对已分配锚点 `soft = min(1, align × max_iou / (best_align + eps))`，其中 best_align、max_iou 是该 GT 在候选集上的最大对齐度与最大 IoU。最佳锚点的软标签约等于该 GT 的最大 IoU，不是恒 1.0。

### 5.3 边界行为

| 情况 | 行为 |
|---|---|
| num_gt 或 num_pred 或 num_classes 为 0 | 全部负样本，num_neg = num_pred |
| topk_ <= 0 | 无正样本 |
| GT 的 class_id 越界 | score 记 0，但 (0+eps)^alpha 非零，align 仍大于 0，该 GT 可能拿到极小对齐度的正样本 |
| IoU 为 0 | 不是候选，即使中心在 GT 内 |
| best_align <= eps 或 soft 输入为 0 | 跳过归一化，target_scores 保持原 align 值 |
| anchor_centers 比 pred_boxes 短 | 缺失段回退预测框中心（按 ltrb 取中点） |
| anchor_centers 比 pred_boxes 长 | 多余项忽略，输出长度跟 pred_boxes |

### 5.4 结果字段约定

target_gt_inds、target_classes、target_boxes、target_scores 长度都是 num_pred，负样本分别置 -1、-1、`Target{-1,0,0,0,0}`、0.0f。target_weights 恒为空（本分配器不启用样本权重，消费端按全 1.0 处理，见 [assigner.md](./assigner.md) §5.3）。num_pos + num_neg = num_pred。

### 5.5 GT 冲突顺序

多个 GT 争同一锚点时，按 gt_targets 下标从小到大处理，先处理的 GT 先占。锚点数量紧张时排在后面的 GT 可能拿不满 topk，甚至颗粒无收。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 直接分配

```cpp
#include "AI/neural_network/training/task_aligned_assigner.h"

#include <array>
#include <utility>
#include <vector>

using AI::neural_network::training::AssignerResult;
using AI::neural_network::training::Target;
using AI::neural_network::training::TaskAlignedAssigner;

AssignerResult assign_demo() {
    TaskAlignedAssigner assigner(13, 0.5f, 6.0f);

    std::vector<std::pair<float, float>> centers = {{10.0f, 10.0f}, {20.0f, 20.0f}};
    std::vector<std::array<float, 4>> boxes = {
        {0.0f, 0.0f, 20.0f, 20.0f},   // ltrb
        {15.0f, 15.0f, 30.0f, 30.0f},
    };
    std::vector<std::vector<float>> scores = {{2.0f, -1.0f}, {0.5f, 0.5f}};
    std::vector<Target> gts = {Target{0, 0.0f, 0.0f, 25.0f, 25.0f}};

    auto result = assigner.assign(centers, boxes, scores, gts);
    return result.value();   // 本接口恒 success
}
```

### 6.2 从张量解析 GT 并经注册表创建

```cpp
#include "AI/neural_network/training/task_aligned_assigner.h"
#include "AI/neural_network/registry/assigner_registry.h"
#include "AI/neural_network/core/tensor.h"

#include <vector>

using AI::neural_network::Tensor;
using AI::neural_network::registry::AssignerRegistry;
using AI::neural_network::training::Target;
using AI::neural_network::training::TaskAlignedAssigner;

std::vector<Target> load_targets(const Tensor& t) {
    // 形状不是 [N,5] 时返回空列表，调用方自行决定跳过还是报错
    return TaskAlignedAssigner::parse_tensor_targets(t);
}

bool use_registry(const Tensor& t) {
    std::vector<Target> gts = load_targets(t);
    auto holder = AssignerRegistry::create("task_aligned");
    if (!holder.ok()) return false;
    auto assigner = std::static_pointer_cast<TaskAlignedAssigner>(holder.value());
    return assigner->type() == "task_aligned" && !gts.empty();
}
```

## 7. 常见问题

**Q：pred_boxes 到底传 xcycwh 还是 ltrb？**

传 ltrb。本实现的 IoU 计算和中心回退都把四个值当左上右下边界。assigner.h 的注释写 xcycwh，与代码不符，以代码为准，口径统一问题在待确认清单里跟踪。

**Q：assign 什么时候返回失败？**

从不返回失败。空 GT、空预测、类别维为 0 都走"全负样本"的正常返回。调用方仍按 result 约定检查 ok()，以便接口升级时不用改调用点。

**Q：软标签为什么最大值不是 1？**

归一化公式是 align × max_iou / (best_align + eps)，上限约等于该 GT 的最大 IoU。这是官方语义：最佳锚点的软标签接近它的 IoU，次优按对齐度相对衰减。

**Q：topk 是每个 GT 都选 13 个吗？**

是每 GT 独立选 topk 个，不是全局。候选不足 topk 时按实际数量分配，前面的 GT 先占锚点，后面的 GT 可能分不到。

**Q：configure 传错类型会报错吗？**

不会。键值类型不匹配被 try/catch 吞掉，对应参数保持原值。配置落盘后建议用 topk()/alpha()/beta() 回读确认。

**Q：一个锚点可能被两个 GT 重复分配吗？**

不会。is_assigned 标记保证一个锚点只归属一个 GT，先处理的 GT 优先。
