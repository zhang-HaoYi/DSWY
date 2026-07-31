// conv_layer.h - 卷积层声明
// 声明卷积、池化、展平等网络层类
// 实现分离至 conv_layer.cpp

#pragma once

#include <vector>
#include <cmath>
#include <algorithm>
#include <random>
#include <string>
#include <stdexcept>
#include <functional>

#include <nlohmann/json.hpp>
#include "../core/activate.h"
#include "../gpu/gpu_backend.h"
#include "norm_layer.h"
#include "../../../message/print.hpp"

namespace AI {
namespace network {
namespace layers {

class conv2d_layer {
public:
    int in_channels;
    int out_channels;
    int kernel_size;
    int stride;
    int padding;

    int input_height;
    int input_width;
    int output_height;
    int output_width;

    std::vector<float> weights;
    std::vector<float> bias;

    std::vector<float> input;
    std::vector<float> output;
    std::vector<float> full_input;   // 完整 batch 输入副本（供 backward）
    std::vector<float> full_output;  // 完整 batch 输出副本（供 backward）
    std::vector<float> col_buffer;
    std::vector<float> col_buffer_block_;  // forward_blocked 临时缓冲区（K_BLOCK × col_cols）
    size_t max_col_size_;  // col_buffer 预分配的最大尺寸（字节数/float数）

    std::vector<float> dw;
    std::vector<float> db;

    // backward 预分配缓冲区（避免每 batch 反复 new/delete）
    std::vector<float> bw_dout_activated_;  // [out_channels * output_h * output_w]
    std::vector<float> bw_dout_pre_bn_;     // BN backward 输出（pre-activation 梯度）
    std::vector<float> bw_dout_t_;          // [col_cols * out_channels]
    std::vector<float> bw_wt_;              // [col_rows * out_channels]
    std::vector<float> bw_grad_col_;        // [col_rows * col_cols]
    size_t bw_buf_size_;                    // 已分配的尺寸（元素数）

    core::activate_type act_type;

    // Batch Normalization（可选，YOLOv8 需要 Conv→BN→SiLU）
    bool use_bn = false;
    std::unique_ptr<batch_norm_layer> bn;

    gpu::compute_backend backend;
    gpu::gpu_layer_data gpu_data;

    conv2d_layer(int in_ch, int out_ch, int ksize, int strd = 1, int pad = 0,
                core::activate_type act = core::_RELU);

    void set_input_shape(int height, int width);
    void enable_bn(float momentum = 0.1f, float eps = 1e-5f) {
        use_bn = true;
        bn = std::make_unique<batch_norm_layer>(out_channels, momentum, eps);
    }
    void forward(const std::vector<float>& batch_input, int batch_size, int num_threads = 1);
    void forward_cpu(const std::vector<float>& batch_input, int batch_size, int num_threads = 1);
    void forward_blocked(const std::vector<float>& batch_input, int batch_size);
    void forward_gpu(const std::vector<float>& batch_input, int batch_size);

    /**
     * @deprecated 已废弃 - 线程安全前向接口已改用 DAG 模式
     *
     * 原因：
     * - DAG 调度器使用 forward_prepare_batch + forward_slice 模式
     * - 此方法需要外部提供缓冲区，管理复杂
     * - 新代码应使用 forward() 或 DAG 接口
     *
     * 替代方案：
     * - 使用 forward() 写入成员变量 output
     * - 使用 forward_prepare_batch() + forward_slice() 配合 DAG 调度
     */
    [[deprecated("请使用 forward() 或 DAG 接口 forward_prepare_batch/forward_slice")]]
    void forward_to(const std::vector<float>& batch_input, int batch_size,
                    std::vector<float>& external_output,
                    std::vector<float>& external_col_buffer,
                    int num_threads = 1);

    // ----- 非阻塞 DAG 前向接口（用于 dag_scheduler 的 prepare + slice 模式） -----

    // 前向准备（在 inter-op 任务中同步执行）
    // 对每个 batch 执行 im2col（如非 1x1），写入 col_buffer（per-batch 偏移）
    // 返回推荐的 intra-op 切片数
    int forward_prepare_batch(const std::vector<float>& batch_input, int batch_size,
                              std::vector<float>& external_output,
                              std::vector<float>& external_col_buffer);

    // 前向切片（在 intra-op 子任务中执行）
    // 处理 channels[ch_start, ch_end) 范围内所有 batch 的 GEMM + bias + activation
    void forward_slice(int slice_id, int total_slices,
                       const std::vector<float>& batch_input, int batch_size,
                       std::vector<float>& external_output,
                       const std::vector<float>& external_col_buffer);

    // ----------

    void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size,
                  int num_threads = 1);

    // workspace 版 backward：从外部传入 forward 输入/输出（避免读取被并发覆盖的成员变量）
    void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size,
                  const std::vector<float>& forward_input,
                  const std::vector<float>& forward_output,
                  int num_threads = 1);

    void update_weights(float learning_rate);

    // 并行权重更新切片
    void update_weights_slice(float learning_rate, int slice_id, int total_slices);

    void init_weights(std::function<float(int, int)> initializer = nullptr);

    /**
     * @brief 权重CNHW转置：[C_out][C_in*K*K] → [C_in][C_out*K*K]
     *
     * 优化权重内存布局，提高im2col + GEMM流程中的缓存行利用率。
     * 转置后，同一输入通道的所有输出通道权重连续存储，
     * 在im2col展开时可获得更好的空间局部性。
     *
     * 注意：此方法会原地修改weights成员，转置后forward逻辑需适配新布局。
     * 当前forward_cpu/forward_blocked仍使用原始布局，需配合使用。
     */
    void reorder_weights_cnhw();

private:
    void im2col(const float* input_ptr, int col_height, int col_width);
};

class max_pool2d_layer {
public:
    int pool_size;
    int stride;
    int padding;

    int channels;
    int input_height;
    int input_width;
    int output_height;
    int output_width;

    std::vector<float> input;
    std::vector<float> output;
    std::vector<int> max_indices;

    max_pool2d_layer(int pool_sz, int strd = 0, int pad = 0);
    void set_input_shape(int ch, int height, int width);
    void forward(const std::vector<float>& batch_input, int batch_size);
    void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size);
};

class avg_pool2d_layer {
public:
    int pool_size;
    int stride;
    int padding;

    int channels;
    int input_height;
    int input_width;
    int output_height;
    int output_width;

    std::vector<float> input;
    std::vector<float> output;

    avg_pool2d_layer(int pool_sz, int strd = 0, int pad = 0);
    void set_input_shape(int ch, int height, int width);
    void forward(const std::vector<float>& batch_input, int batch_size);
    void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size);
};

class flatten_layer {
public:
    int input_channels;
    int input_height;
    int input_width;
    int output_size;

    flatten_layer() : input_channels(0), input_height(0), input_width(0), output_size(0) {}

    void set_input_shape(int ch, int height, int width) {
        input_channels = ch;
        input_height = height;
        input_width = width;
        output_size = ch * height * width;
    }

    void forward(const std::vector<float>& batch_input, int batch_size, std::vector<float>& output) {
        output = batch_input;
    }

    void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size) {
        if (din) *din = dout;
    }
};

} // namespace layers
} // namespace network
} // namespace AI