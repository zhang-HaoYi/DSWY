// dense_layer.cpp - 全连接层实现
// 实现前向传播、反向传播、GPU 加速和序列化

#include "AI/network/layers/dense_layer.h"
#include <algorithm>
#include <random>

namespace AI {
namespace network {
namespace layers {

void dense_layer::forward(const std::vector<float>& batch_input, int batch_size) {
    if (static_cast<int>(batch_input.size()) != batch_size * in_features) {
        print(MES::_err, "<AI_NET_DENSE> 前向传播输入大小不匹配");
        return;
    }

    if (backend == gpu::compute_backend::GPU) {
        forward_gpu(batch_input, batch_size);
    } else {
        forward_cpu(batch_input, batch_size);
    }
}

void dense_layer::forward_cpu(const std::vector<float>& batch_input, int batch_size) {
    input = batch_input;
    pre_activation.resize(batch_size * out_features);
    output.resize(batch_size * out_features);

    for (int b = 0; b < batch_size; ++b) {
        const float* x = &batch_input[b * in_features];
        float* pre = &pre_activation[b * out_features];
        float* y = &output[b * out_features];

        for (int j = 0; j < out_features; ++j) {
            float sum = use_bias ? bias[j] : 0.0f;
            for (int i = 0; i < in_features; ++i) {
                sum += x[i] * weights[i * out_features + j];
            }
            pre[j] = sum;
            y[j] = apply_activation ? core::activate(sum, act_type) : sum;
        }
    }
}

void dense_layer::forward_gpu(const std::vector<float>& batch_input, int batch_size) {
    input = batch_input;
    pre_activation.resize(batch_size * out_features);
    output.resize(batch_size * out_features);

    if (!gpu::gpu_compute_manager::instance().is_initialized()) {
        print(MES::_war, "<AI_NET_DENSE> GPU后端未初始化，回退到CPU");
        forward_cpu(batch_input, batch_size);
        return;
    }

    auto& backend_ref = gpu::gpu_compute_manager::instance().get_backend();

    if (gpu_data.weights.host_data.empty()) {
        gpu_data.weights = backend_ref.create_buffer(weights.size());
        gpu_data.weights.host_data = weights;
        backend_ref.upload_to_gpu(gpu_data.weights);
    }

    if (use_bias && gpu_data.bias.host_data.empty()) {
        gpu_data.bias = backend_ref.create_buffer(bias.size());
        gpu_data.bias.host_data = bias;
        backend_ref.upload_to_gpu(gpu_data.bias);
    }

    gpu_data.input = backend_ref.create_buffer(batch_input.size());
    gpu_data.input.host_data = batch_input;
    backend_ref.upload_to_gpu(gpu_data.input);

    gpu_data.output = backend_ref.create_buffer(batch_size * out_features);

    for (int b = 0; b < batch_size; ++b) {
        gpu::gpu_buffer input_slice;
        input_slice = backend_ref.create_buffer(in_features);
        input_slice.host_data.assign(input.begin() + b * in_features, input.begin() + (b + 1) * in_features);
        backend_ref.upload_to_gpu(input_slice);

        gpu::gpu_buffer output_slice = backend_ref.create_buffer(out_features);

        backend_ref.run_matmul(1, out_features, in_features,
                              input_slice, gpu_data.weights, output_slice);

        if (use_bias) {
            gpu::gpu_buffer bias_add_result = backend_ref.create_buffer(out_features);
            backend_ref.run_elementwise_add(out_features, output_slice, gpu_data.bias, bias_add_result);
            output_slice.host_data = bias_add_result.host_data;
        }

        if (apply_activation) {
            gpu::gpu_buffer activated = backend_ref.create_buffer(out_features);
            backend_ref.run_activation(out_features, output_slice, activated, static_cast<int>(act_type));
            output_slice.host_data = activated.host_data;
        }

        std::copy(output_slice.host_data.begin(), output_slice.host_data.end(),
                 output.begin() + b * out_features);
        std::copy(output_slice.host_data.begin(), output_slice.host_data.end(),
                 pre_activation.begin() + b * out_features);
    }
}

void dense_layer::backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size) {
    std::fill(dw.begin(), dw.end(), 0.0f);
    std::fill(db.begin(), db.end(), 0.0f);

    if (din) {
        din->resize(batch_size * in_features);
        std::fill(din->begin(), din->end(), 0.0f);
    }

    for (int b = 0; b < batch_size; ++b) {
        const float* x = &input[b * in_features];
        const float* dout_b = &dout[b * out_features];
        float* din_b = din ? &(*din)[b * in_features] : nullptr;

        for (int j = 0; j < out_features; ++j) {
            float delta = dout_b[j];
            if (apply_activation) {
                delta *= core::activate_der(output[b * out_features + j], act_type);
            }

            db[j] += delta;

            for (int i = 0; i < in_features; ++i) {
                dw[i * out_features + j] += x[i] * delta;
                if (din_b) {
                    din_b[i] += delta * weights[i * out_features + j];
                }
            }
        }
    }
}

void dense_layer::init_weights(std::function<float(int, int)> initializer) {
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_real_distribution<float> dist(-1.0f, 1.0f);

    float scale = initializer ? initializer(in_features, out_features)
                              : std::sqrt(2.0f / static_cast<float>(in_features));

    for (auto& w : weights) {
        w = dist(gen) * scale;
    }
    if (use_bias) {
        std::fill(bias.begin(), bias.end(), 0.0f);
    }
}

int dense_layer::param_count() const {
    int count = in_features * out_features;
    if (use_bias) count += out_features;
    return count;
}

std::string dense_layer::to_json() const {
    nlohmann::json j;
    j["type"] = "dense";
    j["in_features"] = in_features;
    j["out_features"] = out_features;
    j["use_bias"] = use_bias;
    j["act_type"] = static_cast<int>(act_type);
    j["apply_activation"] = apply_activation;
    j["weights"] = weights;
    if (use_bias) {
        j["bias"] = bias;
    }
    return j.dump(4);
}

bool dense_layer::from_json(const std::string& json_str) {
    try {
        nlohmann::json j = nlohmann::json::parse(json_str);

        if (j.contains("in_features")) in_features = j["in_features"];
        if (j.contains("out_features")) out_features = j["out_features"];
        if (j.contains("use_bias")) use_bias = j["use_bias"];
        if (j.contains("act_type")) act_type = static_cast<core::activate_type>(j["act_type"]);
        if (j.contains("apply_activation")) apply_activation = j["apply_activation"];

        if (j.contains("weights")) {
            weights = j["weights"].get<std::vector<float>>();
        }
        if (use_bias && j.contains("bias")) {
            bias = j["bias"].get<std::vector<float>>();
        }

        if (static_cast<int>(weights.size()) != in_features * out_features) {
            print(MES::_err, "<AI_NET_DENSE> 权重大小不匹配");
            return false;
        }

        dw.resize(in_features * out_features, 0.0f);
        db.resize(out_features, 0.0f);
        return true;
    }
    catch (const std::exception& e) {
        print(MES::_err, "<AI_NET_DENSE> 反序列化失败: " + std::string(e.what()));
        return false;
    }
}

}
}
}
