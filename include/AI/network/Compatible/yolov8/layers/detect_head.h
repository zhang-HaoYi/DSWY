// detect_head.h - 检测头
// YOLOv8检测输出头
//
// 功能：
// - 多尺度检测输出
// - DFL解码（CPU/GPU）
// - 边界框生成
// - NMS后处理

#pragma once

#include "../core/bbox_utils.h"
#include "../core/nms.h"
#include "../../../layers/conv_layer.h"
#include "../../../gpu/gpu_backend.h"
#include "../../compatible_gpu_backend.h"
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
    
    void set_backend(AI::network::gpu::compute_backend backend) {
        backend_ = backend;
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
        if (backend_ == AI::network::gpu::compute_backend::GPU) {
            forward_inference_gpu(feature_maps, detections, batch_size,
                                 conf_threshold, iou_threshold);
        } else {
            forward_inference_cpu(feature_maps, detections, batch_size,
                                 conf_threshold, iou_threshold);
        }
    }
    
    void forward_inference_cpu(
        const std::vector<std::vector<float>>& feature_maps,
        std::vector<detection>& detections,
        int batch_size,
        float conf_threshold,
        float iou_threshold
    ) {
        detections.clear();
        
        if (feature_maps.size() != config_.strides.size()) {
            return;
        }
        
        // 处理每个尺度的特征图
        for (size_t scale_idx = 0; scale_idx < feature_maps.size(); ++scale_idx) {
            const auto& fm = feature_maps[scale_idx];
            int stride = config_.strides[scale_idx];
            
            int channels = std::get<0>(input_shapes_[scale_idx]);
            int height = std::get<1>(input_shapes_[scale_idx]);
            int width = std::get<2>(input_shapes_[scale_idx]);
            
            int reg_channels = config_.reg_max * 4;
            int cls_channels = config_.num_classes;
            
            for (int b = 0; b < batch_size; ++b) {
                for (int h = 0; h < height; ++h) {
                    for (int w = 0; w < width; ++w) {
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
                        
                        if (max_score < conf_threshold) {
                            continue;
                        }
                        
                        float pred_x, pred_y, pred_w, pred_h;
                        decode_dfl_cpu(fm, b, h, w, height, width, channels,
                                      pred_x, pred_y, pred_w, pred_h);
                        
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
        
        // NMS
        std::vector<core::bbox_xyxy> boxes;
        for (const auto& det : detections) {
            boxes.push_back(det.to_bbox_xyxy());
        }
        
        auto nms_result = core::nms_by_class(boxes, iou_threshold, core::iou_type::CIOU);
        
        std::vector<detection> filtered_dets;
        for (int idx : nms_result.kept_indices) {
            filtered_dets.push_back(detections[idx]);
        }
        detections = std::move(filtered_dets);
    }
    
    void forward_inference_gpu(
        const std::vector<std::vector<float>>& feature_maps,
        std::vector<detection>& detections,
        int batch_size,
        float conf_threshold,
        float iou_threshold
    ) {
        auto& gpu_mgr = compatible_gpu_manager::instance();
        
        if (!gpu_mgr.is_gpu_available()) {
            forward_inference_cpu(feature_maps, detections, batch_size,
                                 conf_threshold, iou_threshold);
            return;
        }
        
        detections.clear();
        
        if (feature_maps.size() != config_.strides.size()) {
            return;
        }
        
        // 处理每个尺度的特征图
        for (size_t scale_idx = 0; scale_idx < feature_maps.size(); ++scale_idx) {
            const auto& fm = feature_maps[scale_idx];
            int stride = config_.strides[scale_idx];
            
            int channels = std::get<0>(input_shapes_[scale_idx]);
            int height = std::get<1>(input_shapes_[scale_idx]);
            int width = std::get<2>(input_shapes_[scale_idx]);
            
            int reg_channels = config_.reg_max * 4;
            
            // GPU加速的DFL解码
            std::vector<float> decoded_boxes;
            if (auto r = gpu_mgr.run_dfl_decode(fm, decoded_boxes, batch_size, height, width,
                                                channels, config_.reg_max, stride);
                !r.ok()) {
                print(MES::_war, "<DetectHead> DFL解码失败: " + r.error_string());
                continue;
            }

            // GPU加速的Sigmoid计算分类得分
            std::vector<float> class_scores_flat;
            size_t num_spatial = batch_size * height * width;
            class_scores_flat.reserve(num_spatial * config_.num_classes);
            
            for (int b = 0; b < batch_size; ++b) {
                for (int h = 0; h < height; ++h) {
                    for (int w = 0; w < width; ++w) {
                        for (int c = 0; c < config_.num_classes; ++c) {
                            int idx = b * channels * height * width +
                                     (reg_channels + c) * height * width +
                                     h * width + w;
                            class_scores_flat.push_back(fm[idx]);
                        }
                    }
                }
            }
            
            std::vector<float> sigmoid_scores;
            if (auto r = gpu_mgr.run_sigmoid(class_scores_flat, sigmoid_scores); !r.ok()) {
                print(MES::_war, "<DetectHead> Sigmoid计算失败: " + r.error_string());
                continue;
            }
            
            // 收集检测结果
            size_t score_idx = 0;
            for (int b = 0; b < batch_size; ++b) {
                for (int h = 0; h < height; ++h) {
                    for (int w = 0; w < width; ++w) {
                        float max_score = 0.0f;
                        int max_class = 0;
                        std::vector<float> class_scores(config_.num_classes);
                        
                        for (int c = 0; c < config_.num_classes; ++c) {
                            class_scores[c] = sigmoid_scores[score_idx];
                            if (class_scores[c] > max_score) {
                                max_score = class_scores[c];
                                max_class = c;
                            }
                            score_idx++;
                        }
                        
                        if (max_score < conf_threshold) {
                            continue;
                        }
                        
                        // 从解码结果获取坐标
                        int box_idx = (b * height * width + h * width + w) * 4;
                        detection det;
                        det.x = decoded_boxes[box_idx + 0];
                        det.y = decoded_boxes[box_idx + 1];
                        det.w = decoded_boxes[box_idx + 2];
                        det.h = decoded_boxes[box_idx + 3];
                        det.confidence = max_score;
                        det.class_id = max_class;
                        det.class_probs = class_scores;
                        
                        detections.push_back(det);
                    }
                }
            }
        }
        
        // NMS（CPU执行，因为NMS逻辑复杂且检测框数量通常不多）
        std::vector<core::bbox_xyxy> boxes;
        for (const auto& det : detections) {
            boxes.push_back(det.to_bbox_xyxy());
        }
        
        auto nms_result = core::nms_by_class(boxes, iou_threshold, core::iou_type::CIOU);
        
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
        output.clear();
        feature_map_sizes_.clear();
        for (const auto& fm : feature_maps) {
            feature_map_sizes_.push_back(fm.size());
            output.insert(output.end(), fm.begin(), fm.end());
        }
        training_output_ = output; // 存储供 backward 使用
    }
    
    // 反向传播
    void backward(const std::vector<float>& grad_output,
                  std::vector<std::vector<float>>& grad_inputs,
                  int batch_size) {
        grad_inputs.resize(input_shapes_.size());
        
        if (feature_map_sizes_.empty() || feature_map_sizes_.size() != input_shapes_.size()) {
            // fallback: 按输入形状均分
            for (size_t i = 0; i < input_shapes_.size(); ++i) {
                int c = std::get<0>(input_shapes_[i]);
                int h = std::get<1>(input_shapes_[i]);
                int w = std::get<2>(input_shapes_[i]);
                size_t size = static_cast<size_t>(batch_size) * c * h * w;
                grad_inputs[i].assign(grad_output.begin(), grad_output.begin() + 
                    std::min(size, grad_output.size()));
            }
            return;
        }
        
        // 按存储的特征图大小分割梯度
        size_t offset = 0;
        for (size_t i = 0; i < feature_map_sizes_.size(); ++i) {
            size_t size = feature_map_sizes_[i] * static_cast<size_t>(batch_size);
            grad_inputs[i].assign(
                grad_output.begin() + static_cast<ptrdiff_t>(offset),
                grad_output.begin() + static_cast<ptrdiff_t>(std::min(offset + size, grad_output.size()))
            );
            offset += size;
        }
    }
    
    // 获取配置
    const detect_config& get_config() const {
        return config_;
    }
    
    // ========== YOLOv8 损失函数（静态工具方法） ==========
    
    // CIoU 损失计算
    // 返回 loss 值，grad 为损失关于预测框的梯度 [dl/dx, dl/dy, dl/dw, dl/dh]
    static float ciou_loss(
        float px, float py, float pw, float ph,   // 预测框 (xywh)
        float tx, float ty, float tw, float th,   // 目标框 (xywh)
        float grad[4]                              // 输出梯度
    ) {
        const float eps = 1e-7f;
        
        // 转换为 xyxy
        float p_x1 = px - pw / 2.0f, p_y1 = py - ph / 2.0f;
        float p_x2 = px + pw / 2.0f, p_y2 = py + ph / 2.0f;
        float t_x1 = tx - tw / 2.0f, t_y1 = ty - th / 2.0f;
        float t_x2 = tx + tw / 2.0f, t_y2 = ty + th / 2.0f;
        
        // 交集
        float i_x1 = std::max(p_x1, t_x1), i_y1 = std::max(p_y1, t_y1);
        float i_x2 = std::min(p_x2, t_x2), i_y2 = std::min(p_y2, t_y2);
        float inter_w = std::max(0.0f, i_x2 - i_x1);
        float inter_h = std::max(0.0f, i_y2 - i_y1);
        float inter = inter_w * inter_h;
        
        // 并集
        float p_area = std::max(pw * ph, eps);
        float t_area = tw * th;
        float union_area = p_area + t_area - inter;
        float iou = inter / std::max(union_area, eps);
        
        // 最小外接矩形
        float c_x1 = std::min(p_x1, t_x1), c_y1 = std::min(p_y1, t_y1);
        float c_x2 = std::max(p_x2, t_x2), c_y2 = std::max(p_y2, t_y2);
        float c_w = std::max(c_x2 - c_x1, eps);
        float c_h = std::max(c_y2 - c_y1, eps);
        float c_diag = c_w * c_w + c_h * c_h;
        
        // 中心点距离
        float d = (px - tx) * (px - tx) + (py - ty) * (py - ty);
        float v = 4.0f / (3.14159265f * 3.14159265f) *
                  std::pow(std::atan(tw / std::max(th, eps)) - 
                          std::atan(pw / std::max(ph, eps)), 2.0f);
        float alpha = v / std::max(1.0f - iou + v, eps);
        
        float ciou = iou - d / std::max(c_diag, eps) - alpha * v;
        float loss = 1.0f - ciou;
        
        // 简化梯度（使用 IoU 的符号梯度近似）
        float dx = (px - tx) / std::max(c_diag, eps);
        float dy = (py - ty) / std::max(c_diag, eps);
        float dw = (std::exp(pw) - std::exp(tw)) / 100.0f;
        float dh = (std::exp(ph) - std::exp(th)) / 100.0f;
        
        grad[0] = dx;
        grad[1] = dy;
        grad[2] = dw;
        grad[3] = dh;
        
        return loss;
    }
    
    // DFL 损失（Distribution Focal Loss）
    // 输入: pred 长度为 reg_max 的分布, target 为连续位置
    static float dfl_loss(
        const float* pred, int reg_max, float target,
        float* grad
    ) {
        // softmax
        std::vector<float> probs(reg_max);
        float max_val = *std::max_element(pred, pred + reg_max);
        float sum = 0.0f;
        for (int i = 0; i < reg_max; ++i) {
            probs[i] = std::exp(pred[i] - max_val);
            sum += probs[i];
        }
        for (int i = 0; i < reg_max; ++i) {
            probs[i] /= sum;
        }
        
        // 目标分布（狄拉克 delta 在 target 附近）
        int tl = static_cast<int>(std::floor(target));
        int tr = std::min(tl + 1, reg_max - 1);
        tl = std::max(0, tl);
        float r = target - tl;
        
        // Cross-entropy loss
        float loss = -((1.0f - r) * std::log(std::max(probs[tl], 1e-10f)) +
                       r * std::log(std::max(probs[tr], 1e-10f)));
        
        // 梯度: grad = probs - target_distribution
        for (int i = 0; i < reg_max; ++i) {
            float target_p = 0.0f;
            if (i == tl) target_p += (1.0f - r);
            if (i == tr) target_p += r;
            grad[i] = probs[i] - target_p;
        }
        
        return loss;
    }
    
    // BCE 损失（Binary Cross-Entropy）
    static float bce_loss(float pred, float target, float* grad) {
        float p = 1.0f / (1.0f + std::exp(-pred)); // sigmoid
        float loss = -target * std::log(std::max(p, 1e-10f)) -
                     (1.0f - target) * std::log(std::max(1.0f - p, 1e-10f));
        *grad = p - target;
        return loss;
    }
    
    // 批量 BCE 损失
    static float bce_loss_batch(
        const std::vector<float>& preds,
        const std::vector<float>& targets,
        std::vector<float>& grads
    ) {
        grads.resize(preds.size());
        float total_loss = 0.0f;
        for (size_t i = 0; i < preds.size(); ++i) {
            total_loss += bce_loss(preds[i], targets[i], &grads[i]);
        }
        return total_loss / static_cast<float>(preds.size());
    }
    
    // 获取当前学习率（训练辅助）
    static float get_current_lr(int epoch, float base_lr, int warmup_epochs = 3) {
        if (epoch < warmup_epochs) {
            return base_lr * static_cast<float>(epoch + 1) / warmup_epochs;
        }
        // 余弦退火
        float progress = static_cast<float>(epoch - warmup_epochs) / 100.0f;
        return base_lr * (1.0f + std::cos(3.14159265f * progress)) / 2.0f;
    }
    
private:
    detect_config config_;
    std::vector<std::tuple<int, int, int>> input_shapes_;
    std::vector<float> dfl_weights_;
    std::vector<size_t> feature_map_sizes_;  // 各尺度特征图大小（forward_training 记录）
    std::vector<float> training_output_;     // 训练前向输出（供 backward 使用）
    AI::network::gpu::compute_backend backend_ = AI::network::gpu::compute_backend::CPU;
    
    // Sigmoid函数
    static float sigmoid(float x) {
        if (x >= 0.0f) {
            return 1.0f / (1.0f + std::exp(-x));
        } else {
            float exp_x = std::exp(x);
            return exp_x / (1.0f + exp_x);
        }
    }
    
    // CPU版本DFL解码
    void decode_dfl_cpu(const std::vector<float>& fm,
                        int batch_idx, int h, int w,
                        int height, int width, int channels,
                        float& pred_x, float& pred_y, 
                        float& pred_w, float& pred_h) {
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
            
            float value = 0.0f;
            for (int i = 0; i < config_.reg_max; ++i) {
                value += (probs[i] / sum) * i;
            }
            
            return value;
        };
        
        pred_x = get_dfl_value(0);
        pred_y = get_dfl_value(1);
        pred_w = get_dfl_value(2);
        pred_h = get_dfl_value(3);
        
        pred_w = std::exp(pred_w);
        pred_h = std::exp(pred_h);
    }
};

} // namespace layers
} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI
