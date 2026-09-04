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
#include "../../../core/aligned_allocator.h"
#include <vector>
#include <memory>
#include <cassert>
#include <algorithm>

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {
namespace layers {

template<typename T>
using aligned_vector = AI::network::core::aligned_vector<T>;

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

    void set_full_input(const aligned_vector<float>& inp) { input_ = inp; }
    void set_full_output(const aligned_vector<float>& out) { full_output_ = out; }
    const aligned_vector<float>& get_full_input_ref() const { return input_; }
    const aligned_vector<float>& get_full_output_ref() const { return full_output_; }

    // GPU 常驻路径：保存 forward 的 GPU 中间状态，供 backward 复用（避免重新 upload）
    AI::network::gpu::gpu_tensor fwd_input_gpu_;
    AI::network::gpu::gpu_tensor fwd_cv1_out_gpu_;
    AI::network::gpu::gpu_tensor fwd_cv2_out_gpu_;
    
    void set_backend(AI::network::gpu::compute_backend backend) {
        backend_ = backend;
        cv1_->backend = backend;
        cv2_->backend = backend;
    }
    
    void forward(const aligned_vector<float>& input,
                 aligned_vector<float>& output, int batch_size,
                 int num_threads = 1) {
        // GL路径下 forward 始终走 CPU（backward 走 GPU 加速）
        forward_cpu(input, output, batch_size, num_threads);
    }
    
    void forward_cpu(const aligned_vector<float>& input,
                     aligned_vector<float>& output, int batch_size,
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
    void forward_to(const aligned_vector<float>& input, int batch_size,
                    aligned_vector<float>& output,
                    aligned_vector<float>& buf_cv1_out,
                    aligned_vector<float>& buf_cv1_col,
                    aligned_vector<float>& buf_cv2_col,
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
    
    void forward_gpu(const aligned_vector<float>& input, 
                     aligned_vector<float>& output, int batch_size) {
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
                // GPU manager 接口仍用 std::vector<float>，需临时转换
                std::vector<float> cv2_out(cv2_->output.begin(), cv2_->output.end());
                std::vector<float> tmp_out;
                if (auto r = gpu_mgr.run_elementwise_add(cv2_out, scaled_input, tmp_out); !r.ok()) {
                    print(MES::_war, "<Bottleneck> 残差连接失败: " + r.error_string());
                    output = cv2_->output;
                    for (size_t i = 0; i < output.size(); ++i) {
                        output[i] += residual_alpha_ * input[i];
                    }
                } else {
                    output.assign(tmp_out.begin(), tmp_out.end());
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

    // GPU 常驻前向：数据始终在 GPU 上，消除中间 CPU↔GPU 传输
    // 关键：必须保存每个 conv 的 forward 状态供 backward 使用
    // input_gpu: GPU 上的输入
    // 返回: GPU 上的输出（调用者管理生命周期）
    mylib::result<AI::network::gpu::gpu_tensor, AI::network::network_error>
    forward_gpu_resident(
        const AI::network::gpu::gpu_tensor& input_gpu,
        int batch_size,
        AI::network::gpu::gpu_forward_dispatcher& dispatcher,
        // CV1 权重
        const AI::network::gpu::gpu_tensor& cv1_weight,
        const AI::network::gpu::gpu_tensor& cv1_bias,
        const AI::network::gpu::gpu_tensor& cv1_gamma,
        const AI::network::gpu::gpu_tensor& cv1_beta,
        AI::network::gpu::gpu_tensor& cv1_mean,
        AI::network::gpu::gpu_tensor& cv1_var,
        // CV2 权重
        const AI::network::gpu::gpu_tensor& cv2_weight,
        const AI::network::gpu::gpu_tensor& cv2_bias,
        const AI::network::gpu::gpu_tensor& cv2_gamma,
        const AI::network::gpu::gpu_tensor& cv2_beta,
        AI::network::gpu::gpu_tensor& cv2_mean,
        AI::network::gpu::gpu_tensor& cv2_var,
        float bn_epsilon
    ) {
        using namespace AI::network;
        
        // GPU 常驻：保存 GPU 输入供 backward 复用（不下载 CPU 镜像 —— 设备一致性，
        // 最小传输；input_ 仅供 CPU fallback backward，由 C2F 层 set_full_input 预填）
        fwd_input_gpu_ = input_gpu;
        // D4 瘦身：保存后清空 CPU 全 0 镜像（backward 消费前 download 会重填）
        fwd_input_gpu_.host_data.clear();
        
        // CV1: 1x1 conv + BN + Activation
        auto cv1_out = cv1_->forward_gpu_resident(
            input_gpu, batch_size, dispatcher,
            cv1_weight, cv1_bias,
            true, cv1_gamma, cv1_beta, cv1_mean, cv1_var, bn_epsilon);
        
        if (!cv1_out.ok()) {
            return cv1_out;
        }
        // 保存 CV1 输出 GPU 供 backward 复用
        fwd_cv1_out_gpu_ = cv1_out.value();
        // D4 瘦身：保存后清空 CPU 全 0 镜像（backward 消费前 download 会重填）
        fwd_cv1_out_gpu_.host_data.clear();
        
        // CV2: 3x3 conv + BN + Activation
        auto cv2_out = cv2_->forward_gpu_resident(
            cv1_out.value(), batch_size, dispatcher,
            cv2_weight, cv2_bias,
            true, cv2_gamma, cv2_beta, cv2_mean, cv2_var, bn_epsilon);
        
        if (!cv2_out.ok()) {
            return cv2_out;
        }
        // 保存 CV2 输出 GPU 供 backward 复用
        fwd_cv2_out_gpu_ = cv2_out.value();
        // D4 瘦身：保存后清空 CPU 全 0 镜像（backward 消费前 download 会重填）
        fwd_cv2_out_gpu_.host_data.clear();
        
        // Residual connection（如果 shortcut 启用）
        // GPU 常驻：output = cv2_out + residual_alpha_ * input；
        // residual_alpha_ 恒为 1.0（标准残差）时直接用 GPU elementwise add（零传输），
        // 非 1.0 或 add 失败时回退 CPU（下载 → 相加 → 上传）
        if (shortcut_ && in_channels_ == out_channels_) {
            if (residual_alpha_ == 1.0f) {
                auto result_gpu = dispatcher.dispatch_elementwise_add_gpu(cv2_out.value(), input_gpu);
                if (result_gpu.ok()) {
                    return result_gpu;
                }
                print(MES::_war, "<Bottleneck> 残差 GPU add 失败: {}, 回退CPU", result_gpu.error_string());
            }
            
            std::vector<float> cv2_cpu;
            dispatcher.download_tensor(cv2_out.value(), cv2_cpu);
            std::vector<float> input_cpu;
            dispatcher.download_tensor(input_gpu, input_cpu);
            std::vector<float> result_cpu(cv2_cpu.size());
            for (size_t i = 0; i < cv2_cpu.size(); ++i) {
                result_cpu[i] = cv2_cpu[i] + residual_alpha_ * input_cpu[i];
            }
            
            // 保存最终输出（CPU fallback backward 使用）
            full_output_ = aligned_vector<float>(result_cpu.begin(), result_cpu.end());
            
            auto result_gpu = dispatcher.upload_tensor(result_cpu);
            if (!result_gpu.ok()) {
                return mylib::result<::AI::network::gpu::gpu_tensor, ::AI::network::network_error>::failure(
                    ::AI::network::network_error::gpu_error);
            }
            return result_gpu;
        }
        
        return cv2_out;
    }

    void backward(const aligned_vector<float>& grad_output,
                  aligned_vector<float>& grad_input, int batch_size) {
        assert(static_cast<int>(grad_output.size()) == batch_size * out_channels_ * input_height_ * input_width_ &&
               "bottleneck backward: grad_output.size() 不匹配");

        // 保存残差梯度（cv1_->backward 会通过 din->assign 清零 grad_input，不能提前写入）
        aligned_vector<float> shortcut_grad;
        if (shortcut_ && in_channels_ == out_channels_) {
            shortcut_grad = grad_output;
            for (float& g : shortcut_grad) g *= residual_alpha_;  // 残差缩放
        }

        aligned_vector<float> grad_cv2_output = grad_output;

        aligned_vector<float> grad_cv2_input;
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
    void collect_parameters(aligned_vector<float>& out) const {
        out.insert(out.end(), cv1_->weights.begin(), cv1_->weights.end());
        out.insert(out.end(), cv1_->bias.begin(), cv1_->bias.end());
        out.insert(out.end(), cv2_->weights.begin(), cv2_->weights.end());
        out.insert(out.end(), cv2_->bias.begin(), cv2_->bias.end());
    }

    // 从 params 的 offset 位置加载参数，offset 会被递增
    void load_parameters(const aligned_vector<float>& params, size_t& offset) {
        auto copy = [&](aligned_vector<float>& dst, size_t n) {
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

    // GPU backward 结构体
    struct block_gpu_backward_result {
        AI::network::gpu::gpu_tensor grad_input;  // 给上游的梯度（GPU）
        std::vector<float> cv1_grad_weights;       // CV1 权重梯度（CPU）
        std::vector<float> cv1_grad_bias;
        std::vector<float> cv2_grad_weights;       // CV2 权重梯度（CPU）
        std::vector<float> cv2_grad_bias;
    };

    // GPU backward：在 GPU 上执行 CV2 backward → CV1 backward，中间梯度不下载
    AI::network::result<block_gpu_backward_result> backward_gpu(
        const AI::network::gpu::gpu_tensor& grad_output_gpu,
        const AI::network::gpu::gpu_tensor& fwd_input_gpu,    // block forward 的输入
        const AI::network::gpu::gpu_tensor& fwd_cv1_out_gpu,  // CV1 forward 的输出
        const AI::network::gpu::gpu_tensor& fwd_cv2_out_gpu,  // CV2 forward 的输出
        AI::network::gpu::gpu_backward_dispatcher& bwd_disp,
        // CV1 权重/BN参数
        const AI::network::gpu::gpu_tensor& cv1_weight_gpu,
        const AI::network::gpu::gpu_tensor& cv1_gamma_gpu,
        const AI::network::gpu::gpu_tensor& cv1_mean_gpu,
        const AI::network::gpu::gpu_tensor& cv1_var_gpu,
        // CV2 权重/BN参数
        const AI::network::gpu::gpu_tensor& cv2_weight_gpu,
        const AI::network::gpu::gpu_tensor& cv2_gamma_gpu,
        const AI::network::gpu::gpu_tensor& cv2_mean_gpu,
        const AI::network::gpu::gpu_tensor& cv2_var_gpu,
        int batch_size, float bn_epsilon = 1e-5f) {

        using namespace AI::network;
        block_gpu_backward_result result;

        // 数学链：y = Act(BN(Gemm(x)))
        // decomposed 需要三个输入：
        //   conv_input = 该 conv 的输入（CV2: CV1 输出；CV1: block 输入）
        //   bn_input   = pre-BN GEMM 输出（cv1_/cv2_ 的 gemm_pre_bn_gpu，forward 时保存）
        //   act_output = 激活后输出（fwd_cv1_out_gpu_/fwd_cv2_out_gpu_，Act backward 用，
        //                与 CPU activate_der(full_output) 语义一致，非激活前输入）
        // 以及 batch stats（mean/var 用 forward 计算的 batch 统计量，非 running stats）

        // 1. CV2 backward（GPU decomposed: Activation → BN → Conv）
        // 检查 CV2 的 BN 链数据（GPU 常驻 forward 保存）；缺失时回退旧行为（调用方自行处理）
        if (!cv2_->gemm_pre_bn_gpu.buffer || !cv2_->bn->bn_output_gpu.buffer
            || !cv2_->bn->mean_gpu.buffer || !cv2_->bn->var_gpu.buffer) {
            print(MES::_war, "<bottleneck backward_gpu> CV2 BN 链数据缺失, 回退CPU");
            return AI::network::result<block_gpu_backward_result>::failure(network_error::gpu_error);
        }
        auto cv2_bwd = bwd_disp.dispatch_conv_backward_decomposed_gpu(
            fwd_cv1_out_gpu,                 // conv_input = CV2 的输入（CV1 输出）
            cv2_->gemm_pre_bn_gpu,           // bn_input = CV2 的 pre-BN GEMM 输出
            fwd_cv2_out_gpu,                 // act_output = CV2 的激活后输出（Act backward 用）
            cv2_weight_gpu,
            grad_output_gpu,
            cv2_gamma_gpu,
            cv2_->bn->mean_gpu, cv2_->bn->var_gpu,  // batch stats（训练模式）
            batch_size, out_channels_, out_channels_,
            input_height_, input_width_,
            3, 1, 1,  // kernel=3, stride=1, padding=1
            input_height_, input_width_,  // out_height, out_width (stride=1 preserves spatial)
            static_cast<int>(cv2_->act_type), bn_epsilon);
        if (!cv2_bwd.ok()) return AI::network::result<block_gpu_backward_result>::failure(network_error::gpu_error);

        // Download CV2 权重梯度
        result.cv2_grad_weights.assign(cv2_bwd.value().grad_weights.host_data.begin(),
                                       cv2_bwd.value().grad_weights.host_data.end());
        result.cv2_grad_bias.assign(cv2_bwd.value().grad_bias.host_data.begin(),
                                    cv2_bwd.value().grad_bias.host_data.end());
        // 设备一致性：CV2 BN γ/β 梯度（GPU 常驻链此前丢弃，导致 BN 参数冻结）就地累加，
        // 与 CPU bn->backward 语义对齐（norm_layer.cpp 清零+累加），使 BN 参数随步更新
        if (cv2_->bn && cv2_bwd.value().grad_beta.buffer) {
            std::vector<float> dg_tmp, db_tmp;
            bwd_disp.download_tensor(cv2_bwd.value().grad_gamma, dg_tmp);
            bwd_disp.download_tensor(cv2_bwd.value().grad_beta, db_tmp);
            if (cv2_->bn->dgamma.size() == cv2_->bn->gamma.size()) {
                std::fill(cv2_->bn->dgamma.begin(), cv2_->bn->dgamma.end(), 0.0f);
                std::fill(cv2_->bn->dbeta.begin(), cv2_->bn->dbeta.end(), 0.0f);
            } else {
                cv2_->bn->dgamma.assign(cv2_->bn->gamma.size(), 0.0f);
                cv2_->bn->dbeta.assign(cv2_->bn->beta.size(), 0.0f);
            }
            for (size_t k = 0; k < cv2_->bn->dgamma.size() && k < dg_tmp.size(); ++k) cv2_->bn->dgamma[k] += dg_tmp[k];
            for (size_t k = 0; k < cv2_->bn->dbeta.size() && k < db_tmp.size(); ++k) cv2_->bn->dbeta[k] += db_tmp[k];
        }

        // 2. CV1 backward（GPU decomposed: Activation → BN → Conv）
        if (!cv1_->gemm_pre_bn_gpu.buffer || !cv1_->bn->bn_output_gpu.buffer
            || !cv1_->bn->mean_gpu.buffer || !cv1_->bn->var_gpu.buffer) {
            print(MES::_war, "<bottleneck backward_gpu> CV1 BN 链数据缺失, 回退CPU");
            return AI::network::result<block_gpu_backward_result>::failure(network_error::gpu_error);
        }
        auto cv1_bwd = bwd_disp.dispatch_conv_backward_decomposed_gpu(
            fwd_input_gpu,                   // conv_input = CV1 的输入（block 输入）
            cv1_->gemm_pre_bn_gpu,           // bn_input = CV1 的 pre-BN GEMM 输出
            fwd_cv1_out_gpu,                 // act_output = CV1 的激活后输出（Act backward 用）
            cv1_weight_gpu,
            cv2_bwd.value().grad_input,  // CV2 的 grad_input 作为 CV1 的 grad_output
            cv1_gamma_gpu,
            cv1_->bn->mean_gpu, cv1_->bn->var_gpu,  // batch stats（训练模式）
            batch_size, in_channels_, out_channels_,
            input_height_, input_width_,
            1, 1, 0,  // kernel=1, stride=1, padding=0
            input_height_, input_width_,  // out_height, out_width
            static_cast<int>(cv1_->act_type), bn_epsilon);
        if (!cv1_bwd.ok()) return AI::network::result<block_gpu_backward_result>::failure(network_error::gpu_error);

        // Download CV1 权重梯度
        result.cv1_grad_weights.assign(cv1_bwd.value().grad_weights.host_data.begin(),
                                       cv1_bwd.value().grad_weights.host_data.end());
        result.cv1_grad_bias.assign(cv1_bwd.value().grad_bias.host_data.begin(),
                                    cv1_bwd.value().grad_bias.host_data.end());
        // 设备一致性：CV1 BN γ/β 梯度就地累加（同 CV2），使 BN 参数随步更新
        if (cv1_->bn && cv1_bwd.value().grad_beta.buffer) {
            std::vector<float> dg_tmp, db_tmp;
            bwd_disp.download_tensor(cv1_bwd.value().grad_gamma, dg_tmp);
            bwd_disp.download_tensor(cv1_bwd.value().grad_beta, db_tmp);
            if (cv1_->bn->dgamma.size() == cv1_->bn->gamma.size()) {
                std::fill(cv1_->bn->dgamma.begin(), cv1_->bn->dgamma.end(), 0.0f);
                std::fill(cv1_->bn->dbeta.begin(), cv1_->bn->dbeta.end(), 0.0f);
            } else {
                cv1_->bn->dgamma.assign(cv1_->bn->gamma.size(), 0.0f);
                cv1_->bn->dbeta.assign(cv1_->bn->beta.size(), 0.0f);
            }
            for (size_t k = 0; k < cv1_->bn->dgamma.size() && k < dg_tmp.size(); ++k) cv1_->bn->dgamma[k] += dg_tmp[k];
            for (size_t k = 0; k < cv1_->bn->dbeta.size() && k < db_tmp.size(); ++k) cv1_->bn->dbeta[k] += db_tmp[k];
        }

        // 3. 叠加残差梯度：grad_input += α * grad_output（如果 shortcut 启用）
        if (shortcut_ && in_channels_ == out_channels_) {
            // 设备一致性：残差梯度叠加在 GPU 上完成（residual_alpha_ 恒为 1.0），零传输；
            // add 失败时回退 CPU（下载 → 叠加 → 上传）
            if (residual_alpha_ == 1.0f) {
                auto grad_final = bwd_disp.dispatch_elementwise_add_gpu(
                    cv1_bwd.value().grad_input, grad_output_gpu);
                if (grad_final.ok()) {
                    result.grad_input = std::move(grad_final.value());
                    return AI::network::result<block_gpu_backward_result>::success(std::move(result));
                }
                print(MES::_war, "<Bottleneck backward_gpu> 残差 GPU add 失败: {}, 回退CPU",
                      grad_final.error_string());
            }
            std::vector<float> grad_in_cpu(cv1_bwd.value().grad_input.host_data.begin(),
                                           cv1_bwd.value().grad_input.host_data.end());
            std::vector<float> shortcut_grad(grad_output_gpu.host_data.begin(),
                                             grad_output_gpu.host_data.end());
            for (auto& g : shortcut_grad) g *= residual_alpha_;
            for (size_t i = 0; i < grad_in_cpu.size(); ++i) {
                grad_in_cpu[i] += shortcut_grad[i];
            }
            auto grad_final = bwd_disp.upload_tensor(grad_in_cpu);
            if (!grad_final.ok()) return AI::network::result<block_gpu_backward_result>::failure(network_error::gpu_error);
            result.grad_input = std::move(grad_final.value());
        } else {
            result.grad_input = std::move(cv1_bwd.value().grad_input);
        }

        return AI::network::result<block_gpu_backward_result>::success(std::move(result));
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
    aligned_vector<float> input_;  // 保存前向输入，供 backward 重跑前向使用
    aligned_vector<float> full_output_;  // 供 backward 使用的前向输出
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
    void forward_batch_slice(const aligned_vector<float>& batch_input,
                             aligned_vector<float>& batch_output,
                             int batch_size, int b0, int b1,
                             int num_threads = 1) {
        print(MES::_log, "[C2F forward_batch_slice] in={} out={} b0={} b1={} batch_input.size()={} H={} W={} n_blocks={}",
              in_channels_, out_channels_, b0, b1, batch_input.size(), input_height_, input_width_, n_blocks_);
        assert(b0 >= 0 && b1 <= batch_size && b0 < b1 &&
               "c2f forward_batch_slice: 无效的batch范围");

        // 保存完整 batch 输入供 backward 使用（has_cpu_backward_state 检查 input_）
        input_ = batch_input;

        int hidden_channels = static_cast<int>(out_channels_ * expansion_);
        int spatial_size = input_height_ * input_width_;
        int block_bytes = hidden_channels * spatial_size;
        int slice_size = b1 - b0;

        // 提取子batch输入
        aligned_vector<float> sub_input(batch_input.data() + static_cast<size_t>(b0) * in_channels_ * spatial_size,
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
        std::vector<aligned_vector<float>> block_outputs;
        {
            aligned_vector<float> sv_a(split_a, split_a + slice_size * block_bytes);
            aligned_vector<float> sv_b(split_b, split_b + slice_size * block_bytes);
            block_outputs.push_back(std::move(sv_a));
            block_outputs.push_back(std::move(sv_b));
        }

        aligned_vector<float> current = block_outputs[1];
        for (auto& block : blocks_) {
            block.set_full_input(current);  // 供 backward 使用
            aligned_vector<float> block_out;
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

    void forward(const aligned_vector<float>& batch_input,
                 aligned_vector<float>& batch_output, int batch_size,
                 int num_threads = 1) {
        // GL路径下 forward 始终走 CPU（backward 走 GPU 加速）
        forward_cpu(batch_input, batch_output, batch_size, num_threads);
    }
    
    void forward_cpu(const aligned_vector<float>& batch_input,
                     aligned_vector<float>& batch_output, int batch_size,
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
        std::vector<aligned_vector<float>> block_outputs;
        // 使用 split_a/split_b 的 vector 视图初始化 block_outputs
        // 注意：这里需要创建临时 vector，但 split_a/split_b 已由 BufferPool 管理
        {
            aligned_vector<float> sv_a(split_a, split_a + batch_size * block_bytes);
            aligned_vector<float> sv_b(split_b, split_b + batch_size * block_bytes);
            block_outputs.push_back(std::move(sv_a));
            block_outputs.push_back(std::move(sv_b));
        }

        aligned_vector<float> current = block_outputs[1];
        for (auto& block : blocks_) {
            block.set_full_input(current);  // 供 backward 使用
            aligned_vector<float> block_out;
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

    // GPU 常驻前向：整个 C2F 前向在 GPU 上执行，中间数据留在 GPU
    // 用于消除 C2F 内部多层 conv 的 CPU↔GPU 数据传输
    // 关键：必须保存每个 conv 的 forward 状态供 backward 使用
    // 优化：只在必要时download（backward需要的数据），中间数据尽量保持在GPU上
    mylib::result<AI::network::gpu::gpu_tensor, AI::network::network_error>
    forward_gpu_resident(
        const AI::network::gpu::gpu_tensor& input_gpu,
        int batch_size,
        AI::network::gpu::gpu_forward_dispatcher& dispatcher,
        // 所有 conv 的 GPU 权重（按顺序：cv1, blocks[0].cv1, blocks[0].cv2, ..., cv2）
        const std::vector<AI::network::gpu::gpu_tensor>& all_weights,
        const std::vector<AI::network::gpu::gpu_tensor>& all_biases,
        const std::vector<AI::network::gpu::gpu_tensor>& all_gammas,
        const std::vector<AI::network::gpu::gpu_tensor>& all_betas,
        std::vector<AI::network::gpu::gpu_tensor>& all_means,
        std::vector<AI::network::gpu::gpu_tensor>& all_vars,
        float bn_epsilon
    ) {
        using namespace AI::network;
        
        int hidden_channels = static_cast<int>(out_channels_ * expansion_);
        int spatial_size = input_height_ * input_width_;
        
        // 索引：cv1=0, blocks[0].cv1=1, blocks[0].cv2=2, ..., cv2=1+2*n_blocks_
        int idx = 0;
        
        // 保存 GPU 输入供 backward 复用（设备一致性：不下载 CPU 镜像）
        fwd_input_gpu_ = input_gpu;
        // D4 瘦身：保存后清空 CPU 全 0 镜像（backward 消费前 download 会重填）
        fwd_input_gpu_.host_data.clear();
        
        // CV1: 1x1 conv + BN + Activation
        auto cv1_out = cv1_->forward_gpu_resident(
            input_gpu, batch_size, dispatcher,
            all_weights[idx], all_biases[idx],
            true, all_gammas[idx], all_betas[idx], all_means[idx], all_vars[idx], bn_epsilon);
        if (!cv1_out.ok()) return cv1_out;
        idx++;
        
        // 保存 CV1 输出 GPU 供 backward 复用（CV1 act backward 输入）
        fwd_cv1_out_gpu_ = cv1_out.value();
        // D4 瘦身：保存后清空 CPU 全 0 镜像（backward 消费前 download 会重填）
        fwd_cv1_out_gpu_.host_data.clear();
        
        // Split 需要 CV1 输出的通道重排（无 GPU split shader）—— 唯一一次 download，
        // 顺带填充 cv1_->full_output 供 CPU fallback backward 使用
        std::vector<float> cv1_cpu;
        dispatcher.download_tensor(cv1_out.value(), cv1_cpu);
        cv1_->full_output = aligned_vector<float>(cv1_cpu.begin(), cv1_cpu.end());
        cv1_->output = cv1_->full_output;
        
        // Split: cv1_out → split_a + split_b
        size_t block_bytes = static_cast<size_t>(hidden_channels) * spatial_size;
        std::vector<float> split_a(batch_size * block_bytes);
        std::vector<float> split_b(batch_size * block_bytes);
        for (int b = 0; b < batch_size; ++b) {
            const float* src = cv1_cpu.data() + b * 2 * block_bytes;
            std::copy(src, src + block_bytes, split_a.data() + b * block_bytes);
            std::copy(src + block_bytes, src + 2 * block_bytes, split_b.data() + b * block_bytes);
        }
        
        // 上传 split 结果（block 0 输入 + concat 首两路）
        auto split_a_gpu = dispatcher.upload_tensor(split_a);
        auto split_b_gpu = dispatcher.upload_tensor(split_b);
        if (!split_a_gpu.ok() || !split_b_gpu.ok()) {
            return mylib::result<::AI::network::gpu::gpu_tensor, ::AI::network::network_error>::failure(
                ::AI::network::network_error::gpu_error);
        }
        
        // Bottleneck blocks（GPU 链：block i 输入 = block i-1 输出 GPU tensor，零传输；
        // block 间不再 download→upload 中转）
        std::vector<AI::network::gpu::gpu_tensor> block_gpus;
        block_gpus.push_back(split_a_gpu.value());
        block_gpus.push_back(split_b_gpu.value());
        
        // block 0 输入保存 CPU 镜像（split_b 已在 CPU，零下载），供 CPU fallback backward
        blocks_[0].set_full_input(aligned_vector<float>(split_b.begin(), split_b.end()));
        
        AI::network::gpu::gpu_tensor current_gpu = split_b_gpu.value();
        for (int bi = 0; bi < n_blocks_; ++bi) {
            // Bottleneck forward (GPU 常驻：内部不下载、不 upload，输出留 GPU)
            auto block_result = blocks_[bi].forward_gpu_resident(
                current_gpu, batch_size, dispatcher,
                all_weights[idx], all_biases[idx],      // block.cv1
                all_gammas[idx], all_betas[idx], all_means[idx], all_vars[idx],
                all_weights[idx + 1], all_biases[idx + 1],  // block.cv2
                all_gammas[idx + 1], all_betas[idx + 1], all_means[idx + 1], all_vars[idx + 1],
                bn_epsilon);
            if (!block_result.ok()) return block_result;
            idx += 2;
            
            block_gpus.push_back(block_result.value());
            current_gpu = block_result.value();
        }
        
        // GPU concat：[split_a, split_b, block0, ...] 通道维链式拼接（零传输）
        int concat_channels = (n_blocks_ + 2) * hidden_channels;
        AI::network::gpu::gpu_tensor concat_gpu = block_gpus[0];
        int cur_channels = hidden_channels;
        for (size_t gi = 1; gi < block_gpus.size(); ++gi) {
            auto cat = dispatcher.dispatch_concat2_forward_gpu(
                concat_gpu, cur_channels,
                block_gpus[gi], hidden_channels,
                input_height_, input_width_, batch_size);
            if (!cat.ok()) {
                return mylib::result<::AI::network::gpu::gpu_tensor, ::AI::network::network_error>::failure(
                    ::AI::network::network_error::gpu_error);
            }
            concat_gpu = cat.value();
            cur_channels += hidden_channels;
        }
        
        // 保存 concat GPU 供 cv2 backward 复用（避免 backward 再 upload）
        fwd_cv2_input_gpu_ = concat_gpu;
        // D4 瘦身：保存后清空 CPU 全 0 镜像（backward 消费前 download 会重填）
        fwd_cv2_input_gpu_.host_data.clear();
        
        // CV2: 1x1 conv + BN + Activation
        auto cv2_out = cv2_->forward_gpu_resident(
            concat_gpu, batch_size, dispatcher,
            all_weights[idx], all_biases[idx],
            true, all_gammas[idx], all_betas[idx], all_means[idx], all_vars[idx], bn_epsilon);
        
        if (!cv2_out.ok()) {
            return cv2_out;
        }
        
        // 保存 CV2 输出 GPU 供 backward 复用（CV2 act backward 输入）
        fwd_cv2_out_gpu_ = cv2_out.value();
        // D4 瘦身：保存后清空 CPU 全 0 镜像（backward 消费前 download 会重填）
        fwd_cv2_out_gpu_.host_data.clear();
        
        return cv2_out;
    }

    /**
     * @deprecated 已废弃 - 线程安全前向接口已改用 DAG 模式
     *
     * 替代方案：使用 forward() 写入成员变量 output
     */
    [[deprecated("请使用 forward() 或 DAG 接口")]]
    void forward_to(const aligned_vector<float>& batch_input, int batch_size,
                    aligned_vector<float>& batch_output,
                    aligned_vector<float>& buf_cv1_out,
                    aligned_vector<float>& buf_cv1_col,
                    aligned_vector<float>& buf_cv2_col,
                    int num_threads = 1) {
        int hidden_channels = static_cast<int>(out_channels_ * expansion_);
        int spatial_size = input_height_ * input_width_;
        int block_bytes = hidden_channels * spatial_size;

        assert(static_cast<int>(batch_input.size()) == batch_size * in_channels_ * spatial_size &&
               "c2f forward_to: batch_input.size() 不匹配");

        // CV1: 分割卷积（线程安全）
        cv1_->forward_to(batch_input, batch_size, buf_cv1_out, buf_cv1_col, num_threads);

        // 分割为两部分（连续内存块拷贝）
        aligned_vector<float> split_a(batch_size * block_bytes);
        aligned_vector<float> split_b(batch_size * block_bytes);
        assert(static_cast<int>(buf_cv1_out.size()) >= batch_size * 2 * block_bytes &&
               "c2f forward_to: buf_cv1_out.size() < batch_size * 2 * block_bytes");
        for (int b = 0; b < batch_size; ++b) {
            const float* src = buf_cv1_out.data() + b * 2 * block_bytes;
            std::copy(src, src + block_bytes, split_a.data() + b * block_bytes);
            std::copy(src + block_bytes, src + 2 * block_bytes, split_b.data() + b * block_bytes);
        }

        // Bottleneck块处理（线程安全）
        std::vector<aligned_vector<float>> block_outputs;
        block_outputs.push_back(std::move(split_a));
        block_outputs.push_back(split_b);  // 不能move，concat循环需要访问

        aligned_vector<float> current = block_outputs[1];
        for (auto& block : blocks_) {
            aligned_vector<float> block_out;
            aligned_vector<float> b_buf_cv1_out, b_buf_cv1_col, b_buf_cv2_col;
            block.forward_to(current, batch_size, block_out,
                           b_buf_cv1_out, b_buf_cv1_col, b_buf_cv2_col, num_threads);
            block_outputs.push_back(std::move(block_out));
            current = block_outputs.back();
        }

        // 拼接所有输出（连续内存块拷贝）
        int concat_channels = (n_blocks_ + 2) * hidden_channels;
        aligned_vector<float> concat_out(batch_size * concat_channels * spatial_size);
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
    
    void forward_gpu(const aligned_vector<float>& batch_input, 
                     aligned_vector<float>& batch_output, int batch_size) {
        input_ = batch_input;
        auto& gpu_mgr = compatible_gpu_manager::instance();
        
        int hidden_channels = static_cast<int>(out_channels_ * expansion_);
        int spatial_size = input_height_ * input_width_;
        
        // CV1: 分割卷积 (已有GPU支持)
        cv1_->forward(batch_input, batch_size);
        
        // GPU加速的分割操作
        aligned_vector<float> split_a, split_b;
        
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
        std::vector<aligned_vector<float>> block_outputs;
        block_outputs.push_back(split_a);
        block_outputs.push_back(split_b);
        
        aligned_vector<float> current = split_b;
        for (auto& block : blocks_) {
            aligned_vector<float> block_out;
            block.forward(current, block_out, batch_size);
            block_outputs.push_back(block_out);
            current = block_out;
        }
        
        // GPU加速的拼接操作
        aligned_vector<float> concat_out;
        
        if (gpu_mgr.is_gpu_available() && block_outputs.size() >= 2) {
            // 逐步拼接（GPU manager 接口仍用 std::vector<float>，需临时转换）
            std::vector<float> concat_tmp(block_outputs[0].begin(), block_outputs[0].end());
            std::vector<float> temp;
            
            for (size_t i = 1; i < block_outputs.size(); ++i) {
                int channels_a = static_cast<int>(concat_tmp.size() / (batch_size * spatial_size));
                int channels_b = hidden_channels;
                std::vector<float> block_i(block_outputs[i].begin(), block_outputs[i].end());

                if (auto r = gpu_mgr.run_concat_2(concat_tmp, block_i, temp,
                                                  batch_size, channels_a, channels_b,
                                                  input_height_, input_width_);
                    !r.ok()) {
                    print(MES::_war, "<C2f> 拼接失败: " + r.error_string());
                    return;
                }
                concat_tmp = std::move(temp);
            }
            concat_out.assign(concat_tmp.begin(), concat_tmp.end());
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
    
    void backward(const aligned_vector<float>& grad_output,
                  aligned_vector<float>& grad_input, int batch_size) {
        if (batch_size <= 0 || input_height_ <= 0 || input_width_ <= 0) return;

        rebuild_cv2_full_input_for_backward();

        int hidden_channels = static_cast<int>(out_channels_ * expansion_);
        int spatial_size = input_height_ * input_width_;
        int concat_channels = (n_blocks_ + 2) * hidden_channels;
        int block_bytes = hidden_channels * spatial_size;
        size_t per_batch_block = static_cast<size_t>(batch_size) * block_bytes;

        // 1. cv2 反向传播: grad_output → grad_concat
        aligned_vector<float> grad_concat;
        cv2_->backward(grad_output, &grad_concat, batch_size);

        size_t expected_concat = static_cast<size_t>(batch_size) * concat_channels * spatial_size;
        if (grad_concat.size() != expected_concat) {
            print(MES::_err, "[C2F backward] FATAL: grad_concat.size()={} != expected={}",
                  grad_concat.size(), expected_concat);
            abort();
        }

        // 2. 提取所有数据到 parts，然后释放 grad_concat
        size_t total_parts = 2 + static_cast<size_t>(n_blocks_);
        size_t parts_size = total_parts * per_batch_block;
        aligned_vector<float> parts(parts_size);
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

        grad_concat.clear();
        grad_concat.shrink_to_fit();

        // 3. Bottleneck 逐级反向传播（逆序）
        for (int bi = n_blocks_ - 1; bi >= 0; --bi) {
            aligned_vector<float> block_vec(
                block_grads + static_cast<size_t>(bi) * per_batch_block,
                block_grads + static_cast<size_t>(bi + 1) * per_batch_block);
            aligned_vector<float> block_grad_input;
            blocks_[bi].backward(block_vec, block_grad_input, batch_size);

            if (bi > 0) {
                float* prev_grad = block_grads + static_cast<size_t>(bi - 1) * per_batch_block;
                for (size_t i = 0; i < per_batch_block; ++i) {
                    prev_grad[i] += block_grad_input[i];
                }
            } else {
                for (size_t i = 0; i < per_batch_block; ++i) {
                    split_b[i] += block_grad_input[i];
                }
            }
        }

        // 4. 合并 split_a + split_b → 与 forward 一致的顺序布局
        {
            const float* old_a = parts.data();
            const float* old_b = parts.data() + per_batch_block;
            aligned_vector<float> merged(per_batch_block * 2);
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

    // GPU backward 结构体
    struct c2f_gpu_backward_result {
        AI::network::gpu::gpu_tensor grad_input;  // 给上游层的梯度（GPU）
        // 每个 conv 的权重梯度（CPU，已 download）
        struct conv_grad {
            std::vector<float> grad_weights;
            std::vector<float> grad_bias;
        };
        std::vector<conv_grad> conv_grads;  // 顺序: cv1, block0.cv1, block0.cv2, ..., cv2
    };

    // GPU backward：所有内部 conv 在 GPU 上 backward，中间梯度不下载
    AI::network::result<c2f_gpu_backward_result> backward_gpu(
        const AI::network::gpu::gpu_tensor& grad_output_gpu,
        AI::network::gpu::gpu_backward_dispatcher& bwd_disp,
        // 所有 conv 的 GPU 权重（顺序同 forward_gpu_resident）
        const std::vector<AI::network::gpu::gpu_tensor>& all_weights_gpu,
        const std::vector<AI::network::gpu::gpu_tensor>& all_gammas_gpu,
        const std::vector<AI::network::gpu::gpu_tensor>& all_means_gpu,
        const std::vector<AI::network::gpu::gpu_tensor>& all_vars_gpu,
        int batch_size, float bn_epsilon = 1e-5f) {

        using namespace AI::network;
        c2f_gpu_backward_result result;
        int hidden_channels = static_cast<int>(out_channels_ * expansion_);
        int spatial_size = input_height_ * input_width_;
        int concat_channels = (n_blocks_ + 2) * hidden_channels;
        int block_bytes = hidden_channels * spatial_size;
        size_t per_batch_block = static_cast<size_t>(batch_size) * block_bytes;

        // 安全检查：concat 数据必须在 forward 阶段填充
        // GPU 常驻路径优先复用 fwd_cv2_input_gpu_（设备一致性：GPU 层不下载/不重复上传）；
        // CPU forward 路径会 move concat_out_saved_ 到 cv2_->full_input，回退时从 CPU 数据 upload
        AI::network::gpu::gpu_tensor cv2_input_gpu;
        if (fwd_cv2_input_gpu_.buffer) {
            cv2_input_gpu = fwd_cv2_input_gpu_;
        } else {
            const aligned_vector<float>* concat_data = nullptr;
            if (!concat_out_saved_.empty()) {
                concat_data = &concat_out_saved_;
            } else if (!cv2_->full_input.empty()) {
                concat_data = &cv2_->full_input;
            }
            if (!concat_data) {
                print(MES::_war, "[C2F backward_gpu] concat数据为空(GPU+CPU均无)，回退CPU");
                return AI::network::result<c2f_gpu_backward_result>::failure(network_error::gpu_error);
            }
            auto uploaded = bwd_disp.upload_tensor(
                std::vector<float>(concat_data->begin(), concat_data->end()));
            if (!uploaded.ok()) return AI::network::result<c2f_gpu_backward_result>::failure(network_error::gpu_error);
            cv2_input_gpu = std::move(uploaded.value());
        }

        // 索引：cv1=0, blocks[0].cv1=1, blocks[0].cv2=2, ..., cv2=1+2*n_blocks_
        int idx_cv1 = 0;
        int idx_cv2 = 1 + 2 * n_blocks_;

        // === 阶段1: CV2 backward ===
        // 数学链：y = Act(BN(Gemm(x)))；CV2 的 bn_input = cv2_->gemm_pre_bn_gpu，
        // act_output = cv2 激活后输出（fwd_cv2_out_gpu_ 优先），mean/var 用 batch stats（forward 计算）
        if (!cv2_->gemm_pre_bn_gpu.buffer || !cv2_->bn->bn_output_gpu.buffer
            || !cv2_->bn->mean_gpu.buffer || !cv2_->bn->var_gpu.buffer) {
            print(MES::_war, "[C2F backward_gpu] CV2 BN 链数据缺失, 回退CPU");
            return AI::network::result<c2f_gpu_backward_result>::failure(network_error::gpu_error);
        }
        AI::network::gpu::gpu_tensor cv2_act_out_gpu;
        if (fwd_cv2_out_gpu_.buffer) {
            cv2_act_out_gpu = fwd_cv2_out_gpu_;
        } else if (!cv2_->full_output.empty()) {
            auto uploaded = bwd_disp.upload_tensor(
                std::vector<float>(cv2_->full_output.begin(), cv2_->full_output.end()));
            if (!uploaded.ok()) return AI::network::result<c2f_gpu_backward_result>::failure(network_error::gpu_error);
            cv2_act_out_gpu = std::move(uploaded.value());
        } else {
            print(MES::_war, "[C2F backward_gpu] CV2 激活后输出缺失, 回退CPU");
            return AI::network::result<c2f_gpu_backward_result>::failure(network_error::gpu_error);
        }

        auto cv2_bwd = bwd_disp.dispatch_conv_backward_decomposed_gpu(
            cv2_input_gpu,                // conv_input = concat 输出（CV2 输入）
            cv2_->gemm_pre_bn_gpu,           // bn_input = CV2 的 pre-BN GEMM 输出
            cv2_act_out_gpu,              // act_output = CV2 的激活后输出（Act backward 用）
            all_weights_gpu[idx_cv2],
            grad_output_gpu,
            all_gammas_gpu[idx_cv2],
            cv2_->bn->mean_gpu, cv2_->bn->var_gpu,  // batch stats（训练模式）
            batch_size, concat_channels, out_channels_,
            input_height_, input_width_,
            1, 1, 0,  // 1x1 conv
            input_height_, input_width_,  // out_height, out_width
            static_cast<int>(cv2_->act_type), bn_epsilon);
        if (!cv2_bwd.ok()) return AI::network::result<c2f_gpu_backward_result>::failure(network_error::gpu_error);
        print(MES::_log, "[C2F_BWD_GPU] cv2 decomposed backward 完成");

        // Download CV2 梯度
        c2f_gpu_backward_result::conv_grad cv2_grad;
        cv2_grad.grad_weights.assign(cv2_bwd.value().grad_weights.host_data.begin(),
                                     cv2_bwd.value().grad_weights.host_data.end());
        cv2_grad.grad_bias.assign(cv2_bwd.value().grad_bias.host_data.begin(),
                                  cv2_bwd.value().grad_bias.host_data.end());
        print(MES::_log, "[C2F_BWD_GPU] cv2 weights_size={} bias_size={}", cv2_grad.grad_weights.size(), cv2_grad.grad_bias.size());
        // 设备一致性：C2F 顶层 CV2 BN γ/β 梯度就地累加（与 CPU bn->backward 语义对齐）
        if (cv2_->bn && cv2_bwd.value().grad_beta.buffer) {
            std::vector<float> dg_tmp, db_tmp;
            bwd_disp.download_tensor(cv2_bwd.value().grad_gamma, dg_tmp);
            bwd_disp.download_tensor(cv2_bwd.value().grad_beta, db_tmp);
            if (cv2_->bn->dgamma.size() == cv2_->bn->gamma.size()) {
                std::fill(cv2_->bn->dgamma.begin(), cv2_->bn->dgamma.end(), 0.0f);
                std::fill(cv2_->bn->dbeta.begin(), cv2_->bn->dbeta.end(), 0.0f);
            } else {
                cv2_->bn->dgamma.assign(cv2_->bn->gamma.size(), 0.0f);
                cv2_->bn->dbeta.assign(cv2_->bn->beta.size(), 0.0f);
            }
            for (size_t k = 0; k < cv2_->bn->dgamma.size() && k < dg_tmp.size(); ++k) cv2_->bn->dgamma[k] += dg_tmp[k];
            for (size_t k = 0; k < cv2_->bn->dbeta.size() && k < db_tmp.size(); ++k) cv2_->bn->dbeta[k] += db_tmp[k];
        }
        // 预分配 conv_grads，最后填充
        result.conv_grads.resize(1 + 2 * n_blocks_ + 1);  // cv1 + blocks + cv2
        result.conv_grads[idx_cv2] = std::move(cv2_grad);

        // === 阶段2: Split grad_concat → parts ===
        print(MES::_log, "[C2F_BWD_GPU] 阶段2: split grad_concat, spatial_size={} concat_channels={} batch_size={}",
              spatial_size, concat_channels, batch_size);
        // 下载 grad_concat 到 CPU（不可避免，因为需要按通道重排）
        std::vector<float> grad_concat_cpu;
        bwd_disp.download_tensor(cv2_bwd.value().grad_input, grad_concat_cpu);
        print(MES::_log, "[C2F_BWD_GPU] grad_concat_cpu.size={} 期望={}", grad_concat_cpu.size(),
              static_cast<size_t>(batch_size) * concat_channels * spatial_size);

        // 拆分为 split_a, split_b, block_grads
        aligned_vector<float> parts(per_batch_block * (2 + n_blocks_));
        print(MES::_log, "[C2F_BWD_GPU] parts.size={} per_batch_block={} n_blocks={}", parts.size(), per_batch_block, n_blocks_);
        float* split_a = parts.data();
        float* split_b = split_a + per_batch_block;
        float* block_grads = split_b + per_batch_block;

        for (int b = 0; b < batch_size; ++b) {
            const float* src = grad_concat_cpu.data() + b * concat_channels * spatial_size;
            std::copy(src, src + block_bytes, split_a + b * block_bytes);
            std::copy(src + block_bytes, src + 2 * block_bytes, split_b + b * block_bytes);
            for (int bi = 0; bi < n_blocks_; ++bi) {
                std::copy(src + (bi + 2) * block_bytes,
                         src + (bi + 3) * block_bytes,
                         block_grads + (static_cast<size_t>(bi) * per_batch_block) + b * block_bytes);
            }
        }
        print(MES::_log, "[C2F_BWD_GPU] 阶段2 split 完成");

        // 释放 grad_concat_cpu
        grad_concat_cpu.clear();
        grad_concat_cpu.shrink_to_fit();

        // === 阶段3: Bottleneck blocks backward（逆序，GPU） ===
        print(MES::_log, "[C2F_BWD_GPU] 阶段3: {} 个 block backward", n_blocks_);
        for (int bi = n_blocks_ - 1; bi >= 0; --bi) {
            print(MES::_log, "[C2F_BWD_GPU] block[{}/{}] backward 开始", bi, n_blocks_);
            // 当前 block 的梯度
            aligned_vector<float> block_vec(
                block_grads + static_cast<size_t>(bi) * per_batch_block,
                block_grads + static_cast<size_t>(bi + 1) * per_batch_block);

            // Upload block 梯度到 GPU
            auto block_grad_gpu = bwd_disp.upload_tensor(
                std::vector<float>(block_vec.begin(), block_vec.end()));
            if (!block_grad_gpu.ok()) return AI::network::result<c2f_gpu_backward_result>::failure(network_error::gpu_error);

            // 获取 block forward 的状态
            // block forward 输入 = split_b（第一个 block）或前一个 block 的输出
            // block forward CV1 输出 = cv1 output
            // block forward CV2 输出 = block output
            // GPU 常驻路径：优先复用 forward 保存的 GPU buffer（避免重新 upload）

            // 获取 block 的 forward 输入（GPU 常驻优先，否则从 CPU 成员上传）
            AI::network::gpu::gpu_tensor block_fwd_input_gpu;
            if (blocks_[bi].fwd_input_gpu_.buffer) {
                block_fwd_input_gpu = blocks_[bi].fwd_input_gpu_;
            } else {
                const auto& block_fwd_input = blocks_[bi].get_full_input_ref();
                auto uploaded = bwd_disp.upload_tensor(
                    std::vector<float>(block_fwd_input.begin(), block_fwd_input.end()));
                if (!uploaded.ok()) return AI::network::result<c2f_gpu_backward_result>::failure(network_error::gpu_error);
                block_fwd_input_gpu = std::move(uploaded.value());
            }

            // CV1 输出（GPU 常驻优先）
            AI::network::gpu::gpu_tensor cv1_fwd_out_gpu;
            if (blocks_[bi].fwd_cv1_out_gpu_.buffer) {
                cv1_fwd_out_gpu = blocks_[bi].fwd_cv1_out_gpu_;
            } else {
                const auto& cv1_fwd_out = blocks_[bi].get_cv1()->full_output;
                auto uploaded = bwd_disp.upload_tensor(
                    std::vector<float>(cv1_fwd_out.begin(), cv1_fwd_out.end()));
                if (!uploaded.ok()) return AI::network::result<c2f_gpu_backward_result>::failure(network_error::gpu_error);
                cv1_fwd_out_gpu = std::move(uploaded.value());
            }

            // CV2 输出（GPU 常驻优先）
            AI::network::gpu::gpu_tensor cv2_fwd_out_gpu;
            if (blocks_[bi].fwd_cv2_out_gpu_.buffer) {
                cv2_fwd_out_gpu = blocks_[bi].fwd_cv2_out_gpu_;
            } else {
                const auto& cv2_fwd_out = blocks_[bi].get_cv2()->full_output;
                auto uploaded = bwd_disp.upload_tensor(
                    std::vector<float>(cv2_fwd_out.begin(), cv2_fwd_out.end()));
                if (!uploaded.ok()) return AI::network::result<c2f_gpu_backward_result>::failure(network_error::gpu_error);
                cv2_fwd_out_gpu = std::move(uploaded.value());
            }

            // Block backward（GPU）
            auto block_bwd = blocks_[bi].backward_gpu(
                block_grad_gpu.value(),
                block_fwd_input_gpu,
                cv1_fwd_out_gpu,
                cv2_fwd_out_gpu,
                bwd_disp,
                all_weights_gpu[1 + 2 * bi],      // block.cv1 weight
                all_gammas_gpu[1 + 2 * bi],        // block.cv1 gamma
                all_means_gpu[1 + 2 * bi],         // block.cv1 mean (兼容，内部用 batch stats)
                all_vars_gpu[1 + 2 * bi],          // block.cv1 var
                all_weights_gpu[1 + 2 * bi + 1],   // block.cv2 weight
                all_gammas_gpu[1 + 2 * bi + 1],    // block.cv2 gamma
                all_means_gpu[1 + 2 * bi + 1],     // block.cv2 mean (兼容)
                all_vars_gpu[1 + 2 * bi + 1],      // block.cv2 var
                batch_size, bn_epsilon);
            if (!block_bwd.ok()) {
                print(MES::_err, "[C2F_BWD_GPU] block[{}] backward 失败!", bi);
                return AI::network::result<c2f_gpu_backward_result>::failure(network_error::gpu_error);
            }
            print(MES::_log, "[C2F_BWD_GPU] block[{}/{}] backward 完成", bi, n_blocks_);

            // 保存 block 的权重梯度
            result.conv_grads[1 + 2 * bi].grad_weights = std::move(block_bwd.value().cv1_grad_weights);
            result.conv_grads[1 + 2 * bi].grad_bias = std::move(block_bwd.value().cv1_grad_bias);
            result.conv_grads[1 + 2 * bi + 1].grad_weights = std::move(block_bwd.value().cv2_grad_weights);
            result.conv_grads[1 + 2 * bi + 1].grad_bias = std::move(block_bwd.value().cv2_grad_bias);

            // Download block grad_input 并累加到上游
            // （必须显式 download：GPU 残差 add 路径产生的 grad_input buffer
            //  host_data 未填充，直接读 host_data 会得到全 0）
            std::vector<float> block_grad_input_cpu;
            bwd_disp.download_tensor(block_bwd.value().grad_input, block_grad_input_cpu);

            if (bi > 0) {
                float* prev_grad = block_grads + static_cast<size_t>(bi - 1) * per_batch_block;
                for (size_t i = 0; i < per_batch_block; ++i) {
                    prev_grad[i] += block_grad_input_cpu[i];
                }
            } else {
                for (size_t i = 0; i < per_batch_block; ++i) {
                    split_b[i] += block_grad_input_cpu[i];
                }
            }
        }

        // === 阶段4: 合并 split_a + split_b ===
        {
            const float* old_a = parts.data();
            const float* old_b = parts.data() + per_batch_block;
            aligned_vector<float> merged(per_batch_block * 2);
            for (int b = 0; b < batch_size; ++b) {
                std::copy(old_a + b * block_bytes, old_a + (b + 1) * block_bytes,
                          merged.data() + b * 2 * block_bytes);
                std::copy(old_b + b * block_bytes, old_b + (b + 1) * block_bytes,
                          merged.data() + (2 * b + 1) * block_bytes);
            }
            parts = std::move(merged);
        }

        // === 阶段5: CV1 backward（GPU） ===
        // 获取 cv1 forward 输入（C2F 层输入）—— GPU 常驻优先，否则从 CPU 上传
        AI::network::gpu::gpu_tensor cv1_fwd_input_gpu;
        if (fwd_input_gpu_.buffer) {
            cv1_fwd_input_gpu = fwd_input_gpu_;
        } else {
            auto uploaded = bwd_disp.upload_tensor(
                std::vector<float>(input_.begin(), input_.end()));
            if (!uploaded.ok()) return AI::network::result<c2f_gpu_backward_result>::failure(network_error::gpu_error);
            cv1_fwd_input_gpu = std::move(uploaded.value());
        }
        if (!cv1_->gemm_pre_bn_gpu.buffer || !cv1_->bn->bn_output_gpu.buffer
            || !cv1_->bn->mean_gpu.buffer || !cv1_->bn->var_gpu.buffer) {
            print(MES::_war, "[C2F backward_gpu] CV1 BN 链数据缺失, 回退CPU");
            return AI::network::result<c2f_gpu_backward_result>::failure(network_error::gpu_error);
        }

        // parts 作为 cv1 的 grad_output
        auto parts_gpu = bwd_disp.upload_tensor(
            std::vector<float>(parts.begin(), parts.end()));
        if (!parts_gpu.ok()) return AI::network::result<c2f_gpu_backward_result>::failure(network_error::gpu_error);
        // CV1 激活后输出（fwd_cv1_out_gpu_ 优先 —— GPU 常驻零上传）
        AI::network::gpu::gpu_tensor cv1_act_out_gpu;
        if (fwd_cv1_out_gpu_.buffer) {
            cv1_act_out_gpu = fwd_cv1_out_gpu_;
        } else if (!cv1_->full_output.empty()) {
            auto uploaded = bwd_disp.upload_tensor(
                std::vector<float>(cv1_->full_output.begin(), cv1_->full_output.end()));
            if (!uploaded.ok()) return AI::network::result<c2f_gpu_backward_result>::failure(network_error::gpu_error);
            cv1_act_out_gpu = std::move(uploaded.value());
        } else {
            print(MES::_war, "[C2F backward_gpu] CV1 激活后输出缺失, 回退CPU");
            return AI::network::result<c2f_gpu_backward_result>::failure(network_error::gpu_error);
        }

        auto cv1_bwd = bwd_disp.dispatch_conv_backward_decomposed_gpu(
            cv1_fwd_input_gpu,               // conv_input = C2F 输入
            cv1_->gemm_pre_bn_gpu,           // bn_input = CV1 的 pre-BN GEMM 输出
            cv1_act_out_gpu,                 // act_output = CV1 的激活后输出（Act backward 用）
            all_weights_gpu[idx_cv1],
            parts_gpu.value(),
            all_gammas_gpu[idx_cv1],
            cv1_->bn->mean_gpu, cv1_->bn->var_gpu,  // batch stats（训练模式）
            batch_size, in_channels_, out_channels_,
            input_height_, input_width_,
            1, 1, 0,  // 1x1 conv
            input_height_, input_width_,  // out_height, out_width
            static_cast<int>(cv1_->act_type), bn_epsilon);
        if (!cv1_bwd.ok()) return AI::network::result<c2f_gpu_backward_result>::failure(network_error::gpu_error);

        // Download CV1 梯度
        c2f_gpu_backward_result::conv_grad cv1_grad;
        cv1_grad.grad_weights.assign(cv1_bwd.value().grad_weights.host_data.begin(),
                                     cv1_bwd.value().grad_weights.host_data.end());
        cv1_grad.grad_bias.assign(cv1_bwd.value().grad_bias.host_data.begin(),
                                  cv1_bwd.value().grad_bias.host_data.end());
        // 设备一致性：C2F 顶层 CV1 BN γ/β 梯度就地累加（与 CPU bn->backward 语义对齐）
        if (cv1_->bn && cv1_bwd.value().grad_beta.buffer) {
            std::vector<float> dg_tmp, db_tmp;
            bwd_disp.download_tensor(cv1_bwd.value().grad_gamma, dg_tmp);
            bwd_disp.download_tensor(cv1_bwd.value().grad_beta, db_tmp);
            if (cv1_->bn->dgamma.size() == cv1_->bn->gamma.size()) {
                std::fill(cv1_->bn->dgamma.begin(), cv1_->bn->dgamma.end(), 0.0f);
                std::fill(cv1_->bn->dbeta.begin(), cv1_->bn->dbeta.end(), 0.0f);
            } else {
                cv1_->bn->dgamma.assign(cv1_->bn->gamma.size(), 0.0f);
                cv1_->bn->dbeta.assign(cv1_->bn->beta.size(), 0.0f);
            }
            for (size_t k = 0; k < cv1_->bn->dgamma.size() && k < dg_tmp.size(); ++k) cv1_->bn->dgamma[k] += dg_tmp[k];
            for (size_t k = 0; k < cv1_->bn->dbeta.size() && k < db_tmp.size(); ++k) cv1_->bn->dbeta[k] += db_tmp[k];
        }
        result.conv_grads[idx_cv1] = std::move(cv1_grad);

        result.grad_input = std::move(cv1_bwd.value().grad_input);
        return AI::network::result<c2f_gpu_backward_result>::success(std::move(result));
    }

    // 将 GPU backward 返回的权重梯度累加到各 conv 层的 dw/db
    // conv_grads 顺序: cv1, block0.cv1, block0.cv2, ..., cv2
    void apply_gpu_weight_grads(const std::vector<c2f_gpu_backward_result::conv_grad>& grads) {
        if (grads.empty()) return;

        // CPU 路径各 conv->backward 每 pass 开头清零 dw/db（conv_layer.cpp:667）；
        // GPU 常驻路径不走 backward，先清零再累加，防止跨 epoch 叠加
        std::fill(cv1_->dw.begin(), cv1_->dw.end(), 0.0f);
        std::fill(cv1_->db.begin(), cv1_->db.end(), 0.0f);
        for (auto& block : blocks_) {
            auto* bcv1 = block.get_cv1();
            auto* bcv2 = block.get_cv2();
            if (bcv1) { std::fill(bcv1->dw.begin(), bcv1->dw.end(), 0.0f); std::fill(bcv1->db.begin(), bcv1->db.end(), 0.0f); }
            if (bcv2) { std::fill(bcv2->dw.begin(), bcv2->dw.end(), 0.0f); std::fill(bcv2->db.begin(), bcv2->db.end(), 0.0f); }
        }
        std::fill(cv2_->dw.begin(), cv2_->dw.end(), 0.0f);
        std::fill(cv2_->db.begin(), cv2_->db.end(), 0.0f);

        // CV1
        if (grads[0].grad_weights.size() == cv1_->weights.size()) {
            for (size_t k = 0; k < cv1_->weights.size(); ++k)
                cv1_->dw[k] += grads[0].grad_weights[k];
            for (size_t k = 0; k < cv1_->bias.size(); ++k)
                cv1_->db[k] += grads[0].grad_bias[k];
            clip_weight_grads_inplace(cv1_->dw, cv1_->db);
        }

        // Blocks
        for (size_t bi = 0; bi < blocks_.size(); ++bi) {
            size_t idx_cv1 = 1 + 2 * bi;
            size_t idx_cv2 = idx_cv1 + 1;
            if (idx_cv2 >= grads.size()) break;

            auto* cv1_ref = blocks_[bi].get_cv1();
            auto* cv2_ref = blocks_[bi].get_cv2();

            if (cv1_ref && grads[idx_cv1].grad_weights.size() == cv1_ref->weights.size()) {
                for (size_t k = 0; k < cv1_ref->weights.size(); ++k)
                    cv1_ref->dw[k] += grads[idx_cv1].grad_weights[k];
                for (size_t k = 0; k < cv1_ref->bias.size(); ++k)
                    cv1_ref->db[k] += grads[idx_cv1].grad_bias[k];
                clip_weight_grads_inplace(cv1_ref->dw, cv1_ref->db);
            }
            if (cv2_ref && grads[idx_cv2].grad_weights.size() == cv2_ref->weights.size()) {
                for (size_t k = 0; k < cv2_ref->weights.size(); ++k)
                    cv2_ref->dw[k] += grads[idx_cv2].grad_weights[k];
                for (size_t k = 0; k < cv2_ref->bias.size(); ++k)
                    cv2_ref->db[k] += grads[idx_cv2].grad_bias[k];
                clip_weight_grads_inplace(cv2_ref->dw, cv2_ref->db);
            }
        }

        // CV2
        size_t cv2_idx = grads.size() - 1;
        if (cv2_idx < grads.size() && grads[cv2_idx].grad_weights.size() == cv2_->weights.size()) {
            for (size_t k = 0; k < cv2_->weights.size(); ++k)
                cv2_->dw[k] += grads[cv2_idx].grad_weights[k];
            for (size_t k = 0; k < cv2_->bias.size(); ++k)
                cv2_->db[k] += grads[cv2_idx].grad_bias[k];
            clip_weight_grads_inplace(cv2_->dw, cv2_->db);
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
    void collect_parameters(aligned_vector<float>& out) const {
        out.insert(out.end(), cv1_->weights.begin(), cv1_->weights.end());
        out.insert(out.end(), cv1_->bias.begin(), cv1_->bias.end());
        for (const auto& block : blocks_) {
            block.collect_parameters(out);
        }
        out.insert(out.end(), cv2_->weights.begin(), cv2_->weights.end());
        out.insert(out.end(), cv2_->bias.begin(), cv2_->bias.end());
    }

    // 从 params 的 offset 位置加载参数，offset 会被递增
    void load_parameters(const aligned_vector<float>& params, size_t& offset) {
        auto copy = [&](aligned_vector<float>& dst, size_t n) {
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
                               aligned_vector<float>& vw, aligned_vector<float>& vb) {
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
            // BN 参数更新（修复：此前 BN gamma/beta 未更新导致冻结）
            if (conv->use_bn && conv->bn) {
                for (size_t i = 0; i < conv->bn->gamma.size(); ++i) {
                    conv->bn->gamma[i] -= learning_rate * conv->bn->dgamma[i];
                    conv->bn->gamma[i] = std::clamp(conv->bn->gamma[i], -10.0f, 10.0f);
                }
                for (size_t i = 0; i < conv->bn->beta.size(); ++i) {
                    conv->bn->beta[i] -= learning_rate * conv->bn->dbeta[i];
                    conv->bn->beta[i] = std::clamp(conv->bn->beta[i], -10.0f, 10.0f);
                }
            }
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
    aligned_vector<float> input;
    aligned_vector<float> output;

    // 保存中间状态供反向传播使用
    // forward_cpu 中 concat_out 是局部变量，cv2_->forward 保存了其引用，
    // forward 返回后 concat_out 被销毁，cv2_->input 变成悬空指针。
    // 保存为成员变量供 backward 安全访问。
    aligned_vector<float> concat_out_saved_;
    aligned_vector<float> c2f_output_;  // forward_batch_slice 保存的完整 batch 输出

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

    // CPU fallback backward 是否具备完整状态：
    // GPU 常驻路径（forward_gpu_resident）不维护 CPU 镜像成员，仅 CPU forward
    // （forward_cpu/forward_batch_slice）填充 cv2_->full_input/input_；
    // GPU backward 失败后的 CPU 回退需先检查，避免读取空成员崩溃
    bool has_cpu_backward_state() const {
        return !input_.empty() && !cv2_->full_input.empty();
    }

private:
    // dw/db 权重梯度裁剪：联合 max_abs 超过 max_norm 时整体缩放
    // 与 conv_layer.cpp:894-906（conv backward 内部裁剪）同款语义；
    // GPU 链的 dw/db 在 apply_gpu_weight_grads 累加后需补同款裁剪
    static void clip_weight_grads_inplace(
        AI::network::core::aligned_vector<float>& dw,
        AI::network::core::aligned_vector<float>& db,
        float max_norm = 10.0f) {
        float max_abs = 0.0f;
        for (float v : dw) { float a = std::abs(v); if (a > max_abs) max_abs = a; }
        for (float v : db) { float a = std::abs(v); if (a > max_abs) max_abs = a; }
        if (max_abs > max_norm) {
            float scale = max_norm / max_abs;
            for (float& v : dw) v *= scale;
            for (float& v : db) v *= scale;
        }
    }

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

    aligned_vector<float> input_;
    AI::network::gpu::compute_backend backend_ = AI::network::gpu::compute_backend::CPU;

    // GPU 常驻路径：保存 C2F 输入的 GPU buffer，供 backward 复用（避免重新 upload）
    AI::network::gpu::gpu_tensor fwd_input_gpu_;

    // GPU 常驻路径：CV1/CV2 的 forward 输出 + concat（CV2 输入）GPU buffer，
    // backward 直接从 GPU buffer 读取（设备一致性：GPU 层不下载）
    AI::network::gpu::gpu_tensor fwd_cv1_out_gpu_;
    AI::network::gpu::gpu_tensor fwd_cv2_out_gpu_;
    AI::network::gpu::gpu_tensor fwd_cv2_input_gpu_;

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
