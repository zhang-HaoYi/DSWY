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
#include "../core/aligned_allocator.h"
#include "../gpu/gpu_backend.h"
#include "norm_layer.h"
#include "../../../message/print.hpp"
#include "../../../mylib/result.hpp"

namespace AI {
namespace network {

// 前向声明
namespace gpu {
    class gpu_forward_dispatcher;
}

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

    core::aligned_vector<float> weights;
    core::aligned_vector<float> bias;

    core::aligned_vector<float> input;
    core::aligned_vector<float> output;
    core::aligned_vector<float> full_input;   // 完整 batch 输入副本（供 backward）
    core::aligned_vector<float> full_output;  // 完整 batch 输出副本（供 backward）
    core::aligned_vector<float> col_buffer;
    core::aligned_vector<float> col_buffer_block_;  // forward_blocked 临时缓冲区（K_BLOCK × col_cols）
    size_t max_col_size_;  // col_buffer 预分配的最大尺寸（字节数/float数）

    core::aligned_vector<float> dw;
    core::aligned_vector<float> db;

    // backward 缓冲区已移至 backward() 局部变量（避免所有层同时常驻 ~2GB 内存）
    // col_buffer 仍为成员变量（forward 和 backward 共享复用）

    core::activate_type act_type;

    // Batch Normalization（可选，YOLOv8 需要 Conv→BN→SiLU）
    bool use_bn = false;
    std::unique_ptr<batch_norm_layer> bn;

    gpu::compute_backend backend;
    gpu::gpu_layer_data gpu_data;

    // GPU 常驻路径：pre-BN GEMM 输出（BN 输入），forward 时保存供 backward 使用
    // 数学上：y = Act(BN(Gemm(x)))，BN backward 需要 Gemm(x) 作为输入
    gpu::gpu_tensor gemm_pre_bn_gpu;

    conv2d_layer(int in_ch, int out_ch, int ksize, int strd = 1, int pad = 0,
                core::activate_type act = core::_RELU);

    void set_input_shape(int height, int width);
    void enable_bn(float momentum = 0.1f, float eps = 1e-5f) {
        use_bn = true;
        bn = std::make_unique<batch_norm_layer>(out_channels, momentum, eps);
    }
    void forward(const core::aligned_vector<float>& batch_input, int batch_size, int num_threads = 1);
    void forward_cpu(const core::aligned_vector<float>& batch_input, int batch_size, int num_threads = 1);
    void forward_blocked(const core::aligned_vector<float>& batch_input, int batch_size);
    void forward_gpu(const core::aligned_vector<float>& batch_input, int batch_size);

    // GPU 常驻前向：输入输出都是 gpu_tensor，结果留在 GPU 上
    // 用于 C2F/SPPF 等需要连续 GPU 计算的场景，消除中间数据传输
    // 返回 GPU 上的输出 tensor，调用者负责管理其生命周期
    // 注意：mean_gpu/var_gpu 为该层 running stats 的 GPU 缓存（非 const），
    //        forward 训练语义下会原地刷新为更新后的 running mean/var
    mylib::result<gpu::gpu_tensor, network_error> forward_gpu_resident(
        const gpu::gpu_tensor& input_gpu,
        int batch_size,
        gpu::gpu_forward_dispatcher& dispatcher,
        const gpu::gpu_tensor& weight_gpu,
        const gpu::gpu_tensor& bias_gpu,
        bool use_bn,
        const gpu::gpu_tensor& gamma_gpu,
        const gpu::gpu_tensor& beta_gpu,
        gpu::gpu_tensor& mean_gpu,
        gpu::gpu_tensor& var_gpu,
        float bn_epsilon
    );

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
    void forward_to(const core::aligned_vector<float>& batch_input, int batch_size,
                    core::aligned_vector<float>& external_output,
                    core::aligned_vector<float>& external_col_buffer,
                    int num_threads = 1);

    // ----- 非阻塞 DAG 前向接口（用于 dag_scheduler 的 prepare + slice 模式） -----

    // 前向准备（在 inter-op 任务中同步执行）
    // 对每个 batch 执行 im2col（如非 1x1），写入 col_buffer（per-batch 偏移）
    // 返回推荐的 intra-op 切片数
    int forward_prepare_batch(const core::aligned_vector<float>& batch_input, int batch_size,
                              core::aligned_vector<float>& external_output,
                              core::aligned_vector<float>& external_col_buffer);

    // 前向切片（在 intra-op 子任务中执行）
    // 处理 channels[ch_start, ch_end) 范围内所有 batch 的 GEMM + bias + activation
    void forward_slice(int slice_id, int total_slices,
                       const core::aligned_vector<float>& batch_input, int batch_size,
                       core::aligned_vector<float>& external_output,
                       const core::aligned_vector<float>& external_col_buffer);

    // ----------

    void backward(const core::aligned_vector<float>& dout, core::aligned_vector<float>* din, int batch_size,
                  int num_threads = 1);

    // workspace 版 backward：从外部传入 forward 输入/输出（避免读取被并发覆盖的成员变量）
    void backward(const core::aligned_vector<float>& dout, core::aligned_vector<float>* din, int batch_size,
                  const core::aligned_vector<float>& forward_input,
                  const core::aligned_vector<float>& forward_output,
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

    core::aligned_vector<float> input;
    core::aligned_vector<float> output;
    std::vector<int> max_indices;

    max_pool2d_layer(int pool_sz, int strd = 0, int pad = 0);
    void set_input_shape(int ch, int height, int width);
    void forward(const core::aligned_vector<float>& batch_input, int batch_size);
    void backward(const core::aligned_vector<float>& dout, core::aligned_vector<float>* din, int batch_size);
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

    core::aligned_vector<float> input;
    core::aligned_vector<float> output;

    avg_pool2d_layer(int pool_sz, int strd = 0, int pad = 0);
    void set_input_shape(int ch, int height, int width);
    void forward(const core::aligned_vector<float>& batch_input, int batch_size);
    void backward(const core::aligned_vector<float>& dout, core::aligned_vector<float>* din, int batch_size);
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

    void forward(const core::aligned_vector<float>& batch_input, int batch_size, core::aligned_vector<float>& output) {
        output = batch_input;
    }

    void backward(const core::aligned_vector<float>& dout, core::aligned_vector<float>* din, int batch_size) {
        if (din) *din = dout;
    }
};

} // namespace layers
} // namespace network
} // namespace AI