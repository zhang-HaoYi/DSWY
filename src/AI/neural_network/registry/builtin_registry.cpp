// builtin_registry.cpp - 内置算子/损失/优化器/数据集/分配器统一注册
// 收敛所有静态 registrar 为配置引擎入口的一次性注册
// 替代各算子 .cpp 中分散的静态 registrar + 各调用方手写 force_register()

#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/registry/optimizer_registry.h"
#include "AI/neural_network/registry/dataset_registry.h"
#include "AI/neural_network/registry/assigner_registry.h"

// 算子头文件
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/activation_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/pooling_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/operators/conv_bn_silu_operator.h"
#include "AI/neural_network/operators/attention_operator.h"
#include "AI/neural_network/operators/layout_adaptor_operator.h"
#include "AI/neural_network/operators/channel_slice_operator.h"
#include "AI/neural_network/operators/elementwise_add_operator.h"

// 损失函数头文件
#include "AI/neural_network/registry/loss_operators.h"
#include "AI/neural_network/loss/yolov8_loss.h"

// 优化器头文件
#include "AI/neural_network/training/optimizer.h"

// 分配器头文件
#include "AI/neural_network/training/task_aligned_assigner.h"
#include "AI/neural_network/training/cqglw_taa_assigner.h"

#include <mutex>

