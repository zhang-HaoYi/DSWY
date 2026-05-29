// detect_head.h - 检测头
// YOLOv8检测输出头
//
// 功能：
// - 多尺度检测输出
// - DFL解码
// - 边界框生成
// - NMS后处理

#pragma once

#include "../core/bbox_utils.h"
#include "../core/nms.h"
#include "../../../layers/conv_layer.h"
#include <vector>
#include <memory>
#include <cmath>

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {
namespace layers {

// 检测结果
struct detection {
    float x, y, w, h;        // 边界框坐标（xywh格式）
    float confidence;        // 置信度
    int class_id;            // 类别ID
    std::vector<float> class_probs;  // 类别概率
    
    // 转换为xyxy格式
    core::bbox_xyxy to_bbox_xyxy() const {
        core::bbox_xyxy box;
        box.x1 = x - w / 2.0f;
        box.y1 = y - h / 2.0f;
        box.x2 = x + w / 2.0f;
        box.y2 = y + h / 2.0f;
        box.class_id = class_id;
        box.confidence = confidence;
        return box;
    }
};

// 检测头配置
struct detect_config {
    int num_classes = 80;          // 类别数
    std::vector<int> strides = {8, 16, 32};  // 步长
    int reg_max = 16;              // 回归最大值（DFL）
    bool training = false;         // 训练模式
};

class detect_head {
public:
    explicit detect_head(const detect_config& config)
        : config_(config) {
        
        // 初始化DFL权重
        dfl_weights_.resize(config_.reg_max);
        for (int i = 0; i < config_.reg_max; ++i) {
            dfl_weights_[i] = static_cast<float>(i);
        }
    }
    
    // 设置输入形状（多尺度）
    void set_input_shapes(
        const std::vector<std::tuple<int, int, int>>& shapes
    ) {
        input_shapes_ = shapes;
    }
    
    // 前向传播（推理模式）
    void forward_inference(
        const std::vector<std::vector<float>>& feature_maps,
        std::vector<detection>& detections,
        int batch_size,
        float conf_threshold = 0.25f,
        float iou_threshold = 0.45f
    ) {
        detections.clear();
        
        if (feature_maps.size() != config_.strides.size()) {
            return;
        }
        
        // 处理每个尺度的特征图
        for (size_t scale_idx = 0; scale_idx < feature_maps.size(); ++scale_idx) {
            const auto& fm = feature_maps[scale_idx];
            int stride = config_.strides[scale_idx];
            
            // 获取特征图尺寸
            int channels = std::get<0>(input_shapes_[scale_idx]);
            int height = std::get<1>(input_shapes_[scale_idx]);
            int width = std::get<2>(input_shapes_[scale_idx]);
            
            // 输出通道数 = reg_max * 4 + num_classes
            int reg_channels = config_.reg_max * 4;
            int cls_channels = config_.num_classes;
            
            // 解码检测框
            for (int b = 0; b < batch_size; ++b) {
                for (int h = 0; h < height; ++h) {
                    for (int w = 0; w < width; ++w) {
                        // 获取类别分数
                        std::vector<float> class_scores(config_.num_classes);
                        float max_score = 0.0f;
                        int max_class = 0;
                        
                        for (int c = 0; c < config_.num_classes; ++c) {
                            int idx = b * channels * height * width +
                                     (reg_channels + c) * height * width +
                                     h * width + w;
                            class_scores[c] = sigmoid(fm[idx]);
                            if (class_scores[c] > max_score) {
                                max_score = class_scores[c];
                                max_class = c;
                            }
                        }
                        
                        // 置信度过滤
                        if (max_score < conf_threshold) {
                            continue;
                        }
                        
                        // DFL解码边界框
                        float pred_x, pred_y, pred_w, pred_h;
                        decode_dfl(fm, b, h, w, height, width, channels,
                                  pred_x, pred_y, pred_w, pred_h);
                        
                        // 转换为绝对坐标
                        detection det;
                        det.x = (pred_x + w) * stride;
                        det.y = (pred_y + h) * stride;
                        det.w = pred_w * stride;
                        det.h = pred_h * stride;
                        det.confidence = max_score;
                        det.class_id = max_class;
                        det.class_probs = class_scores;
                        
                        detections.push_back(det);
                    }
                }
            }
        }
        
        // 应用NMS
        std::vector<core::bbox_xyxy> boxes;
        for (const auto& det : detections) {
            boxes.push_back(det.to_bbox_xyxy());
        }
        
        auto nms_result = core::nms_by_class(boxes, iou_threshold, core::iou_type::CIOU);
        
        // 更新检测结果
        std::vector<detection> filtered_dets;
        for (int idx : nms_result.kept_indices) {
            filtered_dets.push_back(detections[idx]);
        }
        detections = std::move(filtered_dets);
    }
    
    // 前向传播（训练模式）
    void forward_training(
        const std::vector<std::vector<float>>& feature_maps,
        std::vector<float>& output,
        int batch_size
    ) {
        // 训练模式下直接输出原始预测
        output.clear();
        for (const auto& fm : feature_maps) {
            output.insert(output.end(), fm.begin(), fm.end());
        }
    }
    
    // 反向传播
    void backward(const std::vector<float>& grad_output,
                  std::vector<std::vector<float>>& grad_inputs,
                  int batch_size) {
        // 简化实现
        grad_inputs.resize(input_shapes_.size());
    }
    
    // 获取配置
    const detect_config& get_config() const {
        return config_;
    }
    
private:
    detect_config config_;
    std::vector<std::tuple<int, int, int>> input_shapes_;
    std::vector<float> dfl_weights_;
    
    // Sigmoid函数
    static float sigmoid(float x) {
        if (x >= 0.0f) {
            return 1.0f / (1.0f + std::exp(-x));
        } else {
            float exp_x = std::exp(x);
            return exp_x / (1.0f + exp_x);
        }
    }
    
    // DFL解码
    void decode_dfl(const std::vector<float>& fm,
                   int batch_idx, int h, int w,
                   int height, int width, int channels,
                   float& pred_x, float& pred_y, 
                   float& pred_w, float& pred_h) {
        // 每个边界框有4个值，每个值由reg_max个分布表示
        auto get_dfl_value = [&](int reg_idx) {
            std::vector<float> probs(config_.reg_max);
            float sum = 0.0f;
            
            for (int i = 0; i < config_.reg_max; ++i) {
                int idx = batch_idx * channels * height * width +
                         (reg_idx * config_.reg_max + i) * height * width +
                         h * width + w;
                probs[i] = std::exp(fm[idx]);
                sum += probs[i];
            }
            
            // 计算期望值
            float value = 0.0f;
            for (int i = 0; i < config_.reg_max; ++i) {
                value += (probs[i] / sum) * i;
            }
            
            return value;
        };
        
        // 解码4个边界框值
        pred_x = get_dfl_value(0);
        pred_y = get_dfl_value(1);
        pred_w = get_dfl_value(2);
        pred_h = get_dfl_value(3);
        
        // 转换为实际宽高（exp变换）
        pred_w = std::exp(pred_w);
        pred_h = std::exp(pred_h);
    }
};

} // namespace layers
} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI
