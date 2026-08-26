// inference.h - 推理框架统一入口
//
// 使用方式：
//   #include "AI/inference/inference.h"
//
//   auto dets = AI::inference::from("yolov8n.pt")
//       .device("auto")
//       .conf_threshold(0.25f)
//       .iou_threshold(0.45f)
//       .run(image_data, w, h)
//       .output<AI::inference::detect_result>();
//
// 模块组成：
// - inference_result.h   类型安全结果（tensor_data/detect_result/classify_result）
// - model_adapter.h      模型适配层（model_adapter_base / model_meta / device_config）
// - device_selector.h    设备选择
// - model_registry.h     文件 → 适配器路由
// - inference_builder.h  链式 API
// - adapters/yolo_adapter.h  YOLOv8 适配器

#pragma once

#include "inference_result.h"
#include "model_adapter.h"
#include "device_selector.h"
#include "model_registry.h"
#include "inference_builder.h"
#include "adapters/yolo_adapter.h"