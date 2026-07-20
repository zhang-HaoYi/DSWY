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
                core::activate_type act = core::_RELU);

    void set_input_shape(int height, int width);
    void forward(const std::vector<float>& batch_input, int batch_size);
    void forward_cpu(const std::vector<float>& batch_input, int batch_size);
    void forward_gpu(const std::vector<float>& batch_input, int batch_size);

    // 线程安全前向：输出写到 external_output，不碰成员 output/input/col_buffer
    void forward_to(const std::vector<float>& batch_input, int batch_size,
                    std::vector<float>& external_output,
                    std::vector<float>& external_col_buffer);

    void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size);
    void update_weights(float learning_rate);
    void init_weights(std::function<float(int, int)> initializer = nullptr);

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