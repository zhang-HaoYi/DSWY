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
#include "../../../core/aligned_allocator.h"
#include <vector>
#include <memory>
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <optional>

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {
namespace layers {

template<typename T>
using aligned_vector = AI::network::core::aligned_vector<T>;

// SPPF（Spatial Pyramid Pooling - Fast）
class sppf_layer {
public:
    // GPU 常驻状态：保存 forward 中间的 GPU tensor，供 backward 直接消费
    // 遵循"设备一致性 + 最少传输"原则：GPU 层不下载，传 GPU 数据
    struct gpu_resident_state {
        AI::network::gpu::gpu_tensor cv1_out;    // cv1 输出（激活后）
        AI::network::gpu::gpu_tensor pool1;      // 第一次 maxpool 输出
        AI::network::gpu::gpu_tensor pool2;      // 第二次 maxpool 输出
        AI::network::gpu::gpu_tensor pool3;      // 第三次 maxpool 输出
        AI::network::gpu::gpu_tensor concat3;    // 4路拼接输出
        AI::network::gpu::gpu_tensor cv2_out;    // cv2 输出（激活后）
    };

    sppf_layer(int in_channels, int out_channels, int kernel_size = 5)
        : in_channels_(in_channels),
          out_channels_(out_channels),
          kernel_size_(kernel_size) {
        
        hidden_channels_ = in_channels / 2;
        
        // CV1: 通道压缩
        cv1_ = std::make_unique<AI::network::layers::conv2d_layer>(
            in_channels, hidden_channels_, 1, 1, 0,
            AI::network::core::_LEAKY_RELU
        );
        cv1_->enable_bn();

        // CV2: 通道恢复（输入为4倍hidden_channels）
        cv2_ = std::make_unique<AI::network::layers::conv2d_layer>(
            hidden_channels_ * 4, out_channels, 1, 1, 0,
            AI::network::core::_LEAKY_RELU
        );
        cv2_->enable_bn();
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
    
    // batch分片前向：只处理batch [b0, b1)，写入batch_output对应偏移
    // 线程安全：不同[b0,b1)写不相交内存区间
    void forward_batch_slice(const aligned_vector<float>& batch_input,
                             aligned_vector<float>& batch_output,
                             int batch_size, int b0, int b1,
                             int num_threads = 1) {
        print(MES::_log, "[SPPF forward_batch_slice] in={} out={} b0={} b1={} batch_input.size()={} batch_output.size()={} H={} W={}",
              in_channels_, out_channels_, b0, b1, batch_input.size(), batch_output.size(), input_height_, input_width_);
        assert(b0 >= 0 && b1 <= batch_size && b0 < b1 &&
               "sppf forward_batch_slice: 无效的batch范围");

        int spatial_size = input_height_ * input_width_;
        int slice_size = b1 - b0;

        // 提取子batch输入
        aligned_vector<float> sub_input(batch_input.data() + static_cast<size_t>(b0) * in_channels_ * spatial_size,
                                        batch_input.data() + static_cast<size_t>(b1) * in_channels_ * spatial_size);

        // CV1: 通道压缩（子batch）
        cv1_->forward(sub_input, slice_size, num_threads);

        // MaxPool x3（子batch）— 与 forward_cpu 对齐
        aligned_vector<float> pool1, pool2, pool3;
        max_pool_same(cv1_->output, pool1, slice_size, hidden_channels_,
                     input_height_, input_width_, kernel_size_);
        max_pool_same(pool1, pool2, slice_size, hidden_channels_,
                     input_height_, input_width_, kernel_size_);
        max_pool_same(pool2, pool3, slice_size, hidden_channels_,
                     input_height_, input_width_, kernel_size_);

        // 注意：不保存 cv1_output_/pool*_output_ 到成员变量
        // forward_batch_slice 被并发调用，写入成员变量会造成数据竞争
        // backward 入口已无条件重跑 forward_cpu 来填充完整的 batch 状态

        // 4路拼接（子batch）— [cv1_out, pool1, pool2, pool3]
        int hc4 = hidden_channels_ * 4;
        aligned_vector<float> concat_out(slice_size * hc4 * spatial_size);
        int block = hidden_channels_ * spatial_size;
        for (int b = 0; b < slice_size; ++b) {
            const float* cv1_ptr = cv1_->output.data() + b * block;
            const float* p1_ptr = pool1.data() + b * block;
            const float* p2_ptr = pool2.data() + b * block;
            const float* p3_ptr = pool3.data() + b * block;
            float* dst = concat_out.data() + b * hc4 * spatial_size;
            std::copy(cv1_ptr, cv1_ptr + block, dst);
            std::copy(p1_ptr, p1_ptr + block, dst + block);
            std::copy(p2_ptr, p2_ptr + block, dst + 2 * block);
            std::copy(p3_ptr, p3_ptr + block, dst + 3 * block);
        }

        // CV2: 通道恢复（子batch）
        cv2_->forward(concat_out, slice_size, num_threads);

        // 写入batch_output对应偏移
        int out_offset = b0 * out_channels_ * spatial_size;
        std::copy(cv2_->output.begin(), cv2_->output.end(),
                  batch_output.begin() + out_offset);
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
        int spatial_size = input_height_ * input_width_;

        assert(static_cast<int>(batch_input.size()) == batch_size * in_channels_ * spatial_size &&
               "sppf forward_cpu: batch_input.size() 不匹配");

        input_ = batch_input;
        cv1_->full_input = batch_input;  // 供 backward 使用
        cv1_->forward(batch_input, batch_size, num_threads);
        cv1_->full_output = cv1_->output;  // 供 backward 使用

        assert(static_cast<int>(cv1_->output.size()) == batch_size * hidden_channels_ * spatial_size &&
               "sppf forward_cpu: cv1_->output.size() 不匹配");

        aligned_vector<float> pool1;
        max_pool_same(cv1_->output, pool1, batch_size, hidden_channels_,
                     input_height_, input_width_, kernel_size_);
        aligned_vector<float> pool2;
        max_pool_same(pool1, pool2, batch_size, hidden_channels_,
                     input_height_, input_width_, kernel_size_);
        aligned_vector<float> pool3;
        max_pool_same(pool2, pool3, batch_size, hidden_channels_,
                     input_height_, input_width_, kernel_size_);

        cv1_output_ = cv1_->output;
        pool1_output_ = pool1;
        pool2_output_ = pool2;
        pool3_output_ = pool3;

        int hc4 = hidden_channels_ * 4;
        aligned_vector<float> concat_out(batch_size * hc4 * spatial_size);
        int block = hidden_channels_ * spatial_size;
        assert(static_cast<int>(pool1.size()) >= batch_size * block &&
               "sppf concat: pool1.size() 不匹配");
        assert(static_cast<int>(pool2.size()) >= batch_size * block &&
               "sppf concat: pool2.size() 不匹配");
        assert(static_cast<int>(pool3.size()) >= batch_size * block &&
               "sppf concat: pool3.size() 不匹配");
        for (int b = 0; b < batch_size; ++b) {
            const float* cv1_ptr = cv1_->output.data() + b * block;
            const float* p1_ptr = pool1.data() + b * block;
            const float* p2_ptr = pool2.data() + b * block;
            const float* p3_ptr = pool3.data() + b * block;
            float* dst = concat_out.data() + b * hc4 * spatial_size;
            std::copy(cv1_ptr, cv1_ptr + block, dst);
            std::copy(p1_ptr, p1_ptr + block, dst + block);
            std::copy(p2_ptr, p2_ptr + block, dst + 2 * block);
            std::copy(p3_ptr, p3_ptr + block, dst + 3 * block);
        }

        cv2_->full_input = concat_out;  // 供 backward 使用
        cv2_->forward(concat_out, batch_size, num_threads);
        cv2_->full_output = cv2_->output;  // 供 backward 使用
        batch_output = cv2_->output;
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
        int spatial_size = input_height_ * input_width_;

        assert(static_cast<int>(batch_input.size()) == batch_size * in_channels_ * spatial_size &&
               "sppf forward_to: batch_input.size() 不匹配");

        cv1_->forward_to(batch_input, batch_size, buf_cv1_out, buf_cv1_col, num_threads);

        assert(static_cast<int>(buf_cv1_out.size()) == batch_size * hidden_channels_ * spatial_size &&
               "sppf forward_to: buf_cv1_out.size() 不匹配");

        aligned_vector<float> pool1;
        max_pool_same(buf_cv1_out, pool1, batch_size, hidden_channels_,
                     input_height_, input_width_, kernel_size_);
        aligned_vector<float> pool2;
        max_pool_same(pool1, pool2, batch_size, hidden_channels_,
                     input_height_, input_width_, kernel_size_);

        int hc4 = hidden_channels_ * 4;
        aligned_vector<float> concat_out(batch_size * hc4 * spatial_size);
        int block = hidden_channels_ * spatial_size;
        assert(static_cast<int>(pool1.size()) >= batch_size * block &&
               "sppf concat: pool1.size() 不匹配");
        assert(static_cast<int>(pool2.size()) >= batch_size * block &&
               "sppf concat: pool2.size() 不匹配");
        for (int b = 0; b < batch_size; ++b) {
            const float* cv1_ptr = buf_cv1_out.data() + b * block;
            const float* p1_ptr = pool1.data() + b * block;
            const float* p2_ptr = pool2.data() + b * block;
            float* dst = concat_out.data() + b * hc4 * spatial_size;
            std::copy(cv1_ptr, cv1_ptr + block, dst);
            std::copy(p1_ptr, p1_ptr + block, dst + block);
            std::copy(p2_ptr, p2_ptr + block, dst + 2 * block);
            std::copy(p1_ptr, p1_ptr + block, dst + 3 * block);
        }

        cv2_->forward_to(concat_out, batch_size, batch_output, buf_cv2_col, num_threads);
    }
    
    void forward_gpu(const aligned_vector<float>& batch_input,
                     aligned_vector<float>& batch_output, int batch_size) {
        input_ = batch_input;
        auto& gpu_mgr = compatible_gpu_manager::instance();
        
        // CV1: 通道压缩 (已有GPU支持)
        cv1_->forward(batch_input, batch_size);
        
        int spatial_size = input_height_ * input_width_;
        
        aligned_vector<float> pool1, pool2;

        if (gpu_mgr.is_gpu_available()) {
            // GPU manager 接口仍用 std::vector<float>，需临时转换
            std::vector<float> cv1_out_tmp(cv1_->output.begin(), cv1_->output.end());
            std::vector<float> pool1_tmp, pool2_tmp;

            // GPU加速的最大池化
            if (auto r = gpu_mgr.run_max_pool_same(cv1_out_tmp, pool1_tmp, batch_size, hidden_channels_,
                                                   input_height_, input_width_, kernel_size_);
                !r.ok()) {
                print(MES::_war, "<SPPF> 第一次MaxPool失败: " + r.error_string());
                return;
            }

            if (auto r = gpu_mgr.run_max_pool_same(pool1_tmp, pool2_tmp, batch_size, hidden_channels_,
                                                   input_height_, input_width_, kernel_size_);
                !r.ok()) {
                print(MES::_war, "<SPPF> 第二次MaxPool失败: " + r.error_string());
                return;
            }

            pool1.assign(pool1_tmp.begin(), pool1_tmp.end());
            pool2.assign(pool2_tmp.begin(), pool2_tmp.end());
        } else {
            // CPU回退
            max_pool_same(cv1_->output, pool1, batch_size, hidden_channels_,
                         input_height_, input_width_, kernel_size_);
            max_pool_same(pool1, pool2, batch_size, hidden_channels_,
                         input_height_, input_width_, kernel_size_);
        }
        
        // 存储中间结果供 backward 使用
        cv1_output_ = cv1_->output;
        pool1_output_ = pool1;
        pool2_output_ = pool2;
        
        // GPU加速的4路拼接
        aligned_vector<float> concat_out;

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
    
    void backward(const aligned_vector<float>& grad_output,
                  aligned_vector<float>& grad_input, int batch_size) {
        if (batch_size <= 0 || input_height_ <= 0 || input_width_ <= 0) return;

        int spatial_size = input_height_ * input_width_;
        print(MES::_log, "[SPPF backward] 入口: grad_output.size()={}, batch_size={}, this->input.size()={}, input_height_={}, input_width_={}",
              grad_output.size(), batch_size, this->input.size(), input_height_, input_width_);

        // 复用 GPU 前向保存的 pool 中间状态（save_gpu_forward_state 已填充
        // cv1_output_/pool1/2/3_output_ + cv1_/cv2_ full_input/full_output）；
        // 仅当状态缺失（forward_batch_slice 并发路径不保存完整 batch 状态）时，
        // 才重跑 forward_cpu 重建 —— 与 CPU sppf backward 路由完全一致
        if (!has_saved_state(batch_size)) {
            // batch 变更时 this->input 可能未同步（旧 batch 数据或为空），校验后再重跑 forward_cpu
            size_t expect_input = static_cast<size_t>(batch_size) * in_channels_ *
                                  input_height_ * input_width_;
            if (this->input.size() != expect_input) {
                print(MES::_war, "[SPPF backward] 状态缺失且输入尺寸不匹配(实际={},期望={})，跳过 forward_cpu 重跑",
                      this->input.size(), expect_input);
            } else {
                aligned_vector<float> full_output;
                forward_cpu(this->input, full_output, batch_size);
                print(MES::_log, "[SPPF backward] forward_cpu重跑完成(状态缺失)");
            }
        } else {
            print(MES::_log, "[SPPF backward] 复用前向保存的 pool 状态");
        }

        // 1. cv2 反向传播: grad_output → grad_concat
        aligned_vector<float> grad_concat;
        cv2_->backward(grad_output, &grad_concat, batch_size);
        print(MES::_log, "[SPPF backward] cv2.backward 完成, grad_concat.size()={}", grad_concat.size());

        // 2. 分割 grad_concat 为 4 份（通道维）
        //    顺序: [cv1_out(0:hidden), pool1(hidden:2h), pool2(2h:3h), pool3(3h:4h)]
        aligned_vector<float> grad_cv1_out(batch_size * hidden_channels_ * spatial_size);
        aligned_vector<float> grad_pool1(batch_size * hidden_channels_ * spatial_size);
        aligned_vector<float> grad_pool2(batch_size * hidden_channels_ * spatial_size);
        aligned_vector<float> grad_pool3(batch_size * hidden_channels_ * spatial_size);
        
        for (int b = 0; b < batch_size; ++b) {
            for (int c = 0; c < hidden_channels_; ++c) {
                for (int s = 0; s < spatial_size; ++s) {
                    int base = b * 4 * hidden_channels_ * spatial_size + c * spatial_size + s;
                    int out = b * hidden_channels_ * spatial_size + c * spatial_size + s;
                    grad_cv1_out[out] = grad_concat[base];                                  // 第0份: cv1_out
                    grad_pool1[out]   = grad_concat[base + 1 * hidden_channels_ * spatial_size]; // 第1份: pool1
                    grad_pool2[out]   = grad_concat[base + 2 * hidden_channels_ * spatial_size]; // 第2份: pool2
                    grad_pool3[out]   = grad_concat[base + 3 * hidden_channels_ * spatial_size]; // 第3份: pool3
                }
            }
        }
        print(MES::_log, "[SPPF backward] split 完成, pool3.size()={}", grad_pool3.size());

        // 3. 三级 MaxPool 梯度链: pool3 → pool2 → pool1 → cv1
        aligned_vector<float> grad_pool2_accum = grad_pool2;

        // pool3 → pool2
        aligned_vector<float> grad_pool2_from_pool3;
        max_pool_same_backward(pool3_output_, pool2_output_, grad_pool3,
                              grad_pool2_from_pool3, batch_size, hidden_channels_,
                              input_height_, input_width_, kernel_size_);
        print(MES::_log, "[SPPF backward] pool3→pool2 完成");
        for (size_t i = 0; i < grad_pool2_accum.size(); ++i) {
            grad_pool2_accum[i] += grad_pool2_from_pool3[i];
        }

        // pool2 → pool1
        aligned_vector<float> grad_pool1_from_pool2;
        max_pool_same_backward(pool2_output_, pool1_output_, grad_pool2_accum,
                              grad_pool1_from_pool2, batch_size, hidden_channels_,
                              input_height_, input_width_, kernel_size_);
        aligned_vector<float> grad_pool1_accum = grad_pool1;
        for (size_t i = 0; i < grad_pool1_accum.size(); ++i) {
            grad_pool1_accum[i] += grad_pool1_from_pool2[i];
        }
        print(MES::_log, "[SPPF backward] pool2→pool1 完成");

        // pool1 → cv1
        aligned_vector<float> grad_cv1_from_pool;
        max_pool_same_backward(pool1_output_, cv1_output_, grad_pool1_accum,
                              grad_cv1_from_pool, batch_size, hidden_channels_,
                              input_height_, input_width_, kernel_size_);
        for (size_t i = 0; i < grad_cv1_out.size(); ++i) {
            grad_cv1_out[i] += grad_cv1_from_pool[i];
        }
        print(MES::_log, "[SPPF backward] pool1→cv1 完成");

        // 4. cv1 反向传播
        cv1_->backward(grad_cv1_out, &grad_input, batch_size);
        print(MES::_log, "[SPPF backward] cv1.backward 完成");
    }

    // GPU 常驻版本 backward：直接消费 GPU buffer，不下载到 CPU
    // 遵循"设备一致性 + 最少传输"原则：backward 直接使用 forward 保存的 GPU tensor
    void backward_gpu(const aligned_vector<float>& grad_output,
                      aligned_vector<float>& grad_input, int batch_size,
                      AI::network::gpu::gpu_forward_dispatcher& fwd_disp) {
        if (batch_size <= 0 || input_height_ <= 0 || input_width_ <= 0) return;
        if (!has_gpu_resident_state()) {
            print(MES::_war, "[SPPF backward_gpu] 无 GPU 常驻状态，回退 CPU backward");
            backward(grad_output, grad_input, batch_size);
            return;
        }

        int spatial_size = input_height_ * input_width_;
        print(MES::_log, "[SPPF backward_gpu] 入口: grad_output.size()={}, batch_size={}, input_height_={}, input_width_={}",
              grad_output.size(), batch_size, input_height_, input_width_);

        // 1. cv2 反向传播: grad_output → grad_concat（需要下载 cv2_out 到 CPU）
        // 注意：cv2 backward 需要 CPU 数据，这里暂时下载
        // TODO: 后续可优化为 GPU 直接 backward
        std::vector<float> cv2_out_cpu;
        fwd_disp.download_tensor(fwd_gpu_state_->cv2_out, cv2_out_cpu);
        aligned_vector<float> cv2_out_aligned(cv2_out_cpu.begin(), cv2_out_cpu.end());
        cv2_->full_output = cv2_out_aligned;
        cv2_->output = cv2_out_aligned;

        aligned_vector<float> grad_concat;
        cv2_->backward(grad_output, &grad_concat, batch_size);
        print(MES::_log, "[SPPF backward_gpu] cv2.backward 完成, grad_concat.size()={}", grad_concat.size());

        // 2. 分割 grad_concat 为 4 份（通道维）
        aligned_vector<float> grad_cv1_out(batch_size * hidden_channels_ * spatial_size);
        aligned_vector<float> grad_pool1(batch_size * hidden_channels_ * spatial_size);
        aligned_vector<float> grad_pool2(batch_size * hidden_channels_ * spatial_size);
        aligned_vector<float> grad_pool3(batch_size * hidden_channels_ * spatial_size);
        
        for (int b = 0; b < batch_size; ++b) {
            for (int c = 0; c < hidden_channels_; ++c) {
                for (int s = 0; s < spatial_size; ++s) {
                    int base = b * 4 * hidden_channels_ * spatial_size + c * spatial_size + s;
                    int out = b * hidden_channels_ * spatial_size + c * spatial_size + s;
                    grad_cv1_out[out] = grad_concat[base];
                    grad_pool1[out]   = grad_concat[base + 1 * hidden_channels_ * spatial_size];
                    grad_pool2[out]   = grad_concat[base + 2 * hidden_channels_ * spatial_size];
                    grad_pool3[out]   = grad_concat[base + 3 * hidden_channels_ * spatial_size];
                }
            }
        }
        print(MES::_log, "[SPPF backward_gpu] split 完成, pool3.size()={}", grad_pool3.size());

        // 3. 三级 MaxPool 梯度链: pool3 → pool2 → pool1 → cv1
        // 需要下载 pool1/2/3 到 CPU 用于反向传播
        std::vector<float> pool1_cpu, pool2_cpu, pool3_cpu, cv1_out_cpu;
        fwd_disp.download_tensor(fwd_gpu_state_->pool1, pool1_cpu);
        fwd_disp.download_tensor(fwd_gpu_state_->pool2, pool2_cpu);
        fwd_disp.download_tensor(fwd_gpu_state_->pool3, pool3_cpu);
        fwd_disp.download_tensor(fwd_gpu_state_->cv1_out, cv1_out_cpu);
        
        aligned_vector<float> pool1_aligned(pool1_cpu.begin(), pool1_cpu.end());
        aligned_vector<float> pool2_aligned(pool2_cpu.begin(), pool2_cpu.end());
        aligned_vector<float> pool3_aligned(pool3_cpu.begin(), pool3_cpu.end());
        aligned_vector<float> cv1_out_aligned(cv1_out_cpu.begin(), cv1_out_cpu.end());

        // 设置 cv1 的 full_input/full_output 供 backward 使用
        cv1_->full_output = cv1_out_aligned;

        // 更新成员变量供 max_pool_same_backward 使用
        pool1_output_ = pool1_aligned;
        pool2_output_ = pool2_aligned;
        pool3_output_ = pool3_aligned;
        cv1_output_ = cv1_out_aligned;

        aligned_vector<float> grad_pool2_accum = grad_pool2;

        // pool3 → pool2
        aligned_vector<float> grad_pool2_from_pool3;
        max_pool_same_backward(pool3_output_, pool2_output_, grad_pool3,
                              grad_pool2_from_pool3, batch_size, hidden_channels_,
                              input_height_, input_width_, kernel_size_);
        print(MES::_log, "[SPPF backward_gpu] pool3→pool2 完成");
        for (size_t i = 0; i < grad_pool2_accum.size(); ++i) {
            grad_pool2_accum[i] += grad_pool2_from_pool3[i];
        }

        // pool2 → pool1
        aligned_vector<float> grad_pool1_from_pool2;
        max_pool_same_backward(pool2_output_, pool1_output_, grad_pool2_accum,
                              grad_pool1_from_pool2, batch_size, hidden_channels_,
                              input_height_, input_width_, kernel_size_);
        aligned_vector<float> grad_pool1_accum = grad_pool1;
        for (size_t i = 0; i < grad_pool1_accum.size(); ++i) {
            grad_pool1_accum[i] += grad_pool1_from_pool2[i];
        }
        print(MES::_log, "[SPPF backward_gpu] pool2→pool1 完成");

        // pool1 → cv1
        aligned_vector<float> grad_cv1_from_pool;
        max_pool_same_backward(pool1_output_, cv1_output_, grad_pool1_accum,
                              grad_cv1_from_pool, batch_size, hidden_channels_,
                              input_height_, input_width_, kernel_size_);
        for (size_t i = 0; i < grad_cv1_out.size(); ++i) {
            grad_cv1_out[i] += grad_cv1_from_pool[i];
        }
        print(MES::_log, "[SPPF backward_gpu] pool1→cv1 完成");

        // 4. cv1 反向传播
        cv1_->backward(grad_cv1_out, &grad_input, batch_size);
        print(MES::_log, "[SPPF backward_gpu] cv1.backward 完成");
    }

    // workspace 版 backward：从外部传入 forward 输入（避免读取被并发覆盖的 this->input）
    void backward(const aligned_vector<float>& grad_output,
                  aligned_vector<float>& grad_input, int batch_size,
                  const aligned_vector<float>& forward_input) {
        if (batch_size <= 0 || input_height_ <= 0 || input_width_ <= 0) return;
        // 设置公共 input 成员（原始 backward 的日志和 forward_cpu 重跑需要）
        this->input = forward_input;
        // 复用 GPU 前向保存的 pool 状态；仅当状态缺失时才用 forward_input 重跑 forward_cpu
        if (!has_saved_state(batch_size)) {
            // this->input 已在上方同步为 forward_input；仍校验尺寸防 batch 漂移
            size_t expect_input = static_cast<size_t>(batch_size) * in_channels_ *
                                  input_height_ * input_width_;
            if (this->input.size() != expect_input) {
                print(MES::_war, "[SPPF backward(workspace)] 状态缺失且输入尺寸不匹配(实际={},期望={})，跳过 forward_cpu 重跑",
                      this->input.size(), expect_input);
            } else {
                aligned_vector<float> full_output;
                forward_cpu(forward_input, full_output, batch_size);
                print(MES::_log, "[SPPF backward(workspace)] forward_cpu重跑完成(状态缺失)");
            }
        }
        // 调用原始 backward（此时内部状态已就绪）
        backward(grad_output, grad_input, batch_size);
    }

    void update_weights(float learning_rate) {
        cv1_->update_weights(learning_rate);
        cv2_->update_weights(learning_rate);
    }
    
    void update_weights_slice(float learning_rate, int slice_id, int total_slices) {
        print(MES::_log, "<sppf> [DIAG] update_weights_slice this={} slice={}/{} cv1={} cv2={}",
              (void*)this, slice_id, total_slices, (void*)cv1_.get(), (void*)cv2_.get());
        assert(cv1_ && "sppf update_weights_slice: cv1_ is null");
        assert(cv2_ && "sppf update_weights_slice: cv2_ is null");
        cv1_->update_weights_slice(learning_rate, slice_id, total_slices);
        cv2_->update_weights_slice(learning_rate, slice_id, total_slices);
        print(MES::_log, "<sppf> [DIAG] update_weights_slice 完成 this={}", (void*)this);
    }
    
    void init_weights() {
        cv1_->init_weights();
        cv2_->init_weights();
    }
    
    size_t get_param_count() const {
        return cv1_->weights.size() + cv1_->bias.size() +
               cv2_->weights.size() + cv2_->bias.size();
    }

    size_t get_total_param_count() const { return get_param_count(); }

    AI::network::layers::conv2d_layer* get_cv1() { return cv1_.get(); }
    AI::network::layers::conv2d_layer* get_cv2() { return cv2_.get(); }

    // 对所有内部 conv 应用 momentum 更新 + weight decay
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
        apply(cv2_.get(), true);
    }

    // 缩放所有内部 conv 的梯度（用于全局梯度裁剪）
    void scale_gradients(float scale) {
        auto scale_conv = [&](AI::network::layers::conv2d_layer* conv) {
            for (float& v : conv->dw) v *= scale;
            for (float& v : conv->db) v *= scale;
        };
        scale_conv(cv1_.get());
        scale_conv(cv2_.get());
    }

    // 返回所有内部 conv 梯度的 L2 范数平方
    float gradient_norm_sq() const {
        float norm_sq = 0.0f;
        auto accumulate = [&](const AI::network::layers::conv2d_layer* conv) {
            for (float v : conv->dw) norm_sq += v * v;
            for (float v : conv->db) norm_sq += v * v;
        };
        accumulate(cv1_.get());
        accumulate(cv2_.get());
        return norm_sq;
    }

    // 收集所有可训练参数（顺序：cv1 -> cv2）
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
                print(MES::_err, "<sppf> load_parameters 越界: offset={}, n={}, size={}", offset, n, params.size());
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

    int get_in_channels() const { return in_channels_; }
    int get_out_channels() const { return out_channels_; }
    int get_output_height() const { return input_height_; }
    int get_output_width() const { return input_width_; }
    int get_kernel_size() const { return kernel_size_; }
    AI::network::gpu::compute_backend get_backend() const { return backend_; }
    const float* get_cv1_weights() const { return cv1_->weights.data(); }

    // 保存 GPU 前向中间结果（供 backward 复用，替代重跑 forward_cpu 重建 pool 状态）
    // 参数依次为：cv1 输出（激活后）、三级 maxpool 输出、concat 输出、cv2 输出（激活后）
    // 与 forward_cpu 填充的 cv1_output_/pool*_output_/cv1_/cv2_ 成员完全对齐，
    // backward 的 maxpool 反传与 conv backward 直接复用这些数据
    void save_gpu_forward_state(
        const aligned_vector<float>& cv1_out,
        const aligned_vector<float>& pool1,
        const aligned_vector<float>& pool2,
        const aligned_vector<float>& pool3,
        const aligned_vector<float>& concat_out,
        const aligned_vector<float>& cv2_out) {
        cv1_output_ = cv1_out;
        pool1_output_ = pool1;
        pool2_output_ = pool2;
        pool3_output_ = pool3;
        // conv backward 需要 full_input/full_output（激活导数 + GEMM 梯度）
        cv1_->full_input = this->input;   // sppf 输入（调用方需先设置 this->input）
        cv1_->full_output = cv1_out;
        cv2_->full_input = concat_out;
        cv2_->full_output = cv2_out;
        cv1_->output = cv1_out;
        cv2_->output = cv2_out;
        // 清除 GPU 状态（CPU 路径不保留 GPU 引用）
        fwd_gpu_state_.reset();
    }

    // GPU 常驻版本：保存 GPU tensor 引用，不下载到 CPU
    // 遵循"设备一致性 + 最少传输"原则：backward 直接消费 GPU buffer
    void save_gpu_forward_state_gpu(
        const AI::network::gpu::gpu_tensor& cv1_out,
        const AI::network::gpu::gpu_tensor& pool1,
        const AI::network::gpu::gpu_tensor& pool2,
        const AI::network::gpu::gpu_tensor& pool3,
        const AI::network::gpu::gpu_tensor& concat_out,
        const AI::network::gpu::gpu_tensor& cv2_out) {
        // 保存 GPU tensor 引用到成员变量
        fwd_gpu_state_ = gpu_resident_state{
            cv1_out, pool1, pool2, pool3, concat_out, cv2_out
        };
        // 注意：不填充 cv1_output_/pool*_output_ 等 CPU 成员
        // backward 直接消费 GPU buffer，不需要 CPU 数据
        // 但 conv backward 需要 full_input/full_output，这里设置 CPU 端占位
        cv1_->full_input = this->input;
        cv2_->full_input = concat_out.host_data.empty() ? aligned_vector<float>() : aligned_vector<float>(concat_out.host_data.begin(), concat_out.host_data.end());
        // D4 瘦身：清空 fwd_gpu_state_ 内 6 个 tensor 的 CPU 全 0 镜像
        // （cv1_/cv2_ full_input 已在上面复制独立副本，concat_out 清空安全；
        //   backward 消费前 download_tensor 会重填 host_data）
        {
            auto& st = fwd_gpu_state_.value();
            st.cv1_out.host_data.clear();
            st.pool1.host_data.clear();
            st.pool2.host_data.clear();
            st.pool3.host_data.clear();
            st.concat3.host_data.clear();
            st.cv2_out.host_data.clear();
        }
    }

    // 是否已有完整的 batch pool 状态（GPU 前向 save_gpu_forward_state 或 CPU forward_cpu 填充）
    // 注意：不校验 this->input —— forward_cpu 只填充私有 input_，公共 input 仅 GPU 保存路径设置
    bool has_saved_state(int batch_size) const {
        size_t expect = static_cast<size_t>(batch_size) * hidden_channels_ *
                        input_height_ * input_width_;
        // 检查 CPU 状态
        if (cv1_output_.size() == expect && pool1_output_.size() == expect &&
            pool2_output_.size() == expect && pool3_output_.size() == expect) {
            return true;
        }
        // 检查 GPU 状态
        if (fwd_gpu_state_.has_value()) {
            return true;
        }
        return false;
    }

    // 是否有 GPU 常驻状态（backward 可直接消费 GPU buffer）
    bool has_gpu_resident_state() const {
        return fwd_gpu_state_.has_value();
    }
    
    // 公开成员，供 DAG 前向传播保存输入输出
    aligned_vector<float> input;
    aligned_vector<float> output;

private:
    std::unique_ptr<AI::network::layers::conv2d_layer> cv1_;
    std::unique_ptr<AI::network::layers::conv2d_layer> cv2_;
    
    int in_channels_;
    int out_channels_;
    int kernel_size_;
    int hidden_channels_;
    
    int input_height_ = 0;
    int input_width_ = 0;
    
    aligned_vector<float> input_;
    aligned_vector<float> cv1_output_;   // cv1 输出（供 backward 使用）
    aligned_vector<float> pool1_output_; // 第一次 max_pool 输出
    aligned_vector<float> pool2_output_; // 第二次 max_pool 输出
    aligned_vector<float> pool3_output_; // 第三次 max_pool 输出
    AI::network::gpu::compute_backend backend_ = AI::network::gpu::compute_backend::CPU;
    
    // GPU 常驻状态：forward 保存 GPU tensor 引用，backward 直接消费
    std::optional<gpu_resident_state> fwd_gpu_state_;
    
    // CPU版本：Same padding的最大池化
    void max_pool_same(const aligned_vector<float>& input,
                       aligned_vector<float>& output,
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
    
    // MaxPool 反向传播（Same padding）
    // grad_output 是池化输出的梯度, output 是池化输出, input 是池化输入
    // 将梯度路由回前向中取最大值的那个输入位置
    void max_pool_same_backward(
        const aligned_vector<float>& output,     // 池化输出（前向结果）
        const aligned_vector<float>& input,      // 池化输入
        const aligned_vector<float>& grad_output,// 输出梯度
        aligned_vector<float>& grad_input,       // 输入梯度（输出）
        int batch_size, int channels,
        int height, int width, int kernel) {
        grad_input.assign(batch_size * channels * height * width, 0.0f);
        
        int pad = kernel / 2;
        
        for (int b = 0; b < batch_size; ++b) {
            for (int c = 0; c < channels; ++c) {
                for (int h = 0; h < height; ++h) {
                    for (int w = 0; w < width; ++w) {
                        int out_idx = b * channels * height * width +
                                     c * height * width +
                                     h * width + w;
                        float out_val = output[out_idx];
                        float grad = grad_output[out_idx];
                        
                        // 找到前向中取最大值的那个输入位置
                        for (int kh = 0; kh < kernel; ++kh) {
                            for (int kw = 0; kw < kernel; ++kw) {
                                int ih = h + kh - pad;
                                int iw = w + kw - pad;
                                
                                ih = std::max(0, std::min(ih, height - 1));
                                iw = std::max(0, std::min(iw, width - 1));
                                
                                int in_idx = b * channels * height * width +
                                            c * height * width +
                                            ih * width + iw;
                                
                                if (input[in_idx] == out_val) {
                                    grad_input[in_idx] += grad;
                                    break; // 只对第一个最大值位置传播梯度
                                }
                            }
                        }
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
