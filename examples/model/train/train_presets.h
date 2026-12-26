#pragma once

/**
 * @file train_presets.h
 * @brief 训练侧预设模型定义（原 train_yolov8.cpp 文件级 MODEL_PRESETS）
 */

#include <vector>
#include <string>

#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/config/yolov8_pose_presets.h"

namespace app {

// ==================== 预设模型定义 ====================

struct ModelPreset {
    std::string name;
    std::string description;
    const char* json_config;
};

static const std::vector<ModelPreset> MODEL_PRESETS = {
    // 官方参数版实测 ~2.46M(nc=1)/~2.49M(nc=80)——库浅 detect 头比 ultralytics
    // 完整头的 3.2M 小，故标签取 ~2.5M；"最快"归窄通道 small
    {"yolov8n", "Nano (~2.5M params, 官方参数)", AI::neural_network::yolov8::presets::YOLOV8N_JSON},
    // 窄通道快速版：与 yolov8n 仅 operators 段（通道/重复数）不同，loss 等库特殊配置一致
    {"yolov8small", "Small 窄通道版 (~0.2M params, 最快)", AI::neural_network::yolov8::presets::YOLOV8_SMALL_JSON},
    // pose 预设（yolov8_pose_presets.h）：detect_head + pose_head 双头，
    // 训练界面可见；v1 路径对 pose 的拒绝由 model 侧入口逻辑负责（不在此头做分流）
    {"yolov8n-pose", "Nano Pose (官方参数, 17 关键点)", AI::neural_network::yolov8::presets::YOLOV8N_POSE_JSON},
    {"yolov8n-pose-kpt", "Nano Pose 框选-关键点魔改 (kpt_shape=[3,3], 3 关键点)", AI::neural_network::yolov8::presets::YOLOV8N_POSE_KEYPOINT_JSON},
};

}  // namespace app
