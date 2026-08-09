// loss_config.h - YOLOv8 损失计算参数配置
//
// 功能：
// - 定义损失计算的所有可配置参数
// - 支持多任务损失权重配置
// - 支持动态权重调整策略
// - 支持小目标增强策略

#pragma once

#include <vector>
#include <cmath>

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {

// 目标分配器配置
struct target_assign_config {
    int topk = 10;              // 每个GT选择的正样本数（YOLOv8官方默认 tal_topk=10）
    float box_weight = 7.5f;    // 边界框损失权重
    float cls_weight = 0.5f;    // 分类损失权重（官方标准，从2.0降到0.5）
    float dfl_weight = 1.5f;    // DFL损失权重
    float alpha = 1.0f;         // 对齐度公式中分类得分的指数（官方 α=1.0）
    float beta = 6.0f;          // 对齐度公式中IoU的指数（官方 β=6.0）
    float eps = 1e-9f;          // 数值稳定性常量（对齐官方 eps=1e-9）

    // 多尺度权重（小、中、大目标）
    std::vector<float> scale_weights = {1.0f, 1.0f, 1.0f};

    // 默认构造函数
    target_assign_config() = default;

    // 带参数构造函数
    target_assign_config(int k, float bw, float cw, float dw)
        : topk(k), box_weight(bw), cls_weight(cw), dfl_weight(dw) {}
};

// CIoU损失配置
struct ciou_config {
    float eps = 1e-7f;              // 数值稳定性常量
    bool use_complete_iou = true;   // 启用完整CIoU（含宽高比惩罚）

    ciou_config() = default;
};

// BCE损失配置
struct bce_config {
    float pos_weight = 1.0f;        // 正样本权重
    float label_smooth = 0.0f;      // 标签平滑系数（0表示关闭）
    float eps = 1e-7f;              // 数值稳定性常量

    bce_config() = default;
};

// DFL损失配置
struct dfl_config {
    int reg_max = 16;               // 分布桶数量
    bool use_distribution = true;   // 启用分布表示
    float eps = 1e-7f;              // 数值稳定性常量

    dfl_config() = default;
};

// 小目标增强配置
struct small_object_config {
    bool enable_enhancement = true; // 启用小目标增强
    float small_threshold = 32.0f;  // 小目标面积阈值（像素）
    float small_weight_factor = 1.5f; // 小目标权重提升因子

    small_object_config() = default;
};

// 动态权重调整配置
struct dynamic_weight_config {
    bool enable_dynamic = true;     // 启用动态调整
    int warmup_epochs = 10;         // 前10 epochs使用低box权重
    int transition_epochs = 30;     // 10-30 epochs逐步提升
    float initial_box_weight = 7.5f; // 初始box权重（对齐官方）
    float final_box_weight = 7.5f;   // 最终box权重

    dynamic_weight_config() = default;

    // 计算当前epoch的box权重
    float get_box_weight(int epoch, int total_epochs) const {
        if (!enable_dynamic) {
            return final_box_weight;
        }

        if (epoch < warmup_epochs) {
            return initial_box_weight;
        } else if (epoch < transition_epochs) {
            // 线性插值
            float progress = static_cast<float>(epoch - warmup_epochs) /
                            static_cast<float>(transition_epochs - warmup_epochs);
            return initial_box_weight + (final_box_weight - initial_box_weight) * progress;
        } else {
            return final_box_weight;
        }
    }
};

// 综合损失配置
struct loss_config {
    target_assign_config assign_cfg;
    ciou_config ciou_cfg;
    bce_config bce_cfg;
    dfl_config dfl_cfg;
    small_object_config small_obj_cfg;
    dynamic_weight_config dynamic_cfg;

    // 梯度裁剪阈值（0=禁用，weight_update_dag 全局裁剪 max_grad_norm_=100 兜底）
    float grad_clip_norm = 100.0f;

    // 损失平滑系数（防止异常值）
    float loss_smooth_factor = 0.1f;

    loss_config() = default;

    // 快速配置：标准YOLOv8配置
    static loss_config yolov8_default() {
        loss_config cfg;
        return cfg;
    }

    // 快速配置：小目标增强模式
    static loss_config small_object_enhanced() {
        loss_config cfg;
        cfg.small_obj_cfg.enable_enhancement = true;
        cfg.small_obj_cfg.small_weight_factor = 2.0f;
        return cfg;
    }

    // 快速配置：快速收敛模式（高box权重）
    static loss_config fast_convergence() {
        loss_config cfg;
        cfg.assign_cfg.box_weight = 10.0f;
        cfg.dynamic_cfg.initial_box_weight = 5.0f;
        return cfg;
    }
};

} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI