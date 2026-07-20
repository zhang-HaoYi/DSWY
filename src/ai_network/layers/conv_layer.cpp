// conv_layer.cpp - 卷积层实现
// 分离自 conv_layer.h（header-only → 独立编译单元）
//
// GPU后端条件编译说明：
// MYLIB_GPU_BACKEND_AVAILABLE 宏由 CMake 传递（检测 GLEW + OpenGL）
// 与 ai_network_gpu 模块的编译条件保持一致
//
// 2026-07-20: 集成高性能 im2col + GEMM 算法，替换朴素嵌套循环

#include "AI/network/layers/conv_layer.h"
#include "AI/network/core/im2col.h"
#include "AI/network/core/gemm.h"
#include <random>
#include <limits>

namespace AI {
namespace network {
namespace layers {

// ========== conv2d_layer 实现 ==========

conv2d_layer::conv2d_layer(int in_ch, int out_ch, int ksize, int strd, int pad,
                           core::activate_type act)
    : in_channels(in_ch), out_channels(out_ch), kernel_size(ksize),
      stride(strd), padding(pad), input_height(0), input_width(0),
      output_height(0), output_width(0), act_type(act), backend(gpu::compute_backend::CPU) {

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
}

void conv2d_layer::im2col(const float* input_ptr, int col_height, int col_width) {
    col_buffer.resize(col_height * col_width);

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

void conv2d_layer::forward(const std::vector<float>& batch_input, int batch_size) {
    if (input_height == 0 || input_width == 0) {
        print(MES::_err, "<AI_NET_CONV2D> 请先调用 set_input_shape 设置输入尺寸");
        return;
    }

    int input_size = batch_size * in_channels * input_height * input_width;
    if (static_cast<int>(batch_input.size()) != input_size) {
        print(MES::_err, "<AI_NET_CONV2D> 前向传播输入大小不匹配");
        return;
    }

#ifdef MYLIB_GPU_BACKEND_AVAILABLE
    if (backend == gpu::compute_backend::GPU) {
        forward_gpu(batch_input, batch_size);
    } else {
        forward_cpu(batch_input, batch_size);
    }
#else
    // 无GPU后端时总是使用CPU
    forward_cpu(batch_input, batch_size);
#endif
}

void conv2d_layer::forward_cpu(const std::vector<float>& batch_input, int batch_size) {
    // ====== 关键修复：立即预分配col_buffer，防止未分配内存导致GEMM访问错误 ======
    // 计算col_buffer需要的实际大小
    int col_rows = in_channels * kernel_size * kernel_size;
    int col_cols = output_height * output_width;
    size_t required_col_size = static_cast<size_t>(col_rows) * col_cols;

    // 立即分配（关键修复：防止col_buffer.data()指向无效内存）
    col_buffer.resize(required_col_size);

    // ====== 关键诊断：打印所有buffer的实际size ======
    std::ostringstream oss;
    oss << "========== CONV FORWARD 诊断信息 ==========\n"
        << "  输入通道: " << in_channels << "\n"
        << "  输出通道: " << out_channels << "\n"
        << "  输入尺寸: " << input_height << "x" << input_width << "\n"
        << "  输出尺寸: " << output_height << "x" << output_width << "\n"
        << "  卷积核: " << kernel_size << "x" << kernel_size << "\n"
        << "  步长: " << stride << ", 填充: " << padding << "\n"
        << "  batch_input.size(): " << batch_input.size() << "\n"
        << "  weights.size(): " << weights.size() << "\n"
        << "  bias.size(): " << bias.size() << "\n"
        << "  col_buffer.size(): " << col_buffer.size() << " [已预分配]\n"
        << "========================================";
    print(MES::_log, oss.str());

    // 深拷贝输入（确保内存独立）
    input.assign(batch_input.begin(), batch_input.end());

    // 清零输出（避免残留数据）- 使用assign确保清零
    output.assign(batch_size * out_channels * output_height * output_width, 0.0f);

    // 致命坑4修复：验证output是否被正确清零（抽样检查）
    bool output_clean = true;
    for (size_t i = 0; i < std::min(output.size(), static_cast<size_t>(10)); ++i) {
        if (output[i] != 0.0f) {
            print(MES::_err, "<AI_NET_CONV2D> output[" + std::to_string(i) + "]未清零: " + std::to_string(output[i]));
            output_clean = false;
        }
    }
    // 检查末尾位置
    if (output.size() > 10) {
        for (size_t i = output.size() - 10; i < output.size(); ++i) {
            if (output[i] != 0.0f) {
                print(MES::_err, "<AI_NET_CONV2D> output末尾[" + std::to_string(i) + "]未清零: " + std::to_string(output[i]));
                output_clean = false;
            }
        }
    }
    if (output_clean) {
        print(MES::_log, "<AI_NET_CONV2D> output数组验证：已正确清零");
    }

    // 致命坑5修复：不强制清零col_buffer，让im2col自然覆盖
    // col_buffer.clear();
    // col_buffer.shrink_to_fit();

    print(MES::_log, "<AI_NET_CONV2D> forward_cpu开始: input.size=" + std::to_string(input.size()) +
          " output.size=" + std::to_string(output.size()) + " weights.size=" + std::to_string(weights.size()));

    // ========== 特判优化：1x1卷积（Pointwise Conv） ==========
    if (kernel_size == 1 && stride == 1 && padding == 0) {
        // 1x1卷积：输入[C_in, H, W]已经是完美的[C_in, H*W]矩阵，跳过im2col
        // 直接执行GEMM: [C_out, C_in] x [C_in, H*W] = [C_out, H*W]
        print(MES::_log, "<AI_NET_CONV2D> 使用1x1卷积优化路径: " +
              std::to_string(in_channels) + "->" + std::to_string(out_channels) +
              " H=" + std::to_string(input_height) + " W=" + std::to_string(input_width) +
              " batch_size=" + std::to_string(batch_size));

        // 致命坑2修复：验证Input内存布局连续性
        print(MES::_log, "<AI_NET_CONV2D> Input前5元素: " +
              std::to_string(input.size() > 0 ? input[0] : 0.0f) + " " +
              std::to_string(input.size() > 1 ? input[1] : 0.0f) + " " +
              std::to_string(input.size() > 2 ? input[2] : 0.0f) + " " +
              std::to_string(input.size() > 3 ? input[3] : 0.0f) + " " +
              std::to_string(input.size() > 4 ? input[4] : 0.0f));

        // 检查weights大小是否匹配
        size_t expected_weights_size = static_cast<size_t>(out_channels) * in_channels * kernel_size * kernel_size;
        if (weights.size() != expected_weights_size) {
            print(MES::_err, "<AI_NET_CONV2D> 权重大小不匹配: 实际=" + std::to_string(weights.size()) +
                  ", 期望=" + std::to_string(expected_weights_size));
            return;
        }

        for (int b = 0; b < batch_size; ++b) {
            const float* input_ptr = &input[b * in_channels * input_height * input_width];
            float* output_ptr = &output[b * out_channels * output_height * output_width];

            // 验证指针范围
            size_t input_size = input.size();
            size_t output_size = output.size();
            size_t input_offset = b * in_channels * input_height * input_width;
            size_t output_offset = b * out_channels * output_height * output_width;

            // 关键检查：验证weights和bias指针有效性
            if (weights.empty()) {
                print(MES::_err, "<AI_NET_CONV2D> weights为空!");
                return;
            }
            if (weights.data() == nullptr) {
                print(MES::_err, "<AI_NET_CONV2D> weights.data()为空指针!");
                return;
            }

            // 验证input和output指针有效性
            if (input_ptr == nullptr) {
                print(MES::_err, "<AI_NET_CONV2D> input_ptr为空指针!");
                return;
            }
            if (output_ptr == nullptr) {
                print(MES::_err, "<AI_NET_CONV2D> output_ptr为空指针!");
                return;
            }

            print(MES::_log, "<AI_NET_CONV2D> batch " + std::to_string(b) +
                  ": input_offset=" + std::to_string(input_offset) +
                  " output_offset=" + std::to_string(output_offset) +
                  " input_size=" + std::to_string(input_size) +
                  " output_size=" + std::to_string(output_size) +
                  " weights_size=" + std::to_string(weights.size()) +
                  " weights_ptr=" + (weights.data() ? "valid" : "null") +
                  " input_ptr=" + (input_ptr ? "valid" : "null") +
                  " output_ptr=" + (output_ptr ? "valid" : "null"));

            if (input_offset + in_channels * input_height * input_width > input_size) {
                print(MES::_err, "<AI_NET_CONV2D> input指针越界!");
                return;
            }
            if (output_offset + out_channels * output_height * output_width > output_size) {
                print(MES::_err, "<AI_NET_CONV2D> output指针越界!");
                return;
            }

            // 直接GEMM，无需im2col
            auto gemm_result = core::gemm(
                out_channels, input_height * input_width, in_channels,
                weights.data(), in_channels,
                input_ptr, input_height * input_width,
                output_ptr, input_height * input_width,
                1.0f, 0.0f
            );

            if (!gemm_result) {
                print(MES::_err, "<AI_NET_CONV2D> 1x1卷积GEMM失败: " + gemm_result.error_msg);
                return;
            }

            // 添加偏置（检查bias不为空）
            if (!bias.empty() && bias.size() == static_cast<size_t>(out_channels)) {
                core::add_bias_to_matrix(out_channels, input_height * input_width,
                                        output_ptr, input_height * input_width, bias.data());
            }

            // 应用激活函数（添加边界检查）
            int total_elements = out_channels * input_height * input_width;
            print(MES::_log, "<AI_NET_CONV2D> 应用激活函数: total_elements=" + std::to_string(total_elements));

            for (int i = 0; i < total_elements; ++i) {
                // 检查输出指针是否有效
                if (i < 10 || i >= total_elements - 10) {
                    print(MES::_log, "<AI_NET_CONV2D> output_ptr[" + std::to_string(i) + "]=" + std::to_string(output_ptr[i]));
                }
                output_ptr[i] = core::activate(output_ptr[i], act_type);
            }

            print(MES::_log, "<AI_NET_CONV2D> 激活函数应用完成");
        }
        return;
    }

    // ========== 通用卷积路径（im2col + GEMM） ==========
    print(MES::_log, "<AI_NET_CONV2D> 使用通用卷积路径: kernel=" + std::to_string(kernel_size) +
          " stride=" + std::to_string(stride) + " padding=" + std::to_string(padding) +
          " col_buffer已预分配: " + std::to_string(col_buffer.size()) + " floats");

    for (int b = 0; b < batch_size; ++b) {
        const float* input_ptr = &input[b * in_channels * input_height * input_width];
        float* output_ptr = &output[b * out_channels * output_height * output_width];

        // 步骤1: im2col转换
        auto im2col_result = core::im2col(
            input_ptr, in_channels, input_height, input_width,
            kernel_size, kernel_size, stride, stride, padding, padding,
            col_buffer.data()
        );

        if (!im2col_result) {
            print(MES::_err, "<AI_NET_CONV2D> im2col失败: " + im2col_result.error_msg);
            return;
        }

        // 步骤2: GEMM矩阵乘法
        std::ostringstream oss2;
        oss2 << "<AI_NET_CONV2D> GEMM参数:\n"
             << "  M (out_channels): " << out_channels << "\n"
             << "  N (col_cols): " << col_cols << "\n"
             << "  K (col_rows): " << col_rows << "\n"
             << "  lda (K): " << col_rows << "\n"
             << "  ldb (N): " << col_cols << "\n"
             << "  ldc (N): " << col_cols << "\n"
             << "  weights.data() ptr: " << reinterpret_cast<uintptr_t>(weights.data()) << "\n"
             << "  weights.data() size: " << weights.size() << "\n"
             << "  bias.data() ptr: " << reinterpret_cast<uintptr_t>(bias.data()) << "\n"
             << "  bias.data() size: " << bias.size() << "\n"
             << "  col_buffer.data() ptr: " << reinterpret_cast<uintptr_t>(col_buffer.data()) << "\n"
             << "  col_buffer.data() size: " << col_buffer.size() << "\n"
             << "  output_ptr: " << reinterpret_cast<uintptr_t>(output_ptr);
        print(MES::_log, oss2.str());

        auto gemm_result = core::gemm(
            out_channels, col_cols, col_rows,
            weights.data(), col_rows,
            col_buffer.data(), col_cols,
            output_ptr, col_cols,
            1.0f, 0.0f
        );

        if (!gemm_result) {
            print(MES::_err, "<AI_NET_CONV2D> GEMM失败: " + gemm_result.error_msg);
            return;
        }

        // 步骤3: 添加偏置
        if (!bias.empty()) {
            core::add_bias_to_matrix(out_channels, col_cols, output_ptr, col_cols, bias.data());
        }

        // 步骤4: 应用激活函数
        for (int i = 0; i < out_channels * output_height * output_width; ++i) {
            output_ptr[i] = core::activate(output_ptr[i], act_type);
        }
    }
}

#ifdef MYLIB_GPU_BACKEND_AVAILABLE
void conv2d_layer::forward_gpu(const std::vector<float>& batch_input, int batch_size) {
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
        gpu_data.weights.host_data = weights;
        if (auto r = backend_ref.upload_to_gpu(gpu_data.weights); !r.ok()) {
            print(MES::_war, "<AI_NET_CONV2D> 上传权重失败，回退到CPU: " + r.error_string());
            forward_cpu(batch_input, batch_size);
            return;
        }
    }

    if (gpu_data.bias.host_data.empty()) {
        gpu_data.bias = backend_ref.create_buffer(bias.size());
        gpu_data.bias.host_data = bias;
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
void conv2d_layer::forward_gpu(const std::vector<float>& batch_input, int batch_size) {
    forward_cpu(batch_input, batch_size);
}
#endif

void conv2d_layer::backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size) {
    std::fill(dw.begin(), dw.end(), 0.0f);
    std::fill(db.begin(), db.end(), 0.0f);

    if (din) {
        din->assign(batch_size * in_channels * input_height * input_width, 0.0f);
    }

    for (int b = 0; b < batch_size; ++b) {
        const float* dout_ptr = &dout[b * out_channels * output_height * output_width];
        const float* input_ptr = &input[b * in_channels * input_height * input_width];
        float* din_ptr = din ? &(*din)[b * in_channels * input_height * input_width] : nullptr;

        for (int oc = 0; oc < out_channels; ++oc) {
            for (int oh = 0; oh < output_height; ++oh) {
                for (int ow = 0; ow < output_width; ++ow) {
                    int out_idx = oc * output_height * output_width + oh * output_width + ow;
                    float delta = dout_ptr[out_idx] * core::activate_der(output[out_idx], act_type);

                    db[oc] += delta;

                    for (int ic = 0; ic < in_channels; ++ic) {
                        for (int kh = 0; kh < kernel_size; ++kh) {
                            for (int kw = 0; kw < kernel_size; ++kw) {
                                int ih = oh * stride - padding + kh;
                                int iw = ow * stride - padding + kw;

                                if (ih >= 0 && ih < input_height && iw >= 0 && iw < input_width) {
                                    int input_idx = ic * input_height * input_width + ih * input_width + iw;
                                    int weight_idx = oc * in_channels * kernel_size * kernel_size +
                                                    ic * kernel_size * kernel_size + kh * kernel_size + kw;

                                    dw[weight_idx] += delta * input_ptr[input_idx];

                                    if (din_ptr) {
                                        din_ptr[input_idx] += delta * weights[weight_idx];
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

void conv2d_layer::update_weights(float learning_rate) {
    for (size_t i = 0; i < weights.size(); ++i) {
        weights[i] -= learning_rate * dw[i];
    }
    for (size_t i = 0; i < bias.size(); ++i) {
        bias[i] -= learning_rate * db[i];
    }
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

void max_pool2d_layer::forward(const std::vector<float>& batch_input, int batch_size) {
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

void max_pool2d_layer::backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size) {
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

void avg_pool2d_layer::forward(const std::vector<float>& batch_input, int batch_size) {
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

void avg_pool2d_layer::backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size) {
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