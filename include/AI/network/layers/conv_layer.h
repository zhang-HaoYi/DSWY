#pragma once

#include <vector>
#include <cmath>
#include <algorithm>
#include <random>
#include <string>
#include <stdexcept>

#include <nlohmann/json.hpp>
#include "../core/activate.h"
#include "../gpu/gpu_backend.h"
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
    std::vector<float> col_buffer;
    
    std::vector<float> dw;
    std::vector<float> db;
    
    core::activate_type act_type;
    
    gpu::compute_backend backend;
    gpu::gpu_layer_data gpu_data;
    
    conv2d_layer(int in_ch, int out_ch, int ksize, int strd = 1, int pad = 0,
                core::activate_type act = core::_RELU)
        : in_channels(in_ch), out_channels(out_ch), kernel_size(ksize),
          stride(strd), padding(pad), input_height(0), input_width(0),
          output_height(0), output_width(0), act_type(act), backend(gpu::compute_backend::CPU) {
        
        weights.resize(out_channels * in_channels * kernel_size * kernel_size, 0.0f);
        bias.resize(out_channels, 0.0f);
        dw.resize(out_channels * in_channels * kernel_size * kernel_size, 0.0f);
        db.resize(out_channels, 0.0f);
    }
    
    void set_input_shape(int height, int width) {
        input_height = height;
        input_width = width;
        
        output_height = (height + 2 * padding - kernel_size) / stride + 1;
        output_width = (width + 2 * padding - kernel_size) / stride + 1;
        
        if (output_height <= 0 || output_width <= 0) {
            print(MES::_err, "<AI_NET_CONV2D> 输出尺寸无效，请检查输入尺寸和参数");
        }
    }
    
    void forward(const std::vector<float>& batch_input, int batch_size) {
        if (input_height == 0 || input_width == 0) {
            print(MES::_err, "<AI_NET_CONV2D> 请先调用 set_input_shape 设置输入尺寸");
            return;
        }
        
        int input_size = batch_size * in_channels * input_height * input_width;
        if (static_cast<int>(batch_input.size()) != input_size) {
            print(MES::_err, "<AI_NET_CONV2D> 前向传播输入大小不匹配");
            return;
        }
        
        if (backend == gpu::compute_backend::GPU) {
            forward_gpu(batch_input, batch_size);
        } else {
            forward_cpu(batch_input, batch_size);
        }
    }
    
    void forward_cpu(const std::vector<float>& batch_input, int batch_size) {
        input = batch_input;
        output.resize(batch_size * out_channels * output_height * output_width);
        
        int col_height = in_channels * kernel_size * kernel_size;
        int col_width = output_height * output_width;
        
        for (int b = 0; b < batch_size; ++b) {
            const float* input_ptr = &input[b * in_channels * input_height * input_width];
            float* output_ptr = &output[b * out_channels * output_height * output_width];
            
            im2col(input_ptr, col_height, col_width);
            
            for (int oc = 0; oc < out_channels; ++oc) {
                const float* weight_ptr = &weights[oc * in_channels * kernel_size * kernel_size];
                
                for (int oh = 0; oh < output_height; ++oh) {
                    for (int ow = 0; ow < output_width; ++ow) {
                        int out_idx = oc * output_height * output_width + oh * output_width + ow;
                        float sum = bias[oc];
                        
                        for (int ic = 0; ic < in_channels; ++ic) {
                            for (int kh = 0; kh < kernel_size; ++kh) {
                                for (int kw = 0; kw < kernel_size; ++kw) {
                                    int col_idx = ic * kernel_size * kernel_size + kh * kernel_size + kw;
                                    int col_col_idx = oh * output_width + ow;
                                    
                                    int ih = oh * stride - padding + kh;
                                    int iw = ow * stride - padding + kw;
                                    
                                    if (ih >= 0 && ih < input_height && iw >= 0 && iw < input_width) {
                                        int input_idx = ic * input_height * input_width + ih * input_width + iw;
                                        sum += input_ptr[input_idx] * weight_ptr[ic * kernel_size * kernel_size + kh * kernel_size + kw];
                                    }
                                }
                            }
                        }
                        
                        output_ptr[out_idx] = core::activate(sum, act_type);
                    }
                }
            }
        }
    }
    
    void forward_gpu(const std::vector<float>& batch_input, int batch_size) {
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
            backend_ref.upload_to_gpu(gpu_data.weights);
        }
        
        if (gpu_data.bias.host_data.empty()) {
            gpu_data.bias = backend_ref.create_buffer(bias.size());
            gpu_data.bias.host_data = bias;
            backend_ref.upload_to_gpu(gpu_data.bias);
        }
        
        for (int b = 0; b < batch_size; ++b) {
            gpu::gpu_buffer input_buf = backend_ref.create_buffer(in_channels * input_height * input_width);
            input_buf.host_data.assign(input.begin() + b * in_channels * input_height * input_width,
                                      input.begin() + (b + 1) * in_channels * input_height * input_width);
            
            gpu::gpu_buffer output_buf = backend_ref.create_buffer(out_channels * output_height * output_width);
            
            backend_ref.run_conv2d(1, in_channels, out_channels, input_height, input_width,
                                  kernel_size, stride, padding,
                                  input_buf, gpu_data.weights, gpu_data.bias, output_buf);
            
            std::copy(output_buf.host_data.begin(), output_buf.host_data.end(),
                     output.begin() + b * out_channels * output_height * output_width);
        }
    }
    
    void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size) {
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
    
    void update_weights(float learning_rate) {
        for (size_t i = 0; i < weights.size(); ++i) {
            weights[i] -= learning_rate * dw[i];
        }
        for (size_t i = 0; i < bias.size(); ++i) {
            bias[i] -= learning_rate * db[i];
        }
    }
    
    void init_weights(std::function<float(int, int)> initializer = nullptr) {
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

private:
    void im2col(const float* input_ptr, int col_height, int col_width) {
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
    
    max_pool2d_layer(int pool_sz, int strd = 0, int pad = 0)
        : pool_size(pool_sz), stride(strd > 0 ? strd : pool_sz), padding(pad),
          channels(0), input_height(0), input_width(0),
          output_height(0), output_width(0) {}
    
    void set_input_shape(int ch, int height, int width) {
        channels = ch;
        input_height = height;
        input_width = width;
        
        output_height = (height + 2 * padding - pool_size) / stride + 1;
        output_width = (width + 2 * padding - pool_size) / stride + 1;
    }
    
    void forward(const std::vector<float>& batch_input, int batch_size) {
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
    
    void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size) {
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
    
    avg_pool2d_layer(int pool_sz, int strd = 0, int pad = 0)
        : pool_size(pool_sz), stride(strd > 0 ? strd : pool_sz), padding(pad),
          channels(0), input_height(0), input_width(0),
          output_height(0), output_width(0) {}
    
    void set_input_shape(int ch, int height, int width) {
        channels = ch;
        input_height = height;
        input_width = width;
        
        output_height = (height + 2 * padding - pool_size) / stride + 1;
        output_width = (width + 2 * padding - pool_size) / stride + 1;
    }
    
    void forward(const std::vector<float>& batch_input, int batch_size) {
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
    
    void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size) {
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
        if (din) {
            *din = dout;
        }
    }
};

}
}
}
