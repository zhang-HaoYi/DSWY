// conv_layer.cpp - 卷积层实现
// 分离自 conv_layer.h（header-only → 独立编译单元）
//
// GPU后端条件编译说明：
// MYLIB_GPU_BACKEND_AVAILABLE 宏由 CMake 传递（检测 GLEW + OpenGL）
// 与 ai_network_gpu 模块的编译条件保持一致
//
// 2026-07-20: 集成高性能 im2col + GEMM 算法，替换朴素嵌套循环

#include "AI/network/layers/conv_layer.h"
#include "AI/network/Compatible/yolov8/debug_config.h"
#include "AI/network/core/im2col.h"
#include "AI/network/core/gemm.h"
#include "AI/network/core/scheduler.h"
#include "AI/network/gpu/gpu_forward_dispatcher.h"
#include "thread/pool.hpp"
#include <random>
#include <limits>
#include <cassert>
#include <thread>
#include <algorithm>
#include <cmath>

namespace AI {
namespace network {
namespace layers {

// ========== conv2d_layer 实现 ==========

conv2d_layer::conv2d_layer(int in_ch, int out_ch, int ksize, int strd, int pad,
                           core::activate_type act)
    : in_channels(in_ch), out_channels(out_ch), kernel_size(ksize),
      stride(strd), padding(pad), input_height(0), input_width(0),
      output_height(0), output_width(0), max_col_size_(0),
      act_type(act), backend(gpu::compute_backend::CPU) {

    weights.resize(out_channels * in_channels * kernel_size * kernel_size, 0.0f);
    bias.resize(out_channels, 0.0f);
    dw.resize(out_channels * in_channels * kernel_size * kernel_size, 0.0f);
    db.resize(out_channels, 0.0f);
}

void conv2d_layer::set_input_shape(int height, int width) {
    input_height = height;
    input_width = width;

    output_height = (height + 2 * padding - kernel_size) / stride + 1;
    output_width = (width + 2 * padding - kernel_size) / stride + 1;

    if (output_height <= 0 || output_width <= 0) {
        print(MES::_err, "<AI_NET_CONV2D> 输出尺寸无效，请检查输入尺寸和参数");
    }

    // 预分配 col_buffer：in_channels * k * k * output_h * output_w
    size_t required = static_cast<size_t>(in_channels) * kernel_size * kernel_size
                    * output_height * output_width;
    if (required > max_col_size_) {
        max_col_size_ = required;
        col_buffer.resize(max_col_size_);
    }
    // backward 缓冲区（bw_dout_t/bw_wt/bw_grad_col）已移至 backward() 局部变量
}

void conv2d_layer::im2col(const float* input_ptr, int col_height, int col_width) {
    assert(max_col_size_ >= static_cast<size_t>(col_height * col_width) &&
           "conv im2col: col_buffer 容量不足，未预分配?");

    for (int ic = 0; ic < in_channels; ++ic) {
        for (int kh = 0; kh < kernel_size; ++kh) {
            for (int kw = 0; kw < kernel_size; ++kw) {
                int col_row = ic * kernel_size * kernel_size + kh * kernel_size + kw;

                for (int oh = 0; oh < output_height; ++oh) {
                    for (int ow = 0; ow < output_width; ++ow) {
                        int ih = oh * stride - padding + kh;
                        int iw = ow * stride - padding + kw;

                        int col_col = oh * output_width + ow;
                        int col_idx = col_row * col_width + col_col;

                        if (ih >= 0 && ih < input_height && iw >= 0 && iw < input_width) {
                            int input_idx = ic * input_height * input_width + ih * input_width + iw;
                            col_buffer[col_idx] = input_ptr[input_idx];
                        } else {
                            col_buffer[col_idx] = 0.0f;
                        }
                    }
                }
            }
        }
    }
}

void conv2d_layer::forward(const core::aligned_vector<float>& batch_input, int batch_size, int num_threads) {
    if (input_height == 0 || input_width == 0) {
        print(MES::_err, "<AI_NET_CONV2D> 请先调用 set_input_shape 设置输入尺寸");
        return;
    }

    int input_size = batch_size * in_channels * input_height * input_width;
    if (static_cast<int>(batch_input.size()) != input_size) {
        print(MES::_err, "<AI_NET_CONV2D> 前向传播输入大小不匹配");
        return;
    }

    // GL路径下 forward 始终走 CPU（backward 走 GPU 加速）
    // forward_gpu 需要 GL 上下文在 worker 线程可用，当前 DAG 调度器不保证这一点
    forward_cpu(batch_input, batch_size, num_threads);
    // TODO: 等 GL 上下文线程安全方案就绪后恢复 forward_gpu 分支
    // #ifdef MYLIB_GPU_BACKEND_AVAILABLE
    //     if (backend == gpu::compute_backend::GPU) {
    //         forward_gpu(batch_input, batch_size);
    //     } else {
    //         forward_cpu(batch_input, batch_size, num_threads);
    //     }
    // #else
    //     forward_cpu(batch_input, batch_size, num_threads);
    // #endif
}

void conv2d_layer::forward_cpu(const core::aligned_vector<float>& batch_input, int batch_size, int num_threads) {
    int col_rows = in_channels * kernel_size * kernel_size;
    int col_cols = output_height * output_width;

    assert(static_cast<int>(weights.size()) == out_channels * col_rows &&
           "conv2d forward_cpu: weights.size() != out_channels * in_channels * k * k");
    assert(static_cast<int>(bias.size()) == out_channels &&
           "conv2d forward_cpu: bias.size() != out_channels");
    assert(max_col_size_ >= static_cast<size_t>(col_rows) * col_cols &&
           "conv2d forward_cpu: col_buffer 容量不足，未预分配?");

    output.assign(batch_size * out_channels * output_height * output_width, 0.0f);

    bool is_1x1 = (kernel_size == 1 && stride == 1 && padding == 0);
    int spatial = is_1x1 ? (input_height * input_width) : col_cols;

    // 通道级并行：out_channels 足够多时按输出通道切片，每个线程处理一批通道的全部 batch
    if (num_threads > 1 && out_channels >= num_threads * 4) {
        // 1. im2col 串行预处理（非 1x1）：为每个 batch 展开到独立的 col_buffer 槽
        std::vector<float> batch_col;
        if (!is_1x1) {
            batch_col.resize(static_cast<size_t>(col_rows) * col_cols * batch_size);
            for (int b = 0; b < batch_size; ++b) {
                const float* inp = &batch_input[b * in_channels * input_height * input_width];
                core::im2col(inp, in_channels, input_height, input_width,
                             kernel_size, kernel_size, stride, stride, padding, padding,
                             batch_col.data() + b * static_cast<size_t>(col_rows) * col_cols);
            }
        }

        // 2. GEMM 按输出通道切片并行
        auto& scheduler = AI::network::core::ai_scheduler::get_instance();
        int ch_per_thread = (out_channels + num_threads - 1) / num_threads;
        std::vector<AI::network::core::ai_task_token<void>> tokens;
        tokens.reserve(num_threads);

        for (int t = 0; t < num_threads; ++t) {
            int ch_start = t * ch_per_thread;
            int ch_end = (std::min)(ch_start + ch_per_thread, out_channels);
            if (ch_start >= ch_end) break;
            int ch_count = ch_end - ch_start;

            tokens.push_back(scheduler.submit_intra([this, &batch_input, batch_size, &batch_col,
                                                     ch_start, ch_count, is_1x1, spatial, col_rows, col_cols]() {
                for (int b = 0; b < batch_size; ++b) {
                    const float* inp = &batch_input[b * in_channels * input_height * input_width];
                    float* outp = &output[b * out_channels * spatial];

                    if (is_1x1) {
                        core::gemm(ch_count, spatial, in_channels,
                                   weights.data() + ch_start * in_channels, in_channels,
                                   inp, spatial,
                                   outp + ch_start * spatial, spatial,
                                   1.0f, 0.0f, "前向传播");
                    } else {
                        const float* col = batch_col.data() + b * static_cast<size_t>(col_rows) * col_cols;
                        core::gemm(ch_count, col_cols, col_rows,
                                   weights.data() + ch_start * col_rows, col_rows,
                                   col, col_cols,
                                   outp + ch_start * col_cols, col_cols,
                                   1.0f, 0.0f, "前向传播");
                    }
                    // 偏置 + BN + 激活（本切片的通道）
                    // 有 BN 时跳过 bias：BN 的 beta 已包含偏移量，conv bias 是"幽灵参数"
                    if (!bias.empty() && !(use_bn && bn)) {
                        for (int oc = ch_start; oc < ch_start + ch_count; ++oc) {
                            float b_val = bias[oc];
                            float* row = outp + oc * spatial;
                            for (int s = 0; s < spatial; ++s) row[s] += b_val;
                        }
                    }
                }
            }));
        }
        for (auto& tok : tokens) tok.wait();

        // BN（需要全通道均值/方差）+ activation
        if (use_bn && bn) {
            bn->forward(output, batch_size, spatial);
            output = bn->output;
        }
        for (int i = 0; i < batch_size * out_channels * spatial; ++i) {
            output[i] = core::activate(output[i], act_type);
        }
        return;
    }

    // 串行路径
    if (is_1x1) {
        for (int b = 0; b < batch_size; ++b) {
            const float* input_ptr = &batch_input[b * in_channels * input_height * input_width];
            float* output_ptr = &output[b * out_channels * output_height * output_width];
            core::gemm(out_channels, input_height * input_width, in_channels,
                       weights.data(), in_channels,
                       input_ptr, input_height * input_width,
                       output_ptr, input_height * input_width,
                       1.0f, 0.0f, "前向传播");
            if (!bias.empty() && !(use_bn && bn)) {
                core::add_bias_to_matrix(out_channels, input_height * input_width,
                                        output_ptr, input_height * input_width, bias.data());
            }
        }
        // BN 对整个 batch 统一处理（需要 batch 统计量）
        if (use_bn && bn) {
            int spatial = input_height * input_width;
            bn->forward(output, batch_size, spatial);
            output = bn->output;
        }
        for (size_t i = 0; i < output.size(); ++i) {
            output[i] = core::activate(output[i], act_type);
        }
        return;
    }

    for (int b = 0; b < batch_size; ++b) {
        const float* input_ptr = &batch_input[b * in_channels * input_height * input_width];
        float* output_ptr = &output[b * out_channels * output_height * output_width];
        core::im2col(input_ptr, in_channels, input_height, input_width,
                     kernel_size, kernel_size, stride, stride, padding, padding,
                     col_buffer.data());
        core::gemm(out_channels, col_cols, col_rows,
                   weights.data(), col_rows,
                   col_buffer.data(), col_cols,
                   output_ptr, col_cols,
                   1.0f, 0.0f, "前向传播");
        if (!bias.empty() && !(use_bn && bn)) {
            core::add_bias_to_matrix(out_channels, col_cols, output_ptr, col_cols, bias.data());
        }
    }
    // BN 对整个 batch 统一处理
    if (use_bn && bn) {
        bn->forward(output, batch_size, col_cols);
        output = bn->output;
    }
    for (size_t i = 0; i < output.size(); ++i) {
        output[i] = core::activate(output[i], act_type);
    }
}

// ============================================================================
// forward_blocked - 缓存分块前向传播
//
// 将 im2col + GEMM 沿 K 维度（in_channels × k²）分块：
//   output[out_ch, spatial] = Σ_k W[out_ch, k] × col[k, spatial]
//
// 每次只展开 K_BLOCK 行的 col_buffer，col_buffer 峰值从
//   col_rows × col_cols = in_channels × k² × output_h × output_w
// 降至
//   K_BLOCK × col_cols
//
// 参数：k_block_size 控制每块的行数，默认 256（≈ 1KB × spatial floats）
// ============================================================================

void conv2d_layer::forward_blocked(const core::aligned_vector<float>& batch_input, int batch_size) {
    int col_rows = in_channels * kernel_size * kernel_size;
    int col_cols = output_height * output_width;

    assert(static_cast<int>(weights.size()) == out_channels * col_rows &&
           "conv2d forward_blocked: weights.size() != out_channels * in_channels * k * k");
    assert(static_cast<int>(bias.size()) == out_channels &&
           "conv2d forward_blocked: bias.size() != out_channels");

    // 分块大小：目标 col_buffer_block 峰值 ~512KB = 128K floats
    // 但至少为 kernel_size²（确保每块至少包含完整的一个核位置）
    constexpr size_t K_BLOCK_TARGET = 128 * 1024;  // 128K floats = 512KB
    int k_block_size = static_cast<int>(K_BLOCK_TARGET / col_cols);
    int min_block = kernel_size * kernel_size;
    if (k_block_size < min_block) k_block_size = min_block;
    if (k_block_size > col_rows) k_block_size = col_rows;

    // 保证 k_block_size 是 kernel_size² 的整数倍（对齐完整的输入通道）
    int k_align = kernel_size * kernel_size;
    k_block_size = (k_block_size / k_align) * k_align;
    if (k_block_size < k_align) k_block_size = k_align;

    // 预分配 col_buffer_block
    size_t block_elems = static_cast<size_t>(k_block_size) * col_cols;
    if (col_buffer_block_.size() < block_elems) {
        col_buffer_block_.resize(block_elems);
    }

    input.assign(batch_input.begin(), batch_input.end());
    output.assign(batch_size * out_channels * output_height * output_width, 0.0f);

    // 预分配 GEMM 累加缓冲区（每 K-block 的 GEMM 结果）
    std::vector<float> gemm_accum(out_channels * col_cols);

    bool is_1x1 = (kernel_size == 1 && stride == 1 && padding == 0);

    for (int b = 0; b < batch_size; ++b) {
        const float* input_ptr = &input[b * in_channels * input_height * input_width];
        float* output_ptr = &output[b * out_channels * col_cols];

        if (is_1x1) {
            // 1x1 卷积无需 im2col，直接 GEMM
            core::gemm(out_channels, col_cols, in_channels,
                       weights.data(), in_channels,
                       input_ptr, col_cols,
                       output_ptr, col_cols,
                       1.0f, 0.0f, "前向传播");
        } else {
            // 沿 K 维度分块：col_rows = in_channels * k * k
            for (int k0 = 0; k0 < col_rows; k0 += k_block_size) {
                int k1 = (std::min)(k0 + k_block_size, col_rows);
                int k_count = k1 - k0;

                // im2col 仅展开 [k0, k1) 行 → 写入 col_buffer_block
                core::im2col_partial(input_ptr, in_channels, input_height, input_width,
                                    kernel_size, kernel_size, stride, stride, padding, padding,
                                    k0, k1,
                                    col_buffer_block_.data());

                // GEMM: gemm_accum = weights[:, k0:k1] × col_buffer_block
                // gemm_avx 总是覆盖输出，所以写入临时缓冲区
                core::gemm(out_channels, col_cols, k_count,
                           weights.data() + k0, col_rows,       // 每行步长仍是 col_rows
                           col_buffer_block_.data(), col_cols,
                           gemm_accum.data(), col_cols,
                           1.0f, 0.0f, "前向传播-缓存分块");

                // 累加到 output
                for (int i = 0; i < out_channels * col_cols; ++i) {
                    output_ptr[i] += gemm_accum[i];
                }
            }
        }

        // 偏置 + 保存 pre-activation + 激活
        if (!bias.empty()) {
            core::add_bias_to_matrix(out_channels, col_cols, output_ptr, col_cols, bias.data());
        }
        for (int i = 0; i < out_channels * col_cols; ++i) {
            output_ptr[i] = core::activate(output_ptr[i], act_type);
        }
    }
}
// num_threads > 1 时，按输出通道切片并行 GEMM
void conv2d_layer::forward_to(const core::aligned_vector<float>& batch_input, int batch_size,
                              core::aligned_vector<float>& external_output,
                              core::aligned_vector<float>& external_col_buffer,
                              int num_threads) {
    // 委托给 prepare + slice（保持代码一致性）
    forward_prepare_batch(batch_input, batch_size, external_output, external_col_buffer);

    bool is_1x1 = (kernel_size == 1 && stride == 1 && padding == 0);
    int col_rows = in_channels * kernel_size * kernel_size;
    int col_cols = output_height * output_width;
    int spatial = is_1x1 ? (input_height * input_width) : col_cols;

    if (out_channels < num_threads * 4) num_threads = 1;

    if (num_threads <= 1) {
        // 串行路径：单个切片处理所有通道
        forward_slice(0, 1, batch_input, batch_size, external_output, external_col_buffer);
    } else {
        // 通道级并行路径
        auto& scheduler = AI::network::core::ai_scheduler::get_instance();
        int ch_per_thread = (out_channels + num_threads - 1) / num_threads;
        std::vector<AI::network::core::ai_task_token<void>> tokens;
        tokens.reserve(num_threads);

        // 手动分发切片而非调用 forward_slice，避免 per-slice 的分通道计算开销
        for (int t = 0; t < num_threads; ++t) {
            int ch_start = t * ch_per_thread;
            int ch_end = std::min(ch_start + ch_per_thread, out_channels);
            if (ch_start >= ch_end) break;
            int ch_count = ch_end - ch_start;

            tokens.push_back(scheduler.submit_intra([this, &batch_input, batch_size, &external_output, &external_col_buffer, ch_start, ch_count, is_1x1, spatial, col_rows, col_cols]() {
                const float* input_ptr_for_slice = &batch_input[0];
                float* output_ptr_for_slice = &external_output[0];

                for (int b = 0; b < batch_size; ++b) {
                    const float* inp = input_ptr_for_slice + b * in_channels * input_height * input_width;
                    float* outp = output_ptr_for_slice + b * out_channels * spatial;

                    const float* col = external_col_buffer.empty() ? nullptr
                        : external_col_buffer.data() + b * static_cast<size_t>(col_rows) * col_cols;

                    if (is_1x1) {
                        core::gemm(ch_count, spatial, in_channels,
                                   weights.data() + ch_start * in_channels, in_channels,
                                   inp, spatial,
                                   outp + ch_start * spatial, spatial,
                                   1.0f, 0.0f, "前向传播");
                    } else {
                        core::gemm(ch_count, col_cols, col_rows,
                                   weights.data() + ch_start * col_rows, col_rows,
                                   col, col_cols,
                                   outp + ch_start * col_cols, col_cols,
                                   1.0f, 0.0f, "前向传播");
                    }
                    // 偏置 + 激活（有 BN 时跳过 bias）
                    if (!bias.empty() && !(use_bn && bn)) {
                        for (int oc = ch_start; oc < ch_start + ch_count; ++oc) {
                            float b_val = bias[oc];
                            float* row = outp + oc * spatial;
                            for (int s = 0; s < spatial; ++s) row[s] += b_val;
                        }
                    }
                    for (int i = ch_start * spatial; i < (ch_start + ch_count) * spatial; ++i) {
                        outp[i] = core::activate(outp[i], act_type);
                    }
                }
            }));
        }
        for (auto& tok : tokens) tok.wait();
    }
}

// ============================================================================
// forward_prepare_batch - 前向准备（在 inter-op 任务中同步执行）
//
// 对每个 batch 执行 im2col（如非 1x1），结果写入 col_buffer 的 per-batch 偏移
// col_buffer 布局: [batch_0][batch_1]...[batch_N-1] 各 col_rows × col_cols
// 返回推荐的 intra-op 切片数
//
// 设计规范[S6]: 此为 prepare 阶段,在 inter-op 任务内同步执行
// ============================================================================

int conv2d_layer::forward_prepare_batch(const core::aligned_vector<float>& batch_input, int batch_size,
                                        core::aligned_vector<float>& external_output,
                                        core::aligned_vector<float>& external_col_buffer) {
    int col_rows = in_channels * kernel_size * kernel_size;
    int col_cols = output_height * output_width;
    int out_size = batch_size * out_channels * output_height * output_width;

    assert(static_cast<int>(weights.size()) == out_channels * col_rows &&
           "conv2d forward_prepare_batch: weights.size() mismatch");
    assert(static_cast<int>(bias.size()) == out_channels &&
           "conv2d forward_prepare_batch: bias.size() mismatch");

    bool is_1x1 = (kernel_size == 1 && stride == 1 && padding == 0);

    // 分配 per-batch col_buffer
    if (!is_1x1) {
        external_col_buffer.resize(static_cast<size_t>(col_rows) * col_cols * batch_size);
    } else {
        external_col_buffer.clear();
    }
    external_output.assign(out_size, 0.0f);

    if (!is_1x1) {
        // 对每个 batch 执行 im2col，写入到独立的 col_buffer 槽
        for (int b = 0; b < batch_size; ++b) {
            const float* input_ptr = &batch_input[b * in_channels * input_height * input_width];
            float* col_buf = &external_col_buffer[b * static_cast<size_t>(col_rows) * col_cols];
            core::im2col(input_ptr, in_channels, input_height, input_width,
                         kernel_size, kernel_size, stride, stride, padding, padding,
                         col_buf);
        }
    }

    // 计算推荐的切片数：每 32 个输出通道至少一个切片，至少 1 个
    int num_slices = std::max(1, (out_channels + 31) / 32);
    return num_slices;
}

// ============================================================================
// forward_slice - 前向切片（在 intra-op 子任务中执行）
//
// 处理 channels[ch_start, ch_end) 范围内所有 batch 的 GEMM + bias + activation
// 写不同内存区域（ch_start * spatial → ch_end * spatial），无竞争
//
// 设计规范[S6]: 此为 intra-op 阶段,在 INTRA 角色的调度线程上执行
// ============================================================================

void conv2d_layer::forward_slice(int slice_id, int total_slices,
                                 const core::aligned_vector<float>& batch_input, int batch_size,
                                 core::aligned_vector<float>& external_output,
                                 const core::aligned_vector<float>& external_col_buffer) {
    int col_rows = in_channels * kernel_size * kernel_size;
    int col_cols = output_height * output_width;
    bool is_1x1 = (kernel_size == 1 && stride == 1 && padding == 0);
    int spatial = is_1x1 ? (input_height * input_width) : col_cols;

    // 计算本切片处理的通道范围
    int ch_per_slice = (out_channels + total_slices - 1) / total_slices;
    int ch_start = slice_id * ch_per_slice;
    int ch_end = std::min(ch_start + ch_per_slice, out_channels);
    if (ch_start >= ch_end) return;
    int ch_count = ch_end - ch_start;

    for (int b = 0; b < batch_size; ++b) {
        const float* input_ptr = &batch_input[b * in_channels * input_height * input_width];
        float* output_ptr = &external_output[b * out_channels * spatial];

        const float* col_buf = nullptr;
        if (!is_1x1 && !external_col_buffer.empty()) {
            col_buf = &external_col_buffer[b * static_cast<size_t>(col_rows) * col_cols];
        }

        // GEMM：权重 [ch_start, ch_end) × col_rows or in_channels
        if (is_1x1) {
            core::gemm(ch_count, spatial, in_channels,
                       weights.data() + ch_start * in_channels, in_channels,
                       input_ptr, spatial,
                       output_ptr + ch_start * spatial, spatial,
                       1.0f, 0.0f, "前向传播");
        } else {
            core::gemm(ch_count, col_cols, col_rows,
                       weights.data() + ch_start * col_rows, col_rows,
                       col_buf, col_cols,
                       output_ptr + ch_start * col_cols, col_cols,
                       1.0f, 0.0f, "前向传播");
        }

        // 偏置 + 激活（有 BN 时跳过 bias 和 activation，BN+bias+activation 在外层 completion block 执行）
        // 有 BN 时跳过 bias：BN 的 beta 已包含偏移量，conv bias 是"幽灵参数"
        if (!bias.empty() && !(use_bn && bn)) {
            for (int oc = ch_start; oc < ch_end; ++oc) {
                float b_val = bias[oc];
                float* row = output_ptr + oc * spatial;
                for (int s = 0; s < spatial; ++s) row[s] += b_val;
            }
        }
        if (!use_bn) {
            for (int i = ch_start * spatial; i < ch_end * spatial; ++i) {
                output_ptr[i] = core::activate(output_ptr[i], act_type);
            }
        }
    }
}

#ifdef MYLIB_GPU_BACKEND_AVAILABLE
void conv2d_layer::forward_gpu(const core::aligned_vector<float>& batch_input, int batch_size) {
    input = batch_input;
    output.resize(batch_size * out_channels * output_height * output_width);

    if (!gpu::gpu_compute_manager::instance().is_initialized()) {
        print(MES::_war, "<AI_NET_CONV2D> GPU后端未初始化，回退到CPU");
        forward_cpu(batch_input, batch_size);
        return;
    }

    auto& backend_ref = gpu::gpu_compute_manager::instance().get_backend();

    if (gpu_data.weights.host_data.empty()) {
        gpu_data.weights = backend_ref.create_buffer(weights.size());
        gpu_data.weights.host_data.assign(weights.begin(), weights.end());
        if (auto r = backend_ref.upload_to_gpu(gpu_data.weights); !r.ok()) {
            print(MES::_war, "<AI_NET_CONV2D> 上传权重失败，回退到CPU: " + r.error_string());
            forward_cpu(batch_input, batch_size);
            return;
        }
    }

    if (gpu_data.bias.host_data.empty()) {
        gpu_data.bias = backend_ref.create_buffer(bias.size());
        gpu_data.bias.host_data.assign(bias.begin(), bias.end());
        if (auto r = backend_ref.upload_to_gpu(gpu_data.bias); !r.ok()) {
            print(MES::_war, "<AI_NET_CONV2D> 上传偏置失败，回退到CPU: " + r.error_string());
            forward_cpu(batch_input, batch_size);
            return;
        }
    }

    for (int b = 0; b < batch_size; ++b) {
        gpu::gpu_buffer input_buf = backend_ref.create_buffer(in_channels * input_height * input_width);
        input_buf.host_data.assign(input.begin() + b * in_channels * input_height * input_width,
                                  input.begin() + (b + 1) * in_channels * input_height * input_width);
        if (auto r = backend_ref.upload_to_gpu(input_buf); !r.ok()) {
            print(MES::_war, "<AI_NET_CONV2D> 上传输入失败，回退到CPU: " + r.error_string());
            forward_cpu(batch_input, batch_size);
            return;
        }

        gpu::gpu_buffer output_buf = backend_ref.create_buffer(out_channels * output_height * output_width);

        if (auto r = backend_ref.run_conv2d(1, in_channels, out_channels, input_height, input_width,
                                           kernel_size, stride, padding,
                                           input_buf, gpu_data.weights, gpu_data.bias, output_buf);
            !r.ok()) {
            print(MES::_war, "<AI_NET_CONV2D> GPU卷积失败，回退到CPU: " + r.error_string());
            forward_cpu(batch_input, batch_size);
            return;
        }

        std::copy(output_buf.host_data.begin(), output_buf.host_data.end(),
                 output.begin() + b * out_channels * output_height * output_width);
    }
}
#else
// 无GPU后端时的占位实现
void conv2d_layer::forward_gpu(const core::aligned_vector<float>& batch_input, int batch_size) {
    forward_cpu(batch_input, batch_size);
}
#endif

void conv2d_layer::backward(const core::aligned_vector<float>& dout, core::aligned_vector<float>* din, int batch_size,
                            int num_threads) {
    print(MES::_log, "[CONV backward] 入口: batch={}, in_ch={}, out_ch={}, H={}, W={}, "
          "full_in={}({}), full_out={}({}), dout={}, num_threads={}",
          batch_size, in_channels, out_channels, input_height, input_width,
          full_input.empty(), full_input.size(), full_output.empty(), full_output.size(),
          dout.size(), num_threads);

    // 使用 prepare 阶段保存的完整 batch 数据（forward_slice 会覆盖 input/output）
    const float* input_ptr_full = full_input.empty() ? input.data() : full_input.data();
    const float* output_ptr_full = full_output.empty() ? output.data() : full_output.data();

    if (full_input.empty() || full_output.empty()) {
        printf("[CONV backward] WARN: full_input.empty()=%d, full_output.empty()=%d, "
               "input.size()=%zu, output.size()=%zu, batch=%d, in_ch=%d, out_ch=%d, H=%d, W=%d\n",
               full_input.empty(), full_output.empty(), input.size(), output.size(),
               batch_size, in_channels, out_channels, input_height, input_width);
    }

    // === DIAG: 检查 full_output 是否为全零 ===
    {
        int output_size = batch_size * out_channels * output_height * output_width;
        size_t out_nz = 0; float out_mx = 0.0f;
        for (int i = 0; i < output_size; ++i) {
            if (output_ptr_full[i] != 0.0f) out_nz++;
            if (std::abs(output_ptr_full[i]) > out_mx) out_mx = std::abs(output_ptr_full[i]);
        }
        int inp_size = batch_size * in_channels * input_height * input_width;
        size_t inp_nz = 0; float inp_mx = 0.0f;
        for (int i = 0; i < inp_size; ++i) {
            if (input_ptr_full[i] != 0.0f) inp_nz++;
            if (std::abs(input_ptr_full[i]) > inp_mx) inp_mx = std::abs(input_ptr_full[i]);
        }
        if (AI::network::compatible::yolov8::debug::show_all_debug())
            print(MES::_inf, "[DIAG-CONV-INTERNAL] ch={}/{} out_nonzero={}/{} max={:.6f} | in_nonzero={}/{} max={:.6f} | act={}",
               out_channels, in_channels, out_nz, output_size, out_mx,
               inp_nz, inp_size, inp_mx, static_cast<int>(act_type));
    }

    assert(static_cast<int>(weights.size()) == out_channels * in_channels * kernel_size * kernel_size &&
           "conv2d backward: weights.size() 不匹配");
    assert(static_cast<int>(dw.size()) == static_cast<int>(weights.size()) &&
           "conv2d backward: dw.size() != weights.size()");
    assert(max_col_size_ >= static_cast<size_t>(in_channels * kernel_size * kernel_size) *
                            (output_height * output_width) &&
           "conv2d backward: col_buffer 容量不足");

    // 空梯度保护：此层无消费者时，分配 din 但跳过反向计算
    if (dout.empty()) {
        if (din) din->assign(batch_size * in_channels * input_height * input_width, 0.0f);
        db.assign(bias.size(), 0.0f);
        // 权重梯度保持清零
        std::fill(dw.begin(), dw.end(), 0.0f);
        return;
    }

    std::fill(dw.begin(), dw.end(), 0.0f);
    std::fill(db.begin(), db.end(), 0.0f);
    print(MES::_log, "[CONV backward] dw/db 已清零, 准备分配 din");

    if (din) {
        size_t din_size = static_cast<size_t>(batch_size) * in_channels * input_height * input_width;
        print(MES::_log, "[CONV backward] 分配 din: {} 元素 ({:.1f} MB)", din_size, din_size * 4.0 / 1048576.0);
        din->assign(din_size, 0.0f);
        print(MES::_log, "[CONV backward] din 分配完成");
    }

    int col_rows = in_channels * kernel_size * kernel_size;
    int col_cols = output_height * output_width;
    int output_size_per_batch = out_channels * col_cols;
    int total_output_size = batch_size * output_size_per_batch;

    // backward 局部缓冲区（每层 backward 完成后自动释放，避免所有层同时常驻 ~2GB）
    std::vector<float> bw_dout_t(static_cast<size_t>(col_cols) * out_channels);
    std::vector<float> bw_wt(static_cast<size_t>(col_rows) * out_channels);
    std::vector<float> bw_grad_col(static_cast<size_t>(col_rows) * col_cols);
    core::aligned_vector<float> bw_dout_pre_bn;  // BN backward 仅在 use_bn 时使用

    // 1. 计算整个 batch 的激活梯度
    core::aligned_vector<float> d_act(total_output_size);
    for (int i = 0; i < total_output_size; ++i) {
        d_act[i] = dout[i] * core::activate_der(output_ptr_full[i], act_type);
    }

    // 1.5 BN backward：对整个 batch 统一处理（需要 batch 统计量）
    const float* grad_base = d_act.data();
    if (use_bn && bn) {
        bw_dout_pre_bn.resize(total_output_size);
        bn->backward(d_act, &bw_dout_pre_bn, batch_size);
        grad_base = bw_dout_pre_bn.data();
    }

    for (int b = 0; b < batch_size; ++b) {
        const float* in_ptr = &input_ptr_full[b * in_channels * input_height * input_width];
        float* din_ptr = din ? &(*din)[b * in_channels * input_height * input_width] : nullptr;
        const float* grad_ptr = grad_base + b * output_size_per_batch;

        // 2. 偏置梯度: db[oc] += sum_s grad[oc, s]
        // 有 BN 时 conv bias 不参与前向（BN 的 beta 已包含偏移量），跳过 db 累积
        if (!(use_bn && bn)) {
            for (int oc = 0; oc < out_channels; ++oc) {
                float sum = 0.0f;
                const float* row = grad_ptr + oc * col_cols;
                for (int s = 0; s < col_cols; ++s) sum += row[s];
                db[oc] += sum;
            }
        }

        // 3. im2col转换输入
        assert(col_buffer.size() >= static_cast<size_t>(col_rows) * col_cols &&
               "conv backward: col_buffer 太小");
        assert(static_cast<size_t>(b + 1) * in_channels * input_height * input_width <=
               (full_input.empty() ? input.size() : full_input.size()) &&
               "conv backward: input_ptr_full 越界");
        core::im2col(in_ptr, in_channels, input_height, input_width,
                     kernel_size, kernel_size, stride, stride, padding, padding,
                     col_buffer.data());

        // === DIAG: 第一层 backward 关键值 ===
        if (out_channels == 64 && in_channels == 3) {
            float col_max = 0, act_max = 0;
            for (size_t i = 0; i < col_buffer.size(); ++i) if (std::abs(col_buffer[i]) > col_max) col_max = std::abs(col_buffer[i]);
            for (int i = 0; i < output_size_per_batch; ++i) if (std::abs(grad_ptr[i]) > act_max) act_max = std::abs(grad_ptr[i]);
            if (AI::network::compatible::yolov8::debug::show_all_debug())
                print(MES::_inf, "[DIAG-CONV0-BWD] im2col_max={:.6f} dout_act_max={:.6f} col_rows={} col_cols={} batch={}",
                   col_max, act_max, col_rows, col_cols, batch_size);
        }

        // 通道数太少时退化为串行；上限 4 防止高并行度下 local_dout_t/local_dw_t 内存爆炸
        int max_bw_threads = static_cast<int>(std::thread::hardware_concurrency() / 2);
        int bw_threads = (out_channels >= num_threads * 4) ? std::min(num_threads, max_bw_threads) : 1;

        assert(bw_dout_t.size() >= static_cast<size_t>(col_cols) * out_channels &&
               "conv backward: bw_dout_t 太小");
        assert(bw_wt.size() >= static_cast<size_t>(col_rows) * out_channels &&
               "conv backward: bw_wt 太小");
        if (bw_threads <= 1) {
            // ===== 串行路径 =====
            // 4. 权重梯度: dw += grad × col_buffer^T
            for (int oc = 0; oc < out_channels; ++oc) {
                for (int s = 0; s < col_cols; ++s) {
                    bw_dout_t[s * out_channels + oc] = grad_ptr[oc * col_cols + s];
                }
            }
            std::fill(bw_wt.begin(), bw_wt.end(), 0.0f);
            core::gemm(col_rows, out_channels, col_cols,
                       col_buffer.data(), col_cols,
                       bw_dout_t.data(), out_channels,
                       bw_wt.data(), out_channels,
                       1.0f, 0.0f, "反向传播");
            // === DIAG: GEMM 后 wt 值 ===
            if (out_channels == 64 && in_channels == 3) {
                float wt_max = 0;
                for (size_t i = 0; i < bw_wt.size(); ++i) if (std::abs(bw_wt[i]) > wt_max) wt_max = std::abs(bw_wt[i]);
                if (AI::network::compatible::yolov8::debug::show_all_debug())
                    print(MES::_inf, "[DIAG-CONV0-BWD] gemm_wt_max={:.6f} bw_wt[0]={:.6f}", wt_max, bw_wt[0]);
            }
            for (int oc = 0; oc < out_channels; ++oc) {
                for (int k = 0; k < col_rows; ++k) {
                    dw[oc * col_rows + k] += bw_wt[k * out_channels + oc];
                }
            }

            // 5. 输入梯度: din = col2im(weights^T × grad)
            assert(bw_grad_col.size() >= static_cast<size_t>(col_rows) * col_cols &&
                   "conv backward: bw_grad_col 太小");
            assert(dw.size() >= static_cast<size_t>(out_channels) * col_rows &&
                   "conv backward: dw 太小");
            for (int oc = 0; oc < out_channels; ++oc) {
                for (int k = 0; k < col_rows; ++k) {
                    bw_wt[k * out_channels + oc] = weights[oc * col_rows + k];
                }
            }
            std::fill(bw_grad_col.begin(), bw_grad_col.end(), 0.0f);
            core::gemm(col_rows, col_cols, out_channels,
                       bw_wt.data(), out_channels,
                       grad_ptr, col_cols,
                       bw_grad_col.data(), col_cols,
                       1.0f, 0.0f, "反向传播");
            if (din_ptr) {
                core::col2im(bw_grad_col.data(), in_channels, input_height, input_width,
                            kernel_size, kernel_size, stride, stride, padding, padding,
                            din_ptr);
            }
        } else {
            // ===== 权重梯度 GEMM 通道级并行 =====
            // 每线程处理 [ch_start, ch_end) 个输出通道的权重梯度
            // col_buffer [col_rows, col_cols] 共享只读
            // dw [out_channels, col_rows] 按行切片写不同区域 → 无竞争
            auto& scheduler = AI::network::core::ai_scheduler::get_instance();
            int ch_per_thread = (out_channels + bw_threads - 1) / bw_threads;
            std::vector<AI::network::core::ai_task_token<void>> tokens;
            tokens.reserve(bw_threads);

            for (int t = 0; t < bw_threads; ++t) {
                int ch_start = t * ch_per_thread;
                int ch_end = std::min(ch_start + ch_per_thread, out_channels);
                if (ch_start >= ch_end) break;
                int ch_count = ch_end - ch_start;

                tokens.push_back(scheduler.submit_intra([this, ch_start, ch_count, col_cols, col_rows, grad_ptr]() {
                    // 每线程独立 buffer，ld=ch_count 保持缓存友好
                    std::vector<float> local_dout_t(col_cols * ch_count);
                    for (int oc = 0; oc < ch_count; ++oc) {
                        for (int s = 0; s < col_cols; ++s) {
                            local_dout_t[s * ch_count + oc] =
                                grad_ptr[(ch_start + oc) * col_cols + s];
                        }
                    }
                    std::vector<float> local_dw_t(col_rows * ch_count, 0.0f);
                    core::gemm(col_rows, ch_count, col_cols,
                               col_buffer.data(), col_cols,
                               local_dout_t.data(), ch_count,
                               local_dw_t.data(), ch_count,
                               1.0f, 0.0f, "反向传播");
                    // 累加到 dw（写不同行区间，无竞争）
                    for (int oc = 0; oc < ch_count; ++oc) {
                        for (int k = 0; k < col_rows; ++k) {
                            dw[(ch_start + oc) * col_rows + k] += local_dw_t[k * ch_count + oc];
                        }
                    }
                }));
            }
            for (auto& tok : tokens) tok.wait();

            // 5. 输入梯度: grad_col = weights^T × dout_activated
            // 权重转置: W^T[col_rows × out_channels] ← W[out_channels × col_rows]
            for (int oc = 0; oc < out_channels; ++oc) {
                for (int k = 0; k < col_rows; ++k) {
                    bw_wt[k * out_channels + oc] = weights[oc * col_rows + k];
                }
            }

            // 按 col_rows 切片并行（与权重梯度同线程数，但检查 col_rows 是否足够大）
            int ig_threads = (col_rows >= bw_threads * 4) ? bw_threads : 1;

            if (ig_threads <= 1) {
                // 串行路径
                std::fill(bw_grad_col.begin(), bw_grad_col.end(), 0.0f);
                core::gemm(col_rows, col_cols, out_channels,
                           bw_wt.data(), out_channels,
                           grad_ptr, col_cols,
                           bw_grad_col.data(), col_cols,
                           1.0f, 0.0f, "反向传播-输入梯度");
            } else {
                // 并行路径: grad_col 每行独立，按行切片分派
                // 每个线程写 bw_grad_col 的不同行区间 → 无竞争
                int rows_per_thread = (col_rows + ig_threads - 1) / ig_threads;
                std::vector<AI::network::core::ai_task_token<void>> ig_tokens;
                ig_tokens.reserve(ig_threads);

                for (int t = 0; t < ig_threads; ++t) {
                    int rs = t * rows_per_thread;
                    int re = std::min(rs + rows_per_thread, col_rows);
                    if (rs >= re) break;
                    const float* grad_ptr2 = grad_ptr;
                    ig_tokens.push_back(scheduler.submit_intra([this, rs, re, col_cols, grad_ptr2, &bw_wt, &bw_grad_col]() {
                        core::gemm(re - rs, col_cols, out_channels,
                                   bw_wt.data() + rs * out_channels, out_channels,
                                   grad_ptr2, col_cols,
                                   bw_grad_col.data() + rs * col_cols, col_cols,
                                   1.0f, 0.0f, "反向传播-输入梯度");
                    }));
                }
                for (auto& t : ig_tokens) t.wait();
            }

            if (din_ptr) {
                core::col2im(bw_grad_col.data(), in_channels, input_height, input_width,
                            kernel_size, kernel_size, stride, stride, padding, padding,
                            din_ptr);
            }
        }
    }

    // NaN 防御：dw/db 中任何 NaN/inf 替换为 0，防止污染权重
    for (size_t i = 0; i < dw.size(); ++i) {
        if (!std::isfinite(dw[i])) dw[i] = 0.0f;
    }
    for (size_t i = 0; i < db.size(); ++i) {
        if (!std::isfinite(db[i])) db[i] = 0.0f;
    }

    // 层间权重梯度裁剪：防止 dw/db 在反向传播中指数爆炸
    {
        float dw_max = 0.0f;
        for (float v : dw) { float a = std::abs(v); if (a > dw_max) dw_max = a; }
        float db_max = 0.0f;
        for (float v : db) { float a = std::abs(v); if (a > db_max) db_max = a; }
        float max_abs = (std::max)(dw_max, db_max);
        if (max_abs > 10.0f) {
            float scale = 10.0f / max_abs;
            for (float& v : dw) v *= scale;
            for (float& v : db) v *= scale;
        }
    }

    // din NaN 防御
    if (din) {
        for (size_t i = 0; i < din->size(); ++i) {
            if (!std::isfinite((*din)[i])) (*din)[i] = 0.0f;
        }
    }
}

// workspace 版 backward：从外部传入 forward 输入/输出（避免读取被并发覆盖的成员变量）
void conv2d_layer::backward(const core::aligned_vector<float>& dout, core::aligned_vector<float>* din, int batch_size,
                            const core::aligned_vector<float>& forward_input,
                            const core::aligned_vector<float>& forward_output,
                            int num_threads) {
    // 只替换 backward 实际读取的 full_input/full_output，不动 input/output/col_buffer
    auto saved_full_input = std::move(full_input);
    auto saved_full_output = std::move(full_output);

    full_input = forward_input;
    full_output = forward_output;

    backward(dout, din, batch_size, num_threads);

    full_input = std::move(saved_full_input);
    full_output = std::move(saved_full_output);
}

void conv2d_layer::update_weights(float learning_rate) {
    assert(static_cast<int>(weights.size()) == static_cast<int>(dw.size()) &&
           "conv2d update_weights: weights.size() != dw.size()");
    assert(static_cast<int>(bias.size()) == static_cast<int>(db.size()) &&
           "conv2d update_weights: bias.size() != db.size()");
    for (size_t i = 0; i < weights.size(); ++i) {
        weights[i] -= learning_rate * dw[i];
        weights[i] = std::clamp(weights[i], -10.0f, 10.0f);
    }
    for (size_t i = 0; i < bias.size(); ++i) {
        bias[i] -= learning_rate * db[i];
        bias[i] = std::clamp(bias[i], -10.0f, 10.0f);
    }
    // BN 参数更新
    if (use_bn && bn) {
        bn->update_weights(learning_rate);
    }
}

// ============================================================================
// update_weights_slice - 并行权重更新切片
//
// 每个切片处理 parameters[slice_id/total_slices, (slice_id+1)/total_slices)
// 多切片同时写不同内存区域(weights/bias的不同区间),无竞争
// ============================================================================

void conv2d_layer::update_weights_slice(float learning_rate, int slice_id, int total_slices) {
    assert(total_slices > 0 && "update_weights_slice: total_slices must be > 0");
    assert(slice_id >= 0 && slice_id < total_slices &&
           "update_weights_slice: slice_id out of range");
    assert(static_cast<int>(weights.size()) == static_cast<int>(dw.size()) &&
           "conv2d update_weights_slice: weights.size() != dw.size()");
    assert(static_cast<int>(bias.size()) == static_cast<int>(db.size()) &&
           "conv2d update_weights_slice: bias.size() != db.size()");

    print(MES::_log, "<conv2d> [DIAG] update_weights_slice this={} slice={}/{} weights={} bias={} out_ch={}",
          (void*)this, slice_id, total_slices, weights.size(), bias.size(), out_channels);

    // 权重切片
    int w_per_slice = (static_cast<int>(weights.size()) + total_slices - 1) / total_slices;
    int w_start = slice_id * w_per_slice;
    int w_end = std::min(w_start + w_per_slice, static_cast<int>(weights.size()));

    print(MES::_log, "<conv2d> [DIAG] 权重切片 w_start={} w_end={} dw.size={}", w_start, w_end, dw.size());

    assert(w_start >= 0 && "update_weights_slice: w_start < 0");
    assert(w_end <= static_cast<int>(weights.size()) && "update_weights_slice: w_end > weights.size()");
    assert(w_end <= static_cast<int>(dw.size()) && "update_weights_slice: w_end > dw.size()");

    for (int i = w_start; i < w_end; ++i) {
        weights[i] -= learning_rate * dw[i];
        weights[i] = std::clamp(weights[i], -10.0f, 10.0f);
    }

    // 偏置切片
    int b_per_slice = (static_cast<int>(bias.size()) + total_slices - 1) / total_slices;
    int b_start = slice_id * b_per_slice;
    int b_end = std::min(b_start + b_per_slice, static_cast<int>(bias.size()));

    print(MES::_log, "<conv2d> [DIAG] 偏置切片 b_start={} b_end={} db.size={}", b_start, b_end, db.size());

    assert(b_start >= 0 && "update_weights_slice: b_start < 0");
    assert(b_end <= static_cast<int>(bias.size()) && "update_weights_slice: b_end > bias.size()");
    assert(b_end <= static_cast<int>(db.size()) && "update_weights_slice: b_end > db.size()");

    for (int i = b_start; i < b_end; ++i) {
        bias[i] -= learning_rate * db[i];
        bias[i] = std::clamp(bias[i], -10.0f, 10.0f);
    }

    print(MES::_log, "<conv2d> [DIAG] update_weights_slice 完成 this={}", (void*)this);
}

void conv2d_layer::init_weights(std::function<float(int, int)> initializer) {
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_real_distribution<float> dist(-1.0f, 1.0f);

    int fan_in = in_channels * kernel_size * kernel_size;
    int fan_out = out_channels * kernel_size * kernel_size;

    float scale = initializer ? initializer(fan_in, fan_out)
                              : std::sqrt(2.0f / static_cast<float>(fan_in));

    for (auto& w : weights) {
        w = dist(gen) * scale;
    }
    for (auto& b : bias) {
        b = 0.0f;
    }
}

// ============================================================================
// reorder_weights_cnhw - 权重CNHW转置
//
// 布局变换: [C_out][C_in * K * K] → [C_in][C_out * K * K]
//
// 原始: weights[c_out * (C_in * K * K) + c_in * (K * K) + kh * K + kw]
// 转置: weights[c_in * (C_out * K * K) + c_out * (K * K) + kh * K + kw]
//
// 优化原理:
//   在im2col + GEMM流程中，col_buffer按输入通道展开。
//   CNHW布局使同一输入通道的所有输出通道权重连续，
//   提高GEMM乘累加时的空间局部性和缓存行利用率。
// ============================================================================

void conv2d_layer::reorder_weights_cnhw() {
    int col_rows = in_channels * kernel_size * kernel_size;
    int total = out_channels * col_rows;

    assert(static_cast<int>(weights.size()) == total &&
           "reorder_weights_cnhw: weights.size() mismatch");

    core::aligned_vector<float> reordered(total);

    for (int co = 0; co < out_channels; ++co) {
        for (int ci = 0; ci < in_channels; ++ci) {
            for (int kh = 0; kh < kernel_size; ++kh) {
                for (int kw = 0; kw < kernel_size; ++kw) {
                    int orig_idx = co * col_rows + ci * (kernel_size * kernel_size) + kh * kernel_size + kw;
                    int new_idx = ci * (out_channels * kernel_size * kernel_size) +
                                  co * (kernel_size * kernel_size) + kh * kernel_size + kw;
                    reordered[new_idx] = weights[orig_idx];
                }
            }
        }
    }

    weights = std::move(reordered);
}

// ========== max_pool2d_layer 实现 ==========

max_pool2d_layer::max_pool2d_layer(int pool_sz, int strd, int pad)
    : pool_size(pool_sz), stride(strd > 0 ? strd : pool_sz), padding(pad),
      channels(0), input_height(0), input_width(0),
      output_height(0), output_width(0) {}

void max_pool2d_layer::set_input_shape(int ch, int height, int width) {
    channels = ch;
    input_height = height;
    input_width = width;

    output_height = (height + 2 * padding - pool_size) / stride + 1;
    output_width = (width + 2 * padding - pool_size) / stride + 1;
}

void max_pool2d_layer::forward(const core::aligned_vector<float>& batch_input, int batch_size) {
    if (channels == 0 || input_height == 0 || input_width == 0) {
        print(MES::_err, "<AI_NET_MAXPOOL2D> 请先调用 set_input_shape 设置输入尺寸");
        return;
    }

    input = batch_input;
    output.resize(batch_size * channels * output_height * output_width);
    max_indices.resize(batch_size * channels * output_height * output_width);

    for (int b = 0; b < batch_size; ++b) {
        for (int c = 0; c < channels; ++c) {
            for (int oh = 0; oh < output_height; ++oh) {
                for (int ow = 0; ow < output_width; ++ow) {
                    int out_idx = b * channels * output_height * output_width +
                                 c * output_height * output_width + oh * output_width + ow;

                    float max_val = -std::numeric_limits<float>::infinity();
                    int max_idx = -1;

                    for (int ph = 0; ph < pool_size; ++ph) {
                        for (int pw = 0; pw < pool_size; ++pw) {
                            int ih = oh * stride - padding + ph;
                            int iw = ow * stride - padding + pw;

                            if (ih >= 0 && ih < input_height && iw >= 0 && iw < input_width) {
                                int in_idx = b * channels * input_height * input_width +
                                            c * input_height * input_width + ih * input_width + iw;

                                if (input[in_idx] > max_val) {
                                    max_val = input[in_idx];
                                    max_idx = in_idx;
                                }
                            }
                        }
                    }

                    output[out_idx] = max_val;
                    max_indices[out_idx] = max_idx;
                }
            }
        }
    }
}

void max_pool2d_layer::backward(const core::aligned_vector<float>& dout, core::aligned_vector<float>* din, int batch_size) {
    if (!din) return;

    din->assign(batch_size * channels * input_height * input_width, 0.0f);

    for (int b = 0; b < batch_size; ++b) {
        for (int c = 0; c < channels; ++c) {
            for (int oh = 0; oh < output_height; ++oh) {
                for (int ow = 0; ow < output_width; ++ow) {
                    int out_idx = b * channels * output_height * output_width +
                                 c * output_height * output_width + oh * output_width + ow;

                    if (max_indices[out_idx] >= 0) {
                        (*din)[max_indices[out_idx]] += dout[out_idx];
                    }
                }
            }
        }
    }
}

// ========== avg_pool2d_layer 实现 ==========

avg_pool2d_layer::avg_pool2d_layer(int pool_sz, int strd, int pad)
    : pool_size(pool_sz), stride(strd > 0 ? strd : pool_sz), padding(pad),
      channels(0), input_height(0), input_width(0),
      output_height(0), output_width(0) {}

void avg_pool2d_layer::set_input_shape(int ch, int height, int width) {
    channels = ch;
    input_height = height;
    input_width = width;

    output_height = (height + 2 * padding - pool_size) / stride + 1;
    output_width = (width + 2 * padding - pool_size) / stride + 1;
}

void avg_pool2d_layer::forward(const core::aligned_vector<float>& batch_input, int batch_size) {
    if (channels == 0 || input_height == 0 || input_width == 0) {
        print(MES::_err, "<AI_NET_AVGPOOL2D> 请先调用 set_input_shape 设置输入尺寸");
        return;
    }

    input = batch_input;
    output.resize(batch_size * channels * output_height * output_width);

    for (int b = 0; b < batch_size; ++b) {
        for (int c = 0; c < channels; ++c) {
            for (int oh = 0; oh < output_height; ++oh) {
                for (int ow = 0; ow < output_width; ++ow) {
                    int out_idx = b * channels * output_height * output_width +
                                 c * output_height * output_width + oh * output_width + ow;

                    float sum = 0.0f;
                    int count = 0;

                    for (int ph = 0; ph < pool_size; ++ph) {
                        for (int pw = 0; pw < pool_size; ++pw) {
                            int ih = oh * stride - padding + ph;
                            int iw = ow * stride - padding + pw;

                            if (ih >= 0 && ih < input_height && iw >= 0 && iw < input_width) {
                                int in_idx = b * channels * input_height * input_width +
                                            c * input_height * input_width + ih * input_width + iw;
                                sum += input[in_idx];
                                ++count;
                            }
                        }
                    }

                    output[out_idx] = count > 0 ? sum / count : 0.0f;
                }
            }
        }
    }
}

void avg_pool2d_layer::backward(const core::aligned_vector<float>& dout, core::aligned_vector<float>* din, int batch_size) {
    if (!din) return;

    din->assign(batch_size * channels * input_height * input_width, 0.0f);

    for (int b = 0; b < batch_size; ++b) {
        for (int c = 0; c < channels; ++c) {
            for (int oh = 0; oh < output_height; ++oh) {
                for (int ow = 0; ow < output_width; ++ow) {
                    int out_idx = b * channels * output_height * output_width +
                                 c * output_height * output_width + oh * output_width + ow;

                    int count = 0;
                    for (int ph = 0; ph < pool_size; ++ph) {
                        for (int pw = 0; pw < pool_size; ++pw) {
                            int ih = oh * stride - padding + ph;
                            int iw = ow * stride - padding + pw;
                            if (ih >= 0 && ih < input_height && iw >= 0 && iw < input_width) {
                                ++count;
                            }
                        }
                    }

                    float grad = count > 0 ? dout[out_idx] / count : 0.0f;

                    for (int ph = 0; ph < pool_size; ++ph) {
                        for (int pw = 0; pw < pool_size; ++pw) {
                            int ih = oh * stride - padding + ph;
                            int iw = ow * stride - padding + pw;

                            if (ih >= 0 && ih < input_height && iw >= 0 && iw < input_width) {
                                int in_idx = b * channels * input_height * input_width +
                                            c * input_height * input_width + ih * input_width + iw;
                                (*din)[in_idx] += grad;
                            }
                        }
                    }
                }
            }
        }
    }
}

} // namespace layers
} // namespace network
} // namespace AI

