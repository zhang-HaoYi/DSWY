// bbox_utils.h - 边界框工具函数
// YOLOv8检测相关的边界框操作
//
// 功能：
// - 边界框格式转换
// - IoU计算
// - 边界框编解码

#pragma once

#include <cmath>
#include <vector>
#include <algorithm>

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {
namespace core {

// 边界框结构（xyxy格式）
struct bbox_xyxy {
    float x1, y1, x2, y2;
    int class_id = -1;
    float confidence = 0.0f;
    
    float width() const { return x2 - x1; }
    float height() const { return y2 - y1; }
    float area() const { return width() * height(); }
    float center_x() const { return (x1 + x2) / 2.0f; }
    float center_y() const { return (y1 + y2) / 2.0f; }
};

// 边界框结构（xywh格式）
struct bbox_xywh {
    float x, y, w, h;  // 中心坐标和宽高
    int class_id = -1;
    float confidence = 0.0f;
    
    float area() const { return w * h; }
    float x1() const { return x - w / 2.0f; }
    float y1() const { return y - h / 2.0f; }
    float x2() const { return x + w / 2.0f; }
    float y2() const { return y + h / 2.0f; }
};

// 格式转换：xyxy -> xywh
inline bbox_xywh xyxy_to_xywh(const bbox_xyxy& box) {
    bbox_xywh result;
    result.x = (box.x1 + box.x2) / 2.0f;
    result.y = (box.y1 + box.y2) / 2.0f;
    result.w = box.x2 - box.x1;
    result.h = box.y2 - box.y1;
    result.class_id = box.class_id;
    result.confidence = box.confidence;
    return result;
}

// 格式转换：xywh -> xyxy
inline bbox_xyxy xywh_to_xyxy(const bbox_xywh& box) {
    bbox_xyxy result;
    result.x1 = box.x - box.w / 2.0f;
    result.y1 = box.y - box.h / 2.0f;
    result.x2 = box.x + box.w / 2.0f;
    result.y2 = box.y + box.h / 2.0f;
    result.class_id = box.class_id;
    result.confidence = box.confidence;
    return result;
}

// 计算IoU（交并比）
inline float iou(const bbox_xyxy& a, const bbox_xyxy& b) {
    float inter_x1 = std::max(a.x1, b.x1);
    float inter_y1 = std::max(a.y1, b.y1);
    float inter_x2 = std::min(a.x2, b.x2);
    float inter_y2 = std::min(a.y2, b.y2);
    
    float inter_w = std::max(0.0f, inter_x2 - inter_x1);
    float inter_h = std::max(0.0f, inter_y2 - inter_y1);
    float inter_area = inter_w * inter_h;
    
    float union_area = a.area() + b.area() - inter_area;
    
    if (union_area <= 0.0f) {
        return 0.0f;
    }
    return inter_area / union_area;
}

// 计算IoU（xywh格式）
inline float iou(const bbox_xywh& a, const bbox_xywh& b) {
    return iou(xywh_to_xyxy(a), xywh_to_xyxy(b));
}

// 计算GIoU（广义IoU）
inline float giou(const bbox_xyxy& a, const bbox_xyxy& b) {
    float inter_x1 = std::max(a.x1, b.x1);
    float inter_y1 = std::max(a.y1, b.y1);
    float inter_x2 = std::min(a.x2, b.x2);
    float inter_y2 = std::min(a.y2, b.y2);
    
    float inter_w = std::max(0.0f, inter_x2 - inter_x1);
    float inter_h = std::max(0.0f, inter_y2 - inter_y1);
    float inter_area = inter_w * inter_h;
    
    float union_area = a.area() + b.area() - inter_area;
    
    // 最小外接矩形
    float c_x1 = std::min(a.x1, b.x1);
    float c_y1 = std::min(a.y1, b.y1);
    float c_x2 = std::max(a.x2, b.x2);
    float c_y2 = std::max(a.y2, b.y2);
    float c_area = (c_x2 - c_x1) * (c_y2 - c_y1);
    
    if (union_area <= 0.0f) {
        return 0.0f;
    }
    
    float iou_val = inter_area / union_area;
    float giou_val = iou_val - (c_area - union_area) / c_area;
    
    return giou_val;
}

// 计算DIoU（距离IoU）
inline float diou(const bbox_xyxy& a, const bbox_xyxy& b) {
    float iou_val = iou(a, b);
    
    // 中心点距离
    float a_cx = a.center_x();
    float a_cy = a.center_y();
    float b_cx = b.center_x();
    float b_cy = b.center_y();
    float center_dist_sq = (a_cx - b_cx) * (a_cx - b_cx) + 
                           (a_cy - b_cy) * (a_cy - b_cy);
    
    // 最小外接矩形对角线
    float c_x1 = std::min(a.x1, b.x1);
    float c_y1 = std::min(a.y1, b.y1);
    float c_x2 = std::max(a.x2, b.x2);
    float c_y2 = std::max(a.y2, b.y2);
    float c_diag_sq = (c_x2 - c_x1) * (c_x2 - c_x1) + 
                      (c_y2 - c_y1) * (c_y2 - c_y1);
    
    if (c_diag_sq <= 0.0f) {
        return iou_val;
    }
    
    return iou_val - center_dist_sq / c_diag_sq;
}

// 计算CIoU（完整IoU）
inline float ciou(const bbox_xyxy& a, const bbox_xyxy& b) {
    float iou_val = iou(a, b);
    
    // 中心点距离
    float a_cx = a.center_x();
    float a_cy = a.center_y();
    float b_cx = b.center_x();
    float b_cy = b.center_y();
    float center_dist_sq = (a_cx - b_cx) * (a_cx - b_cx) + 
                           (a_cy - b_cy) * (a_cy - b_cy);
    
    // 最小外接矩形对角线
    float c_x1 = std::min(a.x1, b.x1);
    float c_y1 = std::min(a.y1, b.y1);
    float c_x2 = std::max(a.x2, b.x2);
    float c_y2 = std::max(a.y2, b.y2);
    float c_diag_sq = (c_x2 - c_x1) * (c_x2 - c_x1) + 
                      (c_y2 - c_y1) * (c_y2 - c_y1);
    
    // 宽高比一致性
    float a_w = a.width();
    float a_h = a.height();
    float b_w = b.width();
    float b_h = b.height();
    
    constexpr float eps = 1e-7f;
    float arctan_diff = std::atan(a_w / (a_h + eps)) - std::atan(b_w / (b_h + eps));
    float v = 4.0f / (3.14159265358979323846f * 3.14159265358979323846f) * 
              arctan_diff * arctan_diff;
    
    float alpha = v / (1.0f - iou_val + v + eps);
    
    if (c_diag_sq <= 0.0f) {
        return iou_val - alpha * v;
    }
    
    return iou_val - center_dist_sq / c_diag_sq - alpha * v;
}

// IoU类型枚举
enum class iou_type {
    IOU,
    GIOU,
    DIOU,
    CIOU
};

// 统一IoU计算接口（默认标准IoU，与Ultralytics推理对齐；CIoU仅用于训练loss）
inline float compute_iou(const bbox_xyxy& a, const bbox_xyxy& b,
                         iou_type type = iou_type::IOU) {
    switch (type) {
        case iou_type::IOU:  return iou(a, b);
        case iou_type::GIOU: return giou(a, b);
        case iou_type::DIOU: return diou(a, b);
        case iou_type::CIOU: return ciou(a, b);
        default: return iou(a, b);
    }
}

// 边界框解码（YOLOv8格式）
// DFL 输出语义：anchor 到四条边的距离（ltbr），转为中心坐标+宽高
inline bbox_xywh decode_bbox_yolov8(
    float left, float top, float right, float bottom,
    float anchor_x, float anchor_y, int stride
) {
    bbox_xywh box;
    box.x = anchor_x + (right - left) * 0.5f * stride;
    box.y = anchor_y + (bottom - top) * 0.5f * stride;
    box.w = (left + right) * stride;
    box.h = (top + bottom) * stride;
    return box;
}

// DFL（Distribution Focal Loss）解码
inline float dfl_decode(const float* data, int reg_max) {
    float sum = 0.0f;
    float softmax_sum = 0.0f;
    
    // 计算softmax
    std::vector<float> probs(reg_max);
    float max_val = data[0];
    for (int i = 1; i < reg_max; ++i) {
        max_val = std::max(max_val, data[i]);
    }
    
    for (int i = 0; i < reg_max; ++i) {
        probs[i] = std::exp(data[i] - max_val);
        softmax_sum += probs[i];
    }
    
    // 计算期望值
    for (int i = 0; i < reg_max; ++i) {
        probs[i] /= softmax_sum;
        sum += probs[i] * i;
    }
    
    return sum;
}

// 边界框裁剪到图像范围
inline void clip_bbox(bbox_xyxy& box, int img_w, int img_h) {
    box.x1 = std::max(0.0f, std::min(box.x1, static_cast<float>(img_w)));
    box.y1 = std::max(0.0f, std::min(box.y1, static_cast<float>(img_h)));
    box.x2 = std::max(0.0f, std::min(box.x2, static_cast<float>(img_w)));
    box.y2 = std::max(0.0f, std::min(box.y2, static_cast<float>(img_h)));
}

// 边界框缩放
inline void scale_bbox(bbox_xyxy& box, float scale) {
    box.x1 *= scale;
    box.y1 *= scale;
    box.x2 *= scale;
    box.y2 *= scale;
}

// 边界框偏移
inline void offset_bbox(bbox_xyxy& box, float offset_x, float offset_y) {
    box.x1 += offset_x;
    box.y1 += offset_y;
    box.x2 += offset_x;
    box.y2 += offset_y;
}

} // namespace core
} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI
