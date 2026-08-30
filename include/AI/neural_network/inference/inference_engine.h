// inference_engine.h - 推理引擎
//
// 功能：
// - 依据算子配置 create+setup 内部的算子链（不随机初始化，具可复现性）
// - 单样本前向 / 批量前向（逐样本循环，纯 CPU）
// - 对输出做 softmax + top-k 分类后处理
// - 保存/加载权重（复用 CheckpointIO）
// - DAG 模式：支持有向无环图拓扑执行（多输入算子、DAG 路由）
// - 检测后处理：DFL decode + softmax 分类 + NMS
//
// 设计约束：
// - 自持 vector<shared_ptr<OperatorBase>>，不依赖 BasicNetwork
// - 全程 mylib::result，不抛异常，无裸 new 持有

#pragma once

#include <string>
#include <vector>
#include <memory>

#include "mylib/result.hpp"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/core/config.h"

namespace AI::neural_network {
namespace inference {

// 检测结果
struct Detection {
    float xc, yc, w, h;     // bbox 中心坐标和宽高
    int class_id;            // 类别 ID
    float confidence;        // 置信度分数
};

// NMS 配置
struct NMSConfig {
    float conf_threshold = 0.25f;   // 置信度阈值
    float iou_threshold = 0.45f;    // IoU 阈值
    int max_detections = 300;       // 最大检测数
};

// 推理引擎
class InferenceEngine {
public:
    // 后处理结果（top-k 分类）
    struct PostResult {
        int top_class = -1;            // 概率最大的类别索引
        float confidence = 0.0f;       // 对应置信度（softmax 概率）
        std::vector<float> probabilities;  // 各类别概率分布
    };

    // 构建：create + setup 算子链（参数初始化为可复现的固定值；可用 load 加载权重）
    explicit InferenceEngine(const std::vector<OperatorConfig>& ops);

    // 默认构造（仅用于 DAG 模式；在 .cpp 中定义，确保 DAGState 完整）
    InferenceEngine();

    // 析构函数（在 .cpp 中定义，确保 DAGState 完整）
    ~InferenceEngine();

    // 禁止拷贝和移动（unique_ptr<DAGState> 需要完整类型）
    InferenceEngine(const InferenceEngine&) = delete;
    InferenceEngine& operator=(const InferenceEngine&) = delete;
    InferenceEngine(InferenceEngine&&) = delete;
    InferenceEngine& operator=(InferenceEngine&&) = delete;

    // 单样本前向：input [C,H,W]（conv 链）或 [features]（dense 链）
    mylib::result<Tensor> forward(const Tensor& input);

    // 批处理：逐样本 forward，返回 per-sample 输出向量
    mylib::result<std::vector<Tensor>> forward_batch(const std::vector<Tensor>& inputs);

    // 后处理：对输出拉平做 softmax + 取最大索引/置信度
    mylib::result<PostResult> postprocess(const Tensor& output);

    // 保存/加载内部算子权重
    mylib::result<void> save(const std::string& path) const;
    mylib::result<void> load(const std::string& path);

    // 访问内部算子链（只读）
    const std::vector<std::shared_ptr<OperatorBase>>& operators() const { return ops_; }

    // 设置内部 BatchNorm 算子的训练/推理模式（推理态用 running 统计，输出更稳定）
    void set_training(bool training);

    // ─── DAG 模式 ───

    // 从完整配置构建 DAG 推理引擎
    mylib::result<void> build_dag(const NetworkConfig& config);

    // DAG 前向（支持多输入算子）
    mylib::result<std::vector<Tensor>> forward_dag(const std::vector<Tensor>& inputs);

    // 检测后处理（DFL decode + NMS）
    mylib::result<std::vector<Detection>> detect(
        const std::vector<Tensor>& inputs,
        const NMSConfig& nms_cfg);

private:
    std::vector<std::shared_ptr<OperatorBase>> ops_;   // 内部算子链（线性链模式）

    // DAG 模式（使用不透明指针，避免在头文件中引入 dag_builder.h 的命名空间冲突）
    struct DAGState;
    std::unique_ptr<DAGState> dag_state_;

    // DAG 内部：按拓扑序执行全部算子前向（将 inputs 存入 router 后依次执行）
    mylib::result<void> execute_dag_forward_(const std::vector<Tensor>& inputs);
};

} // namespace inference
} // namespace AI::neural_network