// trainer.h - 神经网络训练器
//
// 功能：
// - 接收算子配置列表创建并初始化算子链，逐 epoch 训练
// - 前向 → MSE 损失（compute/gradient）→ 逆序 backward → 多批梯度积累 → Optimizer.step
// - 保存/加载当前算子参数（经 CheckpointIO，支持 json/yaml/onnx 三种）
//
// 设计约束：
// - 算子链由 Trainer 自行管理（vector<shared_ptr<OperatorBase>>），不依赖 BasicNetwork
// - 损失计算内置于 Trainer（MSE，不依赖 LossRegistry）
// - 全程 mylib::result，不抛异常，无裸 new 持有

#pragma once

#include <string>
#include <vector>
#include <memory>

#include "mylib/result.hpp"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/core/loss.h"
#include "AI/neural_network/compute/compute_device.h"

namespace AI::neural_network {
namespace training {

// 训练配置
struct TrainConfig {
    int epochs = 10;                    // 训练轮数
    size_t batch_size = 32;             // 批大小（用于分批；实际批由 DataLoader 提供）
    compute::compute_device device = compute::compute_device::CPU;  // 计算设备（不参与网络配置，仅本训练结构体）
    int gradient_accumulation = 1;      // 梯度积累批数（连续 N 批 backward 后 step 一次）
    float learning_rate = 1e-3f;        // 学习率
    float weight_decay = 0.0f;          // 权重衰减
    float max_grad_norm = 0.0f;         // 梯度裁剪阈值（0 关闭）
    int save_every = 0;                 // 每 N 轮保存一次检查点（0 关闭）
    std::string checkpoint_dir;         // 检查点目录（save_every>0 时使用）
    std::string checkpoint_format = "json";  // 格式：json/yaml/onnx
    bool shuffle = true;                // 训练前是否打乱数据
    unsigned seed = 42;                 // 随机种子（参数初始化 + shuffle）
    LossConfig loss;                    // 配置驱动损失（type 非空时经 LossRegistry 创建；为空回退 MSE）
};

// 训练结果
struct TrainResult {
    bool ok = false;                    // 是否成功
    float final_loss = 0.0f;            // 最终（最后 epoch）平均损失
    std::vector<float> losses;          // 每 epoch 的平均损失
    std::string message;                // 错误/状态信息
};

// 训练器
class Trainer {
public:
    explicit Trainer(TrainConfig cfg);

    // 训练：接收算子配置列表 + 已分好的批次
    mylib::result<TrainResult> run(const std::vector<OperatorConfig>& ops,
                                   const std::vector<data::Batch>& batches);

    // 保存当前算子参数到文件（按扩展名路由到 json/yaml/onnx）
    mylib::result<void> save(const std::vector<std::shared_ptr<OperatorBase>>& ops,
                             const std::string& path) const;

    // 从文件加载算子参数（ops 须已按相同结构创建）
    mylib::result<void> load(std::vector<std::shared_ptr<OperatorBase>>& ops,
                             const std::string& path) const;

    // 访问最近一次 run 创建/训练出的算子链
    const std::vector<std::shared_ptr<OperatorBase>>& operators() const { return ops_; }

    // 访问配置
    const TrainConfig& config() const { return config_; }

private:
    // 按配置创建并 setup、随机初始化算子链（结果写入成员 ops_）
    mylib::result<void> build_chain_(
        const std::vector<OperatorConfig>& cfgs);

    // 按序前向
    mylib::result<Tensor> forward_chain_(const Tensor& input);
    // 逆序反向（返回输入侧最终梯度，忽略）
    mylib::result<Tensor> backward_chain_(const Tensor& grad_output);

    TrainConfig config_;
    std::vector<std::shared_ptr<OperatorBase>> ops_;   // 当前算子链
};

} // namespace training
} // namespace AI::neural_network