namespace AI::neural_network {

void ensure_built_in_registered() {
    static std::once_flag flag;
    std::call_once(flag, []() {
        using registry::OperatorRegistry;
        using registry::LossRegistry;
        using registry::OptimizerRegistry;
        using registry::AssignerRegistry;

        // ── 内置算子注册（全部声明 image 布局）──
        OperatorRegistry::register_operator("conv2d",
            []() -> std::unique_ptr<OperatorBase> { return std::make_unique<operators::Conv2dOperator>(); },
            LayoutKind::image);
        OperatorRegistry::register_operator("dense",
            []() -> std::unique_ptr<OperatorBase> { return std::make_unique<operators::DenseOperator>(); },
            LayoutKind::image);
        OperatorRegistry::register_operator("relu",
            []() -> std::unique_ptr<OperatorBase> { return std::make_unique<operators::ActivationOperator>(operators::ActivationType::RELU); },
            LayoutKind::image);
        OperatorRegistry::register_operator("sigmoid",
            []() -> std::unique_ptr<OperatorBase> { return std::make_unique<operators::ActivationOperator>(operators::ActivationType::SIGMOID); },
            LayoutKind::image);
        OperatorRegistry::register_operator("silu",
            []() -> std::unique_ptr<OperatorBase> { return std::make_unique<operators::SiluOperator>(); },
            LayoutKind::image);
        OperatorRegistry::register_operator("leaky_relu",
            []() -> std::unique_ptr<OperatorBase> { return std::make_unique<operators::ActivationOperator>(operators::ActivationType::LEAKY_RELU); },
            LayoutKind::image);
        OperatorRegistry::register_operator("max_pool2d",
            []() -> std::unique_ptr<OperatorBase> { return std::make_unique<operators::MaxPoolOperator>(); },
            LayoutKind::image);
        OperatorRegistry::register_operator("avg_pool2d",
            []() -> std::unique_ptr<OperatorBase> { return std::make_unique<operators::AvgPoolOperator>(); },
            LayoutKind::image);
        OperatorRegistry::register_operator("batch_norm",
            []() -> std::unique_ptr<OperatorBase> { return std::make_unique<operators::BatchNormOperator>(); },
            LayoutKind::image);
        OperatorRegistry::register_operator("upsample",
            []() -> std::unique_ptr<OperatorBase> { return std::make_unique<operators::UpsampleOperator>(); },
            LayoutKind::image);
        OperatorRegistry::register_operator("concat",
            []() -> std::unique_ptr<OperatorBase> { return std::make_unique<operators::ConcatOperator>(); },
            LayoutKind::image);
        OperatorRegistry::register_operator("composite",
            []() -> std::unique_ptr<OperatorBase> { return std::make_unique<operators::CompositeOperator>(); },
            LayoutKind::image);
        OperatorRegistry::register_operator("c2f",
            []() -> std::unique_ptr<OperatorBase> { return std::make_unique<operators::C2fOperator>(); },
            LayoutKind::image);
        OperatorRegistry::register_operator("sppf",
            []() -> std::unique_ptr<OperatorBase> { return std::make_unique<operators::SPPFOperator>(); },
            LayoutKind::image);
        OperatorRegistry::register_operator("detect_head",
            []() -> std::unique_ptr<OperatorBase> { return std::make_unique<operators::DetectHeadOperator>(); },
            LayoutKind::image);

        // 融合算子：推理态 conv→bn+silu 单算子，训练态走内部子链
        OperatorRegistry::register_operator("conv_bn_silu",
            []() -> std::unique_ptr<OperatorBase> { return std::make_unique<operators::ConvBnSiLUOperator>(); },
            LayoutKind::image);

        // 注意力算子（sequence 布局锚点）
        OperatorRegistry::register_operator("attention",
            []() -> std::unique_ptr<OperatorBase> { return std::make_unique<operators::AttentionOperator>(); },
            LayoutKind::sequence);

        // 布局适配器（内部算子，DAGBuilder 自动插入）
        OperatorRegistry::register_operator("_layout_adaptor_image_to_seq",
            []() -> std::unique_ptr<OperatorBase> {
                return std::make_unique<operators::LayoutAdaptorOperator>(operators::LayoutAdaptorKind::IMAGE_TO_SEQ);
            },
            LayoutKind::sequence);
        OperatorRegistry::register_operator("_layout_adaptor_seq_to_image",
            []() -> std::unique_ptr<OperatorBase> {
                return std::make_unique<operators::LayoutAdaptorOperator>(operators::LayoutAdaptorKind::SEQ_TO_IMAGE);
            },
            LayoutKind::image);

        // 通道区间拷贝（内部算子，供复合算子编排 chunk / cat / 梯度拆分回填）
        OperatorRegistry::register_operator("_channel_slice",
            []() -> std::unique_ptr<OperatorBase> {
                return std::make_unique<operators::ChannelSliceOperator>();
            },
            LayoutKind::image);

        // 逐元素相加（内部算子，供复合算子编排 shortcut 与梯度累加）
        OperatorRegistry::register_operator("_elementwise_add",
            []() -> std::unique_ptr<OperatorBase> {
                return std::make_unique<operators::ElementwiseAddOperator>();
            },
            LayoutKind::image);

        // ── 内置损失函数注册 ──
        LossRegistry::register_loss("mse",
            []() { return std::make_unique<operators::MseLoss>(); });
        LossRegistry::register_loss("cross_entropy",
            []() { return std::make_unique<operators::CrossEntropyLoss>(); });
        LossRegistry::register_loss("ciou",
            []() { return std::make_unique<operators::CiouLoss>(); });
        LossRegistry::register_loss("dfl",
            []() { return std::make_unique<operators::DflLoss>(); });
        LossRegistry::register_loss("binary_cross_entropy",
            []() { return std::make_unique<operators::BinaryCrossEntropyLoss>(); });
        LossRegistry::register_loss("focal",
            []() { return std::make_unique<operators::FocalLoss>(); });
        LossRegistry::register_loss("huber",
            []() { return std::make_unique<operators::HuberLoss>(); });
        LossRegistry::register_loss("yolov8",
            []() -> std::unique_ptr<LossBase> { return std::make_unique<loss::Yolov8Loss>(); });

        // ── 内置优化器注册 ──
        OptimizerRegistry::register_optimizer("sgd",
            [](const training::OptimizerConfig& config) -> std::unique_ptr<training::Optimizer> {
                training::OptimizerConfig cfg = config;
                cfg.kind = training::OptimizerKind::SGD;
                return std::make_unique<training::Optimizer>(cfg);
            });
        OptimizerRegistry::register_optimizer("adam",
            [](const training::OptimizerConfig& config) -> std::unique_ptr<training::Optimizer> {
                training::OptimizerConfig cfg = config;
                cfg.kind = training::OptimizerKind::Adam;
                return std::make_unique<training::Optimizer>(cfg);
            });
        OptimizerRegistry::register_optimizer("adamw",
            [](const training::OptimizerConfig& config) -> std::unique_ptr<training::Optimizer> {
                training::OptimizerConfig cfg = config;
                cfg.kind = training::OptimizerKind::AdamW;
                return std::make_unique<training::Optimizer>(cfg);
            });

        // ── 内置数据集注册 ──
        // ndjson 和 coco 的工厂函数涉及 DetectDataset 和 ndjson_converter 的复杂逻辑，
        // 保留在 dataset_registry.cpp 的静态 Registrar 中（已保留）。

        // ── 内置分配器注册 ──
        AssignerRegistry::register_assigner("task_aligned",
            []() -> std::unique_ptr<training::AssignerBase> {
                return std::make_unique<training::TaskAlignedAssigner>();
            });
        // CQGLW_TAA：两阶段状态机分配器（阶段A 几何门控按置信度选，
        // negMax EMA 降下来后阶段B 按对齐得分选并做置信度顶升）
        AssignerRegistry::register_assigner("cqglw_taa",
            []() -> std::unique_ptr<training::AssignerBase> {
                return std::make_unique<training::CqglwTaaAssigner>();
            });
    });
}

} // namespace AI::neural_network
