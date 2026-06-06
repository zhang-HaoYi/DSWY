// ann_network.h - 人工神经网络声明
// 实现多层感知机（MLP）的训练和推理
//
// 功能：
// - 添加层
// - 前向传播
// - 反向传播
// - 权重更新（SGD/Momentum/Adam）
// - 模型保存/加载

#pragma once

#include <vector>
#include <cmath>
#include <algorithm>
#include <random>
#include <functional>
#include <string>
#include <fstream>
#include <filesystem>
#include <memory>

#include <nlohmann/json.hpp>
#include "../core/activate.h"
#include "../core/optimizer.h"
#include "../layers/layer.h"
#include "../layers/dense_layer.h"

namespace AI {
namespace network {
namespace models {

class ann_network {
public:
    // 优化器类型
    enum optimizer_type {
        _SGD,          // 随机梯度下降
        _MOMENTUM,     // 带动量的 SGD
        _ADAM          // Adam 优化器
    };

    ann_network();

    // 添加层（通过 unique_ptr 支持多态）
    void add_layer(int in_size, int out_size, core::activate_type act = core::_RELU) {
        layers.push_back(std::make_unique<layers::layer>(in_size, out_size, act));
    }

    // 添加 dense_layer（GPU 加速）
    void add_dense_layer(int in_size, int out_size, core::activate_type act = core::_RELU, bool use_bias = true) {
        layers.push_back(std::make_unique<layers::dense_layer>(in_size, out_size, act, use_bias));
    }

    // 前向传播
    std::vector<float> forward(const std::vector<float>& input, int batch_size);

    // 反向传播
    void backward(const std::vector<float>& loss_grad, int batch_size);

    // 更新权重
    void update_weights(float learning_rate, float momentum = 0.9f, float beta1 = 0.9f, float beta2 = 0.999f, float epsilon = 1e-8f);

    // 设置优化器
    void set_optimizer(optimizer_type opt);
    
    // 设置优化的优化器对象（使用core优化器系统）
    void set_optimizer(std::unique_ptr<core::optimizer_base> opt);
    
    // 使用core优化器系统更新权重
    void update_weights_core(float learning_rate);

    // 权重初始化
    void init_weights(std::function<float(int, int)> initializer = nullptr);

    // 获取层数
    int get_layer_count() const { return static_cast<int>(layers.size()); }

    // 获取总参数数
    int get_total_params() const;

    // 打印网络结构
    void print_structure() const;

    // 保存模型
    bool save_model(const std::string& filename = "") const;

    // 加载模型
    bool load_model(const std::string& filename = "");

private:
    std::vector<std::unique_ptr<layers::layer>> layers;
    optimizer_type optimizer;
    std::unique_ptr<core::optimizer_base> core_optimizer_; // core优化器对象

    // 优化器状态
    std::vector<std::vector<float>> momentum_w;
    std::vector<std::vector<float>> momentum_b;
    std::vector<std::vector<float>> adam_w;      // 一阶矩（权重）
    std::vector<std::vector<float>> adam_b;      // 一阶矩（偏置）
    std::vector<std::vector<float>> adam_v_w;    // 二阶矩（权重）— 修复Adam bug使用
    std::vector<std::vector<float>> adam_v_b;    // 二阶矩（偏置）— 修复Adam bug使用
    std::vector<int> adam_t;

    // 权重初始化器
    float he_initializer(int fan_in, [[maybe_unused]] int fan_out) {
        return std::sqrt(2.0f / static_cast<float>(fan_in));
    }

    float xavier_initializer(int fan_in, int fan_out) {
        return std::sqrt(6.0f / static_cast<float>(fan_in + fan_out));
    }
};

// 获取默认模型路径
std::string get_default_model_path(const std::string& filename);

}
}
}
