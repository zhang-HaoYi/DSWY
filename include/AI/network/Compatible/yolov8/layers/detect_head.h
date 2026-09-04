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
    );

    // anchor分片decode（推理模式）：解码anchor [a0, a1)范围内的DFL + 分类得分
    void forward_decode_slice(
        const std::vector<aligned_vector<float>>& feature_maps,
        aligned_vector<float>& decoded_output,
        int batch_size, int a0, int a1
    );

    // 前向传播（推理模式）
    void forward_inference(
        const std::vector<aligned_vector<float>>& feature_maps,
        std::vector<detection>& detections,
        int batch_size,
        float conf_threshold = 0.25f,
        float iou_threshold = 0.45f,
        int img_w = 640,
        int img_h = 640
    );
    
        void forward_inference_cpu(
        const std::vector<aligned_vector<float>>& feature_maps,
        std::vector<detection>& detections,
        int batch_size,
        float conf_threshold,
        float iou_threshold,
        int img_w = 640,
        int img_h = 640
    );


        void forward_inference_gpu(
        const std::vector<aligned_vector<float>>& feature_maps,
        std::vector<detection>& detections,
        int batch_size,
        float conf_threshold,
        float iou_threshold,
        int img_w = 640,
        int img_h = 640
    );

    
    // 前向传播（训练模式）
        void forward_training(
        const std::vector<aligned_vector<float>>& feature_maps,
        aligned_vector<float>& output,
        int batch_size
    );

    
    // 反向传播
    // grad_output 布局：per-sample [s0_scale0, s0_scale1, s0_scale2, s1_scale0, ...]
    // 每个 sample 的 raw output = concat([cv2(fm), cv3(fm)] for each scale)
    // 输出 grad_inputs[i] 布局：per-scale [batch/s0, batch/s1, batch/s2]
        void backward(const aligned_vector<float>& grad_output,
                  std::vector<aligned_vector<float>>& grad_inputs,
                  int batch_size);

    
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

    void collect_parameters(aligned_vector<float>& out) const {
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

    void load_parameters(const aligned_vector<float>& params, size_t& offset) {
        for (size_t si = 0; si < cv2_w_.size(); ++si) {
            auto copy_from = [&](std::vector<float>& dst, size_t n) {
                if (offset + n > params.size()) {
                    print(MES::_err, "<detect_head> load_parameters 越界");
                    return;
                }
                dst.assign(params.begin() + offset, params.begin() + offset + n);
                offset += n;
            };
            copy_from(cv2_w_[si], cv2_w_[si].size());
            copy_from(cv2_b_[si], cv2_b_[si].size());
            copy_from(cv3_w_[si], cv3_w_[si].size());
            copy_from(cv3_b_[si], cv3_b_[si].size());
        }
    }

        void apply_momentum_update(float learning_rate, float momentum, float weight_decay,
                               aligned_vector<float>& velocity_w, aligned_vector<float>& velocity_b);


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
    );

    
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
    );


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
    );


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
    );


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
    );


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
    );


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
                        float& right, float& bottom);

};

} // namespace layers
} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI
