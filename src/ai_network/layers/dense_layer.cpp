// dense_layer.cpp - 全连接层实现
// 实现前向传播、反向传播、GPU 加速和序列化
//
// GPU后端条件编译说明：
// MYLIB_GPU_BACKEND_AVAILABLE 宏由 CMake 传递（检测 GLEW + OpenGL）
// 与 ai_network_gpu 模块的编译条件保持一致
//
// 2026-07-20: 集成高性能 GEMM 算法，替换朴素嵌套循环

#include "AI/network/layers/dense_layer.h"
#include "AI/network/core/gemm.h"
#include <algorithm>
#include <random>
#include <cassert>

namespace AI {
namespace network {
namespace layers {

void dense_layer::forward(const core::aligned_vector<float>& batch_input, int batch_size) {
    if (static_cast<int>(batch_input.size()) != batch_size * in_size) {
        print(MES::_err, "<AI_NET_DENSE> 前向传播输入大小不匹配");
        return;
    }

    // GL路径下 forward 始终走 CPU（backward 走 GPU 加速）
    forward_cpu(batch_input, batch_size);
}

void dense_layer::forward_cpu(const core::aligned_vector<float>& batch_input, int batch_size) {
    assert(static_cast<int>(weights.size()) == in_size * out_size &&
           "dense forward_cpu: weights.size() != in_size * out_size");
    assert(static_cast<int>(bias.size()) == out_size &&
           "dense forward_cpu: bias.size() != out_size");
    assert(static_cast<int>(batch_input.size()) == batch_size * in_size &&
           "dense forward_cpu: batch_input.size() != batch_size * in_size");

    input = batch_input;
    pre_activation.resize(batch_size * out_size);
    output.resize(batch_size * out_size);

    // 使用高性能GEMM进行矩阵乘法
    // 输入矩阵: [batch_size] x [in_size]
    // 权重矩阵: [in_size] x [out_size]
    // 输出矩阵: [batch_size] x [out_size]

    // 步骤1: GEMM矩阵乘法（使用高性能实现）
    auto gemm_result = core::gemm(
        batch_size, out_size, in_size,
        batch_input.data(), in_size,         // A: batch_size x in_size
        weights.data(), out_size,             // B: in_size x out_size
        pre_activation.data(), out_size,      // C: batch_size x out_size
        1.0f, 0.0f,
        "前向传播"
    );

    if (!gemm_result) {
        print(MES::_err, "<AI_NET_DENSE> GEMM失败: " + gemm_result.error_msg);
        return;
    }

    // 步骤2: 添加偏置
    if (use_bias) {
        core::add_bias_to_matrix(batch_size, out_size, pre_activation.data(), out_size, bias.data());
    }

    // 步骤3: 应用激活函数
    if (apply_activation) {
        for (int i = 0; i < batch_size * out_size; ++i) {
            output[i] = core::activate(pre_activation[i], act_type);
        }
    } else {
        // 不应用激活函数，直接复制
        output = pre_activation;
    }
}

#ifdef MYLIB_GPU_BACKEND_AVAILABLE
void dense_layer::forward_gpu(const core::aligned_vector<float>& batch_input, int batch_size) {
    input = batch_input;
    pre_activation.resize(batch_size * out_size);
    output.resize(batch_size * out_size);

    if (!gpu::gpu_compute_manager::instance().is_initialized()) {
        print(MES::_war, "<AI_NET_DENSE> GPU后端未初始化，回退到CPU");
        forward_cpu(batch_input, batch_size);
        return;
    }

    auto& backend_ref = gpu::gpu_compute_manager::instance().get_backend();

    if (gpu_data.weights.host_data.empty()) {
        gpu_data.weights = backend_ref.create_buffer(weights.size());
        gpu_data.weights.host_data.assign(weights.begin(), weights.end());
        if (auto r = backend_ref.upload_to_gpu(gpu_data.weights); !r.ok()) {
            print(MES::_war, "<AI_NET_DENSE> 上传权重失败，回退到CPU: " + r.error_string());
            forward_cpu(batch_input, batch_size);
            return;
        }
    }

    if (use_bias && gpu_data.bias.host_data.empty()) {
        gpu_data.bias = backend_ref.create_buffer(bias.size());
        gpu_data.bias.host_data.assign(bias.begin(), bias.end());
        if (auto r = backend_ref.upload_to_gpu(gpu_data.bias); !r.ok()) {
            print(MES::_war, "<AI_NET_DENSE> 上传偏置失败，回退到CPU: " + r.error_string());
            forward_cpu(batch_input, batch_size);
            return;
        }
    }

    gpu_data.input = backend_ref.create_buffer(batch_input.size());
    gpu_data.input.host_data.assign(batch_input.begin(), batch_input.end());
    if (auto r = backend_ref.upload_to_gpu(gpu_data.input); !r.ok()) {
        print(MES::_war, "<AI_NET_DENSE> 上传输入失败，回退到CPU: " + r.error_string());
        forward_cpu(batch_input, batch_size);
        return;
    }

    gpu_data.output = backend_ref.create_buffer(batch_size * out_size);

    for (int b = 0; b < batch_size; ++b) {
        // 设备一致性：算子链上中间结果保持 device_only，不逐算子上下行；
        // 仅在链尾边界 sync_to_host 回读（backward 在 CPU 侧需要 output）
        gpu::gpu_buffer input_slice;
        input_slice = backend_ref.create_buffer(in_size);
        input_slice.host_data.assign(input.begin() + b * in_size, input.begin() + (b + 1) * in_size);
        // 不再显式 upload：run_matmul 内部 ensure_resident 惰性上传

        gpu::gpu_buffer output_slice = backend_ref.create_buffer(out_size);

        if (auto r = backend_ref.run_matmul(1, out_size, in_size,
                                           input_slice, gpu_data.weights, output_slice);
            !r.ok()) {
            print(MES::_war, "<AI_NET_DENSE> GPU矩阵乘法失败，回退到CPU: " + r.error_string());
            forward_cpu(batch_input, batch_size);
            return;
        }

        gpu::gpu_buffer* current = &output_slice;
        gpu::gpu_buffer bias_add_result;
        gpu::gpu_buffer activated;

        if (use_bias) {
            bias_add_result = backend_ref.create_buffer(out_size);
            if (auto r = backend_ref.run_elementwise_add(out_size, output_slice, gpu_data.bias, bias_add_result);
                !r.ok()) {
                print(MES::_war, "<AI_NET_DENSE> GPU偏置相加失败，回退到CPU: " + r.error_string());
                forward_cpu(batch_input, batch_size);
                return;
            }
            // 偏置结果为 device_only，直接作为下一算子输入（零传输）
            current = &bias_add_result;
        }

        if (apply_activation) {
            activated = backend_ref.create_buffer(out_size);
            if (auto r = backend_ref.run_activation(out_size, *current, activated, static_cast<int>(act_type));
                !r.ok()) {
                print(MES::_war, "<AI_NET_DENSE> GPU激活函数失败，回退到CPU: " + r.error_string());
                forward_cpu(batch_input, batch_size);
                return;
            }
            current = &activated;
        }

        // 链尾边界：仅此处回读一次
        if (auto r = backend_ref.sync_to_host(*current); !r.ok()) {
            print(MES::_war, "<AI_NET_DENSE> 回读输出失败，回退到CPU: " + r.error_string());
            forward_cpu(batch_input, batch_size);
            return;
        }

        std::copy(current->host_data.begin(), current->host_data.end(),
                 output.begin() + b * out_size);
        std::copy(current->host_data.begin(), current->host_data.end(),
                 pre_activation.begin() + b * out_size);
    }
}
#else
// 无GPU后端时的占位实现
void dense_layer::forward_gpu(const core::aligned_vector<float>& batch_input, int batch_size) {
    forward_cpu(batch_input, batch_size);
}
#endif

void dense_layer::backward(const core::aligned_vector<float>& dout, core::aligned_vector<float>* din, int batch_size, bool accumulated_gradient) {
    assert(static_cast<int>(weights.size()) == in_size * out_size &&
           "dense backward: weights.size() != in_size * out_size");
    assert(static_cast<int>(dw.size()) == in_size * out_size &&
           "dense backward: dw.size() != in_size * out_size");
    assert(static_cast<int>(input.size()) == batch_size * in_size &&
           "dense backward: input.size() != batch_size * in_size (forward 未调用?)");
    assert(static_cast<int>(dout.size()) == batch_size * out_size &&
           "dense backward: dout.size() != batch_size * out_size");
    // 清除或保留梯度
    if (!accumulated_gradient) {
        std::fill(dw.begin(), dw.end(), 0.0f);
        std::fill(db.begin(), db.end(), 0.0f);
    }

    if (din) {
        din->resize(batch_size * in_size);
        if (!accumulated_gradient) {
            std::fill(din->begin(), din->end(), 0.0f);
        }
    }

    for (int b = 0; b < batch_size; ++b) {
        const float* x = &input[b * in_size];
        const float* dout_b = &dout[b * out_size];
        float* din_b = din ? &(*din)[b * in_size] : nullptr;

        for (int j = 0; j < out_size; ++j) {
            float delta = dout_b[j];
            if (apply_activation) {
                delta *= core::activate_der(output[b * out_size + j], act_type);
            }

            db[j] += delta;

            for (int i = 0; i < in_size; ++i) {
                dw[i * out_size + j] += x[i] * delta;
                if (din_b) {
                    din_b[i] += delta * weights[i * out_size + j];
                }
            }
        }
    }
}

void dense_layer::init_weights(std::function<float(int, int)> initializer) {
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_real_distribution<float> dist(-1.0f, 1.0f);

    float scale = initializer ? initializer(in_size, out_size)
                              : std::sqrt(2.0f / static_cast<float>(in_size));

    for (auto& w : weights) {
        w = dist(gen) * scale;
    }
    if (use_bias) {
        std::fill(bias.begin(), bias.end(), 0.0f);
    }
}

int dense_layer::param_count() const {
    int count = in_size * out_size;
    if (use_bias) count += out_size;
    return count;
}

std::string dense_layer::to_json() const {
    nlohmann::json j;
    j["type"] = "dense";
    j["in_size"] = in_size;
    j["out_size"] = out_size;
    j["use_bias"] = use_bias;
    j["act_type"] = static_cast<int>(act_type);
    j["apply_activation"] = apply_activation;
    j["weights"] = weights;
    if (use_bias) {
        j["bias"] = bias;
    }
    return j.dump(4);
}

result<void> dense_layer::from_json(const std::string& json_str) {
    try {
        nlohmann::json j = nlohmann::json::parse(json_str);

        if (j.contains("in_size")) in_size = j["in_size"];
        if (j.contains("out_size")) out_size = j["out_size"];
        if (j.contains("use_bias")) use_bias = j["use_bias"];
        if (j.contains("act_type")) act_type = static_cast<core::activate_type>(j["act_type"]);
        if (j.contains("apply_activation")) apply_activation = j["apply_activation"];

        if (j.contains("weights")) {
            std::vector<float> temp_weights = j["weights"].get<std::vector<float>>();
            weights.assign(temp_weights.begin(), temp_weights.end());
        }
        if (use_bias && j.contains("bias")) {
            std::vector<float> temp_bias = j["bias"].get<std::vector<float>>();
            bias.assign(temp_bias.begin(), temp_bias.end());
        }

        if (static_cast<int>(weights.size()) != in_size * out_size) {
            print(MES::_err, "<AI_NET_DENSE> 权重大小不匹配");
            return result<void>::failure(
                network_error::dimension_mismatch, "权重大小不匹配");
        }

        dw.resize(in_size * out_size, 0.0f);
        db.resize(out_size, 0.0f);
        return result<void>::success();
    }
    catch (const std::exception& e) {
        print(MES::_err, "<AI_NET_DENSE> 反序列化失败: " + std::string(e.what()));
        return result<void>::failure(
            network_error::serialization_error, std::string("反序列化失败: ") + e.what());
    }
}

}
}
}
