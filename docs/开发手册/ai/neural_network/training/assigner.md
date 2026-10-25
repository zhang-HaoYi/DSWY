# assigner

> 模块文件：include/AI/neural_network/training/assigner.h（全部实现内联在头文件中，无对应 .cpp）
> 职责：定义检测训练中 GT→预测锚点目标分配的抽象接口与结果数据结构（Target、AssignerResult、AssignerBase、AssignerFactory）。
> 交叉链接：[../README.md](../README.md)、[../registry/assigner_registry.md](../registry/assigner_registry.md)、[task_aligned_assigner.md](./task_aligned_assigner.md)、[cqglw_taa_assigner.md](./cqglw_taa_assigner.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

AssignerBase 是目标分配器的抽象基类。训练循环把锚点中心、预测框、预测得分和 GT 列表交给 `assign`，拿到每个锚点的正负样本归属、目标类别、目标框和软标签分数。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 分配接口与结果结构 | 本模块 | 纯抽象，不含算法 |
| 具体分配算法 | [task_aligned_assigner.md](./task_aligned_assigner.md)、[cqglw_taa_assigner.md](./cqglw_taa_assigner.md) | 派生自 AssignerBase |
| 工厂注册与按名创建 | [../registry/assigner_registry.md](../registry/assigner_registry.md) | AssignerFactory 的容器 |
| 分配结果消费 | 训练循环（[dag_trainer.md](./dag_trainer.md) 等） | 本模块不涉及损失计算 |

设计约束（来自头文件注释）：

1. 全程用 `mylib::result` 报告失败，不抛异常。
2. 跨平台，仅依赖 C++17/20 标准库。
3. 头文件自包含，除 `mylib/result.hpp` 外不依赖本库其他头。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/training/assigner.h"
```

头文件引入树：

```text
assigner.h
├── #include "mylib/result.hpp"
└── <vector> <array> <utility> <string> <functional> <memory> <map> <any>
```

本模块没有实现文件，类型随头文件使用，无需单独链接编译单元。所属静态库仍为 `mylib_ai_neural_network`。

## 3. 类型定义

命名空间 `AI::neural_network::training`。

| 类型 | 定义位置 | 说明 |
|---|---|---|
| Target | 本模块 | 单个 GT 框，ltrb 边距表示 |
| AssignerResult | 本模块 | 逐锚点分配结果 |
| AssignerBase | 本模块 | 抽象基类，纯虚 `assign` / `type`；含可重写 `configure` 与 `config_keys` |
| AssignerKeySpec | 本模块 | 配置键规格（键名 + map_only + 一行摘要），键表归位 C1 的表结构 |
| AssignerFactory | 本模块 | `std::function<std::unique_ptr<AssignerBase>()>`，供注册表插件化 |

### 3.1 Target

```cpp
struct Target {
    int class_id = -1;
    float l = 0, t = 0, r = 0, b = 0;
};
```

| 字段 | 默认值 | 说明 |
|---|---|---|
| class_id | -1 | GT 类别，-1 表示无效 |
| l / t / r / b | 0 | GT 框的左/上/右/下边界，与预测框同坐标系 |

⚠️ 头文件顶部注释与 `assign` 参数注释把 GT 描述为 xcycwh 格式，但结构体字段是 l/t/r/b（ltrb）。以结构体定义为准，注释口径不一致已列入待确认清单。

### 3.2 AssignerResult

```cpp
struct AssignerResult {
    std::vector<int> target_gt_inds;
    std::vector<int> target_classes;
    std::vector<Target> target_boxes;
    std::vector<float> target_scores;
    std::vector<float> target_weights;
    int num_pos = 0;
    int num_neg = 0;
};
```

| 字段 | 元素语义 |
|---|---|
| target_gt_inds | 每个锚点分配到的 GT 索引，-1 表示负样本 |
| target_classes | 每个锚点的目标类别，-1 表示负样本 |
| target_boxes | 每个锚点的目标 GT 框（Target） |
| target_scores | 每个锚点的软标签分数，取值 [0,1]，0.0f 表示负样本 |
| target_weights | 每个锚点的样本权重，空表示未启用（见 §5.3） |
| num_pos / num_neg | 正样本数 / 负样本数 |

四个逐锚点向量（target_gt_inds、target_classes、target_boxes、target_scores）在实现中按同一长度填充，下标一一对应锚点顺序。

### 3.3 AssignerKeySpec

```cpp
struct AssignerKeySpec {
    const char* name;   // 键名（与派生类 configure 读取的字符串逐字一致）
    bool map_only;      // true = 调用方无对应成员、只存累积 map（序列化从 map 取值写出）
    const char* doc;    // 一行摘要（供开发手册核对）
};
```

| 字段 | 说明 |
|---|---|
| name | 键名，权威表在派生类（如 cqglw_taa 的 `kKeySpecs`），不臆造 |
| map_only | 调用方（Yolov8Loss）序列化该键时的取值来源开关：true = 从累积 map「有才写」；false = 由调用方成员写出（当前所有键均为 true） |
| doc | 一行语义摘要，供开发手册核对，一处事实源 |

用途（键表归位 C1，2026-10-25）：调用方只按 `config_keys()` 返回的规格表透传/序列化，不再持有键名清单（设计哲学：配置驱动网络，各分配器的配置只属于它自己）。

## 4. API 参考

### 4.1 assign

```cpp
virtual mylib::result<AssignerResult> assign(
    const std::vector<std::pair<float, float>>& anchor_centers,
    const std::vector<std::array<float, 4>>& pred_boxes,
    const std::vector<std::vector<float>>& pred_scores,
    const std::vector<Target>& gt_targets) const = 0;
```

| 参数 | 说明 |
|---|---|
| anchor_centers | 每个锚点的固定网格中心，与 pred_boxes、gt_targets 同坐标系，通常为像素空间；实现用它做 center-in-GT 过滤，对齐官方 select_candidates_in_gts |
| pred_boxes | 每个锚点 DFL 解码后的预测框，xcycwh |
| pred_scores | 每个锚点各类别得分，可传 sigmoid 概率或原始 logits，实现内会做 sigmoid |
| gt_targets | GT 框列表（Target 结构，ltrb，见 §3.1 的口径提示） |

成功值：填充完毕的 AssignerResult。失败分支与错误码由具体派生类定义，本模块纯虚无实现，取值见对应派生类手册。

### 4.2 configure

```cpp
virtual void configure(const std::map<std::string, std::any>& params) {}
```

| 参数 | 说明 |
|---|---|
| params | 配置键值对，值类型为 std::any，默认实现整体忽略 |

默认无操作，返回 void。派生类可重写以读取超参；因为没有返回值，参数校验失败只能推迟到 `assign` 里以错误码报告。

### 4.3 type

```cpp
virtual std::string type() const = 0;
```

返回分配器类型字符串，与注册表中的类型名对应。纯虚，无失败分支。

### 4.4 config_keys

```cpp
virtual const std::vector<AssignerKeySpec>& config_keys() const {
    static const std::vector<AssignerKeySpec> kEmpty;
    return kEmpty;
}
```

本分配器认的配置键（权威表在派生类；调用方只透传，不持有键名清单）。缺省返回空表 = 该分配器无专用配置键（既有派生类零改动）。返回引用：实现侧用类内 `static constexpr` 表 + 函数局部静态 vector 一次性转换，调用方零分配、无悬垂。

调用方（[../loss/yolov8_loss.md](../loss/yolov8_loss.md)）用它做两件事：① setup 过滤累积——params 里属于本分配器的键才进累积 map；② serialize_config 回环——按 `map_only` 决定取值来源。已实现该接口的派生类：cqglw_taa 25 键（含 behavior_rev）、task_aligned 4 键（topk/alpha/beta/eps），见各自手册。

## 5. 行为详解

### 5.1 错误码对照

| 接口 | 失败分支 |
|---|---|
| assign | 由派生类定义，返回 `mylib::result<AssignerResult>`；本模块不定义错误码 |
| configure | 无（void） |
| type | 无（std::string） |
| config_keys | 无（const 引用，恒成功） |
| 虚析构 `~AssignerBase() = default` | 无 |

派生类的错误码取值见 [task_aligned_assigner.md](./task_aligned_assigner.md)、[cqglw_taa_assigner.md](./cqglw_taa_assigner.md)。

### 5.2 输入约定

1. 锚点中心、预测框、GT 三者必须在同一坐标系。头文件注释给出的常规做法是像素空间，center-in-GT 过滤据此判定。
2. pred_boxes 的框格式以派生类实现为准。本头文件注释写 xcycwh，但 [task_aligned_assigner.md](./task_aligned_assigner.md) 的 IoU 与中心计算按 ltrb 边界解释，两种口径都存在，跨实现传参前先核对目标派生类，口径冲突见待确认清单。
3. pred_scores 的第二维是类别数。传 logits 还是概率都允许，实现内统一做 sigmoid，调用方不要预先归一化后再传 logits 语义的数值。
4. 逐锚点向量的长度以 anchor_centers.size() 为准，派生类按此决定输出长度。

### 5.3 target_weights 语义

target_weights 由多个分配器共用，填不填充由具体分配器决定：

| 分配器 | 行为 |
|---|---|
| task_aligned | 不填充，恒为空 |
| cqglw_taa | 填充逐样本的几何门控/对齐权重 |

消费端约定：向量为空表示未启用权重，按全 1.0 处理。消费端应先判空再逐元素取值，见 §6.2。

### 5.4 生命周期与 const 约定

1. `assign` 声明为 const，实现应保持无副作用，同一实例可重复调用。
2. AssignerFactory 返回 `std::unique_ptr<AssignerBase>`，调用方独占新实例。注册表会把 unique_ptr 转成 shared_ptr 后交付，见 [../registry/assigner_registry.md](../registry/assigner_registry.md) §4。
3. 基类虚析构默认实现，经基类指针删除派生对象安全。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 自定义分配器并注册

```cpp
#include "AI/neural_network/training/assigner.h"
#include "AI/neural_network/registry/assigner_registry.h"

#include <memory>
#include <string>
#include <utility>
#include <vector>

using AI::neural_network::training::AssignerBase;
using AI::neural_network::training::AssignerResult;
using AI::neural_network::training::Target;

// 演示用：所有锚点都分给第一个 GT，无 GT 时全部记负样本
class FirstGtAssigner : public AssignerBase {
public:
    mylib::result<AssignerResult> assign(
        const std::vector<std::pair<float, float>>& anchor_centers,
        const std::vector<std::array<float, 4>>& pred_boxes,
        const std::vector<std::vector<float>>& pred_scores,
        const std::vector<Target>& gt_targets) const override {
        AssignerResult out;
        const int n = static_cast<int>(anchor_centers.size());
        out.target_gt_inds.assign(n, -1);
        out.target_classes.assign(n, -1);
        out.target_boxes.assign(n, Target{});
        out.target_scores.assign(n, 0.0f);

        if (gt_targets.empty()) {
            out.num_neg = n;
            return mylib::result<AssignerResult>::success(std::move(out));
        }
        for (int i = 0; i < n; ++i) {
            out.target_gt_inds[i] = 0;
            out.target_classes[i] = gt_targets[0].class_id;
            out.target_boxes[i] = gt_targets[0];
            out.target_scores[i] = 1.0f;
        }
        out.num_pos = n;
        return mylib::result<AssignerResult>::success(std::move(out));
    }

    std::string type() const override { return "first_gt"; }
};

int register_first_gt() {
    auto r = AI::neural_network::registry::AssignerRegistry::register_assigner(
        "first_gt",
        []() -> std::unique_ptr<AssignerBase> {
            return std::make_unique<FirstGtAssigner>();
        });
    return r.ok() ? 0 : 1;
}
```

### 6.2 消费 AssignerResult

```cpp
#include "AI/neural_network/training/assigner.h"

// 统计正样本加权和：target_weights 为空按全 1.0 处理
float positive_weight_sum(const AssignerResult& res) {
    float total = 0.0f;
    const bool weighted = !res.target_weights.empty();
    for (size_t i = 0; i < res.target_gt_inds.size(); ++i) {
        if (res.target_gt_inds[i] < 0) continue;
        total += weighted ? res.target_weights[i] : 1.0f;
    }
    return total;
}
```

## 7. 常见问题

**Q：Target 到底是 xcycwh 还是 ltrb？**

以结构体为准，是 ltrb（l/t/r/b 四个边界值）。头文件顶部功能列表和 `assign` 的 gt_targets 注释里写着 xcycwh，属于注释与代码不一致，已列入待确认清单。pred_boxes 才是 xcycwh。

**Q：assign 返回失败时怎么处理？**

先看 `result.ok()`，失败时读 `result.error()` 按派生类手册的错误码表分流。基类不定义错误码，不要套用其他模块的取值。

**Q：为什么配置接口是 void，不能报错？**

`configure` 的默认实现是空操作且返回 void，参数错误无法当场报告。派生类如需强校验，应在 `assign` 内返回 `invalid_argument` 之类的错误码，或者在构造函数里固化超参。

**Q：target_weights 是必填吗？**

不是。空向量表示未启用权重，消费端按全 1.0 处理。task_aligned 恒为空，cqglw_taa 会填充几何门控/对齐权重，逐样本权重的含义见对应派生类手册。

**Q：实例从哪里来？**

用 [../registry/assigner_registry.md](../registry/assigner_registry.md) 按名创建，或自己用 AssignerFactory 构造。注册表存工厂不存实例，每次 create 都新建对象。
