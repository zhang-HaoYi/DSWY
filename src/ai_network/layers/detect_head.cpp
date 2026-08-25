// detect_head.cpp - 检测头实现
// 分离自 detect_head.h（header-only → 独立编译单元）
//
// 包含所有较大方法的实现：
// - forward_batch_slice, forward_decode_slice
// - forward_inference, forward_inference_cpu, forward_inference_gpu
// - forward_training, backward
// - apply_momentum_update
// - ciou_loss, decode_dfl_cpu
// - compute_yolov8_loss, compute_yolov8_loss_batch
// - compute_yolov8_loss_with_raw, compute_yolov8_loss_batch_with_raw
// - decode_training_output

#include "AI/network/Compatible/yolov8/layers/detect_head.h"

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {
namespace layers {

// ========== batch分片前向（训练模式）==========

void detect_head::forward_batch_slice(
    const std::vector<aligned_vector<float>>& feature_maps,
    aligned_vector<float>& output,
    int batch_size, int b0, int b1
) {
    if (debug::show_all_debug()) print(MES::_inf, "<DetectHead> forward_batch_slice 入口 b0={} b1={} batch_size={} conv_heads={} scales={}",
          b0, b1, batch_size, conv_heads_initialized_, feature_maps.size());
    // 空范围：直接返回（不调output.clear()，防止并行subtask竞争清空其他subtask的输出）
    if (b0 >= b1) {
        if (debug::show_all_debug()) print(MES::_inf, "<DetectHead> forward_batch_slice 空范围 b0>=b1, 直接返回");
        return;
    }
    assert(b1 <= batch_size);
    output.clear();
    // 注意：不在这里保存 feature_maps（并行调用），由 prepare_fn 调用 save_feature_maps() 保存

    if (!conv_heads_initialized_) {
        for (const auto& fm : feature_maps) {
            int elements_per_batch = static_cast<int>(fm.size()) / batch_size;
            const float* src = fm.data() + static_cast<size_t>(b0) * elements_per_batch;
            int slice_size = (b1 - b0) * elements_per_batch;
            output.insert(output.end(), src, src + slice_size);
        }
        return;
    }

    int reg_out = config_.reg_max * 4;
    int cls_out = config_.num_classes;
    int slice_bs = b1 - b0;

    for (size_t si = 0; si < feature_maps.size() && si < input_shapes_.size(); ++si) {
        const auto& fm = feature_maps[si];
        int c = std::get<0>(input_shapes_[si]);
        int h = std::get<1>(input_shapes_[si]);
        int w = std::get<2>(input_shapes_[si]);
        int spatial = h * w;
        int elements_per_batch = static_cast<int>(fm.size()) / batch_size;

        // 提取 [b0, b1) 范围的输入
        std::vector<float> slice_input(fm.data() + b0 * elements_per_batch,
                                       fm.data() + b1 * elements_per_batch);

        // cv2 回归头
        std::vector<float> reg_out_buf(slice_bs * reg_out * spatial);
        conv1x1_forward(slice_input.data(), slice_bs, c, h, w,
                       cv2_w_[si].data(), cv2_b_[si].data(), reg_out,
                       reg_out_buf.data());

        // cv3 分类头
        std::vector<float> cls_out_buf(slice_bs * cls_out * spatial);
        conv1x1_forward(slice_input.data(), slice_bs, c, h, w,
                       cv3_w_[si].data(), cv3_b_[si].data(), cls_out,
                       cls_out_buf.data());

        // 拼接输出
        for (int b = 0; b < slice_bs; ++b) {
            const float* r = reg_out_buf.data() + b * reg_out * spatial;
            const float* cl = cls_out_buf.data() + b * cls_out * spatial;
            output.insert(output.end(), r, r + reg_out * spatial);
            output.insert(output.end(), cl, cl + cls_out * spatial);
        }
    }
}

// ========== anchor分片decode（推理模式）==========

void detect_head::forward_decode_slice(
    const std::vector<aligned_vector<float>>& feature_maps,
    aligned_vector<float>& decoded_output,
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

        float anchor_x = static_cast<float>((w + 0.5f) * stride);
        float anchor_y = static_cast<float>((h + 0.5f) * stride);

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

// ========== 前向传播（推理模式）==========

void detect_head::forward_inference(
    const std::vector<aligned_vector<float>>& feature_maps,
    std::vector<detection>& detections,
    int batch_size,
    float conf_threshold,
    float iou_threshold,
    int img_w,
    int img_h
) {
    // 优先使用 config 中的值（可通过 full_training_config 配置）
    float ct = config_.conf_threshold > 0.0f ? config_.conf_threshold : conf_threshold;
    float it = config_.iou_threshold > 0.0f ? config_.iou_threshold : iou_threshold;

    if (backend_ == AI::network::gpu::compute_backend::GPU) {
        forward_inference_gpu(feature_maps, detections, batch_size, ct, it, img_w, img_h);
    } else {
        forward_inference_cpu(feature_maps, detections, batch_size, ct, it, img_w, img_h);
    }

    // Top-K 限制：按置信度排序后截断
    if (config_.max_detections > 0 &&
        static_cast<int>(detections.size()) > config_.max_detections) {
        std::partial_sort(
            detections.begin(),
            detections.begin() + config_.max_detections,
            detections.end(),
            [](const detection& a, const detection& b) {
                return a.confidence > b.confidence;
            });
        detections.resize(config_.max_detections);
    }
}

// ========== forward_inference_cpu ==========

void detect_head::forward_inference_cpu(
    const std::vector<aligned_vector<float>>& feature_maps,
    std::vector<detection>& detections,
    int batch_size,
    float conf_threshold,
    float iou_threshold,
    int img_w,
    int img_h
) {
    detections.clear();

    if (feature_maps.size() != config_.strides.size()) {
        return;
    }

    // 与 forward_training 对齐：先用 cv2/cv3 把 backbone 特征投影到 reg+cls 空间
    int reg_out = config_.reg_max * 4;
    int cls_out = config_.num_classes;

    if (AI::network::compatible::yolov8::debug::show_all_debug()) {
        print(MES::_inf, "[INF-DIAG] conv_heads={} reg_out={} cls_out={} strides={}/{}/{} reg_max={} nc={}",
              conv_heads_initialized_, reg_out, cls_out,
              config_.strides[0], config_.strides[1], config_.strides[2],
              config_.reg_max, config_.num_classes);
    }

    for (size_t scale_idx = 0; scale_idx < feature_maps.size(); ++scale_idx) {
        const auto& fm = feature_maps[scale_idx];
        int stride = config_.strides[scale_idx];

        int in_ch = std::get<0>(input_shapes_[scale_idx]);
        int height = std::get<1>(input_shapes_[scale_idx]);
        int width = std::get<2>(input_shapes_[scale_idx]);
        int spatial = height * width;

        // DIAG: 特征图形状验证 — 打印 backbone 输入和 detect 输出两个维度
        int out_ch = config_.reg_max * 4 + config_.num_classes;
        size_t expected_input = static_cast<size_t>(batch_size) * in_ch * spatial;
        size_t expected_output = static_cast<size_t>(batch_size) * out_ch * spatial;
        print(MES::_inf, "[DIAG-INF-FM] scale{}: backbone_in=({},{},{}) detect_out=({},{},{}) stride={} fm_size={} expected_in={} match={}",
              scale_idx, in_ch, height, width, out_ch, height, width, stride, fm.size(), expected_input,
              fm.size() == expected_input ? "OK" : "MISMATCH");

        if (!conv_heads_initialized_) {
            // 无 conv heads 时直接使用原始特征图（通道数需匹配）
            int channels = in_ch;
            int reg_channels = reg_out;
            int cls_channels = cls_out;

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

                        float left, top, right, bottom;
                        decode_dfl_cpu(fm, b, h, w, height, width, channels,
                                      left, top, right, bottom);

                        float anchor_x = static_cast<float>((w + 0.5f) * stride);
                        float anchor_y = static_cast<float>((h + 0.5f) * stride);

                        detection det;
                        det.x1 = anchor_x - left * stride;
                        det.y1 = anchor_y - top * stride;
                        det.x2 = anchor_x + right * stride;
                        det.y2 = anchor_y + bottom * stride;
                        det.confidence = max_score;
                        det.class_id = max_class;
                        det.class_probs = class_scores;

                        detections.push_back(det);
                    }
                }
            }
        } else {
            // 有 conv heads：先投影再索引（与 forward_training 一致）
            std::vector<float> reg_buf(batch_size * reg_out * spatial);
            std::vector<float> cls_buf(batch_size * cls_out * spatial);

            conv1x1_forward(fm.data(), batch_size, in_ch, height, width,
                           cv2_w_[scale_idx].data(), cv2_b_[scale_idx].data(),
                           reg_out, reg_buf.data());
            conv1x1_forward(fm.data(), batch_size, in_ch, height, width,
                           cv3_w_[scale_idx].data(), cv3_b_[scale_idx].data(),
                           cls_out, cls_buf.data());

            if (AI::network::compatible::yolov8::debug::show_all_debug() && scale_idx == 0) {
                // 打印 scale 0 的投影后统计
                float cls_min = cls_buf[0], cls_max = cls_buf[0], cls_sum = 0;
                int cls_nonzero = 0;
                for (int i = 0; i < std::min(100, (int)(cls_out * spatial)); ++i) {
                    cls_min = std::min(cls_min, cls_buf[i]);
                    cls_max = std::max(cls_max, cls_buf[i]);
                    cls_sum += cls_buf[i];
                    if (std::abs(cls_buf[i]) > 1e-6f) ++cls_nonzero;
                }
                int n = std::min(100, (int)(cls_out * spatial));
                // 打印前 5 个 sigmoid(cls) 值
                std::string sig_str;
                for (int i = 0; i < std::min(5, (int)(cls_out * spatial)); ++i) {
                    float s = sigmoid(cls_buf[i]);
                    sig_str += std::to_string(s).substr(0, 6) + " ";
                }
                if (AI::network::compatible::yolov8::debug::show_all_debug()) 
                    print(MES::_inf, "[INF-DIAG] scale0: in_ch={} spatial={} cls_buf[:100] min={:.4f} max={:.4f} avg={:.6f} nonzero={} sig={}",
                          in_ch, spatial, cls_min, cls_max, cls_sum / n, cls_nonzero, sig_str);
            }

            for (int b = 0; b < batch_size; ++b) {
                const float* reg = reg_buf.data() + b * reg_out * spatial;
                const float* cls = cls_buf.data() + b * cls_out * spatial;

                for (int h = 0; h < height; ++h) {
                    for (int w = 0; w < width; ++w) {
                        std::vector<float> class_scores(config_.num_classes);
                        float max_score = 0.0f;
                        int max_class = 0;

                        for (int c = 0; c < cls_out; ++c) {
                            class_scores[c] = sigmoid(cls[c * spatial + h * width + w]);
                            if (class_scores[c] > max_score) {
                                max_score = class_scores[c];
                                max_class = c;
                            }
                        }

                        if (max_score < conf_threshold) {
                            continue;
                        }

                        // DFL 解码（从投影后的 reg_buf 读取）
                        float left_dfl = 0.0f, top_dfl = 0.0f;
                        float right_dfl = 0.0f, bottom_dfl = 0.0f;
                        {
                            auto dfl_decode_dir = [&](int dir_idx) -> float {
                                float max_val = -1e10f;
                                for (int i = 0; i < config_.reg_max; ++i) {
                                    max_val = std::max(max_val, reg[(dir_idx * config_.reg_max + i) * spatial + h * width + w]);
                                }
                                float sum = 0.0f;
                                float value = 0.0f;
                                for (int i = 0; i < config_.reg_max; ++i) {
                                    float p = std::exp(reg[(dir_idx * config_.reg_max + i) * spatial + h * width + w] - max_val);
                                    sum += p;
                                    value += p * i;
                                }
                                return value / sum;
                            };
                            left_dfl   = dfl_decode_dir(0);
                            top_dfl    = dfl_decode_dir(1);
                            right_dfl  = dfl_decode_dir(2);
                            bottom_dfl = dfl_decode_dir(3);
                        }

                        float anchor_x = static_cast<float>((w + 0.5f) * stride);
                        float anchor_y = static_cast<float>((h + 0.5f) * stride);

                        // DIAG: 打印前3个 anchor 的完整解码（每尺度）
                        if (h * width + w < 3) {
                            print(MES::_inf, "[DIAG-ANCHOR] scale s={} ({},{}) ax={:.1f} ay={:.1f} | dfl=[{:.3f},{:.3f},{:.3f},{:.3f}] | xyxy=({:.1f},{:.1f},{:.1f},{:.1f}) conf={:.4f}",
                                  stride, h, w, anchor_x, anchor_y,
                                  left_dfl, top_dfl, right_dfl, bottom_dfl,
                                  anchor_x - left_dfl * stride,
                                  anchor_y - top_dfl * stride,
                                  anchor_x + right_dfl * stride,
                                  anchor_y + bottom_dfl * stride,
                                  max_score);
                        }

                        detection det;
                        det.x1 = anchor_x - left_dfl * stride;
                        det.y1 = anchor_y - top_dfl * stride;
                        det.x2 = anchor_x + right_dfl * stride;
                        det.y2 = anchor_y + bottom_dfl * stride;
                        det.confidence = max_score;
                        det.class_id = max_class;
                        det.class_probs = class_scores;

                        detections.push_back(det);
                    }
                }
            }
        }
    }

    if (AI::network::compatible::yolov8::debug::show_all_debug()) {
        print(MES::_inf, "[NMS-DIAG] pre-NMS detections={} conv_heads={}",
              detections.size(), conv_heads_initialized_);
        for (size_t i = 0; i < std::min<size_t>(3, detections.size()); ++i) {
            print(MES::_inf, "  pre[{}]: xyxy=({:.1f},{:.1f},{:.1f},{:.1f}) conf={:.4f} cls={}",
                  i, detections[i].x1, detections[i].y1, detections[i].x2, detections[i].y2,
                  detections[i].confidence, detections[i].class_id);
        }
    }

    // NMS（与 Ultralytics 对齐：先裁剪到图像范围，过滤退化框，再用标准 IoU 做 NMS）
    if (AI::network::compatible::yolov8::debug::show_all_debug()) {
        print(MES::_inf, "[INF-LETTERBOX] clip_boundary=img({},{}) post_decode_boxes={} (letterbox space)",
              img_w, img_h, detections.size());
    }
    std::vector<core::bbox_xyxy> boxes;
    std::vector<int> det_map;  // boxes[i] 对应 detections[det_map[i]]
    for (size_t di = 0; di < detections.size(); ++di) {
        auto& det = detections[di];
        // 裁剪检测框到图像边界（对齐 Ultralytics clip_boxes）
        det.x1 = std::max(0.0f, std::min(det.x1, static_cast<float>(img_w)));
        det.y1 = std::max(0.0f, std::min(det.y1, static_cast<float>(img_h)));
        det.x2 = std::max(0.0f, std::min(det.x2, static_cast<float>(img_w)));
        det.y2 = std::max(0.0f, std::min(det.y2, static_cast<float>(img_h)));
        // 过滤退化框（裁剪后宽或高 < 1 像素）
        if ((det.x2 - det.x1) < 1.0f || (det.y2 - det.y1) < 1.0f)
            continue;
        det_map.push_back(static_cast<int>(di));
        boxes.push_back(det.to_bbox_xyxy());
    }

    // Top-5 高置信度框诊断打印
    if (AI::network::compatible::yolov8::debug::show_all_debug()){
        if (!boxes.empty()) {
            std::vector<int> top_idx(boxes.size());
            for (size_t i = 0; i < top_idx.size(); ++i) top_idx[i] = static_cast<int>(i);
            std::sort(top_idx.begin(), top_idx.end(),
                [&boxes](int a, int b) { return boxes[a].confidence > boxes[b].confidence; });
            size_t n = std::min<size_t>(5, top_idx.size());
            print(MES::_inf, "[NMS-DIAG] Top-{} pre-NMS (of {} boxes):", n, boxes.size());
            for (size_t i = 0; i < n; ++i) {
                auto& b = boxes[top_idx[i]];
                print(MES::_inf, "  Top[{}]: score={:.4f} x1={:.1f} y1={:.1f} x2={:.1f} y2={:.1f} cls={}",
                    i, b.confidence, b.x1, b.y1, b.x2, b.y2, b.class_id);
            }
        }
    }

    auto nms_result = core::nms_by_class(boxes, iou_threshold);

    std::vector<detection> filtered_dets;
    for (int idx : nms_result.kept_indices) {
        filtered_dets.push_back(detections[det_map[idx]]);
    }
    detections = std::move(filtered_dets);

    if (AI::network::compatible::yolov8::debug::show_all_debug()) {
        print(MES::_inf, "[NMS-DIAG] post-NMS detections={}", detections.size());
        for (size_t i = 0; i < std::min<size_t>(3, detections.size()); ++i) {
            print(MES::_inf, "  post[{}]: xyxy=({:.1f},{:.1f},{:.1f},{:.1f}) conf={:.4f} cls={}",
                  i, detections[i].x1, detections[i].y1, detections[i].x2, detections[i].y2,
                  detections[i].confidence, detections[i].class_id);
        }
    }
}

// ========== forward_inference_gpu ==========

void detect_head::forward_inference_gpu(
    const std::vector<aligned_vector<float>>& feature_maps,
    std::vector<detection>& detections,
    int batch_size,
    float conf_threshold,
    float iou_threshold,
    int img_w,
    int img_h
) {
    auto& gpu_mgr = compatible_gpu_manager::instance();

    if (!gpu_mgr.is_gpu_available() || conv_heads_initialized_) {
        // 无 GPU 或有 conv heads 时回退 CPU（CPU 路径已正确应用 cv2/cv3 投影）
        forward_inference_cpu(feature_maps, detections, batch_size,
                             conf_threshold, iou_threshold, img_w, img_h);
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
        
        // GPU加速的DFL解码（GPU API 仍使用 std::vector，需临时转换）
        std::vector<float> decoded_boxes;
        std::vector<float> fm_tmp(fm.begin(), fm.end());
        if (auto r = gpu_mgr.run_dfl_decode(fm_tmp, decoded_boxes, batch_size, height, width,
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
                    
                    // 从解码结果获取坐标（xyxy格式）
                    int box_idx = (b * height * width + h * width + w) * 4;
                    detection det;
                    det.x1 = decoded_boxes[box_idx + 0];
                    det.y1 = decoded_boxes[box_idx + 1];
                    det.x2 = decoded_boxes[box_idx + 2];
                    det.y2 = decoded_boxes[box_idx + 3];
                    det.confidence = max_score;
                    det.class_id = max_class;
                    det.class_probs = class_scores;
                    
                    detections.push_back(det);
                }
            }
        }
    }
    
    // NMS（CPU执行，先裁剪到图像范围，再用标准 IoU 做 NMS）
    std::vector<core::bbox_xyxy> boxes;
    for (auto& det : detections) {
        det.x1 = std::max(0.0f, std::min(det.x1, static_cast<float>(img_w)));
        det.y1 = std::max(0.0f, std::min(det.y1, static_cast<float>(img_h)));
        det.x2 = std::max(0.0f, std::min(det.x2, static_cast<float>(img_w)));
        det.y2 = std::max(0.0f, std::min(det.y2, static_cast<float>(img_h)));
        boxes.push_back(det.to_bbox_xyxy());
    }

    auto nms_result = core::nms_by_class(boxes, iou_threshold);
    
    std::vector<detection> filtered_dets;
    for (int idx : nms_result.kept_indices) {
        filtered_dets.push_back(detections[idx]);
    }
    detections = std::move(filtered_dets);
}

// ========== forward_training ==========

void detect_head::forward_training(
    const std::vector<aligned_vector<float>>& feature_maps,
    aligned_vector<float>& output,
    int batch_size
) {
    if (debug::show_all_debug()) print(MES::_inf, "<DetectHead> forward_training 入口 batch_size={} conv_heads={} scales={}",
          batch_size, conv_heads_initialized_, feature_maps.size());
    output.clear();
    saved_feature_maps_ = feature_maps;  // 保存供 backward 使用

    if (!conv_heads_initialized_) {
        for (const auto& fm : feature_maps) {
            output.insert(output.end(), fm.begin(), fm.end());
        }
        return;
    }

    int reg_out = config_.reg_max * 4;
    int cls_out = config_.num_classes;

    for (size_t si = 0; si < feature_maps.size() && si < input_shapes_.size(); ++si) {
        const auto& fm = feature_maps[si];
        int c = std::get<0>(input_shapes_[si]);
        int h = std::get<1>(input_shapes_[si]);
        int w = std::get<2>(input_shapes_[si]);
        int spatial = h * w;

        std::vector<float> reg_out_buf(batch_size * reg_out * spatial);
        conv1x1_forward(fm.data(), batch_size, c, h, w,
                       cv2_w_[si].data(), cv2_b_[si].data(), reg_out,
                       reg_out_buf.data());

        std::vector<float> cls_out_buf(batch_size * cls_out * spatial);
        conv1x1_forward(fm.data(), batch_size, c, h, w,
                       cv3_w_[si].data(), cv3_b_[si].data(), cls_out,
                       cls_out_buf.data());

        if (debug::show_all_debug() && si == 0) {
            float cls_min = cls_out_buf[0], cls_max = cls_out_buf[0], cls_sum = 0;
            for (int i = 0; i < std::min(100, (int)(cls_out * spatial)); ++i) {
                cls_min = std::min(cls_min, cls_out_buf[i]);
                cls_max = std::max(cls_max, cls_out_buf[i]);
                cls_sum += cls_out_buf[i];
            }
            int n = std::min(100, (int)(cls_out * spatial));
            std::string sig_str;
            for (int i = 0; i < std::min(5, (int)(cls_out * spatial)); ++i) {
                float s = sigmoid(cls_out_buf[i]);
                sig_str += std::to_string(s).substr(0, 6) + " ";
            }
            print(MES::_inf, "[TRAIN-DIAG] scale0 cls: min={:.4f} max={:.4f} avg={:.6f} sig={}",
                  cls_min, cls_max, cls_sum / n, sig_str);
        }

        for (int b = 0; b < batch_size; ++b) {
            const float* r = reg_out_buf.data() + b * reg_out * spatial;
            const float* cl = cls_out_buf.data() + b * cls_out * spatial;
            output.insert(output.end(), r, r + reg_out * spatial);
            output.insert(output.end(), cl, cl + cls_out * spatial);
        }
    }
    // 诊断：检查输出数值健康
    if (debug::show_all_debug() && !output.empty()) {
        float sum = 0, vmin = output[0], vmax = output[0];
        size_t nz = 0;
        for (float v : output) { sum += v; if (v < vmin) vmin = v; if (v > vmax) vmax = v; if (v != 0) nz++; }
        print(MES::_inf, "<DetectHead> forward_training 输出: size={} mean={:.4f} min={:.4f} max={:.4f} nonzero={}/{}",
              output.size(), sum / output.size(), vmin, vmax, nz, output.size());
    }
}

// ========== backward ==========

void detect_head::backward(const aligned_vector<float>& grad_output,
              std::vector<aligned_vector<float>>& grad_inputs,
              int batch_size) {
    grad_inputs.resize(input_shapes_.size());

    if (!conv_heads_initialized_) {
        // 回退：旧行为（纯梯度路由，无卷积头）
        std::vector<size_t> scale_sizes(input_shapes_.size());
        size_t per_sample_total = 0;
        for (size_t i = 0; i < input_shapes_.size(); ++i) {
            int c = std::get<0>(input_shapes_[i]);
            int h = std::get<1>(input_shapes_[i]);
            int w = std::get<2>(input_shapes_[i]);
            scale_sizes[i] = static_cast<size_t>(c) * h * w;
            per_sample_total += scale_sizes[i];
        }
        for (size_t i = 0; i < input_shapes_.size(); ++i) {
            grad_inputs[i].resize(static_cast<size_t>(batch_size) * scale_sizes[i], 0.0f);
        }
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
        return;
    }

    // === 新路径：通过 cv2/cv3 卷积头反向传播 ===
    int reg_ch = config_.reg_max * 4;
    int cls_ch = config_.num_classes;

    // 清零梯度（每次 backward 重新累积）
    for (size_t si = 0; si < cv2_gw_.size(); ++si) {
        std::fill(cv2_gw_[si].begin(), cv2_gw_[si].end(), 0.0f);
        std::fill(cv2_gb_[si].begin(), cv2_gb_[si].end(), 0.0f);
        std::fill(cv3_gw_[si].begin(), cv3_gw_[si].end(), 0.0f);
        std::fill(cv3_gb_[si].begin(), cv3_gb_[si].end(), 0.0f);
    }

    // === 诊断：检查 saved_feature_maps_ 是否有效 ===
    if (debug::show_all_debug()) {
        print(MES::_inf, "[BWD-FM] saved_feature_maps_.size={} input_shapes_.size={}",
              saved_feature_maps_.size(), input_shapes_.size());
        for (size_t si = 0; si < saved_feature_maps_.size(); ++si) {
            const auto& fm = saved_feature_maps_[si];
            float fm_max = 0; size_t fm_nz = 0;
            for (float v : fm) { float a = std::abs(v); if (a > 0) fm_nz++; if (a > fm_max) fm_max = a; }
            print(MES::_inf, "[BWD-FM] scale{}: size={} nz={} max={:.6f}", si, fm.size(), fm_nz, fm_max);
        }
    }

    // 计算每个 scale 的梯度大小（输出通道）和输入大小（输入通道）
    std::vector<size_t> grad_scale_sizes(input_shapes_.size());  // grad_output 布局: (reg_ch+cls_ch)*h*w
    std::vector<size_t> input_scale_sizes(input_shapes_.size()); // grad_inputs 布局: c*h*w
    size_t per_sample_grad_total = 0;
    for (size_t i = 0; i < input_shapes_.size(); ++i) {
        int c = std::get<0>(input_shapes_[i]);
        int h = std::get<1>(input_shapes_[i]);
        int w = std::get<2>(input_shapes_[i]);
        grad_scale_sizes[i] = static_cast<size_t>(reg_ch + cls_ch) * h * w;
        input_scale_sizes[i] = static_cast<size_t>(c) * h * w;
        per_sample_grad_total += grad_scale_sizes[i];
    }

    for (size_t i = 0; i < input_shapes_.size(); ++i) {
        grad_inputs[i].resize(static_cast<size_t>(batch_size) * input_scale_sizes[i], 0.0f);
    }

    // 对每个 scale，通过 cv2/cv3 反向传播
    for (size_t si = 0; si < input_shapes_.size(); ++si) {
        int c = std::get<0>(input_shapes_[si]);
        int h = std::get<1>(input_shapes_[si]);
        int w = std::get<2>(input_shapes_[si]);
        int spatial = h * w;

        // 收集该 scale 所有 sample 的 reg/cls 梯度
        std::vector<float> all_reg_grad(batch_size * reg_ch * spatial, 0.0f);
        std::vector<float> all_cls_grad(batch_size * cls_ch * spatial, 0.0f);

        for (int b = 0; b < batch_size; ++b) {
            size_t src_start = static_cast<size_t>(b) * per_sample_grad_total;
            for (size_t k = 0; k < si; ++k) src_start += grad_scale_sizes[k];
            const float* src = grad_output.data() + src_start;
            std::copy(src, src + reg_ch * spatial, all_reg_grad.data() + b * reg_ch * spatial);
            std::copy(src + reg_ch * spatial, src + (reg_ch + cls_ch) * spatial,
                     all_cls_grad.data() + b * cls_ch * spatial);
        }

        const auto& fm = saved_feature_maps_[si];

        // cv2/cv3 backward: 计算权重梯度 + 回传输入梯度到上游 C2f 层
        for (int b = 0; b < batch_size; ++b) {
            const float* g_reg = all_reg_grad.data() + b * reg_ch * spatial;
            const float* g_cls = all_cls_grad.data() + b * cls_ch * spatial;
            const float* in_b = fm.data() + b * c * spatial;
            float* dst = grad_inputs[si].data() + b * input_scale_sizes[si];

            // 诊断：g_reg 是否包含 DFL 梯度
            if (debug::show_all_debug()) {
                static int greg_diag = 0;
                if (greg_diag < 3) {
                    size_t greg_nz = 0; float greg_max = 0;
                    for (int j = 0; j < reg_ch * spatial; ++j) {
                        float a = std::abs(g_reg[j]);
                        if (a > 0) greg_nz++;
                        if (a > greg_max) greg_max = a;
                    }
                    print(MES::_inf, "[BWD-GREG] scale{} b{}: g_reg_nz={}/{} g_reg_max={:.6f} in_nz={}/{}",
                          si, b, greg_nz, reg_ch * spatial, greg_max,
                          [&]{ size_t n=0; for(int j=0;j<c*spatial;++j) if(in_b[j]!=0) n++; return n; }(), c*spatial);
                    greg_diag++;
                }
            }

            // cv2 dw/db（使用该 scale 独立的梯度数组）
            for (int oc = 0; oc < reg_ch; ++oc) {
                float db_sum = 0.0f;
                for (int s = 0; s < spatial; ++s) db_sum += g_reg[oc * spatial + s];
                cv2_gb_[si][oc] += db_sum;
                for (int ic = 0; ic < c; ++ic) {
                    float w_sum = 0.0f;
                    for (int s = 0; s < spatial; ++s)
                        w_sum += g_reg[oc * spatial + s] * in_b[ic * spatial + s];
                    cv2_gw_[si][oc * c + ic] += w_sum;
                }
            }
            // cv3 dw/db
            for (int oc = 0; oc < cls_ch; ++oc) {
                float db_sum = 0.0f;
                for (int s = 0; s < spatial; ++s) db_sum += g_cls[oc * spatial + s];
                cv3_gb_[si][oc] += db_sum;
                for (int ic = 0; ic < c; ++ic) {
                    float w_sum = 0.0f;
                    for (int s = 0; s < spatial; ++s)
                        w_sum += g_cls[oc * spatial + s] * in_b[ic * spatial + s];
                    cv3_gw_[si][oc * c + ic] += w_sum;
                }
            }
            // grad_input = g_reg * cv2_w^T + g_cls * cv3_w^T
            for (int ic = 0; ic < c; ++ic) {
                for (int s = 0; s < spatial; ++s) {
                    float sum = 0.0f;
                    for (int oc = 0; oc < reg_ch; ++oc)
                        sum += g_reg[oc * spatial + s] * cv2_w_[si][oc * c + ic];
                    for (int oc = 0; oc < cls_ch; ++oc)
                        sum += g_cls[oc * spatial + s] * cv3_w_[si][oc * c + ic];
                    dst[ic * spatial + s] += sum;
                }
            }
        }
    }

    // === 诊断：cv2/cv3 权重梯度统计 ===
    if (debug::show_all_debug()) {
        // 检查 grad_output 输入
        size_t grad_nz = 0; float grad_max = 0;
        for (float v : grad_output) { float a = std::abs(v); if (a > 0) grad_nz++; if (a > grad_max) grad_max = a; }
        print(MES::_inf, "[BWD-INPUT] grad_output.size={} nz={} max={:.6f} batch_size={}",
              grad_output.size(), grad_nz, grad_max, batch_size);

        for (size_t si = 0; si < cv2_gw_.size(); ++si) {
            float cv2_dw_max = 0, cv3_dw_max = 0;
            size_t cv2_dw_nz = 0, cv3_dw_nz = 0;
            for (float v : cv2_gw_[si]) { float a = std::abs(v); if (a > 0) cv2_dw_nz++; if (a > cv2_dw_max) cv2_dw_max = a; }
            for (float v : cv3_gw_[si]) { float a = std::abs(v); if (a > 0) cv3_dw_nz++; if (a > cv3_dw_max) cv3_dw_max = a; }
            print(MES::_inf, "[BWD-DIAG] scale{}: cv2_dw_nz={}/{} cv2_dw_max={:.6f} cv3_dw_nz={}/{} cv3_dw_max={:.6f}",
                  si, cv2_dw_nz, cv2_gw_[si].size(), cv2_dw_max,
                  cv3_dw_nz, cv3_gw_[si].size(), cv3_dw_max);
        }
    }
}

// ========== apply_momentum_update ==========

void detect_head::apply_momentum_update(float learning_rate, float momentum, float weight_decay,
                           aligned_vector<float>& velocity_w, aligned_vector<float>& velocity_b) {
    size_t vw = 0, vb = 0;
    for (size_t si = 0; si < cv2_w_.size(); ++si) {
        auto update = [&](std::vector<float>& weights, std::vector<float>& bias,
                         std::vector<float>& dw, std::vector<float>& db, const char* name) {
            if (AI::network::compatible::yolov8::debug::show_all_debug()) {
                float dw_sum = 0, dw_max = 0; size_t dw_nz = 0;
                for (size_t i = 0; i < dw.size(); ++i) {
                    dw_sum += std::abs(dw[i]);
                    if (std::abs(dw[i]) > dw_max) dw_max = std::abs(dw[i]);
                    if (dw[i] != 0.0f) dw_nz++;
                }
                float db_sum = 0, db_max = 0; size_t db_nz = 0;
                for (size_t i = 0; i < db.size(); ++i) {
                    db_sum += std::abs(db[i]);
                    if (std::abs(db[i]) > db_max) db_max = std::abs(db[i]);
                    if (db[i] != 0.0f) db_nz++;
                }
                print(MES::_inf, "[WU-DIAG] {} scale{}: w[0]={:.6f} dw_nz={}/{} dw_max={:.6f} b[0]={:.6f} db_nz={}/{} db_max={:.6f}",
                      name, si, weights[0], dw_nz, dw.size(), dw_max,
                      bias[0], db_nz, db.size(), db_max);
            }
            float dw0_before = weights.empty() ? 0.0f : weights[0];
            for (size_t i = 0; i < weights.size(); ++i) {
                velocity_w[vw + i] = momentum * velocity_w[vw + i]
                                   + dw[i] + weight_decay * weights[i];
                weights[i] -= learning_rate * velocity_w[vw + i];
                weights[i] = std::clamp(weights[i], -10.0f, 10.0f);
            }
            if (AI::network::compatible::yolov8::debug::show_all_debug() && !weights.empty()) {
                float dw0 = dw.empty() ? 0.0f : dw[0];
                float vel0 = velocity_w[vw];
                float w_delta = weights[0] - dw0_before;
                print(MES::_inf, "[WU-DETAIL] {} scale{}: dw[0]={:.6f} vel[0]={:.6f} w_before={:.6f} w_after={:.6f} delta={:.6f} lr={:.6f}",
                      name, si, dw0, vel0, dw0_before, weights[0], w_delta, learning_rate);
            }
            vw += weights.size();
            for (size_t i = 0; i < bias.size(); ++i) {
                velocity_b[vb + i] = momentum * velocity_b[vb + i] + db[i];
                bias[i] -= learning_rate * velocity_b[vb + i];
                bias[i] = std::clamp(bias[i], -10.0f, 10.0f);
            }
            vb += bias.size();
        };
        update(cv2_w_[si], cv2_b_[si], cv2_gw_[si], cv2_gb_[si], "cv2");
        update(cv3_w_[si], cv3_b_[si], cv3_gw_[si], cv3_gb_[si], "cv3");
    }
}

// ========== CIoU 损失 ==========

float detect_head::ciou_loss(
    float px, float py, float pw, float ph,
    float tx, float ty, float tw, float th,
    float grad[4]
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

    // === 完整 CIoU 梯度 ===
    float inv_union = 1.0f / std::max(union_area, eps);
    float iou_grad_factor = inv_union * inv_union;

    float diou_dpx1 = (p_x1 < t_x1) ? -inter_h : 0.0f;
    float diou_dpx2 = (p_x2 > t_x2) ?  inter_h : 0.0f;
    float diou_dpy1 = (p_y1 < t_y1) ? -inter_w : 0.0f;
    float diou_dpy2 = (p_y2 > t_y2) ?  inter_w : 0.0f;

    float diou_dcx = diou_dpx1 + diou_dpx2;
    float diou_dcy = diou_dpy1 + diou_dpy2;
    float diou_dw = (diou_dpx2 - diou_dpx1) * 0.5f;
    float diou_dh = (diou_dpy2 - diou_dpy1) * 0.5f;

    float giou_dcx = -diou_dcx * iou_grad_factor;
    float giou_dcy = -diou_dcy * iou_grad_factor;
    float giou_dw  = -diou_dw  * iou_grad_factor;
    float giou_dh  = -diou_dh  * iou_grad_factor;

    float dd2_dcx = 2.0f * (px - tx);
    float dd2_dcy = 2.0f * (py - ty);

    float dcw_dpx1 = (p_x1 < t_x1) ? -1.0f : 0.0f;
    float dcw_dpx2 = (p_x2 > t_x2) ? 1.0f : 0.0f;
    float dch_dpy1 = (p_y1 < t_y1) ? -1.0f : 0.0f;
    float dch_dpy2 = (p_y2 > t_y2) ? 1.0f : 0.0f;

    float dc2_dpx1 = 2.0f * c_w * dcw_dpx1;
    float dc2_dpx2 = 2.0f * c_w * dcw_dpx2;
    float dc2_dpy1 = 2.0f * c_h * dch_dpy1;
    float dc2_dpy2 = 2.0f * c_h * dch_dpy2;

    float dc2_dcx = dc2_dpx1 + dc2_dpx2;
    float dc2_dcy = dc2_dpy1 + dc2_dpy2;
    float dc2_dw = (dc2_dpx2 - dc2_dpx1) * 0.5f;
    float dc2_dh = (dc2_dpy2 - dc2_dpy1) * 0.5f;

    float inv_c2 = 1.0f / std::max(c_diag, eps);
    float d2_over_c4 = d2 * inv_c2 * inv_c2;

    float dd2c2_dcx = dd2_dcx * inv_c2 - d2_over_c4 * dc2_dcx;
    float dd2c2_dcy = dd2_dcy * inv_c2 - d2_over_c4 * dc2_dcy;
    float dd2c2_dw = -d2_over_c4 * dc2_dw;
    float dd2c2_dh = -d2_over_c4 * dc2_dh;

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

    grad[0] = giou_dcx + dd2c2_dcx;
    grad[1] = giou_dcy + dd2c2_dcy;
    grad[2] = giou_dw + dd2c2_dw + dav_dw;
    grad[3] = giou_dh + dd2c2_dh + dav_dh;

    for (int i = 0; i < 4; ++i) {
        grad[i] = std::max(-100.0f, std::min(100.0f, grad[i]));
    }

    for (int i = 0; i < 4; ++i) {
        if (!std::isfinite(grad[i])) grad[i] = 0.0f;
    }
    if (!std::isfinite(loss)) loss = 1.0f;

    return loss;
}

// ========== compute_yolov8_loss ==========

float detect_head::compute_yolov8_loss(
    const std::vector<float>& predictions,
    const std::vector<float>& targets,
    int num_classes,
    int reg_max,
    float box_weight,
    float cls_weight,
    float dfl_weight,
    std::vector<float>& grad,
    const small_object_config& small_obj_cfg
) {
    const float eps = 1e-7f;
    grad.assign(predictions.size(), 0.0f);

    if (predictions.empty() || targets.empty()) {
        return 0.0f;
    }

    int pred_num = static_cast<int>(predictions.size()) / (4 + num_classes);
    if (pred_num == 0) return 0.0f;

    const int MAX_PRED_NUM = 1000000;
    if (pred_num > MAX_PRED_NUM) {
        pred_num = MAX_PRED_NUM;
    }

    int target_num = static_cast<int>(targets.size()) / 5;
    if (target_num == 0) {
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

    const int MAX_TARGET_NUM = 10000;
    if (target_num > MAX_TARGET_NUM) {
        target_num = MAX_TARGET_NUM;
    }

    std::vector<std::vector<float>> pred_boxes;
    pred_boxes.reserve(pred_num);
    std::vector<float> pred_scores;
    pred_scores.reserve(pred_num);

    for (int i = 0; i < pred_num; ++i) {
        std::vector<float> box(4);
        box[0] = predictions[i * (4 + num_classes) + 0];
        box[1] = predictions[i * (4 + num_classes) + 1];
        box[2] = predictions[i * (4 + num_classes) + 2];
        box[3] = predictions[i * (4 + num_classes) + 3];
        pred_boxes.push_back(std::move(box));

        float max_score = 0.0f;
        for (int c = 0; c < num_classes; ++c) {
            int idx = i * (4 + num_classes) + 4 + c;
            float score = sigmoid(predictions[idx]);
            max_score = std::max(max_score, score);
        }
        pred_scores.push_back(max_score);
    }

    std::vector<std::vector<float>> gt_boxes;
    gt_boxes.reserve(target_num);
    std::vector<int> gt_classes;
    gt_classes.reserve(target_num);

    for (int i = 0; i < target_num; ++i) {
        std::vector<float> gt_box(4);
        gt_classes.push_back(static_cast<int>(targets[i * 5 + 0]));
        float cx = targets[i * 5 + 1];
        float cy = targets[i * 5 + 2];
        float w = targets[i * 5 + 3];
        float h = targets[i * 5 + 4];

        gt_box[0] = cx - w / 2.0f;
        gt_box[1] = cy - h / 2.0f;
        gt_box[2] = cx + w / 2.0f;
        gt_box[3] = cy + h / 2.0f;
        gt_boxes.push_back(std::move(gt_box));
    }

    float iou_threshold = 0.5f;
    std::vector<int> assigned_gt;
    assigned_gt.reserve(pred_num);
    assigned_gt.resize(pred_num, -1);
    std::vector<float> assigned_iou;
    assigned_iou.reserve(pred_num);
    assigned_iou.resize(pred_num, 0.0f);

    for (int gt_idx = 0; gt_idx < target_num; ++gt_idx) {
        float max_iou = 0.0f;
        int best_pred_idx = -1;

        for (int pred_idx = 0; pred_idx < pred_num; ++pred_idx) {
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

    float total_box_loss = 0.0f;
    float total_cls_loss = 0.0f;
    float total_dfl_loss = 0.0f;
    int num_pos = 0;

    for (int i = 0; i < pred_num; ++i) {
        if (assigned_gt[i] >= 0) {
            num_pos++;
            int gt_idx = assigned_gt[i];

            float box_grad[4] = {0.0f};
            float pred_cx = (pred_boxes[i][0] + pred_boxes[i][2]) / 2.0f;
            float pred_cy = (pred_boxes[i][1] + pred_boxes[i][3]) / 2.0f;
            float pred_w = pred_boxes[i][2] - pred_boxes[i][0];
            float pred_h = pred_boxes[i][3] - pred_boxes[i][1];

            float gt_cx = (gt_boxes[gt_idx][0] + gt_boxes[gt_idx][2]) / 2.0f;
            float gt_cy = (gt_boxes[gt_idx][1] + gt_boxes[gt_idx][3]) / 2.0f;
            float gt_w = gt_boxes[gt_idx][2] - gt_boxes[gt_idx][0];
            float gt_h = gt_boxes[gt_idx][3] - gt_boxes[gt_idx][1];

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

            for (int j = 0; j < 4; ++j) {
                grad[i * (4 + num_classes) + j] = box_grad[j] * box_weight * weight_factor;
            }

            int target_class = gt_classes[gt_idx];
            for (int c = 0; c < num_classes; ++c) {
                int idx = i * (4 + num_classes) + 4 + c;
                float target_val = (c == target_class) ? 1.0f : 0.0f;
                float cls_grad = 0.0f;
                total_cls_loss += bce_loss(predictions[idx], target_val, &cls_grad);
                grad[idx] += cls_grad * cls_weight;
            }

            if (reg_max > 0) {
                float dfl_grad = 0.0f;
                float target_offset = assigned_iou[i];
                float dfl_loss_val = 0.1f;
                total_dfl_loss += dfl_loss_val * weight_factor;
                grad[i * (4 + num_classes) + 0] += dfl_grad * dfl_weight * 0.1f;
            }
        } else {
            for (int c = 0; c < num_classes; ++c) {
                int idx = i * (4 + num_classes) + 4 + c;
                float cls_grad = 0.0f;
                total_cls_loss += bce_loss(predictions[idx], 0.0f, &cls_grad);
                grad[idx] = cls_grad * cls_weight;
            }
        }
    }

    if (num_pos > 0) {
        total_box_loss /= num_pos;
        total_dfl_loss /= num_pos;
    }
    total_cls_loss /= pred_num;

    float total_loss = box_weight * total_box_loss +
                      cls_weight * total_cls_loss +
                      dfl_weight * total_dfl_loss;

    return total_loss;
}

// ========== compute_yolov8_loss_batch ==========

float detect_head::compute_yolov8_loss_batch(
    const std::vector<std::vector<float>>& batch_predictions,
    const std::vector<std::vector<float>>& batch_targets,
    int num_classes,
    int reg_max,
    float box_weight,
    float cls_weight,
    float dfl_weight,
    std::vector<std::vector<float>>& batch_grad,
    const small_object_config& small_obj_cfg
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

// ========== compute_yolov8_loss_with_raw ==========

float detect_head::compute_yolov8_loss_with_raw(
    const aligned_vector<float>& raw_output,
    const std::vector<std::tuple<int, int, int>>& input_shapes,
    const std::vector<int>& strides,
    int num_classes,
    int reg_max,
    const aligned_vector<float>& targets,
    float box_weight,
    float cls_weight,
    float dfl_weight,
    aligned_vector<float>& grad,
    const small_object_config& small_obj_cfg,
    float* out_box_loss,
    float* out_cls_loss,
    float* out_dfl_loss,
    float* out_box_x_loss,
    float* out_box_y_loss,
    int batch_size,
    float pos_weight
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
        gt_classes[i] = static_cast<int>(targets[i * 5 + 0]) - 1;
        float cx = targets[i * 5 + 1];
        float cy = targets[i * 5 + 2];
        float w  = targets[i * 5 + 3];
        float h  = targets[i * 5 + 4];
        gt_boxes[i][0] = cx - w / 2.0f;
        gt_boxes[i][1] = cy - h / 2.0f;
        gt_boxes[i][2] = cx + w / 2.0f;
        gt_boxes[i][3] = cy + h / 2.0f;
    }

    // 反归一化 GT 框到像素空间
    if (!input_shapes.empty() && !strides.empty()) {
        float img_size = static_cast<float>(std::get<2>(input_shapes[0])) * static_cast<float>(strides[0]);
        if (img_size > 0.0f) {
            for (int i = 0; i < target_num; ++i) {
                gt_boxes[i][0] *= img_size;
                gt_boxes[i][1] *= img_size;
                gt_boxes[i][2] *= img_size;
                gt_boxes[i][3] *= img_size;
            }
        }
    }

    // 数值安全：clamp raw logits 副本
    std::vector<float> safe_output(raw_output.size());
    for (size_t i = 0; i < raw_output.size(); ++i) {
        safe_output[i] = std::max(-10.0f, std::min(10.0f, raw_output[i]));
    }

    std::vector<std::vector<float>> pred_boxes;
    pred_boxes.reserve(100000);
    std::vector<std::vector<float>> pred_scores;
    pred_scores.reserve(100000);
    struct AnchorPos {
        int scale_idx, h, w, stride;
        float left_off, top_off, right_off, bottom_off;
        float softmax_sum[4];
        float anchor_x, anchor_y;
        size_t dfl_base_offset;
        int height, width;
    };
    std::vector<AnchorPos> anchor_pos;
    anchor_pos.reserve(100000);

    int out_ch = reg_max * 4 + num_classes;
    size_t offset = 0;
    for (size_t si = 0; si < input_shapes.size(); ++si) {
        int height   = std::get<1>(input_shapes[si]);
        int width    = std::get<2>(input_shapes[si]);
        int stride   = strides[si];
        int scale_sz = out_ch * height * width;
        if (offset + scale_sz > raw_output.size()) break;

        const float* sd = safe_output.data() + offset;
        for (int h = 0; h < height; ++h) {
            for (int w = 0; w < width; ++w) {
                float ax = static_cast<float>((w + 0.5f) * stride);
                float ay = static_cast<float>((h + 0.5f) * stride);
                auto da = decode_single_anchor(sd, height, width, stride,
                                               reg_max, num_classes,
                                               static_cast<int>(si), h, w, ax, ay);
                pred_boxes.push_back({da.x1, da.y1, da.x2, da.y2});
                std::vector<float> cls_scores(num_classes);
                for (int c = 0; c < num_classes; ++c) {
                    int idx = (reg_max * 4 + c) * height * width + h * width + w;
                    float raw_logit = sd[idx];
                    cls_scores[c] = 1.0f / (1.0f + std::exp(-raw_logit));
                }
                pred_scores.push_back(std::move(cls_scores));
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

    // 诊断
    if (debug::show_all_debug() && !pred_scores.empty()) {
        for (int k = 0; k < std::min(5, static_cast<int>(total_anchors)); ++k) {
            float max_s = 0;
            for (float s : pred_scores[k]) if (s > max_s) max_s = s;
            print(MES::_inf, "[SCORE-DIAG] anchor[{}] scores_size={} max_score={:.8f}",
                  k, pred_scores[k].size(), max_s);
        }
        for (int k = 5156; k < std::min(5161, static_cast<int>(total_anchors)); ++k) {
            float max_s = 0;
            for (float s : pred_scores[k]) if (s > max_s) max_s = s;
            print(MES::_inf, "[SCORE-DIAG-5156] anchor[{}] scores_size={} max_score={:.8f} decoded=({:.1f},{:.1f},{:.1f},{:.1f})",
                  k, pred_scores[k].size(), max_s,
                  pred_boxes[k][0], pred_boxes[k][1], pred_boxes[k][2], pred_boxes[k][3]);
        }
    }

    // --- TaskAlignedAssigner ---
    assign_result assignment;
    if (target_num == 0) {
        assignment.assigned_gt_inds.assign(total_anchors, -1);
        assignment.assigned_gt_ious.assign(total_anchors, 0.0f);
        assignment.assigned_gt_weights.assign(total_anchors, 0.0f);
        assignment.target_scores.assign(total_anchors * num_classes, 0.0f);
        assignment.num_classes = num_classes;
        assignment.num_pos = 0;
        assignment.num_neg = static_cast<int>(total_anchors);
    } else {
        std::vector<std::pair<float, float>> anchor_grid_pos(total_anchors);
        for (size_t ai = 0; ai < total_anchors; ++ai) {
            anchor_grid_pos[ai] = {anchor_pos[ai].anchor_x, anchor_pos[ai].anchor_y};
        }
        if (debug::show_all_debug() && pred_scores.size() > 5156) {
            print(MES::_inf, "[PRE-ASSIGN-DIAG] pred_scores.size={} pred_scores[5156][0]={:.8f} pred_boxes.size={} gt_boxes.size={}",
                  pred_scores.size(), pred_scores[5156][0], pred_boxes.size(), gt_boxes.size());
        }
        int adaptive_topk = std::min(13, 5 + (num_classes - 1) / 4);
        task_aligned_assigner assigner{target_assign_config(adaptive_topk,
            box_weight, cls_weight, dfl_weight)};
        assignment = assigner.assign(pred_boxes, gt_boxes, pred_scores, gt_classes, strides, anchor_grid_pos);
    }

    // === TAL 停滞检测 ===
    {
        static std::vector<int> prev_indices;
        static int stagnation_count = 0;
        int watchdog_threshold = std::max(50, num_classes * 3);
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
                    const_cast<aligned_vector<float>&>(raw_output)[i] += noise(rng);
                }
                stagnation_count = 0;
            }
        } else {
            stagnation_count = 0;
        }
        prev_indices = std::move(cur_indices);
    }

    int num_pos = assignment.num_pos;

    // === DIAG-TAL ===
    if (debug::show_all_debug()) {
        print(MES::_inf, "[DIAG-TAL] target_num={} num_pos={}/{} total_anchors={} pos_ratio={:.4f} topk={}",
               target_num, num_pos, total_anchors,
               static_cast<float>(num_pos) / std::max(1.0f, static_cast<float>(total_anchors)),
               target_num > 0 ? std::min(13, 5 + (num_classes - 1) / 4) : 0);

        if (target_num > 0) {
            std::vector<int> pos_per_gt(target_num, 0);
            for (size_t pi = 0; pi < total_anchors; ++pi) {
                if (assignment.assigned_gt_inds[pi] >= 0) {
                    int gt_idx = assignment.assigned_gt_inds[pi];
                    if (gt_idx >= 0 && gt_idx < target_num) pos_per_gt[gt_idx]++;
                }
            }
            for (int gi = 0; gi < target_num; ++gi) {
                float gt_cx = (gt_boxes[gi][0] + gt_boxes[gi][2]) * 0.5f;
                float gt_cy = (gt_boxes[gi][1] + gt_boxes[gi][3]) * 0.5f;
                float gt_w = gt_boxes[gi][2] - gt_boxes[gi][0];
                float gt_h = gt_boxes[gi][3] - gt_boxes[gi][1];
                print(MES::_inf, "  gt[{}]: cls={} center=({:.1f},{:.1f}) size=({:.1f},{:.1f}) pos_count={}",
                       gi, gt_classes[gi], gt_cx, gt_cy, gt_w, gt_h, pos_per_gt[gi]);
            }
        }

        int printed = 0;
        for (size_t pi = 0; pi < total_anchors && printed < 5; ++pi) {
            if (assignment.assigned_gt_inds[pi] >= 0) {
                int gt_idx = assignment.assigned_gt_inds[pi];
                print(MES::_inf, "  pos[{}]: anchor_idx={} gt={} cls={} iou={:.4f} wgt={:.6f}",
                       printed, pi, gt_idx, gt_classes[gt_idx],
                       assignment.assigned_gt_ious[pi],
                       assignment.assigned_gt_weights[pi]);
                printed++;
            }
        }

        if (num_pos > 0 && !pred_scores.empty()) {
            std::vector<float> max_scores;
            max_scores.reserve(pred_scores.size());
            for (const auto& ps : pred_scores) {
                float ms = 0.0f;
                for (float s : ps) ms = std::max(ms, s);
                max_scores.push_back(ms);
            }
            std::sort(max_scores.begin(), max_scores.end(), std::greater<float>());
            size_t n5 = std::min<size_t>(5, max_scores.size());
            print(MES::_inf, "  score_dist: top5=[");
            for (size_t i = 0; i < n5; ++i) {
                printf("%.4f%s", max_scores[i], (i + 1 < n5) ? "," : "");
            }
            printf("] median=%.4f min=%.4f max=%.4f\n",
                   max_scores[max_scores.size() / 2],
                   max_scores.empty() ? 0.0f : max_scores.back(),
                   max_scores.empty() ? 0.0f : max_scores[0]);
        }
    }

    // === 第二遍：损失计算 + 梯度写入 raw_output 布局 ===
    float target_scores_sum = assignment.raw_target_scores_sum;
    if (target_scores_sum < 1.0f) target_scores_sum = 1.0f;

    if (debug::show_all_debug()) {
        float gt_cx = target_num > 0 ? (gt_boxes[0][0]+gt_boxes[0][2])*0.5f : 0;
        float gt_cy = target_num > 0 ? (gt_boxes[0][1]+gt_boxes[0][3])*0.5f : 0;
        float gt_w = target_num > 0 ? gt_boxes[0][2]-gt_boxes[0][0] : 0;
        float gt_h = target_num > 0 ? gt_boxes[0][3]-gt_boxes[0][1] : 0;
        print(MES::_inf, "[TAA-CRIT] targets={} num_pos={}/{} tss={:.4f} gt0=({:.1f},{:.1f},{:.1f}x{:.1f})",
               target_num, num_pos, total_anchors, target_scores_sum,
               gt_cx, gt_cy, gt_w, gt_h);
    }

    if (debug::show_all_debug() && num_pos > 0) {
        float weight_sum = 0.0f;
        float max_w = 0.0f;
        int w_nz = 0;
        for (size_t i = 0; i < total_anchors; ++i) {
            if (assignment.assigned_gt_inds[i] >= 0) {
                float w = assignment.assigned_gt_weights[i];
                weight_sum += w;
                if (w > max_w) max_w = w;
                if (w > 0.0f) w_nz++;
            }
        }
        print(MES::_inf, "[LOSS-PRE-CALC] num_pos={} tss={:.6f} weight_sum={:.6f} max_w={:.8f} w_nz={}/{}",
              num_pos, target_scores_sum, weight_sum, max_w, w_nz, num_pos);
    }

    float inv_tss = 1.0f / std::max(target_scores_sum, 1.0f);
    float inv_anchors = 1.0f / std::max(static_cast<float>(total_anchors), 1.0f);
    float inv_neg = inv_anchors;

    float total_box_loss = 0.0f;
    float total_box_x_loss = 0.0f;
    float total_box_y_loss = 0.0f;
    float total_cls_loss = 0.0f;
    float total_neg_cls_loss = 0.0f;
    float total_dfl_loss = 0.0f;
    float dfl_ce_grad_sum = 0.0f, dfl_ce_grad_max = 0.0f; size_t dfl_ce_nz = 0;

    for (size_t i = 0; i < total_anchors; ++i) {
        const auto& ap = anchor_pos[i];
        const float* sd = safe_output.data() + ap.dfl_base_offset;
        int H = ap.height, W = ap.width;

        if (assignment.assigned_gt_inds[i] >= 0) {
            // ===== 正样本 =====
            int gt_idx = assignment.assigned_gt_inds[i];
            float taa_w = assignment.assigned_gt_weights[i];

            if (debug::show_all_debug()) {
                {
                    static bool loss_pos_diag_done = false;
                    if (!loss_pos_diag_done) {
                        print(MES::_inf, "[LOSS-POS-DIAG] anchor={} gt={} taa_w={:.10f} iou={:.6f}",
                              i, gt_idx, taa_w, assignment.assigned_gt_ious[i]);
                        if (i == static_cast<size_t>(num_pos > 0 ? 0 : -1)) loss_pos_diag_done = true;
                    }
                }
                {
                    static int pos_diag_count = 0;
                    if (pos_diag_count < 3) {
                        print(MES::_inf, "[LOSS-POS-DIAG] anchor={} gt={} taa_w={:.8f} iou={:.6f} pred=({:.1f},{:.1f},{:.1f},{:.1f}) gt=({:.1f},{:.1f},{:.1f},{:.1f})",
                              i, gt_idx, taa_w, assignment.assigned_gt_ious[i],
                              pred_boxes[i][0], pred_boxes[i][1], pred_boxes[i][2], pred_boxes[i][3],
                              gt_boxes[gt_idx][0], gt_boxes[gt_idx][1], gt_boxes[gt_idx][2], gt_boxes[gt_idx][3]);
                        pos_diag_count++;
                    }
                }
            }

            float gt_w = gt_boxes[gt_idx][2] - gt_boxes[gt_idx][0];
            float gt_h = gt_boxes[gt_idx][3] - gt_boxes[gt_idx][1];
            float wf = 1.0f;
            if (small_obj_cfg.enable_enhancement &&
                gt_w * gt_h < small_obj_cfg.small_threshold * small_obj_cfg.small_threshold) {
                wf = small_obj_cfg.small_weight_factor;
            }

            // CIoU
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

            float abs_gcx = std::abs(box_grad[0]);
            float abs_gcy = std::abs(box_grad[1]);
            float grad_sum = abs_gcx + abs_gcy + 1e-10f;
            total_box_x_loss += ciou_val * wf * taa_w * (abs_gcx / grad_sum);
            total_box_y_loss += ciou_val * wf * taa_w * (abs_gcy / grad_sum);

            // DFL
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

            if (debug::show_all_debug()) {
                {
                    static int dfl_diag_count = 0;
                    if (dfl_diag_count < 3) {
                        print(MES::_inf, "[DIAG-DFL] pos[{}]: anchor({},{}) ax={:.1f} ay={:.1f} stride={} | gt=({:.1f},{:.1f},{:.1f},{:.1f}) | tgt_off=[{:.3f},{:.3f},{:.3f},{:.3f}]",
                              dfl_diag_count, ap.w, ap.h, ap.anchor_x, ap.anchor_y, ap.stride,
                              gt_x1, gt_y1, gt_x2, gt_y2,
                              tgt_off[0], tgt_off[1], tgt_off[2], tgt_off[3]);
                        dfl_diag_count++;
                    }
                }
            }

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

                for (int k = 0; k < reg_max && k < 16; ++k) {
                    float ag = std::abs(dfl_grad[k]);
                    dfl_ce_grad_sum += ag;
                    if (ag > dfl_ce_grad_max) dfl_ce_grad_max = ag;
                    if (ag > 0.0f) dfl_ce_nz++;
                }

                float dgs = dfl_weight * wf * taa_w * inv_tss;
                if (debug::show_all_debug()) {
                    static int dfl_dgs_diag = 0;
                    if (dfl_dgs_diag < 3) {
                        print(MES::_inf, "[DFL-DGS] anchor={} reg_idx={} dfl_weight={:.4f} wf={:.4f} taa_w={:.8f} inv_tss={:.6f} dgs={:.10f} dfl_val={:.6f}",
                              i, reg_idx, dfl_weight, wf, taa_w, inv_tss, dgs, dfl_val);
                        dfl_dgs_diag++;
                    }
                }
                for (int k = 0; k < reg_max && k < 16; ++k) {
                    int idx = (reg_idx * reg_max + k) * H * W + ap.h * W + ap.w;
                    grad[ap.dfl_base_offset + idx] += dfl_grad[k] * dgs;
                }
            }

        }
        // BCE
        {
            int cls_base = reg_max * 4;
            bool is_pos = (assignment.assigned_gt_inds[i] >= 0);
            int gt_cls = is_pos ? gt_classes[assignment.assigned_gt_inds[i]] : -1;
            float taa_weight = assignment.assigned_gt_weights[i];

            for (int c = 0; c < num_classes; ++c) {
                int fm_idx = (cls_base + c) * H * W + ap.h * W + ap.w;
                float tval = (is_pos && c == gt_cls) ? 1.0f : 0.0f;
                float logit = sd[fm_idx];
                logit = std::max(-10.0f, std::min(10.0f, logit));
                float p = 1.0f / (1.0f + std::exp(-logit));
                if (is_pos && c == gt_cls) {
                    float cls_loss = -pos_weight * std::log(std::max(p, 1e-10f));
                    total_cls_loss += cls_loss * taa_weight;
                    grad[ap.dfl_base_offset + fm_idx] += pos_weight * (p - 1.0f) * cls_weight * inv_tss;
                } else {
                    float cls_loss = -std::log(std::max(1.0f - p, 1e-10f));
                    total_neg_cls_loss += cls_loss;
                    grad[ap.dfl_base_offset + fm_idx] += p * cls_weight * inv_neg;
                }
            }
        }
    }

    // 诊断：per-scale 统计
    if (debug::show_all_debug()) {
        std::vector<int> pos_per_scale(input_shapes.size(), 0);
        std::vector<size_t> grad_nz_per_scale(input_shapes.size(), 0);
        std::vector<float> grad_max_per_scale(input_shapes.size(), 0.0f);
        for (size_t i = 0; i < total_anchors; ++i) {
            if (assignment.assigned_gt_inds[i] >= 0) {
                int si = anchor_pos[i].scale_idx;
                if (si >= 0 && si < static_cast<int>(pos_per_scale.size()))
                    pos_per_scale[si]++;
            }
        }
        int out_ch_diag = reg_max * 4 + num_classes;
        for (size_t si = 0; si < input_shapes.size(); ++si) {
            int h = std::get<1>(input_shapes[si]);
            int w = std::get<2>(input_shapes[si]);
            size_t base = si * out_ch_diag * h * w;
            size_t sz = out_ch_diag * h * w;
            for (size_t j = base; j < base + sz && j < grad.size(); ++j) {
                float g = std::abs(grad[j]);
                if (g > 0.0f) grad_nz_per_scale[si]++;
                if (g > grad_max_per_scale[si]) grad_max_per_scale[si] = g;
            }
        }
        for (size_t si = 0; si < input_shapes.size(); ++si) {
            int h = std::get<1>(input_shapes[si]);
            int w = std::get<2>(input_shapes[si]);
            print(MES::_inf, "[SCALE-DIAG] scale{}: pos={}/{} grad_nz={}/{} grad_max={:.6f}",
                  si, pos_per_scale[si], h * w,
                  grad_nz_per_scale[si], out_ch_diag * h * w,
                  grad_max_per_scale[si]);
        }
    }

    for (size_t i = 0; i < grad.size(); ++i) {
        if (!std::isfinite(grad[i])) grad[i] = 0.0f;
    }

    total_box_loss = total_box_loss * inv_tss * box_weight;
    total_box_x_loss = total_box_x_loss * inv_tss * box_weight;
    total_box_y_loss = total_box_y_loss * inv_tss * box_weight;
    total_dfl_loss = total_dfl_loss * inv_tss * dfl_weight;
    total_cls_loss = (total_cls_loss * inv_tss + total_neg_cls_loss * inv_anchors) * cls_weight;

    if (debug::show_all_debug()) {
        float cls_grad_sum = 0.0f, cls_grad_max = 0.0f; size_t cls_nz = 0;
        size_t total_nz = 0; float total_grad_max = 0.0f;

        for (size_t idx = 0; idx < grad.size(); ++idx) {
            float g = std::abs(grad[idx]);
            if (g > 0.0f) total_nz++;
            if (g > total_grad_max) total_grad_max = g;
        }

        int out_ch_cls = reg_max * 4 + num_classes;
        for (size_t si = 0; si < input_shapes.size(); ++si) {
            int h = std::get<1>(input_shapes[si]);
            int w = std::get<2>(input_shapes[si]);
            int spatial = h * w;
            int box_dfl_ch = reg_max * 4;
            int cls_ch_val = num_classes;
            size_t base = static_cast<size_t>(si) * out_ch_cls * spatial;
            for (int c = 0; c < cls_ch_val && base + (box_dfl_ch + c) * spatial < grad.size(); ++c) {
                for (int s = 0; s < spatial; ++s) {
                    float g = std::abs(grad[base + (box_dfl_ch + c) * spatial + s]);
                    if (g > 0.0f) cls_nz++;
                    if (g > cls_grad_max) cls_grad_max = g;
                    cls_grad_sum += g;
                }
            }
        }

        print(MES::_inf, "[Grad Debug] cls: nz={} sum={:.4f} max={:.6f} | dfl_ce: nz={} sum={:.4f} max={:.6f} | total_nz={} max={:.6f}",
              cls_nz, cls_grad_sum, cls_grad_max,
              dfl_ce_nz, dfl_ce_grad_sum, dfl_ce_grad_max,
              total_nz, total_grad_max);
        print(MES::_inf, "[Loss Debug] box={:.6f} cls={:.6f} dfl={:.6f} total={:.6f} | num_pos={} total_anchors={}",
              total_box_loss, total_cls_loss, total_dfl_loss,
              total_box_loss + total_cls_loss + total_dfl_loss,
              num_pos, total_anchors);
    }

    if (out_box_loss) *out_box_loss = total_box_loss;
    if (out_cls_loss) *out_cls_loss = total_cls_loss;
    if (out_dfl_loss) *out_dfl_loss = total_dfl_loss;
    if (out_box_x_loss) *out_box_x_loss = total_box_x_loss;
    if (out_box_y_loss) *out_box_y_loss = total_box_y_loss;
    return total_box_loss + total_cls_loss + total_dfl_loss;
}

// ========== compute_yolov8_loss_batch_with_raw ==========

float detect_head::compute_yolov8_loss_batch_with_raw(
    const std::vector<aligned_vector<float>>& batch_raw_output,
    const std::vector<std::tuple<int, int, int>>& input_shapes,
    const std::vector<int>& strides,
    int num_classes,
    int reg_max,
    const std::vector<aligned_vector<float>>& batch_targets,
    float box_weight,
    float cls_weight,
    float dfl_weight,
    std::vector<aligned_vector<float>>& batch_grad,
    const small_object_config& small_obj_cfg,
    int actual_samples,
    float* out_box_loss,
    float* out_cls_loss,
    float* out_dfl_loss,
    float* out_box_x_loss,
    float* out_box_y_loss,
    float pos_weight
) {
    batch_grad.resize(batch_raw_output.size());
    float total_loss = 0.0f;
    float sum_box = 0.0f, sum_cls = 0.0f, sum_dfl = 0.0f;
    float sum_box_x = 0.0f, sum_box_y = 0.0f;
    const int n = static_cast<int>(batch_raw_output.size());

    for (int i = 0; i < n; ++i) {
        float b_loss = 0.0f, c_loss = 0.0f, d_loss = 0.0f;
        float bx_loss = 0.0f, by_loss = 0.0f;
        total_loss += compute_yolov8_loss_with_raw(
            batch_raw_output[i], input_shapes, strides,
            num_classes, reg_max, batch_targets[i],
            box_weight, cls_weight, dfl_weight,
            batch_grad[i], small_obj_cfg,
            &b_loss, &c_loss, &d_loss, &bx_loss, &by_loss,
            n,
            pos_weight
        );
        sum_box += b_loss;
        sum_cls += c_loss;
        sum_dfl += d_loss;
        sum_box_x += bx_loss;
        sum_box_y += by_loss;
    }
    const int denom = (actual_samples > 0) ? actual_samples : n;
    if (denom > 1) {
        float inv = 1.0f / static_cast<float>(denom);
        for (int i = 0; i < n; ++i) {
            for (float& g : batch_grad[i]) g *= inv;
        }
    }
    float inv = 1.0f / static_cast<float>(denom);
    if (out_box_loss) *out_box_loss = sum_box * inv;
    if (out_cls_loss) *out_cls_loss = sum_cls * inv;
    if (out_dfl_loss) *out_dfl_loss = sum_dfl * inv;
    if (out_box_x_loss) *out_box_x_loss = sum_box_x * inv;
    if (out_box_y_loss) *out_box_y_loss = sum_box_y * inv;
    return total_loss / static_cast<float>(denom);
}

// ========== decode_training_output ==========

void detect_head::decode_training_output(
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

    const int reg_channels = reg_max * 4;

    size_t total_anchors = 0;
    for (const auto& shape : input_shapes) {
        int height = std::get<1>(shape);
        int width = std::get<2>(shape);

        const int MAX_DIM = 2000;
        if (height > MAX_DIM || width > MAX_DIM || height <= 0 || width <= 0) {
            return;
        }

        total_anchors += static_cast<size_t>(height) * width;
    }

    const size_t MAX_TOTAL_ANCHORS = 1000000;
    if (total_anchors > MAX_TOTAL_ANCHORS) {
        return;
    }

    decoded_boxes.reserve(total_anchors * (4 + num_classes));

    size_t offset = 0;

    std::vector<float> dfl_probs(reg_max);
    std::vector<float> class_scores(num_classes);

    for (size_t scale_idx = 0; scale_idx < input_shapes.size(); ++scale_idx) {
        const auto& shape = input_shapes[scale_idx];
        int channels = std::get<0>(shape);
        int height = std::get<1>(shape);
        int width = std::get<2>(shape);
        int stride = strides[scale_idx];

        int scale_size = channels * height * width;

        if (offset + scale_size > raw_output.size()) {
            break;
        }

        const float* scale_data = raw_output.data() + offset;

        for (int h = 0; h < height; ++h) {
            for (int w = 0; w < width; ++w) {
                float pred_x = 0.0f, pred_y = 0.0f, pred_w = 0.0f, pred_h = 0.0f;

                for (int reg_idx = 0; reg_idx < 4; ++reg_idx) {
                    float max_val = -1e10f;
                    for (int k = 0; k < reg_max; ++k) {
                        int idx = (reg_idx * reg_max + k) * height * width + h * width + w;
                        max_val = std::max(max_val, scale_data[idx]);
                    }
                    float sum = 0.0f;

                    for (int k = 0; k < reg_max; ++k) {
                        int idx = (reg_idx * reg_max + k) * height * width + h * width + w;
                        dfl_probs[k] = std::exp(scale_data[idx] - max_val);
                        sum += dfl_probs[k];
                    }

                    float value = 0.0f;
                    for (int k = 0; k < reg_max; ++k) {
                        value += (dfl_probs[k] / sum) * k;
                    }

                    switch (reg_idx) {
                        case 0: pred_x = value; break;
                        case 1: pred_y = value; break;
                        case 2: pred_w = value; break;
                        case 3: pred_h = value; break;
                    }
                }

                float anchor_x = (w + 0.5f) * stride;
                float anchor_y = (h + 0.5f) * stride;
                float box_x = anchor_x - pred_x * stride;
                float box_y = anchor_y - pred_y * stride;
                float box_w = anchor_x + pred_w * stride;
                float box_h = anchor_y + pred_h * stride;

                for (int c = 0; c < num_classes; ++c) {
                    int idx = (reg_channels + c) * height * width + h * width + w;
                    class_scores[c] = scale_data[idx];
                }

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

// ========== decode_dfl_cpu ==========

void detect_head::decode_dfl_cpu(const aligned_vector<float>& fm,
                    int batch_idx, int h, int w,
                    int height, int width, int channels,
                    float& left, float& top,
                    float& right, float& bottom) {
    auto get_dfl_value = [&](int reg_idx) {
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

        float value = 0.0f;
        for (int i = 0; i < config_.reg_max; ++i) {
            value += (probs[i] / sum) * i;
        }

        return value;
    };

    left   = get_dfl_value(0);
    top    = get_dfl_value(1);
    right  = get_dfl_value(2);
    bottom = get_dfl_value(3);
}

} // namespace layers
} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI
