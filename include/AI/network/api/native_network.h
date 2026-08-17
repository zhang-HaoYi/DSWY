// native_network.h - 原生网络适配器
// 将ann_network包装为network_base接口，使network类可以继承network_base
//
// 功能：
// - 继承network_base，实现所有纯虚函数
// - 包装models::ann_network，作为NATIVE类型的实现
// - 支持多种损失函数（不硬编码MSE）
// - 集成core::optimizer优化器系统

#pragma once

#include "network_base.h"
#include "../models/ann_network.h"
#include "../core/loss.h"
#include "../core/optimizer.h"
#include "../core/aligned_allocator.h"
#include "message/print.hpp"

#include <memory>
#include <vector>
#include <string>
#include <chrono>
#include <cmath>
#include <functional>
#include <cassert>

namespace AI {
namespace network {

template<typename T> using aligned_vector = AI::network::core::aligned_vector<T>;

// 损失函数类型
enum class loss_type {
    MSE,
    CROSS_ENTROPY,
    BINARY_CROSS_ENTROPY,
    MAE,
    HUBER
};

// 原生网络适配器 — 将ann_network包装为network_base接口
class native_network : public network_base {
public:
    explicit native_network(std::unique_ptr<models::ann_network> model)
        : model_(std::move(model)) {}
    
    // 默认构造（供 REGISTER_NETWORK 工厂使用）
    native_network()
        : model_(std::make_unique<models::ann_network>()) {}

    ~native_network() override = default;

    // ========== 生命周期管理 ==========

    result<void> initialize() override {
        if (!model_) {
            return result<void>::failure(
                network_error::not_initialized, "网络未初始化");
        }
        if (model_->get_layer_count() == 0) {
            return result<void>::failure(
                network_error::invalid_dimension, "网络为空");
        }
        model_->init_weights();
        state_ = network_state::INITIALIZED;
        return result<void>::success();
    }

    void reset() override {
        if (model_) {
            model_->init_weights();
        }
        state_ = network_state::CREATED;
    }

    network_info get_info() const override {
        network_info info;
        info.name = "native_network";
        info.version = "1.0";
        info.type = network_type::NATIVE;
        info.state = state_;
        info.device = device_;
        info.total_params = model_ ? model_->get_total_params() : 0;
        info.trainable_params = info.total_params;
        return info;
    }

    network_type get_type() const override { return network_type::NATIVE; }

    network_state get_state() const override { return state_; }

    void set_device(device_type device) override {
        device_ = device;
    }

    // ========== 输入输出规格 ==========

    tensor_spec get_input_spec() const override {
        tensor_spec spec;
        if (model_ && model_->get_layer_count() > 0) {
            // 取第一层的输入维度
            // 由于ann_network不直接暴露layer，这里只能返回基本规格
            spec.shape = {1, 0};  // 实际维度需要在构建时设置
        }
        spec.dtype = "float32";
        spec.name = "input";
        return spec;
    }

    tensor_spec get_output_spec() const override {
        tensor_spec spec;
        if (model_ && model_->get_layer_count() > 0) {
            spec.shape = {1, 0};
        }
        spec.dtype = "float32";
        spec.name = "output";
        return spec;
    }

    // ========== 训练接口 ==========

    train_result train(
        const std::vector<std::vector<float>>& inputs,
        const std::vector<std::vector<float>>& targets,
        int epochs,
        float learning_rate
    ) override {
        // 使用简化配置调用完整版训练
        return train(inputs, targets, {}, {}, epochs, learning_rate, 32, nullptr, nullptr);
    }

    train_result train(
        const std::vector<std::vector<float>>& train_inputs,
        const std::vector<std::vector<float>>& train_targets,
        const std::vector<std::vector<float>>& val_inputs,
        const std::vector<std::vector<float>>& val_targets,
        int epochs,
        float learning_rate,
        int batch_size,
        epoch_callback on_epoch_end,
        batch_callback on_batch_end
    ) override {
        train_result result;

        if (!model_) {
            result.error_message = "网络未初始化";
            return result;
        }

        state_ = network_state::TRAINING;
        auto start_time = std::chrono::high_resolution_clock::now();

        int num_samples = static_cast<int>(train_inputs.size());
        int input_dim = static_cast<int>(train_inputs[0].size());
        int output_dim = static_cast<int>(train_targets[0].size());

        for (int epoch = 0; epoch < epochs; ++epoch) {
            float epoch_loss = 0.0f;
            int batch_count = 0;

            // 按batch_size分批训练
            for (int start = 0; start < num_samples; start += batch_size) {
                int end = std::min(start + batch_size, num_samples);
                int current_batch_size = end - start;

                // 构建批次数据（展平）
                aligned_vector<float> batch_input(current_batch_size * input_dim);
                aligned_vector<float> batch_target(current_batch_size * output_dim);

                for (int i = start; i < end; ++i) {
                    assert(static_cast<int>(train_inputs[i].size()) == input_dim &&
                           "native train: train_inputs[i].size() != input_dim");
                    assert(static_cast<int>(train_targets[i].size()) == output_dim &&
                           "native train: train_targets[i].size() != output_dim");
                    std::copy(train_inputs[i].begin(), train_inputs[i].end(),
                              batch_input.begin() + (i - start) * input_dim);
                    std::copy(train_targets[i].begin(), train_targets[i].end(),
                              batch_target.begin() + (i - start) * output_dim);
                }

                // 前向传播
                int batch_idx = start / batch_size + 1;
                print(MES::_log, "[前向传播] batch {}/{} 开始, batch_size={}",
                      batch_idx, (num_samples + batch_size - 1) / batch_size, current_batch_size);
                auto output = model_->forward(batch_input, current_batch_size);
                print(MES::_log, "[前向传播] batch {}/{} 完成, output_size={}",
                      batch_idx, (num_samples + batch_size - 1) / batch_size, output.size());

                // 计算损失和梯度（根据损失函数类型）
                aligned_vector<float> loss_grad(output.size());
                float batch_loss = 0.0f;

                switch (loss_type_) {
                    case loss_type::MSE: {
                        auto grad = core::loss::mse_grad(output, batch_target);
                        loss_grad = grad;
                        batch_loss = core::loss::mse(output, batch_target);
                        break;
                    }
                    case loss_type::CROSS_ENTROPY: {
                        auto grad = core::loss::cross_entropy_grad(output, batch_target);
                        loss_grad = grad;
                        batch_loss = core::loss::cross_entropy(output, batch_target);
                        break;
                    }
                    case loss_type::BINARY_CROSS_ENTROPY: {
                        auto grad = core::loss::binary_cross_entropy_grad(output, batch_target);
                        loss_grad = grad;
                        batch_loss = core::loss::binary_cross_entropy(output, batch_target);
                        break;
                    }
                    case loss_type::MAE: {
                        auto grad = core::loss::mae_grad(output, batch_target);
                        loss_grad = grad;
                        batch_loss = core::loss::mae(output, batch_target);
                        break;
                    }
                    case loss_type::HUBER: {
                        auto grad = core::loss::huber_loss_grad(output, batch_target);
                        loss_grad = grad;
                        batch_loss = core::loss::huber_loss(output, batch_target);
                        break;
                    }
                }

                epoch_loss += batch_loss;

                // 反向传播
                print(MES::_log, "[反向传播] batch {}/{} 开始",
                      batch_idx, (num_samples + batch_size - 1) / batch_size);
                model_->backward(loss_grad, current_batch_size);
                print(MES::_log, "[反向传播] batch {}/{} 完成",
                      batch_idx, (num_samples + batch_size - 1) / batch_size);

                // 更新权重（使用core优化器或旧式优化器）
                if (use_core_optimizer_) {
                    model_->update_weights_core(learning_rate);
                } else {
                    model_->update_weights(learning_rate);
                }

                if (on_batch_end) {
                    on_batch_end(batch_count, (num_samples + batch_size - 1) / batch_size, batch_loss);
                }

                ++batch_count;
            }

            epoch_loss /= batch_count;
            result.loss_history.push_back(epoch_loss);

            // 验证损失
            float val_loss = -1.0f;
            float val_acc = -1.0f;
            if (!val_inputs.empty()) {
                val_loss = 0.0f;
                for (size_t i = 0; i < val_inputs.size(); ++i) {
                    aligned_vector<float> aligned_val(val_inputs[i].begin(), val_inputs[i].end());
                    auto pred = model_->forward(aligned_val, 1);
                    for (size_t j = 0; j < pred.size(); ++j) {
                        float diff = pred[j] - val_targets[i][j];
                        val_loss += diff * diff;
                    }
                }
                val_loss /= val_inputs.size();
            }

            if (on_epoch_end) {
                on_epoch_end(epoch, epoch_loss, val_loss >= 0 ? val_loss : epoch_loss);
            }

            result.epochs_completed = epoch + 1;
        }

        auto end_time = std::chrono::high_resolution_clock::now();
        result.total_time_seconds = std::chrono::duration<float>(end_time - start_time).count();
        result.final_loss = result.loss_history.empty() ? 0.0f : result.loss_history.back();
        result.success = true;

        state_ = network_state::TRAINED;
        return result;
    }

    // ========== 推理接口 ==========

    inference_result predict(const std::vector<float>& input) override {
        inference_result result;
        if (!model_) {
            result.error_message = "网络未初始化";
            return result;
        }

        state_ = network_state::INFERRING;
        auto start = std::chrono::high_resolution_clock::now();
        aligned_vector<float> aligned_input(input.begin(), input.end());
        auto aligned_output = model_->forward(aligned_input, 1);
        result.output.assign(aligned_output.begin(), aligned_output.end());
        auto end = std::chrono::high_resolution_clock::now();
        result.inference_time_ms = std::chrono::duration<float, std::milli>(end - start).count();
        result.success = true;
        state_ = network_state::TRAINED;
        return result;
    }

    batch_inference_result predict_batch(
        const std::vector<std::vector<float>>& inputs
    ) override {
        batch_inference_result result;
        if (!model_) {
            result.error_message = "网络未初始化";
            return result;
        }

        state_ = network_state::INFERRING;
        auto start = std::chrono::high_resolution_clock::now();

        result.outputs.reserve(inputs.size());
        for (const auto& input : inputs) {
            aligned_vector<float> aligned_input(input.begin(), input.end());
            auto aligned_output = model_->forward(aligned_input, 1);
            result.outputs.emplace_back(aligned_output.begin(), aligned_output.end());
        }

        auto end = std::chrono::high_resolution_clock::now();
        result.total_time_ms = std::chrono::duration<float, std::milli>(end - start).count();
        result.avg_time_ms = inputs.empty() ? 0.0f : result.total_time_ms / inputs.size();
        result.batch_size = static_cast<int>(inputs.size());
        result.success = true;

        state_ = network_state::TRAINED;
        return result;
    }

    // ========== 模型持久化 ==========

    result<void> save(const std::string& path) override {
        if (!model_) {
            return result<void>::failure(
                network_error::not_initialized, "网络未初始化");
        }
        return model_->save_model(path);
    }

    result<void> load(const std::string& path) override {
        if (!model_) {
            model_ = std::make_unique<models::ann_network>();
        }
        auto res = model_->load_model(path);
        if (res.ok()) {
            state_ = network_state::INITIALIZED;
        }
        return res;
    }

    // ========== 参数访问 ==========

    std::vector<float> get_parameters() const override {
        // ann_network不直接暴露参数，这里返回空
        return {};
    }

    void set_parameters(const std::vector<float>&) override {
        // ann_network不直接暴露参数
    }

    size_t get_parameter_count() const override {
        return model_ ? model_->get_total_params() : 0;
    }

    // ========== 辅助功能 ==========

    void summary() const override {
        if (model_) {
            model_->print_structure();
        }
    }

    result<void> validate_input(const std::vector<float>& input) const override {
        if (!model_ || model_->get_layer_count() == 0) {
            return result<void>::failure(
                network_error::not_initialized, "网络未初始化");
        }
        if (input.empty()) {
            return result<void>::failure(
                network_error::invalid_argument, "输入为空");
        }
        return result<void>::success();
    }

    std::vector<std::string> get_layer_names() const override {
        std::vector<std::string> names;
        for (int i = 0; i < (model_ ? model_->get_layer_count() : 0); ++i) {
            names.push_back("Layer_" + std::to_string(i));
        }
        return names;
    }

    // ========== 扩展接口 ==========

    // 设置损失函数类型
    void set_loss_type(loss_type type) { loss_type_ = type; }

    // 设置是否使用core优化器
    void set_use_core_optimizer(bool use) { use_core_optimizer_ = use; }

    // 获取底层模型
    models::ann_network* get_model() { return model_.get(); }
    const models::ann_network* get_model() const { return model_.get(); }

private:
    std::unique_ptr<models::ann_network> model_;
    network_state state_ = network_state::CREATED;
    device_type device_ = device_type::CPU;
    loss_type loss_type_ = loss_type::MSE;
    bool use_core_optimizer_ = false;
};

// 注册原生网络到工厂
REGISTER_NETWORK(mlp, native_network);

} // namespace network
} // namespace AI