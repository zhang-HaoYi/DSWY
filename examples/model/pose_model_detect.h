// examples/model/pose_model_detect.h
// v1 入口对 pose 的拒绝判定（结构事实，不看模型名/预设名，也不读取 class_name.txt）。
//
// 判定依据（优先级从高到低）：
//   1. 训练侧：所选网络结构（配置文件 > 显式预设 > model_name 匹配 > 默认预设）的
//      operators[].type 是否含 pose_head；
//   2. 推理侧模型目录：<名>_config.json 含 pose_head；否则解析 ONNX：
//      - metadata mylib_config 的 operators 含 pose_head（库内 v1 导出件）；
//      - metadata mylib_tasks_json 的任务含 kpt（v3 训练导出的 pose 模型）；
//      - metadata kpt_shape=[K,3] / task=pose / head=Pose（Ultralytics 官方 pose 导出）。
// class_name.txt 的 kpt_shape 来自数据集元数据，不能作为模型有 kp 输出的充分条件，
// 因此本模块完全不读取它。

#pragma once

#include <string>

#include "AI/neural_network/core/config.h"
#include "AI/neural_network/models/model_manager.h"

namespace app {

// 判定事实 + 依据（依据直接用于 UI 状态行与日志）
struct PoseFact {
    bool is_pose = false;
    std::string basis;
};

// 结构事实：NetworkConfig 的 operators 里是否有 pose_head 算子
bool network_config_has_pose_head(const AI::neural_network::NetworkConfig& cfg);

// JSON 文本事实：operators[].type 是否含 pose_head（无法解析时返回 false）
bool config_json_has_pose_head(const std::string& json_text);

// 训练入口：按与训练体相同的解析顺序（配置文件 > 显式预设 > model_name 匹配 >
// 默认预设）判定所选网络结构是否为 pose。只做事实判定，不 REPLACE 后续解析错误路径。
PoseFact training_selection_pose(const std::string& network_config_path,
                                 const std::string& selected_preset_name,
                                 const std::string& model_name);

// 推理入口：按模型目录里的结构/元数据事实判定模型是否为 pose。
PoseFact detect_model_pose(const AI::neural_network::ModelManager& mgr,
                           const std::string& model_name);

// v1/v2 入口对 pose 的统一拒绝文案（UI 状态行与日志共用同一句）
inline constexpr const char* kPoseV1RejectText = "不支持（v1 不支持 pose，请用 v3）";

}  // namespace app
