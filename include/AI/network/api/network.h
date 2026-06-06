// network.h - 统一网络类 AI::network
// 仿照PyTorch/Keras风格的主接口
//
// 功能：
// - 统一的训练/推理API
// - 继承network_base，支持NATIVE/BLACKBOX/HYBRID网络
// - 模型生命周期管理
// - 链式API设计
// - 训练器/推理器集成
//
// 使用示例：
//   auto model = AI::network::network::create("mlp")
//       .layers({784, 256, 128, 10})
//       .activation("relu")
//       .optimizer("adam")
//       .build();
//   
//   model.fit(train_data, train_labels, epochs=10);
//   auto result = model.predict(test_data);

#pragma once

#include "network_base.h"
#include "native_network.h"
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

// 前向声明 network（解决循环依赖）
class network;

// 网络构建器（链式API）
class network_builder {
public:
    network_builder() = default;
    
    network_builder& name(const std::string& n) { name_ = n; return *this; }
    network_builder& layers(const std::vector<int>& layer_sizes) { layer_sizes_ = layer_sizes; return *this; }
    
    network_builder& add_layer(int in_size, int out_size) {
        layer_sizes_.push_back(in_size);
        if (layer_sizes_.size() == 1) {
            layer_sizes_.push_back(out_size);
        } else {
            layer_sizes_.back() = out_size;
        }
        return *this;
    }
    
    network_builder& activation(const std::string& act) { activation_ = act; return *this; }
    network_builder& optimizer(const std::string& opt) { optimizer_ = opt; return *this; }
    network_builder& learning_rate(float lr) { learning_rate_ = lr; return *this; }
    network_builder& loss(const std::string& loss_fn) { loss_fn_ = loss_fn; return *this; }
    network_builder& device(device_type dev) { device_ = dev; return *this; }
    network_builder& input_shape(const std::vector<int>& shape) { input_shape_ = shape; return *this; }
    network_builder& type(network_type t) { network_type_ = t; return *this; }
    network_builder& loss_fn(const std::string& loss) { loss_fn_ = loss; return *this; }
    
    // 构建网络 — 声明（在network定义后实现）
    network build();
    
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

    loss_type parse_loss(const std::string& loss) {
        if (loss == "mse") return loss_type::MSE;
        if (loss == "cross_entropy") return loss_type::CROSS_ENTROPY;
        if (loss == "binary_cross_entropy") return loss_type::BINARY_CROSS_ENTROPY;
        if (loss == "mae") return loss_type::MAE;
        if (loss == "huber") return loss_type::HUBER;
        return loss_type::MSE;
    }
};

// ========== 统一网络类（主接口）声明 ==========

class network : public network_base {
public:
    // 构造函数
    network();
    explicit network(std::unique_ptr<network_base> impl);
    
    // 从配置构造
    static network from_config(const std::map<std::string, std::string>& config);
    
    // 静态工厂方法
    static network_builder create(const std::string& type = "mlp");
    static network mlp(const std::vector<int>& layers,
                       const std::string& activation = "relu",
                       const std::string& optimizer = "adam");
    static network load_from_file(const std::string& path);
    
    // network_base 接口实现
    bool initialize() override;
    void reset() override;
    network_info get_info() const override;
    network_type get_type() const override;
    network_state get_state() const override;
    void set_device(device_type device) override;
    tensor_spec get_input_spec() const override;
    tensor_spec get_output_spec() const override;
    
    train_result train(
        const std::vector<std::vector<float>>& inputs,
        const std::vector<std::vector<float>>& targets,
        int epochs,
        float learning_rate
    ) override;
    
    train_result train(
        const std::vector<std::vector<float>>& train_inputs,
        const std::vector<std::vector<float>>& train_targets,
        const std::vector<std::vector<float>>& val_inputs,
        const std::vector<std::vector<float>>& val_targets,
        int epochs,
        float learning_rate,
        int batch_size,
        epoch_callback on_epoch_end = nullptr,
        batch_callback on_batch_end = nullptr
    ) override;
    
    inference_result predict(const std::vector<float>& input) override;
    batch_inference_result predict_batch(const std::vector<std::vector<float>>& inputs) override;
    bool save(const std::string& path) override;
    bool load(const std::string& path) override;
    std::vector<float> get_parameters() const override;
    void set_parameters(const std::vector<float>& params) override;
    size_t get_parameter_count() const override;
    void summary() const override;
    bool validate_input(const std::vector<float>& input) const override;
    std::vector<std::string> get_layer_names() const override;
    
