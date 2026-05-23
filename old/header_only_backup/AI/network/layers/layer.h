#pragma once

#include <vector>
#include <cmath>
#include <algorithm>
#include <string>
#include <stdexcept>

#include <nlohmann/json.hpp>
#include"../core/activate.h"
#include"../../../message/print.h"

namespace AI {
	namespace network {
		namespace layers {


			// 全连接网络层
			class layer {
			public:
                int in_size;
                int out_size;

                // 权重和偏置存储为一维数组（行主序）
                std::vector<float> weights;   // [in_size * out_size]
                std::vector<float> bias;      // [out_size]

                // 临时存储（可复用）
                std::vector<float> input;     // [batch_size * in_size] 保存前向输入
                std::vector<float> output;    // [batch_size * out_size] 保存前向输出（激活前/后？这里保存激活后值）
                std::vector<float> delta;     // [batch_size * out_size] 反向传播时的局部梯度（对激活后输出）

                // 梯度累计（用于参数更新）
                std::vector<float> dw;        // [in_size * out_size] 权重梯度
                std::vector<float> db;        // [out_size] 偏置梯度

                core::activate_type act_type;    // 激活函数种类

                // 构造函数
                layer(int in, int out, core::activate_type act = core::_RELU);



                // ---------- 前向传播（批处理） ----------
                // batch_input: [batch_size * in_size]
                // batch_size: 当前批次样本数
                void forward(const std::vector<float>& batch_input, int batch_size);

                // ---------- 反向传播（批处理） ----------
                // dout: 损失对输出的梯度，形状 [batch_size * out_size]
                // din:  返回损失对输入的梯度，形状 [batch_size * in_size]（若不需要可传入空指针）
                // 同时累加 dw, db（注意需要清零外部调用者负责，此处累加）
                void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size,bool accumulated_gradient=false);

                std::string to_json() const;
                bool from_json(const std::string& json_str);
			};


            // 构造函数
            layer::layer(int in, int out, core::activate_type act) 
                : in_size(in), out_size(out), act_type(act) {
                weights.resize(in_size* out_size, 0.0f);
                bias.resize(out_size, 0.0f);
                dw.resize(in_size* out_size, 0.0f);
                db.resize(out_size, 0.0f);
            }

            // ---------- 前向传播（批处理） ----------
            void layer::forward(const std::vector<float>& batch_input, int batch_size) {

                if (batch_input.size() != static_cast<size_t>(batch_size * in_size)) {
                    print(MES::_err, "<AI_NET_ANN> 前向传播 batch_input大小不匹配");
                    return;
                }
                

                // 保存输入供反向传播使用
                input = batch_input;  // 直接拷贝，若需要避免拷贝可改用指针，此处简单处理
                output.resize(batch_size * out_size);

                // 对于每个样本
                for (int b = 0; b < batch_size; ++b) {
                    const float* x = &batch_input[b * in_size];
                    float* y = &output[b * out_size];

                    // 计算线性部分 y = x * W + b
                    for (int j = 0; j < out_size; ++j) {
                        float sum = bias[j];
                        for (int i = 0; i < in_size; ++i) {
                            sum += x[i] * weights[i * out_size + j]; // 注意权重索引：每列是一个输出神经元
                        }
                        y[j] = sum;
                    }

                    // 激活
                    for (int j = 0; j < out_size; ++j) {
                        y[j] = activate(y[j], act_type);
                    }
                }
            }

            // ---------- 反向传播（批处理） ----------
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

                // 计算局部梯度 delta = dout ⊙ f'(output_pre_act)  （这里output存储的是激活后值，需先求导）
                delta.resize(batch_size * out_size);
                for (int b = 0; b < batch_size; ++b) {
                    const float* out_act = &output[b * out_size];
                    const float* dout_b = &dout[b * out_size];
                    float* delta_b = &delta[b * out_size];
                    for (int j = 0; j < out_size; ++j) {
                        delta_b[j] = dout_b[j] * activate_der(out_act[j], act_type);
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

            std::string layer::to_json() const {
                nlohmann::json j;
                j["in_size"] = in_size;
                j["out_size"] = out_size;
                j["act_type"] = static_cast<int>(act_type);
                j["weights"] = weights;
                j["bias"] = bias;
                return j.dump(4);
            }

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
