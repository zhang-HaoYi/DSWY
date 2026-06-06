// dense_layer.h - 全连接层（GPU加速扩展）
// 继承自 layer 基类，支持 CPU/GPU 双后端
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
#include "layer.h"

namespace AI {
namespace network {
namespace layers {

// 全连接层（继承 layer 基类，添加 GPU 支持）
class dense_layer : public layer {
public:
    bool use_bias;              // 是否使用偏置
    bool apply_activation;      // 是否应用激活函数

    // 计算后端（CPU 或 GPU）
    gpu::compute_backend backend;
    // GPU 加速数据
    gpu::gpu_layer_data gpu_data;

    // 构造函数
    dense_layer(int in, int out, core::activate_type act = core::_RELU, bool use_bias_param = true)
        : layer(in, out, act), use_bias(use_bias_param), apply_activation(true),
          backend(gpu::compute_backend::CPU)
    {
        weights.resize(in_size * out_size, 0.0f);
        bias.resize(out_size, 0.0f);
        dw.resize(in_size * out_size, 0.0f);
        db.resize(out_size, 0.0f);
    }

    // 前向传播（自动选择 CPU/GPU）
    void forward(const std::vector<float>& batch_input, int batch_size) override;

    // CPU 前向传播
    void forward_cpu(const std::vector<float>& batch_input, int batch_size);

    // GPU 前向传播
    void forward_gpu(const std::vector<float>& batch_input, int batch_size);

    // 反向传播
    void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size, bool accumulated_gradient = false) override;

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