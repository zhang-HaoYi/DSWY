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
#include "../../core/scheduler.h"
#include "../../core/dag_scheduler.h"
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
    yolov8_network(yolov8_network&&) = default;
    yolov8_network(const yolov8_network&) = delete;
    yolov8_network& operator=(yolov8_network&&) = default;
    yolov8_network& operator=(const yolov8_network&) = delete;
    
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

    // DAG 执行引擎（算子间并行）
    AI::network::core::dag_scheduler dag_scheduler_;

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

    // ----- DAG 辅助方法 -----

    // 从 from 索引构建 DAG 依赖关系
    void build_dag_dependencies(std::vector<std::vector<int>>& deps) const;

    // 获取层输入（从 layer_outputs 中根据 from 索引收集）
    std::vector<float> collect_layer_input(
        const network_layer& layer, int li,
        const std::vector<std::vector<float>>& layer_outputs) const;

    // 注册 DAG 前向节点（conv prepare + slice）
    void register_dag_forward_conv(int li,
        const std::shared_ptr<AI::network::layers::conv2d_layer>& conv,
        std::vector<std::vector<float>>& layer_outputs,
        int batch_size);
    void register_dag_forward_c2f(int li,
        const std::shared_ptr<layers::c2f_layer>& c2f,
        std::vector<std::vector<float>>& layer_outputs,
        int batch_size);
    void register_dag_forward_sppf(int li,
        const std::shared_ptr<layers::sppf_layer>& sppf,
        std::vector<std::vector<float>>& layer_outputs,
        int batch_size);
    void register_dag_forward_upsample(int li,
        const std::shared_ptr<layers::upsample_layer>& upsample,
        std::vector<std::vector<float>>& layer_outputs,
        int batch_size);
    void register_dag_forward_concat(int li,
        const std::shared_ptr<layers::concat_layer>& concat,
        std::vector<std::vector<float>>& layer_outputs,
        int batch_size);
    void register_dag_forward_detect(int li,
        const std::shared_ptr<layers::detect_head>& detect,
        std::vector<std::vector<float>>& layer_outputs,
        int batch_size);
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

// ============================================================================
// DAG 辅助函数
// ============================================================================

// 从 from 索引构建 DAG 依赖关系
// deps[li] = 层 li 依赖的前置层索引列表
inline void yolov8_network::build_dag_dependencies(std::vector<std::vector<int>>& deps) const {
    deps.resize(layers_.size());
    for (int li = 0; li < static_cast<int>(layers_.size()); ++li) {
        auto& layer = layers_[static_cast<size_t>(li)];
        if (layer.from.empty()) {
            // 无显式依赖：隐式依赖前一层（根节点除外）
            if (li > 0) {
                deps[static_cast<size_t>(li)].push_back(li - 1);
            }
        } else {
            for (int from_idx : layer.from) {
                int resolved = resolve_from_index(from_idx, li);
                // resolved 是 layer_outputs 索引, resolved-1 是 layer 索引
                // resolved==0 表示网络输入, 非层依赖, 跳过
                if (resolved > 0) {
                    deps[static_cast<size_t>(li)].push_back(resolved - 1);
                }
            }
        }
    }
}

// 从 layer_outputs 中根据 from 索引收集层输入
// 对单输入层（CONV/C2F/SPPF/UPSAMPLE）：返回 from[0] 对应的输出
// 对多输入层（CONCAT/DETECT）：拼接多个来源的输出
inline std::vector<float> yolov8_network::collect_layer_input(
    const network_layer& layer, int li,
    const std::vector<std::vector<float>>& layer_outputs) const {
    
    if (layer.from.empty()) {
        // 依赖前一层（或根节点依赖输入 layer_outputs[0]）
        return layer_outputs[static_cast<size_t>(li) > 0 ? static_cast<size_t>(li) : 0];
    }
    
    // 单输入层
    if (layer.from.size() == 1) {
        int resolved = resolve_from_index(layer.from[0], li);
        return layer_outputs[static_cast<size_t>(resolved)];
    }
    
    // 多输入层（CONCAT/DETECT）：拼接
    std::vector<float> combined;
    for (int from_idx : layer.from) {
        int resolved = resolve_from_index(from_idx, li);
        auto& src = layer_outputs[static_cast<size_t>(resolved)];
        combined.insert(combined.end(), src.begin(), src.end());
    }
    return combined;
}

// ----- DAG 前向节点注册 -----

inline void yolov8_network::register_dag_forward_conv(int li,
    const std::shared_ptr<AI::network::layers::conv2d_layer>& conv,
    std::vector<std::vector<float>>& layer_outputs,
    int batch_size) {
    
    // 确保输出缓冲区已预分配
    int spatial = (conv->kernel_size == 1 && conv->stride == 1 && conv->padding == 0)
        ? conv->input_height * conv->input_width
        : conv->output_height * conv->output_width;
    layer_outputs[static_cast<size_t>(li) + 1].resize(
        static_cast<size_t>(batch_size) * conv->out_channels * spatial);
    
    // 使用位图管理器的负载感知切片决策
    auto& sched = AI::network::core::ai_scheduler::get_instance();
    int num_subtasks = sched.bitmap().decide_subtask_count(conv->out_channels);
    
    dag_scheduler_.set_node_fn(li,
        // prepare_fn (在 inter-op 任务中同步执行)
        [this, conv, li, &layer_outputs, batch_size](int) {
            auto& layer_def = this->layers_[static_cast<size_t>(li)];
            std::vector<float> input = this->collect_layer_input(layer_def, li, layer_outputs);
            // 保存输入到成员变量，供反向传播使用
            conv->input = input;
            conv->forward_prepare_batch(input, batch_size,
                                        layer_outputs[static_cast<size_t>(li) + 1],
                                        const_cast<std::vector<float>&>(conv->col_buffer));
            // 保存输出到成员变量，供反向传播使用
            conv->output = layer_outputs[static_cast<size_t>(li) + 1];
        },
        // subtask_fn (在 inter-op 子任务中执行)
        [this, conv, li, &layer_outputs, batch_size](int slice_id, int total) {
            // 注意：subtask_fn 不需要单独更新 input/output，因为 prepare_fn 会先执行
            // 这里直接使用已经准备好的 col_buffer 和 layer_outputs
            conv->forward_slice(slice_id, total, conv->input, batch_size,
                                layer_outputs[static_cast<size_t>(li) + 1],
                                const_cast<std::vector<float>&>(conv->col_buffer));
        },
        num_subtasks
    );
}

inline void yolov8_network::register_dag_forward_c2f(int li,
    const std::shared_ptr<layers::c2f_layer>& c2f,
    std::vector<std::vector<float>>& layer_outputs,
    int batch_size) {
    
    // C2F 层整体作为单个 inter-op 节点
    layer_outputs[static_cast<size_t>(li) + 1].resize(
        static_cast<size_t>(batch_size) * c2f->get_out_channels() * c2f->get_output_height() * c2f->get_output_width());
    
    dag_scheduler_.set_node_fn(li,
        [this, c2f, li, &layer_outputs, batch_size](int) {
            auto& layer_def = this->layers_[static_cast<size_t>(li)];
            std::vector<float> input = this->collect_layer_input(layer_def, li, layer_outputs);
            // 保存输入到成员变量，供反向传播使用
            c2f->input = input;
            c2f->forward(input, layer_outputs[static_cast<size_t>(li) + 1], batch_size, 1);
            // 保存输出到成员变量，供反向传播使用
            c2f->output = layer_outputs[static_cast<size_t>(li) + 1];
        },
        nullptr,  // 无 subtask
        0        // 无切片
    );
}

inline void yolov8_network::register_dag_forward_sppf(int li,
    const std::shared_ptr<layers::sppf_layer>& sppf,
    std::vector<std::vector<float>>& layer_outputs,
    int batch_size) {
    
    layer_outputs[static_cast<size_t>(li) + 1].resize(
        static_cast<size_t>(batch_size) * sppf->get_out_channels() * sppf->get_output_height() * sppf->get_output_width());
    
    dag_scheduler_.set_node_fn(li,
        [this, sppf, li, &layer_outputs, batch_size](int) {
            auto& layer_def = this->layers_[static_cast<size_t>(li)];
            std::vector<float> input = this->collect_layer_input(layer_def, li, layer_outputs);
            // 保存输入到成员变量，供反向传播使用
            sppf->input = input;
            sppf->forward(input, layer_outputs[static_cast<size_t>(li) + 1], batch_size, 1);
            // 保存输出到成员变量，供反向传播使用
            sppf->output = layer_outputs[static_cast<size_t>(li) + 1];
        },
        nullptr,
        0
    );
}

inline void yolov8_network::register_dag_forward_upsample(int li,
    const std::shared_ptr<layers::upsample_layer>& upsample,
    std::vector<std::vector<float>>& layer_outputs,
    int batch_size) {
    
    int spatial = upsample->get_output_height() * upsample->get_output_width();
    layer_outputs[static_cast<size_t>(li) + 1].resize(
        static_cast<size_t>(batch_size) * upsample->get_output_channels() * spatial);
    
    dag_scheduler_.set_node_fn(li,
        [this, upsample, li, &layer_outputs, batch_size](int) {
            auto& layer_def = this->layers_[static_cast<size_t>(li)];
            std::vector<float> input = this->collect_layer_input(layer_def, li, layer_outputs);
            // 保存输入到成员变量，供反向传播使用
            upsample->input = input;
            upsample->forward(input, layer_outputs[static_cast<size_t>(li) + 1], batch_size);
            // 保存输出到成员变量，供反向传播使用
            upsample->output = layer_outputs[static_cast<size_t>(li) + 1];
        },
        nullptr,
        0
    );
}

inline void yolov8_network::register_dag_forward_concat(int li,
    const std::shared_ptr<layers::concat_layer>& concat,
    std::vector<std::vector<float>>& layer_outputs,
    int batch_size) {
    
    // 多输入：从 from 索引收集所有输入
    auto& layer_def = this->layers_[static_cast<size_t>(li)];
    std::vector<std::vector<float>> multi_inputs;
    for (int from_idx : layer_def.from) {
        int resolved = resolve_from_index(from_idx, li);
        multi_inputs.push_back(layer_outputs[static_cast<size_t>(resolved)]);
    }
    
    layer_outputs[static_cast<size_t>(li) + 1].resize(
        static_cast<size_t>(batch_size) * concat->get_output_channels() * concat->get_output_height() * concat->get_output_width());
    
    dag_scheduler_.set_node_fn(li,
        [this, concat, li, &layer_outputs, batch_size](int) {
            auto& layer_def = this->layers_[static_cast<size_t>(li)];
            std::vector<std::vector<float>> inputs;
            for (int from_idx : layer_def.from) {
                int resolved = this->resolve_from_index(from_idx, li);
                inputs.push_back(layer_outputs[static_cast<size_t>(resolved)]);
            }
            concat->forward(inputs, layer_outputs[static_cast<size_t>(li) + 1], batch_size);
        },
        nullptr,
        0
    );
}

inline void yolov8_network::register_dag_forward_detect(int li,
    const std::shared_ptr<layers::detect_head>& detect,
    std::vector<std::vector<float>>& layer_outputs,
    int batch_size) {
    
    dag_scheduler_.set_node_fn(li,
        [this, detect, li, &layer_outputs, batch_size](int) {
            auto& layer_def = this->layers_[static_cast<size_t>(li)];
            std::vector<std::vector<float>> feature_maps;
            for (int from_idx : layer_def.from) {
                int resolved = this->resolve_from_index(from_idx, li);
                feature_maps.push_back(layer_outputs[static_cast<size_t>(resolved)]);
            }
            if (this->training_) {
                detect->forward_training(feature_maps, layer_outputs[static_cast<size_t>(li) + 1], batch_size);
            } else {
                // 推理模式：detections 序列化为 flat vector
                std::vector<layers::detection> dets;
                detect->forward_inference(feature_maps, dets, batch_size);
                std::vector<float> serialized;
                for (const auto& det : dets) {
                    serialized.push_back(det.x);
                    serialized.push_back(det.y);
                    serialized.push_back(det.w);
                    serialized.push_back(det.h);
                    serialized.push_back(det.confidence);
                    for (float p : det.class_probs) serialized.push_back(p);
                }
                layer_outputs[static_cast<size_t>(li) + 1] = std::move(serialized);
            }
        },
        nullptr,
        0
    );
}

// ============================================================================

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

    // 计算通道级并行线程数（使用AI调度器）
    auto& scheduler = AI::network::core::ai_scheduler::get_instance();
    if (!scheduler.is_initialized()) {
        scheduler.init();
    }
    int conv_threads = static_cast<int>(scheduler.core_threads());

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

    // ===== DAG 算子间并行调度 =====
    // 构建依赖图，将每个层注册为 DAG 节点，dag_scheduler 管理 inter-op 并行
    // 对 CONV 层使用非阻塞 Continuation（prepare + multi-slice）
    // 对其他层使用阻塞模式（prepare 内完成全部计算）
    print(MES::_log, "正向传播 DAG 开始 batch_size={}", batch_size);

    // 1. 预分配 layer_outputs（按 compute_layer_shapes 阶段确定的形状）
    //    layer_outputs[0] 已在 L1030 中移入 batch_input，resize 保留其内容
    layer_outputs.resize(layers_.size() + 1);

    // 2. 构建 DAG 依赖关系
    std::vector<std::vector<int>> deps;
    build_dag_dependencies(deps);

    // 4. 初始化 DAG 调度器
    dag_scheduler_.init(static_cast<int>(layers_.size()), deps);

    // 关联位图管理器（用于负载感知的切片数决策）
    { auto& sched = AI::network::core::ai_scheduler::get_instance();
      dag_scheduler_.set_bitmap(&sched.bitmap()); }

    // 5. 注册各层为 DAG 节点
    for (int li = 0; li < static_cast<int>(layers_.size()); ++li) {
        auto& layer = layers_[static_cast<size_t>(li)];
        std::string layer_name = "layer_" + std::to_string(li);

        print(MES::_log, "正向传播 注册DAG节点 {}", layer_name);

        switch (layer.type) {
            case layer_type::CONV: {
                auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(layer.layer_ptr);
                register_dag_forward_conv(li, conv, layer_outputs, batch_size);
                break;
            }
            case layer_type::C2F: {
                auto c2f = std::static_pointer_cast<layers::c2f_layer>(layer.layer_ptr);
                register_dag_forward_c2f(li, c2f, layer_outputs, batch_size);
                break;
            }
            case layer_type::SPPF: {
                auto sppf = std::static_pointer_cast<layers::sppf_layer>(layer.layer_ptr);
                register_dag_forward_sppf(li, sppf, layer_outputs, batch_size);
                break;
            }
            case layer_type::UPSAMPLE: {
                auto upsample = std::static_pointer_cast<layers::upsample_layer>(layer.layer_ptr);
                register_dag_forward_upsample(li, upsample, layer_outputs, batch_size);
                break;
            }
            case layer_type::CONCAT: {
                auto concat = std::static_pointer_cast<layers::concat_layer>(layer.layer_ptr);
                register_dag_forward_concat(li, concat, layer_outputs, batch_size);
                break;
            }
            case layer_type::DETECT: {
                auto detect = std::static_pointer_cast<layers::detect_head>(layer.layer_ptr);
                register_dag_forward_detect(li, detect, layer_outputs, batch_size);
                break;
            }
        }
    }

    // 5. DAG 并行执行（非阻塞 Continuation）
    print(MES::_log, "正向传播 DAG 执行中...");
    dag_scheduler_.execute();
    dag_scheduler_.wait();
    print(MES::_log, "正向传播 DAG 完成");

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

    // 初始化AI调度器（用于算子内 Intra-op 并行）
    auto& scheduler = AI::network::core::ai_scheduler::get_instance();
    if (!scheduler.is_initialized()) {
        scheduler.init();
    }

    // 算子内通道并行线程数：使用AI调度器的核心线程数
    const int op_threads = static_cast<int>(scheduler.core_threads());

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
                    // backward 内部按通道切片提交 thread::pool
                    auto& bwd_sched = AI::network::core::ai_scheduler::get_instance();
                    int bwd_threads = bwd_sched.bitmap().decide_subtask_count(conv->out_channels);
                    conv->backward(current_grad, &grad_input, batch_size, bwd_threads);
                    current_grad = grad_input;
                    break;
                }
            }
        }

        // ========== 阶段4：权重更新（DAG 并行，各层无依赖）==========
        // 权重梯度 dw/db 在 batch backward 中已累积，update_weights_slice 一次应用
        if (!layers_.empty()) {
            dag_scheduler_.reset();
            std::vector<std::vector<int>> empty_deps(layers_.size());
            dag_scheduler_.init(static_cast<int>(layers_.size()), empty_deps);

            for (int wi = 0; wi < static_cast<int>(layers_.size()); ++wi) {
                auto& lyr = layers_[static_cast<size_t>(wi)];
                if (lyr.type == layer_type::CONV) {
                    auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(lyr.layer_ptr);
                    auto& wu_sched = AI::network::core::ai_scheduler::get_instance();
                    int wu_threads = wu_sched.bitmap().decide_subtask_count(conv->out_channels);
                    dag_scheduler_.set_node_fn(wi, nullptr,
                        [conv, learning_rate](int sid, int total) {
                            conv->update_weights_slice(learning_rate, sid, total);
                        },
                        wu_threads);
                } else if (lyr.type == layer_type::C2F) {
                    auto c2f = std::static_pointer_cast<layers::c2f_layer>(lyr.layer_ptr);
                    dag_scheduler_.set_node_fn(wi, nullptr,
                        [c2f, learning_rate](int sid, int total) {
                            c2f->update_weights_slice(learning_rate, sid, total);
                        },
                        op_threads);
                } else if (lyr.type == layer_type::SPPF) {
                    auto sppf = std::static_pointer_cast<layers::sppf_layer>(lyr.layer_ptr);
                    dag_scheduler_.set_node_fn(wi, nullptr,
                        [sppf, learning_rate](int sid, int total) {
                            sppf->update_weights_slice(learning_rate, sid, total);
                        },
                        op_threads);
                } else {
                    dag_scheduler_.set_node_fn(wi, nullptr, nullptr, 0);
                }
            }
            dag_scheduler_.execute();
            dag_scheduler_.wait();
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

    // 初始化AI调度器（用于算子内 Intra-op 并行）
    auto& scheduler = AI::network::core::ai_scheduler::get_instance();
    if (!scheduler.is_initialized()) {
        scheduler.init();
    }

    // 算子内通道并行线程数：使用AI调度器的核心线程数
    const int op_threads = static_cast<int>(scheduler.core_threads());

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
            print(MES::_inf, "反向传播 开始 cur_bs={} layers_count={}", cur_bs, layers_.size());
            std::vector<float> current_grad = std::move(full_batch_grad);
            print(MES::_inf, "反向传播 初始梯度大小={}", current_grad.size());
            for (int li = static_cast<int>(layers_.size()) - 1; li >= 0; --li) {
                auto& lyr = layers_[li];
                // 调试：打印每层的类型
                const char* type_name = "UNKNOWN";
                switch (lyr.type) {
                    case layer_type::CONV: type_name = "CONV"; break;
                    case layer_type::C2F: type_name = "C2F"; break;
                    case layer_type::SPPF: type_name = "SPPF"; break;
                    case layer_type::CONCAT: type_name = "CONCAT"; break;
                    case layer_type::UPSAMPLE: type_name = "UPSAMPLE"; break;
                    case layer_type::DETECT: type_name = "DETECT"; break;
                }
                print(MES::_log, "反向传播 层 li={} type={} layer_ptr={}", li, type_name, (void*)lyr.layer_ptr.get());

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
                        // 安全检查：确保 layer_ptr 有效
                        if (!lyr.layer_ptr) {
                            print(MES::_err, "反向传播 CONCAT 错误: layer_ptr 为空 layer_idx={}", li);
                            break;
                        }
                        auto concat = std::static_pointer_cast<layers::concat_layer>(lyr.layer_ptr);
                        if (!concat) {
                            print(MES::_err, "反向传播 CONCAT 错误: static_pointer_cast 失败 layer_idx={}", li);
                            break;
                        }
                        auto [out_c, out_h, out_w] = concat->get_output_shape();
                        print(MES::_inf, "反向传播 CONCAT 开始 backward layer_idx={} input_count={} out_shape=({},{},{})",
                              li, concat->get_input_count(), out_c, out_h, out_w);
                        print(MES::_log, "反向传播 CONCAT 输入梯度大小={}", current_grad.size());

                        // 打印 input_shapes_ 详情
                        const auto& input_shapes = concat->get_input_shapes();
                        const auto& channel_offsets = concat->get_channel_offsets();
                        for (size_t i = 0; i < input_shapes.size(); ++i) {
                            auto [c, h, w] = input_shapes[i];
                            int offset = (i < channel_offsets.size()) ? channel_offsets[i] : -1;
                            print(MES::_log, "反向传播 CONCAT input_shapes[{}]=({},{},{}) offset={}", i, c, h, w, offset);
                        }

                        print(MES::_log, "反向传播 CONCAT 准备调用 backward batch_size={}", cur_bs);

                        std::vector<std::vector<float>> grad_inputs;
                        concat->backward(current_grad, grad_inputs, cur_bs);
                        print(MES::_log, "反向传播 CONCAT backward完成 grad_inputs.size={}", grad_inputs.size());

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
                        print(MES::_log, "反向传播 CONV 开始 backward li={} grad_input_size={}", li, current_grad.size());
                        std::vector<float> grad_input;
                        auto& bwd_sched = AI::network::core::ai_scheduler::get_instance();
                        int bwd_threads = bwd_sched.bitmap().decide_subtask_count(conv->out_channels);
                        conv->backward(current_grad, &grad_input, cur_bs, bwd_threads);
                        print(MES::_log, "反向传播 CONV backward完成 grad_output_size={}", grad_input.size());
                        current_grad = std::move(grad_input);
                        print(MES::_log, "反向传播 CONV 完成 grad_size={}", current_grad.size());
                        break;
                    }
                }
            }

            print(MES::_log, "反向传播 全部完成");
            double bwd_time = std::chrono::duration<double>(
                std::chrono::high_resolution_clock::now() - bwd_start).count();

            // ===== 阶段4：权重更新（DAG 并行，各层无依赖）=====
            print(MES::_inf, "权重更新 开始");
            if (!layers_.empty()) {
                // 等待所有反向传播任务完成
                auto& ai_sched = AI::network::core::ai_scheduler::get_instance();
                ai_sched.wait_all();
                
                dag_scheduler_.reset();
                std::vector<std::vector<int>> empty_deps(layers_.size());
                dag_scheduler_.init(static_cast<int>(layers_.size()), empty_deps);

                for (int wi = 0; wi < static_cast<int>(layers_.size()); ++wi) {
                    auto& lyr = layers_[static_cast<size_t>(wi)];
                    if (lyr.type == layer_type::CONV) {
                        auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(lyr.layer_ptr);
                        auto& wu_sched = AI::network::core::ai_scheduler::get_instance();
                        int wu_threads = wu_sched.bitmap().decide_subtask_count(conv->out_channels);
                        dag_scheduler_.set_node_fn(wi,
                            [wi](int) {
                                print(MES::_log, "权重更新 CONV 层{} 开始", wi);
                            },
                            [conv, learning_rate](int sid, int total) {
                                conv->update_weights_slice(learning_rate, sid, total);
                            },
                            wu_threads);
                    } else if (lyr.type == layer_type::C2F) {
                        auto c2f = std::static_pointer_cast<layers::c2f_layer>(lyr.layer_ptr);
                        dag_scheduler_.set_node_fn(wi,
                            [wi](int) {
                                print(MES::_log, "权重更新 C2F 层{} 开始", wi);
                            },
                            [c2f, learning_rate](int sid, int total) {
                                c2f->update_weights_slice(learning_rate, sid, total);
                            },
                            op_threads);
                    } else if (lyr.type == layer_type::SPPF) {
                        auto sppf = std::static_pointer_cast<layers::sppf_layer>(lyr.layer_ptr);
                        dag_scheduler_.set_node_fn(wi,
                            [wi](int) {
                                print(MES::_log, "权重更新 SPPF 层{} 开始", wi);
                            },
                            [sppf, learning_rate](int sid, int total) {
                                sppf->update_weights_slice(learning_rate, sid, total);
                            },
                            op_threads);
                    } else {
                        dag_scheduler_.set_node_fn(wi, nullptr, nullptr, 0);
                    }
                }
                dag_scheduler_.execute();
                dag_scheduler_.wait();
            }
            print(MES::_log, "权重更新 完成");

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

        // 算子内通道并行线程数：使用AI调度器（与 train 保持一致）
        auto& scheduler = AI::network::core::ai_scheduler::get_instance();
        if (!scheduler.is_initialized()) {
            scheduler.init();
        }
        int op_threads = static_cast<int>(scheduler.core_threads());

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
