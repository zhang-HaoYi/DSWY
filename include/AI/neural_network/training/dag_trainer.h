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
#include <optional>
#include <functional>

#include "mylib/result.hpp"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/loss.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/compute/compute_device.h"
#include "AI/neural_network/common/nms_config.h"

// 关键：loss_registry.h 必须在任何可能引入 AI::neural_network::runtime 命名空间的 include 之前
#include "AI/neural_network/registry/loss_registry.h"

namespace AI::neural_network::data { class DetectDataset; }
namespace AI::neural_network::training { class TrainingMetricsCollector; }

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
    // ── 混合精度（fp16/fp32）──
    bool  autocast = false;                 ///< fp16 混合精度训练：主权重 fp32、前向/反向 fp16。
                                            ///  false（缺省）= 与现状位级一致（C1）
    float loss_scale_init = 0.0f;           ///< 动态 loss scale 初值（0=默认 65536；仅 autocast=1 生效）
    int   loss_scale_growth_interval = 0;   ///< 连续健康 N 步后 scale×2（0=默认 2000；P1 阶段消费）
    // ── 分配器相关字段：可选显式覆盖（默认不注入；网络 JSON loss.params 为配置权威）──
    // 注入优先级：cfg.assigner_params（程序最高）> 下列可选字段（显式覆盖，仅覆盖本次）
    // > 网络 JSON loss.params（配置权威）> 模块内建默认。
    // 空（默认）= 不干预，由网络配置 loss.params.assigner_type 决定（缺省 cqglw_taa）。
    std::optional<std::string> assigner;             ///< 分配器类型显式覆盖（空=不注入）
    std::map<std::string, std::any> assigner_params;  ///< 分配器参数（始终后覆盖，最高优先）
    std::optional<float> top_boost_negmax;  ///< 开顶门控阈值显式覆盖（空=不注入；经 assigner_params 下发 cqglw_taa）
    std::optional<float> top_boost_ema;     ///< EMA 惯性系数 α 显式覆盖（空=不注入）
    std::optional<float> top_boost_gtmin;   ///< per-GT 匹配质量门槛显式覆盖（空=不注入）
    std::optional<float> boost_ema;         ///< q_ema 持续质量记忆惯性 β 显式覆盖（空=不注入，与 top_boost_* 同语义）
    std::optional<float> soft_gamma;    ///< 阶段A soft 质量分层幂次 γ 显式覆盖（空=不注入，与 boost_ema 同语义）
    std::optional<float> soft_floor;    ///< 阶段A soft 线性下限显式覆盖（空=不注入，与 soft_gamma 同语义）
    std::optional<float> align_ema;     ///< 阶段B 选样键滑窗惯性 λ 显式覆盖（空=不注入，与 soft_gamma 同语义）
    std::optional<float> falloff_boost; ///< 负样本 q_ema 加权系数 k 显式覆盖（空=不注入，与 soft_gamma 同语义）
    NMSConfig nms;                      ///< NMS 配置
    bool visualize = false;             ///< 是否在训练中可视化预览（需数据集支持）
    int visualize_every = 1;            ///< 可视化开关（1=每个 batch 可视化传入网络的数据，0=关闭）
    int visualize_count = 4;            ///< 每次可视化几张图（0 全部）
    int val_interval = 0;               ///< 每 N epoch val 推理可视化（0=关闭）
    int val_samples = 4;                ///< val 抽样数（0=全部 val）
    float val_conf = 0.25f;              ///< val 置信度阈值（对齐官方 predict=0.25；原 0.7 过严）
    bool test_on_finish = false;        ///< 训练后 test 评估
    int test_samples = 0;               ///< test 抽样数（0=全部）
    float test_conf = 0.25f;             ///< test 置信度阈值（对齐官方 predict=0.25）
    std::string vis_dir;                ///< 可视化保存目录（空=默认 ModelManager 标准路径）
    std::string model_name;             ///< 模型名称（空=使用 NetworkConfig.name，供 ModelManager 使用）

    // 模型导出配置
    struct ExportConfig {
        bool enabled = false;
        std::vector<std::string> formats;
        bool export_best = true;
        bool export_last = true;
        bool export_on_finish = true;
    } export_cfg;

    // 可视化增强配置
    struct VisualizationConfig {
        bool enabled = false;
        std::string output_dir;
        // C11 探针图片禁令（用户裁定）：逐样本原尺寸 PNG（val_epoch_N_s<idx>.png）
        // 落盘开关。缺省 true 保持现状（既有依赖该文件名的测试不破）；
        // model 训练配置显式置 false，只保留 val_epoch_N.png 拼图与曲线
        bool per_sample_dump = true;
        struct CurveConfig {
            bool enabled = true;
            bool smooth = true;
            int smooth_window = 5;
            bool save_csv = true;
        } loss_curve;
        CurveConfig accuracy_curve;
        CurveConfig lr_curve;
        struct ConfusionMatrixConfig {
            bool enabled = false;
            bool normalized = true;
            float iou_threshold = 0.5f;
        } confusion_matrix;
        struct PrCurveConfig {
            bool enabled = false;
            int num_thresholds = 101;
        } pr_curve;
        struct F1CurveConfig {
            bool enabled = false;
            int num_thresholds = 101;
        } f1_curve;
        struct BatchVisConfig {
            bool enabled = false;
            int every_n_epochs = 1;
            int max_samples = 4;
        } batch_vis;
        struct InferenceVisConfig {
            bool enabled = false;
            int interval = 0;
            int max_samples = 4;
            float conf_threshold = 0.25f;
            bool save_predictions = true;
            bool save_comparison = false;
        } val_vis;
        InferenceVisConfig test_vis;
        struct ExplainabilityConfig {
            bool enabled = false;
            bool grad_cam = false;
            bool attention_map = false;
            bool feature_map = false;
            std::vector<std::string> target_layers;
        } explainability;
    } vis_cfg;

    // 训练报告配置
    struct ReportConfig {
        bool enabled = false;
        bool save_json = true;
        bool save_markdown = false;
        bool include_config = true;
        bool include_metrics = true;
        bool include_timing = true;
    } report_cfg;

    // ── 纯观测钩子，缺省 nullptr 零行为变化 ──
    // 每个 epoch 循环体末尾（checkpoint/验证/best 导出等 epoch 事件之后、下一 epoch
    // 开始之前）调用一次，参数=已完成轮数（1-based）。仅观测（如逐 epoch 显存水位
    // 采样），判空后调用，不改变任何既有控制流/时序语义。
    std::function<void(int)> on_epoch_end;
};

// ── P3-A 批预取双缓冲辅助（切片 S4；实现在 dag_trainer.cpp）──
// 语义：submit(i) 把 batches[i] 的整批堆叠（[B,C,H,W] 打包拷贝）异步提交到
// runtime::thread_pool；wait_take(i, out) 阻塞收割并 move 进 out。
// 任何不可用/失败均返回 false，调用方必须回退同步堆叠（正确性优先——
// 两路产物位级同源，共用同一 stack_batch_core）。
// 暴露为公有类仅为单测可直测确定性契约（同 seed 位级/边界/回退）；
// 不属于 TrainConfig 配置面（C1b：零新增训练配置键）。
class BatchPrefetcher {
public:
    BatchPrefetcher(const std::vector<data::Batch>& batches, bool enabled);
    ~BatchPrefetcher();
    BatchPrefetcher(const BatchPrefetcher&) = delete;
    BatchPrefetcher& operator=(const BatchPrefetcher&) = delete;

    bool active() const;                 // 预取是否启用
    bool submit(size_t index);           // 异步堆叠 batches[index]；不可用/越界 → false
    bool wait_take(size_t index, Tensor& out);  // 收割 index 批堆叠结果；未命中/失败 → false
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// P3-A 预取开关判据（run() 与单测共用纯函数）：
// env MYLIB_BATCH_PREFETCH=0 → 关（仅故障回退面，不进 TrainConfig —— C1b）；
// 线程池未初始化 → 关；当前已在池任务上下文（嵌套防过载，同 gemm_mt 降级先例）→ 关。
// 缺省（正常进程池已初始化）= 开。
bool batch_prefetch_allowed();

// ── P3-B 批内 TAA 前半流水开关判据（切片 S4 后半；run() 与单测共用纯函数）──
// env MYLIB_TAA_PIPELINE=0|off|OFF → 关（精确匹配，仅故障回退面，不进
// TrainConfig —— C1b）；线程池未初始化/嵌套池任务上下文 → 关；缺省 = 开
// （位级中性是前提：流水只重排无状态段的执行时机，不改逐元素表达式与样本序）。
bool taa_pipeline_allowed();

// ── P3-B 流水激活观测钩子（测试/诊断用；非 TrainConfig 键、非分段计时键 —— C1b/C7）──
// 池任务路径真实执行梯度清洗的次数（线程安全原子计数，fetch_add 与数值路径无关
// ⇒ 位级中性 C1）；缺省 0。reset 仅供单测 ON/OFF 臂间隔离，不进任何生产数值路径。
size_t taa_pipeline_pool_clean_count();
void taa_pipeline_pool_clean_reset();

// DAG 训练结果
struct TrainResult {
    bool ok = false;                    ///< 是否成功
    float final_loss = 0.0f;            ///< 最终（最后 epoch）平均损失
    std::vector<float> losses;          ///< 每 epoch 的平均损失
    std::vector<float> val_losses;      ///< 每个验证间隔的 val 平均损失（与 val_epochs 对应）
    std::vector<int> val_epochs;        ///< 每个验证间隔对应的 epoch（1-based）
    float test_loss = 0.0f;             ///< 训练结束后 test 集平均损失（未评估为 0）
    std::string message;                ///< 错误/状态信息

    std::vector<float> train_accuracies;
    std::vector<float> val_accuracies;
    std::vector<float> learning_rates;
    struct ConfusionMatrix {
        std::vector<std::vector<int>> matrix;
        std::vector<std::string> class_names;
        int true_positives = 0;
        int false_positives = 0;
        int false_negatives = 0;
        int true_negatives = 0;
    } confusion_matrix;
    struct PrCurveData {
        std::vector<float> precision;
        std::vector<float> recall;
        std::vector<float> thresholds;
        float average_precision = 0.0f;
    } pr_curve;
    struct F1CurveData {
        std::vector<float> f1_scores;
        std::vector<float> thresholds;
        float best_f1 = 0.0f;
        float best_threshold = 0.0f;
    } f1_curve;
    struct TimingStats {
        float total_seconds = 0.0f;        ///< run 全程墙钟（train_start→导出收尾）
        float avg_epoch_seconds = 0.0f;    ///< epoch_times 均值（轮头→轮末含验证/导出/钩子）
        float avg_batch_seconds = 0.0f;    ///< 每批均摊 = total_seconds / (完成轮数×每轮批数)；含 epoch 事件/验证等全部墙钟的每批均摊
        std::vector<float> epoch_times;    ///< 每完成一轮的全程墙钟秒（轮头 epoch_start→轮末）
    } timing;
    std::vector<std::string> exported_files;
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
    NetworkConfig resolved_config_;         ///< build() 内 resolve 后的配置（nc 实测值/detect_head 移除，融合前结构）——ONNX 导出 mylib_config（A 方案）来源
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
    // metrics_collector: 可选，用于收集检测指标（PR/F1/混淆矩阵）
    // per_sample_dump: 逐样本原尺寸 PNG 落盘开关（vis_cfg.per_sample_dump 透传）
    void run_inference_vis_(
        const data::DetectDataset& ds,
        const std::vector<size_t>& indices,
        float conf_threshold,
        const std::string& save_path,
        const std::string& split_name,
        int epoch,
        TrainingMetricsCollector* metrics_collector = nullptr,
        bool per_sample_dump = true);
};

} // namespace AI::neural_network::training
