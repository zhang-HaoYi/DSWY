// layer.cpp - 全连接网络层实现
// 实现前向传播、反向传播和序列化

#include "AI/network/layers/layer.h"
#include <algorithm>

namespace AI {
namespace network {
namespace layers {

// 构造函数
layer::layer(int in, int out, core::activate_type act) 
    : in_size(in), out_size(out), act_type(act) {
    weights.resize(in_size * out_size, 0.0f);
    bias.resize(out_size, 0.0f);
    dw.resize(in_size * out_size, 0.0f);
    db.resize(out_size, 0.0f);
}

// 前向传播（批处理）
void layer::forward(const std::vector<float>& batch_input, int batch_size) {
    if (batch_input.size() != static_cast<size_t>(batch_size * in_size)) {
        print(MES::_err, "<AI_NET_ANN> 前向传播 batch_input大小不匹配");
        return;
    }
    
    // 保存输入供反向传播使用
    input = batch_input;
    output.resize(batch_size * out_size);
    pre_activation.resize(batch_size * out_size);

    // 对于每个样本
    for (int b = 0; b < batch_size; ++b) {
        const float* x = &batch_input[b * in_size];
        float* pre = &pre_activation[b * out_size];
        float* y = &output[b * out_size];

        // 计算线性部分 y = x * W + b
        for (int j = 0; j < out_size; ++j) {
            float sum = bias[j];
            for (int i = 0; i < in_size; ++i) {
                sum += x[i] * weights[i * out_size + j];
            }
            pre[j] = sum;
            y[j] = sum;
        }

        // 激活
        for (int j = 0; j < out_size; ++j) {
            y[j] = core::activate(y[j], act_type);
        }
    }
}

// 反向传播（批处理）
void layer::backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size, bool accumulated_gradient) {
    if (!accumulated_gradient) {
        // 重置梯度（若外部希望累积梯度则不清零）
        std::fill(dw.begin(), dw.end(), 0.0f);
        std::fill(db.begin(), db.end(), 0.0f);
    }

    // 如果请求输入梯度，调整大小
    if (din) {
        din->resize(batch_size * in_size);
        std::fill(din->begin(), din->end(), 0.0f);
    }

    // 计算局部梯度 delta = dout ⊙ f'(output_pre_act)
    delta.resize(batch_size * out_size);
    for (int b = 0; b < batch_size; ++b) {
        const float* out_act = &output[b * out_size];
        const float* dout_b = &dout[b * out_size];
        float* delta_b = &delta[b * out_size];
        for (int j = 0; j < out_size; ++j) {
            delta_b[j] = dout_b[j] * core::activate_der(out_act[j], act_type);
        }
    }

    // 计算 dw 和 db（通过累加每个样本的贡献）
    for (int b = 0; b < batch_size; ++b) {
        const float* x = &input[b * in_size];
        const float* delta_b = &delta[b * out_size];
        for (int i = 0; i < in_size; ++i) {
            float xi = x[i];
            float* dw_row = &dw[i * out_size];
            for (int j = 0; j < out_size; ++j) {
                dw_row[j] += xi * delta_b[j];
            }
        }
        for (int j = 0; j < out_size; ++j) {
            db[j] += delta_b[j];
        }
    }

    // 若需要输入梯度 din = delta * W^T
    if (din) {
        for (int b = 0; b < batch_size; ++b) {
            const float* delta_b = &delta[b * out_size];
            float* din_b = &(*din)[b * in_size];
            for (int i = 0; i < in_size; ++i) {
                float sum = 0.0f;
                for (int j = 0; j < out_size; ++j) {
                    sum += delta_b[j] * weights[i * out_size + j];
                }
                din_b[i] = sum;
            }
        }
    }
}

// 序列化到 JSON
std::string layer::to_json() const {
    nlohmann::json j;
    j["in_size"] = in_size;
    j["out_size"] = out_size;
    j["act_type"] = static_cast<int>(act_type);
    j["weights"] = weights;
    j["bias"] = bias;
    return j.dump(4);
}

// 从 JSON 反序列化
bool layer::from_json(const std::string& json_str) {
    try {
        nlohmann::json j = nlohmann::json::parse(json_str);

        if (j.contains("in_size")) in_size = j["in_size"];
        if (j.contains("out_size")) out_size = j["out_size"];
        if (j.contains("act_type")) act_type = static_cast<core::activate_type>(j["act_type"]);

        if (j.contains("weights")) {
            weights = j["weights"].get<std::vector<float>>();
        }
        if (j.contains("bias")) {
            bias = j["bias"].get<std::vector<float>>();
        }

        if (weights.size() != static_cast<size_t>(in_size * out_size)) {
            print(MES::_err, "<AI_NET_ANN> 层权重大小不匹配: 期望 " + std::to_string(in_size * out_size) + ", 实际 " + std::to_string(weights.size()));
            return false;
        }
        if (bias.size() != static_cast<size_t>(out_size)) {
            print(MES::_err, "<AI_NET_ANN> 层偏置大小不匹配: 期望 " + std::to_string(out_size) + ", 实际 " + std::to_string(bias.size()));
            return false;
        }

        dw.resize(in_size * out_size, 0.0f);
        db.resize(out_size, 0.0f);

        return true;
    }
    catch (const nlohmann::json::exception& e) {
        print(MES::_err, "<AI_NET_ANN> JSON解析失败: " + std::string(e.what()));
        return false;
    }
    catch (const std::exception& e) {
        print(MES::_err, "<AI_NET_ANN> 反序列化失败: " + std::string(e.what()));
        return false;
    }
}

}
}
}
