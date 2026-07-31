// nms.h - 非极大值抑制
// YOLOv8后处理核心算法
//
// 功能：
// - 标准NMS
// - Soft-NMS
// - 批量NMS处理

#pragma once

#include "bbox_utils.h"
#include <vector>
#include <algorithm>
#include <functional>
#include <map>

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {
namespace core {

// NMS结果
struct nms_result {
    std::vector<bbox_xyxy> kept_boxes;
    std::vector<int> kept_indices;
    std::vector<int> suppressed_indices;
};

// 标准NMS（非极大值抑制）
// 默认使用标准IoU，与Ultralytics官方对齐（CIoU仅用于训练loss）
inline nms_result nms(
    const std::vector<bbox_xyxy>& boxes,
    float iou_threshold,
    iou_type iou_method = iou_type::IOU
) {
    nms_result result;
    
    if (boxes.empty()) {
        return result;
    }
    
    // 按置信度排序
    std::vector<int> indices(boxes.size());
    for (size_t i = 0; i < boxes.size(); ++i) {
        indices[i] = static_cast<int>(i);
    }
    
    std::sort(indices.begin(), indices.end(),
        [&boxes](int a, int b) {
            return boxes[a].confidence > boxes[b].confidence;
        });
    
    std::vector<bool> suppressed(boxes.size(), false);
    
    for (size_t i = 0; i < indices.size(); ++i) {
        int idx = indices[i];
        if (suppressed[idx]) continue;
        
        result.kept_boxes.push_back(boxes[idx]);
        result.kept_indices.push_back(idx);
        
        // 抑制与当前框IoU超过阈值的框
        for (size_t j = i + 1; j < indices.size(); ++j) {
            int other_idx = indices[j];
            if (suppressed[other_idx]) continue;
            
            float iou_val = compute_iou(boxes[idx], boxes[other_idx], iou_method);
            if (std::isnan(iou_val)) iou_val = 0.0f;
            if (iou_val > iou_threshold) {
                suppressed[other_idx] = true;
                result.suppressed_indices.push_back(other_idx);
            }
        }
    }

    return result;
}

// 按类别NMS（多类别检测）
// 默认使用标准IoU，与Ultralytics官方对齐
inline nms_result nms_by_class(
    const std::vector<bbox_xyxy>& boxes,
    float iou_threshold,
    iou_type iou_method = iou_type::IOU
) {
    nms_result result;
    
    if (boxes.empty()) {
        return result;
    }
    
    // 按类别分组
    std::map<int, std::vector<int>> class_indices;
    for (size_t i = 0; i < boxes.size(); ++i) {
        class_indices[boxes[i].class_id].push_back(static_cast<int>(i));
    }
    
    // 对每个类别分别执行NMS
    for (auto& [class_id, indices] : class_indices) {
        // 按置信度排序
        std::sort(indices.begin(), indices.end(),
            [&boxes](int a, int b) {
                return boxes[a].confidence > boxes[b].confidence;
            });
        
        std::vector<bool> suppressed(boxes.size(), false);
        
        for (size_t i = 0; i < indices.size(); ++i) {
            int idx = indices[i];
            if (suppressed[idx]) continue;
            
            result.kept_boxes.push_back(boxes[idx]);
            result.kept_indices.push_back(idx);
            
            for (size_t j = i + 1; j < indices.size(); ++j) {
                int other_idx = indices[j];
                if (suppressed[other_idx]) continue;
                
                float iou_val = compute_iou(boxes[idx], boxes[other_idx], iou_method);
                if (std::isnan(iou_val)) iou_val = 0.0f;
                if (iou_val > iou_threshold) {
                    suppressed[other_idx] = true;
                    result.suppressed_indices.push_back(other_idx);
                }
            }
        }
    }
    
    return result;
}

// Soft-NMS（软NMS，不直接删除框）
inline nms_result soft_nms(
    std::vector<bbox_xyxy>& boxes,
    float iou_threshold,
    float score_threshold = 0.001f,
    float sigma = 0.5f
) {
    nms_result result;
    
    if (boxes.empty()) {
        return result;
    }
    
    std::vector<int> indices(boxes.size());
    for (size_t i = 0; i < boxes.size(); ++i) {
        indices[i] = static_cast<int>(i);
    }
    
    for (size_t i = 0; i < boxes.size(); ++i) {
        // 找当前最大置信度的框
        int max_idx = static_cast<int>(i);
        for (size_t j = i + 1; j < boxes.size(); ++j) {
            if (boxes[indices[j]].confidence > boxes[indices[max_idx]].confidence) {
                max_idx = static_cast<int>(j);
            }
        }
        
        std::swap(indices[i], indices[max_idx]);
        
        int idx = indices[i];
        if (boxes[idx].confidence < score_threshold) {
            result.suppressed_indices.push_back(idx);
            continue;
        }
        
        result.kept_boxes.push_back(boxes[idx]);
        result.kept_indices.push_back(idx);
        
        // Soft-NMS：降低重叠框的置信度
        for (size_t j = i + 1; j < boxes.size(); ++j) {
            int other_idx = indices[j];
            float iou_val = iou(boxes[idx], boxes[other_idx]);
            
            if (iou_val > iou_threshold) {
                // 高斯衰减
                boxes[other_idx].confidence *= 
                    std::exp(-iou_val * iou_val / sigma);
            }
        }
    }
    
    return result;
}

// 批量NMS（处理多个图像的检测结果）
inline std::vector<nms_result> batch_nms(
    const std::vector<std::vector<bbox_xyxy>>& batch_boxes,
    float iou_threshold,
    iou_type iou_method = iou_type::IOU
) {
    std::vector<nms_result> results;
    results.reserve(batch_boxes.size());
    
    for (const auto& boxes : batch_boxes) {
        results.push_back(nms_by_class(boxes, iou_threshold, iou_method));
    }
    
    return results;
}

// 合并重叠框（用于实例分割等场景）
inline bbox_xyxy merge_boxes(
    const std::vector<bbox_xyxy>& boxes,
    const std::vector<int>& indices
) {
    if (indices.empty()) {
        return bbox_xyxy{};
    }
    
    bbox_xyxy merged = boxes[indices[0]];
    
    for (size_t i = 1; i < indices.size(); ++i) {
        const auto& box = boxes[indices[i]];
        merged.x1 = std::min(merged.x1, box.x1);
        merged.y1 = std::min(merged.y1, box.y1);
        merged.x2 = std::max(merged.x2, box.x2);
        merged.y2 = std::max(merged.y2, box.y2);
        merged.confidence = std::max(merged.confidence, box.confidence);
    }
    
    return merged;
}

// 过滤小框
inline std::vector<bbox_xyxy> filter_small_boxes(
    const std::vector<bbox_xyxy>& boxes,
    float min_width,
    float min_height
) {
    std::vector<bbox_xyxy> filtered;
    
    for (const auto& box : boxes) {
        if (box.width() >= min_width && box.height() >= min_height) {
            filtered.push_back(box);
        }
    }
    
    return filtered;
}

// 过滤低置信度框
inline std::vector<bbox_xyxy> filter_low_confidence(
    const std::vector<bbox_xyxy>& boxes,
    float confidence_threshold
) {
    std::vector<bbox_xyxy> filtered;
    
    for (const auto& box : boxes) {
        if (box.confidence >= confidence_threshold) {
            filtered.push_back(box);
        }
    }
    
    return filtered;
}

// 完整的后处理流程
// 默认使用标准IoU，与Ultralytics官方对齐
inline std::vector<bbox_xyxy> post_process(
    std::vector<bbox_xyxy> boxes,
    float confidence_threshold,
    float iou_threshold,
    float min_width = 0.0f,
    float min_height = 0.0f,
    iou_type iou_method = iou_type::IOU
) {
    // 1. 过滤低置信度
    boxes = filter_low_confidence(boxes, confidence_threshold);
    
    // 2. 过滤小框
    if (min_width > 0.0f || min_height > 0.0f) {
        boxes = filter_small_boxes(boxes, min_width, min_height);
    }
    
    // 3. NMS
    auto result = nms_by_class(boxes, iou_threshold, iou_method);
    
    return result.kept_boxes;
}

} // namespace core
} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI
