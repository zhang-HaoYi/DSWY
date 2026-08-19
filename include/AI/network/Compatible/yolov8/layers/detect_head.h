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
#include "../../../core/aligned_allocator.h"
#include <vector>
#include <memory>
#include <cmath>

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {
namespace layers {

template<typename T>
using aligned_vector = AI::network::core::aligned_vector<T>;

// 引入 task_aligned_assigner 到当前命名空间
using ::AI::network::compatible::yolov8::task_aligned_assigner;
using ::AI::network::compatible::yolov8::assign_result;

// 检测结果（xyxy格式）
struct detection {
    float x1, y1, x2, y2;   // 边界框坐标（xyxy格式）
    float confidence;        // 置信度
    int class_id;            // 类别ID
    std::vector<float> class_probs;  // 类别概率

    float cx() const { return (x1 + x2) * 0.5f; }
    float cy() const { return (y1 + y2) * 0.5f; }
    float w()  const { return x2 - x1; }
    float h()  const { return y2 - y1; }

    core::bbox_xyxy to_bbox_xyxy() const {
        core::bbox_xyxy box;
        box.x1 = x1; box.y1 = y1;
        box.x2 = x2; box.y2 = y2;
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

    // 后处理参数（推理时使用）
    float conf_threshold = 0.25f;  // 置信度阈值（官方 predict=0.25, val=0.001）
    float iou_threshold = 0.7f;    // NMS IoU 阈值（官方 0.7）
    int max_detections = 300;      // 最大检测数（Top-K，0=不限制）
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

    // 访问分类/回归卷积头权重（返回 scale 0 的权重，兼容旧接口）
    const std::vector<float>& cv2_weights() const { return cv2_w_.empty() ? empty_vec_ : cv2_w_[0]; }
    const std::vector<float>& cv3_weights() const { return cv3_w_.empty() ? empty_vec_ : cv3_w_[0]; }
    bool has_conv_heads() const { return conv_heads_initialized_; }

    // 按尺度访问分类/回归卷积头权重/偏置（GPU 1x1 GEMM 前向使用）
    const std::vector<float>& cv2_weights(int si) const { return cv2_w_[si]; }
    const std::vector<float>& cv2_bias(int si) const { return cv2_b_[si]; }
    const std::vector<float>& cv3_weights(int si) const { return cv3_w_[si]; }
    const std::vector<float>& cv3_bias(int si) const { return cv3_b_[si]; }
    size_t num_scales() const { return input_shapes_.size(); }
    // 保存前向输入供 backward 使用（在 prepare_fn 单线程中调用）
    void save_feature_maps(const std::vector<aligned_vector<float>>& maps) { saved_feature_maps_ = maps; }
    const std::vector<aligned_vector<float>>& get_saved_feature_maps() const { return saved_feature_maps_; }
    bool has_saved_feature_maps() const { return !saved_feature_maps_.empty(); }
    
    // 设置输入形状（多尺度）
    void set_input_shapes(
        const std::vector<std::tuple<int, int, int>>& shapes
    ) {
        input_shapes_ = shapes;
        init_conv_heads();
    }

    // 初始化分类/回归卷积头（标准 YOLOv8 架构）
    // cv2: 回归头 (1x1 conv, 无激活, 无BN) → reg_max*4 通道
    // cv3: 分类头 (1x1 conv, 无激活, 无BN) → num_classes 通道
    // 不使用 conv_layer，直接存储权重/偏置/梯度，避免 conv_layer 内部状态冲突
    void init_conv_heads() {
        if (input_shapes_.empty() || conv_heads_initialized_) return;
        int num_scales = static_cast<int>(input_shapes_.size());
        int reg_out = config_.reg_max * 4;
        int cls_out = config_.num_classes;

        cv2_w_.resize(num_scales);
        cv2_b_.resize(num_scales);
        cv2_gw_.resize(num_scales);
        cv2_gb_.resize(num_scales);
        cv3_w_.resize(num_scales);
        cv3_b_.resize(num_scales);
        cv3_gw_.resize(num_scales);
        cv3_gb_.resize(num_scales);

        for (int si = 0; si < num_scales; ++si) {
            int in_ch = std::get<0>(input_shapes_[si]);
            // cv2: [reg_out, in_ch]
            cv2_w_[si].resize(reg_out * in_ch);
            cv2_b_[si].resize(reg_out, 0.0f);
            cv2_gw_[si].resize(reg_out * in_ch, 0.0f);
            cv2_gb_[si].resize(reg_out, 0.0f);
            {
                float std_dev = std::sqrt(2.0f / in_ch);
                std::mt19937 rng(42 + si);
                std::normal_distribution<float> dist(0.0f, std_dev);
                for (float& w : cv2_w_[si]) w = dist(rng);
            }
            // cv3: [cls_out, in_ch]
            cv3_w_[si].resize(cls_out * in_ch);
            // YOLOv8 官方初始化：prior_prob=0.01 → sigmoid≈0.01
            // bias = -ln((1-0.01)/0.01) ≈ -4.595
            // 负样本 BCE ≈ -ln(0.99) ≈ 0.01，不会淹没正样本梯度
            float prior_prob = 0.01f;
            float cls_bias = -std::log((1.0f - prior_prob) / prior_prob);
            cv3_b_[si].resize(cls_out, cls_bias);
            cv3_gw_[si].resize(cls_out * in_ch, 0.0f);
            cv3_gb_[si].resize(cls_out, 0.0f);
            {
                float std_dev = std::sqrt(2.0f / in_ch);
                std::mt19937 rng(123 + si);
                std::normal_distribution<float> dist(0.0f, std_dev);
                for (float& w : cv3_w_[si]) w = dist(rng);
            }
        }
        conv_heads_initialized_ = true;
    }

    // 1x1 卷积前向：input[N,C_in,H,W] → output[N,C_out,H,W]
    // 权重布局: [C_out, C_in]，输出按 sample 拼接
    static void conv1x1_forward(
        const float* input, int N, int C_in, int H, int W,
        const float* weight, const float* bias, int C_out,
        float* output)
    {
        int spatial = H * W;
        // 对每个 sample: output[oc, h, w] = sum_ic(input[ic, h, w] * weight[oc, ic]) + bias[oc]
        // 即 output[N*C_out, spatial] = input[N*C_in, spatial] * weight^T[C_in, C_out]
        for (int n = 0; n < N; ++n) {
            const float* in_n = input + n * C_in * spatial;
            float* out_n = output + n * C_out * spatial;
            for (int oc = 0; oc < C_out; ++oc) {
                float b = bias ? bias[oc] : 0.0f;
                for (int s = 0; s < spatial; ++s) {
                    float sum = b;
                    for (int ic = 0; ic < C_in; ++ic) {
                        sum += in_n[ic * spatial + s] * weight[oc * C_in + ic];
                    }
                    out_n[oc * spatial + s] = sum;
                }
            }
        }
    }

    // 1x1 卷积反向：计算 d_weight 和 d_bias
    static void conv1x1_backward(
        const float* grad_output, int N, int C_in, int H, int W, int C_out,
        const float* input, const float* weight,
        float* grad_weight, float* grad_bias)
    {
        int spatial = H * W;
        if (grad_bias) {
            for (int oc = 0; oc < C_out; ++oc) {
                float sum = 0.0f;
                for (int n = 0; n < N; ++n) {
                    const float* g_n = grad_output + n * C_out * spatial + oc * spatial;
                    for (int s = 0; s < spatial; ++s) sum += g_n[s];
                }
                grad_bias[oc] += sum;
            }
        }
        if (grad_weight) {
            for (int oc = 0; oc < C_out; ++oc) {
                for (int ic = 0; ic < C_in; ++ic) {
                    float sum = 0.0f;
                    for (int n = 0; n < N; ++n) {
                        const float* g_n = grad_output + n * C_out * spatial + oc * spatial;
                        const float* in_n = input + n * C_in * spatial + ic * spatial;
                        for (int s = 0; s < spatial; ++s) sum += g_n[s] * in_n[s];
                    }
                    grad_weight[oc * C_in + ic] += sum;
                }
            }
        }
    }
    
    // batch分片前向（训练模式）：只处理batch [b0, b1)，拼接对应范围的特征图
    void forward_batch_slice(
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

    // anchor分片decode（推理模式）：解码anchor [a0, a1)范围内的DFL + 分类得分
    // total_anchors_per_batch: 单batch的总anchor数 = sum(H_i * W_i)
    // 输出: [anchor_count * (4 + num_classes)]，每个anchor输出 [x1,y1,x2,y2,cls0,cls1,...]
    void forward_decode_slice(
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

    // 前向传播（推理模式）
    // img_w/img_h: 输入图像尺寸，用于 NMS 前裁剪边界框到图像范围（与 Ultralytics 对齐）
    void forward_inference(
        const std::vector<aligned_vector<float>>& feature_maps,
        std::vector<detection>& detections,
        int batch_size,
        float conf_threshold = 0.25f,
        float iou_threshold = 0.45f,
        int img_w = 640,
        int img_h = 640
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
    
    void forward_inference_cpu(
        const std::vector<aligned_vector<float>>& feature_maps,
        std::vector<detection>& detections,
        int batch_size,
        float conf_threshold,
        float iou_threshold,
        int img_w = 640,
        int img_h = 640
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
        // 注意：img_w/img_h 是裁剪边界，推理时为 letterbox 尺寸（如 640x640）
        // 调用者负责在 NMS 后执行 letterbox 逆变换回到原图坐标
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

    void forward_inference_gpu(
        const std::vector<aligned_vector<float>>& feature_maps,
        std::vector<detection>& detections,
        int batch_size,
        float conf_threshold,
        float iou_threshold,
        int img_w = 640,
        int img_h = 640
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
    
    // 前向传播（训练模式）
    void forward_training(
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
    
    // 反向传播
    // grad_output 布局：per-sample [s0_scale0, s0_scale1, s0_scale2, s1_scale0, ...]
    // 每个 sample 的 raw output = concat([cv2(fm), cv3(fm)] for each scale)
    // 输出 grad_inputs[i] 布局：per-scale [batch/s0, batch/s1, batch/s2]
    void backward(const aligned_vector<float>& grad_output,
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
    
    // 获取配置
    const detect_config& get_config() const {
        return config_;
    }

    // 设置配置（用于运行时更新后处理参数）
    void set_config(const detect_config& cfg) {
        config_ = cfg;
    }

    // 获取输入形状（多尺度）
    const std::vector<std::tuple<int, int, int>>& get_input_shapes() const {
        return input_shapes_;
    }

    // ========== 权重管理方法（供 weight_update_dag 调用）==========

    void collect_parameters(std::vector<float>& out) const {
        for (size_t si = 0; si < cv2_w_.size(); ++si) {
            out.insert(out.end(), cv2_w_[si].begin(), cv2_w_[si].end());
            out.insert(out.end(), cv2_b_[si].begin(), cv2_b_[si].end());
            out.insert(out.end(), cv3_w_[si].begin(), cv3_w_[si].end());
            out.insert(out.end(), cv3_b_[si].begin(), cv3_b_[si].end());
        }
    }

    size_t get_total_param_count() const {
        size_t n = 0;
        for (size_t si = 0; si < cv2_w_.size(); ++si) {
            n += cv2_w_[si].size() + cv2_b_[si].size() + cv3_w_[si].size() + cv3_b_[si].size();
        }
        return n;
    }

    void apply_momentum_update(float learning_rate, float momentum, float weight_decay,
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

    float gradient_norm_sq() const {
        float n = 0.0f;
        for (size_t si = 0; si < cv2_gw_.size(); ++si) {
            for (float v : cv2_gw_[si]) n += v * v;
            for (float v : cv2_gb_[si]) n += v * v;
            for (float v : cv3_gw_[si]) n += v * v;
            for (float v : cv3_gb_[si]) n += v * v;
        }
        return n;
    }

    void scale_gradients(float scale) {
        for (size_t si = 0; si < cv2_gw_.size(); ++si) {
            for (float& v : cv2_gw_[si]) v *= scale;
            for (float& v : cv2_gb_[si]) v *= scale;
            for (float& v : cv3_gw_[si]) v *= scale;
            for (float& v : cv3_gb_[si]) v *= scale;
        }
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

        // === 完整 CIoU 梯度 ===
        // loss = 1 - IoU + d²/c² + αv
        // ∂loss/∂param = -∂IoU/∂param + ∂(d²/c²)/∂param + ∂(αv)/∂param

        // ---- Part 1: ∂IoU/∂param ----
        // IoU = inter / union, inter = inter_w * inter_h, union = p_area + t_area - inter
        float inv_union = 1.0f / std::max(union_area, eps);
        float iou_grad_factor = inv_union * inv_union;  // 1/union²

        // ∂inter/∂p_x1 = -inter_h (p_x1 < t_x1 时 inter_w 增大)
        // ∂union/∂p_x1 = -inter_h (p_area 减小, inter 增大, net = -inter_h)
        float diou_dpx1 = (p_x1 < t_x1) ? -inter_h : 0.0f;
        float diou_dpx2 = (p_x2 > t_x2) ?  inter_h : 0.0f;
        float diou_dpy1 = (p_y1 < t_y1) ? -inter_w : 0.0f;
        float diou_dpy2 = (p_y2 > t_y2) ?  inter_w : 0.0f;

        // chain rule xyxy → xywh
        float diou_dcx = diou_dpx1 + diou_dpx2;
        float diou_dcy = diou_dpy1 + diou_dpy2;
        float diou_dw = (diou_dpx2 - diou_dpx1) * 0.5f;
        float diou_dh = (diou_dpy2 - diou_dpy1) * 0.5f;

        // IoU 梯度 = -∂IoU/∂param (loss = 1 - IoU, 所以 ∂loss/∂param = -∂IoU/∂param)
        float giou_dcx = -diou_dcx * iou_grad_factor;
        float giou_dcy = -diou_dcy * iou_grad_factor;
        float giou_dw  = -diou_dw  * iou_grad_factor;
        float giou_dh  = -diou_dh  * iou_grad_factor;

        // ---- Part 2: ∂(d²/c²)/∂param ----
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

        // ---- 合成最终梯度（完整版，含 IoU 梯度）----
        // ∂loss/∂param = -∂IoU/∂param + ∂(d²/c²)/∂param + ∂(αv)/∂param
        grad[0] = giou_dcx + dd2c2_dcx;
        grad[1] = giou_dcy + dd2c2_dcy;
        grad[2] = giou_dw + dd2c2_dw + dav_dw;
        grad[3] = giou_dh + dd2c2_dh + dav_dh;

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
        // dloss/dx = alpha * p^gamma * [p - gamma * (1-p) * ln(1-p)]    (target=0)
        float g;
        if (target >= 0.5f) {
            // target = 1
            float log_p = std::log(p_safe);
            g = alpha * std::pow(1.0f - p, gamma) * (gamma * p * log_p + p - 1.0f);
        } else {
            // target = 0
            float log_q = std::log(q_safe);
            g = alpha * std::pow(p, gamma) * (p - gamma * (1.0f - p) * log_q);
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
        const small_object_config& small_obj_cfg = small_object_config(),
        float* out_box_loss = nullptr,
        float* out_cls_loss = nullptr,
        float* out_dfl_loss = nullptr,
        float* out_box_x_loss = nullptr,
        float* out_box_y_loss = nullptr,
        int batch_size = 1,
        float pos_weight = 1.0f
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
            // 数据集类别 ID 从1开始（1-indexed），模型期望0-indexed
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

        // 反归一化 GT 框到像素空间（targets 是 [0,1] 归一化坐标，pred_boxes 是像素坐标）
        // img_size = feature_map_width × stride（第一个 scale）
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
        std::vector<std::vector<float>> pred_scores;  // [num_anchor, num_classes] per-class sigmoid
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

        int out_ch = reg_max * 4 + num_classes;  // conv1x1 输出通道数
        size_t offset = 0;
        for (size_t si = 0; si < input_shapes.size(); ++si) {
            int height   = std::get<1>(input_shapes[si]);
            int width    = std::get<2>(input_shapes[si]);
            int stride   = strides[si];
            int scale_sz = out_ch * height * width;  // 使用输出通道数，不是输入通道数！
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
                    // per-class sigmoid scores（对齐官方 TAA：取 GT 类别对应的得分）
                    std::vector<float> cls_scores(num_classes);
                    for (int c = 0; c < num_classes; ++c) {
                        int idx = (reg_max * 4 + c) * height * width + h * width + w;
                        float raw_logit = sd[idx];
                        cls_scores[c] = 1.0f / (1.0f + std::exp(-raw_logit));
                        // 诊断：已移至 pred_scores 构建完成后统一打印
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

        // 诊断：打印关键anchor的score值
        if (debug::show_all_debug() && !pred_scores.empty()) {
            // 前5个anchor
            for (int k = 0; k < std::min(5, static_cast<int>(total_anchors)); ++k) {
                float max_s = 0;
                for (float s : pred_scores[k]) if (s > max_s) max_s = s;
                print(MES::_inf, "[SCORE-DIAG] anchor[{}] scores_size={} max_score={:.8f}",
                      k, pred_scores[k].size(), max_s);
            }
            // anchor 5156-5160（ALIGN-DIAG 显示 score=0 的位置）
            for (int k = 5156; k < std::min(5161, static_cast<int>(total_anchors)); ++k) {
                float max_s = 0;
                for (float s : pred_scores[k]) if (s > max_s) max_s = s;
                print(MES::_inf, "[SCORE-DIAG-5156] anchor[{}] scores_size={} max_score={:.8f} decoded=({:.1f},{:.1f},{:.1f},{:.1f})",
                      k, pred_scores[k].size(), max_s,
                      pred_boxes[k][0], pred_boxes[k][1], pred_boxes[k][2], pred_boxes[k][3]);
            }
        }

        // --- TaskAlignedAssigner 目标分配（对齐官方 Ultralytics） ---
        // 对齐官方：TAA 使用 anchor 网格 box 做 IoU + center 过滤，用 pred_scores 做对齐度
        // 解码后 pred_boxes 仅用于 CIoU loss 计算，不参与目标分配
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
            // 构建 anchor 网格位置（对齐官方 Ultralytics）
            // 官方 TAA: center 过滤用 anchor 网格位置，IoU/对齐度用解码后 pred box
            // anchor 网格位置 = (w*stride, h*stride)（grid 交点像素坐标）
            std::vector<std::pair<float, float>> anchor_grid_pos(total_anchors);
            for (size_t ai = 0; ai < total_anchors; ++ai) {
                anchor_grid_pos[ai] = {anchor_pos[ai].anchor_x, anchor_pos[ai].anchor_y};
            }
            // 诊断：确认传给assigner的pred_scores[5156]值
            if (debug::show_all_debug() && pred_scores.size() > 5156) {
                print(MES::_inf, "[PRE-ASSIGN-DIAG] pred_scores.size={} pred_scores[5156][0]={:.8f} pred_boxes.size={} gt_boxes.size={}",
                      pred_scores.size(), pred_scores[5156][0], pred_boxes.size(), gt_boxes.size());
            }
            // 自适应 topk：nc=1→5, nc=2→6, nc=5→7, nc=20→10, nc>=40→13
            int adaptive_topk = std::min(13, 5 + (num_classes - 1) / 4);
            task_aligned_assigner assigner{target_assign_config(adaptive_topk,
                box_weight, cls_weight, dfl_weight)};
            assignment = assigner.assign(pred_boxes, gt_boxes, pred_scores, gt_classes, strides, anchor_grid_pos);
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

        // === DIAG-TAL: 打印 TAL 目标分配详情 ===
        if (debug::show_all_debug()) {
            print(MES::_inf, "[DIAG-TAL] target_num={} num_pos={}/{} total_anchors={} pos_ratio={:.4f} topk={}",
                   target_num, num_pos, total_anchors,
                   static_cast<float>(num_pos) / std::max(1.0f, static_cast<float>(total_anchors)),
                   target_num > 0 ? std::min(13, 5 + (num_classes - 1) / 4) : 0);

            // 按GT统计正样本数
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

            // 打印前5个正样本详情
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

            // 打印对齐度分布（Top-5 vs 全局）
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

        // --- 第二遍：损失计算 + 梯度写入 raw_output 布局 ---
        // 对齐 Ultralytics YOLOv8：loss 和梯度均除以 target_scores_sum
        // Ultralytics: target_scores = 原始 score^α * iou^β（不归一化），sum ≈ batch_size × num_pos × avg_weight
        // 我们: target_scores_sum = 归一化权重和 = 1.0（太小），用 raw_target_scores_sum 替代
        float target_scores_sum = assignment.raw_target_scores_sum;  // 对齐 Ultralytics
        if (target_scores_sum < 1.0f) target_scores_sum = 1.0f;     // max(sum, 1)

        // === 诊断：TAA 分配结果 ===
        if (debug::show_all_debug()) {
            float gt_cx = target_num > 0 ? (gt_boxes[0][0]+gt_boxes[0][2])*0.5f : 0;
            float gt_cy = target_num > 0 ? (gt_boxes[0][1]+gt_boxes[0][3])*0.5f : 0;
            float gt_w = target_num > 0 ? gt_boxes[0][2]-gt_boxes[0][0] : 0;
            float gt_h = target_num > 0 ? gt_boxes[0][3]-gt_boxes[0][1] : 0;
            print(MES::_inf, "[TAA-CRIT] targets={} num_pos={}/{} tss={:.4f} gt0=({:.1f},{:.1f},{:.1f}x{:.1f})",
                   target_num, num_pos, total_anchors, target_scores_sum,
                   gt_cx, gt_cy, gt_w, gt_h);
        }

        // 关键诊断：确认正样本权重和box计算状态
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
        // 对齐官方 YOLOv8 归一化：loss /= target_scores_sum, 然后 loss *= batch_size
        // 净效果：每个样本的梯度 = grad / target_scores_sum（与 batch_size 无关）
        float inv_tss = 1.0f / std::max(target_scores_sum, 1.0f);
        float inv_anchors = 1.0f / std::max(static_cast<float>(total_anchors), 1.0f);
        // 负样本梯度归一化：对齐官方 YOLOv8 BCE
        // 官方: bce_loss.sum() / target_scores_sum（正样本） + bce_loss.sum() / total_anchors（负样本）
        // 负样本用 inv_anchors 防止 target_scores_sum 过小时梯度爆炸
        float inv_neg = inv_anchors;

        float total_box_loss = 0.0f;
        float total_box_x_loss = 0.0f;  // x方向 CIoU 贡献（|grad_cx| 归一化）
        float total_box_y_loss = 0.0f;  // y方向 CIoU 贡献（|grad_cy| 归一化）
        float total_cls_loss = 0.0f;      // 正样本 cls loss（归一化用 inv_tss）
        float total_neg_cls_loss = 0.0f;  // 负样本 cls loss（归一化用 1/total_anchors）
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

                // 诊断：打印正样本权重详情（仅首次调用）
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

                // x/y 方向 CIoU 贡献分解：按 |grad_cx| / (|grad_cx| + |grad_cy|) 分配
                float abs_gcx = std::abs(box_grad[0]);
                float abs_gcy = std::abs(box_grad[1]);
                float grad_sum = abs_gcx + abs_gcy + 1e-10f;
                total_box_x_loss += ciou_val * wf * taa_w * (abs_gcx / grad_sum);
                total_box_y_loss += ciou_val * wf * taa_w * (abs_gcy / grad_sum);

                // 对齐官方 YOLOv8：CIoU 梯度不传播到 DFL logits
                // 官方：DFL 只由 DFL CE loss 独立训练，CIoU 仅通过 loss 值影响整体优化方向
                // 之前的链式传播会导致 CIoU 和 DFL CE 梯度互相冲突，DFL 收敛极慢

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

                // DIAG: DFL target 详情（前3个正样本）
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
            // --- 3) BCE 分类损失（对齐官方 Ultralytics YOLOv8）---
            // 官方：正样本 target=1.0（one-hot），负样本 target=0.0
            // target_scores 仅用于加权正样本的 loss/梯度，不作为分类目标值
            {
                int cls_base = reg_max * 4;
                bool is_pos = (assignment.assigned_gt_inds[i] >= 0);
                int gt_cls = is_pos ? gt_classes[assignment.assigned_gt_inds[i]] : -1;
                float taa_weight = assignment.assigned_gt_weights[i];  // TAA 归一化权重

                for (int c = 0; c < num_classes; ++c) {
                    int fm_idx = (cls_base + c) * H * W + ap.h * W + ap.w;
                    // 分类目标值：正样本对应类=1.0，其余=0.0（one-hot）
                    float tval = (is_pos && c == gt_cls) ? 1.0f : 0.0f;
                    // BCE: L = -[pos_weight*t*log(σ) + (1-t)*log(1-σ)]
                    float logit = sd[fm_idx];
                    logit = std::max(-10.0f, std::min(10.0f, logit));  // clamp 防止 sigmoid 饱和
                    float p = 1.0f / (1.0f + std::exp(-logit));
                    if (is_pos && c == gt_cls) {
                        // 正样本：loss = -pos_weight * log(p)，grad = pos_weight * (p - 1)
                        float cls_loss = -pos_weight * std::log(std::max(p, 1e-10f));
                        total_cls_loss += cls_loss * taa_weight;
                        grad[ap.dfl_base_offset + fm_idx] += pos_weight * (p - 1.0f) * cls_weight * inv_tss;
                    } else {
                        // 负样本：loss = -log(1-p)，grad = p
                        float cls_loss = -std::log(std::max(1.0f - p, 1e-10f));
                        total_neg_cls_loss += cls_loss;
                        grad[ap.dfl_base_offset + fm_idx] += p * cls_weight * inv_neg;
                    }
                }
            }
        } // end for each anchor

        // === 诊断：每个尺度的正样本和梯度分布 ===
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
            int out_ch = reg_max * 4 + num_classes;
            for (size_t si = 0; si < input_shapes.size(); ++si) {
                int h = std::get<1>(input_shapes[si]);
                int w = std::get<2>(input_shapes[si]);
                size_t base = si * out_ch * h * w;
                size_t sz = out_ch * h * w;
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
                      grad_nz_per_scale[si], out_ch * h * w,
                      grad_max_per_scale[si]);
            }
        }

        // 防御：clamp 任何 inf/NaN 梯度，防止传播到整个网络
        for (size_t i = 0; i < grad.size(); ++i) {
            if (!std::isfinite(grad[i])) grad[i] = 0.0f;
        }

        // --- 归一化 loss 值（对齐 Ultralytics YOLOv8）---
        // box/dfl：仅正样本，除以 target_scores_sum（与官方一致）
        // cls：正样本除以 target_scores_sum，负样本除以 total_anchors（防止梯度放大）
        total_box_loss = total_box_loss * inv_tss * box_weight;
        total_box_x_loss = total_box_x_loss * inv_tss * box_weight;
        total_box_y_loss = total_box_y_loss * inv_tss * box_weight;
        total_dfl_loss = total_dfl_loss * inv_tss * dfl_weight;
        total_cls_loss = (total_cls_loss * inv_tss + total_neg_cls_loss * inv_anchors) * cls_weight;

        // === 诊断：打印 loss 各分量和梯度统计 ===
        if (debug::show_all_debug()) {
            float cls_grad_sum = 0.0f, cls_grad_max = 0.0f; size_t cls_nz = 0;
            size_t total_nz = 0; float total_grad_max = 0.0f;

            for (size_t idx = 0; idx < grad.size(); ++idx) {
                float g = std::abs(grad[idx]);
                if (g > 0.0f) total_nz++;
                if (g > total_grad_max) total_grad_max = g;
            }

            // cls 梯度统计（conv1x1 输出通道数为 reg_max*4 + num_classes）
            int out_ch = reg_max * 4 + num_classes;
            for (size_t si = 0; si < input_shapes.size(); ++si) {
                int h = std::get<1>(input_shapes[si]);
                int w = std::get<2>(input_shapes[si]);
                int spatial = h * w;
                int box_dfl_ch = reg_max * 4;
                int cls_ch = num_classes;
                size_t base = static_cast<size_t>(si) * out_ch * spatial;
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

        if (out_box_loss) *out_box_loss = total_box_loss;
        if (out_cls_loss) *out_cls_loss = total_cls_loss;
        if (out_dfl_loss) *out_dfl_loss = total_dfl_loss;
        if (out_box_x_loss) *out_box_x_loss = total_box_x_loss;
        if (out_box_y_loss) *out_box_y_loss = total_box_y_loss;
        return total_box_loss + total_cls_loss + total_dfl_loss;
    }

    // 批量版本：loss = Σ(per_sample_loss) / actual_samples
    // actual_samples: 实际加载的样本数（大批次尾部可能 < batch_raw_output.size()）
    static float compute_yolov8_loss_batch_with_raw(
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
        const small_object_config& small_obj_cfg = small_object_config(),
        int actual_samples = 0,
        float* out_box_loss = nullptr,
        float* out_cls_loss = nullptr,
        float* out_dfl_loss = nullptr,
        float* out_box_x_loss = nullptr,
        float* out_box_y_loss = nullptr,
        float pos_weight = 1.0f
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
                n,  // batch_size = 实际样本数
                pos_weight
            );
            sum_box += b_loss;
            sum_cls += c_loss;
            sum_dfl += d_loss;
            sum_box_x += bx_loss;
            sum_box_y += by_loss;
        }
        // 归一化：loss 和 grad 都除以实际加载样本数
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
                        float max_val = -1e10f;
                        for (int k = 0; k < reg_max; ++k) {
                            int idx = (reg_idx * reg_max + k) * height * width + h * width + w;
                            max_val = std::max(max_val, scale_data[idx]);
                        }
                        float sum = 0.0f;

                        // 数值稳定的 Softmax over DFL distribution
                        for (int k = 0; k < reg_max; ++k) {
                            int idx = (reg_idx * reg_max + k) * height * width + h * width + w;
                            dfl_probs[k] = std::exp(scale_data[idx] - max_val);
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
                    float anchor_x = (w + 0.5f) * stride;
                    float anchor_y = (h + 0.5f) * stride;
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
    std::vector<size_t> feature_map_sizes_;
    std::vector<float> training_output_;
    std::vector<aligned_vector<float>> saved_feature_maps_;  // 保存前向输入供 backward 使用
    AI::network::gpu::compute_backend backend_ = AI::network::gpu::compute_backend::CPU;

    // 标准 YOLOv8 分类/回归卷积头（每 scale 独立权重，因各 scale C_in 不同：256/512/1024）
    bool conv_heads_initialized_ = false;
    // 每 scale 独立的权重/偏置/梯度：cv2_w_[si] = [reg_max*4, in_ch_si], cv3_w_[si] = [num_classes, in_ch_si]
    std::vector<std::vector<float>> cv2_w_, cv2_b_, cv2_gw_, cv2_gb_;
    std::vector<std::vector<float>> cv3_w_, cv3_b_, cv3_gw_, cv3_gb_;
    static inline const std::vector<float> empty_vec_;  // 空权重的回退
    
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
    void decode_dfl_cpu(const aligned_vector<float>& fm,
                        int batch_idx, int h, int w,
                        int height, int width, int channels,
                        float& left, float& top,
                        float& right, float& bottom) {
        // DFL 输出语义：anchor 到四条边的距离（ltbr），与训练 loss 一致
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

        left   = get_dfl_value(0);
        top    = get_dfl_value(1);
        right  = get_dfl_value(2);
        bottom = get_dfl_value(3);
    }
};

} // namespace layers
} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI
