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
#include "../Compatible/yolov8/yolov8_network.h"
#include "../Compatible/yolov8/yolov8.h"
#include "full_trainer.h"
#include "../core/gemm.h"
#include "network/network.hpp"
#include "streaming_dataset.h"

#include "../models/ann_network.h"
#include "../core/activate.h"
#include "../core/loss.h"

#include <memory>
#include <vector>
#include <string>
#include <functional>
#include <map>

#ifdef HAS_OPENCV
#include <opencv2/opencv.hpp>
#endif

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
    result<void> initialize() override;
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
    result<void> save(const std::string& path) override;
    result<void> load(const std::string& path) override;
    std::vector<float> get_parameters() const override;
    void set_parameters(const std::vector<float>& params) override;
    size_t get_parameter_count() const override;
    void summary() const override;
    result<void> validate_input(const std::vector<float>& input) const override;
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
    
    // 调试输出控制：关闭后抑制所有 [DIAG-*] 输出，减少 IO 开销
    static void set_show_all_debug(bool v) {
        AI::network::compatible::yolov8::yolov8_network::set_show_all_debug(v);
    }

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
    
    // 黑盒式完整训练（从 YAML 构建 + NDJSON 数据集 + 训练 + 验证 + 保存 + 可视化）
    static api::full_train_result train_from_config(const api::full_training_config& config);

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
    if (native->load(path).ok()) {
        return network(std::move(native));
    }
    return network();
}

// network_base 接口实现

inline result<void> network::initialize() {
    if (impl_) return impl_->initialize();
    return result<void>::failure(
        network_error::not_initialized, "网络未初始化");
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

inline result<void> network::save(const std::string& path) {
    if (impl_) return impl_->save(path);
    return result<void>::failure(
        network_error::not_initialized, "网络未初始化");
}

inline result<void> network::load(const std::string& path) {
    if (!impl_) {
        impl_ = std::make_unique<native_network>(
            std::make_unique<models::ann_network>());
    }
    auto res = impl_->load(path);
    if (res.ok()) {
        state_ = network_state::INITIALIZED;
    }
    return res;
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

inline result<void> network::validate_input(const std::vector<float>& input) const {
    if (impl_) return impl_->validate_input(input);
    return result<void>::failure(
        network_error::not_initialized, "网络未初始化");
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
    
    // 委托给底层 native_network::train()（统一训练路径）
    {
        // 将最后10%数据作为验证集传递给底层训练
        int split_idx = std::max(1, static_cast<int>(inputs.size() * 9 / 10));
        std::vector<std::vector<float>> val_inputs_vec(inputs.begin() + split_idx, inputs.end());
        std::vector<std::vector<float>> val_targets_vec(targets.begin() + split_idx, targets.end());

        auto train_result = impl_->train(inputs, targets, val_inputs_vec, val_targets_vec,
                                        config.epochs, config.learning_rate, 
                                        config.batch_size, nullptr, nullptr);
        result.loss_history = train_result.loss_history;
        result.epochs_completed = train_result.epochs_completed;
        result.final_loss = train_result.final_loss;
        result.box_loss = train_result.box_loss;
        result.box_x_loss = train_result.box_x_loss;
        result.box_y_loss = train_result.box_y_loss;
        result.cls_loss = train_result.cls_loss;
        result.dfl_loss = train_result.dfl_loss;
        result.actual_lr = train_result.actual_lr;
        result.success = train_result.success;
        result.total_time_seconds = train_result.total_time_seconds;
        result.error_message = train_result.error_message;
        
        // 训练完成日志已由底层 train() 统一输出
    }
    
    auto end_time = std::chrono::high_resolution_clock::now();
    result.total_time_seconds = std::chrono::duration<float>(end_time - start_time).count();
    // 仅当底层 train() 未设置 final_loss 时才用 loss_history 回填
    if (result.final_loss == 0.0f && !result.loss_history.empty()) {
        result.final_loss = result.loss_history.back();
    }
    // 仅当训练产生了有效结果时才标记成功
    result.success = !result.loss_history.empty();

    // 生成训练可视化图表
    if (trainer_ && config.verbose) {
        std::string model_name = "Network";
        if (impl_) {
            auto info = impl_->get_info();
            model_name = info.name.empty() ? "Network" : info.name;
        }
        trainer_->generate_visualization(model_name);
    }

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

inline api::full_train_result network::train_from_config(const api::full_training_config& config) {
    return api::full_trainer::run(config);
}

// ========== full_trainer 方法实现（需要完整的 network 定义）==========

inline std::shared_ptr<AI::network::api::dataset_base> AI::network::api::full_trainer::load_dataset(
    const AI::network::api::full_training_config& config
) {
    print(MES::_inf, "加载数据集: {}", config.dataset_path);

    if (!std::filesystem::exists(config.dataset_path)) {
        print(MES::_err, "数据集文件不存在: {}", config.dataset_path);
        return nullptr;
    }

    AI::network::api::dataset_config ds_config;
    ds_config.download_images = config.download_images;
    ds_config.shuffle = false;

    auto ds = AI::network::api::dataset_loader::load(
        config.dataset_path, AI::network::api::dataset_format::NDJSON, ds_config);

    if (!ds || ds->size() == 0) {
        print(MES::_err, "数据集加载失败或为空");
        return nullptr;
    }

    return ds;
}

inline AI::network::network AI::network::api::full_trainer::build_network(
    const AI::network::compatible::yolov8::parser::model_config& model_cfg,
    AI::network::api::dataset_base* ds_ptr,
    const AI::network::api::full_training_config& cfg
) {
    // 如果是 YOLOv8 配置（有 backbone 或 head），使用 yolov8_network
    if (!model_cfg.backbone.empty() || !model_cfg.head.empty()) {
        print(MES::_inf, "构建 YOLOv8 网络: nc={}, backbone={}层, head={}层",
              model_cfg.nc, model_cfg.backbone.size(), model_cfg.head.size());
        
        auto yolov8_result = AI::network::compatible::yolov8::yolov8_network::build_from_config(
            model_cfg, cfg.img_size, cfg.img_size
        );
        
        if (!yolov8_result.ok()) {
            print(MES::_err, "YOLOv8 网络构建失败, 错误码: {}", static_cast<int>(yolov8_result.error()));
            // 回退到 MLP
            print(MES::_war, "回退到 MLP 架构");
        } else {
            // 包装为 network
            auto yolov8_net = std::make_unique<AI::network::compatible::yolov8::yolov8_network>(
                std::move(yolov8_result.value())
            );
            return AI::network::network(std::move(yolov8_net));
        }
    }
    
    // 默认：构建 MLP（保持兼容）
    int hidden1 = 64;
    int hidden2 = 128;
    int hidden3 = 256;

    if (model_cfg.width_multiple > 0) {
        hidden1 = static_cast<int>(hidden1 * model_cfg.width_multiple);
        hidden2 = static_cast<int>(hidden2 * model_cfg.width_multiple);
        hidden3 = static_cast<int>(hidden3 * model_cfg.width_multiple);
        hidden1 = std::max(hidden1, 16);
        hidden2 = std::max(hidden2, 32);
        hidden3 = std::max(hidden3, 64);
    }

    auto net = AI::network::network::create("mlp")
        .layers({3, hidden1, hidden2, hidden3, hidden2, hidden1, 16, 5})
        .activation("relu")
        .optimizer("adam")
        .learning_rate(cfg.learning_rate)
        .name(cfg.model_name)
        .build();

    return net;
}

inline api::full_train_result api::full_trainer::run(const api::full_training_config& config) {
    api::full_train_result result;
    auto start_time = std::chrono::high_resolution_clock::now();

    // 初始化网络子系统（Winsock），幂等安全
    ::network::init();

    // 注意：物理线程池应由外部调用者在最开始初始化（thread::get_pool().init()）
    // full_trainer 不自动初始化线程池，避免重复初始化

    // ── 模型路由：根据 model_category 选择训练路径 ──
    std::string effective_category = config.model_category;
    if (effective_category == "auto") {
        effective_category = config.yaml_path.empty() ? "mlp" : "yolov8";
    }
    print(MES::_inf, "模型类别: {} (路由自: {})", effective_category, config.model_category);

    if (effective_category == "yolov8" && (config.dataset_path.empty() || config.yaml_path.empty())) {
        result.error_message = "YOLOv8 训练需要数据集路径和 YAML 配置路径";
        return result;
    }
    if (effective_category != "yolov8" && effective_category != "mlp") {
        result.error_message = "不支持的模型类别: " + effective_category;
        return result;
    }

    auto exe_dir = file::get_executable_path().parent_path();
    std::filesystem::path output_dir;
    if (config.output_dir.empty()) {
        output_dir = exe_dir / "res" / "models" / config.model_name;
    } else {
        output_dir = std::filesystem::path(config.output_dir);
    }
    std::filesystem::create_directories(output_dir);
    result.output_dir = output_dir.string();

    print(MES::_inf, "===== 黑盒训练器启动 =====");
    print(MES::_inf, "  模型: {}", config.model_name);
    print(MES::_inf, "  设备: {}", config.device);
    print(MES::_inf, "  轮数: {}", config.epochs);
    print(MES::_inf, "  输出: {}", result.output_dir);

    if (!init_device(config.device)) {
        result.error_message = "设备初始化失败: " + config.device;
        return result;
    }

    AI::network::network net;
    training_history history;

    if (effective_category == "yolov8") {
        // ── YOLOv8 训练路径 ──
        print(MES::_inf, "开始加载 YAML...");
        AI::network::compatible::yolov8::parser::model_config model_cfg;
        try {
            model_cfg = AI::network::compatible::yolov8::load_config_from_yaml(config.yaml_path);
        } catch (const std::exception& e) {
            print(MES::_err, "YAML 加载异常: {}", e.what());
            result.error_message = std::string("YAML 加载异常: ") + e.what();
            return result;
        } catch (...) {
            print(MES::_err, "YAML 加载未知异常");
            result.error_message = "YAML 加载未知异常";
            return result;
        }
        print(MES::_inf, "YAML 加载完成: nc={}, backbone={}层, head={}层",
              model_cfg.nc, model_cfg.backbone.size(), model_cfg.head.size());

        print(MES::_inf, "开始加载数据集...");
        auto dataset = load_dataset(config);
        if (!dataset || dataset->size() == 0) {
            result.error_message = "数据集加载失败或为空";
            return result;
        }
        print(MES::_inf, "数据集加载成功: {} 个样本", dataset->size());

        net = build_network(model_cfg, dataset.get(), config);

        // 将设备类型传播到网络层（使 GPU 后端生效）
        if (config.device != "cpu") {
            net.set_device(device_type::GPU);
            print(MES::_inf, "网络设备已设置为 GPU");
        }

        print(MES::_inf, "网络构建完成");
        net.summary();

        // 拷贝 config 并填入 num_classes（避免 run_validation 中重复解析 YAML）
        auto config_train = config;
        config_train.num_classes = model_cfg.nc;
        history = train_loop(net, dataset.get(), config_train, output_dir);

    } else if (effective_category == "mlp") {
        // ── MLP 训练路径（无需数据集和 YAML 文件） ──
        int output_dim = (config.num_classes > 0) ? config.num_classes : 4;
        print(MES::_inf, "构建 MLP 网络: layers={{4, 64, 32, {}}}", output_dim);

        net = AI::network::network::create("mlp")
            .layers({4, 64, 32, output_dim})
            .activation("relu")
            .optimizer("adam")
            .learning_rate(config.learning_rate)
            .name(config.model_name)
            .build();

        // 将设备类型传播到网络层
        if (config.device != "cpu") {
            net.set_device(device_type::GPU);
            print(MES::_inf, "网络设备已设置为 GPU");
        }

        print(MES::_inf, "MLP 网络构建完成");
        net.summary();

        history = train_loop_mlp(net, config, output_dir);
    }

    if (history.train_loss.empty()) {
        result.error_message = "训练未产生有效结果";
        return result;
    }

    result.loss_curve_path = (output_dir / (config.model_name + "_loss_curve.bmp")).string();
    core::image_save_router::draw_loss_curve(history, result.loss_curve_path,
        (output_dir / (config.model_name + "_dataflow.csv")).string(),
        config.model_name);

    result.success = true;
    result.history = history;
    result.final_loss = history.train_loss.back();
    // 手动计算最佳轮次（基于 train_loss 最小值）
    result.best_epoch = 0;
    result.best_loss = history.train_loss.empty() ? 0.0f : history.train_loss[0];
    for (size_t i = 1; i < history.train_loss.size(); ++i) {
        if (history.train_loss[i] < result.best_loss) {
            result.best_loss = history.train_loss[i];
            result.best_epoch = static_cast<int>(i);
        }
    }
    result.epochs_completed = static_cast<int>(history.train_loss.size());

    auto end_time = std::chrono::high_resolution_clock::now();
    result.total_time_seconds = std::chrono::duration<float>(end_time - start_time).count();

    // 与 train_loop 保持一致的格式解析：AUTO → 按网络类型（YOLOv8 → .pt，其他 → .json）
    api::save_format best_fmt = (config.model_format == api::save_format::AUTO)
        ? api::resolve_auto_save_format(effective_category == "yolov8") : config.model_format;
    auto best_model_path = output_dir /
        (config.model_name + "_best" + api::get_save_format_extension(best_fmt));
    if (!std::filesystem::exists(best_model_path)) {
        // 回退：旧版统一 .json 或主格式缺失时尝试其他格式
        best_model_path = output_dir / (config.model_name + "_best.json");
    }
    if (std::filesystem::exists(best_model_path)) {
        result.model_path = best_model_path.string();
    }

    print(MES::_inf, "===== 训练完成 =====");
    print(MES::_inf, "  最终损失: {}", result.final_loss);
    print(MES::_inf, "  最佳损失: {} (epoch {})", result.best_loss, result.best_epoch + 1);
    print(MES::_inf, "  总耗时: {}s", result.total_time_seconds);

    AI::network::compatible::yolov8::shutdown_gpu();

    return result;
}

inline api::training_history api::full_trainer::train_loop(
    AI::network::network& net_ref,
    api::dataset_base* ds_ptr,
    const api::full_training_config& cfg,
    const std::filesystem::path& out_dir
) {
    // 流式数据集：按需加载+预处理，避免一次性加载全量图像到内存
    auto coco_imgs = AI::network::api::streaming_dataset::load_from_ndjson(cfg.dataset_path, cfg.max_samples);
    std::filesystem::path imgs_dir;
    {
        std::string dset_name = AI::network::api::dataset_paths::extract_dataset_name(cfg.dataset_path);
        imgs_dir = AI::network::api::dataset_paths::get_images_dir(dset_name);
    }
    AI::network::api::streaming_dataset streaming_ds(coco_imgs, imgs_dir, cfg.img_size, cfg.batch_size * 2);

    if (streaming_ds.size() == 0) {
        print(MES::_err, "训练数据为空");
        return {};
    }


    api::training_config train_cfg;
    train_cfg.epochs = 1;
    // 线性学习率缩放：base_lr=0.01 对应 batch_size=64（对齐 Ultralytics 官方）
    // scaled_lr = base_lr * (batch_size / base_batch_size)
    constexpr float BASE_LR = 0.01f;
    constexpr int BASE_BATCH_SIZE = 64;
    train_cfg.learning_rate = BASE_LR * static_cast<float>(cfg.batch_size)
                            / static_cast<float>(BASE_BATCH_SIZE);
    print(MES::_inf, "  学习率线性缩放: base_lr={:.4f} * (batch={} / base_batch={}) = {:.6f}",
          BASE_LR, cfg.batch_size, BASE_BATCH_SIZE, train_cfg.learning_rate);
    train_cfg.optimizer = api::optimizer_type::ADAM;
    train_cfg.verbose = false;
    // 学习率调度器选择
    if (cfg.warmup_epochs > 0 && cfg.cosine_annealing) {
        // 预热 + 余弦退火
        train_cfg.lr_scheduler.type = api::lr_scheduler_type::LINEAR_WARMUP;
        train_cfg.lr_scheduler.warmup_epochs = cfg.warmup_epochs;
    } else if (cfg.warmup_epochs > 0) {
        // 预热 + 固定学习率（余弦退火关闭）
        train_cfg.lr_scheduler.type = api::lr_scheduler_type::WARMUP_CONSTANT;
        train_cfg.lr_scheduler.warmup_epochs = cfg.warmup_epochs;
    } else if (cfg.cosine_annealing) {
        // 纯余弦退火（无预热）
        train_cfg.lr_scheduler.type = api::lr_scheduler_type::COSINE;
    } else {
        // 固定学习率
        train_cfg.lr_scheduler.type = api::lr_scheduler_type::CONSTANT;
    }
    // 调度器使用缩放后的学习率（与 train_cfg.learning_rate 一致）
    train_cfg.lr_scheduler.initial_lr = train_cfg.learning_rate;
    train_cfg.lr_scheduler.final_lr = train_cfg.learning_rate * 0.01f;
    train_cfg.lr_scheduler.total_epochs = cfg.epochs;
    train_cfg.random_seed = 42;

    api::trainer train_mgr(train_cfg);
    train_mgr.on_train_begin();

    // 将LR调度器传递给yolov8_network，使weight_update_dag使用调度器计算学习率
    // 4种情况：warmup+cosine / warmup only / cosine only / constant
    if (auto* yolo = net_ref.get_impl<AI::network::compatible::yolov8::yolov8_network>()) {
        yolo->set_lr_scheduler(train_mgr.get_core_scheduler());
        yolo->set_max_grad_norm(cfg.grad_clip_norm);
        yolo->set_nms_thresholds(cfg.conf_threshold, cfg.iou_threshold, cfg.max_detections);
    }

    api::training_history history;
    float best_loss = std::numeric_limits<float>::max();
    int best_epoch = 0;

    auto model_dir = out_dir;
    std::filesystem::create_directories(model_dir);

    // ── 解析模型保存格式（黑盒训练器实际使用 cfg.model_format / cfg.save_formats） ──
    // AUTO：按网络类型自动解析 —— YOLOv8 → .pt（自包含结构+权重），其他网络 → .json
    bool is_yolov8 = net_ref.get_impl<AI::network::compatible::yolov8::yolov8_network>() != nullptr;
    api::save_format default_format = api::resolve_auto_save_format(is_yolov8);
    api::save_format main_format = (cfg.model_format == api::save_format::AUTO)
        ? default_format : cfg.model_format;

    // 构建去重后的保存格式列表（主格式 + 额外格式）
    std::vector<api::save_format> formats_to_save;
    auto add_save_format = [&](api::save_format f) {
        if (f == api::save_format::AUTO) f = default_format;   // 列表中的 AUTO 同样按网络类型解析
        if (std::find(formats_to_save.begin(), formats_to_save.end(), f) == formats_to_save.end()) {
            formats_to_save.push_back(f);
        }
    };
    // ALL = 展开当前全部受支持格式（JSON + PYTORCH）；内联展开避免 lambda 自引用
    auto add_all_formats = [&]() {
        add_save_format(api::save_format::JSON);
        add_save_format(api::save_format::PYTORCH);
    };
    if (main_format == api::save_format::ALL) {
        add_all_formats();
    } else {
        add_save_format(main_format);
    }
    for (auto f : cfg.save_formats) {
        if (f == api::save_format::ALL) add_all_formats();
        else add_save_format(f);
    }
    if (formats_to_save.empty()) formats_to_save.push_back(default_format);

    // 各格式的 最佳/最终 模型路径
    std::vector<std::filesystem::path> best_model_paths, final_model_paths;
    for (auto fmt : formats_to_save) {
        std::string ext = api::get_save_format_extension(fmt);
        best_model_paths.push_back(model_dir / (cfg.model_name + "_best" + ext));
        final_model_paths.push_back(model_dir / (cfg.model_name + "_final" + ext));
    }
    auto best_model_path = best_model_paths.front();
    {
        std::string fmt_desc;
        for (size_t fi = 0; fi < formats_to_save.size(); ++fi) {
            fmt_desc += std::string(fi > 0 ? ", " : "") +
                        api::get_save_format_extension(formats_to_save[fi]);
        }
        print(MES::_inf, "  模型保存格式: {} (主格式{})", fmt_desc,
              cfg.model_format == api::save_format::AUTO ? "AUTO 已解析" : "显式指定");
    }

    // 准备CSV文件路径（训练日志，作为数据记录的权威来源）
    // 列说明：
    //   epoch..time       训练指标
    //   val_backend       验证时图像保存使用的路由后端（如 YOLOv8_Compatible / OpenCV_Direct）
    //   val_saved_images  本轮验证保存的结果图数量
    //   val_labels        本轮验证涉及的标签映射（class_id:name;...）
    auto csv_path = model_dir / (cfg.model_name + "_training_log.csv");
    std::ofstream csv_file;
    bool csv_opened = false;
    if (!cfg.model_name.empty()) {
        csv_file.open(csv_path);
        if (csv_file.is_open()) {
            csv_file << "epoch,box_loss,box_x_loss,box_y_loss,cls_loss,dfl_loss,total_loss,val_loss,learning_rate,epoch_time,val_backend,val_saved_images,val_labels\n";
            csv_opened = true;
        }
    }

    print(MES::_inf, "===== 开始训练 =====");
    print(MES::_inf, "  轮数: {}, 批次: {}, 学习率: {}",
          cfg.epochs, cfg.batch_size, cfg.learning_rate);
    // 显示学习率调度方案
    {
        std::string lr_plan;
        if (cfg.warmup_epochs > 0 && cfg.cosine_annealing)
            lr_plan = "LINEAR_WARMUP → COSINE";
        else if (cfg.warmup_epochs > 0)
            lr_plan = "LINEAR_WARMUP → CONSTANT";
        else if (cfg.cosine_annealing)
            lr_plan = "COSINE";
        else
            lr_plan = "CONSTANT";
        print(MES::_inf, "  LR方案: {} (warmup={}, cosine={}, final_lr={:.6f})",
              lr_plan, cfg.warmup_epochs, cfg.cosine_annealing ? "是" : "否",
              train_cfg.learning_rate * 0.01f);
    }
    print(MES::_inf, "  梯度裁剪: {}", cfg.grad_clip_norm);
    print(MES::_inf, "  后处理: conf={}, iou={}, max_det={}",
          cfg.conf_threshold, cfg.iou_threshold, cfg.max_detections);
    print(MES::_inf, "  样本数: {}", streaming_ds.size());
    print(MES::_inf, "  验证间隔: {} 轮", cfg.validation_freq);
    print(MES::_inf, "  输出目录: {}", model_dir.string());
    print(MES::_inf, "  GEMM 后端: {}", ::AI::network::core::gemm_has_avx() ? "AVX2 (SIMD)" : "标量/分块");
    print(MES::_inf, "  并行度: {} 线程 (权重梯度), {} 线程 (输入梯度)",
          std::thread::hardware_concurrency() > 1 ? std::thread::hardware_concurrency() : 1,
          std::thread::hardware_concurrency() > 1 ? std::thread::hardware_concurrency() : 1);

    float last_val_loss = 0.0f;
    // 本轮验证的数据流信息（写入CSV；非验证轮保持上一轮值）
    std::string val_backend;
    int val_saved_images = 0;
    std::string val_labels;

    // === CV 窗口：预处理后显示加载的图像和标注框（最多4张横向拼接）===
#ifdef HAS_OPENCV
    {
        const int H = cfg.img_size, W = cfg.img_size;
        const int preview_count = std::min(static_cast<size_t>(4), streaming_ds.size());
        if (preview_count > 0) {
            // 横向拼接最多4张图像
            cv::Mat combined(H, W * preview_count, CV_8UC3, cv::Scalar(114, 114, 114));
            for (int pi = 0; pi < preview_count; ++pi) {
                auto sample = streaming_ds.get(pi);
                const auto& img = sample.input;
                if ((int)img.size() < 3 * H * W) continue;
                // CHW float [0,1] → BGR uint8
                cv::Mat single(H, W, CV_8UC3);
                for (int y = 0; y < H; ++y) {
                    for (int x = 0; x < W; ++x) {
                        float r = img[0 * H * W + y * W + x];
                        float g = img[1 * H * W + y * W + x];
                        float b = img[2 * H * W + y * W + x];
                        single.at<cv::Vec3b>(y, x) = cv::Vec3b(
                            static_cast<uint8_t>(std::clamp(b * 255.0f, 0.0f, 255.0f)),
                            static_cast<uint8_t>(std::clamp(g * 255.0f, 0.0f, 255.0f)),
                            static_cast<uint8_t>(std::clamp(r * 255.0f, 0.0f, 255.0f))
                        );
                    }
                }
                // 画标注框（target: cls, cx, cy, w, h 归一化 [0,1]）
                if (!sample.target.empty()) {
                    int cls_id = static_cast<int>(sample.target[0]);
                    float cx = sample.target[1] * W, cy = sample.target[2] * H;
                    float bw = sample.target[3] * W, bh = sample.target[4] * H;
                    int x1 = std::max(0, static_cast<int>(cx - bw / 2));
                    int y1 = std::max(0, static_cast<int>(cy - bh / 2));
                    int x2 = std::min(W - 1, static_cast<int>(cx + bw / 2));
                    int y2 = std::min(H - 1, static_cast<int>(cy + bh / 2));
                    cv::rectangle(single, cv::Point(x1, y1), cv::Point(x2, y2), cv::Scalar(0, 255, 0), 2);
                    cv::putText(single, "cls=" + std::to_string(cls_id),
                                cv::Point(x1, std::max(0, y1 - 5)),
                                cv::FONT_HERSHEY_SIMPLEX, 0.6, cv::Scalar(0, 255, 0), 2);
                }
                single.copyTo(combined(cv::Rect(pi * W, 0, W, H)));
            }
            cv::imshow("Dataset Preview - streaming", combined);
            cv::waitKey(1);
        }
    }
#endif

    for (int epoch = 0; epoch < cfg.epochs; ++epoch) {
        train_mgr.on_epoch_begin(epoch);
        auto epoch_start = std::chrono::high_resolution_clock::now();

        float current_lr = train_mgr.get_current_lr();
        // 设置 epoch_offset 使 yolov8_network 内部调度器感知全局 epoch
        if (auto* yolo = net_ref.get_impl<AI::network::compatible::yolov8::yolov8_network>()) {
            yolo->set_epoch_offset(epoch);
        }
        // 流式 batch 训练：每个 epoch 按 batch_size 分批加载+训练
        float train_loss = 0.0f;
        train_result res{};
        {
            auto* yolo = net_ref.get_impl<AI::network::compatible::yolov8::yolov8_network>();
            size_t dataset_size = streaming_ds.size();
            int total_batches = static_cast<int>((dataset_size + cfg.batch_size - 1) / cfg.batch_size);
            std::vector<size_t> indices(dataset_size);
            std::iota(indices.begin(), indices.end(), 0);
            std::mt19937 rng(epoch + 42);
            std::shuffle(indices.begin(), indices.end(), rng);
            int batch_idx = 0;
            auto batch_start = std::chrono::high_resolution_clock::now();
            for (size_t bi = 0; bi < dataset_size; bi += cfg.batch_size) {
                ++batch_idx;
                std::vector<std::vector<float>> batch_inputs, batch_targets;
                size_t bs = std::min(static_cast<size_t>(cfg.batch_size), dataset_size - bi);
                batch_inputs.reserve(bs);
                batch_targets.reserve(bs);
                for (size_t j = 0; j < bs; ++j) {
                    auto s = streaming_ds.get(indices[bi + j]);
                    batch_inputs.push_back(std::move(s.input));
                    batch_targets.push_back(std::move(s.target));
                }
                if (yolo) {
                    // 临时抑制 yolov8_network::train 内部的 Epoch 日志（由 full_trainer 统一输出）
                    auto prev_verbose = yolo->get_state();
                    res = yolo->train(batch_inputs, batch_targets, 1, current_lr);
                } else {
                    res = net_ref.fit(batch_inputs, batch_targets, 1, current_lr, cfg.batch_size);
                }
                train_loss = res.final_loss;
                auto batch_end = std::chrono::high_resolution_clock::now();
                float batch_sec = std::chrono::duration<float>(batch_end - batch_start).count();
                batch_start = batch_end;
                if(cfg.device!="cpu"){
                // 融合缓冲池健康摘要（GL 后端显示 created/reused/free/VRAM%，非 GL 后端为空省略）                
                std::string pool_stats = compatible::rhi_pool_stats_summary();
                if (!pool_stats.empty()) pool_stats = " | pool[" + pool_stats + "]";
                print(MES::_inf, "Epoch {}/{} | batch {}/{} | Loss {:.6f} (box={:.4f} x={:.4f} y={:.4f} cls={:.4f} dfl={:.4f}) | {:.1f}s | lr {:.6f}{}",
                      epoch + 1, cfg.epochs, batch_idx, total_batches, train_loss,
                      res.box_loss, res.box_x_loss, res.box_y_loss, res.cls_loss, res.dfl_loss,
                      batch_sec, current_lr, pool_stats);
                }else{
                    print(MES::_inf, "Epoch {}/{} | batch {}/{} | Loss {:.6f} (box={:.4f} x={:.4f} y={:.4f} cls={:.4f} dfl={:.4f}) | {:.1f}s | lr {:.6f}",
                          epoch + 1, cfg.epochs, batch_idx, total_batches, train_loss,
                          res.box_loss, res.box_x_loss, res.box_y_loss, res.cls_loss, res.dfl_loss,
                          batch_sec, current_lr);
                }
            }
        }

        auto epoch_end = std::chrono::high_resolution_clock::now();
        float epoch_time = std::chrono::duration<float>(epoch_end - epoch_start).count();

        // 训练进度日志已由底层 yolov8_network::train() 统一输出

        // 执行验证并收集结果
        if (cfg.validation_freq > 0 && (epoch + 1) % cfg.validation_freq == 0) {
            auto val_result = run_validation(net_ref, ds_ptr, cfg, out_dir, epoch + 1);
            last_val_loss = val_result.val_loss;
            val_backend = val_result.backend_used;
            val_saved_images = val_result.saved_images;
            val_labels = val_result.labels_summary;

            // 记录验证损失到history（使用 fit() 返回的实际 LR）
            history.add_epoch(train_loss, val_result.val_loss, -1.0f, -1.0f, res.actual_lr, epoch_time,
                             res.box_loss, res.cls_loss, res.dfl_loss, res.box_x_loss, res.box_y_loss);

            // 如果验证损失改善，保存最佳模型
            if (val_result.val_loss < best_loss) {
                best_loss = val_result.val_loss;
                best_epoch = epoch;

                // 按所有配置格式保存最佳模型
                for (const auto& bp : best_model_paths) {
                    auto save_res = net_ref.save(bp.string());
                    if (save_res.ok()) {
                        print(MES::_log, "  [模型] 最佳模型已更新: epoch={}, val_loss={:.6f} → {}",
                              best_epoch + 1, best_loss, bp.filename().string());
                    }
                }
            }
        } else {
            history.add_epoch(train_loss, last_val_loss, -1.0f, -1.0f, res.actual_lr, epoch_time,
                             res.box_loss, res.cls_loss, res.dfl_loss, res.box_x_loss, res.box_y_loss);

            // 仅训练损失改善时保存（无验证时）
            if (train_loss < best_loss) {
                best_loss = train_loss;
                best_epoch = epoch;
            }
        }

        // 写入CSV日志
        if (csv_opened) {
            csv_file << (epoch + 1) << ","
                     << res.box_loss << ","
                     << res.box_x_loss << ","
                     << res.box_y_loss << ","
                     << res.cls_loss << ","
                     << res.dfl_loss << ","
                     << train_loss << ","
                     << last_val_loss << ","
                     << res.actual_lr << ","
                     << epoch_time << "\n";
            csv_file.flush();
        }

        train_mgr.on_epoch_end(epoch, train_loss, last_val_loss);
    }

    train_mgr.on_train_end();

    // 训练结束，按所有配置格式保存最终模型
    for (const auto& fp : final_model_paths) {
        auto save_res = net_ref.save(fp.string());
        if (save_res.ok()) {
            print(MES::_inf, "  [模型] 最终模型已保存: {}", fp.string());
        }
    }

    // 确保最佳模型存在（如果未通过验证保存）
    for (const auto& bp : best_model_paths) {
        if (!std::filesystem::exists(bp)) {
            auto save_res = net_ref.save(bp.string());
            if (save_res.ok()) {
                print(MES::_inf, "  [模型] 最佳模型已保存: epoch={}, loss={:.6f}",
                      best_epoch + 1, best_loss);
            }
        }
    }

    // 关闭CSV文件
    if (csv_opened) {
        csv_file.close();
        print(MES::_inf, "  [日志] 训练日志已保存: {}", csv_path.string());
    }

    print(MES::_inf, "  [训练完成] 最佳结果: epoch={}, loss={:.6f}",
          best_epoch + 1, best_loss);

    return history;
}

// ========== full_trainer::generate_mlp_synthetic_data 实现 ==========

inline void AI::network::api::full_trainer::generate_mlp_synthetic_data(
    int sample_count, int input_dim, int output_dim,
    std::vector<std::vector<float>>& xs,
    std::vector<int>& labels
) {
    xs.clear();
    labels.clear();
    xs.reserve(sample_count);
    labels.reserve(sample_count);

    std::mt19937 rng(42);  // 固定种子，确保可复现
    std::uniform_real_distribution<float> dist(0.0f, 1.0f);
    std::uniform_int_distribution<int> label_dist(0, output_dim - 1);

    for (int i = 0; i < sample_count; ++i) {
        std::vector<float> x(input_dim);
        for (int d = 0; d < input_dim; ++d) {
            x[d] = dist(rng);
        }
        int label = label_dist(rng);
        xs.push_back(std::move(x));
        labels.push_back(label);
    }

    print(MES::_inf, "[MLP] 生成合成数据: {} 样本, {} 维输入, {} 类输出",
          sample_count, input_dim, output_dim);
}

// ========== full_trainer::train_loop_mlp 实现 ==========

inline AI::network::api::training_history AI::network::api::full_trainer::train_loop_mlp(
    AI::network::network& net_ref,
    const AI::network::api::full_training_config& cfg,
    const std::filesystem::path& out_dir
) {
    const int sample_count = (cfg.max_samples > 0) ? cfg.max_samples : 200;
    const int input_dim = 4;
    int output_dim = (cfg.num_classes > 0) ? cfg.num_classes : 4;

    // 生成合成分类数据
    std::vector<std::vector<float>> xs;
    std::vector<int> int_labels;
    generate_mlp_synthetic_data(sample_count, input_dim, output_dim, xs, int_labels);

    // 将 int 标签转为 one-hot 向量
    std::vector<std::vector<float>> targets;
    targets.reserve(int_labels.size());
    for (int lbl : int_labels) {
        std::vector<float> one_hot(output_dim, 0.0f);
        if (lbl >= 0 && lbl < output_dim) {
            one_hot[lbl] = 1.0f;
        }
        targets.push_back(std::move(one_hot));
    }

    // ── 解析模型保存格式 ──
    AI::network::api::save_format main_format = (cfg.model_format == AI::network::api::save_format::AUTO)
        ? AI::network::api::save_format::JSON : cfg.model_format;

    auto model_dir = out_dir;
    std::filesystem::create_directories(model_dir);

    auto best_model_path = model_dir / (cfg.model_name + "_best.json");
    auto final_model_path = model_dir / (cfg.model_name + "_final.json");

    print(MES::_inf, "===== 开始 MLP 训练 =====");
    print(MES::_inf, "  轮数: {}, 批次: {}, 学习率: {}",
          cfg.epochs, cfg.batch_size, cfg.learning_rate);
    print(MES::_inf, "  输出目录: {}", model_dir.string());

    training_history history;
    float best_loss = std::numeric_limits<float>::max();
    int best_epoch = 0;

    for (int epoch = 0; epoch < cfg.epochs; ++epoch) {
        auto epoch_start = std::chrono::high_resolution_clock::now();

        // 按 batch_size 分批训练
        float epoch_loss = 0.0f;
        int total_batches = 0;
        for (size_t bi = 0; bi < xs.size(); bi += cfg.batch_size) {
            size_t bs = std::min(static_cast<size_t>(cfg.batch_size), xs.size() - bi);
            std::vector<std::vector<float>> batch_x(xs.begin() + bi, xs.begin() + bi + bs);
            std::vector<std::vector<float>> batch_y(targets.begin() + bi, targets.begin() + bi + bs);

            auto res = net_ref.fit(batch_x, batch_y, 1, cfg.learning_rate, static_cast<int>(bs));
            epoch_loss += res.final_loss;
            ++total_batches;
        }
        epoch_loss = (total_batches > 0) ? epoch_loss / static_cast<float>(total_batches) : 0.0f;

        // 计算 accuracy
        int correct = 0;
        for (size_t i = 0; i < xs.size(); ++i) {
            auto pred = net_ref.predict(xs[i]);
            if (pred.success && !pred.output.empty()) {
                int pred_cls = 0;
                float max_val = pred.output[0];
                for (size_t j = 1; j < pred.output.size(); ++j) {
                    if (pred.output[j] > max_val) {
                        max_val = pred.output[j];
                        pred_cls = static_cast<int>(j);
                    }
                }
                if (pred_cls == int_labels[i]) ++correct;
            }
        }
        float accuracy = (sample_count > 0) ? (100.0f * correct / sample_count) : 0.0f;

        auto epoch_end = std::chrono::high_resolution_clock::now();
        float epoch_time = std::chrono::duration<float>(epoch_end - epoch_start).count();

        history.add_epoch(epoch_loss, accuracy, -1.0f, -1.0f, cfg.learning_rate, epoch_time);

        print(MES::_inf, "Epoch {}/{} | Loss {:.6f} | Accuracy {:.1f}% | {:.1f}s",
              epoch + 1, cfg.epochs, epoch_loss, accuracy, epoch_time);

        // 保存最佳模型
        if (epoch_loss < best_loss) {
            best_loss = epoch_loss;
            best_epoch = epoch;
            auto save_res = net_ref.save(best_model_path.string());
            if (save_res.ok()) {
                print(MES::_log, "  [模型] 最佳模型已更新: epoch={}, loss={:.6f}",
                      best_epoch + 1, best_loss);
            }
        }
    }

    // 保存最终模型
    {
        auto save_res = net_ref.save(final_model_path.string());
        if (save_res.ok()) {
            print(MES::_inf, "  [模型] 最终模型已保存: {}", final_model_path.string());
        }
    }

    // 确保最佳模型存在
    if (!std::filesystem::exists(best_model_path)) {
        auto save_res = net_ref.save(best_model_path.string());
        if (save_res.ok()) {
            print(MES::_inf, "  [模型] 最佳模型已保存: epoch={}, loss={:.6f}",
                  best_epoch + 1, best_loss);
        }
    }

    print(MES::_inf, "  [训练完成] 最佳结果: epoch={}, loss={:.6f}",
          best_epoch + 1, best_loss);

    return history;
}

// ========== full_trainer::run_validation 实现（需要完整的 network 类定义）==========

inline api::full_trainer::validation_result api::full_trainer::run_validation(
    AI::network::network& net_ref,
    AI::network::api::dataset_base* ds_ptr,
    const AI::network::api::full_training_config& cfg,
    const std::filesystem::path& out_dir,
    int ep
) {
    validation_result result;
    auto val_start = std::chrono::high_resolution_clock::now();

    int val_count = cfg.val_images;
    if (val_count <= 0) {
        int auto_count = static_cast<int>(ds_ptr->size() / 10);
        val_count = (auto_count < 1) ? 1 : ((auto_count > 10) ? 10 : auto_count);
    }
    int ds_size = static_cast<int>(ds_ptr->size());

    std::string dset_name = dataset_paths::extract_dataset_name(cfg.dataset_path);
    auto imgs_dir = dataset_paths::get_images_dir(dset_name);
    auto coco_p = dataset_paths::get_coco_annotations_path(dset_name);

    auto val_d = out_dir / "validation" / ("epoch_" + std::to_string(ep));
    std::filesystem::create_directories(val_d);

    // 记录当前路由后端（供主训练日志CSV汇总）
    result.backend_used = core::image_save_router::current_route_name();

    auto coco_imgs = load_coco_images(coco_p, ds_size);

    // 用 COCO 图像索引（非 dataset 索引）进行验证采样
    // val_count 不能超过实际可用的 COCO 图像数
    int coco_count = static_cast<int>(coco_imgs.size());
    if (coco_count == 0) {
        print(MES::_war, "  [验证] 无可用 COCO 图像，跳过验证");
        return result;
    }
    if (val_count > coco_count) val_count = coco_count;

    std::vector<int> indices(coco_count);
    std::iota(indices.begin(), indices.end(), 0);
    std::mt19937 rng(42 + ep);
    std::shuffle(indices.begin(), indices.end(), rng);
    indices.resize(val_count);

    // 加载类别名称（从 NDJSON 元数据）
    auto class_names = load_class_names(cfg.dataset_path);

    // GT框颜色（绿色系）
    const std::vector<std::array<unsigned char, 3>> gt_colors = {
        {60, 200, 60}, {60, 180, 60}, {60, 160, 60},
        {60, 200, 80}, {80, 200, 60}, {60, 220, 60},
    };

    // 预测框颜色（红色系，与GT区分）
    const std::vector<std::array<unsigned char, 3>> pred_colors = {
        {220, 80, 60}, {240, 60, 60}, {200, 100, 60},
        {220, 60, 80}, {200, 80, 80}, {240, 80, 60},
    };

    float total_loss = 0.0f;

    for (int ix : indices) {
        const auto& ii = coco_imgs[ix];
        auto ip = imgs_dir / ii.file_name;
        if (!std::filesystem::exists(ip)) continue;

        int w, h;
        std::vector<unsigned char> px_buf;
        if (!core::image_save_router::load_image_bgr(ip, w, h, px_buf)) continue;
        unsigned char* px = px_buf.data();

        // ========== 步骤1：准备输入张量（letterbox）==========
        const int target_h = cfg.img_size, target_w = cfg.img_size, target_c = 3;
        float lb_scale = static_cast<float>(target_w) / std::max(w, h);
        int new_w = static_cast<int>(w * lb_scale);
        int new_h = static_cast<int>(h * lb_scale);
        int pad_x = (target_w - new_w) / 2;
        int pad_y = (target_h - new_h) / 2;

        std::vector<float> input_tensor(target_c * target_h * target_w, 114.0f / 255.0f);  // 灰色 padding（对齐官方 gray=114）
        for (int c = 0; c < target_c; ++c) {
            for (int nh = 0; nh < new_h; ++nh) {
                int sh = nh * h / new_h;
                for (int nw = 0; nw < new_w; ++nw) {
                    int sw = nw * w / new_w;
                    // OpenCV BGR → RGB 通道交换
                    int src_c = 2 - c;  // BGR(0,1,2) → RGB(2,1,0)
                    int src_idx = (sh * w + sw) * 3 + src_c;
                    int dst_idx = c * target_h * target_w + (nh + pad_y) * target_w + (nw + pad_x);
                    if (src_idx < w * h * 3) {
                        input_tensor[dst_idx] = px[src_idx] / 255.0f;
                    }
                }
            }
        }

        // ========== 步骤2：模型推理（需要 raw head output 计算 loss，临时开启 training 模式）==========
        // forward_features 中 detect 层根据 training_ 决定走 forward_training（raw）还是 forward_inference（decoded）
        // loss 函数需要 raw output（reg_max*4+num_classes 通道），不能用 decoded 检测结果
        // 注意：run_validation 在 fit() 之后调用，fit() 结束时 training_ = false
        auto* yolo_net_for_pred = net_ref.get_impl<AI::network::compatible::yolov8::yolov8_network>();
        if (yolo_net_for_pred) {
            yolo_net_for_pred->set_training_mode(true);
        }
        auto pred = net_ref.predict(input_tensor);
        if (yolo_net_for_pred) {
            yolo_net_for_pred->set_training_mode(false);  // 恢复为 fit() 结束时的状态
        }
        result.processed++;

        // ========== 步骤3：计算验证损失（使用和训练相同的 YOLOv8 损失函数）==========
        if (pred.success && !pred.output.empty()) {
            // 从 yolov8_network 获取检测头配置
            auto* yolo_net = net_ref.get_impl<AI::network::compatible::yolov8::yolov8_network>();
            if (yolo_net) {
                // 构建 targets：[class_id, cx, cy, w, h] 归一化到 [0,1]
                std::vector<float> targets;
                for (const auto& bx : ii.boxes) {
                    if (bx.size() < 5) continue;
                    float cls_id = bx[0];
                    // COCO bbox: [class_id, x, y, w, h]（左上角 + 宽高，像素坐标）
                    float orig_cx = bx[1] + bx[3] / 2.0f;
                    float orig_cy = bx[2] + bx[4] / 2.0f;
                    float bbox_w = bx[3];
                    float bbox_h = bx[4];
                    // letterbox 变换后归一化到 [0,1]
                    float new_cx = (orig_cx * lb_scale + pad_x) / target_w;
                    float new_cy = (orig_cy * lb_scale + pad_y) / target_h;
                    float new_bw = (bbox_w * lb_scale) / target_w;
                    float new_bh = (bbox_h * lb_scale) / target_h;
                    targets.push_back(cls_id);
                    targets.push_back(new_cx); targets.push_back(new_cy);
                    targets.push_back(new_bw); targets.push_back(new_bh);
                }
                // 获取检测头参数
                std::vector<std::tuple<int, int, int>> detect_shapes;
                std::vector<int> detect_strides = {8, 16, 32};
                int detect_reg_max = 16;
                for (const auto& lyr : yolo_net->get_layers()) {
                    if (lyr.type == AI::network::compatible::yolov8::yolov8_network::layer_type::DETECT) {
                        auto det = std::static_pointer_cast<AI::network::compatible::yolov8::layers::detect_head>(lyr.layer_ptr);
                        detect_shapes = det->get_input_shapes();
                        const auto& dcfg = det->get_config();
                        detect_strides = dcfg.strides;
                        detect_reg_max = dcfg.reg_max;
                        break;
                    }
                }
                if (!detect_shapes.empty() && !targets.empty()) {
                    AI::network::core::aligned_vector<float> val_grad;
                    AI::network::core::aligned_vector<float> aligned_pred(pred.output.begin(), pred.output.end());
                    AI::network::core::aligned_vector<float> aligned_targets(targets.begin(), targets.end());
                    float v_loss = AI::network::compatible::yolov8::layers::detect_head::compute_yolov8_loss_with_raw(
                        aligned_pred, detect_shapes, detect_strides,
                        cfg.num_classes, detect_reg_max, aligned_targets,
                        1.0f, 1.0f, 1.0f, val_grad);
                    total_loss += v_loss;
                }
            }
        }

        // ========== 步骤4：收集预测框（先decode，后绘制）==========
        // pred.output 是 raw feature maps（training_=true 时），需要先 decode 再 letterbox 逆变换
        struct val_det { float x1,y1,x2,y2,conf; int cls_id; };
        std::vector<val_det> dets;
        if (AI::network::compatible::yolov8::debug::show_all_debug())
            print(MES::_inf, "[VAL-CHECK] pred.success={} output.size={} num_classes={}",
                  pred.success, pred.output.size(), cfg.num_classes);
        if (pred.success && !pred.output.empty() && cfg.num_classes > 0) {
            // 从 yolov8_network 获取检测头参数（decode raw output 用）
            auto* yolo_net_vis = net_ref.get_impl<AI::network::compatible::yolov8::yolov8_network>();
            std::vector<std::tuple<int, int, int>> vis_shapes;
            std::vector<int> vis_strides = {8, 16, 32};
            int vis_reg_max = 16;
            if (yolo_net_vis) {
                for (const auto& lyr : yolo_net_vis->get_layers()) {
                    if (lyr.type == AI::network::compatible::yolov8::yolov8_network::layer_type::DETECT) {
                        auto det_lyr = std::static_pointer_cast<AI::network::compatible::yolov8::layers::detect_head>(lyr.layer_ptr);
                        vis_shapes = det_lyr->get_input_shapes();
                        vis_strides = det_lyr->get_config().strides;
                        vis_reg_max = det_lyr->get_config().reg_max;
                        break;
                    }
                }
            }
            if (!vis_shapes.empty()) {
                int out_ch = vis_reg_max * 4 + cfg.num_classes;
                std::vector<float> safe_out(pred.output.size());
                for (size_t i = 0; i < pred.output.size(); ++i)
                    safe_out[i] = std::max(-10.0f, std::min(10.0f, pred.output[i]));
                size_t offset = 0;
                for (size_t si = 0; si < vis_shapes.size() && si < vis_strides.size(); ++si) {
                    int H = std::get<1>(vis_shapes[si]);
                    int W = std::get<2>(vis_shapes[si]);
                    int stride = vis_strides[si];
                    int scale_sz = out_ch * H * W;
                    if (offset + scale_sz > safe_out.size()) break;
                    const float* sd = safe_out.data() + offset;
                    for (int h_ = 0; h_ < H; ++h_) {
                        for (int w_ = 0; w_ < W; ++w_) {
                            float ax = static_cast<float>((w_ + 0.5f) * stride);
                            float ay = static_cast<float>((h_ + 0.5f) * stride);
                            auto da = AI::network::compatible::yolov8::layers::detect_head::decode_single_anchor(
                                sd, H, W, stride, vis_reg_max, cfg.num_classes,
                                static_cast<int>(si), h_, w_, ax, ay);
                            if (da.max_score < cfg.conf_threshold) continue;
                            dets.push_back({da.x1, da.y1, da.x2, da.y2, da.max_score, 0});
                        }
                    }
                    offset += scale_sz;
                }
            }
        }

        // NMS 过滤验证可视化框（对齐推理路径）
        {
            // NMS 前：按面积分尺寸统计
            int pre_small = 0, pre_mid = 0, pre_large = 0;
            for (auto& d : dets) {
                float area = (d.x2 - d.x1) * (d.y2 - d.y1);
                if (area < 32 * 32) pre_small++;
                else if (area < 96 * 96) pre_mid++;
                else pre_large++;
            }

            std::vector<AI::network::compatible::yolov8::core::bbox_xyxy> nms_boxes;
            std::vector<int> nms_det_map;
            for (size_t di = 0; di < dets.size(); ++di) {
                AI::network::compatible::yolov8::core::bbox_xyxy bx;
                bx.x1 = dets[di].x1; bx.y1 = dets[di].y1;
                bx.x2 = dets[di].x2; bx.y2 = dets[di].y2;
                bx.confidence = dets[di].conf; bx.class_id = dets[di].cls_id;
                nms_boxes.push_back(bx);
                nms_det_map.push_back(static_cast<int>(di));
            }
            auto nms_res = AI::network::compatible::yolov8::core::nms_by_class(nms_boxes, cfg.iou_threshold);
            std::vector<val_det> filtered;
            for (int idx : nms_res.kept_indices) {
                filtered.push_back(dets[nms_det_map[idx]]);
            }

            // NMS 后：按面积分尺寸统计
            int post_small = 0, post_mid = 0, post_large = 0;
            for (auto& d : filtered) {
                float area = (d.x2 - d.x1) * (d.y2 - d.y1);
                if (area < 32 * 32) post_small++;
                else if (area < 96 * 96) post_mid++;
                else post_large++;
            }
            if (AI::network::compatible::yolov8::debug::show_all_debug())
                print(MES::_inf, "[NMS-SIZE] pre: small={} mid={} large={} total={} | post: small={} mid={} large={} total={} | iou_thresh={:.2f}",
                  pre_small, pre_mid, pre_large, (int)dets.size(),
                  post_small, post_mid, post_large, (int)filtered.size(), cfg.iou_threshold);

            dets = std::move(filtered);
        }

        // ========== 步骤5：先绘制预测框（红色，粗线）==========
        for (const auto& det : dets) {
            // letterbox 反算：模型空间 → 原图空间
            float orig_x1 = (det.x1 - pad_x) / lb_scale;
            float orig_y1 = (det.y1 - pad_y) / lb_scale;
            float orig_x2 = (det.x2 - pad_x) / lb_scale;
            float orig_y2 = (det.y2 - pad_y) / lb_scale;
            int px1 = std::max(0, std::min(static_cast<int>(orig_x1), w - 1));
            int py1 = std::max(0, std::min(static_cast<int>(orig_y1), h - 1));
            int px2 = std::max(0, std::min(static_cast<int>(orig_x2), w - 1));
            int py2 = std::max(0, std::min(static_cast<int>(orig_y2), h - 1));

            if (ix < 3 && AI::network::compatible::yolov8::debug::show_all_debug()) {
                print(MES::_inf, "[LB-INV] lb=({:.1f},{:.1f},{:.1f},{:.1f}) scale={:.4f} pad=({},{}) → orig=({:.1f},{:.1f},{:.1f},{:.1f}) → int=({},{},{},{})",
                      det.x1, det.y1, det.x2, det.y2, lb_scale, pad_x, pad_y,
                      orig_x1, orig_y1, orig_x2, orig_y2, px1, py1, px2, py2);
            }

            size_t cidx = static_cast<size_t>(det.cls_id) % pred_colors.size();
            auto pred_color = pred_colors[cidx];
            draw_rect(px, w, h, px1, py1, px2, py2, pred_color, 4);  // 预测框更粗(4)

            std::string pred_label;
            auto it = class_names.find(det.cls_id);
            if (it != class_names.end())
                pred_label = it->second;
            else
                pred_label = "cls" + std::to_string(det.cls_id);
            pred_label += " " + std::to_string(det.conf).substr(0, 4);

            int ptext_w = static_cast<int>(pred_label.size()) * 6;
            int plabel_y = py1 - 11;
            if (plabel_y < 0) plabel_y = py2 + 2;
            for (int py = plabel_y; py < plabel_y + 9 && py < h; ++py) {
                for (int pxpos = px1; pxpos < px1 + ptext_w && pxpos < w; ++pxpos) {
                    int off = (py * w + pxpos) * 3;
                    px[off] = 0; px[off+1] = 0; px[off+2] = 0;
                }
            }
            draw_text(px, w, h, px1 + 1, plabel_y + 1, pred_label, pred_color, 1);
        }

        // ========== 步骤6：后绘制GT框（绿色，细线，覆盖在预测框上方）==========
        for (const auto& bx : ii.boxes) {
            int ci = static_cast<int>(bx[0]);
            int x1 = static_cast<int>(bx[1]);
            int y1 = static_cast<int>(bx[2]);
            int x2 = static_cast<int>(bx[1] + bx[3]);
            int y2 = static_cast<int>(bx[2] + bx[4]);
            auto color = gt_colors[ci % gt_colors.size()];
            draw_rect(px, w, h, x1, y1, x2, y2, color, 2);  // GT框更细(2)

            // 绘制GT标签
            std::string label;
            auto it = class_names.find(ci);
            if (it != class_names.end()) {
                label = it->second;
            } else {
                label = "cls" + std::to_string(ci);
            }
            label += " (GT)";

            int text_w = static_cast<int>(label.size()) * 6;
            int text_h = 9;
            int label_x = x1;
            int label_y = y1 - text_h - 2;
            if (label_y < 0) label_y = y1 + 2;
            if (label_x + text_w > w) label_x = w - text_w - 1;
            if (label_x < 0) label_x = 0;

            // 绘制标签背景
            for (int py = label_y; py < label_y + text_h && py < h; ++py) {
                for (int px2 = label_x; px2 < label_x + text_w && px2 < w; ++px2) {
                    int off = (py * w + px2) * 3;
                    px[off] = 0; px[off+1] = 0; px[off+2] = 0;
                }
            }
            draw_text(px, w, h, label_x + 1, label_y + 1, label, color, 1);
        }
        // ========== 步骤6：保存结果图片 ==========
        auto on = "val_" + std::to_string(ix) + "_" + ii.file_name;
        auto op = val_d / on;
        op.replace_extension(".bmp");

        // 保存结果图（路由统一入口），并收集标签映射供主训练日志CSV记录
        core::image_save_router::save_bmp(op, px, w, h);
        result.saved_images++;
        for (const auto& bx : ii.boxes) {
            int ci = static_cast<int>(bx[0]);
            auto it = class_names.find(ci);
            std::string label = (it != class_names.end()) ? it->second : "cls" + std::to_string(ci);
            // 汇总去重：标签摘要格式 "class_id:name;..."
            std::string entry = std::to_string(ci) + ":" + label;
            if (result.labels_summary.find(entry) == std::string::npos) {
                if (!result.labels_summary.empty()) result.labels_summary += ";";
                result.labels_summary += entry;
            }
        }
    }

    // ========== 步骤7：计算平均验证损失 ==========
    if (result.processed > 0) {
        result.val_loss = total_loss / static_cast<float>(result.processed);
    }

    // ========== 步骤8：输出验证结果日志 ==========
    auto val_end = std::chrono::high_resolution_clock::now();
    float val_time = std::chrono::duration<float>(val_end - val_start).count();

    print(MES::_inf, "  [已完成 {}/{} 轮] val_loss: {:.6f}  耗时: {:.2f}s",
          ep, cfg.epochs, result.val_loss, val_time);
    print(MES::_log, "  [验证] 已处理 {} 张图片，保存 {} 张结果图到 {}",
          result.processed, result.saved_images, val_d.string());

    return result;
}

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