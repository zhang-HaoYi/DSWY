// assigner.h - 目标分配器基类定义
// 提供检测训练中 GT→预测框 的正负样本分配抽象接口
//
// 功能：
// - Target 结构体（GT 框表示，xcycwh 格式）
// - AssignerResult 结构体（分配结果：类别/框/分数）
// - AssignerBase 抽象基类（纯虚 assign / type）
// - AssignerFactory 工厂函数类型（用于插件注册）
//
// 设计约束：
// - 全程 mylib::result，不抛异常
// - 跨平台，仅依赖 C++17/20 标准库

#pragma once

#include <vector>
#include <string>
#include <functional>
#include <memory>
#include "AI/neural_network/core/tensor.h"

namespace AI::neural_network::training {

// ─── GT 目标框（xcycwh 归一化格式）───
struct Target {
    int class_id = -1;
    float xc = 0, yc = 0, w = 0, h = 0;
};

// ─── 分配结果 ───
struct AssignerResult {
    std::vector<int> target_classes;    // 每个预测锚点分配到的类别（-1 = 负样本）
    std::vector<Target> target_boxes;   // 每个预测锚点分配到的 GT 框
    std::vector<float> target_scores;   // 每个预测锚点分配到的 GT 分数（0.0f = 负样本）
};

// ─── 目标分配器抽象基类 ───
class AssignerBase {
public:
    virtual ~AssignerBase() = default;

    // 执行目标分配
    // pred_boxes: 预测框（每个 Tensor 形状 [num_anchors, 4]，xcycwh）
    // pred_scores: 预测分数（每个 Tensor 形状 [num_anchors, num_classes]）
    // gt_targets: GT 目标列表
    // 返回: 分配结果
    virtual AssignerResult assign(
        const std::vector<Tensor>& pred_boxes,
        const std::vector<Tensor>& pred_scores,
        const std::vector<Target>& gt_targets) const = 0;

    // 获取分配器类型字符串
    virtual std::string type() const = 0;
};

// 目标分配器工厂函数类型
using AssignerFactory = std::function<std::unique_ptr<AssignerBase>()>;

} // namespace AI::neural_network::training
