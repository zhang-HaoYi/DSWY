// dense_layer.h - 全连接层声明
// 实现支持 GPU 加速的全连接层
//
// 功能：
// - 前向传播（CPU/GPU）
// - 反向传播（梯度计算）
// - 权重初始化
// - 序列化/反序列化

#pragma once

#include <vector>
#include <cmath>
#include <algorithm>
#include <random>
#include <string>
#include <functional>

#include <nlohmann/json.hpp>
#include "../core/activate.h"
#include "../gpu/gpu_backend.h"
#include "../../../message/print.hpp"

namespace AI {
namespace network {
namespace layers {

// 全连接层（独立封装，与 conv2d_layer 同级）
class dense_layer {
public:
    int in_features;    // 输入特征数
    int out_features;   // 输出特征数
    bool use_bias;      // 是否使用偏置

    std::vector<float> weights;   // [in_features * out_features] 行主序
    std::vector<float> bias;      // [out_features]

    std::vector<float> input;           // 前向输入缓存
    std::vector<float> output;          // 前向输出缓存
    std::vector<float> pre_activation;  // 激活前的值

    std::vector<float> dw;    // 权重梯度
    std::vector<float> db;    // 偏置梯度

    core::activate_type act_type;    // 激活函数类型
    bool apply_activation;           // 是否应用激活函数

    // GPU 支持
    gpu::compute_backend backend;
    gpu::gpu_layer_data gpu_data;

    // 构造函数
    dense_layer(int in, int out, core::activate_type act = core::_RELU, bool use_bias_param = true)
        : in_features(in), out_features(out), use_bias(use_bias_param), act_type(act), apply_activation(true),
          backend(gpu::compute_backend::CPU)
    {
        weights.resize(in_features * out_features, 0.0f);
        bias.resize(out_features, 0.0f);
        dw.resize(in_features * out_features, 0.0f);
        db.resize(out_features, 0.0f);
    }

    // 前向传播（自动选择 CPU/GPU）
    void forward(const std::vector<float>& batch_input, int batch_size);

    // CPU 前向传播
    void forward_cpu(const std::vector<float>& batch_input, int batch_size);

    // GPU 前向传播
    void forward_gpu(const std::vector<float>& batch_input, int batch_size);

    // 反向传播
    void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size);

    // 权重初始化
    void init_weights(std::function<float(int, int)> initializer = nullptr);

    // 参数数量
    int param_count() const;

    // 序列化到 JSON
    std::string to_json() const;

    // 从 JSON 反序列化
    bool from_json(const std::string& json_str);
};

}
}
}
