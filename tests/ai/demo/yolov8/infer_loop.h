// infer_loop.h - YOLOv8 实时检测循环
//
// 线程组织（与用户确认的方案）：
// - 相机采集线程：CV 模块相机后台采帧，缓存最新帧
// - 主线程循环：读最新帧 → 黑盒推理层检测 → OpenCV 标注显示 → 等待按键
// 退出键：ESC 或 'q'。

#pragma once

#include "infer_config.h"
#include "AI/inference/inference.h"

#include <opencv2/opencv.hpp>

namespace yolov8_demo {

// 将 OpenCV BGR 交错帧转换为黑盒推理层输入张量
// 约定：adapter 预处理按"每通道连续平面"读取，故输出 shape={h,w,3}、
// data 按 [channel0 平面][channel1 平面][channel2 平面] 排列，并完成 BGR→RGB。
AI::inference::tensor_data mat_to_tensor(const cv::Mat& bgr);

// 运行实时检测循环，直到用户按 ESC/q 退出。
// builder 按需在内部加载模型（from() 延迟加载，首次 run 触发）。
int run_infer_loop(const yolov8_config& cfg, AI::inference::inference_builder builder);

} // namespace yolov8_demo