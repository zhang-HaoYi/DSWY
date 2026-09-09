// nms_config.h - NMS（非极大值抑制）统一配置
//
// 功能：
// - 提供训练（training）和推理（inference）共用的 NMSConfig 结构体
// - 消除 training::NMSConfig 与 inference::NMSConfig 的重复定义
//
// 设计说明：
// - NMSConfig 定义在 AI::neural_network 命名空间下
// - training 和 inference 命名空间通过 using 引入，保持接口兼容

#pragma once

namespace AI::neural_network {

// NMS 配置（统一定义）
struct NMSConfig {
    float conf_threshold = 0.25f;   ///< 置信度阈值
    float iou_threshold = 0.45f;    ///< IoU 阈值
    int max_detections = 300;       ///< 最大检测数
};

} // namespace AI::neural_network
