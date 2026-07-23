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
#include <cassert>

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
                 std::vector<float>& output, int batch_size,
                 int num_threads = 1) {
        if (backend_ == AI::network::gpu::compute_backend::GPU) {
            forward_gpu(input, output, batch_size);
        } else {
            forward_cpu(input, output, batch_size, num_threads);
        }
    }
    
    void forward_cpu(const std::vector<float>& input,
                     std::vector<float>& output, int batch_size,
                     int num_threads = 1) {
        assert(static_cast<int>(input.size()) == batch_size * in_channels_ * input_height_ * input_width_ &&
               "bottleneck forward_cpu: input.size() 不匹配");

        cv1_->forward(input, batch_size, num_threads);
        cv2_->forward(cv1_->output, batch_size, num_threads);
        output = cv2_->output;
        if (shortcut_ && in_channels_ == out_channels_) {
            for (size_t i = 0; i < output.size(); ++i) {
                output[i] += input[i];
            }
        }
    }

    /**
     * @deprecated 已废弃 - 线程安全前向接口已改用 DAG 模式
     *
     * 替代方案：使用 forward() 写入成员变量 output
     */
    [[deprecated("请使用 forward() 或 DAG 接口")]]
    void forward_to(const std::vector<float>& input, int batch_size,
                    std::vector<float>& output,
                    std::vector<float>& buf_cv1_out,
                    std::vector<float>& buf_cv1_col,
                    std::vector<float>& buf_cv2_col,
                    int num_threads = 1) {
        assert(static_cast<int>(input.size()) == batch_size * in_channels_ * input_height_ * input_width_ &&
               "bottleneck forward_to: input.size() 不匹配");
        cv1_->forward_to(input, batch_size, buf_cv1_out, buf_cv1_col, num_threads);
        cv2_->forward_to(buf_cv1_out, batch_size, output, buf_cv2_col, num_threads);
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
        assert(static_cast<int>(grad_output.size()) == batch_size * out_channels_ * input_height_ * input_width_ &&
               "bottleneck backward: grad_output.size() 不匹配");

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
    
    void update_weights_slice(float learning_rate, int slice_id, int total_slices) {
        cv1_->update_weights_slice(learning_rate, slice_id, total_slices);
        cv2_->update_weights_slice(learning_rate, slice_id, total_slices);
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
    
    // batch分片前向：只处理batch [b0, b1)，写入batch_output对应偏移
    // 线程安全：不同[b0,b1)写不相交内存区间
    void forward_batch_slice(const std::vector<float>& batch_input,
                             std::vector<float>& batch_output,
                             int batch_size, int b0, int b1,
                             int num_threads = 1) {
        assert(b0 >= 0 && b1 <= batch_size && b0 < b1 &&
               "c2f forward_batch_slice: 无效的batch范围");

        int hidden_channels = static_cast<int>(out_channels_ * expansion_);
        int spatial_size = input_height_ * input_width_;
        int block_bytes = hidden_channels * spatial_size;
        int slice_size = b1 - b0;

        // 诊断：打印实际分配尺寸
        print(MES::_inf, "[C2f] forward_batch_slice: batch_size={} H={} W={} in_ch={} out_ch={} "
              "hidden={} spatial={} block_bytes={} slice_sz={}",
              batch_size, input_height_, input_width_, in_channels_, out_channels_,
              hidden_channels, spatial_size, block_bytes, slice_size);

        // 提取子batch输入
        std::vector<float> sub_input(batch_input.data() + static_cast<size_t>(b0) * in_channels_ * spatial_size,
                                     batch_input.data() + static_cast<size_t>(b1) * in_channels_ * spatial_size);

        // CV1: 分割卷积（子batch）
        cv1_->forward(sub_input, slice_size, num_threads);

        // 分割为两部分
        std::vector<float> split_a(slice_size * block_bytes);
        std::vector<float> split_b(slice_size * block_bytes);

        for (int b = 0; b < slice_size; ++b) {
            const float* src = cv1_->output.data() + b * 2 * block_bytes;
            std::copy(src, src + block_bytes, split_a.data() + b * block_bytes);
            std::copy(src + block_bytes, src + 2 * block_bytes, split_b.data() + b * block_bytes);
        }

        // Bottleneck块处理
        std::vector<std::vector<float>> block_outputs;
        block_outputs.push_back(std::move(split_a));
        block_outputs.push_back(split_b);

        std::vector<float> current = block_outputs[1];
        for (auto& block : blocks_) {
            std::vector<float> block_out;
            block.forward(current, block_out, slice_size, num_threads);
            block_outputs.push_back(std::move(block_out));
            current = block_outputs.back();
        }

        // 拼接所有输出
        int concat_channels = (n_blocks_ + 2) * hidden_channels;
        std::vector<float> concat_out(slice_size * concat_channels * spatial_size);

        for (int b = 0; b < slice_size; ++b) {
            float* dst_base = concat_out.data() + b * concat_channels * spatial_size;
            for (size_t i = 0; i < block_outputs.size(); ++i) {
                const float* src = block_outputs[i].data() + b * block_bytes;
                std::copy(src, src + block_bytes, dst_base + i * block_bytes);
            }
        }

        // CV2: 合并（子batch）
        cv2_->forward(concat_out, slice_size, num_threads);

        // 写入batch_output对应偏移
        int out_offset = b0 * out_channels_ * spatial_size;
        std::copy(cv2_->output.begin(), cv2_->output.end(),
                  batch_output.begin() + out_offset);
    }

    void forward(const std::vector<float>& batch_input,
                 std::vector<float>& batch_output, int batch_size,
                 int num_threads = 1) {
        if (backend_ == AI::network::gpu::compute_backend::GPU) {
            forward_gpu(batch_input, batch_output, batch_size);
        } else {
            forward_cpu(batch_input, batch_output, batch_size, num_threads);
        }
    }
    
    void forward_cpu(const std::vector<float>& batch_input,
                     std::vector<float>& batch_output, int batch_size,
                     int num_threads = 1) {
        int hidden_channels = static_cast<int>(out_channels_ * expansion_);
        int spatial_size = input_height_ * input_width_;
        int block_bytes = hidden_channels * spatial_size;

        assert(static_cast<int>(batch_input.size()) == batch_size * in_channels_ * spatial_size &&
               "c2f forward_cpu: batch_input.size() 不匹配");

        input_ = batch_input;

        // CV1: 分割卷积（通道级并行）
        cv1_->forward(batch_input, batch_size, num_threads);

        // 分割为两部分（连续内存块拷贝）
        std::vector<float> split_a(batch_size * block_bytes);
        std::vector<float> split_b(batch_size * block_bytes);

        assert(static_cast<int>(cv1_->output.size()) >= batch_size * 2 * block_bytes &&
               "c2f forward_cpu: cv1_->output.size() < batch_size * 2 * block_bytes");

        for (int b = 0; b < batch_size; ++b) {
            const float* src = cv1_->output.data() + b * 2 * block_bytes;
            std::copy(src, src + block_bytes, split_a.data() + b * block_bytes);
            std::copy(src + block_bytes, src + 2 * block_bytes, split_b.data() + b * block_bytes);
        }

        // Bottleneck块处理
        std::vector<std::vector<float>> block_outputs;
        block_outputs.push_back(std::move(split_a));
        block_outputs.push_back(split_b);  // 不能move，concat循环需要访问

        std::vector<float> current = block_outputs[1];
        for (auto& block : blocks_) {
            std::vector<float> block_out;
            block.forward(current, block_out, batch_size, num_threads);
            block_outputs.push_back(std::move(block_out));
            current = block_outputs.back();
        }

        // 拼接所有输出（连续内存块拷贝）
        int concat_channels = (n_blocks_ + 2) * hidden_channels;
        concat_out_saved_.resize(batch_size * concat_channels * spatial_size);

        assert(static_cast<int>(block_outputs.size()) == static_cast<size_t>(n_blocks_ + 2) &&
               "c2f forward_cpu: block_outputs.size() != n_blocks_ + 2");
        for (size_t i = 0; i < block_outputs.size(); ++i) {
            assert(static_cast<int>(block_outputs[i].size()) == batch_size * block_bytes &&
                   "c2f forward_cpu: block_outputs[i].size() != batch_size * block_bytes");
        }

        for (int b = 0; b < batch_size; ++b) {
            float* dst_base = concat_out_saved_.data() + b * concat_channels * spatial_size;
            for (size_t i = 0; i < block_outputs.size(); ++i) {
                const float* src = block_outputs[i].data() + b * block_bytes;
                std::copy(src, src + block_bytes,
                         dst_base + i * block_bytes);
            }
        }

        // CV2: 合并（通道级并行）
        // 使用 concat_out_saved_（成员变量）而非局部变量，避免 dangling pointer
        cv2_->forward(concat_out_saved_, batch_size, num_threads);
        batch_output = cv2_->output;
    }

    /**
     * @deprecated 已废弃 - 线程安全前向接口已改用 DAG 模式
     *
     * 替代方案：使用 forward() 写入成员变量 output
     */
    [[deprecated("请使用 forward() 或 DAG 接口")]]
    void forward_to(const std::vector<float>& batch_input, int batch_size,
                    std::vector<float>& batch_output,
                    std::vector<float>& buf_cv1_out,
                    std::vector<float>& buf_cv1_col,
                    std::vector<float>& buf_cv2_col,
                    int num_threads = 1) {
        int hidden_channels = static_cast<int>(out_channels_ * expansion_);
        int spatial_size = input_height_ * input_width_;
        int block_bytes = hidden_channels * spatial_size;

        assert(static_cast<int>(batch_input.size()) == batch_size * in_channels_ * spatial_size &&
               "c2f forward_to: batch_input.size() 不匹配");

        // CV1: 分割卷积（线程安全）
        cv1_->forward_to(batch_input, batch_size, buf_cv1_out, buf_cv1_col, num_threads);

        // 分割为两部分（连续内存块拷贝）
        std::vector<float> split_a(batch_size * block_bytes);
        std::vector<float> split_b(batch_size * block_bytes);
        assert(static_cast<int>(buf_cv1_out.size()) >= batch_size * 2 * block_bytes &&
               "c2f forward_to: buf_cv1_out.size() < batch_size * 2 * block_bytes");
        for (int b = 0; b < batch_size; ++b) {
            const float* src = buf_cv1_out.data() + b * 2 * block_bytes;
            std::copy(src, src + block_bytes, split_a.data() + b * block_bytes);
            std::copy(src + block_bytes, src + 2 * block_bytes, split_b.data() + b * block_bytes);
        }

        // Bottleneck块处理（线程安全）
        std::vector<std::vector<float>> block_outputs;
        block_outputs.push_back(std::move(split_a));
        block_outputs.push_back(split_b);  // 不能move，concat循环需要访问

        std::vector<float> current = block_outputs[1];
        for (auto& block : blocks_) {
            std::vector<float> block_out;
            std::vector<float> b_buf_cv1_out, b_buf_cv1_col, b_buf_cv2_col;
            block.forward_to(current, batch_size, block_out,
                           b_buf_cv1_out, b_buf_cv1_col, b_buf_cv2_col, num_threads);
            block_outputs.push_back(std::move(block_out));
            current = block_outputs.back();
        }

        // 拼接所有输出（连续内存块拷贝）
        int concat_channels = (n_blocks_ + 2) * hidden_channels;
        std::vector<float> concat_out(batch_size * concat_channels * spatial_size);
        assert(static_cast<int>(block_outputs.size()) == static_cast<size_t>(n_blocks_ + 2) &&
               "c2f forward_to: block_outputs.size() != n_blocks_ + 2");
        for (int b = 0; b < batch_size; ++b) {
            float* dst_base = concat_out.data() + b * concat_channels * spatial_size;
            for (size_t i = 0; i < block_outputs.size(); ++i) {
                const float* src = block_outputs[i].data() + b * block_bytes;
                std::copy(src, src + block_bytes, dst_base + i * block_bytes);
            }
        }

        // CV2: 合并（线程安全）
        cv2_->forward_to(concat_out, batch_size, batch_output, buf_cv2_col, num_threads);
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
        int block_bytes = hidden_channels * spatial_size;

        // 1. cv2 反向传播: grad_output → grad_concat
        std::vector<float> grad_concat;
        cv2_->backward(grad_output, &grad_concat, batch_size);

        assert(static_cast<int>(grad_concat.size()) == batch_size * concat_channels * spatial_size &&
               "c2f backward: grad_concat.size() != batch_size * concat_channels * spatial_size");

        // 2. 将 grad_concat 分割成 (n_blocks_ + 2) 份（连续内存块拷贝）
        std::vector<float> grad_split_a(batch_size * block_bytes);
        std::vector<float> grad_split_b(batch_size * block_bytes);
        std::vector<std::vector<float>> grad_blocks(
            n_blocks_, std::vector<float>(batch_size * block_bytes));

        for (int b = 0; b < batch_size; ++b) {
            const float* src = grad_concat.data() + b * concat_channels * spatial_size;
            std::copy(src, src + block_bytes, grad_split_a.data() + b * block_bytes);
            std::copy(src + block_bytes, src + 2 * block_bytes, grad_split_b.data() + b * block_bytes);
            for (int bi = 0; bi < n_blocks_; ++bi) {
                std::copy(src + (bi + 2) * block_bytes,
                         src + (bi + 3) * block_bytes,
                         grad_blocks[bi].data() + b * block_bytes);
            }
        }

        // 3. Bottleneck 逐级反向传播（逆序）
        for (int bi = n_blocks_ - 1; bi >= 0; --bi) {
            std::vector<float> block_grad_input;
            blocks_[bi].backward(grad_blocks[bi], block_grad_input, batch_size);
            for (size_t i = 0; i < grad_split_b.size(); ++i) {
                grad_split_b[i] += block_grad_input[i];
            }
        }

        // 4. 合并 grad_split_a 和 grad_split_b → grad_cv1_output（连续内存块拷贝）
        std::vector<float> grad_cv1_output(batch_size * 2 * block_bytes);
        for (int b = 0; b < batch_size; ++b) {
            float* dst = grad_cv1_output.data() + b * 2 * block_bytes;
            const float* sa = grad_split_a.data() + b * block_bytes;
            const float* sb = grad_split_b.data() + b * block_bytes;
            std::copy(sa, sa + block_bytes, dst);
            std::copy(sb, sb + block_bytes, dst + block_bytes);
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
    
    void update_weights_slice(float learning_rate, int slice_id, int total_slices) {
        cv1_->update_weights_slice(learning_rate, slice_id, total_slices);
        for (auto& block : blocks_) {
            block.update_weights_slice(learning_rate, slice_id, total_slices);
        }
        cv2_->update_weights_slice(learning_rate, slice_id, total_slices);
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
    int get_output_height() const { return input_height_; }
    int get_output_width() const { return input_width_; }
    int get_n_blocks() const { return n_blocks_; }
    const float* get_cv1_weights() const { return cv1_->weights.data(); }
    
    // 公开成员，供 DAG 前向传播保存输入输出
    std::vector<float> input;
    std::vector<float> output;

    // 保存中间状态供反向传播使用
    // forward_cpu 中 concat_out 是局部变量，cv2_->forward 保存了其引用，
    // forward 返回后 concat_out 被销毁，cv2_->input 变成悬空指针。
    // 保存为成员变量供 backward 安全访问。
    std::vector<float> concat_out_saved_;

    // 保存内部 conv 层状态供 DAG 反向传播使用
    void save_internal_state_for_backward() {
        // concat_out_saved_ 已在 forward_cpu 中保存
        // cv2_->forward(concat_out, ...) 会设置 cv2_->input/output，
        // 但 concat_out 是局部变量。保存它供 backward 使用。
    }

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
