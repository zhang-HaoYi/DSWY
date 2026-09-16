// optimizer.h - 神经网络优化器（SGD / Adam / AdamW）
//
// 功能：
// - 支持 SGD（可选动量）、Adam、AdamW 三种优化算法
// - 支持权重衰减（decoupled / L2 两种风格）
// - 支持全局梯度裁剪（基于 L2 范数）+ NaN/inf 防御置零
// - 全程 mylib::result，不抛异常
//
// 使用约定：
// - 训练参数通过 add_parameters() 注册（来自各算子 parameters()）
//   本接口为**累加注册**语义：可多次调用，既有登记不被清空
//   （DAGTrainer/Trainer 按算子循环调用它；清空会导致只有末位算子的参数被更新）
//   调用方负责去重：同一 Parameter* 重复登记会被重复更新（见 add_parameters 的接口注释）
// - 每次训练迭代调用 step() 应用一次更新
// - step() 不清零梯度，梯度清零由调用方通过 zero_grad() 控制
//   （若需梯度累积，则多次 backward 后再调一次 step()）

#pragma once

#include "AI/neural_network/basic/parameter.h"

#include <unordered_map>
#include <vector>

namespace AI::neural_network {
namespace training {

// 优化算法类型
enum class OptimizerKind {
    SGD,    // 随机梯度下降（可选动量）
    Adam,   // Adam 自适应矩估计
    AdamW,  // AdamW（解耦权重衰减）
};

// 优化器配置
struct OptimizerConfig {
    OptimizerKind kind = OptimizerKind::Adam;  // 优化算法，默认 Adam
    float learning_rate = 1e-3f;               // 学习率
    float momentum = 0.9f;                     // SGD 动量系数
    float beta1 = 0.9f;                        // Adam 一阶矩指数衰减
    float beta2 = 0.999f;                      // Adam 二阶矩指数衰减
    float eps = 1e-8f;                         // Adam 数值稳定项
    float weight_decay = 0.0f;                 // 权重衰减系数（0 表示关闭）
    float max_grad_norm = 0.0f;                // 梯度裁剪阈值（0 表示关闭）
    bool decoupled_weight_decay = true;        // true: AdamW 风格；false: L2 风格
};

// 优化器
class Optimizer {
public:
    explicit Optimizer(OptimizerConfig cfg);

    // 注册参与训练的参数（累加语义：可多次调用，不清空既有登记；空表调用为 no-op）
    // ⚠️ 调用方负责去重：本接口**不做**重复登记检测 —— 同一 `Parameter*` 若被登记两次
    //    （同一次调用内重复、或跨多次调用重复），step() 会对该参数**更新两次**
    //    （Adam/AdamW 还会多走一次 `st.t`，等效于把时间步与更新次数放大）。
    //    这是刻意选择的「响亮」行为（宁可暴露调用方的错误，也不静默吞掉重复登记）。
    mylib::result<void> add_parameters(const std::vector<Parameter*>& params);

    // 应用一次更新：裁剪梯度 -> 权重衰减 -> 按算法更新权重
    // 说明：step() 不清零梯度，便于调用方控制梯度累积
    mylib::result<void> step();

    // 清空所有参数梯度（保留长度置零，供下一轮累积）
    void zero_grad();

    // 返回当前学习率
    float learning_rate() const { return learning_rate_; }

    // 设置学习率（供学习率调度器调用）
    void set_learning_rate(float lr) { learning_rate_ = lr; }

private:
    // 每参数优化状态（Adam 的 m/v/time 与 SGD 的动量 velocity）
    struct ParamState {
        std::vector<float> m;         // Adam 一阶矩估计
        std::vector<float> v;         // Adam 二阶矩估计
        size_t t = 0;                 // Adam 时间步
        std::vector<float> velocity;  // SGD 动量缓冲
    };

    // 计算全局梯度 L2 范数并返回裁剪缩放系数
    // 同时对含 NaN/inf 的梯度做置零防御
    float compute_clip_scale_();

    // 确保某参数的状态缓冲长度与参数一致
    void ensure_state_(ParamState& st, size_t n);

    OptimizerConfig config_;
    float learning_rate_;                             // 当前学习率（可被调度器修改）
    std::vector<Parameter*> params_;                  // 已注册参数
    std::unordered_map<const Parameter*, ParamState> state_;  // 每参数状态
};

} // namespace training
} // namespace AI::neural_network