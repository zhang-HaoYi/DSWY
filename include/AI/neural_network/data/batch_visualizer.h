// batch_visualizer.h - 训练批可视化辅助（对齐旧分支 image_save_router::draw_batch_preview）
//
// 功能：
// - draw_batch_preview：将 batch 内所有图片 + 所有 GT 框动态排列到画布
// - to_batch_inputs / to_batch_targets：从 Sample 转换为 CHW float 格式
// - 仅在 USE_OPENCV 宏定义时生效
//
// 设计约束：
// - 配置驱动：通过 TrainConfig.visualize 开关控制
// - 非侵入：DAGTrainer 只调用 helper，不含绘制逻辑

#pragma once

#include <vector>
#include <array>
#include <cstddef>
#include "AI/neural_network/core/tensor.h"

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

// 将 batch 内 CHW float [0,1] 图像 + 所有 GT 框（绿）排列到画布
cv::Mat draw_batch_preview(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    int img_size,
    int canvas_size = 1024);

// 将 batch 内 CHW float [0,1] 图像 + GT 框（绿）+ 预测框（红）排列到画布
// batch_detections[i] = 该图的检测结果，每行 {l,t,r,b,class_id,confidence}（画布系归一化）
cv::Mat draw_inference_preview(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    const std::vector<std::vector<std::array<float, 6>>>& batch_detections,
    int img_size,
    int canvas_size = 1024);

// 逐样本渲染：返回每样本已画好 GT（绿）+ 预测框（红）的原尺寸 BGR 格子
// 即 draw_inference_preview 的前半段（不含 compose_grid 拼图），
// 供「逐样本原尺寸落 PNG」与拼图对照使用。
// 注意：与旧实现一致，CHW 非法（元素数不足）的样本会被跳过，
//       因此返回值可能少于 batch_inputs.size()，调用方需自行对齐索引。
std::vector<cv::Mat> render_inference_cells(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    const std::vector<std::vector<std::array<float, 6>>>& batch_detections,
    int img_size);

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

inline cv::Mat draw_inference_preview(
    const std::vector<std::vector<float>>&,
    const std::vector<std::vector<float>>&,
    const std::vector<std::vector<std::array<float, 6>>>&,
    int, int = 1024) { return cv::Mat(); }

inline std::vector<cv::Mat> render_inference_cells(
    const std::vector<std::vector<float>>&,
    const std::vector<std::vector<float>>&,
    const std::vector<std::vector<std::array<float, 6>>>&,
    int) { return {}; }

} // namespace AI::neural_network::data

#endif
