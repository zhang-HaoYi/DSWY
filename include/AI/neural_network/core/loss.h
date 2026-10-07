// loss.h - 损失函数接口定义
// 提供可插拔的损失函数基类和配置结构
//
// 功能：
// - LossConfig 损失函数配置（类型、参数）
// - LossBase 损失函数抽象基类（计算/梯度/序列化）
// - LossFactory 损失函数工厂类型（用于插件注册）

#pragma once

#include <string>
#include <memory>
#include <map>
#include <any>
#include <functional>
#include "mylib/result.hpp"

namespace AI::neural_network {

// 前向声明
class Tensor;

// 损失函数配置
struct LossConfig {
    std::string type;                           // 损失函数类型
    std::map<std::string, std::any> params;     // 参数
};

// 损失函数基类
class LossBase {
public:
    virtual ~LossBase() = default;

    // 计算损失
    virtual mylib::result<float> compute(const Tensor& pred, const Tensor& target) = 0;

    // 计算梯度
    virtual mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) = 0;

    // 获取损失函数类型
    virtual std::string type() const = 0;

    // 序列化配置
    virtual mylib::result<std::string> serialize_config() const = 0;

    // 格式化最近一次损失值
    virtual std::string format_loss() const = 0;

    // 批次日志聚合口径（加权平均窗口）：默认回退 format_loss()（末次值语义）——
    // 无窗口的损失函数（MSE/CE 等）批次日志行为与改前逐位一致；有窗口的子类
    //（Yolov8Loss）覆写为 Σ分子/Σ分母 聚合。基类虚函数避免调用方 dynamic_cast。
    virtual std::string format_loss_batch() const { return format_loss(); }

    // 清空聚合窗口：默认 no-op（无窗口即无状态可清）
    virtual void reset_loss_report_window() {}

    // 聚合窗口是否非空（打印回退判据）：默认 false —— 无窗口的损失函数（MSE/CE 等）
    // 恒 false ⇒ 调用方（DAGTrainer 打印点）恒走 format_loss()，与其
    // format_loss_batch 默认回退 format_loss 的行为等价、逐位不变；
    // 有窗口的子类（Yolov8Loss）覆写为窗口实况，供调用方在「打印即清窗」后
    // 识别空窗（format_loss_batch 空窗=全零文本，直接打印会失真）并回退末样本值。
    virtual bool has_loss_report_window() const { return false; }

    // 配置参数（可选 override：子类从 params 读取权重、num_classes 等）
    virtual mylib::result<void> setup(const std::map<std::string, std::any>& /*params*/) {
        return mylib::result<void>::success();
    }

protected:
    mutable float last_value_ = 0.0f;
};

// 损失函数工厂函数类型
using LossFactory = std::function<std::unique_ptr<LossBase>()>;

} // namespace AI::neural_network