// GPU 常驻前向实现（在 namespace 外，因为需要完整类型）
namespace AI {
namespace network {
namespace layers {

mylib::result<gpu::gpu_tensor, network_error> conv2d_layer::forward_gpu_resident(
    const gpu::gpu_tensor& input_gpu,
    int batch_size,
    gpu::gpu_forward_dispatcher& dispatcher,
    const gpu::gpu_tensor& weight_gpu,
    const gpu::gpu_tensor& bias_gpu,
    bool use_bn,
    const gpu::gpu_tensor& gamma_gpu,
    const gpu::gpu_tensor& beta_gpu,
    const gpu::gpu_tensor& mean_gpu,
    const gpu::gpu_tensor& var_gpu,
    float bn_epsilon
) {
    if (!dispatcher.is_ready()) {
        return mylib::result<gpu::gpu_tensor, network_error>::failure(
            network_error::gpu_unavailable);
    }

    // 优化：GPU 全链路执行 GEMM + BN + Activation
    // 同时输出pre-BN GEMM结果供backward使用（避免backward时重新计算）
    // normalized/std_dev 在GPU上计算并保存，backward时按需下载

    // 1. GPU GEMM + BN + Activation（全GPU），同时输出pre-BN GEMM结果
    auto dual_result = dispatcher.dispatch_conv2d_forward_fused_dual_output(
        input_gpu, weight_gpu, bias_gpu,
        gamma_gpu, beta_gpu, mean_gpu, var_gpu,
        batch_size, in_channels, out_channels,
        input_height, input_width,
        kernel_size, stride, padding,
        output_height, output_width,
        use_bn, static_cast<int>(act_type), bn_epsilon);

    if (!dual_result.ok()) {
        return mylib::result<gpu::gpu_tensor, network_error>::failure(
            network_error::gpu_error);
    }

    auto& [final_result, gemm_pre_bn] = dual_result.value();

    // 保存 pre-BN GEMM 输出（BN 输入）供 backward 使用
    gemm_pre_bn_gpu = gemm_pre_bn;

    // 2. 计算batch statistics（GPU）—— 填充normalized/std_dev供backward使用
    if (use_bn && bn) {
        int spatial_size = output_height * output_width;
        int element_count = batch_size * out_channels * spatial_size;
        
        // 确保GPU buffer已分配
        if (bn->normalized_gpu.host_data.size() != static_cast<size_t>(element_count)) {
            bn->normalized_gpu = dispatcher.upload_tensor(std::vector<float>(element_count, 0.0f)).value();
        }
        if (bn->std_dev_gpu.host_data.size() != static_cast<size_t>(out_channels)) {
            bn->std_dev_gpu = dispatcher.upload_tensor(std::vector<float>(out_channels, 0.0f)).value();
        }
        if (bn->mean_gpu.host_data.size() != static_cast<size_t>(out_channels)) {
            bn->mean_gpu = dispatcher.upload_tensor(std::vector<float>(out_channels, 0.0f)).value();
        }
        if (bn->var_gpu.host_data.size() != static_cast<size_t>(out_channels)) {
            bn->var_gpu = dispatcher.upload_tensor(std::vector<float>(out_channels, 0.0f)).value();
        }
        
        // GPU计算batch statistics
        auto stats_result = dispatcher.dispatch_batch_stats_forward(
            gemm_pre_bn, bn->mean_gpu, bn->var_gpu, bn->std_dev_gpu, bn->normalized_gpu,
            out_channels, element_count, spatial_size, batch_size, bn_epsilon);
        
        if (!stats_result.ok()) {
            // GPU计算失败，回退CPU
            print(MES::_war, "[forward_gpu_resident] batch_stats_forward_gpu失败, 回退CPU");
            std::vector<float> gemm_cpu;
            dispatcher.download_tensor(gemm_pre_bn, gemm_cpu);
            core::aligned_vector<float> gemm_aligned(gemm_cpu.begin(), gemm_cpu.end());
            bn->forward(gemm_aligned, batch_size, spatial_size);
        }

        // 重建 BN 输出（= Activation 输入）供 backward 的 activation 链使用
        if (bn->bn_output_gpu.host_data.size() != static_cast<size_t>(element_count)) {
            bn->bn_output_gpu = dispatcher.upload_tensor(std::vector<float>(element_count, 0.0f)).value();
        }
        auto bn_out_result = dispatcher.dispatch_bn_output_gpu(
            bn->normalized_gpu, gamma_gpu, beta_gpu, bn->bn_output_gpu,
            out_channels, element_count, spatial_size);
        if (!bn_out_result.ok()) {
            // 重建失败时用 CPU 计算
            print(MES::_war, "[forward_gpu_resident] bn_output_gpu失败, 回退CPU");
            std::vector<float> norm_cpu;
            dispatcher.download_tensor(bn->normalized_gpu, norm_cpu);
            std::vector<float> gamma_cpu(gamma_gpu.host_data.begin(), gamma_gpu.host_data.end());
            std::vector<float> beta_cpu(beta_gpu.host_data.begin(), beta_gpu.host_data.end());
            std::vector<float> out_cpu(element_count, 0.0f);
            for (int i = 0; i < element_count; ++i) {
                int f = (i / spatial_size) % out_channels;
                out_cpu[i] = gamma_cpu[f] * norm_cpu[i] + beta_cpu[f];
            }
            bn->bn_output_gpu = dispatcher.upload_tensor(out_cpu).value();
        }
    }

    return mylib::result<gpu::gpu_tensor, network_error>::success(std::move(final_result));
}

} // namespace layers
} // namespace network
} // namespace AI