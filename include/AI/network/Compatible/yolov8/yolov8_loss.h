// yolov8_loss.h - YOLOv8 检测损失函数
//
// 功能：
// - IoU 损失（边界框回归）
// - 分类损失（交叉熵）
// - 总损失计算
// - 使用 mylib::result<T, E> 标准返回值

#pragma once

#include <vector>
#include <cmath>
#include <algorithm>
#include <string>
#include "../../core/error.h"

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {

class yolov8_loss {
public:
    // IoU 损失计算
    // pred_boxes: [N, 4] 预测框 (cx, cy, w, h)
    // gt_boxes: [N, 4] 真实框 (cx, cy, w, h)
    static AI::network::result<float> compute_iou_loss(
        const std::vector<float>& pred_boxes,
        const std::vector<float>& gt_boxes
    ) {
        if (pred_boxes.size() != gt_boxes.size() || pred_boxes.size() % 4 != 0) {
            return AI::network::result<float>::failure(
                network_error::invalid_argument);
        }
        
        int n = static_cast<int>(pred_boxes.size() / 4);
        float total_loss = 0.0f;
        
        for (int i = 0; i < n; ++i) {
            float px = pred_boxes[i * 4 + 0];
            float py = pred_boxes[i * 4 + 1];
            float pw = pred_boxes[i * 4 + 2];
            float ph = pred_boxes[i * 4 + 3];
            
            float gx = gt_boxes[i * 4 + 0];
            float gy = gt_boxes[i * 4 + 1];
            float gw = gt_boxes[i * 4 + 2];
            float gh = gt_boxes[i * 4 + 3];
            
            // 计算 IoU
            float x1 = std::max(px - pw / 2.0f, gx - gw / 2.0f);
            float y1 = std::max(py - ph / 2.0f, gy - gh / 2.0f);
            float x2 = std::min(px + pw / 2.0f, gx + gw / 2.0f);
            float y2 = std::min(py + ph / 2.0f, gy + gh / 2.0f);
            
            float inter = std::max(0.0f, x2 - x1) * std::max(0.0f, y2 - y1);
            float area_p = pw * ph;
            float area_g = gw * gh;
            float union_area = area_p + area_g - inter;
            
            float iou = (union_area > 1e-6f) ? inter / union_area : 0.0f;
            
            // IoU 损失 = 1 - IoU
            total_loss += (1.0f - iou);
        }
        
        return AI::network::result<float>::success(total_loss / n);
    }
    
    // 分类损失（交叉熵）
    static AI::network::result<float> compute_cls_loss(
        const std::vector<float>& pred_cls,
        const std::vector<float>& gt_cls,
        int num_classes
    ) {
        if (pred_cls.size() != gt_cls.size() || pred_cls.size() % num_classes != 0) {
            return AI::network::result<float>::failure(
                network_error::invalid_argument);
        }
        
        int n = static_cast<int>(pred_cls.size() / num_classes);
        float total_loss = 0.0f;
        const float eps = 1e-7f;
        
        for (int i = 0; i < n; ++i) {
            for (int c = 0; c < num_classes; ++c) {
                float p = std::clamp(pred_cls[i * num_classes + c], eps, 1.0f - eps);
                float g = gt_cls[i * num_classes + c];
                total_loss -= g * std::log(p);
            }
        }
        
        return AI::network::result<float>::success(total_loss / n);
    }
    
    // 总损失计算
    static AI::network::result<float> compute(
        const std::vector<std::vector<float>>& predictions,
        const std::vector<std::vector<float>>& targets,
        int num_classes
    ) {
        if (predictions.empty() || targets.empty()) {
            return AI::network::result<float>::failure(
                network_error::invalid_argument);
        }
        
        if (predictions.size() != targets.size()) {
            return AI::network::result<float>::failure(
                network_error::dimension_mismatch);
        }
        
        int batch_size = static_cast<int>(predictions.size());
        float total_loss = 0.0f;
        
        for (int b = 0; b < batch_size; ++b) {
            if (predictions[b].size() != targets[b].size()) {
                return AI::network::result<float>::failure(
                    network_error::dimension_mismatch);
            }
            
            int sample_size = static_cast<int>(predictions[b].size());
            int num_features = 4 + num_classes;
            
            if (sample_size % num_features != 0) {
                return AI::network::result<float>::failure(
                    network_error::invalid_argument);
            }
            
            int num_anchors = sample_size / num_features;
            
            // 提取边界框
            std::vector<float> pred_boxes(num_anchors * 4);
            std::vector<float> gt_boxes(num_anchors * 4);
            std::vector<float> pred_cls(num_anchors * num_classes);
            std::vector<float> gt_cls(num_anchors * num_classes);
            
            for (int a = 0; a < num_anchors; ++a) {
                for (int j = 0; j < 4; ++j) {
                    pred_boxes[a * 4 + j] = predictions[b][a * num_features + j];
                    gt_boxes[a * 4 + j] = targets[b][a * num_features + j];
                }
                for (int c = 0; c < num_classes; ++c) {
                    pred_cls[a * num_classes + c] = predictions[b][a * num_features + 4 + c];
                    gt_cls[a * num_classes + c] = targets[b][a * num_features + 4 + c];
                }
            }
            
            auto iou_result = compute_iou_loss(pred_boxes, gt_boxes);
            if (!iou_result.ok()) {
                return AI::network::result<float>::failure(iou_result.error());
            }
            
            auto cls_result = compute_cls_loss(pred_cls, gt_cls, num_classes);
            if (!cls_result.ok()) {
                return AI::network::result<float>::failure(cls_result.error());
            }
            
            total_loss += iou_result.value() + cls_result.value();
        }
        
        return AI::network::result<float>::success(total_loss / batch_size);
    }
};

} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI
