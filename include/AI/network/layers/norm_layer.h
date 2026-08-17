// norm_layer.h - 归一化层声明
// 声明批归一化和Dropout层
// 实现分离至 norm_layer.cpp

#pragma once

#include <vector>
#include <cmath>
#include <algorithm>
#include <numeric>

#include "../core/aligned_allocator.h"
#include "../../../message/print.hpp"

namespace AI {
namespace network {
namespace layers {

class batch_norm_layer {
public:
    int num_features;
    float momentum;
    float epsilon;

    core::aligned_vector<float> gamma;
    core::aligned_vector<float> beta;

    core::aligned_vector<float> running_mean;
    core::aligned_vector<float> running_var;

    core::aligned_vector<float> dgamma;
    core::aligned_vector<float> dbeta;

    core::aligned_vector<float> input;
    core::aligned_vector<float> output;
    core::aligned_vector<float> normalized;
    core::aligned_vector<float> std_dev;

    bool training;
    int spatial_size;

    batch_norm_layer(int features, float mom = 0.1f, float eps = 1e-5f);
    void set_training(bool mode);
    void forward(const core::aligned_vector<float>& batch_input, int batch_size, int spatial = 1);
    void backward(const core::aligned_vector<float>& dout, core::aligned_vector<float>* din, int batch_size);
    void update_weights(float learning_rate);
};

class dropout_layer {
public:
    float drop_rate;
    bool training;

    core::aligned_vector<float> mask;
    core::aligned_vector<float> output;

    dropout_layer(float rate = 0.5f);
    void set_training(bool mode);
    void forward(const core::aligned_vector<float>& batch_input, int batch_size);
    void backward(const core::aligned_vector<float>& dout, core::aligned_vector<float>* din, int batch_size);
};

} // namespace layers
} // namespace network
} // namespace AI