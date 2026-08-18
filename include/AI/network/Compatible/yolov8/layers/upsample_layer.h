// upsample_layer.h - 上采样层
// YOLOv8特征图上采样
//
// 功能：
// - 最近邻插值
// - 双线性插值
// - CPU/GPU实现

#pragma once

#include "../../../gpu/gpu_backend.h"
#include "../../../core/aligned_allocator.h"
#include <vector>
#include <algorithm>

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {
namespace layers {

template<typename T>
using aligned_vector = AI::network::core::aligned_vector<T>;

// 上采样模式
enum class upsample_mode {
    NEAREST,    // 最近邻插值
    BILINEAR    // 双线性插值
};

class upsample_layer {
public:
    upsample_layer(int scale_factor = 2, 
                   upsample_mode mode = upsample_mode::NEAREST)
        : scale_factor_(scale_factor), mode_(mode) {}
    
    void set_input_shape(int channels, int height, int width) {
        channels_ = channels;
        input_height_ = height;
        input_width_ = width;
        output_height_ = height * scale_factor_;
        output_width_ = width * scale_factor_;
    }
    
    // batch分片前向：只处理batch [b0, b1)，写入batch_output对应偏移
    // 线程安全：不同[b0,b1)写不相交内存区间
    void forward_batch_slice(const aligned_vector<float>& batch_input,
                             aligned_vector<float>& batch_output,
                             int batch_size, int b0, int b1) {
        assert(b0 >= 0 && b1 <= batch_size && b0 < b1 &&
               "upsample forward_batch_slice: 无效的batch范围");
        int slice_size = b1 - b0;
        int in_spatial = input_height_ * input_width_;
        int out_spatial = output_height_ * output_width_;

        const float* in_ptr = batch_input.data() + static_cast<size_t>(b0) * channels_ * in_spatial;
        float* out_ptr = batch_output.data() + static_cast<size_t>(b0) * channels_ * out_spatial;

        switch (mode_) {
            case upsample_mode::NEAREST:
                nearest_cpu(in_ptr, out_ptr, slice_size);
                break;
            case upsample_mode::BILINEAR:
                bilinear_cpu(in_ptr, out_ptr, slice_size);
                break;
        }
    }

    void forward(const aligned_vector<float>& batch_input,
                 aligned_vector<float>& batch_output, int batch_size) {
        input_ = batch_input;
        int output_size = batch_size * channels_ * output_height_ * output_width_;
        batch_output.resize(output_size);
        switch (mode_) {
            case upsample_mode::NEAREST:
                nearest_cpu(batch_input.data(), batch_output.data(), batch_size);
                break;
            case upsample_mode::BILINEAR:
                bilinear_cpu(batch_input.data(), batch_output.data(), batch_size);
                break;
        }
        output_ = batch_output;
    }

    /**
     * @deprecated 已废弃 - 线程安全前向接口已改用 DAG 模式
     *
     * 替代方案：使用 forward() 写入成员变量 output_
     */
    [[deprecated("请使用 forward() 或 DAG 接口")]]
    void forward_to(const aligned_vector<float>& batch_input,
                    aligned_vector<float>& batch_output, int batch_size) {
        int output_size = batch_size * channels_ * output_height_ * output_width_;
        batch_output.resize(output_size);
        switch (mode_) {
            case upsample_mode::NEAREST:
                nearest_cpu(batch_input.data(), batch_output.data(), batch_size);
                break;
            case upsample_mode::BILINEAR:
                bilinear_cpu(batch_input.data(), batch_output.data(), batch_size);
                break;
        }
    }
    
    void backward(const aligned_vector<float>& grad_output,
                  aligned_vector<float>& grad_input, int batch_size) {
        // 空梯度保护：无消费者时跳过
        if (grad_output.empty()) {
            grad_input.assign(batch_size * channels_ * input_height_ * input_width_, 0.0f);
            return;
        }
        grad_input.resize(batch_size * channels_ * input_height_ * input_width_);
        
        switch (mode_) {
            case upsample_mode::NEAREST:
                backward_nearest(grad_output.data(), grad_input.data(), batch_size);
                break;
            case upsample_mode::BILINEAR:
                backward_bilinear(grad_output.data(), grad_input.data(), batch_size);
                break;
        }
    }
    
    int get_output_channels() const { return channels_; }
    int get_output_height() const { return output_height_; }
    int get_output_width() const { return output_width_; }
    int get_input_height() const { return input_height_; }
    int get_input_width() const { return input_width_; }
    int get_scale_factor() const { return scale_factor_; }
    
    // 获取输出形状
    std::tuple<int, int, int> get_output_shape() const {
        return {channels_, output_height_, output_width_};
    }
    
    // 获取输入形状
    std::tuple<int, int, int> get_input_shape() const {
        return {channels_, input_height_, input_width_};
    }
    
    // 公开成员，供 DAG 前向传播保存输入输出
    aligned_vector<float> input;
    aligned_vector<float> output;

private:
    int scale_factor_;
    upsample_mode mode_;
    
    int channels_ = 0;
    int input_height_ = 0;
    int input_width_ = 0;
    int output_height_ = 0;
    int output_width_ = 0;
    
    aligned_vector<float> input_;
    aligned_vector<float> output_;
    
    // 最近邻插值（CPU）
    void nearest_cpu(const float* input, float* output, int batch_size) {
        for (int b = 0; b < batch_size; ++b) {
            for (int c = 0; c < channels_; ++c) {
                for (int oh = 0; oh < output_height_; ++oh) {
                    for (int ow = 0; ow < output_width_; ++ow) {
                        int ih = oh / scale_factor_;
                        int iw = ow / scale_factor_;
                        
                        int in_idx = b * channels_ * input_height_ * input_width_ +
                                    c * input_height_ * input_width_ +
                                    ih * input_width_ + iw;
                        
                        int out_idx = b * channels_ * output_height_ * output_width_ +
                                     c * output_height_ * output_width_ +
                                     oh * output_width_ + ow;
                        
                        output[out_idx] = input[in_idx];
                    }
                }
            }
        }
    }
    
    // 双线性插值（CPU）
    void bilinear_cpu(const float* input, float* output, int batch_size) {
        for (int b = 0; b < batch_size; ++b) {
            for (int c = 0; c < channels_; ++c) {
                for (int oh = 0; oh < output_height_; ++oh) {
                    for (int ow = 0; ow < output_width_; ++ow) {
                        // 计算输入坐标（浮点）
                        float src_y = static_cast<float>(oh) / scale_factor_;
                        float src_x = static_cast<float>(ow) / scale_factor_;
                        
                        int y0 = static_cast<int>(src_y);
                        int x0 = static_cast<int>(src_x);
                        int y1 = std::min(y0 + 1, input_height_ - 1);
                        int x1 = std::min(x0 + 1, input_width_ - 1);
                        
                        float dy = src_y - y0;
                        float dx = src_x - x0;
                        
                        // 双线性插值
                        auto get_val = [&](int y, int x) {
                            return input[b * channels_ * input_height_ * input_width_ +
                                        c * input_height_ * input_width_ +
                                        y * input_width_ + x];
                        };
                        
                        float v00 = get_val(y0, x0);
                        float v01 = get_val(y0, x1);
                        float v10 = get_val(y1, x0);
                        float v11 = get_val(y1, x1);
                        
                        float val = (1.0f - dy) * (1.0f - dx) * v00 +
                                   (1.0f - dy) * dx * v01 +
                                   dy * (1.0f - dx) * v10 +
                                   dy * dx * v11;
                        
                        int out_idx = b * channels_ * output_height_ * output_width_ +
                                     c * output_height_ * output_width_ +
                                     oh * output_width_ + ow;
                        
                        output[out_idx] = val;
                    }
                }
            }
        }
    }
    
    // 最近邻插值反向
    void backward_nearest(const float* grad_output, float* grad_input, int batch_size) {
        std::fill(grad_input, grad_input + batch_size * channels_ * input_height_ * input_width_, 0.0f);
        
        for (int b = 0; b < batch_size; ++b) {
            for (int c = 0; c < channels_; ++c) {
                for (int oh = 0; oh < output_height_; ++oh) {
                    for (int ow = 0; ow < output_width_; ++ow) {
                        int ih = oh / scale_factor_;
                        int iw = ow / scale_factor_;
                        
                        int in_idx = b * channels_ * input_height_ * input_width_ +
                                    c * input_height_ * input_width_ +
                                    ih * input_width_ + iw;
                        
                        int out_idx = b * channels_ * output_height_ * output_width_ +
                                     c * output_height_ * output_width_ +
                                     oh * output_width_ + ow;
                        
                        grad_input[in_idx] += grad_output[out_idx];
                    }
                }
            }
        }
    }
    
    // 双线性插值反向
    void backward_bilinear(const float* grad_output, float* grad_input, int batch_size) {
        std::fill(grad_input, grad_input + batch_size * channels_ * input_height_ * input_width_, 0.0f);
        
        for (int b = 0; b < batch_size; ++b) {
            for (int c = 0; c < channels_; ++c) {
                for (int oh = 0; oh < output_height_; ++oh) {
                    for (int ow = 0; ow < output_width_; ++ow) {
                        float src_y = static_cast<float>(oh) / scale_factor_;
                        float src_x = static_cast<float>(ow) / scale_factor_;
                        
                        int y0 = static_cast<int>(src_y);
                        int x0 = static_cast<int>(src_x);
                        int y1 = std::min(y0 + 1, input_height_ - 1);
                        int x1 = std::min(x0 + 1, input_width_ - 1);
                        
                        float dy = src_y - y0;
                        float dx = src_x - x0;
                        
                        int out_idx = b * channels_ * output_height_ * output_width_ +
                                     c * output_height_ * output_width_ +
                                     oh * output_width_ + ow;
                        
                        float grad = grad_output[out_idx];
                        
                        auto add_grad = [&](int y, int x, float w) {
                            int in_idx = b * channels_ * input_height_ * input_width_ +
                                        c * input_height_ * input_width_ +
                                        y * input_width_ + x;
                            grad_input[in_idx] += w * grad;
                        };
                        
                        add_grad(y0, x0, (1.0f - dy) * (1.0f - dx));
                        add_grad(y0, x1, (1.0f - dy) * dx);
                        add_grad(y1, x0, dy * (1.0f - dx));
                        add_grad(y1, x1, dy * dx);
                    }
                }
            }
        }
    }
};

} // namespace layers
} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI
