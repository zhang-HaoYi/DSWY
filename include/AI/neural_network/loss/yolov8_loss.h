// yolov8_loss.h - YOLOv8 联合损失函数
// 组合 CIoU + BCE + DFL 三个子损失，通过权重系数加权求和
//
// 功能：
// - Yolov8Loss：YOLOv8 完整训练损失（box回归 + 类别分类 + 分布聚焦）
// - 通过 LossRegistry 注册为 "yolov8" 类型
// - setup() 从参数 map 读取权重配置
// - format_loss() 输出每个子损失的详细信息
//
// 设计约束：
// - 全程 mylib::result，不抛异常
// - 内部组合 CiouLoss + BinaryCrossEntropyLoss + DflLoss

#pragma once

#include "AI/neural_network/core/loss.h"
#include <vector>

namespace AI::neural_network::loss {

// YOLOv8 联合损失：box_weight * CIoU + cls_weight * BCE + dfl_weight * DFL
class Yolov8Loss : public LossBase {
public:
    Yolov8Loss();

    // 从参数 map 读取 box_weight, cls_weight, dfl_weight, balance
    mylib::result<void> setup(const std::map<std::string, std::any>& params);

    // 计算联合损失
    mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;

    // 计算梯度（简化：数值微分近似）
    mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;

    std::string type() const override { return "yolov8"; }

    // 格式化最近一次损失值（含子损失详情）
    std::string format_loss() const override;

    // 序列化配置
    mylib::result<std::string> serialize_config() const override;

private:
    std::shared_ptr<LossBase> ciou_loss_;
    std::shared_ptr<LossBase> bce_loss_;
    std::shared_ptr<LossBase> dfl_loss_;
    float box_weight_ = 7.5f;
    float cls_weight_ = 0.5f;
    float dfl_weight_ = 1.5f;
    std::vector<float> balance_ = {4.0f, 1.0f, 0.4f};
    float last_box_ = 0.0f;
    float last_cls_ = 0.0f;
    float last_dfl_ = 0.0f;
};

} // namespace AI::neural_network::loss
