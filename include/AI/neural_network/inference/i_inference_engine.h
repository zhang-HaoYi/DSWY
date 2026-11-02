// i_inference_engine.h - 推理引擎抽象接口（V1 / V2 共同契约）
//
// 功能：
// - 收敛 InferenceEngine 现有对外能力为纯抽象契约：线性链前向、DAG 构建/前向、
//   统一预测（前向 + 解码）、权重存取、设备/训练态/后处理配置、算子只读访问。
// - 承载推理侧共享值类型（Detection / PostProcessConfig / InferenceResult /
//   IInferenceEngine::PostResult），使消费方（AsyncInferenceEngine、
//   AsyncParallelEngine、测试）只依赖接口即可。
//
// 设计约束：
// - 只抽「对外契约」：本文件不改变任何既有签名语义，V1 的可观测行为由
//   InferenceEngine 原样提供（逐算子 submit_and_wait、逐次 get_as_cpu 读回、
//   调用线程内解码——三处强制同步的语义位置见开发手册 inference_engine.md）。
// - rev 选型（InferRev）不进入本接口，也不进入 NetworkConfig/配置文件/CMake：
//   只在引擎初始化参数上表达（见 infer_rev.h 与 inference_factory.h）。
// - 禁拷贝/禁移动：实现类各自持有不可复制的资源（DAG、线程、算子缓冲）。

#pragma once

#include <memory>
#include <string>
#include <vector>

#include "mylib/result.hpp"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/compute/compute_device.h"
#include "AI/neural_network/common/nms_config.h"

namespace AI::neural_network {
namespace inference {

// 检测结果
struct Detection {
    float l, t, r, b;   // bbox 左/上/右/下（归一化 0~1，画布系）
    int class_id;        // 类别 ID
    float confidence;    // 置信度分数
};

// NMS 配置（引用 common/nms_config.h 中的统一定义）
using AI::neural_network::NMSConfig;

// 后处理配置（通用：所有 PostProcessor 共用）
struct PostProcessConfig {
    std::string decoder = "none";  // 解码器类型：none / yolov8_decode / detect_dfl_nms / classify_softmax_topk
    float conf_threshold = 0.25f;
    float iou_threshold = 0.45f;
    int max_detections = 300;
    int top_k = 5;                 // classify_softmax_topk 专用

    // 检测专用字段（由 fill_detect_config 填充，或调用者手动设置）
    int num_classes = 0;
    int reg_max = 16;
    std::vector<size_t> feat_h_list;   // 各尺度特征图 H
    std::vector<size_t> feat_w_list;   // 各尺度特征图 W
    size_t input_h = 0;                // 输入图像 H（用于计算 stride）
    size_t input_w = 0;                // 输入图像 W（用于计算 stride）
    std::string block_order = "cls_first";  // 原始输出块顺序：cls_first / reg_first
    size_t batch_size = 1;                  // 批次大小（detect_dfl_nms 用于迭代各样本）
};

// 推理结果（统一结构：原始输出 + 解码后结果 + 计时 + 状态）
struct InferenceResult {
    std::vector<Tensor>                    outputs;     // 原始网络输出（raw）
    std::vector<std::vector<Detection>>    detections;  // 按样本分组：detections[i] = 第 i 张图的检测结果
    float  elapsed_ms = 0.0f;              // 推理耗时（毫秒）
    bool   ok = false;                     // 是否成功
    std::string error;                     // 错误信息（失败时填充）
};

// 推理引擎抽象接口
//
// 消费方（AsyncInferenceEngine / AsyncParallelEngine / demo / 测试）按本接口编程；
// InferenceEngine（V1 串行）实现全部纯虚成员，ParallelInferenceEngine（V2）
// 将在 T4a 第 2 子轮实现。
class IInferenceEngine {
public:
    // 后处理结果（top-k 分类）——经基类继承后 InferenceEngine::PostResult 同名可用
    struct PostResult {
        int top_class = -1;            // 概率最大的类别索引
        float confidence = 0.0f;       // 对应置信度（softmax 概率）
        std::vector<float> probabilities;  // 各类别概率分布
    };

    virtual ~IInferenceEngine() = default;

    // 禁止拷贝和移动（实现类各自持有不可复制资源）
    IInferenceEngine(const IInferenceEngine&) = delete;
    IInferenceEngine& operator=(const IInferenceEngine&) = delete;
    IInferenceEngine(IInferenceEngine&&) = delete;
    IInferenceEngine& operator=(IInferenceEngine&&) = delete;

protected:
    // 仅派生类可构造（上面的删除声明抑制了隐式默认构造，这里显式补回）
    IInferenceEngine() = default;

public:
    // ─── 线性链前向 ───

    // 单样本前向：input [C,H,W]（conv 链）或 [features]（dense 链）
    virtual mylib::result<Tensor> forward(const Tensor& input) = 0;

    // 批处理：逐样本 forward，返回 per-sample 输出向量
    virtual mylib::result<std::vector<Tensor>> forward_batch(
        const std::vector<Tensor>& inputs) = 0;

    // ─── DAG 模式 ───

    // 从完整配置构建 DAG 推理引擎
    virtual mylib::result<void> build_dag(const NetworkConfig& config) = 0;

    // DAG 前向（支持多输入算子）
    virtual mylib::result<std::vector<Tensor>> forward_dag(
        const std::vector<Tensor>& inputs) = 0;

    // ─── 统一预测接口（前向 + 后处理解码） ───

    // 单样本预测：前向 → 获取 raw → 查找解码器 → 解码 → 返回 InferenceResult
    virtual mylib::result<InferenceResult> predict(const Tensor& input) = 0;

    // 批量预测：forward_batch → 获取 raw → 解码 → 返回 InferenceResult
    virtual mylib::result<InferenceResult> predict_batch(
        const std::vector<Tensor>& inputs) = 0;

    // 检测后处理（DFL decode + NMS）— 便捷接口，内部委托 detect_dfl_nms 解码器
    virtual mylib::result<std::vector<Detection>> detect(
        const std::vector<Tensor>& inputs,
        const NMSConfig& nms_cfg) = 0;

    // 后处理：对输出拉平做 softmax + 取最大索引/置信度
    virtual mylib::result<PostResult> postprocess(const Tensor& output) = 0;

    // ─── 权重 ───

    // 保存内部算子权重（仅线性链：DAG 模式下 ops_ 为空，DAG 存盘请直接用 CheckpointIO::save）
    virtual mylib::result<void> save(const std::string& path) const = 0;
    // 加载权重：DAG 模式下（build_dag 成功后）回填 DAG 算子序列；线性链模式回填 ops_
    virtual mylib::result<void> load(const std::string& path) = 0;

    // ─── 配置与状态 ───

    // 设置后处理配置（decoder 类型 + 解码参数）
    virtual void set_postprocess_config(const PostProcessConfig& config) = 0;
    virtual const PostProcessConfig& postprocess_config() const = 0;

    // 设置内部 BatchNorm 算子的训练/推理模式（推理态用 running 统计）
    virtual void set_training(bool training) = 0;

    // 设置计算设备（推理侧无独立配置结构，用 setter 承载；不参与网络配置）
    virtual void set_device(compute::compute_device d) = 0;
    virtual compute::compute_device device() const = 0;

    // 访问内部算子链（只读；线性链模式，DAG 模式为空表）
    virtual const std::vector<std::shared_ptr<OperatorBase>>& operators() const = 0;

    // 并发能力声明：实现是否允许同一时刻从多线程并发调用 predict。
    // - V1 InferenceEngine（TensorRouter 裸 map 无锁）：false
    // - V2 ParallelInferenceEngine：true（每帧独立 router + 每算子守卫）
    // 缺省 false 是安全侧：AsyncParallelEngine 据此把引擎内并发压到 1。
    virtual bool supports_concurrent_predict() const { return false; }

    // 驱动线程亲和声明：predict 是否需要**非线程池**的调用线程。
    // - 缺省 false：框架可把帧投到全局线程池执行（如 V1 经 AsyncParallelEngine）。
    // - V2 ParallelInferenceEngine：true——帧内 inter-op 要在驱动线程上向全局池
    //   提交子任务并**阻塞等待**；若驱动线程本身就是池任务，嵌套「提交+等待」会
    //   触发 in_pool_task 死锁防护（方案明令禁止）⇒ V2 要求非池驱动线程，
    //   由 AsyncParallelEngine 改用专用帧线程执行 predict（见其实现与手册）。
    // 该声明是安全侧缺省的对称补充：不声明即沿用既有池任务派发，行为零变化。
    virtual bool requires_dedicated_driver_thread() const { return false; }
};

} // namespace inference
} // namespace AI::neural_network
