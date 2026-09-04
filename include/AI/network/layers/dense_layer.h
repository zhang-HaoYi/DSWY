// dense_layer.h - 全连接层（统一实现）
// 合并原layer基类功能，支持CPU/GPU双后端
//
// 功能：
// - 前向传播（CPU/GPU）
// - 反向传播（梯度计算）
// - 权重初始化
// - 序列化/反序列化
//
// 兼容性：
// - using layer = dense_layer 保持向后兼容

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
#include "../core/aligned_allocator.h"
#include "../../../message/print.hpp"

namespace AI {
namespace network {
namespace layers {

// 全连接层（统一实现，支持CPU/GPU）
class dense_layer {
public:
    // ========== 层参数 ==========
    int in_size;    // 输入维度
    int out_size;   // 输出维度
    core::activate_type act_type;    // 激活函数类型

    // ========== 权重和偏置 ==========
    core::aligned_vector<float> weights;   // [in_size * out_size] 权重（行主序）
    core::aligned_vector<float> bias;      // [out_size] 偏置

    // ========== 前向传播缓存 ==========
    core::aligned_vector<float> input;            // [batch_size * in_size] 保存前向输入
    core::aligned_vector<float> output;           // [batch_size * out_size] 保存前向输出（激活后）
    core::aligned_vector<float> pre_activation;   // [batch_size * out_size] 激活前的值
    core::aligned_vector<float> delta;            // [batch_size * out_size] 反向传播时的局部梯度

    // ========== 梯度缓存 ==========
    core::aligned_vector<float> dw;    // [in_size * out_size] 权重梯度
    core::aligned_vector<float> db;    // [out_size] 偏置梯度

    // ========== 扩展选项 ==========
    bool use_bias;              // 是否使用偏置
    bool apply_activation;      // 是否应用激活函数

    // ========== GPU支持 ==========
    gpu::compute_backend backend;       // 计算后端（CPU或GPU）
    gpu::gpu_layer_data gpu_data;       // GPU加速数据

    // ========== 构造函数 ==========

    // 默认构造函数
    dense_layer() : in_size(0), out_size(0), act_type(core::_RELU),
                    use_bias(true), apply_activation(true),
                    backend(gpu::compute_backend::CPU) {}

    // 完整构造函数
    dense_layer(int in, int out, core::activate_type act = core::_RELU, bool use_bias_param = true)
        : in_size(in), out_size(out), act_type(act),
          use_bias(use_bias_param), apply_activation(true),
          backend(gpu::compute_backend::CPU) {
        // 初始化权重和梯度存储
        weights.resize(in_size * out_size, 0.0f);
        bias.resize(out_size, 0.0f);
        dw.resize(in_size * out_size, 0.0f);
        db.resize(out_size, 0.0f);
    }

    // 虚析构函数（支持多态）
    virtual ~dense_layer() = default;

    // ========== 前向传播 ==========

    // 前向传播（自动选择CPU/GPU）
    virtual void forward(const core::aligned_vector<float>& batch_input, int batch_size);

    // CPU前向传播
    void forward_cpu(const core::aligned_vector<float>& batch_input, int batch_size);

    // GPU前向传播
    void forward_gpu(const core::aligned_vector<float>& batch_input, int batch_size);

    // ========== 反向传播 ==========

    // 反向传播（计算梯度）
    // dout: 损失对输出的梯度 [batch_size * out_size]
    // din: 返回损失对输入的梯度 [batch_size * in_size]（可选）
    // accumulated_gradient: 是否累积梯度（默认false，清零后累加）
    virtual void backward(const core::aligned_vector<float>& dout, core::aligned_vector<float>* din,
                          int batch_size, bool accumulated_gradient = false);

    // ========== 权重初始化 ==========

    // 初始化权重
    void init_weights(std::function<float(int, int)> initializer = nullptr);

    // 参数数量
    int param_count() const;

    // ========== 序列化 ==========

    // 序列化到JSON
    std::string to_json() const;

    // 从JSON反序列化
    result<void> from_json(const std::string& json_str);
};

// ========== 兼容性别名 ==========
// 保持向后兼容，layer现在等同于dense_layer
using layer = dense_layer;

} // namespace layers
} // namespace network
} // namespace AI
