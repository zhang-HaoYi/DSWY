// norm_layer.h - 归一化层声明
// 声明批归一化和Dropout层
// 实现分离至 norm_layer.cpp

#pragma once

#include <vector>
#include <cmath>
#include <algorithm>
#include <numeric>

#include "../../../message/print.hpp"

namespace AI {
namespace network {
namespace layers {

class batch_norm_layer {
public:
    int num_features;
    float momentum;
    float epsilon;

    std::vector<float> gamma;
    std::vector<float> beta;

    std::vector<float> running_mean;
    std::vector<float> running_var;

    std::vector<float> dgamma;
    std::vector<float> dbeta;

    std::vector<float> input;
    std::vector<float> output;
    std::vector<float> normalized;
    std::vector<float> std_dev;

    bool training;
    int spatial_size;

    batch_norm_layer(int features, float mom = 0.1f, float eps = 1e-5f);
    void set_training(bool mode);
    void forward(const std::vector<float>& batch_input, int batch_size, int spatial = 1);
    void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size);
    void update_weights(float learning_rate);
};

class dropout_layer {
public:
    float drop_rate;
    bool training;

    std::vector<float> mask;
    std::vector<float> output;

    dropout_layer(float rate = 0.5f);
    void set_training(bool mode);
    void forward(const std::vector<float>& batch_input, int batch_size);
    void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size);
};

} // namespace layers
} // namespace network
} // namespace AI