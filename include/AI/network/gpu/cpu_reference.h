// cpu_reference.h - GPU/CPU对拍用的CPU参考实现
// 复用已验证的CPU回退路径逻辑，供GPU独享路径对拍调用
//
// 设计原则：
//   对拍不应内联重写CPU逻辑，而应调用这些已验证的函数，
//   确保GPU和CPU走完全相同的计算路径。

#pragma once

#include <vector>
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace AI {
namespace network {
namespace gpu {
namespace cpu_reference {

// MaxPool2d：支持 valid（pad=0）和 same（pad=K/2）两种模式
inline void maxpool_forward(
    const float* input, float* output,
    int batch, int channels, int in_h, int in_w,
    int pool_size, int stride, int out_h, int out_w, int pad)
{
    size_t spatial_in = static_cast<size_t>(in_h) * in_w;
    size_t spatial_out = static_cast<size_t>(out_h) * out_w;
    for (int b = 0; b < batch; ++b) {
        for (int c = 0; c < channels; ++c) {
            for (int oh = 0; oh < out_h; ++oh) {
                for (int ow = 0; ow < out_w; ++ow) {
                    float max_val = -1e30f;
                    for (int kh = 0; kh < pool_size; ++kh) {
                        for (int kw = 0; kw < pool_size; ++kw) {
                            int ih = oh * stride + kh - pad;
                            int iw = ow * stride + kw - pad;
                            ih = std::max(0, std::min(ih, in_h - 1));
                            iw = std::max(0, std::min(iw, in_w - 1));
                            size_t idx = static_cast<size_t>(b) * channels * spatial_in
                                       + c * spatial_in + ih * in_w + iw;
                            max_val = std::max(max_val, input[idx]);
                        }
                    }
                    size_t out_idx = static_cast<size_t>(b) * channels * spatial_out
                                   + c * spatial_out + oh * out_w + ow;
                    output[out_idx] = max_val;
                }
            }
        }
    }
}

// Concat 2路（通道维度拼接，支持batch）
inline void concat2_forward(
    const float* in0, int c0,
    const float* in1, int c1,
    float* output, int h, int w, int batch)
{
    int total_c = c0 + c1;
    size_t spatial = static_cast<size_t>(h) * w;
    for (int b = 0; b < batch; ++b) {
        for (int c = 0; c < total_c; ++c) {
            for (size_t s = 0; s < spatial; ++s) {
                size_t out_idx = static_cast<size_t>(b) * total_c * spatial + c * spatial + s;
                if (c < c0) {
                    size_t src_idx = static_cast<size_t>(b) * c0 * spatial + c * spatial + s;
                    output[out_idx] = in0[src_idx];
                } else {
                    size_t src_idx = static_cast<size_t>(b) * c1 * spatial + (c - c0) * spatial + s;
                    output[out_idx] = in1[src_idx];
                }
            }
        }
    }
}

// Sigmoid
inline void sigmoid_forward(const float* input, float* output, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        output[i] = 1.0f / (1.0f + std::exp(-input[i]));
    }
}

// SiLU
inline void silu_forward(const float* input, float* output, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        float x = input[i];
        output[i] = x / (1.0f + std::exp(-x));
    }
}

// 逐元素加法
inline void elementwise_add_forward(
    const float* a, const float* b, float* output, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        output[i] = a[i] + b[i];
    }
}

// Conv2d forward：output = W * im2col(input) + bias
// W: [OC, IC*K*K], input: NCHW, output: NCHW
inline void conv2d_forward(
    const float* input, const float* weight, const float* bias, float* output,
    int batch, int in_channels, int out_channels,
    int in_h, int in_w, int kernel_size, int stride, int padding,
    int out_h, int out_w)
{
    int K = kernel_size;
    int ICxKK = in_channels * K * K;
    for (int b = 0; b < batch; ++b) {
        for (int oc = 0; oc < out_channels; ++oc) {
            for (int oh = 0; oh < out_h; ++oh) {
                for (int ow = 0; ow < out_w; ++ow) {
                    float sum = (bias != nullptr) ? bias[oc] : 0.0f;
                    for (int ic = 0; ic < in_channels; ++ic) {
                        for (int ky = 0; ky < K; ++ky) {
                            for (int kx = 0; kx < K; ++kx) {
                                int ih = oh * stride + ky - padding;
                                int iw = ow * stride + kx - padding;
                                if (ih >= 0 && ih < in_h && iw >= 0 && iw < in_w) {
                                    size_t in_idx = ((size_t)b * in_channels + ic) * in_h * in_w + ih * in_w + iw;
                                    size_t w_idx = ((size_t)oc * ICxKK) + ic * K * K + ky * K + kx;
                                    sum += input[in_idx] * weight[w_idx];
                                }
                            }
                        }
                    }
                    size_t out_idx = ((size_t)b * out_channels + oc) * out_h * out_w + oh * out_w + ow;
                    output[out_idx] = sum;
                }
            }
        }
    }
}

// Conv2d 融合 forward：GEMM + BN + Activation 一体化
// 与 dispatch_conv2d_forward_fused_gpu 的 GPU shader 语义一致
inline void conv2d_bn_activation_forward(
    const float* input, const float* weight, const float* bias,
    const float* gamma, const float* beta,
    const float* running_mean, const float* running_var,
    float* output,
    int batch, int in_channels, int out_channels,
    int in_h, int in_w, int kernel_size, int stride, int padding,
    int out_h, int out_w,
    bool use_bn, int act_type, float epsilon = 1e-5f)
{
    int spatial_out = out_h * out_w;
    int out_elements = batch * out_channels * spatial_out;

    // Stage 1: GEMM（conv2d）
    std::vector<float> gemm_out(out_elements);
    conv2d_forward(input, weight, bias, gemm_out.data(),
        batch, in_channels, out_channels, in_h, in_w,
        kernel_size, stride, padding, out_h, out_w);

    // Stage 2: BN（如果启用）
    if (use_bn) {
        for (int c = 0; c < out_channels; ++c) {
            float m = running_mean[c];
            float v = running_var[c];
            float inv_std = 1.0f / std::sqrt(v + epsilon);
            float g = gamma[c];
            float b = beta[c];
            // NCHW layout: for each batch, for each spatial position
            for (int n = 0; n < batch; ++n) {
                for (int s = 0; s < spatial_out; ++s) {
                    int idx = (n * out_channels + c) * spatial_out + s;
                    float normalized = (gemm_out[idx] - m) * inv_std;
                    gemm_out[idx] = g * normalized + b;
                }
            }
        }
    }

    // Stage 3: Activation
    for (int i = 0; i < out_elements; ++i) {
        float x = gemm_out[i];
        switch (act_type) {
            case 0: output[i] = (x > 0) ? x : 0; break;                            // ReLU
            case 3: output[i] = (x > 0) ? x : 0.01f * x; break;                    // LeakyReLU
            case 5: { float s = 1.0f / (1.0f + std::exp(-x)); output[i] = x * s; } break; // SiLU(_SWISH=5)
            case 2: output[i] = std::tanh(x); break;                                 // Tanh
            default: output[i] = x; break;                                           // 无激活
        }
    }
}

// ═══════════════════════════════════════════════════════════════════════════
// Backward CPU 参考实现（与层CPU路径数学等价）
// ═══════════════════════════════════════════════════════════════════════════

// Conv2d backward：与 conv_layer.cpp:611 数学等价
// CPU层用 im2col+GEMM，这里用等价的直接嵌套循环（对拍验证用，非性能路径）
inline void conv2d_backward(
    const float* input, const float* weights, const float* grad_output,
    float* grad_input, float* grad_weights, float* grad_bias,
    int batch, int in_channels, int out_channels,
    int height, int width, int kernel_size, int stride, int padding,
    int out_height, int out_width)
{
    int K = kernel_size;
    int ICxKK = in_channels * K * K;
    int OHxOW = out_height * out_width;
    size_t in_size = static_cast<size_t>(batch) * in_channels * height * width;
    size_t w_size = static_cast<size_t>(out_channels) * ICxKK;

    std::fill(grad_input, grad_input + in_size, 0.0f);
    std::fill(grad_weights, grad_weights + w_size, 0.0f);
    std::fill(grad_bias, grad_bias + out_channels, 0.0f);

    for (int b = 0; b < batch; ++b) {
        const float* in_ptr = input + static_cast<size_t>(b) * in_channels * height * width;
        float* din_ptr = grad_input + static_cast<size_t>(b) * in_channels * height * width;
        const float* go_ptr = grad_output + static_cast<size_t>(b) * out_channels * OHxOW;

        // db: 与 conv_layer.cpp:711 一致（有BN时跳过，这里始终计算）
        for (int oc = 0; oc < out_channels; ++oc) {
            float sum = 0.0f;
            for (int s = 0; s < OHxOW; ++s)
                sum += go_ptr[oc * OHxOW + s];
            grad_bias[oc] += sum;
        }

        // dw 和 din：与 conv_layer.cpp:750-790 等价
        for (int oc = 0; oc < out_channels; ++oc) {
            for (int s = 0; s < OHxOW; ++s) {
                float g = go_ptr[oc * OHxOW + s];
                int oh = s / out_width;
                int ow = s % out_width;
                for (int ic = 0; ic < in_channels; ++ic) {
                    for (int ky = 0; ky < K; ++ky) {
                        for (int kx = 0; kx < K; ++kx) {
                            int ih = oh * stride + ky - padding;
                            int iw = ow * stride + kx - padding;
                            if (ih >= 0 && ih < height && iw >= 0 && iw < width) {
                                size_t in_idx = static_cast<size_t>(ic) * height * width + ih * width + iw;
                                size_t w_idx = static_cast<size_t>(oc) * ICxKK + ic * K * K + ky * K + kx;
                                din_ptr[in_idx] += g * weights[w_idx];
                                grad_weights[w_idx] += in_ptr[in_idx] * g;
                            }
                        }
                    }
                }
            }
        }
    }
}

// MaxPool backward：与 conv_layer.cpp:1126 一致
// 用 forward 的最大值位置传播梯度（重新计算max位置，与层用max_indices等价）
inline void maxpool_backward(
    const float* input, const float* grad_output, float* grad_input,
    int channels, int height, int width,
    int pool_size, int stride, int out_height, int out_width)
{
    size_t in_size = static_cast<size_t>(channels) * height * width;
    std::fill(grad_input, grad_input + in_size, 0.0f);
    for (int c = 0; c < channels; ++c) {
        for (int oy = 0; oy < out_height; ++oy) {
            for (int ox = 0; ox < out_width; ++ox) {
                float max_val = -1e38f;
                int max_idx = -1;
                for (int py = 0; py < pool_size; ++py) {
                    for (int px = 0; px < pool_size; ++px) {
                        int iy = oy * stride + py;
                        int ix = ox * stride + px;
                        if (iy >= 0 && iy < height && ix >= 0 && ix < width) {
                            int idx = c * height * width + iy * width + ix;
                            if (input[idx] > max_val) {
                                max_val = input[idx];
                                max_idx = idx;
                            }
                        }
                    }
                }
                if (max_idx >= 0) {
                    grad_input[max_idx] += grad_output[c * out_height * out_width + oy * out_width + ox];
                }
            }
        }
    }
}

// Activation backward：与 conv_layer.cpp:691 的 activate_der 一致
// ReLU/LeakyReLU/SiLU/Tanh
inline void activation_backward(
    const float* input, const float* grad_output, float* grad_input,
    int element_count, int act_type, float alpha = 0.01f)
{
    for (int i = 0; i < element_count; ++i) {
        float x = input[i];
        float g = grad_output[i];
        float grad = g;
        if (act_type == 0) grad = (x > 0) ? g : 0;             // ReLU
        else if (act_type == 3) grad = (x > 0) ? g : alpha * g; // LeakyReLU
        else if (act_type == 5) { float s = 1.0f/(1.0f+std::exp(-x)); grad = g*s*(1.0f+x*(1.0f-s)); } // SiLU精确导数(_SWISH=5)
        else if (act_type == 2) { float t = std::tanh(x); grad = (1-t*t)*g; } // Tanh
        grad_input[i] = grad;
    }
}

// BatchNorm backward：与 norm_layer.cpp:102 数学等价
// 训练模式：使用传入的 mean/variance（forward 计算的 batch 统计量）
// 调用方负责分配 grad_input[element_count], grad_gamma[num_features], grad_beta[num_features]
inline void batchnorm_backward(
    const float* input, const float* grad_output, const float* gamma,
    const float* mean, const float* variance,
    float* grad_input, float* grad_gamma, float* grad_beta,
    int num_features, int element_count, float epsilon = 1e-5f)
{
    int elements_per_channel = element_count / num_features;

    for (int c = 0; c < num_features; ++c) {
        float m = mean[c];
        float v = variance[c];
        float inv_std = 1.0f / std::sqrt(v + epsilon);
        // 与 norm_layer.cpp:143 一致：gamma/σ clamp 防极小 σ 放大梯度
        float gamma_over_sigma = gamma[c] * inv_std;
        gamma_over_sigma = std::max(-10.0f, std::min(10.0f, gamma_over_sigma));

        // dgamma, dbeta：与 norm_layer.cpp:121-129 一致
        float dg = 0.0f, db = 0.0f;
        for (int i = 0; i < elements_per_channel; ++i) {
            int idx = c * elements_per_channel + i;
            float xhat = (input[idx] - m) * inv_std;
            dg += grad_output[idx] * xhat;
            db += grad_output[idx];
        }
        grad_gamma[c] = dg;
        grad_beta[c] = db;

        // grad_input：与 norm_layer.cpp:134-165 一致
        // dL/dx = (γ/σ) * (dout - mean(dout) - xhat * mean(dout * xhat))
        float sum_dout = 0.0f, sum_dout_xhat = 0.0f;
        for (int i = 0; i < elements_per_channel; ++i) {
            int idx = c * elements_per_channel + i;
            float xhat = (input[idx] - m) * inv_std;
            sum_dout += grad_output[idx];
            sum_dout_xhat += grad_output[idx] * xhat;
        }
        for (int i = 0; i < elements_per_channel; ++i) {
            int idx = c * elements_per_channel + i;
            float xhat = (input[idx] - m) * inv_std;
            grad_input[idx] = gamma_over_sigma *
                (grad_output[idx] - sum_dout / elements_per_channel
                 - xhat * sum_dout_xhat / elements_per_channel);
        }
    }
}

} // namespace cpu_reference
} // namespace gpu
} // namespace network
} // namespace AI
