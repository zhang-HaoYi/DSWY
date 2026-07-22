// yolov8_network.h - YOLOv8 网络类
//
// 功能：
// - 实现 network_base 接口
// - 从 YAML 配置构建完整 YOLOv8 架构
// - 支持 CPU/GPU 训练
// - 使用 mylib::result<T, E> 标准返回值

#pragma once

#include "../../api/network_base.h"
#include "../../api/training_types.h"
#include "../../layers/conv_layer.h"
#include "layers/c2f_layer.h"
#include "layers/sppf_layer.h"
#include "layers/detect_head.h"
#include "layers/concat_layer.h"
#include "layers/upsample_layer.h"
#include "parser/yaml_parser.h"
#include "yolov8_loss.h"
#include "loss_config.h"
#include "mylib/result.hpp"
#include "message/print.hpp"
#include "thread/pool.hpp"

#include <vector>
#include <memory>
#include <string>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <mutex>
#include <future>

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {

class yolov8_network : public network_base {
public:
    // 网络层类型
    enum class layer_type {
        CONV,
        C2F,
        SPPF,
        UPSAMPLE,
        CONCAT,
        DETECT
    };
    
    // 网络层结构
    struct network_layer {
        layer_type type;
        int index;
        std::vector<int> from;
        
        // 层指针（使用 void* 避免模板地狱）
        // 实际类型根据 type 决定
        std::shared_ptr<void> layer_ptr;
        
        // 输出形状
        int channels = 0;
        int height = 0;
        int width = 0;
    };
    
    // 构造函数
    yolov8_network() = default;
    ~yolov8_network() override = default;
    
    // 从 model_config 构建网络
    static mylib::result<yolov8_network, AI::network::network_error> build_from_config(
        const parser::model_config& cfg,
        int input_height = 640,
        int input_width = 640
    );
    
    // ========== network_base 接口实现 ==========
    
    AI::network::result<void> initialize() override;
    void reset() override;
    network_info get_info() const override;
    network_type get_type() const override { return network_type::NATIVE; }
    network_state get_state() const override { return state_; }
    void set_device(device_type device) override {
        device_ = device;
        if (device == device_type::GPU) {
            backend_ = AI::network::gpu::compute_backend::GPU;
        } else {
            backend_ = AI::network::gpu::compute_backend::CPU;
        }
        // 传播到已构建的层
        for (auto& layer : layers_) {
            switch (layer.type) {
                case layer_type::CONV: {
                    auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(layer.layer_ptr);
                    conv->backend = backend_;
                    break;
                }
                case layer_type::C2F: {
                    auto c2f = std::static_pointer_cast<layers::c2f_layer>(layer.layer_ptr);
                    c2f->set_backend(backend_);
                    break;
                }
                case layer_type::SPPF: {
                    auto sppf = std::static_pointer_cast<layers::sppf_layer>(layer.layer_ptr);
                    sppf->set_backend(backend_);
                    break;
                }
                case layer_type::DETECT: {
                    auto detect = std::static_pointer_cast<layers::detect_head>(layer.layer_ptr);
                    detect->set_backend(backend_);
                    break;
                }
                default:
                    break;
            }
        }
    }
    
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
    batch_inference_result predict_batch(
        const std::vector<std::vector<float>>& inputs
    ) override;
    
    AI::network::result<void> save(const std::string& path) override;
    AI::network::result<void> load(const std::string& path) override;
    
    std::vector<float> get_parameters() const override;
    void set_parameters(const std::vector<float>& params) override;
    size_t get_parameter_count() const override;
    
    void summary() const override;
    AI::network::result<void> validate_input(const std::vector<float>& input) const override;
    std::vector<std::string> get_layer_names() const override;
    
    // ========== YOLOv8 特有方法 ==========

    // 前向传播（返回多尺度特征图，单样本，用于 predict）
    std::vector<std::vector<float>> forward_features(const std::vector<float>& input);

    // 批量前向传播：将 batch 个样本拼接为 [N, C, H, W] 连续内存，
    // 主线程按拓扑序逐层调用算子 forward(batch_input, batch_size, num_threads)。
    // 算子内部通过 thread::pool 做通道级切片 GEMM（Intra-op 并行）。
    // 返回每个样本的最终输出（已按 batch 维度拆分）。
    std::vector<std::vector<float>> forward_batch(
        const std::vector<std::vector<float>>& inputs,
        int batch_size,
        int num_threads);

    // 设置训练模式
    void set_training_mode(bool training) { training_ = training; }

private:
    // 网络层
    std::vector<network_layer> layers_;
    
    // 配置
    parser::model_config config_;
    int input_height_ = 640;
    int input_width_ = 640;
    int num_classes_ = 80;
    
    // 状态
    network_state state_ = network_state::CREATED;
    device_type device_ = device_type::CPU;
    bool training_ = false;
    
    // 当前设备的计算后端
    AI::network::gpu::compute_backend backend_ = AI::network::gpu::compute_backend::CPU;
    
    // 内部方法
    mylib::result<void, AI::network::network_error> build_backbone();
    mylib::result<void, AI::network::network_error> build_head();
    mylib::result<void, AI::network::network_error> init_layers();

    // 计算层输出形状
    void compute_layer_shapes();

    // 辅助函数：from 索引映射
    int resolve_from_index(int from_idx, int current_layer_idx) const;
    const std::vector<float>& get_layer_output(
        const std::vector<std::vector<float>>& layer_outputs, int from_idx, int current_layer_idx) const;
    std::tuple<int, int, int> get_layer_shape(int from_idx, int current_layer_idx) const;
};

// ========== yolov8_network 实现 ==========

inline mylib::result<yolov8_network, AI::network::network_error> 
yolov8_network::build_from_config(
    const parser::model_config& cfg,
    int input_height,
    int input_width
) {
    yolov8_network network;
    network.config_ = cfg;
    network.input_height_ = input_height;
    network.input_width_ = input_width;
    network.num_classes_ = cfg.nc;
    
    // 构建骨干网络
    auto backbone_result = network.build_backbone();
    if (!backbone_result.ok()) {
        return mylib::result<yolov8_network, AI::network::network_error>::failure(
            backbone_result.error());
    }
    
    // 构建检测头
    auto head_result = network.build_head();
    if (!head_result.ok()) {
        return mylib::result<yolov8_network, AI::network::network_error>::failure(
            head_result.error());
    }
    
    // 初始化所有层
    auto init_result = network.init_layers();
    if (!init_result.ok()) {
        return mylib::result<yolov8_network, AI::network::network_error>::failure(
            init_result.error());
    }
    
    // 计算层输出形状
    network.compute_layer_shapes();
    
    network.state_ = network_state::CREATED;
    
    return mylib::result<yolov8_network, AI::network::network_error>::success(std::move(network));
}

inline mylib::result<void, AI::network::network_error> 
yolov8_network::build_backbone() {
    int current_in_ch = 3;  // 输入通道数（RGB）
    
    for (const auto& layer_cfg : config_.backbone) {
        network_layer nl;
        nl.index = static_cast<int>(layers_.size());
        nl.from.clear();
        for (const auto& s : layer_cfg.from) {
            nl.from.push_back(std::stoi(s));
        }

        if (layer_cfg.type == "Conv") {
            nl.type = layer_type::CONV;
            int out_ch = static_cast<int>(layer_cfg.args[0]);
            int ksize = static_cast<int>(layer_cfg.args[1]);
            int stride = static_cast<int>(layer_cfg.args[2]);

            auto conv = std::make_shared<AI::network::layers::conv2d_layer>(
                current_in_ch, out_ch, ksize, stride, ksize / 2,
                AI::network::core::_RELU
            );
            nl.layer_ptr = conv;
            nl.channels = out_ch;
            current_in_ch = out_ch;  // 更新当前输入通道数
            
        } else if (layer_cfg.type == "C2f") {
            nl.type = layer_type::C2F;
            int out_ch = static_cast<int>(layer_cfg.args[0]);
            // YOLOv8 C2f 默认使用 shortcut；仅当 args[1] 显式为 0 时关闭
            // （"True" 被 stoi 解析为 0，所以不能用 args[1] != 0 判断）
            bool shortcut = true;

            int repeats = layer_cfg.repeats;
            
            auto c2f = std::make_shared<layers::c2f_layer>(
                current_in_ch, out_ch, repeats, shortcut
            );
            nl.layer_ptr = c2f;
            nl.channels = out_ch;
            current_in_ch = out_ch;  // 更新当前输入通道数
            
        } else if (layer_cfg.type == "SPPF") {
            nl.type = layer_type::SPPF;
            int out_ch = static_cast<int>(layer_cfg.args[0]);
            int kernel = static_cast<int>(layer_cfg.args[1]);
            
            auto sppf = std::make_shared<layers::sppf_layer>(
                current_in_ch, out_ch, kernel
            );
            nl.layer_ptr = sppf;
            nl.channels = out_ch;
            current_in_ch = out_ch;  // 更新当前输入通道数
            
        } else {
            return mylib::result<void, AI::network::network_error>::failure(
                AI::network::network_error::invalid_argument);
        }
        
        layers_.push_back(std::move(nl));
    }
    
    return mylib::result<void, AI::network::network_error>::success();
}

inline mylib::result<void, AI::network::network_error>
yolov8_network::build_head() {
    // Head 层的输入通道数需要从骨干网络输出和前面的 head 层推导
    // 骨干网络输出通道数（最后一个 backbone 层的输出）
    int backbone_out_ch = layers_.empty() ? 3 : layers_.back().channels;
    int current_in_ch = backbone_out_ch;

    for (const auto& layer_cfg : config_.head) {
        network_layer nl;
        nl.index = static_cast<int>(layers_.size());
        nl.from.clear();
        for (const auto& s : layer_cfg.from) {
            nl.from.push_back(std::stoi(s));
        }

        if (layer_cfg.type == "Conv") {
            nl.type = layer_type::CONV;
            int out_ch = static_cast<int>(layer_cfg.args[0]);
            int ksize = static_cast<int>(layer_cfg.args[1]);
            int stride = static_cast<int>(layer_cfg.args[2]);

            auto conv = std::make_shared<AI::network::layers::conv2d_layer>(
                current_in_ch, out_ch, ksize, stride, ksize / 2,
                AI::network::core::_RELU
            );
            nl.layer_ptr = conv;
            nl.channels = out_ch;
            current_in_ch = out_ch;

        } else if (layer_cfg.type == "C2f") {
            nl.type = layer_type::C2F;
            int out_ch = static_cast<int>(layer_cfg.args[0]);
            int repeats = layer_cfg.repeats;

            auto c2f = std::make_shared<layers::c2f_layer>(
                current_in_ch, out_ch, repeats, true
            );
            nl.layer_ptr = c2f;
            nl.channels = out_ch;
            current_in_ch = out_ch;

        } else if (layer_cfg.type == "nn.Upsample") {
            nl.type = layer_type::UPSAMPLE;
            int scale_factor = 2;

            auto upsample = std::make_shared<layers::upsample_layer>(
                scale_factor, layers::upsample_mode::NEAREST
            );
            nl.layer_ptr = upsample;
            // Upsample 不改变通道数
            nl.channels = current_in_ch;

        } else if (layer_cfg.type == "Concat") {
            nl.type = layer_type::CONCAT;
            int dim = static_cast<int>(layer_cfg.args[0]);

            auto concat = std::make_shared<layers::concat_layer>(dim);
            nl.layer_ptr = concat;

            // Concat 层的输出通道数是所有输入通道数之和
            // 当前层索引 = layers_.size()（即将添加的层）
            int current_idx = static_cast<int>(layers_.size());
            int concat_ch = 0;
            for (int from_idx : nl.from) {
                if (from_idx >= 0 && from_idx < static_cast<int>(layers_.size())) {
                    concat_ch += layers_[from_idx].channels;
                } else if (from_idx < 0) {
                    // -1 = 前一层, -2 = 前两层（相对当前层）
                    int target = current_idx + from_idx;
                    if (target >= 0 && target < static_cast<int>(layers_.size())) {
                        concat_ch += layers_[target].channels;
                    }
                }
            }
            nl.channels = concat_ch;
            current_in_ch = concat_ch;

        } else if (layer_cfg.type == "Detect") {
            nl.type = layer_type::DETECT;

            layers::detect_config det_cfg;
            det_cfg.num_classes = num_classes_;
            det_cfg.training = training_;

            auto detect = std::make_shared<layers::detect_head>(det_cfg);
            nl.layer_ptr = detect;

        } else {
            return mylib::result<void, AI::network::network_error>::failure(
                AI::network::network_error::invalid_argument);
        }

        layers_.push_back(std::move(nl));
    }

    return mylib::result<void, AI::network::network_error>::success();
}

inline mylib::result<void, AI::network::network_error> 
yolov8_network::init_layers() {
    // 初始化所有层的计算后端
    for (auto& layer : layers_) {
        switch (layer.type) {
            case layer_type::CONV: {
                auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(layer.layer_ptr);
                conv->backend = backend_;
                break;
            }
            case layer_type::C2F: {
                auto c2f = std::static_pointer_cast<layers::c2f_layer>(layer.layer_ptr);
                c2f->set_backend(backend_);
                break;
            }
            case layer_type::SPPF: {
                auto sppf = std::static_pointer_cast<layers::sppf_layer>(layer.layer_ptr);
                sppf->set_backend(backend_);
                break;
            }
            case layer_type::DETECT: {
                auto detect = std::static_pointer_cast<layers::detect_head>(layer.layer_ptr);
                detect->set_backend(backend_);
                break;
            }
            default:
                break;
        }
    }
    
    return mylib::result<void, AI::network::network_error>::success();
}

inline void yolov8_network::compute_layer_shapes() {
    // 按拓扑顺序计算每层的输出形状
    // current_height/current_width 跟踪当前特征图的空间尺寸

    int current_h = input_height_;
    int current_w = input_width_;
    int current_c = 3;  // 输入通道数

    for (int li = 0; li < static_cast<int>(layers_.size()); ++li) {
        auto& layer = layers_[li];

        // 多输入层（Concat）：高度/宽度从第一个输入继承
        if (layer.from.size() > 1 && layer.type != layer_type::DETECT) {
            auto [fc, fh, fw] = get_layer_shape(layer.from[0], li);
            if (fh > 0 && fw > 0) {
                current_h = fh;
                current_w = fw;
            }
        }

        switch (layer.type) {
            case layer_type::CONV: {
                auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(layer.layer_ptr);
                conv->set_input_shape(current_h, current_w);
                conv->init_weights();
                current_c = conv->out_channels;
                current_h = conv->output_height;
                current_w = conv->output_width;
                break;
            }
            case layer_type::C2F: {
                auto c2f_ptr = std::static_pointer_cast<layers::c2f_layer>(layer.layer_ptr);
                c2f_ptr->set_input_shape(current_h, current_w);
                // C2f 不改变空间尺寸，通道数在 build 时已设置
                current_c = layer.channels;
                break;
            }
            case layer_type::SPPF: {
                auto sppf_ptr = std::static_pointer_cast<layers::sppf_layer>(layer.layer_ptr);
                sppf_ptr->set_input_shape(current_h, current_w);
                // SPPF 不改变空间尺寸，通道数在 build 时已设置
                current_c = layer.channels;
                break;
            }
            case layer_type::UPSAMPLE: {
                auto upsample = std::static_pointer_cast<layers::upsample_layer>(layer.layer_ptr);
                upsample->set_input_shape(current_c, current_h, current_w);
                auto [uc, uh, uw] = upsample->get_output_shape();
                current_h = uh;
                current_w = uw;
                // Upsample 不改变通道数
                break;
            }
            case layer_type::CONCAT: {
                // 在初始化阶段就设置好 concat 的输入形状，避免并行 forward 时竞争
                auto concat = std::static_pointer_cast<layers::concat_layer>(layer.layer_ptr);
                std::vector<std::tuple<int, int, int>> concat_shapes;
                for (int from_idx : layer.from) {
                    auto [fc, fh, fw] = get_layer_shape(from_idx, li);
                    concat_shapes.push_back({fc, fh, fw});
                }
                concat->set_input_shapes(concat_shapes);
                auto [oc, oh, ow] = concat->get_output_shape();
                layer.channels = oc;
                layer.height = oh;
                layer.width = ow;
                current_c = oc;
                current_h = oh;
                current_w = ow;
                break;
            }
            case layer_type::DETECT: {
                // 在初始化阶段就设置好 detect 的输入形状，避免并行 forward 时竞争
                auto detect = std::static_pointer_cast<layers::detect_head>(layer.layer_ptr);
                std::vector<std::tuple<int, int, int>> detect_shapes;
                for (int from_idx : layer.from) {
                    auto [fc, fh, fw] = get_layer_shape(from_idx, li);
                    detect_shapes.push_back({fc, fh, fw});
                }
                detect->set_input_shapes(detect_shapes);
                break;
            }
        }

        layer.height = current_h;
        layer.width = current_w;
        layer.channels = current_c;
    }
}

// 辅助函数：将 YAML 的 from 索引映射到 layer_outputs 索引
// layer_outputs[0] = 网络输入, layer_outputs[i+1] = layers_[i] 的输出
// YAML 的 from 索引：-1 表示当前层的前一层（相对），N(>=0) 表示第 N 层（绝对）
inline int yolov8_network::resolve_from_index(int from_idx, int current_layer_idx) const {
    if (from_idx < 0) {
        // -1 = 前一层, -2 = 前两层（相对当前层）
        int target = current_layer_idx + from_idx;
        return target + 1;  // 转为 layer_outputs 索引（+1 因为 layer_outputs[0] 是输入）
    }
    return from_idx + 1;  // 绝对层索引 N → layer_outputs[N+1]
}

// 辅助函数：从 layer_outputs 获取指定 from 索引的输出
inline const std::vector<float>& yolov8_network::get_layer_output(
    const std::vector<std::vector<float>>& layer_outputs, int from_idx, int current_layer_idx
) const {
    int idx = resolve_from_index(from_idx, current_layer_idx);
    if (idx >= 0 && idx < static_cast<int>(layer_outputs.size())) {
        return layer_outputs[idx];
    }
    static const std::vector<float> empty;
    return empty;
}

// 辅助函数：获取指定 from 索引对应层的形状信息
inline std::tuple<int, int, int> yolov8_network::get_layer_shape(int from_idx, int current_layer_idx) const {
    if (from_idx < 0) {
        int target = current_layer_idx + from_idx;
        if (target >= 0 && target < static_cast<int>(layers_.size())) {
            return {layers_[target].channels, layers_[target].height, layers_[target].width};
        }
        return {3, input_height_, input_width_};
    }
    if (from_idx < static_cast<int>(layers_.size())) {
        return {layers_[from_idx].channels, layers_[from_idx].height, layers_[from_idx].width};
    }
    return {0, 0, 0};
}

inline std::vector<std::vector<float>>
yolov8_network::forward_features(const std::vector<float>& input) {
    // 输入: [3, H, W] 展平
    // 输出: 多尺度特征图（最后一个元素是 Detect 层的输出）

    int batch_size = 1;

    // 计算通道级并行线程数（单样本使用全部硬件线程）
    auto& pool_ref = thread::get_pool();
    int conv_threads = pool_ref.is_initialized()
        ? static_cast<int>(std::thread::hardware_concurrency())
        : 1;

    std::vector<std::vector<float>> layer_outputs;
    layer_outputs.push_back(input);

    for (int li = 0; li < static_cast<int>(layers_.size()); ++li) {
        auto& layer = layers_[li];
        std::vector<float> layer_output;

        switch (layer.type) {
            case layer_type::CONV: {
                auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(layer.layer_ptr);

                std::vector<float> layer_input;
                if (layer.from.empty() || (layer.from.size() == 1 && layer.from[0] == -1)) {
                    layer_input = layer_outputs.back();
                } else if (layer.from.size() == 1) {
                    layer_input = get_layer_output(layer_outputs, layer.from[0], li);
                }

                conv->forward(layer_input, batch_size, conv_threads);
                layer_output = conv->output;
                break;
            }
            case layer_type::C2F: {
                auto c2f = std::static_pointer_cast<layers::c2f_layer>(layer.layer_ptr);

                std::vector<float> layer_input;
                if (layer.from.empty() || (layer.from.size() == 1 && layer.from[0] == -1)) {
                    layer_input = layer_outputs.back();
                } else if (layer.from.size() == 1) {
                    layer_input = get_layer_output(layer_outputs, layer.from[0], li);
                }

                c2f->forward(layer_input, layer_output, batch_size, conv_threads);
                break;
            }
            case layer_type::SPPF: {
                auto sppf = std::static_pointer_cast<layers::sppf_layer>(layer.layer_ptr);

                std::vector<float> layer_input;
                if (layer.from.empty() || (layer.from.size() == 1 && layer.from[0] == -1)) {
                    layer_input = layer_outputs.back();
                } else if (layer.from.size() == 1) {
                    layer_input = get_layer_output(layer_outputs, layer.from[0], li);
                }

                sppf->forward(layer_input, layer_output, batch_size, conv_threads);
                break;
            }
            case layer_type::UPSAMPLE: {
                auto upsample = std::static_pointer_cast<layers::upsample_layer>(layer.layer_ptr);

                std::vector<float> layer_input;
                if (layer.from.empty() || (layer.from.size() == 1 && layer.from[0] == -1)) {
                    layer_input = layer_outputs.back();
                } else if (layer.from.size() == 1) {
                    layer_input = get_layer_output(layer_outputs, layer.from[0], li);
                }

                upsample->forward(layer_input, layer_output, batch_size);
                break;
            }
            case layer_type::CONCAT: {
                auto concat = std::static_pointer_cast<layers::concat_layer>(layer.layer_ptr);

                std::vector<std::vector<float>> multi_inputs;
                std::vector<std::tuple<int, int, int>> input_shapes;

                for (int from_idx : layer.from) {
                    const auto& out = get_layer_output(layer_outputs, from_idx, li);
                    if (!out.empty()) {
                        multi_inputs.push_back(out);
                        input_shapes.push_back(get_layer_shape(from_idx, li));
                    }
                }

                concat->set_input_shapes(input_shapes);
                concat->forward(multi_inputs, layer_output, batch_size);

                auto [out_c, out_h, out_w] = concat->get_output_shape();
                layer.channels = out_c;
                layer.height = out_h;
                layer.width = out_w;
                break;
            }
            case layer_type::DETECT: {
                auto detect = std::static_pointer_cast<layers::detect_head>(layer.layer_ptr);

                std::vector<std::vector<float>> feature_maps;
                std::vector<std::tuple<int, int, int>> shapes;

                for (int from_idx : layer.from) {
                    const auto& out = get_layer_output(layer_outputs, from_idx, li);
                    if (!out.empty()) {
                        feature_maps.push_back(out);
                        shapes.push_back(get_layer_shape(from_idx, li));
                    }
                }

                detect->set_input_shapes(shapes);

                if (training_) {
                    detect->forward_training(feature_maps, layer_output, batch_size);
                } else {
                    std::vector<layers::detection> dets;
                    detect->forward_inference(feature_maps, dets, batch_size);
                    for (const auto& det : dets) {
                        layer_output.push_back(det.x);
                        layer_output.push_back(det.y);
                        layer_output.push_back(det.w);
                        layer_output.push_back(det.h);
                        layer_output.push_back(det.confidence);
                        for (float p : det.class_probs) {
                            layer_output.push_back(p);
                        }
                    }
                }
                break;
            }
        }

        layer_outputs.push_back(layer_output);
    }

    return layer_outputs;
}

// ========== 批量前向传播实现 ==========
// 单调度器入口：主线程按拓扑序逐层调用算子 forward(batch_input, batch_size, num_threads)。
// - inputs: 输入样本列表，每个样本是 [C, H, W] 展平后的 vector<float>
// - batch_size: 样本数 N
// - num_threads: 算子内通道并行线程数（由调用者按 thread::pool 大小传入）
// 返回值：每个样本的最终层输出（已按 batch 维度拆分）
inline std::vector<std::vector<float>>
yolov8_network::forward_batch(
    const std::vector<std::vector<float>>& inputs,
    int batch_size,
    int num_threads)
{
    // layer_outputs[i] 保存第 i 层的批量输出（连续 [N, C, H, W] 内存块）
    // layer_outputs[0] = 网络输入（batch 维度已合并）
    std::vector<std::vector<float>> layer_outputs;
    layer_outputs.reserve(layers_.size() + 1);

    // ===== Batch 降维：将 N 个 [C, H, W] 拼接为 [N, C, H, W] 连续内存 =====
    if (inputs.empty()) return layer_outputs;
    const size_t single_size = inputs[0].size();

    print(MES::_log, "[forward_batch] 开始 batch_size={} single_size={}", batch_size, single_size);

    // 防御性检查：限制单个样本最大尺寸
    const size_t MAX_SINGLE_SIZE = 100000000;  // 100MB上限
    if (single_size > MAX_SINGLE_SIZE) {
        print(MES::_err, "[forward_batch] single_size超过上限");
        return layer_outputs;  // 过大，避免内存分配失败
    }

    // 防御性检查：限制batch总大小
    const size_t MAX_BATCH_SIZE = 128;
    if (batch_size > MAX_BATCH_SIZE) {
        batch_size = MAX_BATCH_SIZE;  // 限制batch大小
    }

    std::vector<float> batch_input;
    batch_input.reserve(static_cast<size_t>(batch_size) * single_size);
    for (int i = 0; i < batch_size; ++i) {
        // 防御：若某样本大小不一致，跳过填充（保持算子 assert 行为）
        if (inputs[i].size() == single_size) {
            batch_input.insert(batch_input.end(), inputs[i].begin(), inputs[i].end());
        } else {
            batch_input.insert(batch_input.end(), single_size, 0.0f);
        }
    }
    layer_outputs.push_back(std::move(batch_input));

    // ===== 主线程按拓扑序逐层调用算子 =====
    // 算子内部通过 thread::pool 做通道级切片 GEMM（Intra-op 并行）
    // 中间状态（input/output/col_buffer）写入各算子成员变量，
    // 单调度器模式下无并发访问，无需外部缓冲区机制。
    print(MES::_log, "正向传播 开始 batch_size={}", batch_size);
    for (int li = 0; li < static_cast<int>(layers_.size()); ++li) {
        auto& layer = layers_[li];
        std::string layer_name = "layer_" + std::to_string(li);  // 简化名称

        print(MES::_log, "正向传播 进入 {}", layer_name);

        std::vector<float> layer_output;

        switch (layer.type) {
            case layer_type::CONV: {
                auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(layer.layer_ptr);

                // 获取当前层输入（已合并 batch 维度）
                std::vector<float> layer_input;
                if (layer.from.empty() || (layer.from.size() == 1 && layer.from[0] == -1)) {
                    layer_input = layer_outputs.back();
                } else if (layer.from.size() == 1) {
                    layer_input = get_layer_output(layer_outputs, layer.from[0], li);
                }

                // 调用算子 forward：内部按输出通道切片提交 thread::pool 任务
                conv->forward(layer_input, batch_size, num_threads);
                layer_output = conv->output;
                break;
            }
            case layer_type::C2F: {
                auto c2f = std::static_pointer_cast<layers::c2f_layer>(layer.layer_ptr);

                std::vector<float> layer_input;
                if (layer.from.empty() || (layer.from.size() == 1 && layer.from[0] == -1)) {
                    layer_input = layer_outputs.back();
                } else if (layer.from.size() == 1) {
                    layer_input = get_layer_output(layer_outputs, layer.from[0], li);
                }

                c2f->forward(layer_input, layer_output, batch_size, num_threads);
                break;
            }
            case layer_type::SPPF: {
                auto sppf = std::static_pointer_cast<layers::sppf_layer>(layer.layer_ptr);

                std::vector<float> layer_input;
                if (layer.from.empty() || (layer.from.size() == 1 && layer.from[0] == -1)) {
                    layer_input = layer_outputs.back();
                } else if (layer.from.size() == 1) {
                    layer_input = get_layer_output(layer_outputs, layer.from[0], li);
                }

                sppf->forward(layer_input, layer_output, batch_size, num_threads);
                break;
            }
            case layer_type::UPSAMPLE: {
                auto upsample = std::static_pointer_cast<layers::upsample_layer>(layer.layer_ptr);

                std::vector<float> layer_input;
                if (layer.from.empty() || (layer.from.size() == 1 && layer.from[0] == -1)) {
                    layer_input = layer_outputs.back();
                } else if (layer.from.size() == 1) {
                    layer_input = get_layer_output(layer_outputs, layer.from[0], li);
                }

                upsample->forward(layer_input, layer_output, batch_size);
                break;
            }
            case layer_type::CONCAT: {
                auto concat = std::static_pointer_cast<layers::concat_layer>(layer.layer_ptr);

                std::vector<std::vector<float>> multi_inputs;
                for (int from_idx : layer.from) {
                    const auto& out = get_layer_output(layer_outputs, from_idx, li);
                    if (!out.empty()) {
                        multi_inputs.push_back(out);
                    }
                }
                // shapes 已在 compute_layer_shapes 阶段设置，此处不重复设置
                concat->forward(multi_inputs, layer_output, batch_size);
                auto [out_c, out_h, out_w] = concat->get_output_shape();
                layer.channels = out_c;
                layer.height = out_h;
                layer.width = out_w;
                break;
            }
            case layer_type::DETECT: {
                auto detect = std::static_pointer_cast<layers::detect_head>(layer.layer_ptr);
                std::vector<std::vector<float>> feature_maps;
                for (int from_idx : layer.from) {
                    const auto& out = get_layer_output(layer_outputs, from_idx, li);
                    if (!out.empty()) {
                        feature_maps.push_back(out);
                    }
                }
                if (training_) {
                    detect->forward_training(feature_maps, layer_output, batch_size);
                } else {
                    std::vector<layers::detection> dets;
                    detect->forward_inference(feature_maps, dets, batch_size);
                    for (const auto& det : dets) {
                        layer_output.push_back(det.x);
                        layer_output.push_back(det.y);
                        layer_output.push_back(det.w);
                        layer_output.push_back(det.h);
                        layer_output.push_back(det.confidence);
                        for (float p : det.class_probs) layer_output.push_back(p);
                    }
                }
                break;
            }
        }

        layer_outputs.push_back(std::move(layer_output));
        print(MES::_log, "正向传播 完成 {} output_size={}", layer_name, layer_outputs.back().size());
    }

    // ===== 按 batch 维度拆分最终输出 =====
    // 最终层输出 shape = [N, C_out, H_out, W_out]（连续内存）
    const std::vector<float>& final_out = layer_outputs.back();
    const size_t per_sample_size = final_out.size() / static_cast<size_t>(batch_size);

    std::vector<std::vector<float>> per_sample_outputs(batch_size);
    for (int i = 0; i < batch_size; ++i) {
        per_sample_outputs[i].assign(
            final_out.begin() + i * per_sample_size,
            final_out.begin() + (i + 1) * per_sample_size);
    }
    return per_sample_outputs;
}

// ========== network_base 接口实现 ==========

inline AI::network::result<void> yolov8_network::initialize() {
    if (layers_.empty()) {
        return AI::network::result<void>::failure(
            network_error::not_initialized, "网络为空");
    }
    
    state_ = network_state::INITIALIZED;
    return AI::network::result<void>::success();
}

inline void yolov8_network::reset() {
    // 重新初始化所有层
    for (auto& layer : layers_) {
        switch (layer.type) {
            case layer_type::CONV: {
                auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(layer.layer_ptr);
                conv->init_weights();
                break;
            }
            case layer_type::C2F: {
                // C2f 层的权重在内部 conv 层中
                break;
            }
            case layer_type::SPPF: {
                // SPPF 层没有可训练参数
                break;
            }
            default:
                break;
        }
    }
    
    state_ = network_state::CREATED;
}

inline network_info yolov8_network::get_info() const {
    network_info info;
    info.name = "yolov8_network";
    info.version = "1.0";
    info.type = network_type::NATIVE;
    info.state = state_;
    info.device = device_;
    info.total_params = get_parameter_count();
    info.trainable_params = info.total_params;
    return info;
}

inline tensor_spec yolov8_network::get_input_spec() const {
    tensor_spec spec;
    spec.shape = {3, input_height_, input_width_};
    spec.dtype = "float32";
    spec.name = "input";
    return spec;
}

inline tensor_spec yolov8_network::get_output_spec() const {
    tensor_spec spec;
    // 输出形状取决于检测头配置
    // 简化：假设输出为 [num_anchors, 4 + num_classes]
    spec.shape = {1, 4 + num_classes_};
    spec.dtype = "float32";
    spec.name = "output";
    return spec;
}

inline train_result yolov8_network::train(
    const std::vector<std::vector<float>>& inputs,
    const std::vector<std::vector<float>>& targets,
    int epochs,
    float learning_rate
) {
    train_result result;
    result.success = false;

    if (inputs.empty() || targets.empty()) {
        result.error_message = "训练数据为空";
        return result;
    }

    if (inputs.size() != targets.size()) {
        result.error_message = "输入和目标数量不匹配";
        return result;
    }

    state_ = network_state::TRAINING;
    training_ = true;

    const int batch_size = static_cast<int>(inputs.size());
    float total_loss = 0.0f;

    // 初始化库内线程池（用于算子内 Intra-op 并行）
    auto& pool = thread::get_pool();
    if (!pool.is_initialized()) {
        pool.init();
        print(MES::_inf, "线程池已初始化: {} 线程", std::thread::hardware_concurrency());
    }

    // 算子内通道并行线程数：单调度器模式下，主线程串行调度，
    // 算子内部按输出通道切片提交 thread::pool 任务，线程数 = 硬件并发数
    const int op_threads = static_cast<int>(std::thread::hardware_concurrency());

    for (int epoch = 0; epoch < epochs; ++epoch) {
        float epoch_loss = 0.0f;
        auto epoch_start = std::chrono::high_resolution_clock::now();

        // ========== 阶段1：批量前向传播（单调度器 + 算子内并行）==========
        // 一次 forward_batch 调用：主线程按拓扑序逐层调用算子 forward，
        // 算子内部通过 thread::pool 做通道级切片 GEMM，
        // 中间状态（input/output/col_buffer）保存在各算子成员变量中，
        // 供阶段2 batch backward 使用。
        auto batch_predictions = forward_batch(inputs, batch_size, op_threads);

        // ========== 阶段2：批量 Loss 计算与梯度聚合 ==========
        // 按样本计算 loss（保持与旧实现一致的均值平方差 loss），
        // 累加每样本梯度后取 batch 平均（Mini-batch SGD 标准）
        const auto& final_pred = batch_predictions.back();
        const size_t pred_size = final_pred.size();
        std::vector<float> batch_grad(pred_size, 0.0f);

        for (int i = 0; i < batch_size; ++i) {
            const auto& predictions = batch_predictions[i];
            if (predictions.empty()) continue;

            float pred_mean = 0.0f;
            for (float v : predictions) pred_mean += v;
            pred_mean /= static_cast<float>(predictions.size());

            float target_mean = 0.0f;
            for (float v : targets[i]) target_mean += v;
            target_mean /= static_cast<float>(targets[i].size());

            float diff = pred_mean - target_mean;
            epoch_loss += diff * diff;

            // 梯度累加：grad = 2 * (pred_mean - target_mean) / size
            float grad_scale = 2.0f * diff / static_cast<float>(predictions.size());
            for (size_t g = 0; g < pred_size; ++g) {
                batch_grad[g] += grad_scale;
            }
        }

        // batch 平均梯度（Mini-batch SGD 标准做法）
        if (batch_size > 0) {
            for (auto& g : batch_grad) g /= static_cast<float>(batch_size);
        }

        // ========== 阶段3：批量反向传播 ==========
        // 构造完整的 batch 梯度向量（大小 = batch_size * pred_size）
        std::vector<float> full_batch_grad(batch_size * pred_size, 0.0f);
        for (int i = 0; i < batch_size; ++i) {
            std::copy(batch_grad.begin(), batch_grad.end(),
                     full_batch_grad.begin() + i * pred_size);
        }

        std::vector<float> current_grad = std::move(full_batch_grad);
        for (int li = static_cast<int>(layers_.size()) - 1; li >= 0; --li) {
            auto& lyr = layers_[li];
            switch (lyr.type) {
                case layer_type::DETECT: {
                    auto detect = std::static_pointer_cast<layers::detect_head>(lyr.layer_ptr);
                    std::vector<std::vector<float>> grad_inputs;
                    detect->backward(current_grad, grad_inputs, batch_size);
                    current_grad.clear();
                    for (auto& gi : grad_inputs) {
                        current_grad.insert(current_grad.end(), gi.begin(), gi.end());
                    }
                    break;
                }
                case layer_type::CONCAT: {
                    auto concat = std::static_pointer_cast<layers::concat_layer>(lyr.layer_ptr);
                    std::vector<std::vector<float>> grad_inputs;
                    concat->backward(current_grad, grad_inputs, batch_size);
                    current_grad.clear();
                    for (auto& gi : grad_inputs) {
                        current_grad.insert(current_grad.end(), gi.begin(), gi.end());
                    }
                    break;
                }
                case layer_type::UPSAMPLE: {
                    auto upsample = std::static_pointer_cast<layers::upsample_layer>(lyr.layer_ptr);
                    std::vector<float> grad_input;
                    upsample->backward(current_grad, grad_input, batch_size);
                    current_grad = grad_input;
                    break;
                }
                case layer_type::SPPF: {
                    auto sppf = std::static_pointer_cast<layers::sppf_layer>(lyr.layer_ptr);
                    std::vector<float> grad_input;
                    sppf->backward(current_grad, grad_input, batch_size);
                    current_grad = grad_input;
                    break;
                }
                case layer_type::C2F: {
                    auto c2f = std::static_pointer_cast<layers::c2f_layer>(lyr.layer_ptr);
                    std::vector<float> grad_input;
                    c2f->backward(current_grad, grad_input, batch_size);
                    current_grad = grad_input;
                    break;
                }
                case layer_type::CONV: {
                    auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(lyr.layer_ptr);
                    std::vector<float> grad_input;
                    // backward 内部按通道切片提交 thread::pool（op_threads）
                    conv->backward(current_grad, &grad_input, batch_size, op_threads);
                    current_grad = grad_input;
                    break;
                }
            }
        }

        // ========== 阶段4：权重更新（按层串行，避免权重矩阵竞争）==========
        // 注：权重梯度 dw/db 在 batch backward 中已累积，update_weights 一次应用
        for (auto& lyr : layers_) {
            if (lyr.type == layer_type::CONV) {
                auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(lyr.layer_ptr);
                conv->update_weights(learning_rate);
            } else if (lyr.type == layer_type::C2F) {
                auto c2f = std::static_pointer_cast<layers::c2f_layer>(lyr.layer_ptr);
                c2f->update_weights(learning_rate);
            } else if (lyr.type == layer_type::SPPF) {
                auto sppf = std::static_pointer_cast<layers::sppf_layer>(lyr.layer_ptr);
                sppf->update_weights(learning_rate);
            }
        }

        epoch_loss /= static_cast<float>(batch_size);
        total_loss += epoch_loss;

        auto epoch_end = std::chrono::high_resolution_clock::now();
        float epoch_sec = std::chrono::duration<float>(epoch_end - epoch_start).count();
        float avg_ms = (epoch_sec * 1000.0f) / static_cast<float>(batch_size);

        print(MES::_inf, "[{}/{}] 耗时 {:.1f}s", epoch + 1, epochs, epoch_sec);
        print(MES::_inf, "Epoch {}/{} | loss: {:.6f} | {:.1f}ms/sample | {:.1f}s total | {} samples",
              epoch + 1, epochs, epoch_loss, avg_ms, epoch_sec, batch_size);
        result.loss_history.push_back(epoch_loss);
    }
    
    result.final_loss = total_loss / epochs;
    result.epochs_completed = epochs;
    result.success = true;
    
    state_ = network_state::TRAINED;
    training_ = false;
    
    return result;
}

inline train_result yolov8_network::train(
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
    train_result result;
    result.success = false;

    if (train_inputs.empty() || train_targets.empty()) {
        result.error_message = "训练数据为空";
        return result;
    }
    if (train_inputs.size() != train_targets.size()) {
        result.error_message = "输入和目标数量不匹配";
        return result;
    }

    state_ = network_state::TRAINING;
    training_ = true;

    const int num_samples = static_cast<int>(train_inputs.size());
    if (batch_size <= 0 || batch_size > num_samples) {
        batch_size = num_samples;
    }
    const int total_batches = (num_samples + batch_size - 1) / batch_size;

    // 初始化库内线程池（用于算子内 Intra-op 并行）
    auto& pool = thread::get_pool();
    if (!pool.is_initialized()) {
        pool.init();
        print(MES::_inf, "线程池已初始化: {} 线程", std::thread::hardware_concurrency());
    }

    // 算子内通道并行线程数：单调度器模式下 = 硬件并发数
    const int op_threads = static_cast<int>(std::thread::hardware_concurrency());

    float total_loss = 0.0f;

    // 初始化损失配置（P2：支持动态权重调整和小目标增强）
    loss_config loss_cfg = loss_config::yolov8_default();

    for (int epoch = 0; epoch < epochs; ++epoch) {
        float epoch_loss = 0.0f;
        int actual_batch_count = 0;
        auto epoch_start = std::chrono::high_resolution_clock::now();
        double total_fwd_time = 0.0, total_bwd_time = 0.0;

        // P2：动态权重调整（训练前期降低box_weight，逐步提升）
        float current_box_weight = loss_cfg.dynamic_cfg.get_box_weight(epoch, epochs);
        float current_cls_weight = loss_cfg.assign_cfg.cls_weight;
        float current_dfl_weight = loss_cfg.assign_cfg.dfl_weight;

        // ========== mini-batch 循环（单调度器 + 算子内并行）==========
        for (int start = 0, batch_idx = 0; start < num_samples; start += batch_size, ++batch_idx) {
            const int end = std::min(start + batch_size, num_samples);
            const int cur_bs = end - start;

            // ===== 阶段1：批量前向传播 =====
            print(MES::_log, "[训练] 阶段1 开始 batch_idx={}", batch_idx);
            auto fwd_start = std::chrono::high_resolution_clock::now();
            // 提取当前 mini-batch 的样本子集
            std::vector<std::vector<float>> batch_inputs(
                train_inputs.begin() + start,
                train_inputs.begin() + end);

            // 一次 forward_batch：主线程按拓扑序逐层调用算子，
            // 算子内部通过 thread::pool 做通道级切片 GEMM
            auto batch_predictions = forward_batch(batch_inputs, cur_bs, op_threads);
            double fwd_time = std::chrono::duration<double>(
                std::chrono::high_resolution_clock::now() - fwd_start).count();

            // ===== 阶段2：批量 Loss 与梯度聚合（Mini-batch SGD）=====
            print(MES::_log, "[训练] 阶段2 开始 损失计算");
            const auto& final_pred = batch_predictions.back();
            const size_t pred_size = final_pred.size();

            // ========== 特征图解码（修复损失计算） ==========
            // forward_training输出的是flatten特征图，需要解码为检测框格式
            std::vector<std::vector<float>> decoded_predictions;
            decoded_predictions.reserve(cur_bs);  // 预分配但不初始化

            // 获取detect层的配置信息
            std::vector<std::tuple<int, int, int>> detect_input_shapes;
            std::vector<int> detect_strides = {8, 16, 32};  // YOLOv8默认步长
            int detect_reg_max = 16;  // DFL分布桶数量

            // 从网络层中找到detect层，获取input_shapes
            for (const auto& lyr : layers_) {
                if (lyr.type == layer_type::DETECT) {
                    auto detect = std::static_pointer_cast<layers::detect_head>(lyr.layer_ptr);
                    detect_input_shapes = detect->get_input_shapes();
                    const auto& cfg = detect->get_config();
                    detect_strides = cfg.strides;
                    detect_reg_max = cfg.reg_max;
                    break;
                }
            }

            // 防御性检查：确保input_shapes已设置
            std::vector<std::vector<float>> batch_grads;
            float batch_loss = 0.0f;

            if (detect_input_shapes.empty()) {
                // 如果input_shapes为空，使用默认配置（不应发生，但避免崩溃）
                print(MES::_log, "警告：detect_input_shapes为空，跳过解码");
                batch_loss = 0.0f;  // 损失设为0

                // 防御性检查：限制pred_size
                const size_t MAX_GRAD_SIZE = 100000000;  // 100MB上限
                size_t safe_size = (std::min)(pred_size, static_cast<size_t>(MAX_GRAD_SIZE));

                batch_grads.resize(cur_bs);
                for (int i = 0; i < cur_bs; ++i) {
                    batch_grads[i].resize(safe_size, 0.0f);
                }
            } else {
                decoded_predictions.resize(cur_bs);  // 在并行前resize

                // 并行解码batch样本（使用线程池）
                auto& pool = thread::get_pool();
                std::vector<thread::task_token<void>> decode_tokens;
                decode_tokens.reserve(cur_bs);

                for (int i = 0; i < cur_bs; ++i) {
                    decode_tokens.push_back(pool.submit([&, i]() {
                        layers::detect_head::decode_training_output(
                            batch_predictions[i],      // forward_training的输出
                            detect_input_shapes,       // 三个尺度的特征图形状
                            detect_strides,            // 步长 [8, 16, 32]
                            detect_reg_max,            // reg_max
                            num_classes_,              // 类别数
                            decoded_predictions[i]     // 输出：解码后的检测框
                        );
                    }));
                }

                // 等待所有解码任务完成
                for (auto& token : decode_tokens) {
                    token.wait();
                }

                // P0+P1+P2：使用完整YOLOv8损失（CIoU + BCE + DFL）
                // 支持动态权重调整和小目标增强
                batch_loss = layers::detect_head::compute_yolov8_loss_batch(
                    decoded_predictions,  // 使用解码后的检测框格式
                    std::vector<std::vector<float>>(train_targets.begin() + start, train_targets.begin() + end),
                    num_classes_,
                    detect_reg_max,
                    current_box_weight,
                    current_cls_weight,
                    current_dfl_weight,
                    batch_grads,
                    loss_cfg.small_obj_cfg
                );
            }

            // 梯度聚合：将batch_grads合并为单个向量（用于反向传播）
            // batch_grads包含每个样本的梯度，需要合并为完整batch梯度向量
            std::vector<float> full_batch_grad;
            if (!batch_grads.empty()) {
                full_batch_grad.reserve(batch_grads.size() * pred_size);
                for (const auto& grad : batch_grads) {
                    full_batch_grad.insert(full_batch_grad.end(), grad.begin(), grad.end());
                }
            } else {
                // 防御性检查：限制梯度向量大小
                const size_t MAX_GRAD_SIZE = 100000000;  // 100MB上限
                size_t safe_grad_size = (std::min)(static_cast<size_t>(cur_bs) * pred_size, MAX_GRAD_SIZE);

                full_batch_grad.resize(safe_grad_size, 0.0f);
            }

            // ===== 阶段3：批量反向传播 =====
            auto bwd_start = std::chrono::high_resolution_clock::now();
            print(MES::_inf, "反向传播 开始 cur_bs={}", cur_bs);
            std::vector<float> current_grad = std::move(full_batch_grad);
            print(MES::_inf, "反向传播 初始梯度大小={}", current_grad.size());
            for (int li = static_cast<int>(layers_.size()) - 1; li >= 0; --li) {
                auto& lyr = layers_[li];
                switch (lyr.type) {
                    case layer_type::DETECT: {
                        auto detect = std::static_pointer_cast<layers::detect_head>(lyr.layer_ptr);
                        print(MES::_log, "反向传播 DETECT 开始 backward");
                        std::vector<std::vector<float>> grad_inputs;
                        detect->backward(current_grad, grad_inputs, cur_bs);
                        print(MES::_log, "反向传播 DETECT backward完成 grad_inputs.size={}", grad_inputs.size());

                        // 预分配内存避免多次重新分配
                        size_t total_size = 0;
                        for (const auto& gi : grad_inputs) {
                            total_size += gi.size();
                        }
                        current_grad.clear();
                        current_grad.reserve(total_size);
                        for (const auto& gi : grad_inputs) {
                            current_grad.insert(current_grad.end(), gi.begin(), gi.end());
                        }
                        print(MES::_log, "反向传播 DETECT 完成 grad_size={}", current_grad.size());
                        break;
                    }
                    case layer_type::CONCAT: {
                        auto concat = std::static_pointer_cast<layers::concat_layer>(lyr.layer_ptr);
                        print(MES::_inf, "反向传播 CONCAT 开始 backward");
                        std::vector<std::vector<float>> grad_inputs;
                        concat->backward(current_grad, grad_inputs, cur_bs);

                        // 预分配内存避免多次重新分配
                        size_t total_size = 0;
                        for (const auto& gi : grad_inputs) {
                            total_size += gi.size();
                        }
                        current_grad.clear();
                        current_grad.reserve(total_size);
                        for (const auto& gi : grad_inputs) {
                            current_grad.insert(current_grad.end(), gi.begin(), gi.end());
                        }
                        print(MES::_log, "反向传播 CONCAT 完成 grad_size={}", current_grad.size());
                        break;
                    }
                    case layer_type::UPSAMPLE: {
                        auto upsample = std::static_pointer_cast<layers::upsample_layer>(lyr.layer_ptr);
                        std::vector<float> grad_input;
                        upsample->backward(current_grad, grad_input, cur_bs);
                        current_grad = grad_input;
                        print(MES::_log, "反向传播 UPSAMPLE 完成 grad_size={}", current_grad.size());
                        break;
                    }
                    case layer_type::SPPF: {
                        auto sppf = std::static_pointer_cast<layers::sppf_layer>(lyr.layer_ptr);
                        std::vector<float> grad_input;
                        sppf->backward(current_grad, grad_input, cur_bs);
                        current_grad = grad_input;
                        print(MES::_log, "反向传播 SPPF 完成 grad_size={}", current_grad.size());
                        break;
                    }
                    case layer_type::C2F: {
                        auto c2f = std::static_pointer_cast<layers::c2f_layer>(lyr.layer_ptr);
                        std::vector<float> grad_input;
                        c2f->backward(current_grad, grad_input, cur_bs);
                        current_grad = grad_input;
                        print(MES::_log, "反向传播 C2F 完成 grad_size={}", current_grad.size());
                        break;
                    }
                    case layer_type::CONV: {
                        auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(lyr.layer_ptr);
                        std::vector<float> grad_input;
                        conv->backward(current_grad, &grad_input, cur_bs, op_threads);
                        current_grad = grad_input;
                        print(MES::_log, "反向传播 CONV 完成 grad_size={}", current_grad.size());
                        break;
                    }
                }
            }

            print(MES::_log, "反向传播 全部完成");
            double bwd_time = std::chrono::duration<double>(
                std::chrono::high_resolution_clock::now() - bwd_start).count();

            // ===== 阶段4：权重更新（按层串行）=====
            for (auto& lyr : layers_) {
                if (lyr.type == layer_type::CONV) {
                    auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(lyr.layer_ptr);
                    conv->update_weights(learning_rate);
                } else if (lyr.type == layer_type::C2F) {
                    auto c2f = std::static_pointer_cast<layers::c2f_layer>(lyr.layer_ptr);
                    c2f->update_weights(learning_rate);
                } else if (lyr.type == layer_type::SPPF) {
                    auto sppf = std::static_pointer_cast<layers::sppf_layer>(lyr.layer_ptr);
                    sppf->update_weights(learning_rate);
                }
            }

            batch_loss /= static_cast<float>(cur_bs);
            epoch_loss += batch_loss;
            ++actual_batch_count;

            // ===== 进度输出（每 batch 一行）=====
            total_fwd_time += fwd_time;
            total_bwd_time += bwd_time;
            double avg_batch = (total_fwd_time + total_bwd_time) / actual_batch_count;
            double eta = avg_batch * (total_batches - actual_batch_count);
            print(MES::_inf, "Batch [{:>3}/{}]  Fwd▶ {:5.2f}s  Bwd◀ {:5.2f}s  Loss {:.4f}  ETA {:5.1f}s",
                  actual_batch_count, total_batches, fwd_time, bwd_time, batch_loss, eta);

            if (on_batch_end) {
                on_batch_end(actual_batch_count, total_batches, batch_loss);
            }
        }

        epoch_loss /= static_cast<float>(actual_batch_count);
        total_loss += epoch_loss;

        auto epoch_end = std::chrono::high_resolution_clock::now();
        float epoch_sec = std::chrono::duration<float>(epoch_end - epoch_start).count();
        float avg_ms = (epoch_sec * 1000.0f) / static_cast<float>(num_samples);

        print(MES::_inf, "[{}/{}] 耗时 {:.1f}s", epoch + 1, epochs, epoch_sec);
        print(MES::_inf, "Epoch {}/{} | loss: {:.6f} | {:.1f}ms/sample | {:.1f}s total | {} batches, {} samples",
              epoch + 1, epochs, epoch_loss, avg_ms, epoch_sec, actual_batch_count, num_samples);
        result.loss_history.push_back(epoch_loss);

        // ========== 验证（单调度器批量推理）==========
        float val_loss = -1.0f;
        if (!val_inputs.empty() && !val_targets.empty()) {
            val_loss = 0.0f;
            // 验证阶段：禁用 training_ 标志，避免 detect_head 走 training 路径
            bool prev_training = training_;
            training_ = false;
            auto val_predictions = forward_batch(val_inputs, static_cast<int>(val_inputs.size()), op_threads);
            training_ = prev_training;

            for (size_t i = 0; i < val_inputs.size(); ++i) {
                const auto& out = val_predictions[i];
                if (out.empty()) continue;
                float p_mean = 0.0f;
                for (float v : out) p_mean += v;
                p_mean /= static_cast<float>(out.size());
                float t_mean = 0.0f;
                for (float v : val_targets[i]) t_mean += v;
                t_mean /= static_cast<float>(val_targets[i].size());
                float d = p_mean - t_mean;
                val_loss += d * d;
            }
            val_loss /= static_cast<float>(val_inputs.size());
            print(MES::_inf, "  验证 loss: {:.6f} ({} 张)", val_loss, val_inputs.size());
        }

        if (on_epoch_end) {
            on_epoch_end(epoch, epoch_loss, val_loss >= 0 ? val_loss : epoch_loss);
        }
        result.epochs_completed = epoch + 1;
    }

    result.final_loss = total_loss / epochs;
    result.success = true;
    state_ = network_state::TRAINED;
    training_ = false;

    return result;
}

inline inference_result yolov8_network::predict(const std::vector<float>& input) {
    inference_result result;
    auto start = std::chrono::high_resolution_clock::now();
    
    auto features = forward_features(input);
    
    if (!features.empty()) {
        result.output = features.back();
    }
    
    auto end = std::chrono::high_resolution_clock::now();
    result.inference_time_ms = std::chrono::duration<float, std::milli>(end - start).count();
    result.success = true;
    
    return result;
}

inline batch_inference_result yolov8_network::predict_batch(
    const std::vector<std::vector<float>>& inputs
) {
    batch_inference_result result;
    result.batch_size = static_cast<int>(inputs.size());
    result.outputs.reserve(inputs.size());

    auto start = std::chrono::high_resolution_clock::now();

    // 单调度器批量推理：一次 forward_batch 调用，
    // 主线程按拓扑序逐层调用算子 forward(batch_input, batch_size, op_threads)，
    // 算子内部通过 thread::pool 做通道级切片 GEMM。
    if (!inputs.empty()) {
        // 推理阶段：禁用 training_ 标志，detect_head 走 inference 路径
        bool prev_training = training_;
        training_ = false;

        // 算子内通道并行线程数 = 硬件并发数（与 train 保持一致）
        int op_threads = static_cast<int>(std::thread::hardware_concurrency());
        // 兜底：若线程池未初始化，使用串行
        if (!thread::get_pool().is_initialized()) op_threads = 1;

        auto batch_predictions = forward_batch(inputs, result.batch_size, op_threads);
        training_ = prev_training;

        // 移动结果到输出
        for (auto& pred : batch_predictions) {
            result.outputs.push_back(std::move(pred));
        }
    }

    auto end = std::chrono::high_resolution_clock::now();
    result.total_time_ms = std::chrono::duration<float, std::milli>(end - start).count();
    result.avg_time_ms = result.batch_size > 0
        ? result.total_time_ms / result.batch_size
        : 0.0f;
    result.success = true;

    return result;
}

inline AI::network::result<void> yolov8_network::save(const std::string& path) {
    try {
        std::ofstream ofs(path);
        if (!ofs.is_open()) {
            return AI::network::result<void>::failure(
                AI::network::network_error::file_write_error, "无法打开文件: " + path);
        }
        
        nlohmann::json j;
        j["type"] = "yolov8";
        j["num_classes"] = num_classes_;
        j["input_height"] = input_height_;
        j["input_width"] = input_width_;
        j["num_layers"] = layers_.size();
        
        ofs << j.dump(4);
        ofs.close();
        
        return AI::network::result<void>::success();
    } catch (const std::exception& e) {
        return AI::network::result<void>::failure(
            AI::network::network_error::file_write_error, "保存失败: " + std::string(e.what()));
    }
}

inline AI::network::result<void> yolov8_network::load(const std::string& path) {
    try {
        std::ifstream ifs(path);
        if (!ifs.is_open()) {
            return AI::network::result<void>::failure(
                AI::network::network_error::file_not_found, "无法打开文件: " + path);
        }
        
        nlohmann::json j;
        ifs >> j;
        ifs.close();
        
        if (j["type"] != "yolov8") {
            return AI::network::result<void>::failure(
                AI::network::network_error::invalid_dimension, "不是 YOLOv8 模型文件");
        }
        
        num_classes_ = j["num_classes"];
        input_height_ = j["input_height"];
        input_width_ = j["input_width"];
        
        return AI::network::result<void>::success();
    } catch (const std::exception& e) {
        return AI::network::result<void>::failure(
            AI::network::network_error::file_not_found, "加载失败: " + std::string(e.what()));
    }
}

inline std::vector<float> yolov8_network::get_parameters() const {
    // 简化实现：返回空参数
    return {};
}

inline void yolov8_network::set_parameters(const std::vector<float>& params) {
    // 简化实现：忽略参数
}

inline size_t yolov8_network::get_parameter_count() const {
    size_t count = 0;
    for (const auto& layer : layers_) {
        switch (layer.type) {
            case layer_type::CONV: {
                auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(layer.layer_ptr);
                count += conv->weights.size() + conv->bias.size();
                break;
            }
            case layer_type::C2F: {
                // C2f 层的参数在内部 conv 层中
                break;
            }
            default:
                break;
        }
    }
    return count;
}

inline void yolov8_network::summary() const {
    print(MES::_inf, "===== YOLOv8 网络结构 =====");
    print(MES::_inf, "  输入: [3, {}, {}]", input_height_, input_width_);
    print(MES::_inf, "  类别数: {}", num_classes_);
    print(MES::_inf, "  层数: {}", layers_.size());
    print(MES::_inf, "  参数量: {}", get_parameter_count());
    
    for (const auto& layer : layers_) {
        std::string type_str;
        switch (layer.type) {
            case layer_type::CONV: type_str = "Conv"; break;
            case layer_type::C2F: type_str = "C2f"; break;
            case layer_type::SPPF: type_str = "SPPF"; break;
            case layer_type::UPSAMPLE: type_str = "Upsample"; break;
            case layer_type::CONCAT: type_str = "Concat"; break;
            case layer_type::DETECT: type_str = "Detect"; break;
        }
        print(MES::_inf, "  [{}] {} ({})", layer.index, type_str, 
              "from: " + (layer.from.empty() ? "-1" : std::to_string(layer.from[0])));
    }
    print(MES::_inf, "===========================");
}

inline AI::network::result<void> yolov8_network::validate_input(const std::vector<float>& input) const {
    size_t expected = 3 * input_height_ * input_width_;
    if (input.size() != expected) {
        return AI::network::result<void>::failure(
            network_error::invalid_dimension,
            "输入维度不匹配: 期望 " + std::to_string(expected) +
            ", 实际 " + std::to_string(input.size()));
    }
    return AI::network::result<void>::success();
}

inline std::vector<std::string> yolov8_network::get_layer_names() const {
    std::vector<std::string> names;
    for (const auto& layer : layers_) {
        names.push_back("layer_" + std::to_string(layer.index));
    }
    return names;
}

} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI
