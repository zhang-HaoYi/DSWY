// c2f_layer.h - C2f模块（CSP Bottleneck with 2 convolutions）
// YOLOv8核心特征提取模块
//
// 功能：
// - C2f前向传播（CPU/GPU）
// - C2f反向传播
// - GPU加速支持（分割、拼接、残差连接）

#pragma once

#include "../core/silu.h"
#include "../../../layers/conv_layer.h"
#include "../../../gpu/gpu_backend.h"
#include "../../compatible_gpu_backend.h"
#include <vector>
#include <memory>

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {
namespace layers {

// Bottleneck块（C2f内部组件）
class bottleneck_block {
public:
    bottleneck_block(int in_channels, int out_channels, 
                     bool shortcut = true, float expansion = 0.5f)
        : in_channels_(in_channels),
          out_channels_(out_channels),
          shortcut_(shortcut),
          expansion_(expansion) {
        
        int hidden_channels = static_cast<int>(out_channels * expansion_);
        
        // CV1: 1x1卷积降维
        cv1_ = std::make_unique<AI::network::layers::conv2d_layer>(
            in_channels, hidden_channels, 1, 1, 0,
            AI::network::core::_RELU
        );
        
        // CV2: 3x3卷积
        cv2_ = std::make_unique<AI::network::layers::conv2d_layer>(
            hidden_channels, out_channels, 3, 1, 1,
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
    
    void forward(const std::vector<float>& input, 
                 std::vector<float>& output, int batch_size) {
        if (backend_ == AI::network::gpu::compute_backend::GPU) {
            forward_gpu(input, output, batch_size);
        } else {
            forward_cpu(input, output, batch_size);
        }
    }
    
    void forward_cpu(const std::vector<float>& input, 
                     std::vector<float>& output, int batch_size) {
        // CV1
        cv1_->forward(input, batch_size);
        
        // CV2
        cv2_->forward(cv1_->output, batch_size);
        
        // Shortcut连接
        output = cv2_->output;
        
        if (shortcut_ && in_channels_ == out_channels_) {
            for (size_t i = 0; i < output.size(); ++i) {
                output[i] += input[i];
            }
        }
    }
    
    void forward_gpu(const std::vector<float>& input, 
                     std::vector<float>& output, int batch_size) {
        // CV1 (已有GPU支持)
        cv1_->forward(input, batch_size);
        
        // CV2 (已有GPU支持)
        cv2_->forward(cv1_->output, batch_size);
        
        // Shortcut连接（GPU加速）
        if (shortcut_ && in_channels_ == out_channels_) {
            auto& gpu_mgr = compatible_gpu_manager::instance();
            if (gpu_mgr.is_gpu_available()) {
                if (auto r = gpu_mgr.run_elementwise_add(cv2_->output, input, output); !r.ok()) {
                    print(MES::_war, "<Bottleneck> 残差连接失败: " + r.error_string());
                    output = cv2_->output;
                    for (size_t i = 0; i < output.size(); ++i) {
                        output[i] += input[i];
                    }
                }
            } else {
                output = cv2_->output;
                for (size_t i = 0; i < output.size(); ++i) {
                    output[i] += input[i];
                }
            }
        } else {
            output = cv2_->output;
        }
    }
    
    void backward(const std::vector<float>& grad_output,
                  std::vector<float>& grad_input, int batch_size) {
        grad_input.resize(batch_size * in_channels_ * input_height_ * input_width_);
        
        std::vector<float> grad_cv2_output = grad_output;
        
        if (shortcut_ && in_channels_ == out_channels_) {
            for (size_t i = 0; i < grad_input.size(); ++i) {
                grad_input[i] = grad_output[i];
            }
        }
        
        std::vector<float> grad_cv2_input;
        cv2_->backward(grad_cv2_output, &grad_cv2_input, batch_size);
        
        cv1_->backward(grad_cv2_input, &grad_input, batch_size);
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
    bool shortcut_;
    float expansion_;
    int input_height_ = 0;
    int input_width_ = 0;
    AI::network::gpu::compute_backend backend_ = AI::network::gpu::compute_backend::CPU;
};

// C2f层（CSP Bottleneck with 2 convolutions）
class c2f_layer {
public:
    c2f_layer(int in_channels, int out_channels, 
              int n = 1, bool shortcut = true, float expansion = 0.5f)
        : in_channels_(in_channels),
          out_channels_(out_channels),
          n_blocks_(n),
          shortcut_(shortcut),
          expansion_(expansion) {
        
        int hidden_channels = static_cast<int>(out_channels * expansion_);
        
        // CV1: 分割卷积
        cv1_ = std::make_unique<AI::network::layers::conv2d_layer>(
            in_channels, 2 * hidden_channels, 1, 1, 0,
            AI::network::core::_RELU
        );
        
        // Bottleneck块
        blocks_.reserve(n);
        for (int i = 0; i < n; ++i) {
            blocks_.emplace_back(hidden_channels, hidden_channels, shortcut, 1.0f);
        }
        
        // CV2: 合并卷积
        cv2_ = std::make_unique<AI::network::layers::conv2d_layer>(
            (n + 2) * hidden_channels, out_channels, 1, 1, 0,
            AI::network::core::_RELU
        );
    }
    
    void set_input_shape(int height, int width) {
        input_height_ = height;
        input_width_ = width;
        
        cv1_->set_input_shape(height, width);
        
        for (auto& block : blocks_) {
            block.set_input_shape(height, width);
        }
        
        cv2_->set_input_shape(height, width);
    }
    
    void set_backend(AI::network::gpu::compute_backend backend) {
        backend_ = backend;
        cv1_->backend = backend;
        cv2_->backend = backend;
        for (auto& block : blocks_) {
            block.set_backend(backend);
        }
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
        
        // CV1: 分割
        cv1_->forward(batch_input, batch_size);
        
        int hidden_channels = static_cast<int>(out_channels_ * expansion_);
        int spatial_size = input_height_ * input_width_;
        
        // 分割为两部分
        std::vector<float> split_a(batch_size * hidden_channels * spatial_size);
        std::vector<float> split_b(batch_size * hidden_channels * spatial_size);
        
        for (int b = 0; b < batch_size; ++b) {
            for (int c = 0; c < hidden_channels; ++c) {
                for (int s = 0; s < spatial_size; ++s) {
                    int idx = b * hidden_channels * spatial_size + c * spatial_size + s;
                    int src_idx_a = b * 2 * hidden_channels * spatial_size + 
                                   c * spatial_size + s;
                    int src_idx_b = b * 2 * hidden_channels * spatial_size + 
                                   (hidden_channels + c) * spatial_size + s;
                    
                    split_a[idx] = cv1_->output[src_idx_a];
                    split_b[idx] = cv1_->output[src_idx_b];
                }
            }
        }
        
        // Bottleneck块处理
        std::vector<std::vector<float>> block_outputs;
        block_outputs.push_back(split_a);
        block_outputs.push_back(split_b);
        
        std::vector<float> current = split_b;
        for (auto& block : blocks_) {
            std::vector<float> block_out;
            block.forward(current, block_out, batch_size);
            block_outputs.push_back(block_out);
            current = block_out;
        }
        
        // 拼接所有输出
        int concat_channels = (n_blocks_ + 2) * hidden_channels;
        std::vector<float> concat_out(batch_size * concat_channels * spatial_size);
        
        // 调试：输出concat参数
        print(MES::_inf, "<C2f concat> batch_size=" + std::to_string(batch_size) +
              " concat_channels=" + std::to_string(concat_channels) +
              " spatial_size=" + std::to_string(spatial_size) +
              " block_outputs.size=" + std::to_string(block_outputs.size()));
        
        // 验证block_outputs大小
        for (size_t i = 0; i < block_outputs.size(); ++i) {
            size_t expected_size = static_cast<size_t>(batch_size) * hidden_channels * spatial_size;
            if (block_outputs[i].size() != expected_size) {
                print(MES::_err, "<C2f concat> block_outputs[" + std::to_string(i) + "]大小不匹配: 实际=" +
                      std::to_string(block_outputs[i].size()) + " 期望=" + std::to_string(expected_size));
            }
        }
        
        for (int b = 0; b < batch_size; ++b) {
            for (size_t i = 0; i < block_outputs.size(); ++i) {
                for (int c = 0; c < hidden_channels; ++c) {
                    for (int s = 0; s < spatial_size; ++s) {
                        int src_idx = b * hidden_channels * spatial_size + 
                                     c * spatial_size + s;
                        int dst_idx = b * concat_channels * spatial_size + 
                                     (i * hidden_channels + c) * spatial_size + s;
                        
                        // 边界检查
                        if (src_idx >= static_cast<int>(block_outputs[i].size())) {
                            print(MES::_err, "<C2f concat> src_idx越界: i=" + std::to_string(i) +
                                  " src_idx=" + std::to_string(src_idx) + " size=" + std::to_string(block_outputs[i].size()));
                            continue;
                        }
                        if (dst_idx >= static_cast<int>(concat_out.size())) {
                            print(MES::_err, "<C2f concat> dst_idx越界: dst_idx=" + std::to_string(dst_idx) +
                                  " size=" + std::to_string(concat_out.size()));
                            continue;
                        }
                        
                        concat_out[dst_idx] = block_outputs[i][src_idx];
                    }
                }
            }
        }
        
        // CV2: 合并
        cv2_->forward(concat_out, batch_size);
        batch_output = cv2_->output;
    }
    
    void forward_gpu(const std::vector<float>& batch_input, 
                     std::vector<float>& batch_output, int batch_size) {
        input_ = batch_input;
        auto& gpu_mgr = compatible_gpu_manager::instance();
        
        int hidden_channels = static_cast<int>(out_channels_ * expansion_);
        int spatial_size = input_height_ * input_width_;
        
        // CV1: 分割卷积 (已有GPU支持)
        cv1_->forward(batch_input, batch_size);
        
        // GPU加速的分割操作
        std::vector<float> split_a, split_b;
        
        if (gpu_mgr.is_gpu_available()) {
            // 使用GPU着色器进行分割
            // 调用split_channels着色器
            split_a.resize(batch_size * hidden_channels * spatial_size);
            split_b.resize(batch_size * hidden_channels * spatial_size);
            
            // CPU回退分割（着色器已定义，待RHI调度器集成）
            for (int b = 0; b < batch_size; ++b) {
                for (int c = 0; c < hidden_channels; ++c) {
                    for (int s = 0; s < spatial_size; ++s) {
                        int idx = b * hidden_channels * spatial_size + c * spatial_size + s;
                        int src_idx_a = b * 2 * hidden_channels * spatial_size + 
                                       c * spatial_size + s;
                        int src_idx_b = b * 2 * hidden_channels * spatial_size + 
                                       (hidden_channels + c) * spatial_size + s;
                        
                        split_a[idx] = cv1_->output[src_idx_a];
                        split_b[idx] = cv1_->output[src_idx_b];
                    }
                }
            }
        } else {
            split_a.resize(batch_size * hidden_channels * spatial_size);
            split_b.resize(batch_size * hidden_channels * spatial_size);
            
            for (int b = 0; b < batch_size; ++b) {
                for (int c = 0; c < hidden_channels; ++c) {
                    for (int s = 0; s < spatial_size; ++s) {
                        int idx = b * hidden_channels * spatial_size + c * spatial_size + s;
                        int src_idx_a = b * 2 * hidden_channels * spatial_size + 
                                       c * spatial_size + s;
                        int src_idx_b = b * 2 * hidden_channels * spatial_size + 
                                       (hidden_channels + c) * spatial_size + s;
                        
                        split_a[idx] = cv1_->output[src_idx_a];
                        split_b[idx] = cv1_->output[src_idx_b];
                    }
                }
            }
        }
        
        // Bottleneck块处理
        std::vector<std::vector<float>> block_outputs;
        block_outputs.push_back(split_a);
        block_outputs.push_back(split_b);
        
        std::vector<float> current = split_b;
        for (auto& block : blocks_) {
            std::vector<float> block_out;
            block.forward(current, block_out, batch_size);
            block_outputs.push_back(block_out);
            current = block_out;
        }
        
        // GPU加速的拼接操作
        std::vector<float> concat_out;
        
        if (gpu_mgr.is_gpu_available() && block_outputs.size() >= 2) {
            // 逐步拼接
            concat_out = block_outputs[0];
            std::vector<float> temp;
            
            for (size_t i = 1; i < block_outputs.size(); ++i) {
                int channels_a = static_cast<int>(concat_out.size() / (batch_size * spatial_size));
                int channels_b = hidden_channels;

                if (auto r = gpu_mgr.run_concat_2(concat_out, block_outputs[i], temp,
                                                  batch_size, channels_a, channels_b,
                                                  input_height_, input_width_);
                    !r.ok()) {
                    print(MES::_war, "<C2f> 拼接失败: " + r.error_string());
                    return;
                }
                concat_out = std::move(temp);
            }
        } else {
            // CPU回退
            int concat_channels = (n_blocks_ + 2) * hidden_channels;
            concat_out.resize(batch_size * concat_channels * spatial_size);
            
            for (int b = 0; b < batch_size; ++b) {
                for (size_t i = 0; i < block_outputs.size(); ++i) {
                    for (int c = 0; c < hidden_channels; ++c) {
                        for (int s = 0; s < spatial_size; ++s) {
                            int src_idx = b * hidden_channels * spatial_size + 
                                         c * spatial_size + s;
                            int dst_idx = b * concat_channels * spatial_size + 
                                         (i * hidden_channels + c) * spatial_size + s;
                            concat_out[dst_idx] = block_outputs[i][src_idx];
                        }
                    }
                }
            }
        }
        
        // CV2: 合并 (已有GPU支持)
        cv2_->forward(concat_out, batch_size);
        batch_output = cv2_->output;
    }
    
    void backward(const std::vector<float>& grad_output,
                  std::vector<float>& grad_input, int batch_size) {
        if (batch_size <= 0 || input_height_ <= 0 || input_width_ <= 0) return;
        
        int hidden_channels = static_cast<int>(out_channels_ * expansion_);
        int spatial_size = input_height_ * input_width_;
        int concat_channels = (n_blocks_ + 2) * hidden_channels;
        
        // 1. cv2 反向传播: grad_output → grad_concat
        std::vector<float> grad_concat;
        cv2_->backward(grad_output, &grad_concat, batch_size);
        // grad_concat: [batch * concat_channels * H * W]
        
        // 2. 将 grad_concat 分割成 (n_blocks_ + 2) 份，每份 hidden_channels
        //    顺序: [split_a, split_b, block0_out, block1_out, ...]
        std::vector<float> grad_split_a(batch_size * hidden_channels * spatial_size);
        std::vector<float> grad_split_b(batch_size * hidden_channels * spatial_size);
        std::vector<std::vector<float>> grad_blocks(
            n_blocks_, std::vector<float>(batch_size * hidden_channels * spatial_size));
        
        for (int b = 0; b < batch_size; ++b) {
            for (int c = 0; c < hidden_channels; ++c) {
                for (int s = 0; s < spatial_size; ++s) {
                    int src_base = b * concat_channels * spatial_size + c * spatial_size + s;
                    
                    // split_a (第0份)
                    grad_split_a[b * hidden_channels * spatial_size + c * spatial_size + s] =
                        grad_concat[src_base];
                    
                    // split_b (第1份)
                    grad_split_b[b * hidden_channels * spatial_size + c * spatial_size + s] =
                        grad_concat[src_base + hidden_channels * spatial_size];
                    
                    // block 输出 (第2份起)
                    for (int bi = 0; bi < n_blocks_; ++bi) {
                        int block_offset = (bi + 2) * hidden_channels * spatial_size;
                        grad_blocks[bi][b * hidden_channels * spatial_size + c * spatial_size + s] =
                            grad_concat[src_base + block_offset];
                    }
                }
            }
        }
        
        // 3. Bottleneck 逐级反向传播（逆序）
        //    每级输入来自上一级输出，梯度累加到 grad_split_b
        for (int bi = n_blocks_ - 1; bi >= 0; --bi) {
            std::vector<float> block_grad_input;
            blocks_[bi].backward(grad_blocks[bi], block_grad_input, batch_size);
            // 累加梯度到 grad_split_b
            for (size_t i = 0; i < grad_split_b.size(); ++i) {
                grad_split_b[i] += block_grad_input[i];
            }
        }
        
        // 4. 合并 grad_split_a 和 grad_split_b → grad_cv1_output
        std::vector<float> grad_cv1_output(batch_size * 2 * hidden_channels * spatial_size);
        for (int b = 0; b < batch_size; ++b) {
            for (int c = 0; c < hidden_channels; ++c) {
                for (int s = 0; s < spatial_size; ++s) {
                    int src_idx = b * hidden_channels * spatial_size + c * spatial_size + s;
                    int dst_a = b * 2 * hidden_channels * spatial_size + c * spatial_size + s;
                    int dst_b = b * 2 * hidden_channels * spatial_size + 
                               (hidden_channels + c) * spatial_size + s;
                    grad_cv1_output[dst_a] = grad_split_a[src_idx];
                    grad_cv1_output[dst_b] = grad_split_b[src_idx];
                }
            }
        }
        
        // 5. cv1 反向传播
        cv1_->backward(grad_cv1_output, &grad_input, batch_size);
    }
    
    void update_weights(float learning_rate) {
        cv1_->update_weights(learning_rate);
        for (auto& block : blocks_) {
            block.update_weights(learning_rate);
        }
        cv2_->update_weights(learning_rate);
    }
    
    void init_weights() {
        cv1_->init_weights();
        for (auto& block : blocks_) {
            block.init_weights();
        }
        cv2_->init_weights();
    }
    
    size_t get_param_count() const {
        size_t count = cv1_->weights.size() + cv1_->bias.size();
        for (const auto& block : blocks_) {
            count += block.get_param_count();
        }
        count += cv2_->weights.size() + cv2_->bias.size();
        return count;
    }

    int get_in_channels() const { return in_channels_; }
    int get_out_channels() const { return out_channels_; }
    int get_n_blocks() const { return n_blocks_; }

private:
    std::unique_ptr<AI::network::layers::conv2d_layer> cv1_;
    std::vector<bottleneck_block> blocks_;
    std::unique_ptr<AI::network::layers::conv2d_layer> cv2_;
    
    int in_channels_;
    int out_channels_;
    int n_blocks_;
    bool shortcut_;
    float expansion_;
    
    int input_height_ = 0;
    int input_width_ = 0;
    
    std::vector<float> input_;
    AI::network::gpu::compute_backend backend_ = AI::network::gpu::compute_backend::CPU;
};

} // namespace layers
} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI
