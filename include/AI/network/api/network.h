// network.h - 统一网络类 AI::network
// 仿照PyTorch/Keras风格的主接口
//
// 功能：
// - 统一的训练/推理API
// - 支持原生网络和黑盒兼容网络
// - 模型生命周期管理
// - 链式API设计
//
// 使用示例：
//   auto model = AI::network::create("mlp")
//       .layers({784, 256, 128, 10})
//       .activation("relu")
//       .optimizer("adam")
//       .build();
//   
//   model.fit(train_data, train_labels, epochs=10);
//   auto result = model.predict(test_data);

#pragma once

#include "network_base.h"
#include "message/print.hpp"
#include "trainer.h"
#include "inference.h"
#include "data_loader.h"
#include "model_io.h"
#include "metrics.h"

#include "../models/ann_network.h"
#include "../core/activate.h"
#include "../core/loss.h"

#include <memory>
#include <vector>
#include <string>
#include <functional>
#include <map>

namespace AI {
namespace network {

// 网络构建器（链式API）
class network_builder {
public:
    network_builder() = default;
    
    // 设置网络名称
    network_builder& name(const std::string& n) {
        name_ = n;
        return *this;
    }
    
    // 设置层结构
    network_builder& layers(const std::vector<int>& layer_sizes) {
        layer_sizes_ = layer_sizes;
        return *this;
    }
    
    // 添加单层
    network_builder& add_layer(int in_size, int out_size) {
        layer_sizes_.push_back(in_size);
        if (layer_sizes_.size() == 1) {
            layer_sizes_.push_back(out_size);
        } else {
            layer_sizes_.back() = out_size;
        }
        return *this;
    }
    
    // 设置激活函数
    network_builder& activation(const std::string& act) {
        activation_ = act;
        return *this;
    }
    
    // 设置优化器
    network_builder& optimizer(const std::string& opt) {
        optimizer_ = opt;
        return *this;
    }
    
    // 设置学习率
    network_builder& learning_rate(float lr) {
        learning_rate_ = lr;
        return *this;
    }
    
    // 设置损失函数
    network_builder& loss(const std::string& loss_fn) {
        loss_fn_ = loss_fn;
        return *this;
    }
    
    // 设置设备
    network_builder& device(device_type dev) {
        device_ = dev;
        return *this;
    }
    
    // 设置输入形状
    network_builder& input_shape(const std::vector<int>& shape) {
        input_shape_ = shape;
        return *this;
    }
    
    // 设置网络类型
    network_builder& type(network_type t) {
        network_type_ = t;
        return *this;
    }
    
    // 构建网络
    std::unique_ptr<models::ann_network> build() {
        auto net = std::make_unique<models::ann_network>();
        
        // 设置优化器
        if (optimizer_ == "sgd") {
            net->set_optimizer(models::ann_network::_SGD);
        } else if (optimizer_ == "momentum") {
            net->set_optimizer(models::ann_network::_MOMENTUM);
        } else if (optimizer_ == "adam") {
            net->set_optimizer(models::ann_network::_ADAM);
        }
        
        // 添加层
        core::activate_type act = parse_activation(activation_);
        for (size_t i = 0; i + 1 < layer_sizes_.size(); ++i) {
            net->add_layer(layer_sizes_[i], layer_sizes_[i + 1], act);
        }
        
        // 初始化权重
        net->init_weights();
        
        return net;
    }
    
private:
    std::string name_ = "network";
    std::vector<int> layer_sizes_;
    std::string activation_ = "relu";
    std::string optimizer_ = "adam";
    std::string loss_fn_ = "mse";
    float learning_rate_ = 0.001f;
    device_type device_ = device_type::CPU;
    std::vector<int> input_shape_;
    network_type network_type_ = network_type::NATIVE;
    
    core::activate_type parse_activation(const std::string& act) {
        if (act == "relu") return core::_RELU;
        if (act == "sigmoid") return core::_SIGMOID;
        if (act == "tanh") return core::_TANH;
        if (act == "leaky_relu") return core::_LEAKY_RELU;
        if (act == "linear") return core::_LINEAR;
        return core::_RELU;
    }
};

// 统一网络类（主接口）
class network {
public:
    // ========== 构造函数 ==========
    
    // 默认构造
    network() : state_(network_state::CREATED) {}
    
    // 从构建器构造
    explicit network(std::unique_ptr<models::ann_network> impl)
        : impl_(std::move(impl)), state_(network_state::INITIALIZED) {}
    
    // 从配置构造
    static network from_config(const std::map<std::string, std::string>& config) {
        network_builder builder;
        
        if (config.count("name")) builder.name(config.at("name"));
        if (config.count("activation")) builder.activation(config.at("activation"));
        if (config.count("optimizer")) builder.optimizer(config.at("optimizer"));
        if (config.count("learning_rate")) 
            builder.learning_rate(std::stof(config.at("learning_rate")));
        
        return network(builder.build());
    }
    
    // ========== 静态工厂方法 ==========
    
    // 创建网络（链式API）
    static network_builder create(const std::string& type = "mlp") {
        return network_builder().name(type);
    }
    
    // 创建MLP网络
    static network mlp(const std::vector<int>& layers, 
                       const std::string& activation = "relu",
                       const std::string& optimizer = "adam") {
        return network(network_builder()
            .name("mlp")
            .layers(layers)
            .activation(activation)
            .optimizer(optimizer)
            .build());
    }
    
    // 从文件加载
    static network load(const std::string& path) {
        network net;
        net.impl_ = std::make_unique<models::ann_network>();
        if (net.impl_->load_model(path)) {
            net.state_ = network_state::INITIALIZED;
        }
        return net;
    }
    
    // ========== 训练接口（仿Keras fit） ==========
    
    // 简化训练
    train_result fit(
        const std::vector<std::vector<float>>& inputs,
        const std::vector<std::vector<float>>& targets,
        int epochs = 10,
        float learning_rate = 0.001f,
        int batch_size = 32
    ) {
        api::training_config config;
        config.epochs = epochs;
        config.learning_rate = learning_rate;
        config.batch_size = batch_size;
        
        return fit(inputs, targets, config);
    }
    
    // 完整训练（带配置）
    train_result fit(
        const std::vector<std::vector<float>>& inputs,
        const std::vector<std::vector<float>>& targets,
        const api::training_config& config
    ) {
        train_result result;
        
        if (!impl_) {
            result.error_message = "网络未初始化";
            return result;
        }
        
        state_ = network_state::TRAINING;
        auto start_time = std::chrono::high_resolution_clock::now();
        
        // 创建数据加载器
        auto dataset = std::make_shared<api::memory_dataset>(inputs, targets);
        api::data_loader_config dl_config;
        dl_config.batch_size = config.batch_size;
        dl_config.shuffle = true;
        dl_config.random_seed = config.random_seed;
        
        api::data_loader loader(dataset, dl_config);
        
        // 训练循环
        float current_lr = config.learning_rate;
        
        for (int epoch = 0; epoch < config.epochs; ++epoch) {
            loader.reset();
            float epoch_loss = 0.0f;
            int batch_count = 0;
            
            for (const auto& batch : loader) {
                // 前向传播
                auto flat_inputs = batch.flatten_inputs();
                auto output = impl_->forward(flat_inputs, 
                    static_cast<int>(batch.size()));
                
                // 计算损失
                auto flat_targets = batch.flatten_targets();
                std::vector<float> loss_grad(output.size());
                for (size_t i = 0; i < output.size(); ++i) {
                    float diff = output[i] - flat_targets[i];
                    loss_grad[i] = 2.0f * diff / batch.size();
                    epoch_loss += diff * diff;
                }
                epoch_loss /= batch.size();
                
                // 反向传播
                impl_->backward(loss_grad, static_cast<int>(batch.size()));
                
                // 更新权重
                impl_->update_weights(current_lr);
                
                ++batch_count;
            }
            
            epoch_loss /= batch_count;
            result.loss_history.push_back(epoch_loss);
            
            // 打印进度
            if (config.verbose && (epoch + 1) % config.log_freq == 0) {
                print(MES::_inf, "Epoch " + std::to_string(epoch + 1) + "/" + std::to_string(config.epochs)
                         + " - loss: " + std::to_string(epoch_loss));
            }
            
            result.epochs_completed = epoch + 1;
        }
        
        auto end_time = std::chrono::high_resolution_clock::now();
        result.total_time_seconds = std::chrono::duration<float>(
            end_time - start_time).count();
        result.final_loss = result.loss_history.back();
        result.success = true;
        
        state_ = network_state::TRAINED;
        return result;
    }
    
    // 带验证集的训练
    train_result fit(
        const std::vector<std::vector<float>>& train_inputs,
        const std::vector<std::vector<float>>& train_targets,
        const std::vector<std::vector<float>>& val_inputs,
        const std::vector<std::vector<float>>& val_targets,
        const api::training_config& config
    ) {
        // 简化实现：先训练，再验证
        auto result = fit(train_inputs, train_targets, config);
        
        // 计算验证损失
        if (!val_inputs.empty()) {
            float val_loss = 0.0f;
            for (size_t i = 0; i < val_inputs.size(); ++i) {
                auto pred = impl_->forward(val_inputs[i], 1);
                for (size_t j = 0; j < pred.size(); ++j) {
                    float diff = pred[j] - val_targets[i][j];
                    val_loss += diff * diff;
                }
            }
            result.final_accuracy = val_loss / val_inputs.size();
        }
        
        return result;
    }
    
    // ========== 推理接口（仿Keras predict） ==========
    
    // 单次预测
    std::vector<float> predict(const std::vector<float>& input) {
        if (!impl_) return {};
        state_ = network_state::INFERRING;
        auto result = impl_->forward(input, 1);
        state_ = network_state::TRAINED;
        return result;
    }
    
    // 批量预测
    std::vector<std::vector<float>> predict(
        const std::vector<std::vector<float>>& inputs
    ) {
        if (!impl_) return {};
        
        std::vector<std::vector<float>> results;
        results.reserve(inputs.size());
        
        state_ = network_state::INFERRING;
        
        // 批量处理
        for (const auto& input : inputs) {
            results.push_back(impl_->forward(input, 1));
        }
        
        state_ = network_state::TRAINED;
        return results;
    }
    
    // 带推理配置的预测
    inference_result predict(
        const std::vector<float>& input,
        const api::inference_config& config
    ) {
        inference_result result;
        
        if (!impl_) {
            result.error_message = "网络未初始化";
            return result;
        }
        
        auto start = std::chrono::high_resolution_clock::now();
        
        // 预处理
        std::vector<float> processed = input;
        if (config.preprocess.normalize) {
            for (auto& val : processed) {
                val = (val - config.preprocess.mean) / config.preprocess.std;
            }
        }
        
        // 推理
        result.output = impl_->forward(processed, 1);
        
        // 后处理
        if (config.postprocess.format == api::output_format::SOFTMAX) {
            result.output = apply_softmax(result.output);
        }
        
        auto end = std::chrono::high_resolution_clock::now();
        result.inference_time_ms = std::chrono::duration<float, std::milli>(
            end - start).count();
        result.success = true;
        
        return result;
    }
    
    // ========== 评估接口 ==========
    
    // 评估模型
    std::map<std::string, float> evaluate(
        const std::vector<std::vector<float>>& inputs,
        const std::vector<std::vector<float>>& targets
    ) {
        std::map<std::string, float> metrics;
        
        if (!impl_) return metrics;
        
        // 计算损失和准确率
        float total_loss = 0.0f;
        int correct = 0;
        
        auto predictions = predict(inputs);
        
        for (size_t i = 0; i < predictions.size(); ++i) {
            // MSE损失
            for (size_t j = 0; j < predictions[i].size(); ++j) {
                float diff = predictions[i][j] - targets[i][j];
                total_loss += diff * diff;
            }
            
            // 准确率（分类任务）
            int pred_class = argmax(predictions[i]);
            int target_class = argmax(targets[i]);
            if (pred_class == target_class) ++correct;
        }
        
        metrics["loss"] = total_loss / (inputs.size() * predictions[0].size());
        metrics["accuracy"] = static_cast<float>(correct) / inputs.size();
        
        return metrics;
    }
    
    // ========== 模型持久化 ==========
    
    // 保存模型
    bool save(const std::string& path) {
        if (!impl_) return false;
        return impl_->save_model(path);
    }
    
    // 加载模型
    bool load_model(const std::string& path) {
        if (!impl_) {
            impl_ = std::make_unique<models::ann_network>();
        }
        
        if (impl_->load_model(path)) {
            state_ = network_state::INITIALIZED;
            return true;
        }
        return false;
    }
    
    // ========== 网络信息 ==========
    
    // 打印网络结构
    void summary() const {
        if (impl_) {
            impl_->print_structure();
        }
    }
    
    // 获取参数数量
    size_t count_params() const {
        if (impl_) {
            return impl_->get_total_params();
        }
        return 0;
    }
    
    // 获取层数
    int num_layers() const {
        if (impl_) {
            return impl_->get_layer_count();
        }
        return 0;
    }
    
    // 获取状态
    network_state get_state() const {
        return state_;
    }
    
    // 是否已初始化
    bool is_initialized() const {
        return impl_ != nullptr;
    }
    
    // ========== 运算符重载 ==========
    
    // 函数调用运算符（推理）
    std::vector<float> operator()(const std::vector<float>& input) {
        return predict(input);
    }
    
private:
    std::unique_ptr<models::ann_network> impl_;
    network_state state_;
    
    // Softmax
    std::vector<float> apply_softmax(const std::vector<float>& input) {
        std::vector<float> output(input.size());
        
        float max_val = *std::max_element(input.begin(), input.end());
        float sum = 0.0f;
        
        for (size_t i = 0; i < input.size(); ++i) {
            output[i] = std::exp(input[i] - max_val);
            sum += output[i];
        }
        
        for (auto& val : output) {
            val /= sum;
        }
        
        return output;
    }
    
    // Argmax
    int argmax(const std::vector<float>& v) {
        return static_cast<int>(std::distance(v.begin(),
            std::max_element(v.begin(), v.end())));
    }
};

// ========== 便捷函数 ==========

// 创建MLP网络
inline network create_mlp(const std::vector<int>& layers) {
    return network::mlp(layers);
}

// 加载模型
inline network load_model(const std::string& path) {
    return network::load(path);
}

} // namespace network
} // namespace AI
