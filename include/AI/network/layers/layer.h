// layer.h - 全连接网络层声明
// 实现多层感知机的基本层结构
//
// 功能：
// - 前向传播（批处理）
// - 反向传播（梯度计算）
// - 权重序列化/反序列化

#pragma once

#include <vector>
#include <cmath>
#include <algorithm>
#include <string>
#include <stdexcept>

#include <nlohmann/json.hpp>
#include "../core/activate.h"
#include "../../../message/print.hpp"

namespace AI {
namespace network {
namespace layers {

// 全连接网络层
class layer {
public:
    int in_size;    // 输入维度
    int out_size;   // 输出维度

    // 权重和偏置存储为一维数组（行主序）
    std::vector<float> weights;   // [in_size * out_size]
    std::vector<float> bias;      // [out_size]

    // 临时存储（可复用）
    std::vector<float> input;     // [batch_size * in_size] 保存前向输入
    std::vector<float> output;    // [batch_size * out_size] 保存前向输出（激活后值）
    std::vector<float> delta;     // [batch_size * out_size] 反向传播时的局部梯度

    // 梯度累计（用于参数更新）
    std::vector<float> dw;        // [in_size * out_size] 权重梯度
    std::vector<float> db;        // [out_size] 偏置梯度

    core::activate_type act_type;    // 激活函数种类

    // 构造函数
    layer(int in, int out, core::activate_type act = core::_RELU);

    // 前向传播（批处理）
    // batch_input: [batch_size * in_size]
    // batch_size: 当前批次样本数
    void forward(const std::vector<float>& batch_input, int batch_size);

    // 反向传播（批处理）
    // dout: 损失对输出的梯度，形状 [batch_size * out_size]
    // din:  返回损失对输入的梯度，形状 [batch_size * in_size]（若不需要可传入空指针）
    // accumulated_gradient: 是否累积梯度（默认 false，即清零后累加）
    void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size, bool accumulated_gradient = false);

    // 序列化到 JSON
    std::string to_json() const;

    // 从 JSON 反序列化
    bool from_json(const std::string& json_str);
};

}
}
}
