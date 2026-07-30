// c2f_layer.h - C2f模块（CSP Bottleneck with 2 convolutions）
// YOLOv8核心特征提取模块
//
// 功能：
// - C2f前向传播（CPU/GPU）
// - C2f反向传播
// - GPU加速支持（分割、拼接、残差连接）
// - BufferPool 预分配缓冲区，消除频繁内存分配

#pragma once

#include "../debug_config.h"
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
        cv1_->enable_bn();

        // CV2: 3x3卷积
        cv2_ = std::make_unique<AI::network::layers::conv2d_layer>(
            hidden_channels, out_channels, 3, 1, 1,
            AI::network::core::_RELU
        );
        cv2_->enable_bn();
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
                output[i] += residual_alpha_ * input[i];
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
                output[i] += residual_alpha_ * input[i];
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
            // 残差缩放：先缩放 input 再相加
            std::vector<float> scaled_input(input.size());
            for (size_t i = 0; i < input.size(); ++i) scaled_input[i] = residual_alpha_ * input[i];
            auto& gpu_mgr = compatible_gpu_manager::instance();
            if (gpu_mgr.is_gpu_available()) {
                if (auto r = gpu_mgr.run_elementwise_add(cv2_->output, scaled_input, output); !r.ok()) {
                    print(MES::_war, "<Bottleneck> 残差连接失败: " + r.error_string());
                    output = cv2_->output;
                    for (size_t i = 0; i < output.size(); ++i) {
                        output[i] += residual_alpha_ * input[i];
                    }
                }
            } else {
                output = cv2_->output;
                for (size_t i = 0; i < output.size(); ++i) {
                    output[i] += residual_alpha_ * input[i];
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
            for (float& g : shortcut_grad) g *= residual_alpha_;  // 残差缩放
        }

        std::vector<float> grad_cv2_output = grad_output;

        std::vector<float> grad_cv2_input;
        cv2_->backward(grad_cv2_output, &grad_cv2_input, batch_size);

        cv1_->backward(grad_cv2_input, &grad_input, batch_size);

        // 叠加残差梯度：output = cv2(cv1(input)) + α*input → grad_input += α*grad_output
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

    AI::network::layers::conv2d_layer* get_cv1() { return cv1_.get(); }
    AI::network::layers::conv2d_layer* get_cv2() { return cv2_.get(); }
    const AI::network::layers::conv2d_layer* get_cv1() const { return cv1_.get(); }
    const AI::network::layers::conv2d_layer* get_cv2() const { return cv2_.get(); }

    // 收集所有可训练参数到 out（顺序：cv1 weights/bias, cv2 weights/bias）
    void collect_parameters(std::vector<float>& out) const {
        out.insert(out.end(), cv1_->weights.begin(), cv1_->weights.end());
        out.insert(out.end(), cv1_->bias.begin(), cv1_->bias.end());
        out.insert(out.end(), cv2_->weights.begin(), cv2_->weights.end());
        out.insert(out.end(), cv2_->bias.begin(), cv2_->bias.end());
    }

    // 从 params 的 offset 位置加载参数，offset 会被递增
    void load_parameters(const std::vector<float>& params, size_t& offset) {
        auto copy = [&](std::vector<float>& dst, size_t n) {
            if (offset + n > params.size()) {
                print(MES::_err, "<bottleneck> load_parameters 越界: offset={}, n={}, size={}", offset, n, params.size());
                return;
            }
            dst.assign(params.begin() + offset, params.begin() + offset + n);
            offset += n;
        };
        copy(cv1_->weights, cv1_->weights.size());
        copy(cv1_->bias, cv1_->bias.size());
        copy(cv2_->weights, cv2_->weights.size());
        copy(cv2_->bias, cv2_->bias.size());
    }

private:
    std::unique_ptr<AI::network::layers::conv2d_layer> cv1_;
    std::unique_ptr<AI::network::layers::conv2d_layer> cv2_;
    
    int in_channels_;
    int out_channels_;
    bool shortcut_;
    float expansion_;
    float residual_alpha_ = 1.0f;  // 标准残差（无缩放）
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
          memory_token_("c2f_layer", 0) {

        int hidden_channels = static_cast<int>(out_channels * expansion_);

        // CV1: 分割卷积
        cv1_ = std::make_unique<AI::network::layers::conv2d_layer>(
            in_channels, 2 * hidden_channels, 1, 1, 0,
            AI::network::core::_RELU
        );
        cv1_->enable_bn();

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
        cv2_->enable_bn();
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
        size_t required_capacity = static_cast<size_t>(slice_size) * block_bytes;
        if (required_capacity > buf_capacity_) {
            init_buffer_pools(slice_size);  // 按 slice_size 重新分配
        }

        float* split_a = static_cast<float*>(raw_split_a_);
        float* split_b = static_cast<float*>(raw_split_b_);

        // 分割为两部分
        for (int b = 0; b < slice_size; ++b) {
            const float* src = cv1_->output.data() + b * 2 * block_bytes;
            std::copy(src, src + block_bytes, split_a + b * block_bytes);
            std::copy(src + block_bytes, src + 2 * block_bytes, split_b + b * block_bytes);
        }

        // Bottleneck块处理：保留原始 block_outputs 逻辑（无额外拷贝）
        std::vector<std::vector<float>> block_outputs;
        {
            std::vector<float> sv_a(split_a, split_a + slice_size * block_bytes);
            std::vector<float> sv_b(split_b, split_b + slice_size * block_bytes);
            block_outputs.push_back(std::move(sv_a));
            block_outputs.push_back(std::move(sv_b));
        }

        std::vector<float> current = block_outputs[1];
        for (auto& block : blocks_) {
            block.set_full_input(current);  // 供 backward 使用
            std::vector<float> block_out;
            block.forward(current, block_out, slice_size, num_threads);
            block_outputs.push_back(std::move(block_out));
            current = block_outputs.back();
        }

        // 拼接所有输出
        int concat_channels = (n_blocks_ + 2) * hidden_channels;
        concat_out_saved_.resize(slice_size * concat_channels * spatial_size);

        for (int b = 0; b < slice_size; ++b) {
            float* dst_base = concat_out_saved_.data() + b * concat_channels * spatial_size;
            for (size_t i = 0; i < block_outputs.size(); ++i) {
                const float* src = block_outputs[i].data() + b * block_bytes;
                std::copy(src, src + block_bytes, dst_base + i * block_bytes);
            }
        }

        // 释放 block_outputs 减少内存驻留
        block_outputs.clear();
        block_outputs.shrink_to_fit();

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
        size_t required_capacity = static_cast<size_t>(batch_size) * block_bytes;
        if (required_capacity > buf_capacity_) {
            init_buffer_pools(batch_size);  // 按 batch_size 重新分配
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

        // Bottleneck块处理：保留原始 block_outputs 逻辑（无额外拷贝）
        std::vector<std::vector<float>> block_outputs;
        // 使用 split_a/split_b 的 vector 视图初始化 block_outputs
        // 注意：这里需要创建临时 vector，但 split_a/split_b 已由 BufferPool 管理
        {
            std::vector<float> sv_a(split_a, split_a + batch_size * block_bytes);
            std::vector<float> sv_b(split_b, split_b + batch_size * block_bytes);
            block_outputs.push_back(std::move(sv_a));
            block_outputs.push_back(std::move(sv_b));
        }

        std::vector<float> current = block_outputs[1];
        for (auto& block : blocks_) {
            block.set_full_input(current);  // 供 backward 使用
            std::vector<float> block_out;
            block.forward(current, block_out, batch_size, num_threads);
            block_outputs.push_back(std::move(block_out));
            current = block_outputs.back();
        }

        // 拼接所有输出
        int concat_channels = (n_blocks_ + 2) * hidden_channels;
        concat_out_saved_.resize(batch_size * concat_channels * spatial_size);

        for (int b = 0; b < batch_size; ++b) {
            float* dst_base = concat_out_saved_.data() + b * concat_channels * spatial_size;
            for (size_t i = 0; i < block_outputs.size(); ++i) {
                const float* src = block_outputs[i].data() + b * block_bytes;
                std::copy(src, src + block_bytes, dst_base + i * block_bytes);
            }
        }

        // 释放 block_outputs 减少内存驻留
        block_outputs.clear();
        block_outputs.shrink_to_fit();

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
        // === DIAG ===
        {
            size_t nz = 0; float mx = 0.0f;
            for (float g : grad_output) { if (g != 0.0f) nz++; if (std::abs(g) > mx) mx = std::abs(g); }
            if (debug::show_all_debug()) print(MES::_inf, "[DIAG-C2F-INTERNAL] cv2_bwd_input: size={} nonzero={} max_abs={:.6f} full_out_empty={} full_out_size={} full_in_empty={} full_in_size={}",
                   grad_output.size(), nz, mx,
                   (int)cv2_->full_output.empty(), cv2_->full_output.size(),
                   (int)cv2_->full_input.empty(), cv2_->full_input.size());
        }
        std::vector<float> grad_concat;
        cv2_->backward(grad_output, &grad_concat, batch_size);
        // === DIAG ===
        {
            size_t nz = 0; float mx = 0.0f;
            for (float g : grad_concat) { if (g != 0.0f) nz++; if (std::abs(g) > mx) mx = std::abs(g); }
            if (debug::show_all_debug()) print(MES::_inf, "[DIAG-C2F-INTERNAL] cv2_bwd_output grad_concat: size={} nonzero={} max_abs={:.6f}",
                   grad_concat.size(), nz, mx);
        }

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
        // 拓扑：split_b -> block_0 -> block_1 -> ... -> block_{n-1} -> concat
        // 反向时需将当前块的输入梯度累加到前一块的输出梯度上
        for (int bi = n_blocks_ - 1; bi >= 0; --bi) {
            std::vector<float> block_vec(
                block_grads + static_cast<size_t>(bi) * per_batch_block,
                block_grads + static_cast<size_t>(bi + 1) * per_batch_block);
            std::vector<float> block_grad_input;
            blocks_[bi].backward(block_vec, block_grad_input, batch_size);

            if (bi > 0) {
                // 当前块输入梯度 = 前一块输出梯度，累加到对应区域
                float* prev_grad = block_grads + static_cast<size_t>(bi - 1) * per_batch_block;
                for (size_t i = 0; i < per_batch_block; ++i) {
                    prev_grad[i] += block_grad_input[i];
                }
            } else {
                // 第一块输入梯度累加到 split_b
                for (size_t i = 0; i < per_batch_block; ++i) {
                    split_b[i] += block_grad_input[i];
                }
            }
        }

        // 4. 合并 split_a + split_b → 与 forward 一致的顺序布局
        //    forward 拼接: [batch_0: [a_0, b_0], batch_1: [a_1, b_1], ...]
        //    cv1 backward 期望 din 布局与此一致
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
        // === DIAG ===
        {
            size_t nz = 0; float mx = 0.0f;
            for (float g : parts) { if (g != 0.0f) nz++; if (std::abs(g) > mx) mx = std::abs(g); }
            if (debug::show_all_debug()) print(MES::_inf, "[DIAG-C2F-INTERNAL] cv1_bwd_input parts: size={} nonzero={} max_abs={:.6f} full_in_empty={} full_out_empty={}",
                   parts.size(), nz, mx,
                   (int)cv1_->full_input.empty(), (int)cv1_->full_output.empty());
        }
        cv1_->backward(parts, &grad_input, batch_size);
        // === DIAG ===
        {
            size_t nz = 0; float mx = 0.0f;
            for (float g : grad_input) { if (g != 0.0f) nz++; if (std::abs(g) > mx) mx = std::abs(g); }
            if (debug::show_all_debug()) print(MES::_inf, "[DIAG-C2F-INTERNAL] cv1_bwd_output grad_input: size={} nonzero={} max_abs={:.6f}",
                   grad_input.size(), nz, mx);
        }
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

    // 收集所有可训练参数（顺序：cv1 -> blocks -> cv2）
    void collect_parameters(std::vector<float>& out) const {
        out.insert(out.end(), cv1_->weights.begin(), cv1_->weights.end());
        out.insert(out.end(), cv1_->bias.begin(), cv1_->bias.end());
        for (const auto& block : blocks_) {
            block.collect_parameters(out);
        }
        out.insert(out.end(), cv2_->weights.begin(), cv2_->weights.end());
        out.insert(out.end(), cv2_->bias.begin(), cv2_->bias.end());
    }

    // 从 params 的 offset 位置加载参数，offset 会被递增
    void load_parameters(const std::vector<float>& params, size_t& offset) {
        auto copy = [&](std::vector<float>& dst, size_t n) {
            if (offset + n > params.size()) {
                print(MES::_err, "<c2f> load_parameters 越界: offset={}, n={}, size={}", offset, n, params.size());
                return;
            }
            dst.assign(params.begin() + offset, params.begin() + offset + n);
            offset += n;
        };
        copy(cv1_->weights, cv1_->weights.size());
        copy(cv1_->bias, cv1_->bias.size());
        for (auto& block : blocks_) {
            block.load_parameters(params, offset);
        }
        copy(cv2_->weights, cv2_->weights.size());
        copy(cv2_->bias, cv2_->bias.size());
    }

    int get_in_channels() const { return in_channels_; }
    int get_out_channels() const { return out_channels_; }
    int get_output_height() const { return input_height_; }
    int get_output_width() const { return input_width_; }
    int get_n_blocks() const { return n_blocks_; }
    int get_num_blocks() const { return n_blocks_; }
    bottleneck_block* get_block(int i) { return &blocks_[i]; }
    const bottleneck_block* get_block(int i) const { return &blocks_[i]; }
    const float* get_cv1_weights() const { return cv1_->weights.data(); }
    AI::network::layers::conv2d_layer* get_cv1() { return cv1_.get(); }
    AI::network::layers::conv2d_layer* get_cv2() { return cv2_.get(); }

    // 所有内部 conv 的总参数量（cv1 + blocks + cv2）
    size_t get_total_param_count() {
        size_t total = cv1_->weights.size() + cv1_->bias.size();
        for (auto& blk : blocks_) {
            total += blk.get_cv1()->weights.size() + blk.get_cv1()->bias.size()
                   + blk.get_cv2()->weights.size() + blk.get_cv2()->bias.size();
        }
        total += cv2_->weights.size() + cv2_->bias.size();
        return total;
    }

    // 对所有内部 conv 应用 momentum 更新：v = mom*v + dw + wd*w; w -= lr*v
    void apply_momentum_update(float learning_rate, float momentum, float weight_decay,
                               std::vector<float>& vw, std::vector<float>& vb) {
        size_t w_off = 0, b_off = 0;
        auto apply = [&](AI::network::layers::conv2d_layer* conv, bool use_wd) {
            for (size_t i = 0; i < conv->weights.size(); ++i) {
                vw[w_off + i] = momentum * vw[w_off + i] + conv->dw[i] +
                                 (use_wd ? weight_decay * conv->weights[i] : 0.0f);
                conv->weights[i] -= learning_rate * vw[w_off + i];
                conv->weights[i] = std::clamp(conv->weights[i], -10.0f, 10.0f);
            }
            for (size_t i = 0; i < conv->bias.size(); ++i) {
                vb[b_off + i] = momentum * vb[b_off + i] + conv->db[i];
                conv->bias[i] -= learning_rate * vb[b_off + i];
                conv->bias[i] = std::clamp(conv->bias[i], -10.0f, 10.0f);
            }
            w_off += conv->weights.size();
            b_off += conv->bias.size();
        };
        apply(cv1_.get(), true);
        for (auto& blk : blocks_) {
            apply(blk.get_cv1(), true);
            apply(blk.get_cv2(), true);
        }
        apply(cv2_.get(), true);
    }

    // 缩放所有内部 conv 的梯度（用于全局梯度裁剪）
    void scale_gradients(float scale) {
        auto scale_conv = [&](AI::network::layers::conv2d_layer* conv) {
            for (float& v : conv->dw) v *= scale;
            for (float& v : conv->db) v *= scale;
        };
        scale_conv(cv1_.get());
        for (auto& blk : blocks_) {
            scale_conv(blk.get_cv1());
            scale_conv(blk.get_cv2());
        }
        scale_conv(cv2_.get());
    }

    // 返回所有内部 conv 梯度的 L2 范数平方（用于全局梯度裁剪的 norm 计算）
    float gradient_norm_sq() const {
        float norm_sq = 0.0f;
        auto accumulate = [&](const AI::network::layers::conv2d_layer* conv) {
            for (float v : conv->dw) norm_sq += v * v;
            for (float v : conv->db) norm_sq += v * v;
        };
        accumulate(cv1_.get());
        for (const auto& blk : blocks_) {
            accumulate(blk.get_cv1());
            accumulate(blk.get_cv2());
        }
        accumulate(cv2_.get());
        return norm_sq;
    }
    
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
    std::unique_ptr<runtime::memory::BufferPool> buf_pool_split_a_;
    std::unique_ptr<runtime::memory::BufferPool> buf_pool_split_b_;

    // BufferPool 管理的缓冲区（裸指针，生命周期由 BufferPool 管理）
    void* raw_split_a_ = nullptr;
    void* raw_split_b_ = nullptr;
    size_t buf_capacity_ = 0;

    // 初始化 BufferPool（在 set_input_shape 后调用）
    // max_batch_size: 该层可能处理的最大 batch 大小
    void init_buffer_pools(int max_batch_size = 1) {
        if (input_height_ <= 0 || input_width_ <= 0) return;
        if (max_batch_size <= 0) max_batch_size = 1;

        int hidden_channels = static_cast<int>(out_channels_ * expansion_);
        int spatial_size = input_height_ * input_width_;
        // 分配足够大的缓冲区：max_batch_size * block_bytes
        size_t required_capacity = static_cast<size_t>(max_batch_size) * hidden_channels * spatial_size;

        if (buf_capacity_ >= required_capacity) return;

        release_old_buffers();
        buf_capacity_ = required_capacity;

        // 更新 memory_token_ 预算（release_old_buffers 已释放旧池，可安全重赋值）
        size_t alloc_bytes = required_capacity * sizeof(float);
        memory_token_ = runtime::memory::MemoryToken("c2f_layer", alloc_bytes * 2);

        buf_pool_split_a_ = std::make_unique<runtime::memory::BufferPool>(memory_token_, alloc_bytes, 1);
        buf_pool_split_b_ = std::make_unique<runtime::memory::BufferPool>(memory_token_, alloc_bytes, 1);

        raw_split_a_ = buf_pool_split_a_->get_buffer();
        raw_split_b_ = buf_pool_split_b_->get_buffer();
    }

    void release_old_buffers() {
        if (raw_split_a_ && buf_pool_split_a_) { buf_pool_split_a_->release_buffer(raw_split_a_); raw_split_a_ = nullptr; }
        if (raw_split_b_ && buf_pool_split_b_) { buf_pool_split_b_->release_buffer(raw_split_b_); raw_split_b_ = nullptr; }
        buf_pool_split_a_.reset();
        buf_pool_split_b_.reset();
        buf_capacity_ = 0;
    }
};

} // namespace layers
} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI
