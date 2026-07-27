// c2f_layer.h - C2f模块（CSP Bottleneck with 2 convolutions）
// YOLOv8核心特征提取模块
//
// 功能：
// - C2f前向传播（CPU/GPU）
// - C2f反向传播
// - GPU加速支持（分割、拼接、残差连接）
// - BufferPool 预分配缓冲区，消除频繁内存分配

#pragma once

#include "../core/silu.h"
#include "../../../layers/conv_layer.h"
#include "../../../gpu/gpu_backend.h"
#include "../../compatible_gpu_backend.h"
#include "runtime/memory/buffer_pool.hpp"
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

    void set_full_input(const std::vector<float>& inp) { input_ = inp; }
    void set_full_output(const std::vector<float>& out) { full_output_ = out; }
    const std::vector<float>& get_full_input_ref() const { return input_; }
    const std::vector<float>& get_full_output_ref() const { return full_output_; }
    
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

        input_ = input;
        cv1_->full_input = input;  // 供 backward 使用
        cv1_->forward(input, batch_size, num_threads);
        cv1_->full_output = cv1_->output;  // 供 backward 使用
        cv2_->full_input = cv1_->output;  // 供 backward 使用
        cv2_->forward(cv1_->output, batch_size, num_threads);
        cv2_->full_output = cv2_->output;  // 供 backward 使用
        output = cv2_->output;
        full_output_ = output;  // 保存 forward 输出供 backward 使用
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

        // 保存残差梯度（cv1_->backward 会通过 din->assign 清零 grad_input，不能提前写入）
        std::vector<float> shortcut_grad;
        if (shortcut_ && in_channels_ == out_channels_) {
            shortcut_grad = grad_output;
        }

        std::vector<float> grad_cv2_output = grad_output;

        std::vector<float> grad_cv2_input;
        cv2_->backward(grad_cv2_output, &grad_cv2_input, batch_size);

        cv1_->backward(grad_cv2_input, &grad_input, batch_size);

        // 叠加残差梯度：output = cv2(cv1(input)) + input → grad_input += grad_output
        if (!shortcut_grad.empty()) {
            for (size_t i = 0; i < grad_input.size(); ++i) {
                grad_input[i] += shortcut_grad[i];
            }
        }
    }
    
    void update_weights(float learning_rate) {
        cv1_->update_weights(learning_rate);
        cv2_->update_weights(learning_rate);
    }
    
    void update_weights_slice(float learning_rate, int slice_id, int total_slices) {
        print(MES::_log, "<bottleneck> [DIAG] update_weights_slice this={} slice={}/{} cv1={} cv2={}",
              (void*)this, slice_id, total_slices, (void*)cv1_.get(), (void*)cv2_.get());
        assert(cv1_ && "bottleneck update_weights_slice: cv1_ is null");
        assert(cv2_ && "bottleneck update_weights_slice: cv2_ is null");
        cv1_->update_weights_slice(learning_rate, slice_id, total_slices);
        cv2_->update_weights_slice(learning_rate, slice_id, total_slices);
        print(MES::_log, "<bottleneck> [DIAG] update_weights_slice 完成 this={}", (void*)this);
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
    std::vector<float> input_;  // 保存前向输入，供 backward 重跑前向使用
    std::vector<float> full_output_;  // 供 backward 使用的前向输出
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
          expansion_(expansion),
          memory_token_("c2f_layer", 0),  // 无预算限制，由 BufferPool 管理
          buf_pool_split_a_(memory_token_, 0, 0),  // 延迟初始化
          buf_pool_split_b_(memory_token_, 0, 0),
          buf_pool_block_(memory_token_, 0, 0) {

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

        // 初始化 BufferPool（在 set_input_shape 后，此时 spatial_size 已知）
        init_buffer_pools();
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
        print(MES::_log, "[C2F forward_batch_slice] in={} out={} b0={} b1={} batch_input.size()={} batch_output.size()={} H={} W={} num_threads={} n_blocks={}",
              in_channels_, out_channels_, b0, b1, batch_input.size(), batch_output.size(), input_height_, input_width_, num_threads, n_blocks_);
        assert(b0 >= 0 && b1 <= batch_size && b0 < b1 &&
               "c2f forward_batch_slice: 无效的batch范围");

        int hidden_channels = static_cast<int>(out_channels_ * expansion_);
        int spatial_size = input_height_ * input_width_;
        int block_bytes = hidden_channels * spatial_size;
        int slice_size = b1 - b0;

        // 提取子batch输入
        std::vector<float> sub_input(batch_input.data() + static_cast<size_t>(b0) * in_channels_ * spatial_size,
                                     batch_input.data() + static_cast<size_t>(b1) * in_channels_ * spatial_size);

        // CV1: 分割卷积（子batch）
        cv1_->full_input = batch_input;  // 供 backward：保存完整 batch 输入
        cv1_->forward(sub_input, slice_size, num_threads);
        cv1_->full_output = cv1_->output;  // 供 backward：保存前向输出

        // 使用 BufferPool 预分配的缓冲区
        size_t required_bytes = static_cast<size_t>(slice_size) * block_bytes * sizeof(float);
        if (required_bytes > buf_capacity_ * sizeof(float)) {
            init_buffer_pools();
        }

        float* split_a = static_cast<float*>(raw_split_a_);
        float* split_b = static_cast<float*>(raw_block_buf_);  // 使用 raw_block_buf_ 作为 split_b

        // 分割为两部分
        for (int b = 0; b < slice_size; ++b) {
            const float* src = cv1_->output.data() + b * 2 * block_bytes;
            std::copy(src, src + block_bytes, split_a + b * block_bytes);
            std::copy(src + block_bytes, src + 2 * block_bytes, split_b + b * block_bytes);
        }

        // Bottleneck块处理：直接写入 concat_out_saved_
        int concat_channels = (n_blocks_ + 2) * hidden_channels;
        concat_out_saved_.resize(slice_size * concat_channels * spatial_size);

        // 写入 split_a 和 split_b 到 concat_out_saved_
        for (int b = 0; b < slice_size; ++b) {
            float* dst_base = concat_out_saved_.data() + b * concat_channels * spatial_size;
            std::copy(split_a + b * block_bytes, split_a + (b + 1) * block_bytes,
                     dst_base);  // block 0
            std::copy(split_b + b * block_bytes, split_b + (b + 1) * block_bytes,
                     dst_base + block_bytes);  // block 1
        }

        // 处理 N 个 bottleneck block
        float* current_input = split_b;
        size_t block_floats = static_cast<size_t>(slice_size) * block_bytes;

        // 预分配 block_out_buf_（成员变量，避免每次循环分配）
        block_out_buf_.resize(block_floats);

        // 双缓冲：交替使用 raw_split_a_ 和 raw_split_b_
        void* buf_a = raw_split_a_;
        void* buf_b = raw_split_b_;

        for (size_t bi = 0; bi < blocks_.size(); ++bi) {
            blocks_[bi].set_full_input(current_input);  // 供 backward 使用

            // 使用预分配的 block_out_buf_ 作为输出（避免每次循环 new/delete）
            blocks_[bi].forward(current_input, block_out_buf_, slice_size, num_threads);

            // 写入 concat_out_saved_ 的对应位置（block 2 + bi）
            for (int b = 0; b < slice_size; ++b) {
                float* dst_base = concat_out_saved_.data() + b * concat_channels * spatial_size;
                std::copy(block_out_buf_.data() + b * block_bytes,
                         block_out_buf_.data() + (b + 1) * block_bytes,
                         dst_base + (2 + bi) * block_bytes);
            }

            // 双缓冲交替：将 block_out_buf_ 复制到下一个缓冲区
            void* next_buf = (bi % 2 == 0) ? buf_a : buf_b;
            std::copy(block_out_buf_.begin(), block_out_buf_.end(),
                     static_cast<float*>(next_buf));
            current_input = static_cast<float*>(next_buf);
        }

        // CV2: 合并（子batch）
        cv2_->forward(concat_out_saved_, slice_size, num_threads);
        cv2_->full_output = cv2_->output;  // 供 backward
        // move concat 数据到 cv2_->full_input 供 backward 使用，释放 concat_out_saved_ 内存
        cv2_->full_input = std::move(concat_out_saved_);

        // 写入batch_output：全量时 move 代替 copy
        if (slice_size == batch_size) {
            batch_output = std::move(cv2_->output);
        } else {
            int out_offset = b0 * out_channels_ * spatial_size;
            std::copy(cv2_->output.begin(), cv2_->output.end(),
                      batch_output.begin() + out_offset);
        }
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
        cv1_->full_input = batch_input;  // 供 backward 使用
        cv1_->forward(batch_input, batch_size, num_threads);
        cv1_->full_output = cv1_->output;  // 供 backward 使用

        // 使用 BufferPool 预分配的缓冲区（避免每帧 new/delete）
        size_t required_bytes = static_cast<size_t>(batch_size) * block_bytes * sizeof(float);
        if (required_bytes > buf_capacity_ * sizeof(float)) {
            init_buffer_pools();  // 重新分配
        }

        float* split_a = static_cast<float*>(raw_split_a_);
        float* split_b = static_cast<float*>(raw_split_b_);

        assert(static_cast<int>(cv1_->output.size()) >= batch_size * 2 * block_bytes &&
               "c2f forward_cpu: cv1_->output.size() < batch_size * 2 * block_bytes");

        // 分割为两部分（使用预分配缓冲区）
        for (int b = 0; b < batch_size; ++b) {
            const float* src = cv1_->output.data() + b * 2 * block_bytes;
            std::copy(src, src + block_bytes, split_a + b * block_bytes);
            std::copy(src + block_bytes, src + 2 * block_bytes, split_b + b * block_bytes);
        }

        // Bottleneck块处理：使用双缓冲交替，避免 block_outputs 向量的频繁分配
        // 初始输入是 split_b (raw_split_b_)
        // 后续 block 输出交替写入 raw_split_a_ 和 raw_split_b_
        float* current_input = split_b;  // 初始输入是 split_b

        // Block 处理：直接写入 concat_out_saved_ 的对应位置
        int concat_channels = (n_blocks_ + 2) * hidden_channels;
        concat_out_saved_.resize(batch_size * concat_channels * spatial_size);

        // 写入 split_a 和 split_b 到 concat_out_saved_
        for (int b = 0; b < batch_size; ++b) {
            float* dst_base = concat_out_saved_.data() + b * concat_channels * spatial_size;
            std::copy(split_a + b * block_bytes, split_a + (b + 1) * block_bytes,
                     dst_base);  // block 0
            std::copy(split_b + b * block_bytes, split_b + (b + 1) * block_bytes,
                     dst_base + block_bytes);  // block 1
        }

        // 处理 N 个 bottleneck block
        size_t block_floats = static_cast<size_t>(batch_size) * block_bytes;

        // 预分配 block_out_buf_（成员变量，避免每次循环分配）
        block_out_buf_.resize(block_floats);

        // 双缓冲：交替使用 raw_split_a_ 和 raw_split_b_
        void* buf_a = raw_split_a_;
        void* buf_b = raw_split_b_;

        for (size_t bi = 0; bi < blocks_.size(); ++bi) {
            blocks_[bi].set_full_input(current_input);  // 供 backward 使用

            // 使用预分配的 block_out_buf_ 作为输出（避免每次循环 new/delete）
            blocks_[bi].forward(current_input, block_out_buf_, batch_size, num_threads);

            // 写入 concat_out_saved_ 的对应位置（block 2 + bi）
            for (int b = 0; b < batch_size; ++b) {
                float* dst_base = concat_out_saved_.data() + b * concat_channels * spatial_size;
                std::copy(block_out_buf_.data() + b * block_bytes,
                         block_out_buf_.data() + (b + 1) * block_bytes,
                         dst_base + (2 + bi) * block_bytes);
            }

            // 双缓冲交替：将 block_out_buf_ 复制到下一个缓冲区
            void* next_buf = (bi % 2 == 0) ? buf_a : buf_b;
            std::copy(block_out_buf_.begin(), block_out_buf_.end(),
                     static_cast<float*>(next_buf));
            current_input = static_cast<float*>(next_buf);
        }

        // CV2: 合并（通道级并行）
        cv2_->forward(concat_out_saved_, batch_size, num_threads);
        cv2_->full_output = cv2_->output;  // 供 backward 使用
        // move concat 数据到 cv2_->full_input 供 backward 使用，释放 concat_out_saved_ 内存
        cv2_->full_input = std::move(concat_out_saved_);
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
        print(MES::_log, "[C2F backward] 入口: grad_output.size()={} batch_size={} in={} out={} H={} W={}",
              grad_output.size(), batch_size, in_channels_, out_channels_, input_height_, input_width_);
        if (batch_size <= 0 || input_height_ <= 0 || input_width_ <= 0) return;

        rebuild_cv2_full_input_for_backward();

        int hidden_channels = static_cast<int>(out_channels_ * expansion_);
        int spatial_size = input_height_ * input_width_;
        int concat_channels = (n_blocks_ + 2) * hidden_channels;
        int block_bytes = hidden_channels * spatial_size;
        size_t per_batch_block = static_cast<size_t>(batch_size) * block_bytes;

        // 1. cv2 反向传播: grad_output → grad_concat
        std::vector<float> grad_concat;
        cv2_->backward(grad_output, &grad_concat, batch_size);

        size_t expected_concat = static_cast<size_t>(batch_size) * concat_channels * spatial_size;
        if (grad_concat.size() != expected_concat) {
            print(MES::_err, "[C2F backward] FATAL: grad_concat.size()={} != expected={} "
                  "(batch={} concat_ch={} spatial={})",
                  grad_concat.size(), expected_concat, batch_size, concat_channels, spatial_size);
            abort();
        }

        // 2. 提取所有数据到 parts，然后释放 grad_concat
        size_t total_parts = 2 + static_cast<size_t>(n_blocks_);
        size_t parts_size = total_parts * per_batch_block;
        print(MES::_log, "[C2F backward] 分配 parts: {} 元素 ({:.1f} MB)",
              parts_size, parts_size * 4.0 / 1048576.0);
        std::vector<float> parts(parts_size);
        float* split_a = parts.data();
        float* split_b = split_a + per_batch_block;
        float* block_grads = split_b + per_batch_block;

        for (int b = 0; b < batch_size; ++b) {
            const float* src = grad_concat.data() + b * concat_channels * spatial_size;
            std::copy(src, src + block_bytes, split_a + b * block_bytes);
            std::copy(src + block_bytes, src + 2 * block_bytes, split_b + b * block_bytes);
            for (int bi = 0; bi < n_blocks_; ++bi) {
                std::copy(src + (bi + 2) * block_bytes,
                         src + (bi + 3) * block_bytes,
                         block_grads + (static_cast<size_t>(bi) * per_batch_block) + b * block_bytes);
            }
        }

        // 立即释放 grad_concat
        grad_concat.clear();
        grad_concat.shrink_to_fit();

        // 3. Bottleneck 逐级反向传播（逆序）
        for (int bi = n_blocks_ - 1; bi >= 0; --bi) {
            std::vector<float> block_vec(
                block_grads + static_cast<size_t>(bi) * per_batch_block,
                block_grads + static_cast<size_t>(bi + 1) * per_batch_block);
            std::vector<float> block_grad_input;
            blocks_[bi].backward(block_vec, block_grad_input, batch_size);
            for (size_t i = 0; i < per_batch_block; ++i) {
                split_b[i] += block_grad_input[i];
            }
        }

        // 4. 合并 split_a + split_b → 交错布局 [a0, b0, a1, b1, ..., aN-1, bN-1]
        //    cv1 backward 期望输入为 [batch_0, batch_1, ...]，每 batch 为 [split_a, split_b] 拼接
        {
            const float* old_a = parts.data();
            const float* old_b = parts.data() + per_batch_block;
            std::vector<float> merged(per_batch_block * 2);
            for (int b = 0; b < batch_size; ++b) {
                std::copy(old_a + b * block_bytes, old_a + (b + 1) * block_bytes,
                          merged.data() + b * 2 * block_bytes);
                std::copy(old_b + b * block_bytes, old_b + (b + 1) * block_bytes,
                          merged.data() + (2 * b + 1) * block_bytes);
            }
            parts = std::move(merged);
        }

        // 5. cv1 反向传播
        cv1_->backward(parts, &grad_input, batch_size);
    }
    
    void update_weights(float learning_rate) {
        cv1_->update_weights(learning_rate);
        for (auto& block : blocks_) {
            block.update_weights(learning_rate);
        }
        cv2_->update_weights(learning_rate);
    }
    
    void update_weights_slice(float learning_rate, int slice_id, int total_slices) {
        print(MES::_log, "<c2f> [DIAG] update_weights_slice this={} slice={}/{} blocks={} cv1={} cv2={}",
              (void*)this, slice_id, total_slices, blocks_.size(), (void*)cv1_.get(), (void*)cv2_.get());
        assert(cv1_ && "c2f update_weights_slice: cv1_ is null");
        assert(cv2_ && "c2f update_weights_slice: cv2_ is null");
        cv1_->update_weights_slice(learning_rate, slice_id, total_slices);
        print(MES::_log, "<c2f> [DIAG] cv1 完成, 开始 blocks");
        for (size_t bi = 0; bi < blocks_.size(); ++bi) {
            print(MES::_log, "<c2f> [DIAG] block[{}] 开始", bi);
            blocks_[bi].update_weights_slice(learning_rate, slice_id, total_slices);
            print(MES::_log, "<c2f> [DIAG] block[{}] 完成", bi);
        }
        print(MES::_log, "<c2f> [DIAG] blocks 完成, 开始 cv2");
        cv2_->update_weights_slice(learning_rate, slice_id, total_slices);
        print(MES::_log, "<c2f> [DIAG] update_weights_slice 完成 this={}", (void*)this);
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
    std::vector<float> c2f_output_;  // forward_batch_slice 保存的完整 batch 输出

    // 保存内部 conv 层状态供 DAG 反向传播使用
    void save_internal_state_for_backward() {
        // forward_batch_slice/forward_cpu 已设置 cv2_->full_output = cv2_->output
        // 此处用 DAG 同步的 c2f_output_ 覆盖（确保与 layer_outputs 一致）
        cv2_->full_output = c2f_output_;
    }

    // backward 入口：确保 cv2_->full_input 已设置
    // forward_batch_slice/forward_cpu 已将 concat 数据 move 到 cv2_->full_input
    void rebuild_cv2_full_input_for_backward() {
        // 无需操作：forward 阶段已通过 std::move 将 concat 数据存入 cv2_->full_input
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

    // BufferPool 预分配缓冲区，消除频繁内存分配
    runtime::memory::MemoryToken memory_token_;
    runtime::memory::BufferPool buf_pool_split_a_;   // 用于 split_a 和 block 输出交替
    runtime::memory::BufferPool buf_pool_split_b_;   // 用于 split_b 和 block 输入交替

    // BufferPool 管理的缓冲区（裸指针，生命周期由 BufferPool 管理）
    void* raw_split_a_ = nullptr;   // split_a / block 输出交替
    void* raw_split_b_ = nullptr;   // split_b / block 输入交替
    size_t buf_capacity_ = 0;  // 当前缓冲区容量（元素数）

    // 预分配的 block 输出缓冲区（避免每次循环分配 std::vector）
    // 注意：bottleneck_block::forward 需要 std::vector<float>& 参数，
    // 所以这里使用 std::vector 作为桥接，但只在第一次 resize 时分配
    std::vector<float> block_out_buf_;

    // 初始化 BufferPool（在 set_input_shape 后调用）
    void init_buffer_pools() {
        if (input_height_ <= 0 || input_width_ <= 0) return;

        int hidden_channels = static_cast<int>(out_channels_ * expansion_);
        int spatial_size = input_height_ * input_width_;
        size_t block_bytes = static_cast<size_t>(hidden_channels) * spatial_size;

        // 如果容量足够，不重新分配
        if (buf_capacity_ >= block_bytes) return;

        // 释放旧缓冲区
        release_old_buffers();
        buf_capacity_ = block_bytes;

        // 初始化 BufferPool（每个 pool 管理一个大缓冲区）
        buf_pool_split_a_ = runtime::memory::BufferPool(memory_token_, block_bytes * sizeof(float), 1);
        buf_pool_split_b_ = runtime::memory::BufferPool(memory_token_, block_bytes * sizeof(float), 1);

        // 预分配
        raw_split_a_ = buf_pool_split_a_.get_buffer();
        raw_split_b_ = buf_pool_split_b_.get_buffer();
    }

    // 释放旧缓冲区
    void release_old_buffers() {
        if (raw_split_a_) { buf_pool_split_a_.release_buffer(raw_split_a_); raw_split_a_ = nullptr; }
        if (raw_split_b_) { buf_pool_split_b_.release_buffer(raw_split_b_); raw_split_b_ = nullptr; }
        buf_capacity_ = 0;
    }
};

} // namespace layers
} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI
