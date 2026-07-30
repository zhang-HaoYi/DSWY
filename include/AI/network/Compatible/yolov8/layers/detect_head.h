// detect_head.h - 检测头
// YOLOv8检测输出头
//
// 功能：
// - 多尺度检测输出
// - DFL解码（CPU/GPU）
// - 边界框生成
// - NMS后处理

#pragma once

#include "../debug_config.h"
#include "../core/bbox_utils.h"
#include "../core/nms.h"
#include "../loss_config.h"
#include "../target_assigner.h"
#include <random>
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

// 引入 task_aligned_assigner 到当前命名空间
using ::AI::network::compatible::yolov8::task_aligned_assigner;
using ::AI::network::compatible::yolov8::assign_result;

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
    
    // batch分片前向（训练模式）：只处理batch [b0, b1)，拼接对应范围的特征图
    // 线程安全：不同[b0,b1)写不相交内存区间
    void forward_batch_slice(
        const std::vector<std::vector<float>>& feature_maps,
        std::vector<float>& output,
        int batch_size, int b0, int b1
    ) {
        assert(b0 >= 0 && b1 <= batch_size && b0 < b1 &&
               "detect forward_batch_slice: 无效的batch范围");

        output.clear();
        for (const auto& fm : feature_maps) {
            int total_elements = static_cast<int>(fm.size());
            int elements_per_batch = total_elements / batch_size;
            const float* src = fm.data() + static_cast<size_t>(b0) * elements_per_batch;
            int slice_size = (b1 - b0) * elements_per_batch;
            output.insert(output.end(), src, src + slice_size);
        }
    }

    // anchor分片decode（推理模式）：解码anchor [a0, a1)范围内的DFL + 分类得分
    // total_anchors_per_batch: 单batch的总anchor数 = sum(H_i * W_i)
    // 输出: [anchor_count * (4 + num_classes)]，每个anchor输出 [x1,y1,x2,y2,cls0,cls1,...]
    void forward_decode_slice(
        const std::vector<std::vector<float>>& feature_maps,
        std::vector<float>& decoded_output,
        int batch_size, int a0, int a1
    ) {
        if (input_shapes_.empty() || feature_maps.size() != config_.strides.size()) return;

        int num_classes = config_.num_classes;
        int reg_max = config_.reg_max;
        int values_per_anchor = 4 + num_classes;

        // 计算每个尺度的anchor数和累积偏移
        std::vector<int> scale_anchors;   // 每个尺度的anchor数
        std::vector<int> scale_cumul;     // 累积anchor数
        int total_per_batch = 0;
        for (size_t s = 0; s < input_shapes_.size(); ++s) {
            int h = std::get<1>(input_shapes_[s]);
            int w = std::get<2>(input_shapes_[s]);
            scale_anchors.push_back(h * w);
            scale_cumul.push_back(total_per_batch);
            total_per_batch += h * w;
        }

        // 限制解码范围
        int total_all = total_per_batch * batch_size;
        if (a0 < 0) a0 = 0;
        if (a1 > total_all) a1 = total_all;
        if (a0 >= a1) return;

        decoded_output.resize(static_cast<size_t>(a1 - a0) * values_per_anchor);

        for (int ai = a0; ai < a1; ++ai) {
            int batch_idx = ai / total_per_batch;
            int anchor_in_batch = ai % total_per_batch;

            // 找到此anchor属于哪个尺度
            int scale_idx = 0;
            int anchor_in_scale = anchor_in_batch;
            for (size_t s = 0; s < scale_anchors.size(); ++s) {
                if (anchor_in_scale < scale_anchors[s]) {
                    scale_idx = static_cast<int>(s);
                    break;
                }
                anchor_in_scale -= scale_anchors[s];
            }

            int height = std::get<1>(input_shapes_[scale_idx]);
            int width = std::get<2>(input_shapes_[scale_idx]);
            int stride = config_.strides[scale_idx];
            int channels = std::get<0>(input_shapes_[scale_idx]);

            int h = anchor_in_scale / width;
            int w = anchor_in_scale % width;

            const float* scale_data = feature_maps[scale_idx].data() +
                                      static_cast<size_t>(batch_idx) * channels * height * width;

            // DFL解码4个边界
            float pred_vals[4] = {0.0f};
            for (int reg_idx = 0; reg_idx < 4; ++reg_idx) {
                float max_val = -1e10f;
                for (int k = 0; k < reg_max; ++k) {
                    int idx = (reg_idx * reg_max + k) * height * width + h * width + w;
                    max_val = std::max(max_val, scale_data[idx]);
                }
                float sum = 0.0f;
                float probs[16];
                for (int k = 0; k < reg_max && k < 16; ++k) {
                    int idx = (reg_idx * reg_max + k) * height * width + h * width + w;
                    probs[k] = std::exp(scale_data[idx] - max_val);
                    sum += probs[k];
                }
                float value = 0.0f;
                for (int k = 0; k < reg_max && k < 16; ++k) {
                    value += (probs[k] / sum) * static_cast<float>(k);
                }
                pred_vals[reg_idx] = value;
            }

            float anchor_x = static_cast<float>(w * stride);
            float anchor_y = static_cast<float>(h * stride);

            size_t out_idx = static_cast<size_t>(ai - a0) * values_per_anchor;
            decoded_output[out_idx + 0] = anchor_x - pred_vals[0] * stride;  // x1
            decoded_output[out_idx + 1] = anchor_y - pred_vals[1] * stride;  // y1
            decoded_output[out_idx + 2] = anchor_x + pred_vals[2] * stride;  // x2
            decoded_output[out_idx + 3] = anchor_y + pred_vals[3] * stride;  // y2

            // 分类得分（原始logits）
            int cls_base = reg_max * 4;
            for (int c = 0; c < num_classes; ++c) {
                int idx = (cls_base + c) * height * width + h * width + w;
                decoded_output[out_idx + 4 + c] = scale_data[idx];
            }
        }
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
        // 不写任何成员变量（并行 forward 多线程调用同一实例）
        output.clear();
        for (const auto& fm : feature_maps) {
            output.insert(output.end(), fm.begin(), fm.end());
        }
    }
    
    // 反向传播
    // grad_output 布局：per-sample [s0_scale0, s0_scale1, s0_scale2, s1_scale0, ...]
    // 每个 sample 的 raw output = concat(scale0, scale1, scale2)
    // 输出 grad_inputs[i] 布局：per-scale [batch/s0, batch/s1, batch/s2]
    void backward(const std::vector<float>& grad_output,
                  std::vector<std::vector<float>>& grad_inputs,
                  int batch_size) {
        grad_inputs.resize(input_shapes_.size());

        // 计算每个 sample 中每个 scale 的大小
        std::vector<size_t> scale_sizes(input_shapes_.size());
        size_t per_sample_total = 0;
        for (size_t i = 0; i < input_shapes_.size(); ++i) {
            int c = std::get<0>(input_shapes_[i]);
            int h = std::get<1>(input_shapes_[i]);
            int w = std::get<2>(input_shapes_[i]);
            scale_sizes[i] = static_cast<size_t>(c) * h * w;
            per_sample_total += scale_sizes[i];
        }

        // 分配输出缓冲区（per-scale 布局）
        for (size_t i = 0; i < input_shapes_.size(); ++i) {
            grad_inputs[i].resize(static_cast<size_t>(batch_size) * scale_sizes[i], 0.0f);
        }

        // 按 sample 遍历，将每个 sample 的 scale 切片写到对应位置
        for (int b = 0; b < batch_size; ++b) {
            size_t sample_offset = static_cast<size_t>(b) * per_sample_total;
            for (size_t si = 0; si < input_shapes_.size(); ++si) {
                size_t src_start = sample_offset;
                for (size_t k = 0; k < si; ++k) src_start += scale_sizes[k];
                size_t dst_start = static_cast<size_t>(b) * scale_sizes[si];

                if (src_start + scale_sizes[si] <= grad_output.size() &&
                    dst_start + scale_sizes[si] <= grad_inputs[si].size()) {
                    std::copy(
                        grad_output.begin() + static_cast<ptrdiff_t>(src_start),
                        grad_output.begin() + static_cast<ptrdiff_t>(src_start + scale_sizes[si]),
                        grad_inputs[si].begin() + static_cast<ptrdiff_t>(dst_start)
                    );
                }
            }
        }
    }
    
    // 获取配置
    const detect_config& get_config() const {
        return config_;
    }

    // 获取输入形状（多尺度）
    const std::vector<std::tuple<int, int, int>>& get_input_shapes() const {
        return input_shapes_;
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
        float d2 = (px - tx) * (px - tx) + (py - ty) * (py - ty);
        float v = 4.0f / (3.14159265f * 3.14159265f) *
                  std::pow(std::atan(tw / std::max(th, eps)) -
                          std::atan(pw / std::max(ph, eps)), 2.0f);
        float alpha = v / std::max(1.0f - iou + v, eps);

        float ciou = iou - d2 / std::max(c_diag, eps) - alpha * v;
        float loss = 1.0f - ciou;

        // === 简化 CIoU 梯度（DIoU 风格 + αv）===
        // loss = 1 - IoU + d²/c² + αv
        // 简化：忽略 ∂IoU/∂param（IoU 梯度复杂且易出错），只用 d²/c² + αv
        // 实践中这种近似足以驱动训练收敛

        // ---- d²/c² 对 xywh 的梯度 ----
        // d(d²/c²)/∂param = ∂d²/∂param / c²  -  d²/(c²)² * ∂c²/∂param

        // d² = (cx-tx)² + (cy-ty)², 不依赖 w, h
        float dd2_dcx = 2.0f * (px - tx);
        float dd2_dcy = 2.0f * (py - ty);

        // c² = c_w² + c_h²
        // c_w = max(px2,tx2) - min(px1,tx1)
        // 使用严格不等式：当边界恰好重合时，微小移动不改变外接矩形
        float dcw_dpx1 = (p_x1 < t_x1) ? -1.0f : 0.0f;
        float dcw_dpx2 = (p_x2 > t_x2) ? 1.0f : 0.0f;
        float dch_dpy1 = (p_y1 < t_y1) ? -1.0f : 0.0f;
        float dch_dpy2 = (p_y2 > t_y2) ? 1.0f : 0.0f;

        // ∂c²/∂px1 = 2*c_w*∂c_w/∂px1
        float dc2_dpx1 = 2.0f * c_w * dcw_dpx1;
        float dc2_dpx2 = 2.0f * c_w * dcw_dpx2;
        float dc2_dpy1 = 2.0f * c_h * dch_dpy1;
        float dc2_dpy2 = 2.0f * c_h * dch_dpy2;

        // chain rule xyxy → xywh
        float dc2_dcx = dc2_dpx1 + dc2_dpx2;
        float dc2_dcy = dc2_dpy1 + dc2_dpy2;
        float dc2_dw = (dc2_dpx2 - dc2_dpx1) * 0.5f;
        float dc2_dh = (dc2_dpy2 - dc2_dpy1) * 0.5f;

        float inv_c2 = 1.0f / std::max(c_diag, eps);
        float d2_over_c4 = d2 * inv_c2 * inv_c2;

        // d(d²/c²)/∂cx = dd2_dcx/c² - d²/c⁴ * dc²_dcx
        float dd2c2_dcx = dd2_dcx * inv_c2 - d2_over_c4 * dc2_dcx;
        float dd2c2_dcy = dd2_dcy * inv_c2 - d2_over_c4 * dc2_dcy;
        float dd2c2_dw = -d2_over_c4 * dc2_dw;   // dd2_dw = 0
        float dd2c2_dh = -d2_over_c4 * dc2_dh;   // dd2_dh = 0

        // ---- Part 3: αv 对 xywh 的梯度（已有的 dav_dw/dav_dh 正确） ----
        float atan_t = std::atan2(tw, th);
        float atan_p = std::atan2(pw, ph);
        float theta_diff = atan_p - atan_t;
        float two_div_pi2 = 2.0f / (3.14159265f * 3.14159265f);
        float div_w2h2 = 1.0f / std::max(pw * pw + ph * ph, eps);
        float dv_dw = 2.0f * two_div_pi2 * theta_diff * ph * div_w2h2;
        float dv_dh = -2.0f * two_div_pi2 * theta_diff * pw * div_w2h2;

        float one_m_iou = std::max(1.0f - iou, 0.0f);
        float alpha_denom = std::max(one_m_iou + v, eps);
        float alpha_denom2 = alpha_denom * alpha_denom;
        float dalpha_dw = dv_dw * one_m_iou / alpha_denom2;
        float dalpha_dh = dv_dh * one_m_iou / alpha_denom2;
        float dav_dw = alpha * dv_dw + v * dalpha_dw;
        float dav_dh = alpha * dv_dh + v * dalpha_dh;
        // αv 不依赖 cx, cy ⇒ dav_dcx = dav_dcy = 0

        // ---- 合成最终梯度（简化版，不含 IoU 梯度）----
        grad[0] = dd2c2_dcx;
        grad[1] = dd2c2_dcy;
        grad[2] = dd2c2_dw + dav_dw;
        grad[3] = dd2c2_dh + dav_dh;

        // CIoU 梯度 clamp：防止 d²/c⁴ 在小框时爆炸（c_diag→0 时可达 1e11）
        for (int i = 0; i < 4; ++i) {
            grad[i] = std::max(-100.0f, std::min(100.0f, grad[i]));
        }

        // NaN/Inf 守卫：防止异常值传播到整个网络
        for (int i = 0; i < 4; ++i) {
            if (!std::isfinite(grad[i])) grad[i] = 0.0f;
        }
        if (!std::isfinite(loss)) loss = 1.0f;  // 退化为最大损失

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

        // NaN/Inf 守卫
        if (!std::isfinite(loss)) loss = 2.5f;  // log(16)≈2.77 作为退化值
        for (int i = 0; i < reg_max; ++i) {
            if (!std::isfinite(grad[i])) grad[i] = 0.0f;
        }

        return loss;
    }

    // BCE 损失（Binary Cross-Entropy）
    static float bce_loss(float pred, float target, float* grad) {
        // NaN 守卫
        if (!std::isfinite(pred)) {
            *grad = 0.0f;
            return 0.0f;
        }
        float p = 1.0f / (1.0f + std::exp(-pred)); // sigmoid
        float loss = -target * std::log(std::max(p, 1e-10f)) -
                     (1.0f - target) * std::log(std::max(1.0f - p, 1e-10f));
        *grad = p - target;
        if (!std::isfinite(loss)) loss = 23.0f;  // -log(1e-10) 作为退化值
        if (!std::isfinite(*grad)) *grad = 0.0f;
        return loss;
    }

    // Focal Loss（照搬官方 YOLOv8 的 BCEFocalLoss）
    // FL(p) = -alpha * (1-p_t)^gamma * log(p_t)
    // 其中 p_t = p (target=1) 或 1-p (target=0)
    // gamma=2 时在 p=0.5 处梯度是 BCE 的 3.44 倍，帮助分类逃离 sigmoid=0.5 的局部极小
    static float focal_loss(float pred, float target, float* grad,
                            float gamma = 2.0f, float alpha = 1.0f) {
        if (!std::isfinite(pred)) {
            *grad = 0.0f;
            return 0.0f;
        }
        float p = 1.0f / (1.0f + std::exp(-pred));
        float p_safe = std::max(p, 1e-10f);
        float q_safe = std::max(1.0f - p, 1e-10f);

        // p_t: 正确类别的概率
        float pt = (target >= 0.5f) ? p_safe : q_safe;
        float pt_safe = std::max(pt, 1e-10f);

        // focal 调制因子
        float modulator = std::pow(1.0f - pt, gamma);

        // loss = -alpha * modulator * log(pt)
        float loss = -alpha * modulator * std::log(pt_safe);

        // 梯度 dloss/dx 推导（对 logit x 求导）：
        // dloss/dx = alpha * (1-p)^gamma * [gamma * p * ln(p) + p - 1]   (target=1)
        // dloss/dx = alpha * p^gamma * [1 - p - gamma * (1-p) * ln(1-p)] (target=0)
        float g;
        if (target >= 0.5f) {
            // target = 1
            float log_p = std::log(p_safe);
            g = alpha * std::pow(1.0f - p, gamma) * (gamma * p * log_p + p - 1.0f);
        } else {
            // target = 0
            float log_q = std::log(q_safe);
            g = -alpha * std::pow(p, gamma) * (1.0f - p + gamma * p * log_q);
        }

        if (!std::isfinite(loss)) loss = 23.0f;
        if (!std::isfinite(g)) g = 0.0f;
        *grad = g;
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
    static float get_current_lr(int epoch, float base_lr, int warmup_epochs = 3, int total_epochs = 200) {
        if (epoch < warmup_epochs) {
            return base_lr * static_cast<float>(epoch + 1) / warmup_epochs;
        }
        // 余弦退火
        int cosine_epochs = std::max(1, total_epochs - warmup_epochs);
        float progress = static_cast<float>(epoch - warmup_epochs) / static_cast<float>(cosine_epochs);
        progress = std::min(progress, 1.0f);
        return base_lr * (1.0f + std::cos(3.14159265f * progress)) / 2.0f;
    }

    // ========== 多任务损失计算（P0+P1+P2） ==========

    // 计算完整YOLOv8损失（包含CIoU、BCE、DFL）
    // predictions: [N, 4+num_classes] 预测输出（box+cls）
    // targets: [M, 5] 目标数据（class_id, x, y, w, h）
    // box_weight, cls_weight, dfl_weight: 损失权重
    // 返回：总损失值，grad为梯度输出
    static float compute_yolov8_loss(
        const std::vector<float>& predictions,
        const std::vector<float>& targets,
        int num_classes,
        int reg_max,
        float box_weight,
        float cls_weight,
        float dfl_weight,
        std::vector<float>& grad,
        const small_object_config& small_obj_cfg = small_object_config()
    ) {
        const float eps = 1e-7f;
        grad.assign(predictions.size(), 0.0f);

        if (predictions.empty() || targets.empty()) {
            return 0.0f;
        }

        // 解析预测输出：[N, 4+num_classes]
        int pred_num = static_cast<int>(predictions.size()) / (4 + num_classes);
        if (pred_num == 0) return 0.0f;

        // 防御性检查：限制pred_num最大值，避免内存分配失败
        const int MAX_PRED_NUM = 1000000;  // 最多100万个预测框
        if (pred_num > MAX_PRED_NUM) {
            pred_num = MAX_PRED_NUM;  // 限制预测框数量
        }

        // 解析目标：[M, 5] -> [class_id, x, y, w, h]
        int target_num = static_cast<int>(targets.size()) / 5;
        if (target_num == 0) {
            // 无目标：所有预测框为负样本，只计算分类损失
            float total_cls_loss = 0.0f;
            for (int i = 0; i < pred_num; ++i) {
                for (int c = 0; c < num_classes; ++c) {
                    int idx = i * (4 + num_classes) + 4 + c;
                    float cls_grad = 0.0f;
                    total_cls_loss += bce_loss(predictions[idx], 0.0f, &cls_grad);
                    grad[idx] = cls_grad * cls_weight;
                }
            }
            return total_cls_loss * cls_weight / pred_num;
        }

        // 防御性检查：限制目标数量
        const int MAX_TARGET_NUM = 10000;  // 最多1万个目标
        if (target_num > MAX_TARGET_NUM) {
            target_num = MAX_TARGET_NUM;
        }

        // 提取预测框和分类得分
        // 使用reserve避免多次分配
        std::vector<std::vector<float>> pred_boxes;
        pred_boxes.reserve(pred_num);
        std::vector<float> pred_scores;
        pred_scores.reserve(pred_num);

        for (int i = 0; i < pred_num; ++i) {
            std::vector<float> box(4);
            // 预测框（假设为[x1,y1,x2,y2]格式）
            box[0] = predictions[i * (4 + num_classes) + 0];
            box[1] = predictions[i * (4 + num_classes) + 1];
            box[2] = predictions[i * (4 + num_classes) + 2];
            box[3] = predictions[i * (4 + num_classes) + 3];
            pred_boxes.push_back(std::move(box));

            // 分类得分（取最大类别得分）
            float max_score = 0.0f;
            for (int c = 0; c < num_classes; ++c) {
                int idx = i * (4 + num_classes) + 4 + c;
                float score = sigmoid(predictions[idx]);
                max_score = std::max(max_score, score);
            }
            pred_scores.push_back(max_score);
        }

        // 提取目标框
        std::vector<std::vector<float>> gt_boxes;
        gt_boxes.reserve(target_num);
        std::vector<int> gt_classes;
        gt_classes.reserve(target_num);

        for (int i = 0; i < target_num; ++i) {
            std::vector<float> gt_box(4);
            gt_classes.push_back(static_cast<int>(targets[i * 5 + 0]));
            // 目标框格式：[cx, cy, w, h] -> [x1, y1, x2, y2]
            float cx = targets[i * 5 + 1];
            float cy = targets[i * 5 + 2];
            float w = targets[i * 5 + 3];
            float h = targets[i * 5 + 4];

            gt_box[0] = cx - w / 2.0f;  // x1
            gt_box[1] = cy - h / 2.0f;  // y1
            gt_box[2] = cx + w / 2.0f;  // x2
            gt_box[3] = cy + h / 2.0f;  // y2
            gt_boxes.push_back(std::move(gt_box));
        }

        // 简化版目标分配（基于IoU阈值）
        float iou_threshold = 0.5f;
        std::vector<int> assigned_gt;
        assigned_gt.reserve(pred_num);
        assigned_gt.resize(pred_num, -1);  // 使用resize替代构造函数
        std::vector<float> assigned_iou;
        assigned_iou.reserve(pred_num);
        assigned_iou.resize(pred_num, 0.0f);  // 使用resize替代构造函数

        for (int gt_idx = 0; gt_idx < target_num; ++gt_idx) {
            float max_iou = 0.0f;
            int best_pred_idx = -1;

            for (int pred_idx = 0; pred_idx < pred_num; ++pred_idx) {
                // 计算IoU
                float iou = compute_iou_simple(pred_boxes[pred_idx], gt_boxes[gt_idx]);
                if (iou > max_iou && iou >= iou_threshold) {
                    max_iou = iou;
                    best_pred_idx = pred_idx;
                }
            }

            if (best_pred_idx >= 0) {
                assigned_gt[best_pred_idx] = gt_idx;
                assigned_iou[best_pred_idx] = max_iou;
            }
        }

        // 计算各部分损失
        float total_box_loss = 0.0f;
        float total_cls_loss = 0.0f;
        float total_dfl_loss = 0.0f;
        int num_pos = 0;

        for (int i = 0; i < pred_num; ++i) {
            if (assigned_gt[i] >= 0) {
                // 正样本
                num_pos++;
                int gt_idx = assigned_gt[i];

                // 1. CIoU损失
                float box_grad[4] = {0.0f};
                float pred_cx = (pred_boxes[i][0] + pred_boxes[i][2]) / 2.0f;
                float pred_cy = (pred_boxes[i][1] + pred_boxes[i][3]) / 2.0f;
                float pred_w = pred_boxes[i][2] - pred_boxes[i][0];
                float pred_h = pred_boxes[i][3] - pred_boxes[i][1];

                float gt_cx = (gt_boxes[gt_idx][0] + gt_boxes[gt_idx][2]) / 2.0f;
                float gt_cy = (gt_boxes[gt_idx][1] + gt_boxes[gt_idx][3]) / 2.0f;
                float gt_w = gt_boxes[gt_idx][2] - gt_boxes[gt_idx][0];
                float gt_h = gt_boxes[gt_idx][3] - gt_boxes[gt_idx][1];

                // 小目标增强权重
                float weight_factor = 1.0f;
                if (small_obj_cfg.enable_enhancement) {
                    float area = gt_w * gt_h;
                    if (area < small_obj_cfg.small_threshold * small_obj_cfg.small_threshold) {
                        weight_factor = small_obj_cfg.small_weight_factor;
                    }
                }

                float ciou_loss_val = ciou_loss(pred_cx, pred_cy, pred_w, pred_h,
                                                gt_cx, gt_cy, gt_w, gt_h, box_grad);
                total_box_loss += ciou_loss_val * weight_factor;

                // 梯度：box部分
                for (int j = 0; j < 4; ++j) {
                    grad[i * (4 + num_classes) + j] = box_grad[j] * box_weight * weight_factor;
                }

                // 2. 分类损失（BCE）
                int target_class = gt_classes[gt_idx];
                for (int c = 0; c < num_classes; ++c) {
                    int idx = i * (4 + num_classes) + 4 + c;
                    float target_val = (c == target_class) ? 1.0f : 0.0f;
                    float cls_grad = 0.0f;
                    total_cls_loss += bce_loss(predictions[idx], target_val, &cls_grad);
                    grad[idx] += cls_grad * cls_weight;
                }

                // 3. DFL损失（简化：假设DFL分布在预测框的前64维）
                // 注意：实际DFL需要从特征图中提取，这里简化处理
                if (reg_max > 0) {
                    float dfl_grad = 0.0f;
                    float target_offset = assigned_iou[i];  // 简化：用IoU作为目标偏移
                    // DFL损失值（简化：使用IoU作为偏移的近似）
                    float dfl_loss_val = 0.1f;  // 简化处理，避免复杂的DFL分布计算
                    total_dfl_loss += dfl_loss_val * weight_factor;
                    // DFL梯度（简化处理）
                    grad[i * (4 + num_classes) + 0] += dfl_grad * dfl_weight * 0.1f;
                }
            } else {
                // 负样本：只计算分类损失
                for (int c = 0; c < num_classes; ++c) {
                    int idx = i * (4 + num_classes) + 4 + c;
                    float cls_grad = 0.0f;
                    total_cls_loss += bce_loss(predictions[idx], 0.0f, &cls_grad);
                    grad[idx] = cls_grad * cls_weight;
                }
            }
        }

        // 归一化
        if (num_pos > 0) {
            total_box_loss /= num_pos;
            total_dfl_loss /= num_pos;
        }
        total_cls_loss /= pred_num;

        // 加权总损失
        float total_loss = box_weight * total_box_loss +
                          cls_weight * total_cls_loss +
                          dfl_weight * total_dfl_loss;

        return total_loss;
    }

    // 批量 YOLOv8 损失计算
    static float compute_yolov8_loss_batch(
        const std::vector<std::vector<float>>& batch_predictions,
        const std::vector<std::vector<float>>& batch_targets,
        int num_classes,
        int reg_max,
        float box_weight,
        float cls_weight,
        float dfl_weight,
        std::vector<std::vector<float>>& batch_grad,
        const small_object_config& small_obj_cfg = small_object_config()
    ) {
        const int batch_size = static_cast<int>(batch_predictions.size());
        batch_grad.resize(batch_size);

        float total_loss = 0.0f;
        for (int i = 0; i < batch_size; ++i) {
            total_loss += compute_yolov8_loss(
                batch_predictions[i], batch_targets[i],
                num_classes, reg_max,
                box_weight, cls_weight, dfl_weight,
                batch_grad[i], small_obj_cfg
            );
        }

        return total_loss / batch_size;
    }

    // ========== 统一 Raw Decode + Loss（P0+P1+P2 修复） ==========
    //
    // 在新函数中，decode + loss 合并为一次遍历：
    //   forward_training() → raw feature map (3 scales flat concat)
    //   compute_yolov8_loss_with_raw() → decode → TAA → CIoU + BCE + DFL → grad on raw output
    //   不再经过 decode_training_output() + compute_yolov8_loss() 中间步骤

    // 解码单个 anchor，返回已解码的 box [x1,y1,x2,y2] + max score
    // 同时填充 softmax 分布到 dfl_probs_out（供 CIoU→DFL 链式求导使用）
    struct DecodedAnchor {
        float x1, y1, x2, y2;
        float max_score;
        float left_off, top_off, right_off, bottom_off;    // DFL 解码偏移
        float softmax_sum_probs[4];                        // softmax 分母（精度无关）
        float anchor_x, anchor_y;
        int scale_idx, h, w, stride;
    };

    static DecodedAnchor decode_single_anchor(
        const float* scale_data, int height, int width,
        int stride, int reg_max, int num_classes,
        int si, int h, int w, float anchor_x, float anchor_y
    ) {
        DecodedAnchor da;
        da.scale_idx = si; da.h = h; da.w = w; da.stride = stride;
        da.anchor_x = anchor_x; da.anchor_y = anchor_y;

        // 解码 4 个边界 DFL
        for (int reg_idx = 0; reg_idx < 4; ++reg_idx) {
            float max_val = -1e10f;
            for (int k = 0; k < reg_max; ++k) {
                int idx = (reg_idx * reg_max + k) * height * width + h * width + w;
                max_val = std::max(max_val, scale_data[idx]);
            }
            float sum = 0.0f;
            float softmax_probs[16];
            for (int k = 0; k < reg_max && k < 16; ++k) {
                int idx = (reg_idx * reg_max + k) * height * width + h * width + w;
                softmax_probs[k] = std::exp(scale_data[idx] - max_val);
                sum += softmax_probs[k];
            }
            da.softmax_sum_probs[reg_idx] = sum;
            float value = 0.0f;
            for (int k = 0; k < reg_max && k < 16; ++k) {
                float p = softmax_probs[k] / sum;
                value += p * static_cast<float>(k);
            }
            switch (reg_idx) {
                case 0: da.left_off  = value; break;
                case 1: da.top_off   = value; break;
                case 2: da.right_off = value; break;
                case 3: da.bottom_off= value; break;
            }
        }

        da.x1 = anchor_x - da.left_off  * stride;
        da.y1 = anchor_y - da.top_off   * stride;
        da.x2 = anchor_x + da.right_off * stride;
        da.y2 = anchor_y + da.bottom_off* stride;

        // 最大类得分（sigmoid 后）
        float ms = 0.0f;
        for (int c = 0; c < num_classes; ++c) {
            int idx = (reg_max * 4 + c) * height * width + h * width + w;
            float s = 1.0f / (1.0f + std::exp(-scale_data[idx]));
            ms = std::max(ms, s);
        }
        da.max_score = ms;
        return da;
    }

    // 统一 raw→box decode + 多任务损失（CIoU + BCE + 真实 DFL）
    // raw_output: forward_training() 输出的 3-scale flatten 特征图
    // input_shapes: 三尺度形状 [(C1,H1,W1), (C2,H2,W2), (C3,H3,W3)]
    // strides: 步长 [8, 16, 32]
    // targets: [M, 5] = [class_id, cx, cy, w, h]
    // grad: 输出 — 与 raw_output 同尺寸的梯度（直接喂给 detect_head::backward）
    static float compute_yolov8_loss_with_raw(
        const std::vector<float>& raw_output,
        const std::vector<std::tuple<int, int, int>>& input_shapes,
        const std::vector<int>& strides,
        int num_classes,
        int reg_max,
        const std::vector<float>& targets,
        float box_weight,
        float cls_weight,
        float dfl_weight,
        std::vector<float>& grad,
        const small_object_config& small_obj_cfg = small_object_config()
    ) {
        const float eps = 1e-7f;
        grad.assign(raw_output.size(), 0.0f);
        if (raw_output.empty() || input_shapes.empty()) return 0.0f;

        // --- 解析 targets → [x1,y1,x2,y2] 格式 ---
        int target_num = static_cast<int>(targets.size()) / 5;
        if (target_num < 0) target_num = 0;
        const int MAX_TARGET_NUM = 10000;
        if (target_num > MAX_TARGET_NUM) target_num = MAX_TARGET_NUM;

        std::vector<std::vector<float>> gt_boxes(target_num, std::vector<float>(4));
        std::vector<int> gt_classes(target_num);
        for (int i = 0; i < target_num; ++i) {
            gt_classes[i] = static_cast<int>(targets[i * 5 + 0]);
            float cx = targets[i * 5 + 1];
            float cy = targets[i * 5 + 2];
            float w  = targets[i * 5 + 3];
            float h  = targets[i * 5 + 4];
            gt_boxes[i][0] = cx - w / 2.0f;
            gt_boxes[i][1] = cy - h / 2.0f;
            gt_boxes[i][2] = cx + w / 2.0f;
            gt_boxes[i][3] = cy + h / 2.0f;
        }

        // --- 第一遍：所有 anchor decode，构建 pred_boxes + pred_scores 供 TAA ---

        // 数值安全：clamp raw logits 副本，防止 exp/sigmoid 溢出
        // 分类 logits: [-10, 10] → sigmoid(-10)≈0.000045, sigmoid(10)≈0.99995
        // DFL logits:  [-10, 10] → softmax 内 exp(-10)≈0.000045 安全
        std::vector<float> safe_output(raw_output.size());
        for (size_t i = 0; i < raw_output.size(); ++i) {
            safe_output[i] = std::max(-10.0f, std::min(10.0f, raw_output[i]));
        }

        std::vector<std::vector<float>> pred_boxes;
        pred_boxes.reserve(100000);
        std::vector<float> pred_scores;
        pred_scores.reserve(100000);
        // AnchorPos: 记录每个 anchor 在 raw_output 中的偏移（CIoU 链式求导时需回读 logit）
        struct AnchorPos {
            int scale_idx, h, w, stride;
            float left_off, top_off, right_off, bottom_off;
            float softmax_sum[4];
            float anchor_x, anchor_y;
            size_t dfl_base_offset; // raw_output 中该尺度 DFL 通道组起始偏移
            int height, width;      // 所属尺度的 H, W
        };
        std::vector<AnchorPos> anchor_pos;
        anchor_pos.reserve(100000);

        size_t offset = 0;
        for (size_t si = 0; si < input_shapes.size(); ++si) {
            int channels = std::get<0>(input_shapes[si]);
            int height   = std::get<1>(input_shapes[si]);
            int width    = std::get<2>(input_shapes[si]);
            int stride   = strides[si];
            int scale_sz = channels * height * width;
            if (offset + scale_sz > raw_output.size()) break;

            const float* sd = safe_output.data() + offset;
            for (int h = 0; h < height; ++h) {
                for (int w = 0; w < width; ++w) {
                    float ax = static_cast<float>(w * stride);
                    float ay = static_cast<float>(h * stride);
                    auto da = decode_single_anchor(sd, height, width, stride,
                                                   reg_max, num_classes,
                                                   static_cast<int>(si), h, w, ax, ay);
                    pred_boxes.push_back({da.x1, da.y1, da.x2, da.y2});
                    pred_scores.push_back(da.max_score);
                    AnchorPos ap;
                    ap.scale_idx = static_cast<int>(si); ap.h = h; ap.w = w; ap.stride = stride;
                    ap.left_off = da.left_off; ap.top_off = da.top_off;
                    ap.right_off = da.right_off; ap.bottom_off = da.bottom_off;
                    for (int r = 0; r < 4; ++r) ap.softmax_sum[r] = da.softmax_sum_probs[r];
                    ap.anchor_x = ax; ap.anchor_y = ay;
                    ap.dfl_base_offset = offset;
                    ap.height = height; ap.width = width;
                    anchor_pos.push_back(ap);
                }
            }
            offset += scale_sz;
        }
        size_t total_anchors = pred_boxes.size();
        if (total_anchors == 0) return 0.0f;

        // --- TaskAlignedAssigner 目标分配 ---
        assign_result assignment;
        if (target_num == 0) {
            assignment.assigned_gt_inds.assign(total_anchors, -1);
            assignment.assigned_gt_ious.assign(total_anchors, 0.0f);
            assignment.assigned_gt_weights.assign(total_anchors, 0.0f);
            assignment.num_pos = 0;
            assignment.num_neg = static_cast<int>(total_anchors);
        } else {
            // nc=1 时 topk 过大会导致所有 anchor 预测相同 → 梯度爆炸 → 动量重置死循环
            // 自适应 topk：nc=1 → 5, nc=20 → 10, nc>=40 → 13（标准）
            int adaptive_topk = std::min(13, std::max(3, 5 + (num_classes - 1) / 4));
            task_aligned_assigner assigner{target_assign_config(adaptive_topk,
                box_weight, cls_weight, dfl_weight)};
            assignment = assigner.assign(pred_boxes, gt_boxes, pred_scores);
        }

        // === TAL 停滞检测：索引僵死 → 注入噪声打破局部极小值 ===
        // nc<=2 时正样本极少（5个），索引天然稳定，watchdog 会误触发噪声破坏训练
        {
            static std::vector<int> prev_indices;
            static int stagnation_count = 0;
            int watchdog_threshold = std::max(50, num_classes * 3);  // nc=1→50, nc=80→240
            std::vector<int> cur_indices;
            for (size_t pi = 0; pi < total_anchors; ++pi) {
                if (assignment.assigned_gt_inds[pi] >= 0)
                    cur_indices.push_back(static_cast<int>(pi));
            }
            if (!prev_indices.empty() && cur_indices == prev_indices) {
                ++stagnation_count;
                if (stagnation_count >= watchdog_threshold) {
                    print(MES::_war, "[TAL-WATCHDOG] 停滞 {} 步 (阈值={})，注入噪声打破局部极小",
                          stagnation_count, watchdog_threshold);
                    std::mt19937 rng(42);
                    std::normal_distribution<float> noise(0.0f, 1e-4f);
                    for (size_t i = 0; i < raw_output.size(); ++i) {
                        const_cast<std::vector<float>&>(raw_output)[i] += noise(rng);
                    }
                    stagnation_count = 0;
                }
            } else {
                stagnation_count = 0;
            }
            prev_indices = std::move(cur_indices);
        }

        int num_pos = assignment.num_pos;

        // === DIAG-TAL: 打印 TAL 目标分配详情 ===
        if (debug::show_all_debug()) {
            print(MES::_inf, "[DIAG-TAL] target_num={} num_pos={}/{} gt_classes[0]={}",
                   target_num, num_pos, total_anchors,
                   target_num > 0 ? gt_classes[0] : -1);
            int printed = 0;
            for (size_t pi = 0; pi < total_anchors && printed < 3; ++pi) {
                if (assignment.assigned_gt_inds[pi] >= 0) {
                    int gt_idx = assignment.assigned_gt_inds[pi];
                    print(MES::_inf, "  pos[{}]: idx={} gt={} cls={} iou={:.3f} wgt={:.4f}",
                           printed, pi, gt_idx, gt_classes[gt_idx],
                           assignment.assigned_gt_ious[pi],
                           assignment.assigned_gt_weights[pi]);
                    printed++;
                }
            }
        }

        // --- 第二遍：损失计算 + 梯度写入 raw_output 布局 ---
        // 对齐 Ultralytics：正样本 BCE 用 .sum()，不除以 num_pos/total_anchors
        // 梯度 = 原始梯度 × weight，最后只除以 batch_size
        float pos_norm = 1.0f;

        float total_box_loss = 0.0f;
        float total_cls_loss = 0.0f;
        float total_dfl_loss = 0.0f;
        float dfl_ce_grad_sum = 0.0f, dfl_ce_grad_max = 0.0f; size_t dfl_ce_nz = 0;

        for (size_t i = 0; i < total_anchors; ++i) {
            const auto& ap = anchor_pos[i];
            const float* sd = safe_output.data() + ap.dfl_base_offset;
            int H = ap.height, W = ap.width;

            if (assignment.assigned_gt_inds[i] >= 0) {
                // ===== 正样本 =====
                int gt_idx = assignment.assigned_gt_inds[i];
                float taa_w = assignment.assigned_gt_weights[i];  // Σ=1

                // 小目标增强
                float gt_w = gt_boxes[gt_idx][2] - gt_boxes[gt_idx][0];
                float gt_h = gt_boxes[gt_idx][3] - gt_boxes[gt_idx][1];
                float wf = 1.0f;
                if (small_obj_cfg.enable_enhancement &&
                    gt_w * gt_h < small_obj_cfg.small_threshold * small_obj_cfg.small_threshold) {
                    wf = small_obj_cfg.small_weight_factor;
                }

                // --- 1) CIoU 损失 + 梯度反向传播至 DFL logits ---
                float box_grad[4] = {0.0f};
                float pred_cx = (pred_boxes[i][0] + pred_boxes[i][2]) / 2.0f;
                float pred_cy = (pred_boxes[i][1] + pred_boxes[i][3]) / 2.0f;
                float pred_w  = pred_boxes[i][2] - pred_boxes[i][0];
                float pred_h  = pred_boxes[i][3] - pred_boxes[i][1];

                float gt_cx = (gt_boxes[gt_idx][0] + gt_boxes[gt_idx][2]) / 2.0f;
                float gt_cy = (gt_boxes[gt_idx][1] + gt_boxes[gt_idx][3]) / 2.0f;

                float ciou_val = ciou_loss(pred_cx, pred_cy, pred_w, pred_h,
                                           gt_cx, gt_cy, gt_w, gt_h, box_grad);
                total_box_loss += ciou_val * wf * taa_w;

                // 链式求导：(cx,cy,w,h) → (x1,y1,x2,y2) → DFL offset → DFL logit
                float d_x1 =  box_grad[0] * 0.5f - box_grad[2];
                float d_x2 =  box_grad[0] * 0.5f + box_grad[2];
                float d_y1 =  box_grad[1] * 0.5f - box_grad[3];
                float d_y2 =  box_grad[1] * 0.5f + box_grad[3];

                float chain_grads[4] = {
                    -d_x1 * ap.stride,   // left  = (ax - x1)/s → dx1/d(left_off) = -s
                    -d_y1 * ap.stride,   // top
                     d_x2 * ap.stride,   // right
                     d_y2 * ap.stride    // bottom
                };

                // CIoU → DFL logit 链式传播
                for (int reg_idx = 0; reg_idx < 4; ++reg_idx) {
                    // 重新 softmax
                    float max_val = -1e10f;
                    for (int k = 0; k < reg_max; ++k) {
                        int idx = (reg_idx * reg_max + k) * H * W + ap.h * W + ap.w;
                        max_val = std::max(max_val, sd[idx]);
                    }
                    float sum = 0.0f;
                    float probs[16];
                    for (int k = 0; k < reg_max && k < 16; ++k) {
                        int idx = (reg_idx * reg_max + k) * H * W + ap.h * W + ap.w;
                        probs[k] = std::exp(sd[idx] - max_val);
                        sum += probs[k];
                    }
                    float decoded_val = 0.0f;
                    for (int k = 0; k < reg_max && k < 16; ++k) {
                        probs[k] /= sum;
                        decoded_val += probs[k] * static_cast<float>(k);
                    }

                    // dloss/dlogit_k = chain_grad * probs[k] * (k - decoded_val)
                    // 归一化: box_weight * wf * taa_w * pos_norm
                    float gs = chain_grads[reg_idx] * box_weight * wf * taa_w * pos_norm;
                    for (int k = 0; k < reg_max && k < 16; ++k) {
                        float dlogit = probs[k] * (static_cast<float>(k) - decoded_val);
                        int idx = (reg_idx * reg_max + k) * H * W + ap.h * W + ap.w;
                        grad[ap.dfl_base_offset + idx] += dlogit * gs;
                    }
                }

                // --- 2) DFL 损失（实际分布训练）---
                float gt_x1 = gt_boxes[gt_idx][0];
                float gt_y1 = gt_boxes[gt_idx][1];
                float gt_x2 = gt_boxes[gt_idx][2];
                float gt_y2 = gt_boxes[gt_idx][3];

                float tgt_off[4] = {
                    (ap.anchor_x - gt_x1) / ap.stride,
                    (ap.anchor_y - gt_y1) / ap.stride,
                    (gt_x2 - ap.anchor_x) / ap.stride,
                    (gt_y2 - ap.anchor_y) / ap.stride
                };

                // DIAG: DFL target 越界检查
                for (int ri = 0; ri < 4; ++ri) {
                    if (tgt_off[ri] < 0.0f || tgt_off[ri] >= static_cast<float>(reg_max)) {
                        if (debug::show_all_debug()) print(MES::_inf, "[DIAG-DFL-BOUNDS] anchor({},{}) stride={} reg_idx={} tgt={:.3f} (raw: ax={:.1f} gt={:.1f})",
                               ap.w, ap.h, ap.stride, ri, tgt_off[ri],
                               (ri == 0 || ri == 2) ? ap.anchor_x : ap.anchor_y,
                               (ri == 0) ? gt_x1 : (ri == 1) ? gt_y1 : (ri == 2) ? gt_x2 : gt_y2);
                    }
                }

                for (int reg_idx = 0; reg_idx < 4; ++reg_idx) {
                    float target = std::min(std::max(tgt_off[reg_idx], 0.0f),
                                            static_cast<float>(reg_max - 1) - 1e-7f);

                    float dfl_logits[16];
                    for (int k = 0; k < reg_max && k < 16; ++k) {
                        int idx = (reg_idx * reg_max + k) * H * W + ap.h * W + ap.w;
                        dfl_logits[k] = sd[idx];
                    }

                    float dfl_grad[16];
                    float dfl_val = dfl_loss(dfl_logits, reg_max, target, dfl_grad);
                    total_dfl_loss += dfl_val * wf * taa_w;

                    // 统计 DFL CE 梯度原始幅度（写入 grad[] 前）
                    for (int k = 0; k < reg_max && k < 16; ++k) {
                        float ag = std::abs(dfl_grad[k]);
                        dfl_ce_grad_sum += ag;
                        if (ag > dfl_ce_grad_max) dfl_ce_grad_max = ag;
                        if (ag > 0.0f) dfl_ce_nz++;
                    }

                    float dgs = dfl_weight * wf * taa_w * pos_norm;
                    for (int k = 0; k < reg_max && k < 16; ++k) {
                        int idx = (reg_idx * reg_max + k) * H * W + ap.h * W + ap.w;
                        grad[ap.dfl_base_offset + idx] += dfl_grad[k] * dgs;
                    }
                }

                // --- 3) BCE 分类损失（仅正样本：目标类 = 1，其他类 = 0）---
                // gamma=0 等价于纯 BCE，匹配官方 Ultralytics 默认行为
                int target_cls = gt_classes[gt_idx];
                int cls_base = reg_max * 4;
                for (int c = 0; c < num_classes; ++c) {
                    int fm_idx = (cls_base + c) * H * W + ap.h * W + ap.w;
                    float cls_grad = 0.0f;
                    float tval = (c == target_cls) ? 1.0f : 0.0f;
                    total_cls_loss += focal_loss(sd[fm_idx], tval, &cls_grad, 0.0f);
                    grad[ap.dfl_base_offset + fm_idx] += cls_grad * cls_weight * pos_norm;
                }

            } else {
                // 负样本：无分类梯度（YOLOv8 标准设计）
            }
        } // end for each anchor

        // 防御：clamp 任何 inf/NaN 梯度，防止传播到整个网络
        for (size_t i = 0; i < grad.size(); ++i) {
            if (!std::isfinite(grad[i])) grad[i] = 0.0f;
        }

        // --- 归一化 loss 值（对齐 Ultralytics：.sum() 不除 num_pos）---
        // 梯度和 loss 都不除 num_pos/total_anchors，最后只除 batch_size
        total_box_loss *= box_weight;
        total_dfl_loss *= dfl_weight;
        total_cls_loss *= cls_weight;

        // === 诊断：打印 loss 各分量和梯度统计 ===
        {
            float cls_grad_sum = 0.0f, cls_grad_max = 0.0f; size_t cls_nz = 0;
            size_t total_nz = 0; float total_grad_max = 0.0f;

            for (size_t idx = 0; idx < grad.size(); ++idx) {
                float g = std::abs(grad[idx]);
                if (g > 0.0f) total_nz++;
                if (g > total_grad_max) total_grad_max = g;
            }

            // cls 梯度统计
            for (size_t si = 0; si < input_shapes.size(); ++si) {
                int ch = std::get<0>(input_shapes[si]);
                int h = std::get<1>(input_shapes[si]);
                int w = std::get<2>(input_shapes[si]);
                int spatial = h * w;
                int box_dfl_ch = reg_max * 4;
                int cls_ch = ch - box_dfl_ch;
                size_t base = 0;
                for (size_t prev = 0; prev < si; ++prev) {
                    base += static_cast<size_t>(std::get<0>(input_shapes[prev])) *
                            std::get<1>(input_shapes[prev]) * std::get<2>(input_shapes[prev]);
                }
                for (int c = 0; c < cls_ch && base + (box_dfl_ch + c) * spatial < grad.size(); ++c) {
                    for (int s = 0; s < spatial; ++s) {
                        float g = std::abs(grad[base + (box_dfl_ch + c) * spatial + s]);
                        if (g > 0.0f) cls_nz++;
                        if (g > cls_grad_max) cls_grad_max = g;
                        cls_grad_sum += g;
                    }
                }
            }

            // box+DFL 梯度写入同一 reg_max*4 区域（CIoU链式 + DFL CE），无法区分
            // DFL CE 独立统计（在写入 grad[] 前累积）
            print(MES::_inf, "[Grad Debug] cls: nz={} sum={:.4f} max={:.6f} | dfl_ce: nz={} sum={:.4f} max={:.6f} | total_nz={} max={:.6f}",
                  cls_nz, cls_grad_sum, cls_grad_max,
                  dfl_ce_nz, dfl_ce_grad_sum, dfl_ce_grad_max,
                  total_nz, total_grad_max);
            print(MES::_inf, "[Loss Debug] box={:.6f} cls={:.6f} dfl={:.6f} total={:.6f} | num_pos={} total_anchors={}",
                  total_box_loss, total_cls_loss, total_dfl_loss,
                  total_box_loss + total_cls_loss + total_dfl_loss,
                  num_pos, total_anchors);
        }

        return total_box_loss + total_cls_loss + total_dfl_loss;
    }

    // 批量版本
    static float compute_yolov8_loss_batch_with_raw(
        const std::vector<std::vector<float>>& batch_raw_output,
        const std::vector<std::tuple<int, int, int>>& input_shapes,
        const std::vector<int>& strides,
        int num_classes,
        int reg_max,
        const std::vector<std::vector<float>>& batch_targets,
        float box_weight,
        float cls_weight,
        float dfl_weight,
        std::vector<std::vector<float>>& batch_grad,
        const small_object_config& small_obj_cfg = small_object_config()
    ) {
        batch_grad.resize(batch_raw_output.size());
        float total_loss = 0.0f;
        int batch_size = static_cast<int>(batch_raw_output.size());

        // 强制引用，避免复制
        for (int i = 0; i < batch_size; ++i) {
            total_loss += compute_yolov8_loss_with_raw(
                batch_raw_output[i], input_shapes, strides,
                num_classes, reg_max, batch_targets[i],
                box_weight, cls_weight, dfl_weight,
                batch_grad[i], small_obj_cfg
            );
        }
        // 对齐 Ultralytics：loss 和 grad 都只除以 batch_size
        // 不做 per-anchor 归一化（正样本 BCE 用 .sum()）
        if (batch_size > 1) {
            float inv_bs = 1.0f / static_cast<float>(batch_size);
            for (int i = 0; i < batch_size; ++i) {
                for (float& g : batch_grad[i]) g *= inv_bs;
            }
        }
        return total_loss / static_cast<float>(batch_size);
    }

    // ========== 训练模式特征图解码（修复损失计算） ==========

    // 解码训练输出：将forward_training的flatten特征图转换为检测框格式
    // raw_output: forward_training的输出（多尺度特征图flatten）
    // input_shapes: 三个尺度的特征图形状 [C, H, W]
    // strides: 三个尺度的步长 [8, 16, 32]
    // reg_max: DFL分布桶数量
    // num_classes: 类别数
    // decoded_boxes: 输出 [N, 4+num_classes] 格式的检测框
    static void decode_training_output(
        const std::vector<float>& raw_output,
        const std::vector<std::tuple<int, int, int>>& input_shapes,
        const std::vector<int>& strides,
        int reg_max,
        int num_classes,
        std::vector<float>& decoded_boxes
    ) {
        decoded_boxes.clear();

        if (input_shapes.empty() || strides.size() != input_shapes.size()) {
            return;
        }

        const int reg_channels = reg_max * 4;  // DFL分布通道数

        // 预估输出大小：三个尺度的总anchor数量 × (4 + num_classes)
        size_t total_anchors = 0;
        for (const auto& shape : input_shapes) {
            int height = std::get<1>(shape);
            int width = std::get<2>(shape);

            // 防御性检查：限制单个尺度的最大尺寸
            const int MAX_DIM = 2000;  // 单维度上限
            if (height > MAX_DIM || width > MAX_DIM || height <= 0 || width <= 0) {
                return;  // 无效尺寸，直接返回
            }

            total_anchors += static_cast<size_t>(height) * width;
        }

        // 防御性检查：总anchor数量上限
        const size_t MAX_TOTAL_ANCHORS = 1000000;  // 100万个anchor上限
        if (total_anchors > MAX_TOTAL_ANCHORS) {
            return;  // 过大，避免内存分配失败
        }

        decoded_boxes.reserve(total_anchors * (4 + num_classes));

        size_t offset = 0;

        // 临时缓冲区：复用内存避免频繁分配
        std::vector<float> dfl_probs(reg_max);
        std::vector<float> class_scores(num_classes);

        // 遍历三个尺度
        for (size_t scale_idx = 0; scale_idx < input_shapes.size(); ++scale_idx) {
            const auto& shape = input_shapes[scale_idx];
            int channels = std::get<0>(shape);
            int height = std::get<1>(shape);
            int width = std::get<2>(shape);
            int stride = strides[scale_idx];

            int scale_size = channels * height * width;

            // 确保raw_output足够长
            if (offset + scale_size > raw_output.size()) {
                break;
            }

            // 提取当前尺度的特征图指针
            const float* scale_data = raw_output.data() + offset;

            // 遍历每个空间位置
            for (int h = 0; h < height; ++h) {
                for (int w = 0; w < width; ++w) {
                    // 提取预测框坐标（DFL解码）
                    float pred_x = 0.0f, pred_y = 0.0f, pred_w = 0.0f, pred_h = 0.0f;

                    // 对每个边界（左、上、右、下）进行DFL解码
                    for (int reg_idx = 0; reg_idx < 4; ++reg_idx) {
                        float sum = 0.0f;

                        // Softmax over DFL distribution
                        for (int k = 0; k < reg_max; ++k) {
                            int idx = (reg_idx * reg_max + k) * height * width + h * width + w;
                            dfl_probs[k] = std::exp(scale_data[idx]);
                            sum += dfl_probs[k];
                        }

                        // 加权求和得到回归值
                        float value = 0.0f;
                        for (int k = 0; k < reg_max; ++k) {
                            value += (dfl_probs[k] / sum) * k;
                        }

                        // 根据边界索引赋值
                        switch (reg_idx) {
                            case 0: pred_x = value; break;  // 左边界
                            case 1: pred_y = value; break;  // 上边界
                            case 2: pred_w = value; break;  // 右边界
                            case 3: pred_h = value; break;  // 下边界
                        }
                    }

                    // 转换为绝对坐标（相对于anchor）
                    float anchor_x = w * stride;
                    float anchor_y = h * stride;
                    float box_x = anchor_x - pred_x * stride;  // x1
                    float box_y = anchor_y - pred_y * stride;  // y1
                    float box_w = anchor_x + pred_w * stride;  // x2
                    float box_h = anchor_y + pred_h * stride;  // y2

                    // 提取分类得分
                    for (int c = 0; c < num_classes; ++c) {
                        int idx = (reg_channels + c) * height * width + h * width + w;
                        class_scores[c] = scale_data[idx];  // 原始logits（损失函数内部会sigmoid）
                    }

                    // 添加到decoded_boxes：[x1, y1, x2, y2, class0, class1, ...]
                    decoded_boxes.push_back(box_x);
                    decoded_boxes.push_back(box_y);
                    decoded_boxes.push_back(box_w);
                    decoded_boxes.push_back(box_h);
                    for (int c = 0; c < num_classes; ++c) {
                        decoded_boxes.push_back(class_scores[c]);
                    }
                }
            }

            offset += scale_size;
        }
    }

private:
    // 简化IoU计算
    static float compute_iou_simple(const std::vector<float>& box1, const std::vector<float>& box2) {
        if (box1.size() != 4 || box2.size() != 4) return 0.0f;

        float x1 = std::max(box1[0], box2[0]);
        float y1 = std::max(box1[1], box2[1]);
        float x2 = std::min(box1[2], box2[2]);
        float y2 = std::min(box1[3], box2[3]);

        float inter_area = std::max(0.0f, x2 - x1) * std::max(0.0f, y2 - y1);
        float area1 = (box1[2] - box1[0]) * (box1[3] - box1[1]);
        float area2 = (box2[2] - box2[0]) * (box2[3] - box2[1]);
        float union_area = area1 + area2 - inter_area;

        if (union_area < 1e-7f) return 0.0f;
        return inter_area / union_area;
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
            // 数值稳定的 softmax：先找 max 再减去
            float max_val = -1e10f;
            for (int i = 0; i < config_.reg_max; ++i) {
                int idx = batch_idx * channels * height * width +
                         (reg_idx * config_.reg_max + i) * height * width +
                         h * width + w;
                max_val = std::max(max_val, fm[idx]);
            }

            std::vector<float> probs(config_.reg_max);
            float sum = 0.0f;
            for (int i = 0; i < config_.reg_max; ++i) {
                int idx = batch_idx * channels * height * width +
                         (reg_idx * config_.reg_max + i) * height * width +
                         h * width + w;
                probs[i] = std::exp(fm[idx] - max_val);
                sum += probs[i];
            }

            // 计算期望值 [0, reg_max-1]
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
        // DFL 输出已是分布期望值 [0, reg_max-1]，直接使用，不做 exp
    }
};

} // namespace layers
} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI
