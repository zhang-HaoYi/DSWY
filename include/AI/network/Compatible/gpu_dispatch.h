// gpu_dispatch.h - GPU dispatch辅助类
// 封装RHI计算着色器调度器的使用，为兼容层提供GPU加速
//
// 功能：
// - 池化操作GPU dispatch
// - 拼接操作GPU dispatch
// - DFL解码GPU dispatch
// - 激活函数GPU dispatch
// - 逐元素运算GPU dispatch
//
// 使用方式：
//   gpu_dispatcher dispatcher;
//   dispatcher.initialize(gpu_backend);
//   dispatcher.dispatch_max_pool2d_same(input, output, ...);

#pragma once

#include "../gpu/gpu_backend.h"
#include "gpu/compatible_shaders.h"
#include "../../../rhi/compute_shader.h"
#include "../../../message/print.hpp"
#include <memory>
#include <vector>
#include <chrono>
#include <cmath>
#include <algorithm>
#include <numeric>

namespace AI {
namespace network {
namespace compatible {

// 使用gpu命名空间中的类型
using ::AI::network::gpu::gpu_backend;
using ::AI::network::gpu::gpu_buffer;
using ::AI::network::gpu::gpu_backend_type;

// ═══════════════════════════════════════════════════════════════════════════
// GPU/CPU对拍调试层
// ═══════════════════════════════════════════════════════════════════════════

// 全局调试开关（线程安全的静态变量）
inline bool& gpu_cpu_debug_enabled() {
    static bool enabled = false;
    return enabled;
}

inline void set_gpu_cpu_debug(bool enabled) {
    gpu_cpu_debug_enabled() = enabled;
}

inline bool is_gpu_cpu_debug_enabled() {
    return gpu_cpu_debug_enabled();
}

// 对拍日志辅助：计算max_diff和mean_diff并输出
inline void log_gpu_cpu_diff(const char* layer_name,
                              const std::vector<float>& gpu_out,
                              const std::vector<float>& cpu_out) {
    if (gpu_out.size() != cpu_out.size()) {
        print(MES::_war, "<GPU_Dispatcher_{}> 对拍失败: GPU输出大小({}) != CPU输出大小({})",
              layer_name, gpu_out.size(), cpu_out.size());
        return;
    }
    if (gpu_out.empty()) {
        print(MES::_inf, "<GPU_Dispatcher_{}> 对拍: 输出为空，跳过比较", layer_name);
        return;
    }
    float max_diff = 0.0f;
    float sum_diff = 0.0f;
    for (size_t i = 0; i < gpu_out.size(); ++i) {
        float diff = std::abs(gpu_out[i] - cpu_out[i]);
        max_diff = std::max(max_diff, diff);
        sum_diff += diff;
    }
    float mean_diff = sum_diff / static_cast<float>(gpu_out.size());
    print(MES::_inf, "<GPU_Dispatcher_{}> max_diff={:.6f}", layer_name, max_diff);
    print(MES::_inf, "<GPU_Dispatcher_{}> mean_diff={:.6f}", layer_name, mean_diff);
}

// ═══════════════════════════════════════════════════════════════════════════
// CPU参考实现（用于对拍验证）
// ═══════════════════════════════════════════════════════════════════════════
namespace cpu_ref {

// MaxPool2d Same Padding CPU参考实现
inline void run_max_pool(const std::vector<float>& input, std::vector<float>& output,
                          int batch_size, int channels, int height, int width, int pool_size) {
    output.resize(input.size());
    int pad = pool_size / 2;
    int spatial_size = height * width;
    for (int b = 0; b < batch_size; ++b) {
        for (int c = 0; c < channels; ++c) {
            for (int h = 0; h < height; ++h) {
                for (int w = 0; w < width; ++w) {
                    float max_val = -1e30f;
                    for (int kh = 0; kh < pool_size; ++kh) {
                        for (int kw = 0; kw < pool_size; ++kw) {
                            int ih = std::max(0, std::min(h + kh - pad, height - 1));
                            int iw = std::max(0, std::min(w + kw - pad, width - 1));
                            int idx = b * channels * spatial_size + c * spatial_size + ih * width + iw;
                            max_val = std::max(max_val, input[idx]);
                        }
                    }
                    int out_idx = b * channels * spatial_size + c * spatial_size + h * width + w;
                    output[out_idx] = max_val;
                }
            }
        }
    }
}

// Concat 2个张量 CPU参考实现
inline void run_concat_2(const std::vector<float>& tensor_a, const std::vector<float>& tensor_b,
                          std::vector<float>& output, int batch_size,
                          int channels_a, int channels_b, int height, int width) {
    int total_channels = channels_a + channels_b;
    int spatial_size = height * width;
    output.resize(batch_size * total_channels * spatial_size);
    for (int b = 0; b < batch_size; ++b) {
        for (int c = 0; c < total_channels; ++c) {
            for (int s = 0; s < spatial_size; ++s) {
                int out_idx = b * total_channels * spatial_size + c * spatial_size + s;
                int src_idx = b * (c < channels_a ? channels_a : channels_b) * spatial_size +
                             (c % (c < channels_a ? channels_a : channels_b)) * spatial_size + s;
                output[out_idx] = (c < channels_a) ? tensor_a[src_idx] : tensor_b[src_idx];
            }
        }
    }
}

// DFL解码 CPU参考实现
inline void run_dfl_decode(const std::vector<float>& feature_map, std::vector<float>& decoded,
                            int batch_size, int height, int width, int channels,
                            int reg_max, int stride) {
    int spatial_size = height * width;
    int num_boxes = batch_size * spatial_size;
    decoded.resize(num_boxes * 4);
    for (int b = 0; b < batch_size; ++b) {
        for (int h = 0; h < height; ++h) {
            for (int w = 0; w < width; ++w) {
                int spatial_idx = b * spatial_size + h * width + w;
                for (int box_dim = 0; box_dim < 4; ++box_dim) {
                    float max_val = -1e30f;
                    for (int i = 0; i < reg_max; ++i) {
                        int fm_idx = b * channels * spatial_size +
                                    (box_dim * reg_max + i) * spatial_size +
                                    h * width + w;
                        max_val = std::max(max_val, feature_map[fm_idx]);
                    }
                    float sum_exp = 0.0f;
                    float weighted_sum = 0.0f;
                    for (int i = 0; i < reg_max; ++i) {
                        int fm_idx = b * channels * spatial_size +
                                    (box_dim * reg_max + i) * spatial_size +
                                    h * width + w;
                        float exp_val = std::exp(feature_map[fm_idx] - max_val);
                        sum_exp += exp_val;
                        weighted_sum += exp_val * static_cast<float>(i);
                    }
                    float value = weighted_sum / sum_exp;
                    if (box_dim >= 2) {
                        value = std::exp(value) * stride;
                    } else {
                        value = (value + (box_dim == 0 ? w : h)) * stride;
                    }
                    decoded[spatial_idx * 4 + box_dim] = value;
                }
            }
        }
    }
}

// Sigmoid CPU参考实现
inline void run_sigmoid(const std::vector<float>& input, std::vector<float>& output) {
    output.resize(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        output[i] = 1.0f / (1.0f + std::exp(-input[i]));
    }
}

// SiLU CPU参考实现
inline void run_silu(const std::vector<float>& input, std::vector<float>& output) {
    output.resize(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        float x = input[i];
        output[i] = x / (1.0f + std::exp(-x));
    }
}

// 逐元素加法 CPU参考实现
inline void run_elementwise_add(const std::vector<float>& a, const std::vector<float>& b,
                                 std::vector<float>& output) {
    output.resize(a.size());
    for (size_t i = 0; i < a.size(); ++i) {
        output[i] = a[i] + b[i];
    }
}

// Conv2d反向传播 CPU参考实现
inline void run_conv2d_backward(
    const std::vector<float>& input,
    const std::vector<float>& weights,
    const std::vector<float>& grad_output,
    std::vector<float>& grad_input,
    std::vector<float>& grad_weights,
    std::vector<float>& grad_bias,
    int batch, int in_channels, int out_channels,
    int height, int width, int kernel_size, int stride, int padding,
    int out_height, int out_width)
{
    grad_input.assign(input.size(), 0.0f);
    grad_weights.assign(weights.size(), 0.0f);
    grad_bias.assign(out_channels, 0.0f);
    for (int b = 0; b < batch; b++) {
        for (int oc = 0; oc < out_channels; oc++) {
            for (int oy = 0; oy < out_height; oy++) {
                for (int ox = 0; ox < out_width; ox++) {
                    int go_idx = ((b * out_channels + oc) * out_height + oy) * out_width + ox;
                    float g = grad_output[go_idx];
                    grad_bias[oc] += g;
                    for (int ic = 0; ic < in_channels; ic++) {
                        for (int ky = 0; ky < kernel_size; ky++) {
                            for (int kx = 0; kx < kernel_size; kx++) {
                                int in_y = oy * stride + ky - padding;
                                int in_x = ox * stride + kx - padding;
                                if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                                    int in_idx = ((b * in_channels + ic) * height + in_y) * width + in_x;
                                    int w_idx = ((oc * in_channels + ic) * kernel_size + ky) * kernel_size + kx;
                                    grad_input[in_idx] += g * weights[w_idx];
                                    grad_weights[w_idx] += input[in_idx] * g;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

// MaxPool反向传播 CPU参考实现
inline void run_maxpool_backward(
    const std::vector<float>& input,
    const std::vector<float>& grad_output,
    std::vector<float>& grad_input,
    int channels, int height, int width,
    int pool_size, int stride, int out_height, int out_width)
{
    grad_input.assign(input.size(), 0.0f);
    for (int c = 0; c < channels; c++) {
        for (int oy = 0; oy < out_height; oy++) {
            for (int ox = 0; ox < out_width; ox++) {
                float max_val = -1e38f;
                int max_idx = -1;
                for (int py = 0; py < pool_size; py++) {
                    for (int px = 0; px < pool_size; px++) {
                        int in_y = oy * stride + py;
                        int in_x = ox * stride + px;
                        if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                            int in_idx = (c * height + in_y) * width + in_x;
                            if (input[in_idx] > max_val) {
                                max_val = input[in_idx];
                                max_idx = in_idx;
                            }
                        }
                    }
                }
                if (max_idx >= 0) {
                    grad_input[max_idx] += grad_output[(c * out_height + oy) * out_width + ox];
                }
            }
        }
    }
}

// AvgPool反向传播 CPU参考实现
inline void run_avgpool_backward(
    const std::vector<float>& grad_output,
    std::vector<float>& grad_input,
    int channels, int height, int width,
    int pool_size, int stride, int out_height, int out_width)
{
    grad_input.assign(channels * height * width, 0.0f);
    for (int c = 0; c < channels; c++) {
        for (int oy = 0; oy < out_height; oy++) {
            for (int ox = 0; ox < out_width; ox++) {
                float g = grad_output[(c * out_height + oy) * out_width + ox];
                for (int py = 0; py < pool_size; py++) {
                    for (int px = 0; px < pool_size; px++) {
                        int in_y = oy * stride + py;
                        int in_x = ox * stride + px;
                        if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                            grad_input[(c * height + in_y) * width + in_x] += g / (pool_size * pool_size);
                        }
                    }
                }
            }
        }
    }
}

// BatchNorm反向传播 CPU参考实现
inline void run_batchnorm_backward(
    const std::vector<float>& input,
    const std::vector<float>& grad_output,
    const std::vector<float>& gamma,
    const std::vector<float>& mean,
    const std::vector<float>& variance,
    std::vector<float>& grad_input,
    std::vector<float>& grad_gamma,
    std::vector<float>& grad_beta,
    int num_features, int element_count)
{
    grad_input.resize(element_count);
    grad_gamma.resize(num_features);
    grad_beta.resize(num_features);
    float epsilon = 1e-5f;
    int elements_per_channel = element_count / num_features;
    for (int c = 0; c < num_features; c++) {
        float m = mean[c];
        float v = variance[c];
        float inv_std = 1.0f / std::sqrt(v + epsilon);
        // dgamma, dbeta
        float dg = 0.0f, db = 0.0f;
        for (int i = 0; i < elements_per_channel; i++) {
            int idx = c * elements_per_channel + i;
            float xhat = (input[idx] - m) * inv_std;
            dg += grad_output[idx] * xhat;
            db += grad_output[idx];
        }
        grad_gamma[c] = dg;
        grad_beta[c] = db;
        // grad_input: dx = (1/N) * gamma * inv_std * (N*dx_hat - sum(dx_hat) - xhat * sum(dx_hat * xhat))
        float sum_dh = 0.0f, sum_dh_xh = 0.0f;
        for (int i = 0; i < elements_per_channel; i++) {
            int idx = c * elements_per_channel + i;
            float xhat = (input[idx] - m) * inv_std;
            float dh = grad_output[idx] * gamma[c];
            sum_dh += dh;
            sum_dh_xh += dh * xhat;
        }
        for (int i = 0; i < elements_per_channel; i++) {
            int idx = c * elements_per_channel + i;
            float xhat = (input[idx] - m) * inv_std;
            float dh = grad_output[idx] * gamma[c];
            grad_input[idx] = (dh - sum_dh / elements_per_channel - xhat * sum_dh_xh / elements_per_channel) * inv_std;
        }
    }
}

// Activation反向传播 CPU参考实现
inline void run_activation_backward(
    const std::vector<float>& input,
    const std::vector<float>& grad_output,
    std::vector<float>& grad_input,
    int element_count, int act_type, float alpha = 0.01f)
{
    grad_input.resize(element_count);
    for (int i = 0; i < element_count; i++) {
        float x = input[i];
        float g = grad_output[i];
        float grad = g;
        if (act_type == 0) grad = (x > 0) ? g : 0;           // ReLU
        else if (act_type == 3) grad = (x > 0) ? g : alpha * g; // LeakyReLU
        else if (act_type == 6) { float s = 1.0f/(1.0f+std::exp(-x)); grad = s*(1-s)*g; } // Sigmoid
        else if (act_type == 2) { float t = std::tanh(x); grad = (1-t*t)*g; } // Tanh
        grad_input[i] = grad;
    }
}

} // namespace cpu_ref

// GPU dispatch辅助类
// 封装RHI调度器的使用，提供便捷的GPU计算接口
class gpu_dispatcher {
public:
    gpu_dispatcher() = default;
    ~gpu_dispatcher() = default;

    // 初始化dispatcher
    result<void> initialize(gpu_backend& backend) {
        backend_ = &backend;
        backend_type_ = backend.get_backend_type();

        if (backend_type_ == gpu_backend_type::none) {
            print(MES::_war, "<GPU_Dispatcher> GPU后端为none，使用CPU回退");
            return result<void>::success();
        }

        // 获取设备的shared_ptr
        device_ = backend.get_device_shared();
        if (!device_) {
            print(MES::_war, "<GPU_Dispatcher> 无法获取设备共享指针，使用CPU回退");
            return result<void>::success();
        }

        // 初始化compute_shader_dispatcher
        dispatcher_ = std::make_unique<rhi::compute_shader_dispatcher>();
        if (!dispatcher_->initialize(device_)) {
            print(MES::_war, "<GPU_Dispatcher> compute_shader_dispatcher初始化失败，使用CPU回退");
            dispatcher_.reset();
            return result<void>::success();
        }

        print(MES::_inf, "<GPU_Dispatcher> GPU dispatcher初始化成功");
        return result<void>::success();
    }

    // ========== 池化操作 ==========

    // MaxPool2d Same Padding
    result<void> dispatch_max_pool2d_same(
        const std::vector<float>& input,
        std::vector<float>& output,
        int batch_size,
        int channels,
        int height,
        int width,
        int pool_size
    ) {
        if (!is_ready()) {
            return result<void>::failure(
                network_error::gpu_unavailable, "GPU dispatcher未就绪");
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 创建输入缓冲区
        size_t input_size = input.size();
        gpu_buffer input_buf = backend_->create_buffer(input_size);
        input_buf.host_data = input;
        if (auto r = backend_->upload_to_gpu(input_buf); !r.ok()) {
            print(MES::_err, "<GPU_Dispatcher> 上传输入数据失败");
            return r;
        }

        // 创建输出缓冲区
        size_t output_size = batch_size * channels * height * width;
        gpu_buffer output_buf = backend_->create_buffer(output_size);

        // 获取着色器代码
        const char* shader_code = gpu::get_shader(
            gpu::shader_type::MAX_POOL2D_SAME,
            backend_type_
        );

        // 配置计算着色器
        rhi::compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 16;
        config.local_size_y = 16;
        config.name = "max_pool2d_same";
        config.push_constants = {
            static_cast<uint32_t>(batch_size),
            static_cast<uint32_t>(channels),
            static_cast<uint32_t>(height),
            static_cast<uint32_t>(width),
            static_cast<uint32_t>(pool_size)
        };

        // 创建描述符绑定
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},  // input
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}   // output
        };

        // 执行计算着色器
        auto exec_result = execute_compute_shader(
            config,
            bindings,
            {&input_buf, &output_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(output_size),
                config.local_size_x
            )
        );

        if (exec_result.ok()) {
            // 下载结果
            if (auto r = backend_->download_from_gpu(output_buf); !r.ok()) {
                return r;
            }
            output = output_buf.host_data;

            // GPU/CPU对拍调试
            if (is_gpu_cpu_debug_enabled()) {
                std::vector<float> cpu_output;
                cpu_ref::run_max_pool(input, cpu_output, batch_size, channels, height, width, pool_size);
                log_gpu_cpu_diff("MaxPool", output, cpu_output);
            }
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed_ms = std::chrono::duration<float, std::milli>(end - start).count();

        if (exec_result.ok()) {
            print(MES::_inf, "<GPU_Dispatcher> MaxPool2d Same执行成功，耗时: " +
                  std::to_string(elapsed_ms) + " ms");
        }

        return exec_result;
    }

    // ========== 拼接操作 ==========

    // Concat 2个张量
    result<void> dispatch_concat_2(
        const std::vector<float>& tensor_a,
        const std::vector<float>& tensor_b,
        std::vector<float>& output,
        int batch_size,
        int channels_a,
        int channels_b,
        int height,
        int width
    ) {
        if (!is_ready()) {
            return result<void>::failure(
                network_error::gpu_unavailable, "GPU dispatcher未就绪");
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 创建输入缓冲区
        gpu_buffer buf_a = backend_->create_buffer(tensor_a.size());
        buf_a.host_data = tensor_a;
        if (auto r = backend_->upload_to_gpu(buf_a); !r.ok()) {
            return r;
        }

        gpu_buffer buf_b = backend_->create_buffer(tensor_b.size());
        buf_b.host_data = tensor_b;
        if (auto r = backend_->upload_to_gpu(buf_b); !r.ok()) {
            return r;
        }

        // 创建输出缓冲区
        size_t output_size = batch_size * (channels_a + channels_b) * height * width;
        gpu_buffer output_buf = backend_->create_buffer(output_size);

        // 获取着色器代码
        const char* shader_code = gpu::get_shader(
            gpu::shader_type::CONCAT_2,
            backend_type_
        );

        // 配置计算着色器
        rhi::compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 256;
        config.name = "concat_2";
        config.push_constants = {
            static_cast<uint32_t>(batch_size),
            static_cast<uint32_t>(channels_a),
            static_cast<uint32_t>(channels_b),
            static_cast<uint32_t>(height),
            static_cast<uint32_t>(width)
        };

        // 创建描述符绑定
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},  // tensor_a
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},  // tensor_b
            {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}   // output
        };

        // 执行计算着色器
        auto exec_result = execute_compute_shader(
            config,
            bindings,
            {&buf_a, &buf_b, &output_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(output_size),
                config.local_size_x
            )
        );

        if (exec_result.ok()) {
            if (auto r = backend_->download_from_gpu(output_buf); !r.ok()) {
                return r;
            }
            output = output_buf.host_data;

            // GPU/CPU对拍调试
            if (is_gpu_cpu_debug_enabled()) {
                std::vector<float> cpu_output;
                cpu_ref::run_concat_2(tensor_a, tensor_b, cpu_output, batch_size, channels_a, channels_b, height, width);
                log_gpu_cpu_diff("Concat2", output, cpu_output);
            }
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed_ms = std::chrono::duration<float, std::milli>(end - start).count();

        if (exec_result.ok()) {
            print(MES::_inf, "<GPU_Dispatcher> Concat2执行成功，耗时: " +
                  std::to_string(elapsed_ms) + " ms");
        }

        return exec_result;
    }

    // ========== DFL解码 ==========

    // DFL解码
    result<void> dispatch_dfl_decode(
        const std::vector<float>& feature_map,
        std::vector<float>& decoded,
        int batch_size,
        int height,
        int width,
        int channels,
        int reg_max,
        int stride
    ) {
        if (!is_ready()) {
            return result<void>::failure(
                network_error::gpu_unavailable, "GPU dispatcher未就绪");
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 创建输入缓冲区
        gpu_buffer input_buf = backend_->create_buffer(feature_map.size());
        input_buf.host_data = feature_map;
        if (auto r = backend_->upload_to_gpu(input_buf); !r.ok()) {
            return r;
        }

        // 创建输出缓冲区
        size_t output_size = batch_size * height * width * 4;  // 4个边界框参数
        gpu_buffer output_buf = backend_->create_buffer(output_size);

        // 获取着色器代码
        const char* shader_code = gpu::get_shader(
            gpu::shader_type::DFL_COMPLETE_DECODE,
            backend_type_
        );

        // 配置计算着色器
        rhi::compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 256;
        config.name = "dfl_decode";
        config.push_constants = {
            static_cast<uint32_t>(batch_size),
            static_cast<uint32_t>(height),
            static_cast<uint32_t>(width),
            static_cast<uint32_t>(channels),
            static_cast<uint32_t>(reg_max),
            static_cast<uint32_t>(stride)
        };

        // 创建描述符绑定
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},  // input
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}   // output
        };

        // 执行计算着色器
        auto exec_result = execute_compute_shader(
            config,
            bindings,
            {&input_buf, &output_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(output_size),
                config.local_size_x
            )
        );

        if (exec_result.ok()) {
            if (auto r = backend_->download_from_gpu(output_buf); !r.ok()) {
                return r;
            }
            decoded = output_buf.host_data;

            // GPU/CPU对拍调试
            if (is_gpu_cpu_debug_enabled()) {
                std::vector<float> cpu_decoded;
                cpu_ref::run_dfl_decode(feature_map, cpu_decoded, batch_size, height, width, channels, reg_max, stride);
                log_gpu_cpu_diff("DFL_Decode", decoded, cpu_decoded);
            }
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed_ms = std::chrono::duration<float, std::milli>(end - start).count();

        if (exec_result.ok()) {
            print(MES::_inf, "<GPU_Dispatcher> DFL解码执行成功，耗时: " +
                  std::to_string(elapsed_ms) + " ms");
        }

        return exec_result;
    }

    // ========== 激活函数 ==========

    // Sigmoid激活函数
    result<void> dispatch_sigmoid(
        const std::vector<float>& input,
        std::vector<float>& output
    ) {
        if (!is_ready()) {
            return result<void>::failure(
                network_error::gpu_unavailable, "GPU dispatcher未就绪");
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 创建输入缓冲区
        gpu_buffer input_buf = backend_->create_buffer(input.size());
        input_buf.host_data = input;
        if (auto r = backend_->upload_to_gpu(input_buf); !r.ok()) {
            return r;
        }

        // 创建输出缓冲区
        gpu_buffer output_buf = backend_->create_buffer(input.size());

        // 获取着色器代码
        const char* shader_code = gpu::get_shader(
            gpu::shader_type::SIGMOID,
            backend_type_
        );

        // 配置计算着色器
        rhi::compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 256;
        config.name = "sigmoid";
        config.push_constants = {static_cast<uint32_t>(input.size())};

        // 创建描述符绑定
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},  // input
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}   // output
        };

        // 执行计算着色器
        auto exec_result = execute_compute_shader(
            config,
            bindings,
            {&input_buf, &output_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(input.size()),
                config.local_size_x
            )
        );

        if (exec_result.ok()) {
            if (auto r = backend_->download_from_gpu(output_buf); !r.ok()) {
                return r;
            }
            output = output_buf.host_data;

            // GPU/CPU对拍调试
            if (is_gpu_cpu_debug_enabled()) {
                std::vector<float> cpu_output;
                cpu_ref::run_sigmoid(input, cpu_output);
                log_gpu_cpu_diff("Sigmoid", output, cpu_output);
            }
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed_ms = std::chrono::duration<float, std::milli>(end - start).count();

        if (exec_result.ok()) {
            print(MES::_inf, "<GPU_Dispatcher> Sigmoid执行成功，耗时: " +
                  std::to_string(elapsed_ms) + " ms");
        }

        return exec_result;
    }

    // SiLU激活函数
    result<void> dispatch_silu(
        const std::vector<float>& input,
        std::vector<float>& output
    ) {
        if (!is_ready()) {
            return result<void>::failure(
                network_error::gpu_unavailable, "GPU dispatcher未就绪");
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 创建输入缓冲区
        gpu_buffer input_buf = backend_->create_buffer(input.size());
        input_buf.host_data = input;
        if (auto r = backend_->upload_to_gpu(input_buf); !r.ok()) {
            return r;
        }

        // 创建输出缓冲区
        gpu_buffer output_buf = backend_->create_buffer(input.size());

        // 获取着色器代码
        const char* shader_code = gpu::get_shader(
            gpu::shader_type::SILU,
            backend_type_
        );

        // 配置计算着色器
        rhi::compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 256;
        config.name = "silu";
        config.push_constants = {static_cast<uint32_t>(input.size())};

        // 创建描述符绑定
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},  // input
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}   // output
        };

        // 执行计算着色器
        auto exec_result = execute_compute_shader(
            config,
            bindings,
            {&input_buf, &output_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(input.size()),
                config.local_size_x
            )
        );

        if (exec_result.ok()) {
            if (auto r = backend_->download_from_gpu(output_buf); !r.ok()) {
                return r;
            }
            output = output_buf.host_data;

            // GPU/CPU对拍调试
            if (is_gpu_cpu_debug_enabled()) {
                std::vector<float> cpu_output;
                cpu_ref::run_silu(input, cpu_output);
                log_gpu_cpu_diff("SiLU", output, cpu_output);
            }
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed_ms = std::chrono::duration<float, std::milli>(end - start).count();

        if (exec_result.ok()) {
            print(MES::_inf, "<GPU_Dispatcher> SiLU执行成功，耗时: " +
                  std::to_string(elapsed_ms) + " ms");
        }

        return exec_result;
    }

    // ========== 逐元素运算 ==========

    // 逐元素加法
    result<void> dispatch_elementwise_add(
        const std::vector<float>& a,
        const std::vector<float>& b,
        std::vector<float>& output
    ) {
        if (!is_ready()) {
            return result<void>::failure(
                network_error::gpu_unavailable, "GPU dispatcher未就绪");
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 创建输入缓冲区
        gpu_buffer buf_a = backend_->create_buffer(a.size());
        buf_a.host_data = a;
        if (auto r = backend_->upload_to_gpu(buf_a); !r.ok()) {
            return r;
        }

        gpu_buffer buf_b = backend_->create_buffer(b.size());
        buf_b.host_data = b;
        if (auto r = backend_->upload_to_gpu(buf_b); !r.ok()) {
            return r;
        }

        // 创建输出缓冲区
        gpu_buffer output_buf = backend_->create_buffer(a.size());

        // 获取着色器代码
        const char* shader_code = gpu::get_shader(
            gpu::shader_type::ELEMENTWISE_ADD,
            backend_type_
        );

        // 配置计算着色器
        rhi::compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 256;
        config.name = "elementwise_add";
        config.push_constants = {static_cast<uint32_t>(a.size())};

        // 创建描述符绑定
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},  // a
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},  // b
            {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}   // output
        };

        // 执行计算着色器
        auto exec_result = execute_compute_shader(
            config,
            bindings,
            {&buf_a, &buf_b, &output_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(a.size()),
                config.local_size_x
            )
        );

        if (exec_result.ok()) {
            if (auto r = backend_->download_from_gpu(output_buf); !r.ok()) {
                return r;
            }
            output = output_buf.host_data;

            // GPU/CPU对拍调试
            if (is_gpu_cpu_debug_enabled()) {
                std::vector<float> cpu_output;
                cpu_ref::run_elementwise_add(a, b, cpu_output);
                log_gpu_cpu_diff("ElementwiseAdd", output, cpu_output);
            }
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed_ms = std::chrono::duration<float, std::milli>(end - start).count();

        if (exec_result.ok()) {
            print(MES::_inf, "<GPU_Dispatcher> ElementwiseAdd执行成功，耗时: " +
                  std::to_string(elapsed_ms) + " ms");
        }

        return exec_result;
    }

    // ========== 反向传播操作 ==========

    // Conv2d 反向传播
    result<void> dispatch_conv2d_backward(
        const std::vector<float>& input,
        const std::vector<float>& weights,
        const std::vector<float>& grad_output,
        std::vector<float>& grad_input,
        std::vector<float>& grad_weights,
        std::vector<float>& grad_bias,
        int batch, int in_channels, int out_channels,
        int height, int width, int kernel_size, int stride, int padding,
        int out_height, int out_width
    ) {
        if (!is_ready()) {
            return result<void>::failure(
                network_error::gpu_unavailable, "GPU dispatcher未就绪");
        }

        // 上传输入数据
        gpu_buffer input_buf = backend_->create_buffer(input.size());
        input_buf.host_data = input;
        if (auto r = backend_->upload_to_gpu(input_buf); !r.ok()) return r;

        gpu_buffer weights_buf = backend_->create_buffer(weights.size());
        weights_buf.host_data = weights;
        if (auto r = backend_->upload_to_gpu(weights_buf); !r.ok()) return r;

        gpu_buffer grad_out_buf = backend_->create_buffer(grad_output.size());
        grad_out_buf.host_data = grad_output;
        if (auto r = backend_->upload_to_gpu(grad_out_buf); !r.ok()) return r;

        // 创建输出缓冲区
        gpu_buffer grad_in_buf = backend_->create_buffer(grad_input.size());
        gpu_buffer grad_w_buf = backend_->create_buffer(grad_weights.size());
        gpu_buffer grad_b_buf = backend_->create_buffer(grad_bias.size());

        std::string shader_code = AI::network::gpu::shaders::get_conv2d_backward_shader(backend_type_);

        // grad_input (mode=0)
        {
            rhi::compute_shader_config config;
            config.shader_source = shader_code;
            config.entry_point = "main";
            config.local_size_x = 16;
            config.local_size_y = 16;
            config.name = "conv2d_backward_input";
            config.push_constants = {
                static_cast<uint32_t>(batch), static_cast<uint32_t>(in_channels),
                static_cast<uint32_t>(out_channels), static_cast<uint32_t>(height),
                static_cast<uint32_t>(width), static_cast<uint32_t>(kernel_size),
                static_cast<uint32_t>(stride), static_cast<uint32_t>(padding),
                static_cast<uint32_t>(out_height), static_cast<uint32_t>(out_width),
                0u
            };

            std::vector<rhi::descriptor_binding> bindings = {
                {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {4, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {5, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
            };

            auto ok = execute_compute_shader(config, bindings,
                {&input_buf, &weights_buf, &grad_out_buf, &grad_in_buf, &grad_w_buf, &grad_b_buf},
                rhi::compute_dispatch_dims::from_global(
                    static_cast<uint32_t>(width), config.local_size_x,
                    static_cast<uint32_t>(height), config.local_size_y,
                    static_cast<uint32_t>(in_channels), 1));

            if (ok.ok()) {
                if (auto r = backend_->download_from_gpu(grad_in_buf); !r.ok()) return r;
                grad_input = grad_in_buf.host_data;
            } else {
                return ok;
            }
        }

        // grad_weights (mode=1)
        {
            rhi::compute_shader_config config;
            config.shader_source = shader_code;
            config.entry_point = "main";
            config.local_size_x = 16;
            config.local_size_y = 16;
            config.name = "conv2d_backward_weights";
            config.push_constants = {
                static_cast<uint32_t>(batch), static_cast<uint32_t>(in_channels),
                static_cast<uint32_t>(out_channels), static_cast<uint32_t>(height),
                static_cast<uint32_t>(width), static_cast<uint32_t>(kernel_size),
                static_cast<uint32_t>(stride), static_cast<uint32_t>(padding),
                static_cast<uint32_t>(out_height), static_cast<uint32_t>(out_width),
                1u
            };

            std::vector<rhi::descriptor_binding> bindings = {
                {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {4, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {5, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
            };

            auto ok = execute_compute_shader(config, bindings,
                {&input_buf, &weights_buf, &grad_out_buf, &grad_in_buf, &grad_w_buf, &grad_b_buf},
                rhi::compute_dispatch_dims::from_global(
                    static_cast<uint32_t>(kernel_size), config.local_size_x,
                    static_cast<uint32_t>(kernel_size), config.local_size_y,
                    static_cast<uint32_t>(out_channels), 1));

            if (ok.ok()) {
                if (auto r = backend_->download_from_gpu(grad_w_buf); !r.ok()) return r;
                grad_weights = grad_w_buf.host_data;
            } else {
                return ok;
            }
        }

        // grad_bias (mode=2)
        {
            rhi::compute_shader_config config;
            config.shader_source = shader_code;
            config.entry_point = "main";
            config.local_size_x = 256;
            config.name = "conv2d_backward_bias";
            config.push_constants = {
                static_cast<uint32_t>(batch), static_cast<uint32_t>(in_channels),
                static_cast<uint32_t>(out_channels), static_cast<uint32_t>(height),
                static_cast<uint32_t>(width), static_cast<uint32_t>(kernel_size),
                static_cast<uint32_t>(stride), static_cast<uint32_t>(padding),
                static_cast<uint32_t>(out_height), static_cast<uint32_t>(out_width),
                2u
            };

            std::vector<rhi::descriptor_binding> bindings = {
                {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {4, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {5, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
            };

            auto ok = execute_compute_shader(config, bindings,
                {&input_buf, &weights_buf, &grad_out_buf, &grad_in_buf, &grad_w_buf, &grad_b_buf},
                rhi::compute_dispatch_dims::from_global(
                    static_cast<uint32_t>(out_channels),
                    config.local_size_x));

            if (ok.ok()) {
                if (auto r = backend_->download_from_gpu(grad_b_buf); !r.ok()) return r;
                grad_bias = grad_b_buf.host_data;
            } else {
                return ok;
            }
        }

        // GPU/CPU对拍调试
        if (is_gpu_cpu_debug_enabled()) {
            std::vector<float> cpu_grad_input, cpu_grad_weights, cpu_grad_bias;
            cpu_ref::run_conv2d_backward(input, weights, grad_output,
                cpu_grad_input, cpu_grad_weights, cpu_grad_bias,
                batch, in_channels, out_channels, height, width,
                kernel_size, stride, padding, out_height, out_width);
            log_gpu_cpu_diff("Conv2d_Backward_grad_input", grad_input, cpu_grad_input);
            log_gpu_cpu_diff("Conv2d_Backward_grad_weights", grad_weights, cpu_grad_weights);
            log_gpu_cpu_diff("Conv2d_Backward_grad_bias", grad_bias, cpu_grad_bias);
        }

        return result<void>::success();
    }

    // MaxPool2d 反向传播
    result<void> dispatch_maxpool_backward(
        const std::vector<float>& input,
        const std::vector<float>& grad_output,
        std::vector<float>& grad_input,
        int channels, int height, int width,
        int pool_size, int stride, int out_height, int out_width
    ) {
        if (!is_ready()) {
            return result<void>::failure(
                network_error::gpu_unavailable, "GPU dispatcher未就绪");
        }

        gpu_buffer input_buf = backend_->create_buffer(input.size());
        input_buf.host_data = input;
        if (auto r = backend_->upload_to_gpu(input_buf); !r.ok()) return r;

        gpu_buffer grad_out_buf = backend_->create_buffer(grad_output.size());
        grad_out_buf.host_data = grad_output;
        if (auto r = backend_->upload_to_gpu(grad_out_buf); !r.ok()) return r;

        gpu_buffer grad_in_buf = backend_->create_buffer(grad_input.size());
        std::fill(grad_in_buf.host_data.begin(), grad_in_buf.host_data.end(), 0.0f);
        if (auto r = backend_->upload_to_gpu(grad_in_buf); !r.ok()) return r;

        std::string shader_code = AI::network::gpu::shaders::get_pool_backward_shader(true, backend_type_);

        rhi::compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 16;
        config.local_size_y = 16;
        config.name = "maxpool_backward";
        config.push_constants = {
            static_cast<uint32_t>(channels), static_cast<uint32_t>(height),
            static_cast<uint32_t>(width), static_cast<uint32_t>(pool_size),
            static_cast<uint32_t>(stride), static_cast<uint32_t>(out_height),
            static_cast<uint32_t>(out_width),
            static_cast<uint32_t>(grad_input.size())  // grad_in_size: 越界保护
        };

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };

        auto ok = execute_compute_shader(config, bindings,
            {&input_buf, &grad_out_buf, &grad_in_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(out_width), config.local_size_x,
                static_cast<uint32_t>(out_height), config.local_size_y,
                static_cast<uint32_t>(channels), 1));

        if (ok.ok()) {
            if (auto r = backend_->download_from_gpu(grad_in_buf); !r.ok()) return r;
            grad_input = grad_in_buf.host_data;

            // GPU/CPU对拍调试
            if (is_gpu_cpu_debug_enabled()) {
                std::vector<float> cpu_grad_input;
                cpu_ref::run_maxpool_backward(input, grad_output, cpu_grad_input,
                    channels, height, width, pool_size, stride, out_height, out_width);
                log_gpu_cpu_diff("MaxPool_Backward", grad_input, cpu_grad_input);
            }
        }
        return ok;
    }

    // AvgPool2d 反向传播
    result<void> dispatch_avgpool_backward(
        const std::vector<float>& grad_output,
        std::vector<float>& grad_input,
        int channels, int height, int width,
        int pool_size, int stride, int out_height, int out_width
    ) {
        if (!is_ready()) {
            return result<void>::failure(
                network_error::gpu_unavailable, "GPU dispatcher未就绪");
        }

        gpu_buffer grad_out_buf = backend_->create_buffer(grad_output.size());
        grad_out_buf.host_data = grad_output;
        if (auto r = backend_->upload_to_gpu(grad_out_buf); !r.ok()) return r;

        gpu_buffer grad_in_buf = backend_->create_buffer(grad_input.size());
        std::fill(grad_in_buf.host_data.begin(), grad_in_buf.host_data.end(), 0.0f);
        if (auto r = backend_->upload_to_gpu(grad_in_buf); !r.ok()) return r;

        std::string shader_code = AI::network::gpu::shaders::get_pool_backward_shader(false, backend_type_);

        rhi::compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 16;
        config.local_size_y = 16;
        config.name = "avgpool_backward";
        config.push_constants = {
            static_cast<uint32_t>(channels), static_cast<uint32_t>(height),
            static_cast<uint32_t>(width), static_cast<uint32_t>(pool_size),
            static_cast<uint32_t>(stride), static_cast<uint32_t>(out_height),
            static_cast<uint32_t>(out_width),
            static_cast<uint32_t>(grad_input.size())  // grad_in_size: 越界保护
        };

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };

        auto ok = execute_compute_shader(config, bindings,
            {&grad_out_buf, &grad_in_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(out_width), config.local_size_x,
                static_cast<uint32_t>(out_height), config.local_size_y,
                static_cast<uint32_t>(channels), 1));

        if (ok.ok()) {
            if (auto r = backend_->download_from_gpu(grad_in_buf); !r.ok()) return r;
            grad_input = grad_in_buf.host_data;

            // GPU/CPU对拍调试
            if (is_gpu_cpu_debug_enabled()) {
                std::vector<float> cpu_grad_input;
                cpu_ref::run_avgpool_backward(grad_output, cpu_grad_input,
                    channels, height, width, pool_size, stride, out_height, out_width);
                log_gpu_cpu_diff("AvgPool_Backward", grad_input, cpu_grad_input);
            }
        }
        return ok;
    }

    // BatchNorm 反向传播
    result<void> dispatch_batchnorm_backward(
        const std::vector<float>& input,
        const std::vector<float>& grad_output,
        const std::vector<float>& gamma,
        const std::vector<float>& mean,
        const std::vector<float>& variance,
        std::vector<float>& grad_input,
        std::vector<float>& grad_gamma,
        std::vector<float>& grad_beta,
        int num_features, int element_count
    ) {
        if (!is_ready()) {
            return result<void>::failure(
                network_error::gpu_unavailable, "GPU dispatcher未就绪");
        }

        gpu_buffer input_buf = backend_->create_buffer(input.size());
        input_buf.host_data = input;
        if (auto r = backend_->upload_to_gpu(input_buf); !r.ok()) return r;

        gpu_buffer grad_out_buf = backend_->create_buffer(grad_output.size());
        grad_out_buf.host_data = grad_output;
        if (auto r = backend_->upload_to_gpu(grad_out_buf); !r.ok()) return r;

        gpu_buffer gamma_buf = backend_->create_buffer(gamma.size());
        gamma_buf.host_data = gamma;
        if (auto r = backend_->upload_to_gpu(gamma_buf); !r.ok()) return r;

        gpu_buffer mean_buf = backend_->create_buffer(mean.size());
        mean_buf.host_data = mean;
        if (auto r = backend_->upload_to_gpu(mean_buf); !r.ok()) return r;

        gpu_buffer var_buf = backend_->create_buffer(variance.size());
        var_buf.host_data = variance;
        if (auto r = backend_->upload_to_gpu(var_buf); !r.ok()) return r;

        gpu_buffer grad_in_buf = backend_->create_buffer(grad_input.size());
        gpu_buffer grad_gamma_buf = backend_->create_buffer(grad_gamma.size());
        gpu_buffer grad_beta_buf = backend_->create_buffer(grad_beta.size());

        std::string shader_code = AI::network::gpu::shaders::get_norm_backward_shader(true, backend_type_);

        rhi::compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 256;
        config.name = "batchnorm_backward";
        config.push_constants = {
            static_cast<uint32_t>(num_features),
            static_cast<uint32_t>(element_count),
            *reinterpret_cast<const uint32_t*>(&element_count)
        };

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {4, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {5, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {6, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {7, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };

        auto ok = execute_compute_shader(config, bindings,
            {&input_buf, &grad_out_buf, &gamma_buf, &mean_buf, &var_buf,
             &grad_in_buf, &grad_gamma_buf, &grad_beta_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(num_features),
                config.local_size_x));

        if (ok.ok()) {
            if (auto r = backend_->download_from_gpu(grad_in_buf); !r.ok()) return r;
            if (auto r = backend_->download_from_gpu(grad_gamma_buf); !r.ok()) return r;
            if (auto r = backend_->download_from_gpu(grad_beta_buf); !r.ok()) return r;
            grad_input = grad_in_buf.host_data;
            grad_gamma = grad_gamma_buf.host_data;
            grad_beta = grad_beta_buf.host_data;

            // GPU/CPU对拍调试
            if (is_gpu_cpu_debug_enabled()) {
                std::vector<float> cpu_grad_input, cpu_grad_gamma, cpu_grad_beta;
                cpu_ref::run_batchnorm_backward(input, grad_output, gamma, mean, variance,
                    cpu_grad_input, cpu_grad_gamma, cpu_grad_beta, num_features, element_count);
                log_gpu_cpu_diff("BatchNorm_Backward_grad_input", grad_input, cpu_grad_input);
                log_gpu_cpu_diff("BatchNorm_Backward_grad_gamma", grad_gamma, cpu_grad_gamma);
                log_gpu_cpu_diff("BatchNorm_Backward_grad_beta", grad_beta, cpu_grad_beta);
            }
        }
        return ok;
    }

    // Activation 反向传播
    result<void> dispatch_activation_backward(
        const std::vector<float>& input,
        const std::vector<float>& grad_output,
        std::vector<float>& grad_input,
        int element_count, int act_type, float alpha = 0.01f
    ) {
        if (!is_ready()) {
            return result<void>::failure(
                network_error::gpu_unavailable, "GPU dispatcher未就绪");
        }

        gpu_buffer input_buf = backend_->create_buffer(input.size());
        input_buf.host_data = input;
        if (auto r = backend_->upload_to_gpu(input_buf); !r.ok()) return r;

        gpu_buffer grad_out_buf = backend_->create_buffer(grad_output.size());
        grad_out_buf.host_data = grad_output;
        if (auto r = backend_->upload_to_gpu(grad_out_buf); !r.ok()) return r;

        gpu_buffer grad_in_buf = backend_->create_buffer(grad_input.size());

        std::string shader_code = AI::network::gpu::shaders::get_activation_backward_shader(backend_type_);

        rhi::compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 256;
        config.name = "activation_backward";
        config.push_constants = {
            static_cast<uint32_t>(element_count),
            static_cast<uint32_t>(act_type),
            *reinterpret_cast<const uint32_t*>(&alpha)
        };

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };

        auto ok = execute_compute_shader(config, bindings,
            {&input_buf, &grad_out_buf, &grad_in_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(element_count),
                config.local_size_x));

        if (ok.ok()) {
            if (auto r = backend_->download_from_gpu(grad_in_buf); !r.ok()) return r;
            grad_input = grad_in_buf.host_data;

            // GPU/CPU对拍调试
            if (is_gpu_cpu_debug_enabled()) {
                std::vector<float> cpu_grad_input;
                cpu_ref::run_activation_backward(input, grad_output, cpu_grad_input,
                    element_count, act_type, alpha);
                log_gpu_cpu_diff("Activation_Backward", grad_input, cpu_grad_input);
            }
        }
        return ok;
    }

    // ========== 辅助函数 ==========

    bool is_ready() const {
        return backend_ != nullptr && device_ != nullptr && dispatcher_ != nullptr;
    }

    gpu_backend_type get_backend_type() const {
        return backend_type_;
    }

private:
    // 执行计算着色器
    result<void> execute_compute_shader(
        const rhi::compute_shader_config& config,
        const std::vector<rhi::descriptor_binding>& bindings,
        const std::vector<gpu_buffer*>& buffers,
        const rhi::compute_dispatch_dims& dispatch_dims
    ) {
        // 设置计算着色器
        if (!dispatcher_->set_shader(config)) {
            print(MES::_err, "<GPU_Dispatcher> 设置着色器失败: " + config.name);
            return result<void>::failure(
                network_error::gpu_error, "设置着色器失败: " + config.name);
        }

        // 诊断：打印 push constants 和调度信息
        {
            std::string push_info;
            for (size_t i = 0; i < config.push_constants.size(); ++i) {
                push_info += std::to_string(config.push_constants[i]);
                if (i + 1 < config.push_constants.size()) push_info += ",";
            }
            print(MES::_inf, "<GPU_Dispatcher> [" + config.name +
                  "] buf=" + std::to_string(buffers.size()) +
                  " grp=" + std::to_string(dispatch_dims.group_count_x) + "x" +
                  std::to_string(dispatch_dims.group_count_y) + "x" +
                  std::to_string(dispatch_dims.group_count_z) +
                  " pc=[" + push_info + "](" +
                  std::to_string(config.push_constants.size()) + ")");
        }

        // 创建并绑定描述符集（资源绑定的关键步骤）
        if (!dispatcher_->create_and_bind_descriptor_set(bindings)) {
            print(MES::_err, "<GPU_Dispatcher> 创建描述符集失败: " + config.name);
            return result<void>::failure(
                network_error::gpu_error, "创建描述符集失败: " + config.name);
        }

        // 绑定缓冲区
        for (size_t i = 0; i < buffers.size(); ++i) {
            dispatcher_->bind_buffer(
                static_cast<uint32_t>(i),
                &buffers[i]->buffer,
                rhi::descriptor_type::storage_buffer
            );

            // 诊断：打印每个缓冲区的大小信息
            if (buffers[i] && buffers[i]->buffer) {
                print(MES::_inf, "<GPU_Dispatcher> [" + config.name +
                      "] buf[" + std::to_string(i) + "] sz=" +
                      std::to_string(buffers[i]->buffer->get_size()) +
                      " el=" + std::to_string(buffers[i]->element_count));
            }
        }

        // 调度计算着色器
        auto dispatch_result = dispatcher_->dispatch(dispatch_dims);

        if (!dispatch_result.success) {
            print(MES::_err, "<GPU_Dispatcher> 调度失败: " + dispatch_result.error_message);
            return result<void>::failure(
                network_error::gpu_error, "调度失败: " + dispatch_result.error_message);
        }

        return result<void>::success();
    }

    // GPU后端类型转字符串
    static std::string gpu_backend_type_to_string(gpu_backend_type type) {
        switch (type) {
            case gpu_backend_type::none: return "none";
            case gpu_backend_type::opengl: return "OpenGL";
            case gpu_backend_type::directx12: return "DirectX12";
            case gpu_backend_type::vulkan: return "Vulkan";
            case gpu_backend_type::metal: return "Metal";
            default: return "unknown";
        }
    }

    gpu_backend* backend_ = nullptr;
    std::shared_ptr<rhi::device> device_;
    std::unique_ptr<rhi::compute_shader_dispatcher> dispatcher_;
    gpu_backend_type backend_type_ = gpu_backend_type::none;
};

} // namespace compatible
} // namespace network
} // namespace AI
