// infer_config.h - YOLOv8 实时检测 demo 通用配置
//
// 保存用户通过终端菜单逐步配置的推理参数：
// - 模型选择（res/models/<模型名称> 下的主文件）
// - 推理后处理参数（置信度 / IoU）
// - 推理后端（auto / cpu / rhi-gl / rhi-dx）
// - 摄像头编号 / 帧率

#pragma once

#include <string>

namespace yolov8_demo {

// demo 全局配置
struct yolov8_config {
    // 模型：目录名与主文件（.pt/.json/.onnx，黑盒推理层可识别）
    std::string model_dir;      // res/models/<model_dir>
    std::string model_path;     // 模型主文件绝对路径

    // 推理后端（device_selector 语义：auto / cpu / rhi-gl / rhi-dx）
    std::string device = "auto";

    // YOLO 后处理阈值
    float conf_threshold = 0.25f;
    float iou_threshold = 0.45f;

    // 摄像头
    int camera_id = 0;
    int fps = 30;

    // 是否已完成模型选择（未完成不可启动实时检测）
    bool has_model() const { return !model_path.empty(); }
};

} // namespace yolov8_demo