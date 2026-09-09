// dag_trainer.h - DAG 训练流水线接口定义
//
// 功能：
// - NMSConfig NMS 配置（置信度/IOU 阈值、最大检测数）
// - TrainConfig DAG 训练配置（epochs/batch_size/optimizer/lr_scheduler/assigner/NMS 等）
// - TrainResult 训练结果（最终损失 + 每 epoch 损失序列）
// - DAGTrainer 训练器（build 构建 DAG + run 执行训练循环）
//
// 设计说明：
// - DAGTrainer 先通过 DAGBuilder::build() 构建 DAG（拓扑排序 + 算子实例化 + 调度器初始化）
// - 训练循环中手动逆序调用 op->backward()（不走 DAG 的 backward）
// - 全程 mylib::result，不抛异常
// - 使用前向声明避免 dag_builder.h 的 namespace AI::neural_network::runtime
//   与 loss_registry.h 中 runtime::registry::TypeRegistry 产生命名空间冲突

#pragma once

#include <string>
#include <vector>
#include <memory>
#include <map>
#include <any>

#include "mylib/result.hpp"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/loss.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/compute/compute_device.h"
#include "AI/neural_network/common/nms_config.h"

// 关键：loss_registry.h 必须在任何可能引入 AI::neural_network::runtime 命名空间的 include 之前
#include "AI/neural_network/registry/loss_registry.h"

namespace AI::neural_network::data { class DetectDataset; }

namespace AI::neural_network::training {

// NMS 配置（引用 common/nms_config.h 中的统一定义）
using AI::neural_network::NMSConfig;

// DAG 训练配置
struct TrainConfig {
    int epochs = 100;                   ///< 训练轮数
    size_t batch_size = 16;             ///< 批大小
    compute::compute_device device = compute::compute_device::CPU;  ///< 计算设备（不参与网络配置，仅本训练结构体）
    int log_every = 10;                 ///< 每 N 批打印日志（0 关闭）
    int save_every = 0;                 ///< 每 N epoch 保存检查点（0 关闭）
    std::string checkpoint_dir;         ///< 检查点保存目录
    unsigned seed = 42;                 ///< 随机种子
    std::string optimizer = "sgd";      ///< 优化器类型（sgd/adam/adamw）
    float learning_rate = 0.01f;        ///< 初始学习率
    float momentum = 0.937f;            ///< SGD 动量系数
    float weight_decay = 0.0005f;       ///< 权重衰减
    float max_grad_norm = 10.0f;        ///< 梯度裁剪阈值
    std::string lr_scheduler_type = "cosine";  ///< 学习率调度器（cosine/step/exponential/none）
    int warmup_epochs = 3;              ///< Warmup 轮数
    float warmup_lr = 0.001f;           ///< Warmup 起始学习率
    float final_lr = 0.0001f;           ///< 余弦退火最终学习率
    std::string assigner = "task_aligned";  ///< 目标分配器类型
    std::map<std::string, std::any> assigner_params;  ///< 分配器参数
    NMSConfig nms;                      ///< NMS 配置
    bool visualize = false;             ///< 是否在训练中可视化预览（需数据集支持）
    int visualize_every = 1;            ///< 每 N epoch 可视化一次（0 关闭）
    int visualize_count = 4;            ///< 每次可视化几张图（0 全部）
    int val_interval = 0;               ///< 每 N epoch val 推理可视化（0=关闭）
    int val_samples = 4;                ///< val 抽样数（0=全部 val）
    float val_conf = 0.25f;             ///< val 置信度阈值
    bool test_on_finish = false;        ///< 训练后 test 评估
    int test_samples = 0;               ///< test 抽样数（0=全部）
    float test_conf = 0.25f;            ///< test 置信度阈值
    std::string vis_dir;                ///< 可视化保存目录（空=默认 ModelManager 标准路径）
    std::string model_name;             ///< 模型名称（空=使用 NetworkConfig.name，供 ModelManager 使用）
};

// DAG 训练结果
struct TrainResult {
    bool ok = false;                    ///< 是否成功
    float final_loss = 0.0f;            ///< 最终（最后 epoch）平均损失
    std::vector<float> losses;          ///< 每 epoch 的平均损失
    std::vector<float> val_losses;      ///< 每个验证间隔的 val 平均损失（与 val_epochs 对应）
    std::vector<int> val_epochs;        ///< 每个验证间隔对应的 epoch（1-based）
    float test_loss = 0.0f;             ///< 训练结束后 test 集平均损失（未评估为 0）
    std::string message;                ///< 错误/状态信息
};

// DAG 训练器
class DAGTrainer {
public:
    DAGTrainer();   // 定义在 .cpp（PIMPL 需要完整类型）
    ~DAGTrainer();  // 定义在 .cpp（需要完整 DAGState 类型来销毁）

    // 禁止拷贝（unique_ptr<DAGState> 不可拷贝）
    DAGTrainer(const DAGTrainer&) = delete;
    DAGTrainer& operator=(const DAGTrainer&) = delete;

    // 从 NetworkConfig 构建 DAG（拓扑排序 + 算子实例化 + 损失函数创建）
    // dataset 可选：如果 config 中 num_classes="auto"，从 dataset 获取实际类别数
    mylib::result<void> build(const NetworkConfig& config,
                              const data::Dataset* dataset = nullptr);

    // 执行训练循环（前向 → 损失 → 反向 → 优化器更新）
    mylib::result<TrainResult> run(const data::Dataset& dataset, const TrainConfig& cfg);

    // 执行训练循环（自动从 config.dataset 创建数据集，支持 num_classes 自动推断）
    mylib::result<TrainResult> run(const TrainConfig& cfg);

private:
    struct DAGState;  // 不透明结构（避免在头文件中引入 dag_builder.h 的命名空间冲突）
    std::unique_ptr<DAGState> dag_state_;   ///< DAG 构建结果
    std::shared_ptr<LossBase> loss_fn_;     ///< 损失函数
    NetworkConfig config_;                  ///< 保存的网络配置（供 run(cfg) 自动创建数据集）
    bool inference_mode_ = false;           ///< 推理模式开关（控制 forward_once 是否清 router）
    std::string dataset_root_;              ///< 数据集根目录（COCO 路径推导，供 vis_dir 默认值使用）
    compute::compute_device device_ = compute::compute_device::CPU;  ///< 当前训练设备（供 forward_impl_ GPU 路由）

    // 纯推理前向（no_grad）：按 DAG 拓扑执行一次前向，供 val/test loss 评估复用
    bool forward_impl_(const Tensor& input_4d, std::string& out_last);

    // 纯推理评估（no_grad）：遍历 indices，逐样本前向 + loss_fn_->compute，返回平均 loss
    // 走 Dataset 基类统一接口，不特化具体数据集类型
    mylib::result<float> evaluate_loss(const data::Dataset& dataset,
                                       const std::vector<size_t>& indices);

    // 推理可视化：batch 前向 → 解码 → 画图 → 保存
    void run_inference_vis_(
        const data::DetectDataset& ds,
        const std::vector<size_t>& indices,
        float conf_threshold,
        const std::string& save_path,
        const std::string& split_name,
        int epoch);
};

} // namespace AI::neural_network::training
