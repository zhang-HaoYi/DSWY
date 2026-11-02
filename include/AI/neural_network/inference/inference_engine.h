// inference_engine.h - 推理引擎（V1 串行定锚实现）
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
// - **V1 行为定锚（方案 C1）**：本类是 V1 的语义锚点，
//   `execute_dag_forward_` 的单线程逐算子 for、GPU 每次 dispatch 即
//   submit_and_wait、逐次 get_as_cpu 读回、调用线程内解码三处强制同步位置不变；
//   允许重构文件结构，但不得改变输出与提交/读回/解码发生在哪一层。
// - 对外契约由 IInferenceEngine（i_inference_engine.h）表达：本类继承并 override，
//   不做签名语义变更。共享值类型（Detection/PostProcessConfig/InferenceResult）
//   与 PostResult 已上移到接口头。

#pragma once

#include <string>
#include <vector>
#include <memory>

#include "mylib/result.hpp"
#include "AI/neural_network/inference/i_inference_engine.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/compute/compute_device.h"
#include "AI/neural_network/common/nms_config.h"

namespace AI::neural_network {
namespace inference {

// 推理引擎（V1：串行、调用线程内解码）
class InferenceEngine : public IInferenceEngine {
public:
    // 后处理结果（top-k 分类）：沿用接口定义，`InferenceEngine::PostResult` 同名可用
    using PostResult = IInferenceEngine::PostResult;

    // 构建：create + setup 算子链（参数初始化为可复现的固定值；可用 load 加载权重）
    explicit InferenceEngine(const std::vector<OperatorConfig>& ops);

    // 默认构造（仅用于 DAG 模式；在 .cpp 中定义，确保 DAGState 完整）
    InferenceEngine();

    // 析构函数（在 .cpp 中定义，确保 DAGState 完整）
    ~InferenceEngine() override;

    // 禁止拷贝和移动（unique_ptr<DAGState> 需要完整类型）
    InferenceEngine(const InferenceEngine&) = delete;
    InferenceEngine& operator=(const InferenceEngine&) = delete;
    InferenceEngine(InferenceEngine&&) = delete;
    InferenceEngine& operator=(InferenceEngine&&) = delete;

    // ─── IInferenceEngine 契约 ───

    // 单样本前向：input [C,H,W]（conv 链）或 [features]（dense 链）
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 批处理：逐样本 forward，返回 per-sample 输出向量
    mylib::result<std::vector<Tensor>> forward_batch(
        const std::vector<Tensor>& inputs) override;

    // 后处理：对输出拉平做 softmax + 取最大索引/置信度
    mylib::result<PostResult> postprocess(const Tensor& output) override;

    // 保存内部算子权重（仅线性链：DAG 模式下 ops_ 为空，DAG 存盘请直接用 CheckpointIO::save）
    mylib::result<void> save(const std::string& path) const override;
    // 加载权重：DAG 模式下（build_dag 成功后）回填 DAG 算子序列
    // dag_state_->dag->operators；线性链模式回填 ops_（行为不变）
    mylib::result<void> load(const std::string& path) override;

    // 访问内部算子链（只读）
    const std::vector<std::shared_ptr<OperatorBase>>& operators() const override { return ops_; }

    // 设置内部 BatchNorm 算子的训练/推理模式（推理态用 running 统计，输出更稳定）
    void set_training(bool training) override;

    // 设置计算设备（推理侧无独立配置结构，用 setter 承载；不参与网络配置，见方案 1.2）
    void set_device(compute::compute_device d) override { device_ = d; }
    compute::compute_device device() const override { return device_; }

    // ─── DAG 模式 ───

    // 从完整配置构建 DAG 推理引擎
    mylib::result<void> build_dag(const NetworkConfig& config) override;

    // DAG 前向（支持多输入算子）
    mylib::result<std::vector<Tensor>> forward_dag(const std::vector<Tensor>& inputs) override;

    // 检测后处理（DFL decode + NMS）— 便捷接口，内部委托 detect_dfl_nms 解码器
    mylib::result<std::vector<Detection>> detect(
        const std::vector<Tensor>& inputs,
        const NMSConfig& nms_cfg) override;

    // ─── 统一预测接口（前向 + 后处理解码） ───

    // 设置后处理配置（decoder 类型 + 解码参数）
    void set_postprocess_config(const PostProcessConfig& config) override;
    const PostProcessConfig& postprocess_config() const override { return post_config_; }

    // 单样本预测：前向 → 获取 raw → 查找解码器 → 解码 → 返回 InferenceResult
    mylib::result<InferenceResult> predict(const Tensor& input) override;

    // 批量预测：forward_batch → 获取 raw → 解码 → 返回 InferenceResult
    mylib::result<InferenceResult> predict_batch(const std::vector<Tensor>& inputs) override;

    // V1 串行定锚：TensorRouter 裸 map 无锁，并发 predict 必互踩 ⇒ 不声明并发能力
    bool supports_concurrent_predict() const override { return false; }

private:
    std::vector<std::shared_ptr<OperatorBase>> ops_;   // 内部算子链（线性链模式）
    PostProcessConfig post_config_;                     // 后处理配置
    compute::compute_device device_ = compute::compute_device::CPU;  // 计算设备（推理用）

    // DAG 模式（使用不透明指针，避免在头文件中引入 dag_builder.h 的命名空间冲突）
    struct DAGState;
    std::unique_ptr<DAGState> dag_state_;

    // DAG 内部：按拓扑序执行全部算子前向（将 inputs 存入 router 后依次执行）
    mylib::result<void> execute_dag_forward_(const std::vector<Tensor>& inputs);

    // 内部实现：带配置的批量预测（detect() 和 predict_batch() 共用）
    mylib::result<InferenceResult> predict_batch_with_config(
        const std::vector<Tensor>& inputs,
        const PostProcessConfig& config);
};

} // namespace inference
} // namespace AI::neural_network
