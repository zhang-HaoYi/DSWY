// batch_visualizer.h - 训练批可视化辅助（对齐旧分支 image_save_router::draw_batch_preview）
//
// 功能：
// - draw_batch_preview：将 batch 内所有图片 + GT 框（按类别着色）+ GT 关键点排列到画布
// - draw_inference_preview / render_inference_cells：同层绘制 GT 与预测框（均按类别着色）
// - to_batch_inputs / to_batch_targets：从 Sample 转换为 CHW float 格式
// - 仅在 USE_OPENCV 宏定义时生效
//
// 设计约束：
// - 配置驱动：通过 TrainConfig.visualize 开关控制
// - 非侵入：DAGTrainer 只调用 helper，不含绘制逻辑
// - 颜色由 AI::neural_network::make_class_palette/class_color_at 按类别数确定性派生，
//   不读不写 class_name.txt 等类别条目文件

#pragma once

#include <vector>
#include <array>
#include <cstddef>
#include "AI/neural_network/core/tensor.h"

namespace AI::neural_network::data {

// 预览关键点：某样本的一条 GT 所属关键点，画布系归一化坐标（与 GT 框同一坐标系，
// x/y 取值 0..1）。class_id 取自该点所属 GT 框的类别，slot 为数据集槽位。
// 绘制门禁（draw_* 内统一执行）：valid 为真、visibility > 0、x/y 在 0..1、
// class_id >= 0、slot >= 0；其余点跳过。保护类/无槽位类由数据侧不产出有效点。
struct PreviewKeypoint {
    int class_id = -1;
    int slot = -1;
    float x = 0.0f;
    float y = 0.0f;
    float visibility = 0.0f;
    bool valid = false;
};

} // namespace AI::neural_network::data

#ifdef USE_OPENCV

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

namespace AI::neural_network::data {

// 从 Sample 提取 batch_inputs（CHW float 向量列表）
std::vector<std::vector<float>> to_batch_inputs(
    const std::vector<Tensor>& inputs);

// 从 Sample 提取 batch_targets（每图所有 GT 框，每行 cls,l,t,r,b 画布系归一化）
std::vector<std::vector<float>> to_batch_targets(
    const std::vector<Tensor>& targets);

// 旧签名：将 batch 内 CHW float [0,1] 图像 + 按类别着色的 GT 框排列到画布
// 无类别数参数（v1 冻结调用方）：类别数按整批 targets 最大 class_id + 1 派生。
cv::Mat draw_batch_preview(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    int img_size,
    int canvas_size = 1024);

// 带类别数与 GT 关键点的训练预览：GT 框按 class_id 从调色板着色，标签为 GT cls=N；
// batch_keypoints[i] 为 batch_inputs[i] 的 GT 关键点（画布系归一化），空表示不画。
// num_classes <= 0 时类别数按整批 targets 最大 class_id + 1 派生。
cv::Mat draw_batch_preview(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    int img_size,
    int num_classes,
    const std::vector<std::vector<PreviewKeypoint>>& batch_keypoints,
    int canvas_size = 1024);

// 旧签名：将 batch 内 CHW float [0,1] 图像 + 按类别着色的 GT/预测框排列到画布
// batch_detections[i] = 该图的检测结果，每行 {l,t,r,b,class_id,confidence}（画布系归一化）
// GT 为 2px 实线 + GT cls=N；预测为 1px 实线 + pred cls=N xx%。
cv::Mat draw_inference_preview(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    const std::vector<std::vector<std::array<float, 6>>>& batch_detections,
    int img_size,
    int canvas_size = 1024);

// 带类别数与 GT 关键点的推理对照图：颜色口径与旧签名一致，类别数由 num_classes
// 显式给出（<=0 时按 targets/detections 最大 class_id + 1 派生）。
// batch_keypoints[i] 为 batch_inputs[i] 的 GT 关键点（画布系归一化）。
cv::Mat draw_inference_preview(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    const std::vector<std::vector<std::array<float, 6>>>& batch_detections,
    int img_size,
    int num_classes,
    const std::vector<std::vector<PreviewKeypoint>>& batch_keypoints,
    int canvas_size = 1024);

// 逐样本渲染：返回每样本已画好 GT 框 + 预测框（均按类别着色）+ GT 关键点的原尺寸
// BGR 格子，即 draw_inference_preview 的前半段（不含 compose_grid 拼图），
// 供「逐样本原尺寸落 PNG」与拼图对照使用。
// 注意：与旧实现一致，CHW 非法（元素数不足）的样本会被跳过，
//       因此返回值可能少于 batch_inputs.size()，调用方需自行对齐索引。
std::vector<cv::Mat> render_inference_cells(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    const std::vector<std::vector<std::array<float, 6>>>& batch_detections,
    int img_size);

// 带类别数与 GT 关键点的逐样本渲染（颜色口径同上）。
std::vector<cv::Mat> render_inference_cells(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    const std::vector<std::vector<std::array<float, 6>>>& batch_detections,
    int img_size,
    int num_classes,
    const std::vector<std::vector<PreviewKeypoint>>& batch_keypoints);

} // namespace AI::neural_network::data

#else

namespace AI::neural_network::data {

inline std::vector<std::vector<float>> to_batch_inputs(
    const std::vector<Tensor>&) { return {}; }

inline std::vector<std::vector<float>> to_batch_targets(
    const std::vector<Tensor>&) { return {}; }

inline cv::Mat draw_batch_preview(
    const std::vector<std::vector<float>>&,
    const std::vector<std::vector<float>>&,
    int, int = 1024) { return cv::Mat(); }

inline cv::Mat draw_batch_preview(
    const std::vector<std::vector<float>>&,
    const std::vector<std::vector<float>>&,
    int, int,
    const std::vector<std::vector<PreviewKeypoint>>&,
    int = 1024) { return cv::Mat(); }

inline cv::Mat draw_inference_preview(
    const std::vector<std::vector<float>>&,
    const std::vector<std::vector<float>>&,
    const std::vector<std::vector<std::array<float, 6>>>&,
    int, int = 1024) { return cv::Mat(); }

inline cv::Mat draw_inference_preview(
    const std::vector<std::vector<float>>&,
    const std::vector<std::vector<float>>&,
    const std::vector<std::vector<std::array<float, 6>>>&,
    int, int,
    const std::vector<std::vector<PreviewKeypoint>>&,
    int = 1024) { return cv::Mat(); }

inline std::vector<cv::Mat> render_inference_cells(
    const std::vector<std::vector<float>>&,
    const std::vector<std::vector<float>>&,
    const std::vector<std::vector<std::array<float, 6>>>&,
    int) { return {}; }

inline std::vector<cv::Mat> render_inference_cells(
    const std::vector<std::vector<float>>&,
    const std::vector<std::vector<float>>&,
    const std::vector<std::vector<std::array<float, 6>>>&,
    int, int,
    const std::vector<std::vector<PreviewKeypoint>>&) { return {}; }

} // namespace AI::neural_network::data

#endif
