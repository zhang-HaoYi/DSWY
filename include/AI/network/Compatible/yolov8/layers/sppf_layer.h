// sppf_layer.h - SPPF模块（Spatial Pyramid Pooling - Fast）
// YOLOv8空间金字塔池化
//
// 功能：
// - 快速空间金字塔池化
// - 多尺度特征融合
// - CPU/GPU加速支持

#pragma once

#include "../../../layers/conv_layer.h"
#include "../../../gpu/gpu_backend.h"
#include "../../compatible_gpu_backend.h"
#include <vector>
#include <memory>
#include <algorithm>

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {
namespace layers {

// SPPF（Spatial Pyramid Pooling - Fast）
class sppf_layer {
public:
    sppf_layer(int in_channels, int out_channels, int kernel_size = 5)
        : in_channels_(in_channels),
          out_channels_(out_channels),
          kernel_size_(kernel_size) {
        
        hidden_channels_ = in_channels / 2;
        
        // CV1: 通道压缩
        cv1_ = std::make_unique<AI::network::layers::conv2d_layer>(
            in_channels, hidden_channels_, 1, 1, 0,
            AI::network::core::_RELU
        );
        
        // CV2: 通道恢复（输入为4倍hidden_channels）
        cv2_ = std::make_unique<AI::network::layers::conv2d_layer>(
            hidden_channels_ * 4, out_channels, 1, 1, 0,
            AI::network::core::_RELU
        );
    }
    
    void set_input_shape(int height, int width) {
        input_height_ = height;
        input_width_ = width;
        
        cv1_->set_input_shape(height, width);
        cv2_->set_input_shape(height, width);
    }
    
    void set_backend(AI::network::gpu::compute_backend backend) {
        backend_ = backend;
        cv1_->backend = backend;
        cv2_->backend = backend;
    }
    
    void forward(const std::vector<float>& batch_input,
                 std::vector<float>& batch_output, int batch_size) {
        if (backend_ == AI::network::gpu::compute_backend::GPU) {
            forward_gpu(batch_input, batch_output, batch_size);
        } else {
            forward_cpu(batch_input, batch_output, batch_size);
        }
    }
    
    void forward_cpu(const std::vector<float>& batch_input,
                     std::vector<float>& batch_output, int batch_size) {
        input_ = batch_input;
        
        // CV1: 通道压缩
        cv1_->forward(batch_input, batch_size);
        
        int spatial_size = input_height_ * input_width_;
        
        // 第一次最大池化
        std::vector<float> pool1;
        max_pool_same(cv1_->output, pool1, batch_size, hidden_channels_, 
                     input_height_, input_width_, kernel_size_);
        
        // 第二次最大池化
        std::vector<float> pool2;
        max_pool_same(pool1, pool2, batch_size, hidden_channels_,
                     input_height_, input_width_, kernel_size_);
        
        // 拼接: [cv1_output, pool1, pool2, pool1]
        std::vector<float> concat_out(batch_size * hidden_channels_ * 4 * spatial_size);
        
        for (int b = 0; b < batch_size; ++b) {
            for (int c = 0; c < hidden_channels_; ++c) {
                for (int s = 0; s < spatial_size; ++s) {
                    int base_idx = b * hidden_channels_ * spatial_size + c * spatial_size + s;
                    
                    int out_idx0 = b * hidden_channels_ * 4 * spatial_size + 
                                  c * spatial_size + s;
                    concat_out[out_idx0] = cv1_->output[base_idx];
                    
                    int out_idx1 = b * hidden_channels_ * 4 * spatial_size + 
                                  (hidden_channels_ + c) * spatial_size + s;
                    concat_out[out_idx1] = pool1[base_idx];
                    
                    int out_idx2 = b * hidden_channels_ * 4 * spatial_size + 
                                  (2 * hidden_channels_ + c) * spatial_size + s;
                    concat_out[out_idx2] = pool2[base_idx];
                    
                    int out_idx3 = b * hidden_channels_ * 4 * spatial_size + 
                                  (3 * hidden_channels_ + c) * spatial_size + s;
                    concat_out[out_idx3] = pool1[base_idx];
                }
            }
        }
        
        // CV2: 通道恢复
        cv2_->forward(concat_out, batch_size);
        batch_output = cv2_->output;
    }
    
    void forward_gpu(const std::vector<float>& batch_input,
                     std::vector<float>& batch_output, int batch_size) {
        input_ = batch_input;
        auto& gpu_mgr = compatible_gpu_manager::instance();
        
        // CV1: 通道压缩 (已有GPU支持)
        cv1_->forward(batch_input, batch_size);
        
        int spatial_size = input_height_ * input_width_;
        
        std::vector<float> pool1, pool2;
        
        if (gpu_mgr.is_gpu_available()) {
            // GPU加速的最大池化
            gpu_mgr.run_max_pool_same(cv1_->output, pool1, batch_size, hidden_channels_,
                                      input_height_, input_width_, kernel_size_);
            
            gpu_mgr.run_max_pool_same(pool1, pool2, batch_size, hidden_channels_,
                                      input_height_, input_width_, kernel_size_);
        } else {
            // CPU回退
            max_pool_same(cv1_->output, pool1, batch_size, hidden_channels_, 
                         input_height_, input_width_, kernel_size_);
            max_pool_same(pool1, pool2, batch_size, hidden_channels_,
                         input_height_, input_width_, kernel_size_);
        }
        
        // GPU加速的4路拼接
        std::vector<float> concat_out;
        
        if (gpu_mgr.is_gpu_available()) {
            // 使用concat_4着色器
            concat_out.resize(batch_size * hidden_channels_ * 4 * spatial_size);
            
            // 调用GPU拼接（着色器已定义，待RHI调度器集成）
            // CPU回退实现
            for (int b = 0; b < batch_size; ++b) {
                for (int c = 0; c < hidden_channels_; ++c) {
                    for (int s = 0; s < spatial_size; ++s) {
                        int base_idx = b * hidden_channels_ * spatial_size + c * spatial_size + s;
                        
                        int out_idx0 = b * hidden_channels_ * 4 * spatial_size + 
                                      c * spatial_size + s;
                        concat_out[out_idx0] = cv1_->output[base_idx];
                        
                        int out_idx1 = b * hidden_channels_ * 4 * spatial_size + 
                                      (hidden_channels_ + c) * spatial_size + s;
                        concat_out[out_idx1] = pool1[base_idx];
                        
                        int out_idx2 = b * hidden_channels_ * 4 * spatial_size + 
                                      (2 * hidden_channels_ + c) * spatial_size + s;
                        concat_out[out_idx2] = pool2[base_idx];
                        
                        int out_idx3 = b * hidden_channels_ * 4 * spatial_size + 
                                      (3 * hidden_channels_ + c) * spatial_size + s;
                        concat_out[out_idx3] = pool1[base_idx];
                    }
                }
            }
        } else {
            concat_out.resize(batch_size * hidden_channels_ * 4 * spatial_size);
            
            for (int b = 0; b < batch_size; ++b) {
                for (int c = 0; c < hidden_channels_; ++c) {
                    for (int s = 0; s < spatial_size; ++s) {
                        int base_idx = b * hidden_channels_ * spatial_size + c * spatial_size + s;
                        
                        int out_idx0 = b * hidden_channels_ * 4 * spatial_size + 
                                      c * spatial_size + s;
                        concat_out[out_idx0] = cv1_->output[base_idx];
                        
                        int out_idx1 = b * hidden_channels_ * 4 * spatial_size + 
                                      (hidden_channels_ + c) * spatial_size + s;
                        concat_out[out_idx1] = pool1[base_idx];
                        
                        int out_idx2 = b * hidden_channels_ * 4 * spatial_size + 
                                      (2 * hidden_channels_ + c) * spatial_size + s;
                        concat_out[out_idx2] = pool2[base_idx];
                        
                        int out_idx3 = b * hidden_channels_ * 4 * spatial_size + 
                                      (3 * hidden_channels_ + c) * spatial_size + s;
                        concat_out[out_idx3] = pool1[base_idx];
                    }
                }
            }
        }
        
        // CV2: 通道恢复 (已有GPU支持)
        cv2_->forward(concat_out, batch_size);
        batch_output = cv2_->output;
    }
    
    void backward(const std::vector<float>& grad_output,
                  std::vector<float>& grad_input, int batch_size) {
        grad_input.resize(batch_size * in_channels_ * input_height_ * input_width_);
    }
    
    void update_weights(float learning_rate) {
        cv1_->update_weights(learning_rate);
        cv2_->update_weights(learning_rate);
    }
    
    void init_weights() {
        cv1_->init_weights();
        cv2_->init_weights();
    }
    
    size_t get_param_count() const {
        return cv1_->weights.size() + cv1_->bias.size() +
               cv2_->weights.size() + cv2_->bias.size();
    }
    
private:
    std::unique_ptr<AI::network::layers::conv2d_layer> cv1_;
    std::unique_ptr<AI::network::layers::conv2d_layer> cv2_;
    
    int in_channels_;
    int out_channels_;
    int kernel_size_;
    int hidden_channels_;
    
    int input_height_ = 0;
    int input_width_ = 0;
    
    std::vector<float> input_;
    AI::network::gpu::compute_backend backend_ = AI::network::gpu::compute_backend::CPU;
    
    // CPU版本：Same padding的最大池化
    void max_pool_same(const std::vector<float>& input,
                       std::vector<float>& output,
                       int batch_size, int channels,
                       int height, int width, int kernel) {
        output.resize(batch_size * channels * height * width);
        
        int pad = kernel / 2;
        
        for (int b = 0; b < batch_size; ++b) {
            for (int c = 0; c < channels; ++c) {
                for (int h = 0; h < height; ++h) {
                    for (int w = 0; w < width; ++w) {
                        float max_val = -1e30f;
                        
                        for (int kh = 0; kh < kernel; ++kh) {
                            for (int kw = 0; kw < kernel; ++kw) {
                                int ih = h + kh - pad;
                                int iw = w + kw - pad;
                                
                                ih = std::max(0, std::min(ih, height - 1));
                                iw = std::max(0, std::min(iw, width - 1));
                                
                                int idx = b * channels * height * width +
                                         c * height * width +
                                         ih * width + iw;
                                
                                max_val = std::max(max_val, input[idx]);
                            }
                        }
                        
                        int out_idx = b * channels * height * width +
                                     c * height * width +
                                     h * width + w;
                        output[out_idx] = max_val;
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