    // 训练接口（仿Keras fit）
    train_result fit(
        const std::vector<std::vector<float>>& inputs,
        const std::vector<std::vector<float>>& targets,
        int epochs = 10,
        float learning_rate = 0.001f,
        int batch_size = 32
    );
    
    train_result fit(
        const std::vector<std::vector<float>>& inputs,
        const std::vector<std::vector<float>>& targets,
        const api::training_config& config
    );
    
    train_result fit(
        const std::vector<std::vector<float>>& train_inputs,
        const std::vector<std::vector<float>>& train_targets,
        const std::vector<std::vector<float>>& val_inputs,
        const std::vector<std::vector<float>>& val_targets,
        const api::training_config& config
    );
    
    // 便捷接口
    std::vector<float> operator()(const std::vector<float>& input);
    
    // 训练器集成
    void set_trainer(std::unique_ptr<api::trainer> trainer);
    api::training_history get_history() const;
    
    // 推理器集成
    void set_inference_config(const api::inference_config& config);
    
    // 设备管理
    void to(device_type device);
    device_type device() const;
    
    // 获取底层实现
    template<typename T>
    T* get_impl() { return dynamic_cast<T*>(impl_.get()); }
    
    template<typename T>
    const T* get_impl() const { return dynamic_cast<const T*>(impl_.get()); }
    
    network_base* get_impl_base();
    
private:
    std::unique_ptr<network_base> impl_;
    network_state state_ = network_state::CREATED;
    std::unique_ptr<api::trainer> trainer_;
    api::inference_config inference_config_;
};

// ========== network 成员函数实现（MSVC兼容：类外定义） ==========

inline network::network()
    : state_(network_state::CREATED) {}

inline network::network(std::unique_ptr<network_base> impl)
    : impl_(std::move(impl)), state_(network_state::INITIALIZED) {}

inline network network::from_config(const std::map<std::string, std::string>& config) {
    network_builder builder;
    if (config.count("name")) builder.name(config.at("name"));
    if (config.count("activation")) builder.activation(config.at("activation"));
    if (config.count("optimizer")) builder.optimizer(config.at("optimizer"));
    if (config.count("learning_rate"))
        builder.learning_rate(std::stof(config.at("learning_rate")));
    return builder.build();
}

inline network_builder network::create(const std::string& type) {
    return network_builder().name(type);
}

inline network network::mlp(const std::vector<int>& layers,
                            const std::string& activation,
                            const std::string& optimizer) {
    auto ann_net = std::make_unique<models::ann_network>();
    
    core::activate_type act;
    if (activation == "relu") act = core::_RELU;
    else if (activation == "sigmoid") act = core::_SIGMOID;
    else if (activation == "tanh") act = core::_TANH;
    else if (activation == "leaky_relu") act = core::_LEAKY_RELU;
    else act = core::_RELU;
    
    for (size_t i = 0; i + 1 < layers.size(); ++i) {
        ann_net->add_layer(layers[i], layers[i + 1], act);
    }
    
    if (optimizer == "sgd") ann_net->set_optimizer(models::ann_network::_SGD);
    else if (optimizer == "momentum") ann_net->set_optimizer(models::ann_network::_MOMENTUM);
    else ann_net->set_optimizer(models::ann_network::_ADAM);
    
    ann_net->init_weights();
    auto native = std::make_unique<native_network>(std::move(ann_net));
    return network(std::move(native));
}

inline network network::load_from_file(const std::string& path) {
    auto native = std::make_unique<native_network>(
        std::make_unique<models::ann_network>());
    if (native->load(path)) {
        return network(std::move(native));
    }
    return network();
}

// network_base 接口实现

inline bool network::initialize() {
    if (impl_) return impl_->initialize();
    return false;
}

inline void network::reset() {
    if (impl_) impl_->reset();
    state_ = network_state::CREATED;
}

inline network_info network::get_info() const {
    if (impl_) return impl_->get_info();
    network_info info;
    info.state = state_;
    return info;
}

inline network_type network::get_type() const {
    if (impl_) return impl_->get_type();
    return network_type::NATIVE;
}

inline network_state network::get_state() const { return state_; }

inline void network::set_device(device_type device) {
    if (impl_) impl_->set_device(device);
}

inline tensor_spec network::get_input_spec() const {
    if (impl_) return impl_->get_input_spec();
    return {};
}

inline tensor_spec network::get_output_spec() const {
    if (impl_) return impl_->get_output_spec();
    return {};
}

inline train_result network::train(
    const std::vector<std::vector<float>>& inputs,
    const std::vector<std::vector<float>>& targets,
    int epochs,
    float learning_rate
) {
    if (impl_) return impl_->train(inputs, targets, epochs, learning_rate);
    train_result r;
    r.error_message = "网络未初始化";
    return r;
}

inline train_result network::train(
    const std::vector<std::vector<float>>& train_inputs,
    const std::vector<std::vector<float>>& train_targets,
    const std::vector<std::vector<float>>& val_inputs,
    const std::vector<std::vector<float>>& val_targets,
    int epochs,
    float learning_rate,
    int batch_size,
    epoch_callback on_epoch_end,
    batch_callback on_batch_end
) {
    if (impl_) {
        return impl_->train(train_inputs, train_targets, val_inputs, val_targets,
                           epochs, learning_rate, batch_size, on_epoch_end, on_batch_end);
    }
    train_result r;
    r.error_message = "网络未初始化";
    return r;
}

inline inference_result network::predict(const std::vector<float>& input) {
    if (impl_) return impl_->predict(input);
    inference_result r;
    r.error_message = "网络未初始化";
    return r;
}

inline batch_inference_result network::predict_batch(
    const std::vector<std::vector<float>>& inputs
) {
    if (impl_) return impl_->predict_batch(inputs);
    batch_inference_result r;
    r.error_message = "网络未初始化";
    return r;
}

inline bool network::save(const std::string& path) {
    if (impl_) return impl_->save(path);
    return false;
}

inline bool network::load(const std::string& path) {
    if (!impl_) {
        impl_ = std::make_unique<native_network>(
            std::make_unique<models::ann_network>());
    }
    if (impl_->load(path)) {
        state_ = network_state::INITIALIZED;
        return true;
    }
    return false;
}

inline std::vector<float> network::get_parameters() const {
    if (impl_) return impl_->get_parameters();
    return {};
}

inline void network::set_parameters(const std::vector<float>& params) {
    if (impl_) impl_->set_parameters(params);
}

inline size_t network::get_parameter_count() const {
    if (impl_) return impl_->get_parameter_count();
    return 0;
}

inline void network::summary() const {
    if (impl_) impl_->summary();
}

inline bool network::validate_input(const std::vector<float>& input) const {
    if (impl_) return impl_->validate_input(input);
    return false;
}

inline std::vector<std::string> network::get_layer_names() const {
    if (impl_) return impl_->get_layer_names();
    return {};
}

// 训练接口（仿Keras fit）

inline train_result network::fit(
    const std::vector<std::vector<float>>& inputs,
    const std::vector<std::vector<float>>& targets,
    int epochs,
    float learning_rate,
    int batch_size
) {
    api::training_config config;
    config.epochs = epochs;
    config.learning_rate = learning_rate;
    config.batch_size = batch_size;
    return fit(inputs, targets, config);
}

inline train_result network::fit(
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
    
    // 如果设置了trainer，使用trainer管理训练流程
    if (trainer_) {
        trainer_->on_train_begin();
        
        for (int epoch = 0; epoch < config.epochs; ++epoch) {
            trainer_->on_epoch_begin(epoch);
            loader.reset();
            
            float epoch_loss = 0.0f;
            int batch_count = 0;
            
            for (const auto& batch : loader) {
                auto flat_inputs = batch.flatten_inputs();
                auto flat_targets = batch.flatten_targets();
                
                state_ = network_state::INFERRING;
                auto output = impl_->predict(flat_inputs).output;
                state_ = network_state::TRAINING;
                
                // 使用core::loss计算梯度（默认MSE，未来可配置）
                auto loss_grad = core::loss::mse_grad(output, flat_targets);
                float batch_loss = core::loss::mse(output, flat_targets);
                epoch_loss += batch_loss;
                ++batch_count;
            }
            
            epoch_loss /= batch_count;
            
            auto epoch_result = impl_->train(inputs, targets, 1, config.learning_rate);
            if (!epoch_result.loss_history.empty()) {
                epoch_loss = epoch_result.loss_history.back();
            }
            
            result.loss_history.push_back(epoch_loss);
            trainer_->on_epoch_end(epoch, epoch_loss, epoch_loss);
            
            if (trainer_->should_stop()) {
                result.epochs_completed = epoch + 1;
                break;
            }
            result.epochs_completed = epoch + 1;
        }
        
        trainer_->on_train_end();
        auto history = trainer_->get_history();
        result.loss_history = history.train_loss;
    } else {
        // 无trainer时，使用简化训练循环
        for (int epoch = 0; epoch < config.epochs; ++epoch) {
            loader.reset();
            float epoch_loss = 0.0f;
            int batch_count = 0;
            
            for (const auto& batch : loader) {
                auto flat_inputs = batch.flatten_inputs();
                auto flat_targets = batch.flatten_targets();
                int current_bs = static_cast<int>(batch.size());
                
                state_ = network_state::INFERRING;
                auto output = predict(flat_inputs).output;
                state_ = network_state::TRAINING;
                
                // 使用core::loss计算梯度（默认MSE，未来可配置为config中的loss函数）
                auto loss_grad = core::loss::mse_grad(output, flat_targets);
                float batch_loss = core::loss::mse(output, flat_targets);
                epoch_loss += batch_loss;
                
                if (auto* native = dynamic_cast<native_network*>(impl_.get())) {
                    native->get_model()->backward(loss_grad, current_bs);
                    native->get_model()->update_weights(config.learning_rate);
                }
                ++batch_count;
            }
            
            epoch_loss /= batch_count;
            result.loss_history.push_back(epoch_loss);
            
            if (config.verbose && (epoch + 1) % config.log_freq == 0) {
                print(MES::_inf, "Epoch " + std::to_string(epoch + 1) + "/" + std::to_string(config.epochs)
                         + " - loss: " + std::to_string(epoch_loss));
            }
            result.epochs_completed = epoch + 1;
        }
    }
    
    auto end_time = std::chrono::high_resolution_clock::now();
    result.total_time_seconds = std::chrono::duration<float>(end_time - start_time).count();
    result.final_loss = result.loss_history.empty() ? 0.0f : result.loss_history.back();
    result.success = true;
    
    state_ = network_state::TRAINED;
    return result;
}

inline train_result network::fit(
    const std::vector<std::vector<float>>& train_inputs,
    const std::vector<std::vector<float>>& train_targets,
    const std::vector<std::vector<float>>& val_inputs,
    const std::vector<std::vector<float>>& val_targets,
    const api::training_config& config
) {
    auto result = fit(train_inputs, train_targets, config);
    
    if (!val_inputs.empty() && impl_) {
        float val_loss = 0.0f;
        for (size_t i = 0; i < val_inputs.size(); ++i) {
            auto pred = impl_->predict(val_inputs[i]).output;
            for (size_t j = 0; j < pred.size(); ++j) {
                float diff = pred[j] - val_targets[i][j];
                val_loss += diff * diff;
            }
        }
        result.final_accuracy = val_loss / val_inputs.size();
    }
    return result;
}

// 便捷接口
inline std::vector<float> network::operator()(const std::vector<float>& input) {
    auto result = predict(input);
    return result.output;
}

// 训练器集成
inline void network::set_trainer(std::unique_ptr<api::trainer> trainer) {
    trainer_ = std::move(trainer);
}

inline api::training_history network::get_history() const {
    if (trainer_) {
        return trainer_->get_history();
    }
    return {};
}

// 推理器集成
inline void network::set_inference_config(const api::inference_config& config) {
    inference_config_ = config;
}

// 设备管理
inline void network::to(device_type device) {
    if (impl_) impl_->set_device(device);
}

inline device_type network::device() const {
    if (impl_) return impl_->get_info().device;
    return device_type::CPU;
}

inline network_base* network::get_impl_base() { return impl_.get(); }

// ========== network_builder::build() 实现 ==========

inline network network_builder::build() {
    auto ann_net = std::make_unique<models::ann_network>();
    
    if (optimizer_ == "sgd") {
        ann_net->set_optimizer(models::ann_network::_SGD);
    } else if (optimizer_ == "momentum") {
        ann_net->set_optimizer(models::ann_network::_MOMENTUM);
    } else if (optimizer_ == "adam") {
        ann_net->set_optimizer(models::ann_network::_ADAM);
    }
    
    core::activate_type act = parse_activation(activation_);
    for (size_t i = 0; i + 1 < layer_sizes_.size(); ++i) {
        ann_net->add_layer(layer_sizes_[i], layer_sizes_[i + 1], act);
    }
    
    ann_net->init_weights();
    auto native = std::make_unique<native_network>(std::move(ann_net));
    return network(std::move(native));
}

// ========== 便捷函数 ==========

inline network create_mlp(const std::vector<int>& layers) {
    return network::mlp(layers);
}

inline network load_model(const std::string& path) {
    return network::load_from_file(path);
}

} // namespace network
} // namespace AI