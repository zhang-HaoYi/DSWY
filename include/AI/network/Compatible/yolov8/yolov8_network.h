// yolov8_network.h - YOLOv8 网络类
//
// 功能：
// - 实现 network_base 接口
// - 从 YAML 配置构建完整 YOLOv8 架构
// - 支持 CPU/GPU 训练
// - 使用 mylib::result<T, E> 标准返回值

#pragma once

#include "debug_config.h"
#include "../../api/network_base.h"
#include "../../api/training_types.h"
#include "../../api/model_io.h"   // model_serializer：二进制权重保留函数（配合 JSON 保存原生模型）
#include "../../layers/conv_layer.h"
#include "../../core/scheduler.h"
#include "../../core/dag_scheduler.h"
#include "../../core/optimizer.h"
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
#include "../../core/aligned_allocator.h"
#include "../../gpu/bn_running_stats.h"
#include "rhi/buffer_pool.h"  // 缓冲池健康统计摘要（rhi_pool_stats_summary，后端无关）

#include <vector>
#include <memory>
#include <string>
#include <unordered_map>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <mutex>
#include <future>
#include <xmmintrin.h>

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {

template<typename T> using aligned_vector = AI::network::core::aligned_vector<T>;

// 将 yaml 缩放节点 [depth, width, max] 解析为 variant_scaling
inline parser::variant_scaling parse_scale_node(const parser::yaml_node& node) {
    parser::variant_scaling sc;
    if (node.is_sequence() && node.size() >= 3) {
        try { sc.depth = node[0].as_float(); } catch (...) {}
        try { sc.width = node[1].as_float(); } catch (...) {}
        try { sc.max_channels = static_cast<int>(node[2].as_float()); } catch (...) {}
    }
    return sc;
}

// 从 yaml 加载 YOLOv8 模型配置（含 scales 变体解析）
// variant_name: 期望选择的变体名（如 "n"）。为空时自动选择 yaml 中第一个变体；
//              若 yaml 无 scales 字段（独立 depth/width 形式），则忽略变体名。
inline parser::model_config load_config_from_yaml(
    const std::string& yaml_path,
    const std::string& variant_name = "")
{
    parser::model_config config;
    parser::yaml_parser parser;
    
    parser::yaml_node root;
    if (!parser.parse(yaml_path, root)) {
        print(MES::_err, "YAML解析错误: " + parser.get_error());
        return config;
    }
    
    // 读取基本参数
    if (root.has("nc")) {
        config.nc = root["nc"].as_int();
    }
    if (root.has("depth_multiple")) {
        config.depth_multiple = root["depth_multiple"].as_float();
    }
    if (root.has("width_multiple")) {
        config.width_multiple = root["width_multiple"].as_float();
    }

    // 解析 scales 字段（支持两种形态）：
    //   1) 命名变体映射 scales: { n: [d,w,m], s: [d,w,m], ... }
    //   2) 独立单一缩放 scales: [d,w,m] 或 顶层 depth_multiple/width_multiple 组合
    std::string selected_variant = variant_name;
    if (root.has("scales")) {
        const auto& scales_node = root["scales"];
        if (scales_node.is_map()) {
            // 保序遍历命名变体
            for (const auto& name : scales_node.ordered_keys()) {
                config.scales.emplace_back(name, parse_scale_node(scales_node[name]));
            }
            // 选择变体：优先按传入名，否则取第一个
            if (config.scales.empty()) {
                config.variant_name.clear();
            } else if (selected_variant.empty()) {
                selected_variant = config.scales.front().first;  // 默认第一个
            }
        } else if (scales_node.is_sequence()) {
            // 独立单一缩放：[depth, width, max]
            parser::variant_scaling sc = parse_scale_node(scales_node);
            config.scales.emplace_back("default", sc);
            if (selected_variant.empty()) selected_variant = "default";
        }
    }

    // 应用选中的变体缩放参数
    if (config.get_variant(selected_variant)) {
        const parser::variant_scaling& sc = *config.get_variant(selected_variant);
        config.depth_multiple = sc.depth;
        config.width_multiple = sc.width;
        config.max_channels = sc.max_channels;
        config.variant_name = selected_variant;
    }
    // 指明变体但未找到：回退为顶层/默认参数，保留请求名便于报警
    else if (!selected_variant.empty()) {
        config.variant_name = selected_variant;
    }
    
    // 读取backbone结构
    if (root.has("backbone")) {
        const auto& backbone = root["backbone"];
        for (size_t i = 0; i < backbone.size(); ++i) {
            const auto& item = backbone[i];
            parser::layer_config lc;
            
            // 格式: [-1, 1, Conv, [64, 3, 2]]
            lc.index = static_cast<int>(i);
            
            if (item.is_sequence() && item.size() >= 3) {
                try {
                    // from
                    if (item[0].is_scalar()) {
                        lc.from.push_back(std::to_string(item[0].as_int()));
                    } else if (item[0].is_sequence()) {
                        for (size_t j = 0; j < item[0].size(); ++j) {
                            lc.from.push_back(std::to_string(item[0][j].as_int()));
                        }
                    }
                    
                    // 层数
                    if (item[1].is_scalar()) {
                        lc.repeats = item[1].as_int();
                    }
                    
                    // 模块类型
                    if (item[2].is_scalar()) {
                        lc.type = item[2].as_string();
                    }
                } catch (const std::exception& e) {
                    print(MES::_err, "backbone[{}] 解析异常: {}", i, e.what());
                    continue;
                }
                
                // 参数列表
                if (item.size() >= 4) {
                    if (item[3].is_sequence()) {
                        for (size_t j = 0; j < item[3].size(); ++j) {
                            try {
                                lc.args.push_back(item[3][j].as_int());
                            } catch (...) {
                                lc.args.push_back(0);
                            }
                        }
                    } else if (item[3].is_scalar()) {
                        // 嵌套列表被解析为字符串 "[64, 3, 2]"
                        std::string s = item[3].as_string();
                        // 去掉首尾的 [ 和 ]
                        if (!s.empty() && s.front() == '[') s = s.substr(1);
                        if (!s.empty() && s.back() == ']') s.pop_back();
                        // 按逗号分割
                        std::stringstream ss(s);
                        std::string token;
                        while (std::getline(ss, token, ',')) {
                            // 跳过空格
                            size_t start = token.find_first_not_of(" \t");
                            size_t end = token.find_last_not_of(" \t");
                            if (start != std::string::npos) {
                                token = token.substr(start, end - start + 1);
                                // 尝试解析为 int
                                try {
                                    lc.args.push_back(std::stoi(token));
                                } catch (...) {
                                    // 非数字值（如 True/False/"nearest"），存为 0
                                    lc.args.push_back(0);
                                }
                            }
                        }
                    }
                }
            }
            
            config.backbone.push_back(lc);
        }
    }
    
    // 读取head结构
    if (root.has("head")) {
        const auto& head = root["head"];
        for (size_t i = 0; i < head.size(); ++i) {
            const auto& item = head[i];
            parser::layer_config lc;
            lc.index = static_cast<int>(config.backbone.size() + i);
            
            if (item.is_sequence() && item.size() >= 3) {
                try {
                    if (item[0].is_scalar()) {
                        lc.from.push_back(std::to_string(item[0].as_int()));
                    } else if (item[0].is_sequence()) {
                        for (size_t j = 0; j < item[0].size(); ++j) {
                            lc.from.push_back(std::to_string(item[0][j].as_int()));
                        }
                    }
                    
                    if (item[1].is_scalar()) {
                        lc.repeats = item[1].as_int();
                    }
                    
                    if (item[2].is_scalar()) {
                        lc.type = item[2].as_string();
                    }
                    
                    if (item.size() >= 4) {
                        if (item[3].is_sequence()) {
                            for (size_t j = 0; j < item[3].size(); ++j) {
                                try {
                                    lc.args.push_back(item[3][j].as_int());
                                } catch (...) {
                                    lc.args.push_back(0);
                                }
                            }
                        } else if (item[3].is_scalar()) {
                            std::string s = item[3].as_string();
                            if (!s.empty() && s.front() == '[') s = s.substr(1);
                            if (!s.empty() && s.back() == ']') s.pop_back();
                            std::stringstream ss(s);
                            std::string token;
                            while (std::getline(ss, token, ',')) {
                                size_t start = token.find_first_not_of(" \t");
                                size_t end = token.find_last_not_of(" \t");
                                if (start != std::string::npos) {
                                    token = token.substr(start, end - start + 1);
                                    try {
                                        lc.args.push_back(std::stoi(token));
                                    } catch (...) {
                                        lc.args.push_back(0);
                                    }
                                }
                            }
                        }
                    }
                } catch (const std::exception& e) {
                    print(MES::_err, "head[{}] 解析异常: {}", i, e.what());
                    continue;
                }
            }
            
            config.head.push_back(lc);
        }
    }
    
    print(MES::_inf, "YOLOv8模型配置加载完成: " + std::to_string(config.nc) + 
          " 类别, backbone: " + std::to_string(config.backbone.size()) + 
          " 层, head: " + std::to_string(config.head.size()) + " 层");
    
    return config;
}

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
    // variant_name: 可选，从 cfg 的 scales 列表中重选变体并覆盖缩放参数；为空则使用 cfg 已填参数
    static mylib::result<yolov8_network, AI::network::network_error> build_from_config(
        const parser::model_config& cfg,
        int input_height = 640,
        int input_width = 640,
        const std::string& variant_name = ""
    );

    // 从 model_config 就地重建网络（加载时无需外部 YAML）
    // 清空现有层与运行时状态后重新构建，供 save/load 的自包含回环使用
    mylib::result<void, AI::network::network_error> init_from_config(
        const parser::model_config& cfg,
        int input_height = 640,
        int input_width = 640,
        const std::string& variant_name = ""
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
    AI::network::result<void> save_pytorch(const std::string& path);
    AI::network::result<void> load(const std::string& path) override;
    AI::network::result<void> load_pytorch(const std::string& path);

    std::vector<float> get_parameters() const override;
    void set_parameters(const std::vector<float>& params) override;
    size_t get_parameter_count() const override;

    void summary() const override;
    AI::network::result<void> validate_input(const std::vector<float>& input) const override;
    std::vector<std::string> get_layer_names() const override;
    
    // 获取层列表（供验证损失计算等外部使用）
    const std::vector<network_layer>& get_layers() const { return layers_; }

    // 调试输出控制：关闭后抑制所有 [DIAG-*] 输出，减少 IO 开销
    static void set_show_all_debug(bool v) { debug::show_all_debug() = v; }
    static bool get_show_all_debug() { return debug::show_all_debug(); }

    // ========== YOLOv8 特有方法 ==========

    // 前向传播（返回多尺度特征图，单样本，用于 predict）
    std::vector<std::vector<float>> forward_features(const std::vector<float>& input);

    // 批量前向传播：将 batch 个样本拼接为 [N, C, H, W] 连续内存，
    // 主线程按拓扑序逐层调用算子 forward(batch_input, batch_size, num_threads)。
    // 算子内部通过 thread::pool 做通道级切片 GEMM（Intra-op 并行）。
    // 返回每个样本的最终输出（已按 batch 维度拆分）。
    std::vector<std::vector<float>> forward_batch(const std::vector<std::vector<float>>& inputs, int batch_size, int num_threads);
    
    // GPU 常驻前向传播：CONV 层走 GPU，其他层走 CPU
    // 与 backward_sequential 对称：逐层串行，无 DAG 调度
    std::vector<std::vector<float>> forward_gpu_sequential(const std::vector<std::vector<float>>& inputs, int batch_size);

    // DAG 反向传播：构建反向依赖图（正向依赖反转），以 DAG 并行执行反向传播。
    // current_grad: 初始梯度（来自损失函数）
    // batch_size: 当前批次大小
    // 要求：必须在 forward_batch 之后调用（各层 input/output 成员变量已保存）
    void backward_dag(const std::vector<float>& current_grad, int batch_size);

    // 序列化反向传播：按反向拓扑序逐层执行（无 DAG 并行，绝对安全）
    // 用于 batch_size > 1 或 DAG 并行出现竞态时的安全回退
    void backward_sequential(const std::vector<float>& current_grad, int batch_size);

    // 权重更新 DAG：将所有层的权重更新注册为无依赖的并行节点，
    // 使用 DAG 调度器并行执行各层权重更新。
    // 各层权重更新无相互依赖，可完全并行化。
    // learning_rate: 学习率
    // num_threads: 每层权重更新的并行线程数（默认使用调度器核心线程数）
    void weight_update_dag(float learning_rate, int num_threads = 0);

    // 设置训练模式
    void set_training_mode(bool training) { training_ = training; }

    // 设置 NMS 后处理参数（推理/验证时使用）
    void set_nms_thresholds(float conf_threshold, float iou_threshold, int max_det = 300) {
        for (auto& layer : layers_) {
            if (layer.type == layer_type::DETECT) {
                auto detect = std::static_pointer_cast<layers::detect_head>(layer.layer_ptr);
                auto cfg = detect->get_config();
                cfg.conf_threshold = conf_threshold;
                cfg.iou_threshold = iou_threshold;
                cfg.max_detections = max_det;
                detect->set_config(cfg);
            }
        }
    }

    // 设置学习率调度器（weight_update_dag 自动使用）
    void set_lr_scheduler(std::shared_ptr<AI::network::core::lr_scheduler> sched) { lr_scheduler_ = sched; }
    // 设置当前 epoch（供调度器计算 LR）
    void set_current_epoch(int epoch) { current_epoch_ = epoch; }
    void set_epoch_offset(int offset) { epoch_offset_ = offset; }  // 外层循环传入全局epoch偏移
    void set_epoch_display_total(int total) { epoch_display_total_ = total; }  // 全局epoch总数（日志显示用）
    // 设置全局梯度裁剪阈值（0=禁用）
    void set_max_grad_norm(float norm) { max_grad_norm_ = norm; }

    // 获取 forward_batch 保存的完整 batch 输出大小（供 backward_dag 构造梯度）
    size_t get_last_batch_output_size() const { return last_batch_output_.size(); }

    // 获取 forward_token_ 预算（用于内存监控）
    size_t get_forward_token_budget() const {
        return forward_token_ ? forward_token_->budget() : 0;
    }

private:
    // 计算前向传播内存预算（优化版）
    size_t calculate_forward_budget(int batch_size) const {
        // 根据实际层类型和大小计算所需内存
        size_t total = 0;

        // 输入缓冲区
        total += static_cast<size_t>(batch_size) * 3 * input_height_ * input_width_ * sizeof(float);

        // 每层缓冲区
        for (const auto& layer : layers_) {
            size_t layer_elements = static_cast<size_t>(batch_size) * layer.channels * layer.height * layer.width;

            switch (layer.type) {
                case layer_type::CONV: {
                    // Conv 需要：输入 + 输出 + col_buffer（非1x1卷积）
                    auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(layer.layer_ptr);
                    total += layer_elements * sizeof(float); // 输出
                    if (conv->kernel_size > 1) {
                        // im2col 的 col_buffer
                        total += static_cast<size_t>(batch_size) * conv->in_channels *
                                 conv->kernel_size * conv->kernel_size *
                                 conv->output_height * conv->output_width * sizeof(float);
                    }
                    break;
                }
                case layer_type::C2F:
                case layer_type::SPPF:
                case layer_type::UPSAMPLE:
                    // 这些层需要输入 + 输出
                    total += layer_elements * sizeof(float) * 2;
                    break;
                case layer_type::CONCAT:
                case layer_type::DETECT:
                    // 最小额外缓冲区
                    total += layer_elements * sizeof(float);
                    break;
            }
        }

        // 添加 20% 安全边际
        return static_cast<size_t>(total * 1.2);
    }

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
    
    // 统一 GPU 路径判断：由 dispatcher 就绪状态决策，不硬编码 backend 类型
    bool use_gpu_backward() const;
    bool use_gpu_forward() const;

    // DAG 执行引擎（算子间并行）
    AI::network::core::dag_scheduler dag_scheduler_;

    // backward_dag 梯度缓冲：grad_buffers_[i] 存储第 i 层的反向传播梯度输出
    std::vector<aligned_vector<float>> grad_buffers_;
    // TODO: 内存问题 4 - grad_buffers_ 未清理
    // backward_dag 完成后添加 grad_buffers_.clear()
    // 梯度路由互斥锁（shared_ptr 使类可拷贝）
    std::shared_ptr<std::mutex> grad_route_mtx_ = std::make_shared<std::mutex>();

    // SGD momentum 缓冲区（每层的权重/偏置 velocity）
    std::vector<aligned_vector<float>> velocity_w_;  // velocity_w_[i] = 第 i 层 conv 的权重 velocity
    std::vector<aligned_vector<float>> velocity_b_;  // velocity_b_[i] = 第 i 层 conv 的偏置 velocity
    std::vector<aligned_vector<float>> velocity_bn_gamma_;  // BN gamma velocity（每层独立）
    std::vector<aligned_vector<float>> velocity_bn_beta_;   // BN beta velocity（每层独立）
    float momentum_ = 0.937f;     // 对齐 ultralytics 默认值
    float weight_decay_ = 0.0005f; // 对齐 ultralytics 默认值

    // 学习率调度器（可选，设置后 weight_update_dag 使用调度器计算 LR）
    std::shared_ptr<AI::network::core::lr_scheduler> lr_scheduler_;
    int current_epoch_ = 0;       // 当前 epoch（供调度器使用）
    int epoch_offset_ = 0;        // 外层循环epoch偏移（train_from_config 用）
    int epoch_display_total_ = 1; // 全局epoch总数（供日志显示用）
    float max_grad_norm_ = 100.0f;  // 全局梯度范数裁剪阈值（对齐官方 YOLOv8）

    // ===== Workspace：prepare_fn 的状态存储，从层对象分离 =====
    // prepare_fn 只写 workspace + layer_outputs，不写层对象成员变量
    // backward 从 workspace 读取 forward 状态，避免并发践踏
    // workspace 退化为纯粹工作区：承接 DAG 并发下的层内数据修改
    struct layer_workspace {
        aligned_vector<float> input;       // forward 输入 / backward fwd_input
        aligned_vector<float> output;      // forward 输出 / backward fwd_output
        aligned_vector<float> col_buffer;  // im2col 缓冲区（CONV forward）
        aligned_vector<float> grad_output; // backward 输出梯度
    };
    std::unordered_map<int, layer_workspace> workspace_;
    std::unique_ptr<runtime::memory::MemoryToken> forward_token_;  // 级联令牌：forward 总预算
    // ===== 内存优化注释 =====
    // TODO: 内存问题 1 - forward_token_ 预算过度分配
    // 当前：batch_size * channels * height * width * sizeof(float) * 3
    // 建议：根据实际层使用模式计算

    // 保存 forward 的 layer_outputs，供 backward_dag 重建 workspace
    std::vector<aligned_vector<float>> saved_layer_outputs_;
    // 考虑只保存必要的输出或使用移动语义

    // forward_batch 保存的完整 batch 输出（未按样本拆分），供 backward_dag 使用
    aligned_vector<float> last_batch_output_;
    // TODO: 内存问题 5 - last_batch_output_ 保留
    // 反向传播后清理：last_batch_output_.clear(); last_batch_output_.shrink_to_fit();

    // GPU 路径：per-conv-layer 的 weights GPU 缓存（仅 GPU 路径使用，CPU 不涉及）
    // key = layers_ 中的层索引，value = 已上传的 weights gpu_tensor
    std::unordered_map<int, AI::network::gpu::gpu_tensor> weights_gpu_cache_;
    
    // GPU 路径：per-conv-layer 的 forward input/output GPU 缓存
    // 避免 backward 时重复上传 forward 数据
    std::unordered_map<int, AI::network::gpu::gpu_tensor> fwd_input_gpu_cache_;
    std::unordered_map<int, AI::network::gpu::gpu_tensor> fwd_output_gpu_cache_;

    // C2F/SPPF 内部所有 conv 的 GPU 权重缓存
    // key = layers_ 中的层索引，value = 该层内部所有 conv 的 GPU 权重
    struct c2f_gpu_weight_set {
        std::vector<AI::network::gpu::gpu_tensor> weights;
        std::vector<AI::network::gpu::gpu_tensor> biases;
        std::vector<AI::network::gpu::gpu_tensor> gammas;
        std::vector<AI::network::gpu::gpu_tensor> betas;
        std::vector<AI::network::gpu::gpu_tensor> means;
        std::vector<AI::network::gpu::gpu_tensor> vars;
    };
    std::unordered_map<int, c2f_gpu_weight_set> c2f_gpu_weights_;

    // SPPF 内部 cv1/cv2 conv 的 GPU 权重缓存（index 0=cv1, 1=cv2，复用 c2f_gpu_weight_set 结构）
    std::unordered_map<int, c2f_gpu_weight_set> sppf_gpu_weights_;

    // DETECT 头 cv2/cv3 各 scale 的 GPU 权重缓存（device-consistency + 最少传输 L2-B）
    // index 顺序对应 num_scales() 的 scale 序，每 scale 存 [cv2_w, cv3_w, cv2_b, cv3_b]
    // 语义与 c2f/sppf_gpu_weights_ 一致：每步更新权重后随 backward 清理，避免复用旧权重
    struct detect_gpu_weight_set {
        std::vector<AI::network::gpu::gpu_tensor> cv2_weights;  // 每 scale 一个
        std::vector<AI::network::gpu::gpu_tensor> cv3_weights;
        std::vector<AI::network::gpu::gpu_tensor> cv2_biases;
        std::vector<AI::network::gpu::gpu_tensor> cv3_biases;
        bool built = false;  // 是否已按 scale 数构建好（防首次半构建）
    };
    std::unordered_map<int, detect_gpu_weight_set> detect_gpu_weights_;

    // 内部方法
    mylib::result<void, AI::network::network_error> build_backbone();
    mylib::result<void, AI::network::network_error> build_head();
    mylib::result<void, AI::network::network_error> init_layers();

    // 从 config_ 的 scales 列表中重选变体并覆盖缩放参数
    // variant_name 为空或未找到时，沿用 config_ 当前已填参数
    void apply_variant(const std::string& variant_name);

    // 缩放辅助：应用 config_ 的宽度/深度因子
    // 通道缩放：乘宽度因子后向上对齐到 8 的倍数，并限制不超过 max_channels
    int scale_ch(int ch) const {
        int scaled = static_cast<int>(ch * config_.width_multiple);
        scaled = (scaled + 7) / 8 * 8;
        return std::min(scaled, config_.max_channels);
    }
    // 深度（重复次数）缩放：乘深度因子后四舍五入，最小为 1
    int scale_depth(int depth) const {
        int scaled = static_cast<int>(std::round(depth * config_.depth_multiple));
        return std::max(scaled, 1);
    }

    // 预计算每层的消费者列表（用于权重预取）
    std::vector<std::vector<int>> dependents_of_;
    void precompute_dependents();

    // 计算层输出形状
    void compute_layer_shapes();

    // 辅助函数：from 索引映射
    int resolve_from_index(int from_idx, int current_layer_idx) const;
    const aligned_vector<float>& get_layer_output(
        const std::vector<aligned_vector<float>>& layer_outputs, int from_idx, int current_layer_idx) const;
    std::tuple<int, int, int> get_layer_shape(int from_idx, int current_layer_idx) const;

    // ----- DAG 辅助方法 -----

    // 从 from 索引构建 DAG 依赖关系
    void build_dag_dependencies(std::vector<std::vector<int>>& deps) const;

    // 获取层输入（从 layer_outputs 中根据 from 索引收集）
    aligned_vector<float> collect_layer_input(
        const network_layer& layer, int li,
        const std::vector<aligned_vector<float>>& layer_outputs) const;

    // 注册 DAG 前向节点（conv prepare + slice）
    void register_dag_forward_conv(int li,
        const std::shared_ptr<AI::network::layers::conv2d_layer>& conv,
        std::vector<aligned_vector<float>>& layer_outputs,
        int batch_size);
    void register_dag_forward_c2f(int li,
        const std::shared_ptr<layers::c2f_layer>& c2f,
        std::vector<aligned_vector<float>>& layer_outputs,
        int batch_size);
    void register_dag_forward_sppf(int li,
        const std::shared_ptr<layers::sppf_layer>& sppf,
        std::vector<aligned_vector<float>>& layer_outputs,
        int batch_size);
    void register_dag_forward_upsample(int li,
        const std::shared_ptr<layers::upsample_layer>& upsample,
        std::vector<aligned_vector<float>>& layer_outputs,
        int batch_size);
    void register_dag_forward_concat(int li,
        const std::shared_ptr<layers::concat_layer>& concat,
        std::vector<aligned_vector<float>>& layer_outputs,
        int batch_size);
    void register_dag_forward_detect(int li,
        const std::shared_ptr<layers::detect_head>& detect,
        std::vector<aligned_vector<float>>& layer_outputs,
        int batch_size);

    // ----- DAG 反向传播辅助方法 -----

    // 从正向依赖构建反向 DAG 依赖关系（依赖方向反转）
    // backward_deps[li] = 层 li 的反向传播依赖的前置节点（即正向消费 li 输出的层）
    void build_backward_dag_dependencies(std::vector<std::vector<int>>& backward_deps) const;

    // 收集层 li 的反向传播输入梯度（从所有消费该层输出的层累积）
    aligned_vector<float> collect_backward_gradient(int li, int batch_size) const;

    // NaN/inf 防御：就地替换为 0（与 conv_layer.cpp:886-891 同款语义）
    static void sanitize_nan_inplace(aligned_vector<float>& data) {
        for (float& v : data) { if (!std::isfinite(v)) v = 0.0f; }
    }
    static void sanitize_nan_inplace(std::vector<float>& data) {
        for (float& v : data) { if (!std::isfinite(v)) v = 0.0f; }
    }

    // 层间梯度裁剪：NaN 防御 + max_abs 缩放，防止梯度在反向传播中指数爆炸
    static void clip_gradient_inplace(aligned_vector<float>& grad, float max_norm = 10.0f) {
        if (grad.empty()) return;
        sanitize_nan_inplace(grad);
        float max_abs = 0.0f;
        for (float g : grad) { float a = std::abs(g); if (a > max_abs) max_abs = a; }
        if (max_abs > max_norm) {
            float scale = max_norm / max_abs;
            for (float& g : grad) g *= scale;
        }
    }
    // std::vector<float> 重载（GPU 链下载后使用）
    static void clip_gradient_inplace(std::vector<float>& grad, float max_norm = 10.0f) {
        if (grad.empty()) return;
        sanitize_nan_inplace(grad);
        float max_abs = 0.0f;
        for (float g : grad) { float a = std::abs(g); if (a > max_abs) max_abs = a; }
        if (max_abs > max_norm) {
            float scale = max_norm / max_abs;
            for (float& g : grad) g *= scale;
        }
    }

    // 权重梯度裁剪：NaN 防御 + dw/db 联合 max_abs 缩放
    // 与 conv_layer.cpp:886-906（conv backward 内部 NaN 防御 + 裁剪）同款语义
    static void clip_weight_grads_inplace(aligned_vector<float>& dw, aligned_vector<float>& db, float max_norm = 10.0f) {
        sanitize_nan_inplace(dw);
        sanitize_nan_inplace(db);
        float max_abs = 0.0f;
        for (float v : dw) { float a = std::abs(v); if (a > max_abs) max_abs = a; }
        for (float v : db) { float a = std::abs(v); if (a > max_abs) max_abs = a; }
        if (max_abs > max_norm) {
            float scale = max_norm / max_abs;
            for (float& v : dw) v *= scale;
            for (float& v : db) v *= scale;
        }
    }

    // 将层 li 的梯度路由到其前置层（正向依赖的层）
    void route_gradient_to_prereqs(int li, int batch_size);
    // 将指定梯度路由到层 li 的前置层（backward 函数直接传 grad_input，避免覆盖 grad_buffers_）
    void route_gradient_to_prereqs(int li, int batch_size, const aligned_vector<float>& grad_to_route);

    // 查找所有消费层 li 输出的层（正向 dependents）
    std::vector<int> find_consumers(int li) const;
};

// 调试标志已通过 debug_config.h 中的 inline 函数管理，无需额外定义

// ========== 变体选择与缩放 ==========

inline void yolov8_network::apply_variant(const std::string& variant_name) {
    // 未指定名称：沿用 config_ 已填版本（由 load_config_from_yaml 默认选择第一个）或默认全量
    if (variant_name.empty()) return;

    const parser::variant_scaling* sc = config_.get_variant(variant_name);
    if (sc) {
        config_.depth_multiple = sc->depth;
        config_.width_multiple = sc->width;
        config_.max_channels = sc->max_channels;
        config_.variant_name = variant_name;
    }
    // 名称不存在时保持当前缩放参数，不做回退（避免悄无声息地改变网络）
}

// ========== yolov8_network 实现 ==========

inline mylib::result<yolov8_network, AI::network::network_error> 
yolov8_network::build_from_config(
    const parser::model_config& cfg,
    int input_height,
    int input_width,
    const std::string& variant_name
) {
    yolov8_network network;
    network.config_ = cfg;
    network.input_height_ = input_height;
    network.input_width_ = input_width;
    network.num_classes_ = cfg.nc;

    // 支持从 cfg 的 scales 列表中重选变体并覆盖缩放参数
    network.apply_variant(variant_name);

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

// ========== model_config 的 JSON 序列化辅助（保存/加载自包含网络结构用） ==========

inline nlohmann::json layer_config_to_json(const parser::layer_config& lc) {
    nlohmann::json j;
    j["index"] = lc.index;
    j["type"] = lc.type;
    j["from"] = lc.from;
    j["repeats"] = lc.repeats;
    j["args"] = lc.args;
    for (const auto& [k, v] : lc.params) j["params"][k] = v;
    return j;
}

inline parser::layer_config layer_config_from_json(const nlohmann::json& j) {
    parser::layer_config lc;
    lc.index = j.value("index", -1);
    lc.type = j.value("type", std::string());
    if (j.contains("from")) lc.from = j["from"].get<std::vector<std::string>>();
    lc.repeats = j.value("repeats", 1);
    if (j.contains("args")) lc.args = j["args"].get<std::vector<int>>();
    if (j.contains("params") && j["params"].is_object()) {
        for (auto& [k, v] : j["params"].items()) lc.params[k] = v.get<int>();
    }
    return lc;
}

inline nlohmann::json model_config_to_json(const parser::model_config& mc) {
    nlohmann::json j;
    j["nc"] = mc.nc;
    j["depth_multiple"] = mc.depth_multiple;
    j["width_multiple"] = mc.width_multiple;
    j["max_channels"] = mc.max_channels;
    j["variant_name"] = mc.variant_name;
    j["scales"] = nlohmann::json::array();
    for (const auto& [name, sc] : mc.scales) {
        j["scales"].push_back({ {"name", name}, {"depth", sc.depth},
                                {"width", sc.width}, {"max_channels", sc.max_channels} });
    }
    j["backbone"] = nlohmann::json::array();
    for (const auto& lc : mc.backbone) j["backbone"].push_back(layer_config_to_json(lc));
    j["head"] = nlohmann::json::array();
    for (const auto& lc : mc.head) j["head"].push_back(layer_config_to_json(lc));
    return j;
}

inline parser::model_config model_config_from_json(const nlohmann::json& j) {
    parser::model_config mc;
    mc.nc = j.value("nc", 80);
    mc.depth_multiple = j.value("depth_multiple", 1.0f);
    mc.width_multiple = j.value("width_multiple", 1.0f);
    mc.max_channels = j.value("max_channels", 1024);
    mc.variant_name = j.value("variant_name", std::string());
    if (j.contains("scales") && j["scales"].is_array()) {
        for (const auto& s : j["scales"]) {
            parser::variant_scaling sc;
            sc.depth = s.value("depth", 1.0f);
            sc.width = s.value("width", 1.0f);
            sc.max_channels = s.value("max_channels", 1024);
            mc.scales.emplace_back(s.value("name", std::string()), sc);
        }
    }
    if (j.contains("backbone")) {
        for (const auto& lc : j["backbone"]) mc.backbone.push_back(layer_config_from_json(lc));
    }
    if (j.contains("head")) {
        for (const auto& lc : j["head"]) mc.head.push_back(layer_config_from_json(lc));
    }
    return mc;
}

// ========== init_from_config：就地重建（供加载自包含模型文件） ==========

inline mylib::result<void, AI::network::network_error> 
yolov8_network::init_from_config(
    const parser::model_config& cfg,
    int input_height,
    int input_width,
    const std::string& variant_name
) {
    // 清空现有层与运行时状态，避免残留影响重建结果
    layers_.clear();
    workspace_.clear();
    saved_layer_outputs_.clear();
    last_batch_output_.clear();
    grad_buffers_.clear();
    velocity_w_.clear();
    velocity_b_.clear();
    velocity_bn_gamma_.clear();
    velocity_bn_beta_.clear();
    weights_gpu_cache_.clear();
    fwd_input_gpu_cache_.clear();
    fwd_output_gpu_cache_.clear();
    c2f_gpu_weights_.clear();
    sppf_gpu_weights_.clear();
    detect_gpu_weights_.clear();
    if (forward_token_) {
        forward_token_.reset();
    }

    config_ = cfg;
    input_height_ = input_height;
    input_width_ = input_width;
    num_classes_ = cfg.nc;

    // 支持从 cfg 的 scales 列表中重选变体并覆盖缩放参数
    apply_variant(variant_name);

    // 与 build_from_config 相同的构建流程
    auto backbone_result = build_backbone();
    if (!backbone_result.ok()) {
        return mylib::result<void, AI::network::network_error>::failure(
            backbone_result.error());
    }
    auto head_result = build_head();
    if (!head_result.ok()) {
        return mylib::result<void, AI::network::network_error>::failure(
            head_result.error());
    }
    auto init_result = init_layers();
    if (!init_result.ok()) {
        return mylib::result<void, AI::network::network_error>::failure(
            init_result.error());
    }
    compute_layer_shapes();

    state_ = network_state::CREATED;
    return mylib::result<void, AI::network::network_error>::success();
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
            int out_ch = scale_ch(static_cast<int>(layer_cfg.args[0]));
            int ksize = static_cast<int>(layer_cfg.args[1]);
            int stride = static_cast<int>(layer_cfg.args[2]);

            auto conv = std::make_shared<AI::network::layers::conv2d_layer>(
                current_in_ch, out_ch, ksize, stride, ksize / 2,
                AI::network::core::_RELU
            );
            conv->enable_bn();
            nl.layer_ptr = conv;
            nl.channels = out_ch;
            current_in_ch = out_ch;  // 更新当前输入通道数
            
        } else if (layer_cfg.type == "C2f") {
            nl.type = layer_type::C2F;
            int out_ch = scale_ch(static_cast<int>(layer_cfg.args[0]));
            // YOLOv8 C2f 默认使用 shortcut；仅当 args[1] 显式为 0 时关闭
            // （"True" 被 stoi 解析为 0，所以不能用 args[1] != 0 判断）
            bool shortcut = true;

            // 深度缩放重复次数（YOLOv8: repeats = max(round(n*d), 1)）
            int repeats = scale_depth(layer_cfg.repeats);
            
            auto c2f = std::make_shared<layers::c2f_layer>(
                current_in_ch, out_ch, repeats, shortcut
            );
            nl.layer_ptr = c2f;
            nl.channels = out_ch;
            current_in_ch = out_ch;  // 更新当前输入通道数
            
        } else if (layer_cfg.type == "SPPF") {
            nl.type = layer_type::SPPF;
            int out_ch = scale_ch(static_cast<int>(layer_cfg.args[0]));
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
            int out_ch = scale_ch(static_cast<int>(layer_cfg.args[0]));
            int ksize = static_cast<int>(layer_cfg.args[1]);
            int stride = static_cast<int>(layer_cfg.args[2]);

            auto conv = std::make_shared<AI::network::layers::conv2d_layer>(
                current_in_ch, out_ch, ksize, stride, ksize / 2,
                AI::network::core::_RELU
            );
            conv->enable_bn();
            nl.layer_ptr = conv;
            nl.channels = out_ch;
            current_in_ch = out_ch;

        } else if (layer_cfg.type == "C2f") {
            nl.type = layer_type::C2F;
            int out_ch = scale_ch(static_cast<int>(layer_cfg.args[0]));
            int repeats = scale_depth(layer_cfg.repeats);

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
                c2f_ptr->init_weights();
                // C2f 不改变空间尺寸，通道数在 build 时已设置
                current_c = layer.channels;
                break;
            }
            case layer_type::SPPF: {
                auto sppf_ptr = std::static_pointer_cast<layers::sppf_layer>(layer.layer_ptr);
                sppf_ptr->set_input_shape(current_h, current_w);
                sppf_ptr->init_weights();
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

// 预计算每层的消费者列表（哪些层消费了该层的输出）
// 用于权重预取：prepare_fn 中预取消费者层的权重
inline void yolov8_network::precompute_dependents() {
    dependents_of_.clear();
    dependents_of_.resize(layers_.size());
    for (int li = 0; li < static_cast<int>(layers_.size()); ++li) {
        auto& layer = layers_[static_cast<size_t>(li)];
        for (int from_idx : layer.from) {
            int resolved = resolve_from_index(from_idx, li);
            if (resolved > 0) {
                int prereq = resolved - 1;
                if (prereq != li && prereq >= 0 && prereq < static_cast<int>(layers_.size())) {
                    dependents_of_[static_cast<size_t>(prereq)].push_back(li);
                }
            }
        }
    }
    // 去重
    for (auto& deps : dependents_of_) {
        std::sort(deps.begin(), deps.end());
        deps.erase(std::unique(deps.begin(), deps.end()), deps.end());
    }
}

// 从 layer_outputs 中根据 from 索引收集层输入
// 对单输入层（CONV/C2F/SPPF/UPSAMPLE）：返回 from[0] 对应的输出
// 对多输入层（CONCAT/DETECT）：拼接多个来源的输出
inline aligned_vector<float> yolov8_network::collect_layer_input(
    const network_layer& layer, int li,
    const std::vector<aligned_vector<float>>& layer_outputs) const {
    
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
    aligned_vector<float> combined;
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
    std::vector<aligned_vector<float>>& layer_outputs,
    int batch_size) {

    // 确保输出缓冲区已预分配
    int spatial = (conv->kernel_size == 1 && conv->stride == 1 && conv->padding == 0)
        ? conv->input_height * conv->input_width
        : conv->output_height * conv->output_width;
    layer_outputs[static_cast<size_t>(li) + 1].resize(
        static_cast<size_t>(batch_size) * conv->out_channels * spatial);

    // 使用位图管理器的负载感知切片决策（通道级切片）
    auto& sched = AI::network::core::ai_scheduler::get_instance();
    int num_subtasks = sched.bitmap().decide_subtask_count(conv->out_channels, batch_size, spatial);

    // 原子计数器：最后一个完成的子任务将结果同步回 layer_outputs + 保存成员变量
    auto subtask_done = std::make_shared<std::atomic<int>>(0);

    dag_scheduler_.set_node_fn(li,
        // prepare_fn: 写 workspace，不写层对象成员（避免并发践踏）
        [this, conv, li, &layer_outputs, batch_size, num_subtasks](int) {
            auto& ws = this->workspace_[li];
            auto& layer_def = this->layers_[static_cast<size_t>(li)];
            aligned_vector<float> input = this->collect_layer_input(layer_def, li, layer_outputs);
            ws.input = input;
            // 准备输出缓冲区
            ws.output.resize(layer_outputs[static_cast<size_t>(li) + 1].size(), 0.0f);
            conv->forward_prepare_batch(input, batch_size, ws.output, ws.col_buffer);
            // 无子任务时直接同步到 layer_outputs
            if (num_subtasks == 0) {
                layer_outputs[static_cast<size_t>(li) + 1] = ws.output;
            }
            // 权重预取
            for (int next : this->dependents_of_[li]) {
                auto& nl = this->layers_[static_cast<size_t>(next)];
                switch (nl.type) {
                    case layer_type::CONV: {
                        auto next_conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(nl.layer_ptr);
                        _mm_prefetch((const char*)next_conv->weights.data(), _MM_HINT_T1);
                        _mm_prefetch((const char*)next_conv->bias.data(), _MM_HINT_T1);
                        break;
                    }
                    case layer_type::C2F: {
                        auto next_c2f = std::static_pointer_cast<layers::c2f_layer>(nl.layer_ptr);
                        _mm_prefetch((const char*)next_c2f->get_cv1_weights(), _MM_HINT_T1);
                        break;
                    }
                    case layer_type::SPPF: {
                        auto next_sppf = std::static_pointer_cast<layers::sppf_layer>(nl.layer_ptr);
                        _mm_prefetch((const char*)next_sppf->get_cv1_weights(), _MM_HINT_T1);
                        break;
                    }
                    default:
                        break;
                }
            }
        },
        // subtask_fn: 从 workspace 读取，输出写 workspace + layer_outputs
        [this, conv, li, &layer_outputs, batch_size, subtask_done, num_subtasks](int slice_id, int total) {
            auto& ws = this->workspace_[li];
            conv->forward_slice(slice_id, total, ws.input, batch_size, ws.output, ws.col_buffer);
            // 最后一个完成的子任务：BN + activation + 同步
            if (subtask_done->fetch_add(1) + 1 == num_subtasks) {
                if (conv->use_bn && conv->bn) {
                    bool is_1x1 = (conv->kernel_size == 1 && conv->stride == 1 && conv->padding == 0);
                    int spatial = is_1x1 ? (conv->input_height * conv->input_width)
                                         : (conv->output_height * conv->output_width);
                    conv->bn->forward(ws.output, batch_size, spatial);
                    ws.output = conv->bn->output;
                }
                for (size_t i = 0; i < ws.output.size(); ++i) {
                    ws.output[i] = AI::network::core::activate(ws.output[i], conv->act_type);
                }
                layer_outputs[static_cast<size_t>(li) + 1] = ws.output;
            }
        },
        num_subtasks
    );
}

inline void yolov8_network::register_dag_forward_c2f(int li,
    const std::shared_ptr<layers::c2f_layer>& c2f,
    std::vector<aligned_vector<float>>& layer_outputs,
    int batch_size) {

    // C2F 层输出缓冲区预分配
    layer_outputs[static_cast<size_t>(li) + 1].resize(
        static_cast<size_t>(batch_size) * c2f->get_out_channels() * c2f->get_output_height() * c2f->get_output_width());

    // C2F 内部共享 cv1_/cv2_/blocks_，不支持多 subtask 并发写入
    // 改为单 subtask，内部算子使用 num_threads 并行
    int num_subtasks = 1;

    // 原子计数器：最后一个完成的子任务将结果同步到成员变量
    auto subtask_done = std::make_shared<std::atomic<int>>(0);

    dag_scheduler_.set_node_fn(li,
        // prepare_fn: 写 workspace，不写层对象成员
        [this, c2f, li, &layer_outputs, batch_size, num_subtasks](int) {
            auto& ws = this->workspace_[li];
            auto& layer_def = this->layers_[static_cast<size_t>(li)];
            aligned_vector<float> input = this->collect_layer_input(layer_def, li, layer_outputs);
            ws.input = input;
            // 无子任务时直接执行完整 forward
            if (num_subtasks == 0) {
                c2f->forward(input, layer_outputs[static_cast<size_t>(li) + 1], batch_size, 1);
                ws.output = layer_outputs[static_cast<size_t>(li) + 1];
                c2f->c2f_output_ = ws.output;
                c2f->save_internal_state_for_backward();
            }
            // 权重预取
            for (int next : this->dependents_of_[li]) {
                auto& nl = this->layers_[static_cast<size_t>(next)];
                switch (nl.type) {
                    case layer_type::CONV: {
                        auto next_conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(nl.layer_ptr);
                        _mm_prefetch((const char*)next_conv->weights.data(), _MM_HINT_T1);
                        _mm_prefetch((const char*)next_conv->bias.data(), _MM_HINT_T1);
                        break;
                    }
                    case layer_type::C2F: {
                        auto next_c2f = std::static_pointer_cast<layers::c2f_layer>(nl.layer_ptr);
                        _mm_prefetch((const char*)next_c2f->get_cv1_weights(), _MM_HINT_T1);
                        break;
                    }
                    case layer_type::SPPF: {
                        auto next_sppf = std::static_pointer_cast<layers::sppf_layer>(nl.layer_ptr);
                        _mm_prefetch((const char*)next_sppf->get_cv1_weights(), _MM_HINT_T1);
                        break;
                    }
                    default:
                        break;
                }
            }
        },
        // subtask_fn: 从 workspace 读取输入
        [this, c2f, li, &layer_outputs, batch_size, subtask_done, num_subtasks](int slice_id, int total) {
            auto& ws = this->workspace_[li];
            int b0 = slice_id * batch_size / total;
            int b1 = (slice_id + 1) * batch_size / total;
            int conv_threads = static_cast<int>(thread::get_pool().core_threads());
            c2f->forward_batch_slice(ws.input, layer_outputs[static_cast<size_t>(li) + 1],
                                     batch_size, b0, b1, conv_threads);
            if (subtask_done->fetch_add(1) + 1 == num_subtasks) {
                ws.output = layer_outputs[static_cast<size_t>(li) + 1];
                c2f->c2f_output_ = ws.output;
                c2f->save_internal_state_for_backward();
            }
        },
        num_subtasks
    );
}

inline void yolov8_network::register_dag_forward_sppf(int li,
    const std::shared_ptr<layers::sppf_layer>& sppf,
    std::vector<aligned_vector<float>>& layer_outputs,
    int batch_size) {

    layer_outputs[static_cast<size_t>(li) + 1].resize(
        static_cast<size_t>(batch_size) * sppf->get_out_channels() * sppf->get_output_height() * sppf->get_output_width());

    // SPPF 内部共享 cv1_/cv2_，不支持多 subtask 并发写入（cv1_->forward/cv2_->forward 会修改成员变量 input/output）
    // 改为单 subtask，内部算子使用 num_threads 并行
    // 与 C2F 层采用相同策略
    int num_subtasks = 1;

    // 原子计数器：最后一个完成的子任务将结果同步到成员变量
    auto subtask_done = std::make_shared<std::atomic<int>>(0);

    dag_scheduler_.set_node_fn(li,
        // prepare_fn: 写 workspace，不写层对象成员
        [this, sppf, li, &layer_outputs, batch_size, num_subtasks](int) {
            auto& ws = this->workspace_[li];
            auto& layer_def = this->layers_[static_cast<size_t>(li)];
            aligned_vector<float> input = this->collect_layer_input(layer_def, li, layer_outputs);
            ws.input = input;
            if (num_subtasks == 0) {
                sppf->forward(input, layer_outputs[static_cast<size_t>(li) + 1], batch_size, 1);
                ws.output = layer_outputs[static_cast<size_t>(li) + 1];
            }
            // 权重预取
            for (int next : this->dependents_of_[li]) {
                auto& nl = this->layers_[static_cast<size_t>(next)];
                switch (nl.type) {
                    case layer_type::CONV: {
                        auto next_conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(nl.layer_ptr);
                        _mm_prefetch((const char*)next_conv->weights.data(), _MM_HINT_T1);
                        _mm_prefetch((const char*)next_conv->bias.data(), _MM_HINT_T1);
                        break;
                    }
                    case layer_type::C2F: {
                        auto next_c2f = std::static_pointer_cast<layers::c2f_layer>(nl.layer_ptr);
                        _mm_prefetch((const char*)next_c2f->get_cv1_weights(), _MM_HINT_T1);
                        break;
                    }
                    case layer_type::SPPF: {
                        auto next_sppf = std::static_pointer_cast<layers::sppf_layer>(nl.layer_ptr);
                        _mm_prefetch((const char*)next_sppf->get_cv1_weights(), _MM_HINT_T1);
                        break;
                    }
                    default:
                        break;
                }
            }
        },
        // subtask_fn: 从 workspace 读取输入
        [this, sppf, li, &layer_outputs, batch_size, subtask_done, num_subtasks](int slice_id, int total) {
            auto& ws = this->workspace_[li];
            int b0 = slice_id * batch_size / total;
            int b1 = (slice_id + 1) * batch_size / total;
            int conv_threads = static_cast<int>(thread::get_pool().core_threads());
            sppf->forward_batch_slice(ws.input, layer_outputs[static_cast<size_t>(li) + 1],
                                      batch_size, b0, b1, conv_threads);
            if (subtask_done->fetch_add(1) + 1 == num_subtasks) {
                ws.output = layer_outputs[static_cast<size_t>(li) + 1];
            }
        },
        num_subtasks
    );
}

inline void yolov8_network::register_dag_forward_upsample(int li,
    const std::shared_ptr<layers::upsample_layer>& upsample,
    std::vector<aligned_vector<float>>& layer_outputs,
    int batch_size) {

    int spatial = upsample->get_output_height() * upsample->get_output_width();
    layer_outputs[static_cast<size_t>(li) + 1].resize(
        static_cast<size_t>(batch_size) * upsample->get_output_channels() * spatial);

    // 使用位图管理器的负载感知切片决策（batch级切片）
    // 注意：切片数不能超过 batch_size，否则整数除法会导致 b0==b1 的零长度切片
    auto& sched = AI::network::core::ai_scheduler::get_instance();
    int upsample_spatial = upsample->get_output_height() * upsample->get_output_width();
    int num_subtasks = std::min(sched.bitmap().decide_subtask_count(upsample->get_output_channels(), batch_size, upsample_spatial), batch_size);

    // 原子计数器：最后一个完成的子任务将结果同步到成员变量
    auto subtask_done = std::make_shared<std::atomic<int>>(0);

    dag_scheduler_.set_node_fn(li,
        // prepare_fn: 写 workspace
        [this, upsample, li, &layer_outputs, batch_size, num_subtasks](int) {
            auto& ws = this->workspace_[li];
            auto& layer_def = this->layers_[static_cast<size_t>(li)];
            aligned_vector<float> input = this->collect_layer_input(layer_def, li, layer_outputs);
            ws.input = input;
            if (num_subtasks == 0) {
                upsample->forward(input, layer_outputs[static_cast<size_t>(li) + 1], batch_size);
                ws.output = layer_outputs[static_cast<size_t>(li) + 1];
            }
            // 权重预取
            for (int next : this->dependents_of_[li]) {
                auto& nl = this->layers_[static_cast<size_t>(next)];
                switch (nl.type) {
                    case layer_type::CONV: {
                        auto next_conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(nl.layer_ptr);
                        _mm_prefetch((const char*)next_conv->weights.data(), _MM_HINT_T1);
                        _mm_prefetch((const char*)next_conv->bias.data(), _MM_HINT_T1);
                        break;
                    }
                    case layer_type::C2F: {
                        auto next_c2f = std::static_pointer_cast<layers::c2f_layer>(nl.layer_ptr);
                        _mm_prefetch((const char*)next_c2f->get_cv1_weights(), _MM_HINT_T1);
                        break;
                    }
                    case layer_type::SPPF: {
                        auto next_sppf = std::static_pointer_cast<layers::sppf_layer>(nl.layer_ptr);
                        _mm_prefetch((const char*)next_sppf->get_cv1_weights(), _MM_HINT_T1);
                        break;
                    }
                    default:
                        break;
                }
            }
        },
        // subtask_fn: 从 workspace 读取输入
        [this, upsample, li, &layer_outputs, batch_size, subtask_done, num_subtasks](int slice_id, int total) {
            auto& ws = this->workspace_[li];
            int b0 = slice_id * batch_size / total;
            int b1 = (slice_id + 1) * batch_size / total;
            upsample->forward_batch_slice(ws.input, layer_outputs[static_cast<size_t>(li) + 1],
                                          batch_size, b0, b1);
            if (subtask_done->fetch_add(1) + 1 == num_subtasks) {
                ws.output = layer_outputs[static_cast<size_t>(li) + 1];
            }
        },
        num_subtasks
    );
}

inline void yolov8_network::register_dag_forward_concat(int li,
    const std::shared_ptr<layers::concat_layer>& concat,
    std::vector<aligned_vector<float>>& layer_outputs,
    int batch_size) {

    print(MES::_log, "[register_dag_forward_concat] li={} batch_size={}", li, batch_size);
    print(MES::_log, "[register_dag_forward_concat] output_channels={} output_height={} output_width={}",
          concat->get_output_channels(), concat->get_output_height(), concat->get_output_width());
    print(MES::_log, "[register_dag_forward_concat] input_shapes_.size()={}", concat->get_input_shapes().size());

    layer_outputs[static_cast<size_t>(li) + 1].resize(
        static_cast<size_t>(batch_size) * concat->get_output_channels() * concat->get_output_height() * concat->get_output_width());
    print(MES::_log, "[register_dag_forward_concat] layer_outputs[{}] size={}", li+1, layer_outputs[static_cast<size_t>(li) + 1].size());

    // 收集多输入（prepare 阶段共享）
    auto shared_inputs = std::make_shared<std::vector<aligned_vector<float>>>();

    print(MES::_log, "[register_dag_forward_concat] 准备调用set_node_fn");
    print(MES::_log, "[register_dag_forward_concat] dag_scheduler_.is_initialized()={}", dag_scheduler_.is_initialized());
    dag_scheduler_.set_node_fn(li,
        // prepare_fn: 收集多输入
        [this, concat, li, &layer_outputs, batch_size, shared_inputs](int) {
            auto& layer_def = this->layers_[static_cast<size_t>(li)];
            shared_inputs->clear();
            for (int from_idx : layer_def.from) {
                int resolved = this->resolve_from_index(from_idx, li);
                shared_inputs->push_back(layer_outputs[static_cast<size_t>(resolved)]);
            }
            // 权重预取：预取消费者层的权重到 L2 缓存
            for (int next : this->dependents_of_[li]) {
                auto& nl = this->layers_[static_cast<size_t>(next)];
                switch (nl.type) {
                    case layer_type::CONV: {
                        auto next_conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(nl.layer_ptr);
                        _mm_prefetch((const char*)next_conv->weights.data(), _MM_HINT_T1);
                        _mm_prefetch((const char*)next_conv->bias.data(), _MM_HINT_T1);
                        break;
                    }
                    case layer_type::C2F: {
                        auto next_c2f = std::static_pointer_cast<layers::c2f_layer>(nl.layer_ptr);
                        _mm_prefetch((const char*)next_c2f->get_cv1_weights(), _MM_HINT_T1);
                        break;
                    }
                    case layer_type::SPPF: {
                        auto next_sppf = std::static_pointer_cast<layers::sppf_layer>(nl.layer_ptr);
                        _mm_prefetch((const char*)next_sppf->get_cv1_weights(), _MM_HINT_T1);
                        break;
                    }
                    default:
                        break;
                }
            }
        },
        // subtask_fn: 始终使用 forward_batch_slice（避免 forward() 的大小断言问题）
        [shared_inputs, &layer_outputs, concat, li, batch_size](int slice_id, int total) {
            int b0 = slice_id * batch_size / total;
            int b1 = (slice_id + 1) * batch_size / total;
            concat->forward_batch_slice(*shared_inputs, layer_outputs[static_cast<size_t>(li) + 1],
                                        batch_size, b0, b1);
        },
        // 始终使用1个子任务（forward_batch_slice 处理完整 batch）
        1
    );
}

inline void yolov8_network::register_dag_forward_detect(int li,
    const std::shared_ptr<layers::detect_head>& detect,
    std::vector<aligned_vector<float>>& layer_outputs,
    int batch_size) {

    // 收集特征图（prepare 阶段共享）
    auto shared_feature_maps = std::make_shared<std::vector<aligned_vector<float>>>();

    if (training_) {
        // 训练模式：使用 prepare_fn + subtask_fn（batch级切片）
        // 注意：每个 subtask 写独立缓冲区，最后一个完成的负责拼接，
        // 避免多线程并发写同一个 layer_outputs[li+1] 导致堆数据竞争。
        auto& sched = AI::network::core::ai_scheduler::get_instance();
        // Detect 层输出通道数：nc * 4 + nc（box + cls），空间尺寸从 layer 定义获取
        auto& layer_def_detect = this->layers_[static_cast<size_t>(li)];
        int detect_out_channels = layer_def_detect.channels;  // 已在 build 时设置为 nc * 4 + nc
        int detect_spatial = layer_def_detect.height * layer_def_detect.width;
        int num_subtasks = sched.bitmap().decide_subtask_count(detect_out_channels, batch_size, detect_spatial);
        auto subtask_done = std::make_shared<std::atomic<int>>(0);

        // 每个 subtask 的独立输出缓冲区（避免并发写同一个 vector）
        auto per_subtask_outputs = std::make_shared<std::vector<aligned_vector<float>>>(num_subtasks);

        dag_scheduler_.set_node_fn(li,
            // prepare_fn: 收集特征图
            [this, detect, li, &layer_outputs, batch_size, shared_feature_maps, num_subtasks](int) {
                auto& layer_def = this->layers_[static_cast<size_t>(li)];
                shared_feature_maps->clear();
                for (int from_idx : layer_def.from) {
                    int resolved = this->resolve_from_index(from_idx, li);
                    shared_feature_maps->push_back(layer_outputs[static_cast<size_t>(resolved)]);
                }
                // 无子任务时直接执行完整 forward
                if (num_subtasks == 0) {
                    detect->forward_training(*shared_feature_maps, layer_outputs[static_cast<size_t>(li) + 1], batch_size);
                }
                // 权重预取：预取消费者层的权重到 L2 缓存
                for (int next : this->dependents_of_[li]) {
                    auto& nl = this->layers_[static_cast<size_t>(next)];
                    switch (nl.type) {
                        case layer_type::CONV: {
                            auto next_conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(nl.layer_ptr);
                            _mm_prefetch((const char*)next_conv->weights.data(), _MM_HINT_T1);
                            _mm_prefetch((const char*)next_conv->bias.data(), _MM_HINT_T1);
                            break;
                        }
                        case layer_type::C2F: {
                            auto next_c2f = std::static_pointer_cast<layers::c2f_layer>(nl.layer_ptr);
                            _mm_prefetch((const char*)next_c2f->get_cv1_weights(), _MM_HINT_T1);
                            break;
                        }
                        case layer_type::SPPF: {
                            auto next_sppf = std::static_pointer_cast<layers::sppf_layer>(nl.layer_ptr);
                            _mm_prefetch((const char*)next_sppf->get_cv1_weights(), _MM_HINT_T1);
                            break;
                        }
                        default:
                            break;
                    }
                }
            },
            // subtask_fn: 每个子任务写独立缓冲区，最后一个完成的负责拼接
            [this, detect, li, &layer_outputs, batch_size, shared_feature_maps,
             subtask_done, num_subtasks, per_subtask_outputs](int slice_id, int total) {
                int b0 = slice_id * batch_size / total;
                int b1 = (slice_id + 1) * batch_size / total;
                // 写入独立缓冲区（无竞争）
                detect->forward_batch_slice(*shared_feature_maps,
                                            (*per_subtask_outputs)[static_cast<size_t>(slice_id)],
                                            batch_size, b0, b1);
                // 最后一个完成的子任务：按序拼接所有缓冲区到 layer_outputs，然后释放
                if (subtask_done->fetch_add(1) + 1 == num_subtasks) {
                    auto& out = layer_outputs[static_cast<size_t>(li) + 1];
                    out.clear();
                    for (int s = 0; s < num_subtasks; ++s) {
                        auto& buf = (*per_subtask_outputs)[static_cast<size_t>(s)];
                        out.insert(out.end(),
                                   std::make_move_iterator(buf.begin()),
                                   std::make_move_iterator(buf.end()));
                        buf.clear();
                        buf.shrink_to_fit();
                    }
                    // 释放全部子任务缓冲区
                    per_subtask_outputs->clear();
                    per_subtask_outputs->shrink_to_fit();
                }
            },
            num_subtasks
        );
    } else {
        // 推理模式：单个 prepare_fn 执行全部（forward_decode_slice 使用 anchor 级分片）
        dag_scheduler_.set_node_fn(li,
            [this, detect, li, &layer_outputs, batch_size, shared_feature_maps](int) {
                auto& layer_def = this->layers_[static_cast<size_t>(li)];
                shared_feature_maps->clear();
                for (int from_idx : layer_def.from) {
                    int resolved = this->resolve_from_index(from_idx, li);
                    shared_feature_maps->push_back(layer_outputs[static_cast<size_t>(resolved)]);
                }
                std::vector<layers::detection> dets;
                detect->forward_inference(*shared_feature_maps, dets, batch_size);
                aligned_vector<float> serialized;
                for (const auto& det : dets) {
                    serialized.push_back(det.x1);
                    serialized.push_back(det.y1);
                    serialized.push_back(det.x2);
                    serialized.push_back(det.y2);
                    serialized.push_back(det.confidence);
                    for (float p : det.class_probs) serialized.push_back(p);
                }
                layer_outputs[static_cast<size_t>(li) + 1] = std::move(serialized);
                // 权重预取：预取消费者层的权重到 L2 缓存
                for (int next : this->dependents_of_[li]) {
                    auto& nl = this->layers_[static_cast<size_t>(next)];
                    switch (nl.type) {
                        case layer_type::CONV: {
                            auto next_conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(nl.layer_ptr);
                            _mm_prefetch((const char*)next_conv->weights.data(), _MM_HINT_T1);
                            _mm_prefetch((const char*)next_conv->bias.data(), _MM_HINT_T1);
                            break;
                        }
                        case layer_type::C2F: {
                            auto next_c2f = std::static_pointer_cast<layers::c2f_layer>(nl.layer_ptr);
                            _mm_prefetch((const char*)next_c2f->get_cv1_weights(), _MM_HINT_T1);
                            break;
                        }
                        case layer_type::SPPF: {
                            auto next_sppf = std::static_pointer_cast<layers::sppf_layer>(nl.layer_ptr);
                            _mm_prefetch((const char*)next_sppf->get_cv1_weights(), _MM_HINT_T1);
                            break;
                        }
                        default:
                            break;
                    }
                }
            },
            nullptr,
            0
        );
    }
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
inline const aligned_vector<float>& yolov8_network::get_layer_output(
    const std::vector<aligned_vector<float>>& layer_outputs, int from_idx, int current_layer_idx
) const {
    int idx = resolve_from_index(from_idx, current_layer_idx);
    if (idx >= 0 && idx < static_cast<int>(layer_outputs.size())) {
        return layer_outputs[idx];
    }
    static const aligned_vector<float> empty;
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

    // 转换输入为 aligned_vector 以匹配层接口
    std::vector<aligned_vector<float>> layer_outputs;
    layer_outputs.push_back(aligned_vector<float>(input.begin(), input.end()));

    for (int li = 0; li < static_cast<int>(layers_.size()); ++li) {
        auto& layer = layers_[li];
        aligned_vector<float> layer_output;

        switch (layer.type) {
            case layer_type::CONV: {
                auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(layer.layer_ptr);

                aligned_vector<float> layer_input;
                if (layer.from.empty() || (layer.from.size() == 1 && layer.from[0] == -1)) {
                    layer_input = layer_outputs.back();
                } else if (layer.from.size() == 1) {
                    int resolved = resolve_from_index(layer.from[0], li);
                    layer_input = layer_outputs[static_cast<size_t>(resolved)];
                }

                conv->forward(layer_input, batch_size, conv_threads);
                layer_output = conv->output;
                break;
            }
            case layer_type::C2F: {
                auto c2f = std::static_pointer_cast<layers::c2f_layer>(layer.layer_ptr);

                aligned_vector<float> layer_input;
                if (layer.from.empty() || (layer.from.size() == 1 && layer.from[0] == -1)) {
                    layer_input = layer_outputs.back();
                } else if (layer.from.size() == 1) {
                    int resolved = resolve_from_index(layer.from[0], li);
                    layer_input = layer_outputs[static_cast<size_t>(resolved)];
                }

                c2f->forward(layer_input, layer_output, batch_size, conv_threads);
                break;
            }
            case layer_type::SPPF: {
                auto sppf = std::static_pointer_cast<layers::sppf_layer>(layer.layer_ptr);

                aligned_vector<float> layer_input;
                if (layer.from.empty() || (layer.from.size() == 1 && layer.from[0] == -1)) {
                    layer_input = layer_outputs.back();
                } else if (layer.from.size() == 1) {
                    int resolved = resolve_from_index(layer.from[0], li);
                    layer_input = layer_outputs[static_cast<size_t>(resolved)];
                }

                sppf->forward(layer_input, layer_output, batch_size, conv_threads);
                break;
            }
            case layer_type::UPSAMPLE: {
                auto upsample = std::static_pointer_cast<layers::upsample_layer>(layer.layer_ptr);

                aligned_vector<float> layer_input;
                if (layer.from.empty() || (layer.from.size() == 1 && layer.from[0] == -1)) {
                    layer_input = layer_outputs.back();
                } else if (layer.from.size() == 1) {
                    int resolved = resolve_from_index(layer.from[0], li);
                    layer_input = layer_outputs[static_cast<size_t>(resolved)];
                }

                upsample->forward(layer_input, layer_output, batch_size);
                break;
            }
            case layer_type::CONCAT: {
                auto concat = std::static_pointer_cast<layers::concat_layer>(layer.layer_ptr);

                std::vector<aligned_vector<float>> multi_inputs;
                std::vector<std::tuple<int, int, int>> input_shapes;

                for (int from_idx : layer.from) {
                    int resolved = resolve_from_index(from_idx, li);
                    const auto& out = layer_outputs[static_cast<size_t>(resolved)];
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

                std::vector<aligned_vector<float>> feature_maps;
                std::vector<std::tuple<int, int, int>> shapes;

                for (int from_idx : layer.from) {
                    int resolved = resolve_from_index(from_idx, li);
                    const auto& out = layer_outputs[static_cast<size_t>(resolved)];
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
                        layer_output.push_back(det.x1);
                        layer_output.push_back(det.y1);
                        layer_output.push_back(det.x2);
                        layer_output.push_back(det.y2);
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

    // 转换返回值为 std::vector<std::vector<float>>
    std::vector<std::vector<float>> result;
    result.reserve(layer_outputs.size());
    for (const auto& v : layer_outputs) {
        result.emplace_back(v.begin(), v.end());
    }
    return result;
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
    print(MES::_log, "[forward_batch] 进入forward_batch函数");
    // layer_outputs[i] 保存第 i 层的批量输出（连续 [N, C, H, W] 内存块）
    // layer_outputs[0] = 网络输入（batch 维度已合并）
    std::vector<aligned_vector<float>> layer_outputs;
    layer_outputs.reserve(layers_.size() + 1);

    // ===== Batch 降维：将 N 个 [C, H, W] 拼接为 [N, C, H, W] 连续内存 =====
    if (inputs.empty()) return {};
    const size_t single_size = inputs[0].size();

    print(MES::_log, "[forward_batch] 开始 batch_size={} single_size={}", batch_size, single_size);

    // 防御性检查：限制单个样本最大尺寸
    const size_t MAX_SINGLE_SIZE = 100000000;  // 100MB上限
    if (single_size > MAX_SINGLE_SIZE) {
        print(MES::_err, "[forward_batch] single_size超过上限");
        return {};  // 过大，避免内存分配失败
    }

    // 防御性检查：限制batch总大小
    const size_t MAX_BATCH_SIZE = 128;
    if (batch_size > MAX_BATCH_SIZE) {
        batch_size = MAX_BATCH_SIZE;  // 限制batch大小
    }

    aligned_vector<float> batch_input;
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

    // 1.5 初始化 workspace（不清空，backward 需要读取）
    // 估算总内存预算：每层 input+output+col_buffer，按 batch_size 缩放
    size_t total_budget = 0;
    for (auto& layer : layers_) {
        size_t layer_bytes = static_cast<size_t>(batch_size) * layer.channels * layer.height * layer.width * sizeof(float) * 3;
        total_budget += layer_bytes;
    }
    forward_token_ = std::make_unique<runtime::memory::MemoryToken>("forward_workspace", total_budget);

    // 2. 构建 DAG 依赖关系
    std::vector<std::vector<int>> deps;
    print(MES::_log, "[forward_batch] 开始构建DAG依赖");
    build_dag_dependencies(deps);
    print(MES::_log, "[forward_batch] DAG依赖构建完成, deps.size()={}", deps.size());

    // 2.1 预计算消费者列表（用于权重预取）
    precompute_dependents();

    // 3. 初始化 DAG 调度器（先 reset 清除上一轮残留状态）
    print(MES::_log, "[forward_batch] 开始初始化dag_scheduler");
    dag_scheduler_.reset();
    dag_scheduler_.init(static_cast<int>(layers_.size()), deps);
    print(MES::_log, "[forward_batch] dag_scheduler初始化完成");

    // 关联位图管理器（用于负载感知的切片数决策）
    { auto& sched = AI::network::core::ai_scheduler::get_instance();
      dag_scheduler_.set_bitmap(&sched.bitmap()); }

    // 4. 注册各层为 DAG 节点（必须每次注册，因为 lambda 捕获的是当前 batch 的数据引用）
    for (int li = 0; li < static_cast<int>(layers_.size()); ++li) {
        auto& layer = layers_[static_cast<size_t>(li)];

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

    // 保存 layer_outputs 供 backward_dag 读取 forward 数据（移动而非拷贝，节省内存）
    saved_layer_outputs_ = std::move(layer_outputs);

    // workspace 和 forward_token 在 saved_layer_outputs_ 赋值后即可释放：
    // backward_dag/bw_sequential 统一从 saved_layer_outputs_ 读取 forward 输入/输出，
    // 不再依赖 workspace_[li].output（已移除 DETECT backward 中的 workspace fallback）。
    workspace_.clear();
    workspace_.rehash(0);
    forward_token_.reset();

    // ===== 按 batch 维度拆分最终输出 =====
    // 保存完整的 batch 输出供 backward_dag 使用
    last_batch_output_ = saved_layer_outputs_.back();

    // 最终层输出 shape = [N, C_out, H_out, W_out]（连续内存）
    const aligned_vector<float>& final_out = last_batch_output_;
    const size_t per_sample_size = final_out.size() / static_cast<size_t>(batch_size);

    std::vector<aligned_vector<float>> per_sample_outputs(batch_size);
    for (int i = 0; i < batch_size; ++i) {
        per_sample_outputs[i].assign(
            final_out.begin() + i * per_sample_size,
            final_out.begin() + (i + 1) * per_sample_size);
    }
    // 转换返回值为 std::vector<std::vector<float>>
    std::vector<std::vector<float>> result(per_sample_outputs.size());
    for (size_t i = 0; i < per_sample_outputs.size(); ++i) {
        result[i].assign(per_sample_outputs[i].begin(), per_sample_outputs[i].end());
    }
    return result;
}

// ============================================================================
// DAG 反向传播
// ============================================================================

// 从正向依赖构建反向 DAG 依赖关系
// 反向传播时，层 li 必须等待其所有消费者完成反向后才执行
//（因为消费者产生 li 所需的反向梯度）
inline void yolov8_network::build_backward_dag_dependencies(
    std::vector<std::vector<int>>& backward_deps) const {
    backward_deps.resize(layers_.size());
    for (int li = 0; li < static_cast<int>(layers_.size()); ++li) {
        auto& layer = layers_[static_cast<size_t>(li)];
        if (layer.from.empty()) {
            if (li > 0) {
                // 无显式依赖的层（非输入层）：隐式依赖 li+1 层消费其输出
                // 反向中 li+1 产生的梯度需路由回 li
                if (li + 1 < static_cast<int>(layers_.size())) {
                    backward_deps[static_cast<size_t>(li)].push_back(li + 1);
                }
            }
        } else {
            for (int from_idx : layer.from) {
                int resolved = resolve_from_index(from_idx, li);
                if (resolved > 0) {
                    int prereq = resolved - 1;  // li 正向依赖的前置层
                    // li 消费了 prereq 的输出 → 反向中 prereq 依赖 li
                    //（li 产生梯度给 prereq）
                    if (prereq != li) {
                        backward_deps[static_cast<size_t>(prereq)].push_back(li);
                    }
                }
            }
        }
        // 去重（防止同一个前置节点出现多次）
        auto& deps = backward_deps[static_cast<size_t>(li)];
        std::sort(deps.begin(), deps.end());
        deps.erase(std::unique(deps.begin(), deps.end()), deps.end());
    }
}

// DAG 反向传播：构建反向依赖图，以 DAG 并行执行反向传播
// 每个层的反向传播在所有消费其输出的层完成反向后才执行
inline void yolov8_network::backward_dag(
    const std::vector<float>& current_grad, int batch_size) {

    print(MES::_log, "[backward_dag] 进入backward_dag函数, layers_.size()={}", layers_.size());
    if (layers_.empty()) return;

    // 转换为 aligned_vector 以匹配层接口
    const aligned_vector<float> aligned_grad(current_grad.begin(), current_grad.end());

    // backward 直接从 saved_layer_outputs_ 读取，不再设置 workspace 指针

    print(MES::_log, "[backward_dag] 开始 batch_size={}", batch_size);

    // 1. 分配梯度缓冲区（每个层一个，用于存储该层的反向传播输出梯度）
    grad_buffers_.resize(layers_.size());
    print(MES::_log, "[backward_dag] grad_buffers_.size()={}", grad_buffers_.size());

    // 2. 构建反向 DAG 依赖关系
    //    backward_deps[li] = 层 li 的反向传播依赖的前置节点
    //    （正向中消费 li 输出的层）
    std::vector<std::vector<int>> backward_deps;
    print(MES::_log, "[backward_dag] 开始构建backward_deps");
    build_backward_dag_dependencies(backward_deps);
    print(MES::_log, "[backward_dag] backward_deps.size()={}", backward_deps.size());
    for (int i = 0; i < static_cast<int>(backward_deps.size()); ++i) {
        print(MES::_log, "[backward_dag] backward_deps[{}] size={}", i, backward_deps[i].size());
    }

    // 3. 初始化 DAG 调度器
    print(MES::_log, "[backward_dag] 开始重置dag_scheduler_");
    dag_scheduler_.reset();
    print(MES::_log, "[backward_dag] 开始初始化dag_scheduler_");
    dag_scheduler_.init(static_cast<int>(layers_.size()), backward_deps);
    print(MES::_log, "[backward_dag] dag_scheduler_初始化完成");

    print(MES::_log, "[backward_dag] 开始获取ai_scheduler");
    auto& sched = AI::network::core::ai_scheduler::get_instance();
    print(MES::_log, "[backward_dag] 开始设置bitmap");
    dag_scheduler_.set_bitmap(&sched.bitmap());
    print(MES::_log, "[backward_dag] bitmap设置完成");

    // 4. 注册各层为 DAG 反向传播节点
    for (int li = 0; li < static_cast<int>(layers_.size()); ++li) {
        print(MES::_log, "[backward_dag] 注册节点 {} 类型 {}", li, static_cast<int>(layers_[static_cast<size_t>(li)].type));
        auto& layer = layers_[static_cast<size_t>(li)];

        switch (layer.type) {
            case layer_type::DETECT: {
                auto detect = std::static_pointer_cast<layers::detect_head>(layer.layer_ptr);
                // DETECT backward:
                // loss 梯度布局 (per-sample): [s0_scale0, s0_scale1, s0_scale2, s1_scale0, ...]
                // 需要把每个 scale 的梯度路由到对应的 C2f 层
                dag_scheduler_.set_node_fn(li,
                    [this, detect, li, &aligned_grad, batch_size](int) {
                        // DETECT backward: 通过 detect_head::backward 计算输入梯度
                        // 重建 feature maps（DAG forward 没有调用 save_feature_maps）
                        auto& lyr = this->layers_[static_cast<size_t>(li)];
                        std::vector<aligned_vector<float>> feature_maps;
                        for (int from_idx : lyr.from) {
                            int resolved = this->resolve_from_index(from_idx, li);
                            if (resolved > 0) {
                                int from_li = resolved - 1;
                                // 从 saved_layer_outputs_ 读取（DAG forward 已将每个层输出写入 layer_outputs[li+1]）
                                if (from_li >= 0 && from_li + 1 < static_cast<int>(this->saved_layer_outputs_.size())
                                    && !this->saved_layer_outputs_[static_cast<size_t>(from_li + 1)].empty()) {
                                    feature_maps.push_back(this->saved_layer_outputs_[static_cast<size_t>(from_li + 1)]);
                                } else {
                                    print(MES::_err, "[backward_dag] DETECT[{}] 缺少前层输出 saved_layer_outputs_[{}], 跳过",
                                          li, from_li + 1);
                                    feature_maps.push_back(aligned_vector<float>());
                                }
                            }
                        }
                        detect->save_feature_maps(feature_maps);

                        std::vector<aligned_vector<float>> grad_inputs;
                        detect->backward(aligned_grad, grad_inputs, batch_size);

                        for (size_t si = 0; si < lyr.from.size() && si < grad_inputs.size(); ++si) {
                            int from_idx = lyr.from[si];
                            int resolved = this->resolve_from_index(from_idx, li);
                            if (resolved > 0) {
                                int c2f_li = resolved - 1;
                                this->grad_buffers_[static_cast<size_t>(c2f_li)] = aligned_vector<float>(grad_inputs[si].begin(), grad_inputs[si].end());
                            }
                        }
                    },
                    nullptr, 0);
                break;
            }
            case layer_type::CONCAT: {
                auto concat = std::static_pointer_cast<layers::concat_layer>(layer.layer_ptr);
                // 预分配梯度缓冲区（Concat 输出梯度 = batch * 所有输入通道之和）
                size_t total_size = 0;
                for (int from_idx : layer.from) {
                    auto [fc, fh, fw] = get_layer_shape(from_idx, li);
                    total_size += static_cast<size_t>(batch_size) * fc * fh * fw;
                }
                grad_buffers_[static_cast<size_t>(li)].resize(total_size, 0.0f);

                dag_scheduler_.set_node_fn(li,
                    [this, concat, li, batch_size](int) {
                        print(MES::_log, "[backward] CONCAT[{}] 开始反向传播", li);
                        // 从自身 grad_buffers_ 获取梯度（由下游层通过 route_gradient_to_prereqs 写入）
                        aligned_vector<float> grad_output = this->collect_backward_gradient(li, batch_size);
                        clip_gradient_inplace(grad_output);  // 层间梯度裁剪
                        print(MES::_log, "[backward] CONCAT[{}] grad_output.size()={}", li, grad_output.size());
                        // === 诊断 ===
                        {
                            size_t nz = 0; float mx = 0.0f;
                            for (float g : grad_output) { if (g != 0.0f) nz++; if (std::abs(g) > mx) mx = std::abs(g); }
                            size_t expected = 0;
                            for (auto& [c,h,w] : concat->get_input_shapes()) expected += static_cast<size_t>(batch_size)*c*h*w;
                            if (debug::show_all_debug()) print(MES::_inf, "[DIAG-CONCAT-BWD] li={} grad_out_size={} expected={} nonzero={} max_abs={:.6f}",
                                   li, grad_output.size(), expected, nz, mx);
                        }

                        std::vector<aligned_vector<float>> grad_inputs;
                        concat->backward(grad_output, grad_inputs, batch_size);
                        print(MES::_log, "[backward] CONCAT[{}] backward完成, grad_inputs.size()={}", li, grad_inputs.size());

                        // 路由梯度到前置层（累积式写入，加锁防多消费者并发写同一 buffer）
                        {
                            std::lock_guard<std::mutex> lock(*this->grad_route_mtx_);
                            auto& lyr = this->layers_[static_cast<size_t>(li)];
                            size_t grad_idx = 0;
                            for (int from_idx : lyr.from) {
                                int resolved = this->resolve_from_index(from_idx, li);
                                if (resolved > 0 && grad_idx < grad_inputs.size()) {
                                    int prereq = resolved - 1;
                                    auto& target = this->grad_buffers_[static_cast<size_t>(prereq)];
                                    auto& source = grad_inputs[grad_idx];
                                    if (target.empty()) {
                                        target = std::move(source);
                                    } else if (target.size() == source.size()) {
                                        for (size_t k = 0; k < target.size(); ++k) {
                                            target[k] += source[k];
                                        }
                                    }
                                    ++grad_idx;
                                }
                            }
                        }
                    },
                    nullptr, 0);
                break;
            }
            case layer_type::CONV: {
                auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(layer.layer_ptr);
                // 预分配梯度缓冲区：使用 output_size（梯度流入尺寸 = 下游层的 grad_input）
                int output_size = conv->out_channels * conv->output_height * conv->output_width;
                grad_buffers_[static_cast<size_t>(li)].resize(
                    static_cast<size_t>(batch_size) * output_size, 0.0f);

                dag_scheduler_.set_node_fn(li,
                    [this, conv, li, batch_size](int) {
                        // 收集输入梯度（从所有消费该层输出的层）
                        aligned_vector<float> dout = this->collect_backward_gradient(li, batch_size);
                        // === 诊断 ===
                        {
                            size_t nz = 0; float mx = 0.0f;
                            for (float g : dout) { if (g != 0.0f) nz++; if (std::abs(g) > mx) mx = std::abs(g); }
                            if (debug::show_all_debug()) print(MES::_inf, "[DIAG-CONV-BWD] li={} dout_size={} nonzero={} max_abs={:.6f} out_ch={}",
                                   li, dout.size(), nz, mx, conv->out_channels);
                        }
                        clip_gradient_inplace(dout);  // 层间梯度裁剪

                        aligned_vector<float> din;
                        auto& bwd_sched = AI::network::core::ai_scheduler::get_instance();
                        int bwd_spatial = conv->input_height * conv->input_width;
                        int bwd_threads = bwd_sched.bitmap().decide_subtask_count(conv->out_channels, batch_size, bwd_spatial);
                        print(MES::_log, "[backward_dag] CONV[{}] 准备调用backward", li);
                        // 统一数据链路：直接从 saved_layer_outputs_ 零拷贝读取（指针引用，无内存分配）
                        const aligned_vector<float>* fwd_in = nullptr;
                        const aligned_vector<float>* fwd_out = nullptr;
                        int in_expected = batch_size * conv->in_channels * conv->input_height * conv->input_width;
                        int out_expected = batch_size * conv->out_channels * conv->output_height * conv->output_width;

                        // 1. 从 saved_layer_outputs_ 直接读取（零拷贝指针）
                        if (li >= 0 && li < static_cast<int>(saved_layer_outputs_.size())
                            && static_cast<int>(saved_layer_outputs_[li].size()) == in_expected) {
                            fwd_in = &saved_layer_outputs_[li];
                            print(MES::_log, "[backward_dag] CONV[{}] fwd_in 从 saved_layer_outputs_[{}] 获取 ({} floats)", li, li, fwd_in->size());
                        } else {
                            print(MES::_log, "[backward_dag] CONV[{}] saved_layer_outputs_[{}] 为空或大小不匹配 (expected={}, got={})",
                                  li, li, in_expected, (li >= 0 && li < static_cast<int>(saved_layer_outputs_.size())) ? saved_layer_outputs_[li].size() : 0);
                        }
                        if (li + 1 < static_cast<int>(saved_layer_outputs_.size())
                            && static_cast<int>(saved_layer_outputs_[li + 1].size()) == out_expected) {
                            fwd_out = &saved_layer_outputs_[li + 1];
                            print(MES::_log, "[backward_dag] CONV[{}] fwd_out 从 saved_layer_outputs_[{}] 获取 ({} floats)", li, li + 1, fwd_out->size());
                        } else {
                            print(MES::_log, "[backward_dag] CONV[{}] saved_layer_outputs_[{}] 为空或大小不匹配 (expected={}, got={})",
                                  li, li + 1, out_expected, (li + 1 < static_cast<int>(saved_layer_outputs_.size())) ? saved_layer_outputs_[li + 1].size() : 0);
                        }

                        // 2. saved 缺失时从 GPU cache 下载到 workspace
                        auto& ws = this->workspace_[li];
                        if (!fwd_in) {
                            auto fwd_in_gpu_it = fwd_input_gpu_cache_.find(li);
                            if (fwd_in_gpu_it != fwd_input_gpu_cache_.end() && fwd_in_gpu_it->second.buffer) {
                                print(MES::_log, "[backward_dag] CONV[{}] fwd_in 从 fwd_input_gpu_cache_[{}] 下载", li, li);
                                std::vector<float> tmp;
                                auto& bwd_disp_ref = AI::network::compatible::compatible_gpu_manager::instance().get_backward_dispatcher();
                                auto dl_result = bwd_disp_ref.download_tensor(fwd_in_gpu_it->second, tmp);
                                if (dl_result.ok()) {
                                    ws.input.assign(tmp.begin(), tmp.end());
                                    if (static_cast<int>(ws.input.size()) == in_expected) {
                                        fwd_in = &ws.input;
                                        print(MES::_log, "[backward_dag] CONV[{}] fwd_in GPU cache下载成功 ({} floats)", li, ws.input.size());
                                    } else {
                                        print(MES::_err, "[backward_dag] CONV[{}] fwd_in GPU cache下载后大小不匹配 (expected={}, got={})", li, in_expected, ws.input.size());
                                    }
                                } else {
                                    print(MES::_err, "[backward_dag] CONV[{}] fwd_in GPU cache下载失败: {}", li, dl_result.error_string());
                                }
                            } else {
                                print(MES::_err, "[backward_dag] CONV[{}] fwd_in saved和GPU cache均无数据 (fwd_input_gpu_cache_[{}] exists={}, buffer={})",
                                      li, li,
                                      (fwd_in_gpu_it != fwd_input_gpu_cache_.end()),
                                      (fwd_in_gpu_it != fwd_input_gpu_cache_.end()) ? (fwd_in_gpu_it->second.buffer != nullptr) : false);
                            }
                        }
                        if (!fwd_out) {
                            auto fwd_out_gpu_it = fwd_output_gpu_cache_.find(li);
                            if (fwd_out_gpu_it != fwd_output_gpu_cache_.end() && fwd_out_gpu_it->second.buffer) {
                                print(MES::_log, "[backward_dag] CONV[{}] fwd_out 从 fwd_output_gpu_cache_[{}] 下载", li, li);
                                std::vector<float> tmp;
                                auto& bwd_disp_ref2 = AI::network::compatible::compatible_gpu_manager::instance().get_backward_dispatcher();
                                auto dl_result2 = bwd_disp_ref2.download_tensor(fwd_out_gpu_it->second, tmp);
                                if (dl_result2.ok()) {
                                    ws.output.assign(tmp.begin(), tmp.end());
                                    if (static_cast<int>(ws.output.size()) == out_expected) {
                                        fwd_out = &ws.output;
                                        print(MES::_log, "[backward_dag] CONV[{}] fwd_out GPU cache下载成功 ({} floats)", li, ws.output.size());
                                    } else {
                                        print(MES::_err, "[backward_dag] CONV[{}] fwd_out GPU cache下载后大小不匹配 (expected={}, got={})", li, out_expected, ws.output.size());
                                    }
                                } else {
                                    print(MES::_err, "[backward_dag] CONV[{}] fwd_out GPU cache下载失败: {}", li, dl_result2.error_string());
                                }
                            } else {
                                print(MES::_err, "[backward_dag] CONV[{}] fwd_out saved和GPU cache均无数据 (fwd_output_gpu_cache_[{}] exists={}, buffer={})",
                                      li, li,
                                      (fwd_out_gpu_it != fwd_output_gpu_cache_.end()),
                                      (fwd_out_gpu_it != fwd_output_gpu_cache_.end()) ? (fwd_out_gpu_it->second.buffer != nullptr) : false);
                            }
                        }

                        // 3. 调用 backward
                        if (fwd_in && fwd_out) {
                            conv->backward(dout, &din, batch_size, *fwd_in, *fwd_out, bwd_threads);
                        } else {
                            print(MES::_err, "[backward_dag] CONV[{}] 缺少 forward 数据 (fwd_in={}, fwd_out={}), 跳过", li, (fwd_in != nullptr), (fwd_out != nullptr));
                            if (din.empty()) din.assign(in_expected, 0.0f);
                            std::fill(conv->dw.begin(), conv->dw.end(), 0.0f);
                            std::fill(conv->db.begin(), conv->db.end(), 0.0f);
                        }
                        print(MES::_log, "[backward_dag] CONV[{}] backward完成, din.size()={}", li, din.size());

                        // 路由梯度到前置层（直接传 grad_input，不写 grad_buffers_[li]）
                        this->route_gradient_to_prereqs(li, batch_size, din);
                        print(MES::_log, "[backward_dag] CONV[{}] 反向传播完成", li);
                    },
                    nullptr, 0);
                break;
            }
            case layer_type::C2F: {
                auto c2f = std::static_pointer_cast<layers::c2f_layer>(layer.layer_ptr);
                // C2F 不改变空间尺寸，梯度缓冲区保存的是层输出的梯度：
                // batch * out_channels * H * W（注意：head 中 C2F 的输入通道数可能与输出不同）
                grad_buffers_[static_cast<size_t>(li)].resize(
                    static_cast<size_t>(batch_size) * c2f->get_out_channels() *
                    c2f->get_output_height() * c2f->get_output_width(), 0.0f);

                dag_scheduler_.set_node_fn(li,
                    [this, c2f, li, batch_size](int) {
                        print(MES::_log, "[backward] C2F[{}] 开始反向传播, in_ch={} out_ch={} H={} W={}",
                              li, c2f->get_in_channels(), c2f->get_out_channels(),
                              c2f->get_output_height(), c2f->get_output_width());
                        aligned_vector<float> dout = this->collect_backward_gradient(li, batch_size);
                        // === DIAG ===
                        {
                            size_t nz = 0; float mx = 0.0f;
                            for (float g : dout) { if (g != 0.0f) nz++; if (std::abs(g) > mx) mx = std::abs(g); }
                            if (debug::show_all_debug()) print(MES::_inf, "[DIAG-C2F-BWD] li={} in={} out={} dout_size={} nonzero={} max_abs={:.6f}",
                                   li, c2f->get_in_channels(), c2f->get_out_channels(), dout.size(), nz, mx);
                        }
                        clip_gradient_inplace(dout);  // 层间梯度裁剪

                        // 检查 CPU backward 状态：GPU forward 成功时成员变量可能为空
                        if (!c2f->has_cpu_backward_state()) {
                            print(MES::_war, "[backward] C2F[{}] CPU backward 状态缺失（GPU forward 成功），跳过", li);
                            aligned_vector<float> empty_grad(static_cast<size_t>(batch_size) * c2f->get_in_channels() *
                                                              c2f->get_output_height() * c2f->get_output_width(), 0.0f);
                            this->route_gradient_to_prereqs(li, batch_size, empty_grad);
                            return;
                        }

                        aligned_vector<float> grad_input;
                        try {
                            c2f->backward(dout, grad_input, batch_size);
                        } catch (const std::exception& e) {
                            print(MES::_err, "[backward] C2F[{}] backward异常: {}", li, e.what());
                            throw;
                        }
                        // === DIAG ===
                        {
                            size_t nz = 0; float mx = 0.0f;
                            for (float g : grad_input) { if (g != 0.0f) nz++; if (std::abs(g) > mx) mx = std::abs(g); }
                            if (debug::show_all_debug()) print(MES::_inf, "[DIAG-C2F-BWD-OUT] li={} grad_input.size()={} nonzero={} max_abs={:.6f}",
                                   li, grad_input.size(), nz, mx);
                        }
                        clip_gradient_inplace(grad_input);  // 输出梯度也裁剪

                        this->route_gradient_to_prereqs(li, batch_size, grad_input);
                    },
                    nullptr, 0);
                break;
            }
            case layer_type::SPPF: {
                auto sppf = std::static_pointer_cast<layers::sppf_layer>(layer.layer_ptr);
                // SPPF 不改变空间尺寸，梯度缓冲区 = batch * in_channels * H * W
                grad_buffers_[static_cast<size_t>(li)].resize(
                    static_cast<size_t>(batch_size) * sppf->get_in_channels() *
                    sppf->get_output_height() * sppf->get_output_width(), 0.0f);

                dag_scheduler_.set_node_fn(li,
                    [this, sppf, li, batch_size](int) {
                        print(MES::_log, "[backward] SPPF[{}] 开始反向传播", li);
                        aligned_vector<float> dout = this->collect_backward_gradient(li, batch_size);
                        clip_gradient_inplace(dout);  // 层间梯度裁剪
                        print(MES::_log, "[backward] SPPF[{}] dout.size()={}", li, dout.size());

                        aligned_vector<float> grad_input;
                        // 统一数据链路：从 saved_layer_outputs_ 零拷贝读取 forward 输入（指针引用，无内存分配）
                        const aligned_vector<float>* sppf_fwd_in = nullptr;
                        int sppf_in_expected = batch_size * sppf->get_in_channels() * sppf->get_output_height() * sppf->get_output_width();
                        if (li >= 0 && li < static_cast<int>(saved_layer_outputs_.size())
                            && static_cast<int>(saved_layer_outputs_[li].size()) == sppf_in_expected) {
                            sppf_fwd_in = &saved_layer_outputs_[li];
                        }
                        // saved 缺失时从 GPU cache 下载到 workspace
                        auto& ws = this->workspace_[li];
                        if (!sppf_fwd_in) {
                            auto fwd_in_gpu_it = fwd_input_gpu_cache_.find(li);
                            if (fwd_in_gpu_it != fwd_input_gpu_cache_.end() && fwd_in_gpu_it->second.buffer) {
                                std::vector<float> tmp;
                                auto& bwd_disp_ref = AI::network::compatible::compatible_gpu_manager::instance().get_backward_dispatcher();
                                bwd_disp_ref.download_tensor(fwd_in_gpu_it->second, tmp);
                                ws.input.assign(tmp.begin(), tmp.end());
                                if (static_cast<int>(ws.input.size()) == sppf_in_expected) {
                                    sppf_fwd_in = &ws.input;
                                }
                            }
                        }

                        if (sppf_fwd_in) {
                            sppf->backward(dout, grad_input, batch_size, *sppf_fwd_in);
                        } else {
                            print(MES::_war, "[backward] SPPF[{}] forward 输入缺失，跳过", li);
                            grad_input.assign(static_cast<size_t>(batch_size) * sppf->get_in_channels() *
                                               sppf->get_output_height() * sppf->get_output_width(), 0.0f);
                        }
                        clip_gradient_inplace(grad_input);  // 输出梯度也裁剪
                        print(MES::_log, "[backward] SPPF[{}] backward完成, grad_input.size()={}", li, grad_input.size());

                        this->route_gradient_to_prereqs(li, batch_size, grad_input);
                    },
                    nullptr, 0);
                break;
            }
            case layer_type::UPSAMPLE: {
                auto upsample = std::static_pointer_cast<layers::upsample_layer>(layer.layer_ptr);
                // UPSAMPLE: 输入梯度大小 = batch * channels * input_h * input_w
                // 无法直接获取 input_h/w，预分配为 0，在 backward 后赋值
                grad_buffers_[static_cast<size_t>(li)].clear();

                dag_scheduler_.set_node_fn(li,
                    [this, upsample, li, batch_size](int) {
                        print(MES::_log, "[backward] UPSAMPLE[{}] 开始反向传播", li);
                        aligned_vector<float> dout = this->collect_backward_gradient(li, batch_size);
                        clip_gradient_inplace(dout);  // 层间梯度裁剪
                        print(MES::_log, "[backward] UPSAMPLE[{}] dout.size()={}", li, dout.size());

                        aligned_vector<float> grad_input;
                        upsample->backward(dout, grad_input, batch_size);
                        print(MES::_log, "[backward] UPSAMPLE[{}] backward完成, grad_input.size()={}", li, grad_input.size());

                        this->route_gradient_to_prereqs(li, batch_size, grad_input);
                    },
                    nullptr, 0);
                break;
            }
        }
    }

    // 6. DAG 并行执行反向传播
    // 预填充最后一层的梯度缓冲（最后一层无消费者，直接接收 initial_grad）
    int last_li = static_cast<int>(layers_.size()) - 1;
    print(MES::_log, "[backward_dag] 设置最后一层梯度缓冲, last_li={}, grad_buffers_[{}].size()={}", last_li, last_li, grad_buffers_[static_cast<size_t>(last_li)].size());
    grad_buffers_[static_cast<size_t>(last_li)] = aligned_grad;
    print(MES::_log, "[backward_dag] 梯度缓冲设置完成, now size={}", grad_buffers_[static_cast<size_t>(last_li)].size());

    print(MES::_log, "[backward_dag] DAG 执行中...");
    print(MES::_log, "[backward_dag] 准备调用dag_scheduler_.execute()");
    dag_scheduler_.execute();
    print(MES::_log, "[backward_dag] dag_scheduler_.execute()完成");
    print(MES::_log, "[backward_dag] 准备调用dag_scheduler_.wait()");
    dag_scheduler_.wait();
    print(MES::_log, "[backward_dag] 完成");

    // backward 完成后释放 workspace 内存（rehash 释放桶内存）
    workspace_.clear();
    workspace_.rehash(0);
    forward_token_.reset();
    // 释放梯度缓冲区（避免跨 Epoch 内存累积）
    grad_buffers_.clear();
    grad_buffers_.shrink_to_fit();
    // 释放 last_batch_output_（forward 保存的完整 batch 输出）
    last_batch_output_.clear();
    last_batch_output_.shrink_to_fit();
    // 释放 saved_layer_outputs_（backward 重建 workspace 后不再需要）
    saved_layer_outputs_.clear();
    saved_layer_outputs_.shrink_to_fit();
}

// ============================================================================
// GPU 常驻前向传播（与 backward_sequential 对称）
// CONV 层走 GPU forward dispatcher，其他层走 CPU forward
// 保存 saved_layer_outputs_ 供 backward_sequential 使用
// ============================================================================

inline std::vector<std::vector<float>>
yolov8_network::forward_gpu_sequential(
    const std::vector<std::vector<float>>& inputs, int batch_size) {
    
    if (inputs.empty() || layers_.empty()) return {};
    
    print(MES::_log, "[fwd_gpu_seq] GPU常驻前向, batch_size={}, layers={}", batch_size, layers_.size());
    
    auto& gpu_mgr = AI::network::compatible::compatible_gpu_manager::instance();
    auto& fwd_disp = gpu_mgr.get_forward_dispatcher();
    auto& bwd_disp = gpu_mgr.get_backward_dispatcher();
    
    // 上传 batch 输入到 GPU
    const size_t single_size = inputs[0].size();
    aligned_vector<float> batch_input;
    batch_input.reserve(static_cast<size_t>(batch_size) * single_size);
    for (int i = 0; i < batch_size; ++i) {
        if (inputs[i].size() == single_size)
            batch_input.insert(batch_input.end(), inputs[i].begin(), inputs[i].end());
        else
            batch_input.insert(batch_input.end(), single_size, 0.0f);
    }
    
    auto gpu_data = fwd_disp.upload_tensor(
        std::vector<float>(batch_input.begin(), batch_input.end()));
    if (!gpu_data.ok()) {
        print(MES::_war, "[fwd_gpu_seq] 上传输入到GPU失败, 回退CPU");
        return forward_batch(inputs, batch_size, 1);
    }
    
    // ========== Task 10 命令批处理 ==========
    // 全部层 dispatch 录制成一批，批尾统一同步（glFinish 从每算子降到每批）。
    // 批内算子间依赖由 uav_barrier 解决；批内 CPU 读回点通过两条路径保证正确：
    //   - running stats：update_running_stats_batched 注册延迟任务，批尾统一处理
    //     （下载 batch stats → CPU 指数滑动 → 原地回传 GPU 缓存）
    //   - SPPF 状态保存 / DETECT 输出组装：download_tensor 内部检测批次模式 →
    //     先提交执行已录制命令（临时同步）再读回，随后继续录制（batch 被自然拆分为
    //     可执行片段，正确性优先）
    fwd_disp.begin_batch();
    
    saved_layer_outputs_.clear();
    saved_layer_outputs_.resize(layers_.size() + 1);  // 预分配，[0]=输入, [li+1]=layer li输出
    saved_layer_outputs_[0] = std::move(batch_input);
    
    // 逐层前向
    for (int li = 0; li < static_cast<int>(layers_.size()); ++li) {
        auto& layer = layers_[static_cast<size_t>(li)];
        print(MES::_log, "[DIAG-fwd] === layer {}/{} type={} ===", li, layers_.size(), static_cast<int>(layer.type));

        switch (layer.type) {
            case layer_type::CONV: {
                auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(layer.layer_ptr);
                print(MES::_log, "[DIAG-fwd] CONV[{}] in={}x{}x{}x{} out={}x{}x{}x{}",
                      li, batch_size, conv->in_channels, conv->input_height, conv->input_width,
                      batch_size, conv->out_channels, conv->output_height, conv->output_width);

                // 检查/创建 weights GPU 缓存
                auto w_it = weights_gpu_cache_.find(li);
                if (w_it == weights_gpu_cache_.end()) {
                    auto wb = bwd_disp.create_and_upload_cached(
                        std::vector<float>(conv->weights.begin(), conv->weights.end()));
                    if (wb.ok()) w_it = weights_gpu_cache_.emplace(li, std::move(wb.value())).first;
                }
                auto b_it = weights_gpu_cache_.find(li + 10000); // bias 用 li+10000 作 key
                if (b_it == weights_gpu_cache_.end()) {
                    std::vector<float> bias_data(conv->bias.begin(), conv->bias.end());
                    // BN 模式下 conv bias 为"幽灵参数"（CPU 侧跳过，conv_layer.cpp:246-248）：
                    // GPU 融合 shader sum = b[oc] + GEMM 会误加 bias → 上传 0 对齐 CPU 语义
                    if (conv->use_bn && conv->bn) std::fill(bias_data.begin(), bias_data.end(), 0.0f);
                    auto bb = bwd_disp.create_and_upload_cached(bias_data);
                    if (bb.ok()) b_it = weights_gpu_cache_.emplace(li + 10000, std::move(bb.value())).first;
                }

                // BN 参数 GPU 缓存（key: li+20000=gamma, +30000=beta, +40000=mean, +50000=var）
                auto g_it = weights_gpu_cache_.end();
                auto bt_it = weights_gpu_cache_.end();
                auto rm_it = weights_gpu_cache_.end();
                auto rv_it = weights_gpu_cache_.end();
                if (conv->use_bn && conv->bn) {
                    g_it = weights_gpu_cache_.find(li + 20000);
                    if (g_it == weights_gpu_cache_.end()) {
                        auto gb = bwd_disp.create_and_upload_cached(
                            std::vector<float>(conv->bn->gamma.begin(), conv->bn->gamma.end()));
                        if (gb.ok()) g_it = weights_gpu_cache_.emplace(li + 20000, std::move(gb.value())).first;
                    }
                    bt_it = weights_gpu_cache_.find(li + 30000);
                    if (bt_it == weights_gpu_cache_.end()) {
                        auto btb = bwd_disp.create_and_upload_cached(
                            std::vector<float>(conv->bn->beta.begin(), conv->bn->beta.end()));
                        if (btb.ok()) bt_it = weights_gpu_cache_.emplace(li + 30000, std::move(btb.value())).first;
                    }
                    rm_it = weights_gpu_cache_.find(li + 40000);
                    if (rm_it == weights_gpu_cache_.end()) {
                        auto rmb = bwd_disp.create_and_upload_cached(
                            std::vector<float>(conv->bn->running_mean.begin(), conv->bn->running_mean.end()));
                        if (rmb.ok()) rm_it = weights_gpu_cache_.emplace(li + 40000, std::move(rmb.value())).first;
                    }
                    rv_it = weights_gpu_cache_.find(li + 50000);
                    if (rv_it == weights_gpu_cache_.end()) {
                        auto rvb = bwd_disp.create_and_upload_cached(
                            std::vector<float>(conv->bn->running_var.begin(), conv->bn->running_var.end()));
                        if (rvb.ok()) rv_it = weights_gpu_cache_.emplace(li + 50000, std::move(rvb.value())).first;
                    }
                }

                // GPU层自行管理输入：gpu_data无效时，自行从前层上传
                if (!gpu_data.ok()) {
                    print(MES::_log, "[fwd_gpu_seq] CONV[{}] gpu_data无效, 尝试自行获取前层数据", li);
                    // 1. 从 saved_layer_outputs_ 读取（前层CPU输出）
                    if (li < static_cast<int>(saved_layer_outputs_.size())
                        && !saved_layer_outputs_[static_cast<size_t>(li)].empty()) {
                        gpu_data = fwd_disp.upload_tensor(
                            std::vector<float>(saved_layer_outputs_[static_cast<size_t>(li)].begin(),
                                               saved_layer_outputs_[static_cast<size_t>(li)].end()));
                        print(MES::_log, "[fwd_gpu_seq] CONV[{}] 自行upload saved数据 ({} floats)", li,
                              saved_layer_outputs_[static_cast<size_t>(li)].size());
                    }
                    // 2. saved为空（前层GPU但未更新gpu_data）：从fwd_output_gpu_cache_获取
                    if (!gpu_data.ok() && li > 0) {
                        auto prev_it = fwd_output_gpu_cache_.find(li - 1);
                        if (prev_it != fwd_output_gpu_cache_.end()) {
                            // 直接复用前层GPU buffer（不需要download再upload）
                            gpu_data = mylib::result<AI::network::gpu::gpu_tensor, AI::network::network_error>::success(
                                prev_it->second);
                            print(MES::_log, "[fwd_gpu_seq] CONV[{}] 自行复用layer[{}] GPU buffer", li, li - 1);
                        }
                    }
                    if (!gpu_data.ok()) {
                        print(MES::_war, "[fwd_gpu_seq] CONV[{}] 无法获取GPU输入, 跳过GPU路径", li);
                    }
                }

                if (w_it != weights_gpu_cache_.end() && b_it != weights_gpu_cache_.end() && gpu_data.ok()) {
                    mylib::result<AI::network::gpu::gpu_tensor, AI::network::network_error> r;
                    // 使用融合 shader：GEMM + BN + Activation
                    if (conv->use_bn && conv->bn &&
                        g_it != weights_gpu_cache_.end() && bt_it != weights_gpu_cache_.end() &&
                        rm_it != weights_gpu_cache_.end() && rv_it != weights_gpu_cache_.end()) {
                        // 优化：使用dual output shader，同时输出final result和pre-BN GEMM结果
                        // BN 训练语义：融合 shader 归一化统计量改绑 batch stats（dispatcher 内部
                        // 先对 pre-BN GEMM 输出算 batch stats 再重归一化），与 CPU norm_layer 一致；
                        // mean/var/std_dev/normalized/bn_output 写入 bn 状态 buffer 供 backward 使用

                        // 确保 BN 状态 GPU buffer 已分配（batch stats 产物，共享助手）
                        AI::network::bn::ensure_bn_state_buffers(
                            *conv->bn, batch_size, conv->out_channels,
                            conv->output_height * conv->output_width, fwd_disp);

                        auto dual_result = fwd_disp.dispatch_conv2d_forward_fused_dual_output(
                            gpu_data.value(), w_it->second, b_it->second,
                            g_it->second, bt_it->second, rm_it->second, rv_it->second,
                            batch_size, conv->in_channels, conv->out_channels,
                            conv->input_height, conv->input_width,
                            conv->kernel_size, conv->stride, conv->padding,
                            conv->output_height, conv->output_width,
                            true, static_cast<int>(conv->act_type), conv->bn->epsilon,
                            &conv->bn->mean_gpu, &conv->bn->var_gpu, &conv->bn->std_dev_gpu,
                            &conv->bn->normalized_gpu, &conv->bn->bn_output_gpu);
                        if (dual_result.ok()) {
                            auto& [final_result, gemm_pre_bn] = dual_result.value();
                            r = mylib::result<AI::network::gpu::gpu_tensor, AI::network::network_error>::success(
                                std::move(final_result));

                            // 保存 pre-BN GEMM 输出（BN 输入）供 backward 使用
                            conv->gemm_pre_bn_gpu = gemm_pre_bn;

                            // running stats 批尾统一更新（Task 10：读回点移到批尾，
                            // 批次录制期间注册延迟任务，end_batch_submit 后统一执行；
                            // 时序与 CPU 每 batch forward 后更新一致 norm_layer.cpp:74-77，
                            //  回传失败会打印告警而非静默丢弃）
                            AI::network::bn::update_running_stats_batched(
                                *conv->bn, rm_it->second, rv_it->second, fwd_disp);
                        }
                    } else {
                        // 无 BN：使用基础 shader + 单独 activation
                        auto base_r = fwd_disp.dispatch_conv2d_forward_gpu(
                            gpu_data.value(), w_it->second, b_it->second,
                            batch_size, conv->in_channels, conv->out_channels,
                            conv->input_height, conv->input_width,
                            conv->kernel_size, conv->stride, conv->padding,
                            conv->output_height, conv->output_width);
                        if (base_r.ok()) {
                            fwd_disp.dispatch_activation_gpu(base_r.value(), static_cast<int>(conv->act_type));
                            r = std::move(base_r);
                        }
                    }
                    // 注意：GL_OOM（显存耗尽）时 acquire 返回空 buffer（element_count 保留、buffer=nullptr），
                    // 必须校验 buffer 有效性，否则空 buffer 会被当成功写入 cache，后续绑定出垃圾/NaN
                    if (r.ok() && r.value().element_count > 0 && r.value().buffer) {
                        // GPU成功：保存input和output到GPU cache，push空数组保持索引对齐
                        fwd_input_gpu_cache_[li] = gpu_data.value();  // forward输入（上一层的输出）
                        fwd_output_gpu_cache_[li] = r.value();         // forward输出
                        // D4 瘦身：GPU 常驻缓存保存后清空 CPU 全 0 镜像（download 会重填，backward 消费安全）
                        fwd_input_gpu_cache_[li].host_data.clear();
                        fwd_output_gpu_cache_[li].host_data.clear();
                        gpu_data = mylib::result<AI::network::gpu::gpu_tensor, AI::network::network_error>::success(r.value());
                        // 预分配模式：GPU成功时不写入 saved_layer_outputs_[li+1]（保持空）
                        print(MES::_log, "[DIAG-fwd] CONV[{}] GPU成功(fused), input+output保存到GPU cache", li);
                        break;
                    }
                    if (!r.ok()) {
                        print(MES::_war, "[fwd_gpu_seq] CONV[{}] forward dispatch失败: {}", li, r.error_string());
                    } else {
                        print(MES::_war, "[fwd_gpu_seq] CONV[{}] forward dispatch返回空结果(element_count=0)", li);
                    }
                }
                print(MES::_war, "[fwd_gpu_seq] CONV[{}] GPU前向失败, 回退CPU", li);
                // GPU 失败：回退 CPU（级联：saved → GPU cache download → 报错）
                {
                    aligned_vector<float> din;

                    // 1. 尝试从 saved_layer_outputs_ 读取
                    if (li < static_cast<int>(saved_layer_outputs_.size())
                        && !saved_layer_outputs_[static_cast<size_t>(li)].empty()) {
                        din = saved_layer_outputs_[static_cast<size_t>(li)];
                        print(MES::_log, "[fwd_gpu_seq] CONV[{}] CPU输入从 saved_layer_outputs_ 获取 ({} floats)", li, din.size());
                    }
                    // 2. saved 为空：从前一层 GPU cache 下载
                    if (din.empty() && li > 0) {
                        auto prev_it = fwd_output_gpu_cache_.find(li - 1);
                        if (prev_it != fwd_output_gpu_cache_.end()) {
                            std::vector<float> tmp;
                            fwd_disp.download_tensor(prev_it->second, tmp);
                            din.assign(tmp.begin(), tmp.end());
                            print(MES::_log, "[fwd_gpu_seq] CONV[{}] CPU输入从 layer[{}] GPU cache 下载 ({} floats)", li, li - 1, din.size());
                        }
                    }
                    // 3. 还是空：报错
                    if (din.empty()) {
                        print(MES::_err, "[fwd_gpu_seq] CONV[{}] 无法获取CPU输入(saved+GPU cache均为空), 跳过", li);
                        // 预分配模式：跳过时不写入 saved_layer_outputs_[li+1]（保持空）
                        break;
                    }

                    conv->forward(din, batch_size, 1);
                    saved_layer_outputs_[li + 1].assign(conv->output.begin(), conv->output.end());
                    // 不上传！后层自行决定（设备一致性原则）
                    // gpu_data 保持无效，后层GPU算子会自行从 saved_layer_outputs_ 获取并upload
                    gpu_data = mylib::result<AI::network::gpu::gpu_tensor, AI::network::network_error>::failure(
                        AI::network::network_error::gpu_error, "CONV CPU fallback, 后层自行管理");
                    print(MES::_log, "[fwd_gpu_seq] CONV[{}] CPU fallback完成, 不上传, 后层自行管理", li);
                }
                break;
            }
            default: {
                // 非 CONV 层：按需输入获取（最少传输原则）
                // gpu_data 有效 → 仅 CPU fallback 时下载（GPU 成功路径零下载）
                // gpu_data 无效 → 从 saved_layer_outputs_ 读取（前层是CPU）
                print(MES::_log, "[DIAG-fwd] 非CONV层[{}] type={}", li, static_cast<int>(layer.type));
                aligned_vector<float> cpu_input;
                // 惰性获取：只有真正需要 CPU 数据的分支（SPPF/C2F/UPSAMPLE CPU fallback）才触发
                auto get_cpu_input = [&]() -> const aligned_vector<float>& {
                    if (cpu_input.empty()) {
                        if (gpu_data.ok()) {
                            std::vector<float> tmp;
                            fwd_disp.download_tensor(gpu_data.value(), tmp);
                            cpu_input.assign(tmp.begin(), tmp.end());
                            print(MES::_log, "[DIAG-fwd] 从GPU下载 cpu_input.size()={}", cpu_input.size());
                        } else {
                            // 前层是CPU：从 saved_layer_outputs_ 读取
                            if (li < static_cast<int>(saved_layer_outputs_.size())
                                && !saved_layer_outputs_[static_cast<size_t>(li)].empty()) {
                                cpu_input = saved_layer_outputs_[static_cast<size_t>(li)];
                            }
                            print(MES::_log, "[DIAG-fwd] 从saved取 cpu_input.size()={}", cpu_input.size());
                        }
                    }
                    return cpu_input;
                };
                
                aligned_vector<float> layer_output;
                bool gpu_data_ready = false;  // GPU成功直接保存gpu_data，跳过saved_layer_outputs_+re-upload

                // 【统一 forward 输入自获取】设备一致性 + 最少传输：
                // gpu_data 无效（前层为 CPU fallback 或 GPU 输出未传递）时，自行复用前层 GPU buffer。
                // 前层是 GPU 成功层 → 数据在 fwd_output_gpu_cache_[li-1]，直接复用（零上传零下载）；
                // 前层确为 CPU 层（无 GPU buffer）→ 保持无效，交由下方 get_cpu_input 从 saved 读取。
                // 与 CONV/SPPF 分支的同款逻辑对齐，消除 UPSAMPLE/C2F 对"前层 GPU 却回退 CPU"的浪费。
                if (!gpu_data.ok() && li > 0) {
                    auto prev_it = fwd_output_gpu_cache_.find(li - 1);
                    if (prev_it != fwd_output_gpu_cache_.end()) {
                        gpu_data = mylib::result<AI::network::gpu::gpu_tensor, AI::network::network_error>::success(prev_it->second);
                        print(MES::_log, "[fwd_gpu_seq] 非CONV层[{}] 自行复用 layer[{}] GPU buffer", li, li - 1);
                    }
                }

                switch (layer.type) {
                    case layer_type::C2F: {
                        auto c2f = std::static_pointer_cast<layers::c2f_layer>(layer.layer_ptr);
                        
                        // 检查/创建 C2F GPU 权重缓存
                        auto c2f_it = c2f_gpu_weights_.find(li);
                        if (c2f_it == c2f_gpu_weights_.end()) {
                            // 上传 C2F 内部所有 conv 的权重到 GPU
                            c2f_gpu_weight_set weight_set;
                            
                            // CV1 权重
                            auto upload_conv_weights = [&](AI::network::layers::conv2d_layer* conv) {
                                weight_set.weights.push_back(bwd_disp.create_and_upload_cached(
                                    std::vector<float>(conv->weights.begin(), conv->weights.end())).value());
                                std::vector<float> bias_data(conv->bias.begin(), conv->bias.end());
                                // BN 模式下 conv bias 为"幽灵参数"（CPU 跳过）：GPU 上传 0 对齐
                                if (conv->use_bn && conv->bn) std::fill(bias_data.begin(), bias_data.end(), 0.0f);
                                weight_set.biases.push_back(bwd_disp.create_and_upload_cached(bias_data).value());
                                if (conv->use_bn && conv->bn) {
                                    weight_set.gammas.push_back(bwd_disp.create_and_upload_cached(
                                        std::vector<float>(conv->bn->gamma.begin(), conv->bn->gamma.end())).value());
                                    weight_set.betas.push_back(bwd_disp.create_and_upload_cached(
                                        std::vector<float>(conv->bn->beta.begin(), conv->bn->beta.end())).value());
                                    weight_set.means.push_back(bwd_disp.create_and_upload_cached(
                                        std::vector<float>(conv->bn->running_mean.begin(), conv->bn->running_mean.end())).value());
                                    weight_set.vars.push_back(bwd_disp.create_and_upload_cached(
                                        std::vector<float>(conv->bn->running_var.begin(), conv->bn->running_var.end())).value());
                                }
                            };
                            
                            // 上传 cv1
                            upload_conv_weights(c2f->get_cv1());
                            
                            // 上传每个 bottleneck block 的 cv1 和 cv2
                            for (int bi = 0; bi < c2f->get_n_blocks(); ++bi) {
                                auto* block = c2f->get_block(bi);
                                upload_conv_weights(block->get_cv1());
                                upload_conv_weights(block->get_cv2());
                            }
                            
                            // 上传 cv2
                            upload_conv_weights(c2f->get_cv2());
                            
                            c2f_it = c2f_gpu_weights_.emplace(li, std::move(weight_set)).first;
                        }
                        
                        // 【全GPU链条】直接用gpu_data（不经过download→upload）
                        if (gpu_data.ok()) {
                            auto& ws_set = c2f_it->second;
                            auto result = c2f->forward_gpu_resident(
                                gpu_data.value(), batch_size, fwd_disp,
                                ws_set.weights, ws_set.biases,
                                ws_set.gammas, ws_set.betas,
                                ws_set.means, ws_set.vars, 1e-5f);
                            if (result.ok()) {
                                // 【全GPU链条】直接保存GPU buffer，不download到CPU
                                fwd_input_gpu_cache_[li] = gpu_data.value();  // forward输入
                                fwd_output_gpu_cache_[li] = result.value();    // forward输出
                                // D4 瘦身：保存后清空 CPU 全 0 镜像（download 会重填，backward 消费安全）
                                fwd_input_gpu_cache_[li].host_data.clear();
                                fwd_output_gpu_cache_[li].host_data.clear();
                                gpu_data = mylib::result<AI::network::gpu::gpu_tensor, AI::network::network_error>::success(result.value());
                                // 预分配模式：GPU成功时不写入 saved_layer_outputs_[li+1]（保持空）
                                gpu_data_ready = true;
                                print(MES::_log, "[DIAG-fwd] C2F[{}] GPU常驻加速成功(无download)", li);
                                break;
                            }
                            print(MES::_war, "[fwd_gpu_seq] C2F[{}] forward_gpu_resident失败: {} (内部conv GPU链失败)", li, result.error_string());
                        } else {
                            // gpu_data 无效：前层未产生 GPU 数据（前层 CPU fallback 或 GPU 输出未保存）
                            print(MES::_war, "[fwd_gpu_seq] C2F[{}] 无GPU输入, gpu_data无效: {} (前层未产生GPU数据)", li, gpu_data.error_string());
                        }
                        // GPU 加速失败，回退 CPU
                        c2f->forward(get_cpu_input(), layer_output, batch_size);
                        break;
                    }
                    case layer_type::SPPF: {
                        auto sppf = std::static_pointer_cast<layers::sppf_layer>(layer.layer_ptr);
                        // SPPF: CV1(1x1 conv) → MaxPool×3 → Concat4 → CV2(1x1 conv)
                        // 全GPU化：CV1/CV2 走融合 conv（GEMM+BN+LeakyReLU），中间 MaxPool/Concat 保持 GPU dispatch
                        int hidden_ch = sppf->get_in_channels() / 2;
                        int h = sppf->get_output_height();
                        int w = sppf->get_output_width();

                        // 确保 SPPF cv1/cv2 GPU 权重缓存（index 0=cv1, 1=cv2）
                        auto sppf_it = sppf_gpu_weights_.find(li);
                        if (sppf_it == sppf_gpu_weights_.end()) {
                            c2f_gpu_weight_set ws;
                            auto upload_conv = [&](AI::network::layers::conv2d_layer* conv) {
                                ws.weights.push_back(bwd_disp.create_and_upload_cached(
                                    std::vector<float>(conv->weights.begin(), conv->weights.end())).value());
                                std::vector<float> bias_data(conv->bias.begin(), conv->bias.end());
                                // BN 模式下 conv bias 为"幽灵参数"（CPU 跳过）：GPU 上传 0 对齐
                                if (conv->use_bn && conv->bn) std::fill(bias_data.begin(), bias_data.end(), 0.0f);
                                ws.biases.push_back(bwd_disp.create_and_upload_cached(bias_data).value());
                                if (conv->use_bn && conv->bn) {
                                    ws.gammas.push_back(bwd_disp.create_and_upload_cached(
                                        std::vector<float>(conv->bn->gamma.begin(), conv->bn->gamma.end())).value());
                                    ws.betas.push_back(bwd_disp.create_and_upload_cached(
                                        std::vector<float>(conv->bn->beta.begin(), conv->bn->beta.end())).value());
                                    ws.means.push_back(bwd_disp.create_and_upload_cached(
                                        std::vector<float>(conv->bn->running_mean.begin(), conv->bn->running_mean.end())).value());
                                    ws.vars.push_back(bwd_disp.create_and_upload_cached(
                                        std::vector<float>(conv->bn->running_var.begin(), conv->bn->running_var.end())).value());
                                }
                            };
                            upload_conv(sppf->get_cv1());
                            upload_conv(sppf->get_cv2());
                            sppf_it = sppf_gpu_weights_.emplace(li, std::move(ws)).first;
                        }

                        // GPU 输入自管理：gpu_data 无效时自行获取前层数据
                        if (!gpu_data.ok() && li > 0) {
                            auto prev_it = fwd_output_gpu_cache_.find(li - 1);
                            if (prev_it != fwd_output_gpu_cache_.end()) {
                                gpu_data = mylib::result<AI::network::gpu::gpu_tensor, AI::network::network_error>::success(prev_it->second);
                                print(MES::_log, "[fwd_gpu_seq] SPPF[{}] 自行复用layer[{}] GPU buffer", li, li - 1);
                            }
                        }

                        bool sppf_gpu_ok = false;
                        if (gpu_data.ok()) {
                            auto& ws = sppf_it->second;
                            // CV1: GPU 融合 conv（BN + LeakyReLU，forward_gpu_resident 内部处理 batch stats + running 更新）
                            auto cv1_out = sppf->get_cv1()->forward_gpu_resident(
                                gpu_data.value(), batch_size, fwd_disp,
                                ws.weights[0], ws.biases[0], true,
                                ws.gammas[0], ws.betas[0], ws.means[0], ws.vars[0], 1e-5f);
                            if (cv1_out.ok()) {
                                auto pool1 = fwd_disp.dispatch_maxpool_forward_gpu(
                                    cv1_out.value(), hidden_ch, h, w, sppf->get_kernel_size(), 1, h, w, batch_size, sppf->get_kernel_size() / 2);
                                if (pool1.ok()) {
                                    auto pool2 = fwd_disp.dispatch_maxpool_forward_gpu(
                                        pool1.value(), hidden_ch, h, w, sppf->get_kernel_size(), 1, h, w, batch_size, sppf->get_kernel_size() / 2);
                                    if (pool2.ok()) {
                                        auto pool3 = fwd_disp.dispatch_maxpool_forward_gpu(
                                            pool2.value(), hidden_ch, h, w, sppf->get_kernel_size(), 1, h, w, batch_size, sppf->get_kernel_size() / 2);
                                        if (pool3.ok()) {
                                            auto cat1 = fwd_disp.dispatch_concat2_forward_gpu(
                                                cv1_out.value(), hidden_ch, pool1.value(), hidden_ch, h, w, batch_size);
                                            if (cat1.ok()) {
                                                auto cat2 = fwd_disp.dispatch_concat2_forward_gpu(
                                                    cat1.value(), hidden_ch * 2, pool2.value(), hidden_ch, h, w, batch_size);
                                                if (cat2.ok()) {
                                                    auto cat3 = fwd_disp.dispatch_concat2_forward_gpu(
                                                        cat2.value(), hidden_ch * 3, pool3.value(), hidden_ch, h, w, batch_size);
                                                    if (cat3.ok()) {
                                                        // CV2: GPU 融合 conv（输入为 4 路 concat）
                                                        auto cv2_out = sppf->get_cv2()->forward_gpu_resident(
                                                            cat3.value(), batch_size, fwd_disp,
                                                            ws.weights[1], ws.biases[1], true,
                                                            ws.gammas[1], ws.betas[1], ws.means[1], ws.vars[1], 1e-5f);
                                                        if (cv2_out.ok()) {
                                                            // 保存 SPPF 输入供 backward 复用（须在 gpu_data 被 cv2 输出覆盖前下载）
                                                            sppf->input = get_cpu_input();
                                                            // 输出保持 GPU 常驻，不再 download 回 CPU 再 upload
                                                            fwd_input_gpu_cache_[li] = gpu_data.value();
                                                            fwd_output_gpu_cache_[li] = cv2_out.value();
                                                            // D4 瘦身：保存后清空 CPU 全 0 镜像（download 会重填，backward 消费安全）
                                                            fwd_input_gpu_cache_[li].host_data.clear();
                                                            fwd_output_gpu_cache_[li].host_data.clear();
                                                            gpu_data = mylib::result<AI::network::gpu::gpu_tensor, AI::network::network_error>::success(cv2_out.value());
                                                            // 预分配模式：GPU成功时不写入 saved_layer_outputs_[li+1]（保持空）
                                                            gpu_data_ready = true;
                                                            // 保存 forward 中间状态供 backward 复用（backward 不再重跑 forward_cpu）：
                                                            // GPU 常驻版本：保存 GPU tensor 引用，不下载到 CPU
                                                            // 遵循"设备一致性 + 最少传输"原则：backward 直接消费 GPU buffer
                                                            sppf->save_gpu_forward_state_gpu(
                                                                cv1_out.value(), pool1.value(), pool2.value(), pool3.value(),
                                                                cat3.value(), cv2_out.value());
                                                            // 同步 cv1/cv2 的 BN 归一化状态到 CPU（conv backward 的 batch stats 数据源）
                                                            // 覆盖 normalized/std_dev + spatial_size/input 尺寸（bn->backward 的 count 与 din 尺寸）
                                                            auto sync_bn_cpu = [&](AI::network::layers::conv2d_layer* conv) {
                                                                if (!conv->bn) return;
                                                                std::vector<float> norm, sd;
                                                                fwd_disp.download_tensor(conv->bn->normalized_gpu, norm);
                                                                fwd_disp.download_tensor(conv->bn->std_dev_gpu, sd);
                                                                conv->bn->normalized.assign(norm.begin(), norm.end());
                                                                conv->bn->std_dev.assign(sd.begin(), sd.end());
                                                                conv->bn->spatial_size = conv->output_height * conv->output_width;
                                                                // bn->backward 仅用 input 尺寸做 din->resize，填 0 占位即可
                                                                conv->bn->input.assign(
                                                                    static_cast<size_t>(batch_size) * conv->out_channels * conv->output_height * conv->output_width, 0.0f);
                                                            };
                                                            sync_bn_cpu(sppf->get_cv1());
                                                            sync_bn_cpu(sppf->get_cv2());
                                                            sppf_gpu_ok = true;
                                                            print(MES::_log, "[DIAG-fwd] SPPF[{}] 全GPU化成功(CV1/CV2 fused, 输出常驻GPU)", li);
                                                        } else {
                                                            print(MES::_war, "[fwd_gpu_seq] SPPF[{}] CV2 fused失败: {}", li, cv2_out.error_string());
                                                        }
                                                    } else {
                                                        print(MES::_war, "[fwd_gpu_seq] SPPF[{}] concat3 dispatch失败: {}", li, cat3.error_string());
                                                    }
                                                } else {
                                                    print(MES::_war, "[fwd_gpu_seq] SPPF[{}] concat2 dispatch失败: {}", li, cat2.error_string());
                                                }
                                            } else {
                                                print(MES::_war, "[fwd_gpu_seq] SPPF[{}] concat1 dispatch失败: {}", li, cat1.error_string());
                                            }
                                        } else {
                                            print(MES::_war, "[fwd_gpu_seq] SPPF[{}] MaxPool3 dispatch失败: {}", li, pool3.error_string());
                                        }
                                    } else {
                                        print(MES::_war, "[fwd_gpu_seq] SPPF[{}] MaxPool2 dispatch失败: {}", li, pool2.error_string());
                                    }
                                } else {
                                    print(MES::_war, "[fwd_gpu_seq] SPPF[{}] MaxPool1 dispatch失败: {}", li, pool1.error_string());
                                }
                            } else {
                                print(MES::_war, "[fwd_gpu_seq] SPPF[{}] CV1 fused失败: {}", li, cv1_out.error_string());
                            }
                        }
                        // GPU 加速失败，回退 CPU
                        if (!sppf_gpu_ok) {
                            print(MES::_war, "[fwd_gpu_seq] SPPF[{}] GPU加速失败, 回退CPU", li);
                            sppf->forward(get_cpu_input(), layer_output, batch_size);
                        }
                        break;
                    }
                    case layer_type::UPSAMPLE: {
                        auto upsample = std::static_pointer_cast<layers::upsample_layer>(layer.layer_ptr);
                        // 【全GPU链条】直接从GPU读取，dispatch后保存GPU buffer，不经过CPU
                        if (gpu_data.ok()) {
                            auto out_gpu = fwd_disp.dispatch_upsample_forward_gpu(
                                gpu_data.value(),
                                layer.channels,
                                upsample->get_input_height(), upsample->get_input_width(),
                                upsample->get_output_height(), upsample->get_output_width(),
                                upsample->get_scale_factor(), batch_size);
                            if (out_gpu.ok()) {
                                fwd_output_gpu_cache_[li] = out_gpu.value();
                                // D4 瘦身：保存后清空 CPU 全 0 镜像（download 会重填，backward 消费安全）
                                fwd_output_gpu_cache_[li].host_data.clear();
                                gpu_data = mylib::result<AI::network::gpu::gpu_tensor, AI::network::network_error>::success(out_gpu.value());
                                // 预分配模式：GPU成功时不写入 saved_layer_outputs_[li+1]（保持空）
                                gpu_data_ready = true;
                                print(MES::_log, "[DIAG-fwd] UPSAMPLE[{}] GPU常驻成功", li);
                                break;
                            }
                            print(MES::_war, "[fwd_gpu_seq] UPSAMPLE[{}] dispatch_upsample_forward_gpu失败: {} (ch={} in={}x{} out={}x{})",
                                  li, out_gpu.error_string(), layer.channels,
                                  upsample->get_input_height(), upsample->get_input_width(),
                                  upsample->get_output_height(), upsample->get_output_width());
                        } else {
                            // gpu_data 无效：前层未产生 GPU 数据（前层 CPU fallback 或 GPU 输出未保存）
                            print(MES::_war, "[fwd_gpu_seq] UPSAMPLE[{}] 无GPU输入, gpu_data无效: {} (前层未产生GPU数据)", li, gpu_data.error_string());
                        }
                        // GPU 失败，回退 CPU
                        upsample->forward(get_cpu_input(), layer_output, batch_size);
                        break;
                    }
                    case layer_type::CONCAT: {
                        auto concat = std::static_pointer_cast<layers::concat_layer>(layer.layer_ptr);
                        
                        // 【全GPU链条】优先从GPU cache读取输入
                        if (layer.from.size() == 2 && concat->get_input_shapes().size() == 2) {
                            auto& shape0 = concat->get_input_shapes()[0];
                            auto& shape1 = concat->get_input_shapes()[1];
                            int c0 = std::get<0>(shape0);
                            int c1 = std::get<0>(shape1);
                            int h = std::get<1>(shape0);
                            int w = std::get<2>(shape0);
                            
                            int resolved0 = resolve_from_index(layer.from[0], li);
                            int resolved1 = resolve_from_index(layer.from[1], li);
                            // resolved 是 saved_layer_outputs_ 索引，fwd_output_gpu_cache_ 以层索引为key，需 -1
                            auto gpu0_it = (resolved0 >= 1) ? fwd_output_gpu_cache_.find(resolved0 - 1) : fwd_output_gpu_cache_.end();
                            auto gpu1_it = (resolved1 >= 1) ? fwd_output_gpu_cache_.find(resolved1 - 1) : fwd_output_gpu_cache_.end();
                            
                            if (gpu0_it != fwd_output_gpu_cache_.end() && gpu1_it != fwd_output_gpu_cache_.end()) {
                                // 两个输入都在GPU cache中，直接dispatch
                                // 注意：gpu_tensor通过shared_ptr共享buffer，需要可变引用
                                auto& in0_mut = const_cast<AI::network::gpu::gpu_tensor&>(gpu0_it->second);
                                auto& in1_mut = const_cast<AI::network::gpu::gpu_tensor&>(gpu1_it->second);
                                auto out_gpu = fwd_disp.dispatch_concat2_forward_gpu(
                                    in0_mut, c0, in1_mut, c1, h, w, batch_size);
                                if (out_gpu.ok()) {
                                    fwd_output_gpu_cache_[li] = out_gpu.value();
                                    // D4 瘦身：保存后清空 CPU 全 0 镜像（download 会重填，backward 消费安全）
                                    fwd_output_gpu_cache_[li].host_data.clear();
                                    gpu_data = mylib::result<AI::network::gpu::gpu_tensor, AI::network::network_error>::success(out_gpu.value());
                                    // 预分配模式：GPU成功时不写入 saved_layer_outputs_[li+1]（保持空）
                                    gpu_data_ready = true;
                                    print(MES::_log, "[DIAG-fwd] CONCAT[{}] GPU常驻成功(2路, 来自cache)", li);
                                    break;
                                }
                                print(MES::_war, "[fwd_gpu_seq] CONCAT[{}] dispatch_concat2_forward_gpu失败: {}", li, out_gpu.error_string());
                            } else {
                                print(MES::_war, "[fwd_gpu_seq] CONCAT[{}] GPU cache miss: input0_in_cache={} input1_in_cache={} (from={},{})",
                                      li, gpu0_it != fwd_output_gpu_cache_.end(), gpu1_it != fwd_output_gpu_cache_.end(),
                                      layer.from[0], layer.from[1]);
                            }
                        } else {
                            print(MES::_war, "[fwd_gpu_seq] CONCAT[{}] from.size()={} input_shapes.size()={}, 非双输入GPU路径",
                                  li, layer.from.size(), concat->get_input_shapes().size());
                        }
                        
                        // GPU cache miss：回退到CPU路径（从GPU cache或saved_layer_outputs_读取）
                        std::vector<aligned_vector<float>> feature_maps;
                        for (int from_idx : layer.from) {
                            int resolved = resolve_from_index(from_idx, li);
                            int layer_idx = resolved - 1;  // saved_layer_outputs_[0]=输入, [li+1]=layer li输出
                            // 去重下载：若 CPU forward 层已把数据写进 saved_layer_outputs_（前层是 CPU），
                            // 直接用，避免对同一输入既下 GPU cache 又用 saved 造成重复传输。
                            bool from_saved = false;
                            if (resolved >= 0 && static_cast<size_t>(resolved) < saved_layer_outputs_.size()
                                && !saved_layer_outputs_[static_cast<size_t>(resolved)].empty()) {
                                feature_maps.push_back(saved_layer_outputs_[static_cast<size_t>(resolved)]);
                                from_saved = true;
                            }
                            // saved 无数据（前层是 GPU 常驻层）才从 GPU cache 下载
                            if (!from_saved && layer_idx >= 0) {
                                auto gpu_it = fwd_output_gpu_cache_.find(layer_idx);
                                if (gpu_it != fwd_output_gpu_cache_.end()) {
                                    std::vector<float> tmp;
                                    fwd_disp.download_tensor(gpu_it->second, tmp);
                                    feature_maps.emplace_back(tmp.begin(), tmp.end());
                                    continue;
                                }
                            }
                        }
                        if (!feature_maps.empty()) {
                            concat->forward(feature_maps, layer_output, batch_size);
                        }
                        break;
                    }
                    case layer_type::DETECT: {
                        auto detect = std::static_pointer_cast<layers::detect_head>(layer.layer_ptr);
                        std::vector<aligned_vector<float>> feature_maps;
                        // 并行保存 GPU 特征图（供 GPU 1x1 GEMM 直接消费，不下载）
                        std::vector<AI::network::gpu::gpu_tensor> gpu_fms;
                        bool all_inputs_gpu = true;
                        for (int from_idx : layer.from) {
                            int resolved = resolve_from_index(from_idx, li);
                            int layer_idx = resolved - 1;  // saved_layer_outputs_[0]=输入, GPU cache用层索引
                            // 【全GPU链条】优先从GPU cache读取
                            if (layer_idx >= 0) {
                                auto gpu_it = fwd_output_gpu_cache_.find(layer_idx);
                                if (gpu_it != fwd_output_gpu_cache_.end()) {
                                    gpu_fms.push_back(gpu_it->second);
                                    // 惰性读回（L2-B）：全 GPU 成功链路上不在此下载 CPU 特征图——
                                    // GPU 1x1 GEMM 直接消费 gpu_fms，CPU 副本仅供 backward 的
                                    // save_feature_maps；backward 在 has_saved_feature_maps() 为假时
                                    // 自行从 cache 重下（见 backward DETECT 分支兜底），因此全 GPU 路径
                                    // 无需重复构造。仅混合路径（非全 GPU）才需要 CPU 副本。
                                    continue;
                                }
                            }
                            all_inputs_gpu = false;
                            if (resolved >= 0 && static_cast<size_t>(resolved) < saved_layer_outputs_.size()) {
                                feature_maps.push_back(saved_layer_outputs_[static_cast<size_t>(resolved)]);
                            }
                        }
                        detect->save_feature_maps(feature_maps);

                        // GPU 1x1 GEMM forward（cv2: reg_max*4 通道、cv3: num_classes 通道，无 BN/激活）
                        // 对齐 detect_head.h conv1x1_forward 语义；失败回退 CPU forward_training
                        bool detect_gpu_ok = all_inputs_gpu && detect->has_conv_heads()
                            && gpu_fms.size() == detect->num_scales()
                            && detect->num_scales() == detect->get_input_shapes().size();
                        aligned_vector<float> gpu_output;
                        // 按 sample 分组收集 detect 输出：每个 sample 内 scale 外层 [reg,cls]，
                        // 产出 "sample 外层" 布局，使末尾 per_sample=size/batch 连续均分与样本对齐
                        // （原 "scale 外层 + scale 内 sample" 与 per_sample 均分冲突，batch>1 时样本错位）
                        std::vector<aligned_vector<float>> per_sample_detect(static_cast<size_t>(batch_size));
                        if (detect_gpu_ok) {
                            int reg_out = detect->get_config().reg_max * 4;
                            int cls_out = detect->get_config().num_classes;
                            detect_gpu_ok = true;
                            for (size_t si = 0; si < gpu_fms.size(); ++si) {
                                int c = std::get<0>(detect->get_input_shapes()[si]);
                                int h = std::get<1>(detect->get_input_shapes()[si]);
                                int w = std::get<2>(detect->get_input_shapes()[si]);
                                int spatial = h * w;
                                // DETECT 头 cv2/cv3 权重 GPU 常驻缓存（device-consistency + 最少传输 L2-B）
                                // 首次前向按 scale 数构建并上传；backward 随步 clear 后下次重新上传
                                // （与 C2F/SPPF 权重缓存语义一致，避免复用每步更新的旧权重导致 loss 震荡）
                                auto& dgw = detect_gpu_weights_[li];
                                size_t nscale = static_cast<size_t>(detect->num_scales());
                                if (!dgw.built) {
                                    dgw.cv2_weights.clear(); dgw.cv3_weights.clear();
                                    dgw.cv2_biases.clear(); dgw.cv3_biases.clear();
                                    dgw.cv2_weights.reserve(nscale);
                                    dgw.cv3_weights.reserve(nscale);
                                    dgw.cv2_biases.reserve(nscale);
                                    dgw.cv3_biases.reserve(nscale);
                                    bool build_ok = true;
                                    for (size_t bi = 0; bi < nscale; ++bi) {
                                        auto w2 = fwd_disp.upload_tensor(detect->cv2_weights(bi));
                                        auto b2 = fwd_disp.upload_tensor(detect->cv2_bias(bi));
                                        auto w3 = fwd_disp.upload_tensor(detect->cv3_weights(bi));
                                        auto b3 = fwd_disp.upload_tensor(detect->cv3_bias(bi));
                                        if (!w2.ok() || !b2.ok() || !w3.ok() || !b3.ok()) { build_ok = false; break; }
                                        dgw.cv2_weights.push_back(w2.value());
                                        dgw.cv2_biases.push_back(b2.value());
                                        dgw.cv3_weights.push_back(w3.value());
                                        dgw.cv3_biases.push_back(b3.value());
                                    }
                                    dgw.built = build_ok;
                                    if (!build_ok) { detect_gpu_ok = false; break; }
                                }
                                // 复用缓存（仅当 scale 数匹配；若不匹配强制重建）
                                if (dgw.cv2_weights.size() != nscale) { detect_gpu_ok = false; break; }
                                auto& w2 = dgw.cv2_weights[si];
                                auto& b2 = dgw.cv2_biases[si];
                                auto& w3 = dgw.cv3_weights[si];
                                auto& b3 = dgw.cv3_biases[si];
                                auto reg_gpu = fwd_disp.dispatch_conv2d_forward_gpu(
                                    gpu_fms[si], w2, b2,
                                    batch_size, c, reg_out, h, w, 1, 1, 0, h, w);
                                auto cls_gpu = fwd_disp.dispatch_conv2d_forward_gpu(
                                    gpu_fms[si], w3, b3,
                                    batch_size, c, cls_out, h, w, 1, 1, 0, h, w);
                                if (!reg_gpu.ok() || !cls_gpu.ok()) { detect_gpu_ok = false; break; }
                                std::vector<float> reg_cpu, cls_cpu;
                                fwd_disp.download_tensor(reg_gpu.value(), reg_cpu);
                                fwd_disp.download_tensor(cls_gpu.value(), cls_cpu);
                                // 组装输出布局：每 sample 内 [scale0 reg cls, scale1 reg cls, ...]
                                // （对齐 detect_head.h forward_training 的逐样本尺度拼接；sample 外层）
                                for (int b = 0; b < batch_size; ++b) {
                                    const float* r = reg_cpu.data() + static_cast<size_t>(b) * reg_out * spatial;
                                    const float* cl = cls_cpu.data() + static_cast<size_t>(b) * cls_out * spatial;
                                    auto& target = per_sample_detect[static_cast<size_t>(b)];
                                    target.insert(target.end(), r, r + reg_out * spatial);
                                    target.insert(target.end(), cl, cl + cls_out * spatial);
                                }
                            }
                        }
                        // 把所有 sample 的 [scale reg cls] 拼接为 "sample 外层" gpu_output，
                        // 使末尾 per_sample=size/batch 连续均分与样本正确对齐
                        if (detect_gpu_ok) {
                            for (int b = 0; b < batch_size; ++b) {
                                auto& src = per_sample_detect[static_cast<size_t>(b)];
                                gpu_output.insert(gpu_output.end(), src.begin(), src.end());
                            }
                        }
                        // === 诊断：detect batch>1 per-sample 组装验证 ===
                        if (AI::network::gpu::is_gpu_cpu_debug_enabled() && !gpu_output.empty()) {
                            size_t sample_bytes = gpu_output.size() / batch_size;
                            print(MES::_inf, "<DET-FWD> batch={} gpu_out_total={} per_sample={}",
                                  batch_size, gpu_output.size(), sample_bytes);
                            for (int b = 0; b < batch_size; ++b) {
                                size_t off = static_cast<size_t>(b) * sample_bytes;
                                float s0 = 0, s1 = 0, s2 = 0, s3 = 0, s4 = 0;
                                if (off + 5 <= gpu_output.size()) {
                                    s0 = gpu_output[off]; s1 = gpu_output[off+1]; s2 = gpu_output[off+2];
                                    s3 = gpu_output[off+3]; s4 = gpu_output[off+4];
                                }
                                print(MES::_inf, "<DET-FWD> sample[{}] off={} [0:5]={:.4f} {:.4f} {:.4f} {:.4f} {:.4f}",
                                      b, off, s0, s1, s2, s3, s4);
                            }
                            // 检查相邻样本边界是否出现对方数据（错位标志）
                            if (batch_size > 1 && gpu_output.size() >= sample_bytes + 5) {
                                float b0_last = gpu_output[sample_bytes - 1];
                                float b1_first = gpu_output[sample_bytes];
                                print(MES::_inf, "<DET-FWD> 边界检测: sample[0]末尾={:.4f} sample[1]开头={:.4f} 差值={:.6f}",
                                      b0_last, b1_first, std::abs(b0_last - b1_first));
                            }
                        }
                        if (detect_gpu_ok && !gpu_output.empty()) {
                            layer_output = std::move(gpu_output);
                            print(MES::_log, "[DIAG-fwd] DETECT[{}] GPU 1x1 GEMM forward 成功 ({} scales)", li, gpu_fms.size());
                        } else {
                            detect->forward_training(feature_maps, layer_output, batch_size);
                            print(MES::_log, "[DIAG-fwd] DETECT[{}] CPU forward_training", li);
                        }
                        break;
                    }
                    default:
                        layer_output.resize(static_cast<size_t>(batch_size) * layer.channels * layer.height * layer.width, 0.0f);
                        break;
                }
                if (!gpu_data_ready) {
                    // GPU未成功：走CPU路径，保存到saved_layer_outputs_，不上传
                    // 后层GPU算子会自行从 saved_layer_outputs_ 获取CPU数据并upload
                    saved_layer_outputs_[li + 1] = std::move(layer_output);
                    // gpu_data 保持无效状态，后层自行管理
                    gpu_data = mylib::result<AI::network::gpu::gpu_tensor, AI::network::network_error>::failure(
                        AI::network::network_error::gpu_error, "非CONV CPU fallback, 后层自行管理");
                    print(MES::_log, "[DIAG-fwd] 非CONV层[{}] CPU fallback完成, 不上传, 后层自行管理", li);
                }
                break;
            }
        }
    }
    
    // ========== Task 10 批尾统一同步 ==========
    // 提交本批全部 forward dispatch 并等待（一次 glFinish），随后统一执行批内
    // 延迟读回任务（running stats 更新已由 CONV 分支 update_running_stats_batched
    // 注册进 dispatcher 延迟队列，end_batch_submit 内部依次执行下载 batch stats →
    // CPU 指数滑动 → 原地回传 GPU 缓存，与逐 CONV 即时更新完全同时序，仅延迟执行）。
    // SPPF 状态保存 / DETECT 输出等批内读回已在各自位置临时同步（拆批）。
    fwd_disp.end_batch_submit();

    // 拆分 batch 输出为逐样本
    std::vector<std::vector<float>> results;
    if (!saved_layer_outputs_.empty()) {
        const auto& final_output = saved_layer_outputs_.back();
        size_t per_sample = final_output.size() / static_cast<size_t>(batch_size);
        results.reserve(batch_size);
        for (int i = 0; i < batch_size; ++i) {
            size_t offset = static_cast<size_t>(i) * per_sample;
            results.emplace_back(final_output.begin() + offset, final_output.begin() + offset + per_sample);
        }

        // === 诊断：per-sample 连续切分 vs detect scale 外层布局 ===
        // detect 的 gpu_output 布局是 [scale0_batch0, scale0_batch1, ..., scale1_batch0, ...]
        // 而 per_sample = size/batch 连续均分假设布局是 [batch0_all, batch1_all, ...]
        // 如果两者不匹配，per_sample 切分就会把不同样本的数据混在一起
        if (AI::network::gpu::is_gpu_cpu_debug_enabled() && batch_size > 1 && !results.empty()) {
            print(MES::_inf, "<SPLIT-DIAG> batch={} final_size={} per_sample={}", batch_size, final_output.size(), per_sample);
            // 打印每个样本的前5个float，与 per-sample 组装阶段的 gpu_output 对比
            for (int i = 0; i < batch_size && i < 4; ++i) {
                const auto& r = results[i];
                size_t n = std::min<size_t>(5, r.size());
                std::string vals;
                for (size_t j = 0; j < n; ++j) {
                    char buf[32]; snprintf(buf, sizeof(buf), "%.4f ", r[j]);
                    vals += buf;
                }
                print(MES::_inf, "<SPLIT-DIAG> results[{}] [0:5]={} size={}", i, vals, r.size());
            }
            // 关键检测：如果 sample[0] 的 [0:5] 与 gpu_output 的 [0:5] 不同
            // → 说明 per_sample 连续均分把 scale 外层布局切错了
            if (!saved_layer_outputs_.empty()) {
                const auto& full = saved_layer_outputs_.back();
                size_t full_per_sample = full.size() / batch_size;
                // gpu_output 布局: 每 scale 内 [b0_reg, b0_cls, b1_reg, b1_cls, ...]
                // per_sample 连续切: 每样本 = full_per_sample 连续内存
                // 检查：full[0:5] 应该等于 results[0][0:5]（如果 gpu_output[0] = batch0 scale0 reg）
                // 但 gpu_output 布局实际是 scale 外层: [s0_b0_reg, s0_b0_cls, s0_b1_reg, ...]
                // 所以 per_sample 连续切会把 s0_b1 的数据切到 results[0] 的尾部！
                float full0 = full.size() > 0 ? full[0] : 0;
                float res0 = results[0].size() > 0 ? results[0][0] : 0;
                print(MES::_inf, "<SPLIT-DIAG> full[0]={:.4f} results[0][0]={:.4f} match={}",
                      full0, res0, std::abs(full0 - res0) < 1e-6f ? "YES" : "NO");
                if (full_per_sample > 0 && full.size() >= full_per_sample + 5) {
                    print(MES::_inf, "<SPLIT-DIAG> full[0:5]={:.4f} {:.4f} {:.4f} {:.4f} {:.4f} | full[{}:{}+5]={:.4f} {:.4f} {:.4f} {:.4f} {:.4f}",
                          full[0], full[1], full[2], full[3], full[4],
                          full_per_sample, full_per_sample,
                          full[full_per_sample], full[full_per_sample+1], full[full_per_sample+2],
                          full[full_per_sample+3], full[full_per_sample+4]);
                }
            }
        }
    }
    
    print(MES::_log, "[fwd_gpu_seq] 完成, output_size={}", 
          results.empty() ? 0 : results[0].size());
    return results;
}

// ============================================================================
// 序列化反向传播（batch_size > 1 时的安全回退路径）
// 按反向拓扑序逐层执行，无 DAG 并行，消除 unordered_map 并发竞态
// ============================================================================
inline void yolov8_network::backward_sequential(
    const std::vector<float>& current_grad, int batch_size) {

    print(MES::_log, "[backward_seq] 进入序列化backward, layers_.size()={}", layers_.size());
    if (layers_.empty()) return;

    // ========== Task 10 命令批处理 ==========
    // 反向传播独立一批：全部 backward 算子录制成批，批尾统一同步（一次 glFinish）。
    // 批内函数自带的 CPU 读回（dispatch_conv2d_backward_gpu 下载结果、dispatch_clip_gpu
    // 回读 max_abs、download_tensor 等）会在读回前自动临时同步（flush_batch），
    // 保证读回数据正确（正确性优先：宁可拆批也不读过期值）
    auto& bwd_disp_batch = AI::network::compatible::compatible_gpu_manager::instance().get_backward_dispatcher();
    bwd_disp_batch.begin_batch();

    // 转换为 aligned_vector 以匹配层接口
    const aligned_vector<float> aligned_grad(current_grad.begin(), current_grad.end());

    // GPU 梯度链：连续 CONV 层间保持 grad_input 在 GPU，避免 download→upload 往返
    AI::network::gpu::gpu_tensor pending_gpu_grad;
    bool has_pending_gpu_grad = false;

    // 1. 检查 saved_layer_outputs_ 是否已填充（GL 链数据源：saved_layer_outputs_ + fwd GPU cache）
    if (saved_layer_outputs_.empty()) {
        print(MES::_err, "[backward_seq] saved_layer_outputs_ 为空!");
        return;
    }

    // 2. 分配梯度缓冲区
    grad_buffers_.resize(layers_.size());

    // 3. 构建反向拓扑序（简单的反向遍历，因为 YOLOv8 的层是线性拓扑）
    //    对于 DAG 分支结构，需要按正向拓扑的逆序执行
    std::vector<int> reverse_order;
    reverse_order.reserve(layers_.size());
    for (int li = static_cast<int>(layers_.size()) - 1; li >= 0; --li) {
        reverse_order.push_back(li);
    }

    // 4. 设置最后一层梯度缓冲
    int last_li = static_cast<int>(layers_.size()) - 1;
    grad_buffers_[static_cast<size_t>(last_li)] = aligned_grad;
    print(MES::_log, "[backward_seq] last_li={}, grad_buffers_[{}].size()={}",
          last_li, last_li, grad_buffers_[static_cast<size_t>(last_li)].size());

    // 5. 逐层执行反向传播
    for (int li : reverse_order) {
        auto& layer = layers_[static_cast<size_t>(li)];
        print(MES::_log, "[backward_seq] 执行层 {} 类型 {}", li, static_cast<int>(layer.type));

        switch (layer.type) {
            case layer_type::DETECT: {
                auto detect = std::static_pointer_cast<layers::detect_head>(layer.layer_ptr);
                // 最少传输：复用 forward 阶段已保存的 feature maps（forward 已从 GPU cache 下载过）
                // 仅当 forward 未保存（异常路径）时才从 fwd_output_gpu_cache_ 重新下载
                if (!detect->has_saved_feature_maps()) {
                    std::vector<aligned_vector<float>> feature_maps;
                    auto& fwd_disp = AI::network::compatible::compatible_gpu_manager::instance().get_forward_dispatcher();
                    for (int from_idx : layer.from) {
                        int resolved = resolve_from_index(from_idx, li);
                        if (resolved > 0) {
                            int layer_idx = resolved - 1;  // saved_layer_outputs_[0]=输入，GPU cache 用层索引
                            // 1. 优先从 GPU cache 下载（forward DETECT 同源）
                            if (layer_idx >= 0) {
                                auto gpu_it = fwd_output_gpu_cache_.find(layer_idx);
                                if (gpu_it != fwd_output_gpu_cache_.end() && gpu_it->second.buffer) {
                                    std::vector<float> tmp;
                                    fwd_disp.download_tensor(gpu_it->second, tmp);
                                    feature_maps.emplace_back(tmp.begin(), tmp.end());
                                    continue;
                                }
                            }
                            // 2. 回退到 saved_layer_outputs_（CPU forward 层有数据）
                            if (resolved >= 0 && static_cast<size_t>(resolved) < saved_layer_outputs_.size()
                                && !saved_layer_outputs_[static_cast<size_t>(resolved)].empty()) {
                                feature_maps.push_back(saved_layer_outputs_[static_cast<size_t>(resolved)]);
                            }
                        }
                    }
                    detect->save_feature_maps(feature_maps);
                }
                std::vector<aligned_vector<float>> grad_inputs;
                detect->backward(aligned_grad, grad_inputs, batch_size);

                // ========== 对拍诊断：detect backward 后 grad_inputs[0] + full_batch_grad ==========
                if (AI::network::gpu::is_gpu_cpu_debug_enabled()) {
                    if (!grad_inputs.empty() && !grad_inputs[0].empty()) {
                        float gmax = 0.0f;
                        size_t gnonzero = 0;
                        for (float v : grad_inputs[0]) {
                            float a = std::abs(v);
                            if (a > gmax) gmax = a;
                            if (v != 0.0f) gnonzero++;
                        }
                        print(MES::_inf, "<BWD_DIAG> grad_inputs[0] max={:.6f} nonzero={}/{}",
                              gmax, gnonzero, grad_inputs[0].size());
                    }
                    {
                        float fbmax = 0.0f;
                        for (float v : current_grad) {
                            float a = std::abs(v);
                            if (a > fbmax) fbmax = a;
                        }
                        print(MES::_inf, "<BWD_DIAG> full_batch_grad max={:.6f} size={}",
                              fbmax, current_grad.size());
                    }
                }

                for (size_t si = 0; si < layer.from.size() && si < grad_inputs.size(); ++si) {
                    int from_idx = layer.from[si];
                    int resolved = resolve_from_index(from_idx, li);
                    if (resolved > 0) {
                        int c2f_li = resolved - 1;
                        grad_buffers_[static_cast<size_t>(c2f_li)] = aligned_vector<float>(grad_inputs[si].begin(), grad_inputs[si].end());
                        if (AI::network::gpu::is_gpu_cpu_debug_enabled()) {
                            float rmax = 0.0f;
                            for (float v : grad_inputs[si]) { float a = std::abs(v); if (a > rmax) rmax = a; }
                            print(MES::_inf, "<BWD_DIAG> route grad_inputs[{}] -> li={} max={:.6f} size={}",
                                  si, c2f_li, rmax, grad_inputs[si].size());
                        }
                    }
                }
                break;
            }
            case layer_type::CONCAT: {
                // 如果有 GPU 梯度链残留，先下载到 CPU 写入 grad_buffers_
                if (has_pending_gpu_grad) {
                    std::vector<float> downloaded;
                    auto& bwd_disp = AI::network::compatible::compatible_gpu_manager::instance().get_backward_dispatcher();
                    bwd_disp.download_tensor(pending_gpu_grad, downloaded);
                    clip_gradient_inplace(downloaded);  // NaN 防御 + 裁剪
                    {
                        auto& target = grad_buffers_[static_cast<size_t>(li)];
                        if (target.empty()) {
                            target.assign(downloaded.begin(), downloaded.end());
                        } else if (target.size() == downloaded.size()) {
                            // 多消费者累加：GPU 链只含本路径梯度，需与其他消费者贡献叠加
                            for (size_t k = 0; k < target.size(); ++k) target[k] += downloaded[k];
                        } else {
                            print(MES::_war, "[backward_seq] 层{} GPU链梯度大小不匹配 {} vs {}, 覆盖", li, target.size(), downloaded.size());
                            target.assign(downloaded.begin(), downloaded.end());
                        }
                    }
                    has_pending_gpu_grad = false;
                    pending_gpu_grad = {};
                    print(MES::_log, "[backward_seq] CONCAT[{}] 从 GPU 梯度链下载 grad ({} floats)", li, downloaded.size());
                }
                auto concat = std::static_pointer_cast<layers::concat_layer>(layer.layer_ptr);
                aligned_vector<float> grad_output = collect_backward_gradient(li, batch_size);
                clip_gradient_inplace(grad_output);
                std::vector<aligned_vector<float>> grad_inputs;
                concat->backward(grad_output, grad_inputs, batch_size);
                // 路由梯度到前置层
                {
                    std::lock_guard<std::mutex> lock(*grad_route_mtx_);
                    size_t grad_idx = 0;
                    for (int from_idx : layer.from) {
                        int resolved = resolve_from_index(from_idx, li);
                        if (resolved > 0 && grad_idx < grad_inputs.size()) {
                            int prereq = resolved - 1;
                            auto& target = grad_buffers_[static_cast<size_t>(prereq)];
                            auto& source = grad_inputs[grad_idx];
                            if (target.empty()) {
                                target = std::move(source);
                            } else if (target.size() == source.size()) {
                                for (size_t k = 0; k < target.size(); ++k) target[k] += source[k];
                            }
                            ++grad_idx;
                        }
                    }
                }
                break;
            }
            case layer_type::CONV: {
                auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(layer.layer_ptr);
                aligned_vector<float> din;

                // GPU 路径：GPU 常驻 backward dispatch + weights 缓存
                if (use_gpu_backward()) {
                    auto& gpu_mgr = AI::network::compatible::compatible_gpu_manager::instance();
                    auto& bwd_disp = gpu_mgr.get_backward_dispatcher();
                    int per_sample_in = conv->in_channels * conv->input_height * conv->input_width;
                    int per_sample_out = conv->out_channels * conv->output_height * conv->output_width;

                    // 【GPU链条优化】优先检查GPU cache（forward直接保存的），避免CPU中转
                    auto fwd_in_it = fwd_input_gpu_cache_.find(li);
                    auto fwd_out_it = fwd_output_gpu_cache_.find(li);

                    // GPU cache缺失时，从 saved_layer_outputs_（CPU forward 层数据）补充上传
                    // （GPU 成功层在 saved 中为空占位，此路径只命中 CPU forward 层）
                    if (fwd_in_it == fwd_input_gpu_cache_.end() || fwd_out_it == fwd_output_gpu_cache_.end()) {
                        const aligned_vector<float>* fwd_in = nullptr;
                        const aligned_vector<float>* fwd_out = nullptr;
                        // saved_layer_outputs_: [0]=输入, [li+1]=层li输出；本层输入=saved[li], 本层输出=saved[li+1]
                        if (static_cast<size_t>(li) < saved_layer_outputs_.size()
                            && !saved_layer_outputs_[static_cast<size_t>(li)].empty()) {
                            fwd_in = &saved_layer_outputs_[static_cast<size_t>(li)];
                        }
                        if (static_cast<size_t>(li + 1) < saved_layer_outputs_.size()
                            && !saved_layer_outputs_[static_cast<size_t>(li + 1)].empty()) {
                            fwd_out = &saved_layer_outputs_[static_cast<size_t>(li + 1)];
                        }
                        // 分别检查 fwd_in 和 fwd_out，独立上传到GPU cache
                        if (fwd_in && fwd_in_it == fwd_input_gpu_cache_.end()
                            && static_cast<int>(fwd_in->size()) == batch_size * per_sample_in) {
                            auto buf = bwd_disp.create_and_upload_cached(
                                std::vector<float>(fwd_in->begin(), fwd_in->end()));
                            if (buf.ok()) fwd_in_it = fwd_input_gpu_cache_.emplace(li, std::move(buf.value())).first;
                        }
                        if (fwd_out && fwd_out_it == fwd_output_gpu_cache_.end()
                            && static_cast<int>(fwd_out->size()) == batch_size * per_sample_out) {
                            auto buf = bwd_disp.create_and_upload_cached(
                                std::vector<float>(fwd_out->begin(), fwd_out->end()));
                            if (buf.ok()) fwd_out_it = fwd_output_gpu_cache_.emplace(li, std::move(buf.value())).first;
                        }

                        // 2. workspace也缺失时，从前一层GPU cache获取fwd_in（前一层输出=本层输入）
                        if (fwd_in_it == fwd_input_gpu_cache_.end() && li > 0) {
                            int expected_size = batch_size * per_sample_in;
                            for (int prev = li - 1; prev >= 0; --prev) {
                                auto prev_out = fwd_output_gpu_cache_.find(prev);
                                if (prev_out != fwd_output_gpu_cache_.end()
                                    && prev_out->second.buffer
                                    && static_cast<int>(prev_out->second.element_count) == expected_size) {
                                    fwd_input_gpu_cache_[li] = prev_out->second;
                                    fwd_in_it = fwd_input_gpu_cache_.find(li);
                                    print(MES::_log, "[backward_seq] CONV[{}] fwd_in 从 layer[{}] GPU cache 复用 ({} floats)", li, prev, expected_size);
                                    break;
                                }
                            }
                        }

                        // 3. 从 saved_layer_outputs_ 按需upload（CPU fallback层的数据在这里）
                        if (fwd_in_it == fwd_input_gpu_cache_.end()
                            && li < static_cast<int>(saved_layer_outputs_.size())
                            && !saved_layer_outputs_[static_cast<size_t>(li)].empty()
                            && static_cast<int>(saved_layer_outputs_[static_cast<size_t>(li)].size()) == batch_size * per_sample_in) {
                            auto buf = bwd_disp.create_and_upload_cached(
                                std::vector<float>(saved_layer_outputs_[static_cast<size_t>(li)].begin(),
                                                   saved_layer_outputs_[static_cast<size_t>(li)].end()));
                            if (buf.ok()) {
                                fwd_input_gpu_cache_[li] = std::move(buf.value());
                                fwd_in_it = fwd_input_gpu_cache_.find(li);
                                print(MES::_log, "[backward_seq] CONV[{}] fwd_in 从 saved_layer_outputs_[{}] upload ({} floats)", li, li, batch_size * per_sample_in);
                            }
                        }
                        if (fwd_out_it == fwd_output_gpu_cache_.end()
                            && li + 1 < static_cast<int>(saved_layer_outputs_.size())
                            && !saved_layer_outputs_[static_cast<size_t>(li + 1)].empty()
                            && static_cast<int>(saved_layer_outputs_[static_cast<size_t>(li + 1)].size()) == batch_size * per_sample_out) {
                            auto buf = bwd_disp.create_and_upload_cached(
                                std::vector<float>(saved_layer_outputs_[static_cast<size_t>(li + 1)].begin(),
                                                   saved_layer_outputs_[static_cast<size_t>(li + 1)].end()));
                            if (buf.ok()) {
                                fwd_output_gpu_cache_[li] = std::move(buf.value());
                                fwd_out_it = fwd_output_gpu_cache_.find(li);
                                print(MES::_log, "[backward_seq] CONV[{}] fwd_out 从 saved_layer_outputs_[{}] upload ({} floats)", li, li + 1, batch_size * per_sample_out);
                            }
                        }
                    }

                    // 检查/创建 weights GPU 缓存
                    auto cache_it = weights_gpu_cache_.find(li);
                    if (cache_it == weights_gpu_cache_.end()) {
                        auto weights_buf = bwd_disp.create_and_upload_cached(
                            std::vector<float>(conv->weights.begin(), conv->weights.end()));
                        if (weights_buf.ok()) {
                            weights_gpu_cache_.emplace(li, std::move(weights_buf.value()));
                            print(MES::_log, "[backward_seq] CONV[{}] weights 缓存到 GPU ({} floats)", li, conv->weights.size());
                        }
                    }
                    // 重新查找（可能刚刚创建）
                    cache_it = weights_gpu_cache_.find(li);
                    fwd_in_it = fwd_input_gpu_cache_.find(li);
                    fwd_out_it = fwd_output_gpu_cache_.find(li);

                    if (cache_it != weights_gpu_cache_.end()
                        && fwd_in_it != fwd_input_gpu_cache_.end()
                        && fwd_out_it != fwd_output_gpu_cache_.end()) {

                        // === GPU 梯度链优化：优先使用上一层 CONV 保留在 GPU 的 grad_input ===
                        AI::network::gpu::gpu_tensor gpu_dout;
                        bool from_chain = false;
                        bool gpu_dout_ok = false;
                        if (has_pending_gpu_grad) {
                            // GPU 梯度链命中：直接使用，跳过 upload
                            gpu_dout = std::move(pending_gpu_grad);
                            has_pending_gpu_grad = false;
                            from_chain = true;
                            gpu_dout_ok = true;
                            print(MES::_log, "[backward_seq] CONV[{}] 使用 GPU 梯度链（跳过 upload, {} floats）",
                                  li, gpu_dout.host_data.size());
                        } else {
                            // 首次：从 CPU collect 然后 upload
                            aligned_vector<float> dout = collect_backward_gradient(li, batch_size);
                            clip_gradient_inplace(dout);
                            if (dout.empty()) {
                                print(MES::_war, "[backward_seq] CONV[{}] dout 为空, 跳过 GPU 路径", li);
                                goto conv_cpu_fallback;
                            }
                            auto upload_r = bwd_disp.create_and_upload_cached(
                                std::vector<float>(dout.begin(), dout.end()));
                            if (upload_r.ok()) {
                                gpu_dout = std::move(upload_r.value());
                                gpu_dout_ok = true;
                            }
                        }

                        if (gpu_dout_ok) {
                            // GPU 常驻 backward：完整链 Act backward → BN backward → Conv backward
                            // 数学：y = Act(BN(Gemm(x)))
                            // 顶层 CONV 用 fused shader（GEMM+BN+Act），backward 必须对称分解
                            // 需要 fwd 保存的 BN 输出（= Act 输入）和 gemm_pre_bn（= BN 输入）
                            bool has_bn_chain = conv->use_bn && conv->bn
                                && conv->gemm_pre_bn_gpu.buffer
                                && conv->bn->bn_output_gpu.buffer
                                && conv->bn->mean_gpu.buffer && conv->bn->var_gpu.buffer;
                            AI::network::gpu::gpu_tensor grad_for_conv;
                            bool grad_for_conv_ok = false;
                            if (has_bn_chain) {
                                int elem_count = batch_size * conv->out_channels * conv->output_height * conv->output_width;
                                // 1. Activation backward（输入 = 激活后输出 final output，与 CPU activate_der(full_output) 一致；
                                //    fwd_output_gpu_cache_[li] 即 fused forward 的 final output）
                                auto act_r = bwd_disp.dispatch_activation_backward_gpu(
                                    fwd_out_it->second, gpu_dout,
                                    elem_count, static_cast<int>(conv->act_type));
                                if (!act_r.ok()) {
                                    print(MES::_war, "[backward_seq] CONV[{}] Activation backward 失败: {}", li, act_r.error_string());
                                } else {
                                    // 2. BN backward（输入 = gemm_pre_bn，batch stats；输出 = GEMM 输出的梯度）
                                    //    同时通过 out 参数取回 γ/β 梯度（GPU 常驻路径此前丢弃，导致
                                    //    BN 参数冻结；此处请求后下载累加，与 CPU bn->backward 语义对齐）
                                    auto g_it = weights_gpu_cache_.find(li + 20000);
                                    AI::network::gpu::gpu_tensor grad_gamma_buf, grad_beta_buf;
                                    auto bn_r = bwd_disp.dispatch_bn_backward_gpu(
                                        conv->gemm_pre_bn_gpu, act_r.value(), g_it->second,
                                        conv->bn->mean_gpu, conv->bn->var_gpu,
                                        batch_size, conv->out_channels,
                                        conv->output_height * conv->output_width, conv->bn->epsilon,
                                        &grad_gamma_buf, &grad_beta_buf);
                                    if (!bn_r.ok()) {
                                        print(MES::_war, "[backward_seq] CONV[{}] BN backward 失败: {}", li, bn_r.error_string());
                                    } else {
                                        // 下载 γ/β 梯度并累加到 BN（与 CPU 路径一致：norm_layer.cpp 清零+累加）
                                        if (conv->bn && grad_gamma_buf.buffer) {
                                            std::vector<float> dg_tmp, db_tmp;
                                            bwd_disp.download_tensor(grad_gamma_buf, dg_tmp);
                                            bwd_disp.download_tensor(grad_beta_buf, db_tmp);
                                            if (conv->bn->dgamma.size() == conv->bn->gamma.size()) {
                                                std::fill(conv->bn->dgamma.begin(), conv->bn->dgamma.end(), 0.0f);
                                                std::fill(conv->bn->dbeta.begin(), conv->bn->dbeta.end(), 0.0f);
                                            } else {
                                                conv->bn->dgamma.assign(conv->bn->gamma.size(), 0.0f);
                                                conv->bn->dbeta.assign(conv->bn->beta.size(), 0.0f);
                                            }
                                            for (size_t k = 0; k < conv->bn->dgamma.size() && k < dg_tmp.size(); ++k) conv->bn->dgamma[k] += dg_tmp[k];
                                            for (size_t k = 0; k < conv->bn->dbeta.size() && k < db_tmp.size(); ++k) conv->bn->dbeta[k] += db_tmp[k];
                                            print(MES::_log, "[backward_seq] CONV[{}] BN γ/β 梯度累加 (size={})", li, conv->bn->dgamma.size());
                                        }
                                        grad_for_conv = std::move(bn_r.value());
                                        grad_for_conv_ok = true;
                                    }
                                }
                            }
                            if (!grad_for_conv_ok) {
                                // 无 BN 或无链数据：降级为纯 conv backward（原始行为）
                                grad_for_conv = std::move(gpu_dout);
                                grad_for_conv_ok = true;
                            }
                            auto r = bwd_disp.dispatch_conv2d_backward_gpu(
                                fwd_in_it->second, cache_it->second, grad_for_conv,
                                batch_size, conv->in_channels, conv->out_channels,
                                conv->input_height, conv->input_width,
                                conv->kernel_size, conv->stride, conv->padding,
                                conv->output_height, conv->output_width);
                            if (r.ok()) {
                                auto& res = r.value();
                                // === 层间梯度裁剪（CPU 路径同款，GPU 链就地执行零传输）===
                                // CPU 路径在每层 backward 后对 grad_input 做 clip_gradient_inplace(max_norm=10)
                                // （yolov8_network.h clip_gradient_inplace）；GPU 链此前缺失该裁剪，
                                // 导致层间梯度指数爆炸 → GL loss 失控。此处用 clip shader 就地缩放
                                // grad_input buffer，不下载本体。
                                if (auto cr = bwd_disp.dispatch_clip_gpu(res.grad_input, 10.0f); !cr.ok()) {
                                    print(MES::_war, "[backward_seq] CONV[{}] grad_input GPU裁剪失败: {}", li, cr.error_string());
                                }
                                // === 关键优化：grad_input 保留在 GPU，供下一层 CONV 直接使用 ===
                                pending_gpu_grad = std::move(res.grad_input);
                                has_pending_gpu_grad = true;

                                // 仅下载 grad_weights, grad_bias 并累加到层（这两个必须在 CPU 上做 momentum 更新）
                                std::vector<float> dw_tmp, db_tmp;
                                bwd_disp.download_tensor(res.grad_weights, dw_tmp);
                                bwd_disp.download_tensor(res.grad_bias, db_tmp);
                                // NaN 防御（与 conv_layer.cpp:886-891 一致）+ 裁剪
                                clip_gradient_inplace(dw_tmp);
                                clip_gradient_inplace(db_tmp);
                                // CPU 路径 conv->backward 每 pass 开头清零 dw/db（conv_layer.cpp:667）；
                                // GPU 常驻路径不走 backward，必须在此清零再累加，否则跨 epoch 叠加
                                std::fill(conv->dw.begin(), conv->dw.end(), 0.0f);
                                std::fill(conv->db.begin(), conv->db.end(), 0.0f);
                                for (size_t k = 0; k < conv->dw.size() && k < dw_tmp.size(); ++k) conv->dw[k] += dw_tmp[k];
                                for (size_t k = 0; k < conv->db.size() && k < db_tmp.size(); ++k) conv->db[k] += db_tmp[k];
                                // dw/db 边界裁剪：conv_backward 内部（conv_layer.cpp:894-906）只裁剪
                                // 本层 GEMM 直接产物；GPU 链的 dw/db 在 dispatcher 下载后在此累加，
                                // 需补同款裁剪（max_abs>10 → scale=10/max_abs），与 CPU 语义对齐
                                clip_weight_grads_inplace(conv->dw, conv->db);
                                print(MES::_log, "[backward_seq] CONV[{}] GPU常驻backward成功, grad_input保留在GPU (batch={}, chain={})",
                                      li, batch_size, from_chain);
                                // 不调用 route_gradient_to_prereqs —— grad_input 在 GPU 上，下一层直接使用
                                break;
                            }
                            print(MES::_war, "[backward_seq] CONV[{}] GPU常驻backward失败, 回退CPU: {}", li, r.error_string());
                        }
                    }
                }
conv_cpu_fallback:
                // CPU 回退（use_gpu_backward() 失败或 GPU dispatch 失败时）
                // 如果有 GPU 梯度链残留，先下载到 CPU 作为 dout
                {
                    aligned_vector<float> dout;
                    if (has_pending_gpu_grad) {
                        std::vector<float> downloaded;
                        auto& bwd_disp = AI::network::compatible::compatible_gpu_manager::instance().get_backward_dispatcher();
                        bwd_disp.download_tensor(pending_gpu_grad, downloaded);
                        dout = aligned_vector<float>(downloaded.begin(), downloaded.end());
                        clip_gradient_inplace(dout);
                        has_pending_gpu_grad = false;
                        pending_gpu_grad = {};
                        print(MES::_log, "[backward_seq] CONV[{}] 从 GPU 梯度链下载 dout ({} floats)", li, dout.size());
                    } else {
                        dout = collect_backward_gradient(li, batch_size);
                        clip_gradient_inplace(dout);
                    }
                    auto& bwd_sched = AI::network::core::ai_scheduler::get_instance();
                    int bwd_spatial = conv->input_height * conv->input_width;
                    int bwd_threads = bwd_sched.bitmap().decide_subtask_count(conv->out_channels, batch_size, bwd_spatial);
                    // 最少传输原则：CPU fallback 的 forward 输入/输出
                    // 1. 优先 saved_layer_outputs_（CPU forward 层的数据，零传输）
                    // 2. 其次 fwd GPU cache（GPU 成功层的数据，需下载）
                    // 3. 都没有则报错（不崩溃）
                    aligned_vector<float> fwd_in_local, fwd_out_local;
                    bool fwd_in_ready = false, fwd_out_ready = false;
                    int in_expected = batch_size * conv->in_channels * conv->input_height * conv->input_width;
                    int out_expected = batch_size * conv->out_channels * conv->output_height * conv->output_width;
                    // 1. saved_layer_outputs_（[0]=输入, [li+1]=层li输出；本层输入=saved[li], 本层输出=saved[li+1]）
                    if (static_cast<size_t>(li) < saved_layer_outputs_.size()
                        && static_cast<int>(saved_layer_outputs_[static_cast<size_t>(li)].size()) == in_expected) {
                        fwd_in_local = saved_layer_outputs_[static_cast<size_t>(li)];
                        fwd_in_ready = true;
                    }
                    if (static_cast<size_t>(li + 1) < saved_layer_outputs_.size()
                        && static_cast<int>(saved_layer_outputs_[static_cast<size_t>(li + 1)].size()) == out_expected) {
                        fwd_out_local = saved_layer_outputs_[static_cast<size_t>(li + 1)];
                        fwd_out_ready = true;
                    }
                    // 2. saved 缺失（GPU 成功层为空占位）：从 fwd GPU cache 下载
                    auto& bwd_disp_ref = AI::network::compatible::compatible_gpu_manager::instance().get_backward_dispatcher();
                    if (!fwd_in_ready) {
                        auto fwd_in_gpu_it = fwd_input_gpu_cache_.find(li);
                        if (fwd_in_gpu_it != fwd_input_gpu_cache_.end() && fwd_in_gpu_it->second.buffer) {
                            std::vector<float> tmp;
                            bwd_disp_ref.download_tensor(fwd_in_gpu_it->second, tmp);
                            fwd_in_local.assign(tmp.begin(), tmp.end());
                            fwd_in_ready = static_cast<int>(fwd_in_local.size()) == in_expected;
                        }
                    }
                    if (!fwd_out_ready) {
                        auto fwd_out_gpu_it = fwd_output_gpu_cache_.find(li);
                        if (fwd_out_gpu_it != fwd_output_gpu_cache_.end() && fwd_out_gpu_it->second.buffer) {
                            std::vector<float> tmp;
                            bwd_disp_ref.download_tensor(fwd_out_gpu_it->second, tmp);
                            fwd_out_local.assign(tmp.begin(), tmp.end());
                            fwd_out_ready = static_cast<int>(fwd_out_local.size()) == out_expected;
                        }
                    }
                    if (fwd_in_ready && fwd_out_ready) {
                        conv->backward(dout, &din, batch_size, fwd_in_local, fwd_out_local, bwd_threads);
                    } else {
                        print(MES::_err, "[backward_seq] CONV[{}] CPU fallback 缺少 forward 数据 (in_ready={}, out_ready={}), 跳过backward", li, fwd_in_ready, fwd_out_ready);
                        if (din.empty()) din.assign(in_expected, 0.0f);
                        std::fill(conv->dw.begin(), conv->dw.end(), 0.0f);
                        std::fill(conv->db.begin(), conv->db.end(), 0.0f);
                    }
                }
                route_gradient_to_prereqs(li, batch_size, din);
                break;
            }
            case layer_type::C2F: {
                // 如果有 GPU 梯度链残留，先下载到 CPU 写入 grad_buffers_
                if (has_pending_gpu_grad) {
                    std::vector<float> downloaded;
                    auto& bwd_disp = AI::network::compatible::compatible_gpu_manager::instance().get_backward_dispatcher();
                    bwd_disp.download_tensor(pending_gpu_grad, downloaded);
                    clip_gradient_inplace(downloaded);  // NaN 防御 + 裁剪
                    {
                        auto& target = grad_buffers_[static_cast<size_t>(li)];
                        if (target.empty()) {
                            target.assign(downloaded.begin(), downloaded.end());
                        } else if (target.size() == downloaded.size()) {
                            // 多消费者累加：GPU 链只含本路径梯度，需与其他消费者贡献叠加
                            for (size_t k = 0; k < target.size(); ++k) target[k] += downloaded[k];
                        } else {
                            print(MES::_war, "[backward_seq] 层{} GPU链梯度大小不匹配 {} vs {}, 覆盖", li, target.size(), downloaded.size());
                            target.assign(downloaded.begin(), downloaded.end());
                        }
                    }
                    has_pending_gpu_grad = false;
                    pending_gpu_grad = {};
                    print(MES::_log, "[backward_seq] C2F[{}] 从 GPU 梯度链下载 grad ({} floats)", li, downloaded.size());
                }
                auto c2f = std::static_pointer_cast<layers::c2f_layer>(layer.layer_ptr);
                aligned_vector<float> dout = collect_backward_gradient(li, batch_size);
                clip_gradient_inplace(dout);

                // C2F 诊断
                if (AI::network::gpu::is_gpu_cpu_debug_enabled()) {
                    float dout_max = 0.0f;
                    for (float v : dout) { float a = std::abs(v); if (a > dout_max) dout_max = a; }
                    printf("[C2F-DIAG] li=%d dout_max=%.6f has_state=%d gpu_avail=%d use_gpu=%d\n",
                           li, dout_max, c2f->has_cpu_backward_state(),
                           (c2f_gpu_weights_.find(li) != c2f_gpu_weights_.end()), use_gpu_backward());
                }

                // 尝试 GPU backward
                auto c2f_wit = c2f_gpu_weights_.find(li);
                if (c2f_wit != c2f_gpu_weights_.end() && use_gpu_backward()) {
                    auto& bwd_disp = AI::network::compatible::compatible_gpu_manager::instance().get_backward_dispatcher();
                    auto& ws = c2f_wit->second;

                    // Upload grad_output 到 GPU
                    auto grad_gpu = bwd_disp.upload_tensor(
                        std::vector<float>(dout.begin(), dout.end()));
                    if (grad_gpu.ok()) {
                        auto gpu_result = c2f->backward_gpu(
                            grad_gpu.value(), bwd_disp,
                            ws.weights, ws.gammas, ws.means, ws.vars,
                            batch_size);
                        if (gpu_result.ok()) {
                            // 累加权重梯度到 C2F 内部各 conv 层
                            c2f->apply_gpu_weight_grads(gpu_result.value().conv_grads);

                            // 设备一致性：grad_input 保留在 GPU 梯度链，交给前置层（通常为 CONV）
                            // 直接消费，避免 download→upload 往返（C2F 单输入，链路由唯一前置层消费；
                            // 若前置层为 CONCAT/C2F/SPPF/UPSAMPLE，其分支会自行下载该 pending 梯度）
                            // 层间梯度裁剪（CPU 路径同款 clip_gradient_inplace, max_norm=10）：GPU 链
                            // 就地执行，零传输
                            if (auto cr = bwd_disp.dispatch_clip_gpu(gpu_result.value().grad_input, 10.0f); !cr.ok()) {
                                print(MES::_war, "[backward_seq] C2F[{}] grad_input GPU裁剪失败: {}", li, cr.error_string());
                            }
                            pending_gpu_grad = std::move(gpu_result.value().grad_input);
                            has_pending_gpu_grad = true;
                            print(MES::_log, "[backward_seq] C2F[{}] GPU backward 成功, grad_input 保留 GPU 链", li);
                            break;
                        }
                        print(MES::_war, "[backward_seq] C2F[{}] GPU backward 失败: {}, 回退CPU", li,
                              gpu_result.error() == AI::network::network_error::gpu_error ? "gpu_error" : "unknown");
                    }
                }

                // CPU 回退（GPU forward 路径不维护 CPU 成员，需先检查状态再调用）
                aligned_vector<float> grad_input;
                if (c2f->has_cpu_backward_state()) {
                    c2f->backward(dout, grad_input, batch_size);
                    clip_gradient_inplace(grad_input);
                } else {
                    print(MES::_err, "[backward_seq] C2F[{}] CPU fallback backward 缺少 forward 状态, 跳过",
                          li);
                    grad_input.assign(static_cast<size_t>(batch_size) * c2f->get_in_channels() *
                                          c2f->get_output_height() * c2f->get_output_width(), 0.0f);
                }
                route_gradient_to_prereqs(li, batch_size, grad_input);
                break;
            }
            case layer_type::SPPF: {
                // 如果有 GPU 梯度链残留，先下载到 CPU 写入 grad_buffers_
                if (has_pending_gpu_grad) {
                    std::vector<float> downloaded;
                    auto& bwd_disp = AI::network::compatible::compatible_gpu_manager::instance().get_backward_dispatcher();
                    bwd_disp.download_tensor(pending_gpu_grad, downloaded);
                    clip_gradient_inplace(downloaded);  // NaN 防御 + 裁剪
                    {
                        auto& target = grad_buffers_[static_cast<size_t>(li)];
                        if (target.empty()) {
                            target.assign(downloaded.begin(), downloaded.end());
                        } else if (target.size() == downloaded.size()) {
                            // 多消费者累加：GPU 链只含本路径梯度，需与其他消费者贡献叠加
                            for (size_t k = 0; k < target.size(); ++k) target[k] += downloaded[k];
                        } else {
                            print(MES::_war, "[backward_seq] 层{} GPU链梯度大小不匹配 {} vs {}, 覆盖", li, target.size(), downloaded.size());
                            target.assign(downloaded.begin(), downloaded.end());
                        }
                    }
                    has_pending_gpu_grad = false;
                    pending_gpu_grad = {};
                    print(MES::_log, "[backward_seq] SPPF[{}] 从 GPU 梯度链下载 grad ({} floats)", li, downloaded.size());
                }
                auto sppf = std::static_pointer_cast<layers::sppf_layer>(layer.layer_ptr);
                aligned_vector<float> dout = collect_backward_gradient(li, batch_size);
                clip_gradient_inplace(dout);
                aligned_vector<float> grad_input;
                // SPPF backward：优先使用 GPU 常驻状态（forward 保存的 GPU tensor）
                // 遵循"设备一致性 + 最少传输"原则：backward 直接消费 GPU buffer
                if (sppf->has_gpu_resident_state()) {
                    // GPU 常驻路径：直接使用 forward 保存的 GPU tensor
                    auto& fwd_disp_ref = AI::network::compatible::compatible_gpu_manager::instance().get_forward_dispatcher();
                    sppf->backward_gpu(dout, grad_input, batch_size, fwd_disp_ref);
                    print(MES::_log, "[backward_seq] SPPF[{}] 使用 GPU 常驻状态 backward", li);
                } else if (!sppf->input.empty()) {
                    sppf->backward(dout, grad_input, batch_size, sppf->input);
                    print(MES::_log, "[backward_seq] SPPF[{}] 复用 forward 保存的输入 ({} floats)", li, sppf->input.size());
                } else if (static_cast<size_t>(li) < saved_layer_outputs_.size()
                           && !saved_layer_outputs_[static_cast<size_t>(li)].empty()) {
                    // forward 未保存：回退 saved_layer_outputs_（前层 CPU 输出）
                    sppf->backward(dout, grad_input, batch_size,
                                   saved_layer_outputs_[static_cast<size_t>(li)]);
                    print(MES::_log, "[backward_seq] SPPF[{}] forward输入从 saved_layer_outputs_ 读取 ({} floats)", li,
                          saved_layer_outputs_[static_cast<size_t>(li)].size());
                } else if (li > 0) {
                    // 前层是 GPU 成功层（saved 空占位）：CPU 算子取前层 CPU 数据失败 → 下载
                    auto& fwd_disp_ref = AI::network::compatible::compatible_gpu_manager::instance().get_forward_dispatcher();
                    auto prev_gpu = fwd_output_gpu_cache_.find(li - 1);
                    if (prev_gpu != fwd_output_gpu_cache_.end() && prev_gpu->second.buffer) {
                        std::vector<float> tmp;
                        fwd_disp_ref.download_tensor(prev_gpu->second, tmp);
                        sppf->backward(dout, grad_input, batch_size,
                                       aligned_vector<float>(tmp.begin(), tmp.end()));
                        print(MES::_log, "[backward_seq] SPPF[{}] forward输入从 layer[{}] GPU cache 下载 ({} floats)", li, li - 1, tmp.size());
                    } else {
                        print(MES::_war, "[backward_seq] SPPF[{}] forward输入缺失(sppf->input/saved/GPU cache均空), 跳过", li);
                        sppf->backward(dout, grad_input, batch_size);
                    }
                } else {
                    sppf->backward(dout, grad_input, batch_size);
                }
                clip_gradient_inplace(grad_input);
                route_gradient_to_prereqs(li, batch_size, grad_input);
                break;
            }
            case layer_type::UPSAMPLE: {
                // 如果有 GPU 梯度链残留，先下载到 CPU 写入 grad_buffers_
                if (has_pending_gpu_grad) {
                    std::vector<float> downloaded;
                    auto& bwd_disp = AI::network::compatible::compatible_gpu_manager::instance().get_backward_dispatcher();
                    bwd_disp.download_tensor(pending_gpu_grad, downloaded);
                    clip_gradient_inplace(downloaded);  // NaN 防御 + 裁剪
                    {
                        auto& target = grad_buffers_[static_cast<size_t>(li)];
                        if (target.empty()) {
                            target.assign(downloaded.begin(), downloaded.end());
                        } else if (target.size() == downloaded.size()) {
                            // 多消费者累加：GPU 链只含本路径梯度，需与其他消费者贡献叠加
                            for (size_t k = 0; k < target.size(); ++k) target[k] += downloaded[k];
                        } else {
                            print(MES::_war, "[backward_seq] 层{} GPU链梯度大小不匹配 {} vs {}, 覆盖", li, target.size(), downloaded.size());
                            target.assign(downloaded.begin(), downloaded.end());
                        }
                    }
                    has_pending_gpu_grad = false;
                    pending_gpu_grad = {};
                    print(MES::_log, "[backward_seq] UPSAMPLE[{}] 从 GPU 梯度链下载 grad ({} floats)", li, downloaded.size());
                }
                auto upsample = std::static_pointer_cast<layers::upsample_layer>(layer.layer_ptr);
                aligned_vector<float> dout = collect_backward_gradient(li, batch_size);
                clip_gradient_inplace(dout);
                aligned_vector<float> grad_input;
                upsample->backward(dout, grad_input, batch_size);
                route_gradient_to_prereqs(li, batch_size, grad_input);
                break;
            }
        }
    }

    // ========== Task 10 批尾统一同步 ==========
    // 提交本批全部 backward 算子并等待（一次 glFinish），批内读回已在各自位置临时同步
    AI::network::compatible::compatible_gpu_manager::instance().get_backward_dispatcher().end_batch_submit();

    // 5.5 清理残留的 GPU 梯度链（最后一个 CONV 的 grad_input 未被消费）
    if (has_pending_gpu_grad) {
        print(MES::_log, "[backward_seq] 释放未消费的 GPU 梯度链 ({} floats)", pending_gpu_grad.host_data.size());
        has_pending_gpu_grad = false;
        pending_gpu_grad = {};
    }

    // 6. 清理
    // GPU 路径：清理 per-conv GPU 缓存
    if (!weights_gpu_cache_.empty()) {
        print(MES::_log, "[backward_seq] 清理 {} 个 conv GPU 缓存 (weights+fwd_io)", weights_gpu_cache_.size());
        weights_gpu_cache_.clear();
    }
    // SPPF cv1/cv2 GPU 权重缓存随步清除（weight_update_dag 每步更新权重，须下次前向重新上传）
    if (!sppf_gpu_weights_.empty()) {
        sppf_gpu_weights_.clear();
    }
    // C2F GPU 权重缓存同样随步清除——否则 forward/backward 恒用第一轮旧权重，
    // 与每轮更新的 CPU 权重错位，导致 loss 震荡不收敛（22→44）
    if (!c2f_gpu_weights_.empty()) {
        c2f_gpu_weights_.clear();
    }
    // DETECT 头 GPU 权重随步清除（与 C2F 同理：每步更新权重，须下次前向重新上传）
    if (!detect_gpu_weights_.empty()) {
        detect_gpu_weights_.clear();
    }
    fwd_input_gpu_cache_.clear();
    fwd_output_gpu_cache_.clear();
    workspace_.clear();
    workspace_.rehash(0);
    forward_token_.reset();
    grad_buffers_.clear();
    grad_buffers_.shrink_to_fit();
    last_batch_output_.clear();
    last_batch_output_.shrink_to_fit();
    saved_layer_outputs_.clear();
    saved_layer_outputs_.shrink_to_fit();
    print(MES::_log, "[backward_seq] 完成");
}

// 收集层 li 的反向传播输入梯度（从所有消费该层输出的层累积）
inline aligned_vector<float> yolov8_network::collect_backward_gradient(
    int li, int batch_size) const {

    auto& layer = layers_[static_cast<size_t>(li)];

    // 查找所有消费该层输出的层（正向 dependents）
    auto consumers = find_consumers(li);
    print(MES::_log, "[collect_grad] 层{} consumers.size()={}", li, consumers.size());

    if (consumers.empty()) {
        // 无消费者：此层输出不被任何层使用，梯度为空
        print(MES::_log, "[collect_grad] 层{} 无消费者, 返回空梯度", li);
        return aligned_vector<float>();
    }

    // 收集所有消费者的梯度
    // 所有消费者的梯度都已由以下途径累加到 grad_buffers_[li] 中：
    //   单输入消费者：route_gradient_to_prereqs 累加
    //   多输入消费者（CONCAT/DETECT）：manual routing 写入
    // 因此直接返回 grad_buffers_[li] 即可，无需拼接或二次累加
    if (li < static_cast<int>(grad_buffers_.size())) {
        if (AI::network::gpu::is_gpu_cpu_debug_enabled()) {
            const auto& gbuf = grad_buffers_[static_cast<size_t>(li)];
            float _max = 0.0f;
            for (auto& g : gbuf) _max = std::max(_max, std::abs(g));
            print(MES::_inf, "[GRAD-FLOW] li={} type={} size={} dout_max={:.6f}",
                  li, static_cast<int>(layers_[li].type), gbuf.size(), _max);
        }
        return grad_buffers_[static_cast<size_t>(li)];
    }
    return aligned_vector<float>();
}

// 将层 li 的梯度累加到其前置层（正向依赖的层）
// 使用累积（加法）而非覆盖，以支持多消费者路径的梯度叠加
inline void yolov8_network::route_gradient_to_prereqs(int li, int batch_size) {
    std::lock_guard<std::mutex> lock(*grad_route_mtx_);
    auto& layer = layers_[static_cast<size_t>(li)];
    auto& grad = grad_buffers_[static_cast<size_t>(li)];
    print(MES::_log, "[route_grad] 层{} 开始路由, grad.size()={}, from.size()={}", li, grad.size(), layer.from.size());

    if (grad.empty()) { print(MES::_log, "[route_grad] 层{} 梯度为空, 跳过", li); return; }

    if (layer.from.empty()) {
        // 无显式依赖：梯度传给 li-1
        if (li > 0) {
            print(MES::_log, "[route_grad] 层{} 无from, 路由到 {} (li-1)", li, li-1);
            auto& target = grad_buffers_[static_cast<size_t>(li - 1)];
            if (target.empty()) {
                target = grad;
            } else if (target.size() == grad.size()) {
                for (size_t k = 0; k < target.size(); ++k) target[k] += grad[k];
            } else {
                print(MES::_war, "[route_grad] 层{} 无from, target size {} != grad size {}, 覆盖",
                      li, target.size(), grad.size());
                target = grad;
            }
        }
        return;
    }

    // 单输入层：累加整个梯度
    if (layer.from.size() == 1) {
        print(MES::_log, "[route_grad] 层{} 单输入, from[0]={}", li, layer.from[0]);
        int resolved = resolve_from_index(layer.from[0], li);
        if (resolved > 0) {
            int prereq = resolved - 1;
            print(MES::_log, "[route_grad] 层{} 单输入, 路由到 prereq={}", li, prereq);
            auto& target = grad_buffers_[static_cast<size_t>(prereq)];
            if (target.empty()) {
                target = grad;
            } else if (target.size() == grad.size()) {
                for (size_t k = 0; k < target.size(); ++k) target[k] += grad[k];
            } else {
                print(MES::_war, "[route_grad] 层{} 单输入, target size {} != grad size {}, 覆盖",
                      li, target.size(), grad.size());
                target = grad;
            }
        }
        return;
    }

    // 多输入层（CONCAT/DETECT）：按通道维度拆分梯度，逐个累加到前置层
    print(MES::_log, "[route_grad] 层{} 多输入路由: from.size()={}, grad.size()={}", li, layer.from.size(), grad.size());
    size_t offset = 0;
    for (int from_idx : layer.from) {
        int resolved = resolve_from_index(from_idx, li);
        if (resolved > 0) {
            int prereq = resolved - 1;
            auto [pc, ph, pw] = get_layer_shape(from_idx, li);
            size_t chunk_size = static_cast<size_t>(batch_size) * pc * ph * pw;
            print(MES::_log, "[route_grad] 层{} 多输入 from_idx={} prereq={} chunk_size={} offset={}", li, from_idx, prereq, chunk_size, offset);
            if (offset + chunk_size <= grad.size()) {
                auto& target = grad_buffers_[static_cast<size_t>(prereq)];
                auto chunk_start = grad.begin() + static_cast<ptrdiff_t>(offset);
                auto chunk_end = grad.begin() + static_cast<ptrdiff_t>(offset + chunk_size);
                print(MES::_log, "[route_grad] 层{} 多输入 target[{}].size()={} chunk_size={}", li, prereq, target.size(), chunk_size);
                if (target.empty()) {
                    target.assign(chunk_start, chunk_end);
                } else if (target.size() == chunk_size) {
                    for (size_t k = 0; k < chunk_size; ++k) {
                        target[k] += *(chunk_start + static_cast<ptrdiff_t>(k));
                    }
                } else {
                    print(MES::_war, "[route_grad] 层{} 多输入 target[{}] size不匹配: {} vs {}, 已覆盖（宁可覆盖不可丢失梯度）",
                          li, prereq, target.size(), chunk_size);
                    target.assign(chunk_start, chunk_end);
                }
            } else {
                print(MES::_log, "[route_grad] 层{} 多输入 chunk越界: offset={} chunk_size={} grad.size()={}", li, offset, chunk_size, grad.size());
            }
            offset += chunk_size;
        }
    }
}

// 重载：直接路由指定梯度到前置层，不读取 grad_buffers_[li]
// backward 函数调用此版本，避免 grad_input 覆盖 grad_buffers_[li] 导致 size 冲突
inline void yolov8_network::route_gradient_to_prereqs(int li, int batch_size, const aligned_vector<float>& grad_to_route) {
    std::lock_guard<std::mutex> lock(*grad_route_mtx_);
    auto& layer = layers_[static_cast<size_t>(li)];
    print(MES::_log, "[route_grad] 层{} 开始路由(直接), grad.size()={}, from.size()={}", li, grad_to_route.size(), layer.from.size());

    if (grad_to_route.empty()) { print(MES::_log, "[route_grad] 层{} 梯度为空, 跳过", li); return; }

    if (layer.from.empty()) {
        if (li > 0) {
            auto& target = grad_buffers_[static_cast<size_t>(li - 1)];
            if (target.empty()) {
                target = grad_to_route;
            } else if (target.size() == grad_to_route.size()) {
                for (size_t k = 0; k < target.size(); ++k) target[k] += grad_to_route[k];
            } else {
                print(MES::_war, "[route_grad] 层{} 无from, target size {} != grad size {}, 覆盖",
                      li, target.size(), grad_to_route.size());
                target = grad_to_route;
            }
        }
        return;
    }

    if (layer.from.size() == 1) {
        int resolved = resolve_from_index(layer.from[0], li);
        if (resolved > 0) {
            int prereq = resolved - 1;
            auto& target = grad_buffers_[static_cast<size_t>(prereq)];
            if (target.empty()) {
                target = grad_to_route;
            } else if (target.size() == grad_to_route.size()) {
                for (size_t k = 0; k < target.size(); ++k) target[k] += grad_to_route[k];
            } else {
                print(MES::_war, "[route_grad] 层{} 单输入, target size {} != grad size {}, 覆盖",
                      li, target.size(), grad_to_route.size());
                target = grad_to_route;
            }
        }
        return;
    }

    // 多输入层
    size_t offset = 0;
    for (int from_idx : layer.from) {
        int resolved = resolve_from_index(from_idx, li);
        if (resolved > 0) {
            int prereq = resolved - 1;
            auto [pc, ph, pw] = get_layer_shape(from_idx, li);
            size_t chunk_size = static_cast<size_t>(batch_size) * pc * ph * pw;
            if (offset + chunk_size <= grad_to_route.size()) {
                auto& target = grad_buffers_[static_cast<size_t>(prereq)];
                auto chunk_start = grad_to_route.begin() + static_cast<ptrdiff_t>(offset);
                auto chunk_end = chunk_start + static_cast<ptrdiff_t>(chunk_size);
                aligned_vector<float> chunk(chunk_start, chunk_end);
                if (target.empty()) {
                    target = std::move(chunk);
                } else if (target.size() == chunk.size()) {
                    for (size_t k = 0; k < target.size(); ++k) target[k] += chunk[k];
                }
            }
            offset += chunk_size;
        }
    }
}

// 查找所有消费层 li 输出的层（正向 dependents）
inline std::vector<int> yolov8_network::find_consumers(int li) const {
    std::vector<int> consumers;
    for (int i = 0; i < static_cast<int>(layers_.size()); ++i) {
        if (i == li) continue;
        auto& layer = layers_[static_cast<size_t>(i)];
        for (int from_idx : layer.from) {
            int resolved = resolve_from_index(from_idx, i);
            if (resolved > 0 && resolved - 1 == li) {
                consumers.push_back(i);
                break;
            }
        }
    }
    return consumers;
}

// ========== 权重更新 DAG 并行调度 ==========

// 权重更新 DAG：将所有层的权重更新注册为无依赖的并行节点，
// 使用 DAG 调度器并行执行各层权重更新。
// 各层权重更新无相互依赖，可完全并行化。
inline void yolov8_network::weight_update_dag(float learning_rate, int num_threads) {
    if (layers_.empty()) return;

    // 如果设置了 LR 调度器，用调度器计算当前学习率
    // step = current_epoch_ + 1 使 warmup 从 lr/warmup_epochs 开始（而非 0）
    if (lr_scheduler_) {
        learning_rate = lr_scheduler_->get_lr(current_epoch_, current_epoch_ + 1);
        print(MES::_log, "[weight_update_dag] 调度器 LR={:.6f} (epoch={})", learning_rate, current_epoch_);
    }

    // 全局梯度范数裁剪：在 DAG 执行前遍历所有层，缩放梯度防止爆炸
    if (max_grad_norm_ > 0.0f) {
        float total_norm_sq = 0.0f;
        // 逐层梯度 Norm 诊断：定位"梯度放大器"
        struct layer_grad_info { size_t idx; float norm; int type; };
        std::vector<layer_grad_info> layer_norms;
        for (size_t li = 0; li < layers_.size(); ++li) {
            auto& lyr = layers_[li];
            float layer_norm_sq = 0.0f;
            if (lyr.type == layer_type::CONV) {
                auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(lyr.layer_ptr);
                for (float v : conv->dw) layer_norm_sq += v * v;
                for (float v : conv->db) layer_norm_sq += v * v;
            } else if (lyr.type == layer_type::C2F) {
                auto c2f = std::static_pointer_cast<layers::c2f_layer>(lyr.layer_ptr);
                layer_norm_sq = c2f->gradient_norm_sq();
            } else if (lyr.type == layer_type::SPPF) {
                auto sppf = std::static_pointer_cast<layers::sppf_layer>(lyr.layer_ptr);
                layer_norm_sq = sppf->gradient_norm_sq();
            } else if (lyr.type == layer_type::DETECT) {
                auto detect = std::static_pointer_cast<layers::detect_head>(lyr.layer_ptr);
                layer_norm_sq = detect->gradient_norm_sq();
            }
            total_norm_sq += layer_norm_sq;
            if (layer_norm_sq > 0.0f)
                layer_norms.push_back({li, std::sqrt(layer_norm_sq), static_cast<int>(lyr.type)});
        }
        // 打印梯度 Norm 最大的前5层
        if (!layer_norms.empty()) {
            std::sort(layer_norms.begin(), layer_norms.end(),
                      [](const auto& a, const auto& b) { return a.norm > b.norm; });
            std::string top5;
            for (size_t i = 0; i < std::min(size_t(5), layer_norms.size()); ++i) {
                if (i > 0) top5 += ", ";
                top5 += "L" + std::to_string(layer_norms[i].idx)
                       + "(" + std::string(
                           layer_norms[i].type == 0 ? "Conv" :
                           layer_norms[i].type == 1 ? "C2f" :
                           layer_norms[i].type == 2 ? "SPPF" :
                           layer_norms[i].type == 3 ? "Up" :
                           layer_norms[i].type == 4 ? "Cat" :
                           layer_norms[i].type == 5 ? "Det" : "?")
                       + ")=" + std::to_string(static_cast<int>(layer_norms[i].norm));
            }
            print(MES::_log, "[weight_update_dag] 逐层梯度Norm Top5: {} | total={:.1f}",
                  top5, std::sqrt(total_norm_sq));
        }
        float total_norm = std::sqrt(total_norm_sq);
        if (total_norm > max_grad_norm_) {
            float scale = max_grad_norm_ / total_norm;
            for (size_t li = 0; li < layers_.size(); ++li) {
                auto& lyr = layers_[li];
                if (lyr.type == layer_type::CONV) {
                    auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(lyr.layer_ptr);
                    for (float& v : conv->dw) v *= scale;
                    for (float& v : conv->db) v *= scale;
                } else if (lyr.type == layer_type::C2F) {
                    auto c2f = std::static_pointer_cast<layers::c2f_layer>(lyr.layer_ptr);
                    c2f->scale_gradients(scale);
                } else if (lyr.type == layer_type::SPPF) {
                    auto sppf = std::static_pointer_cast<layers::sppf_layer>(lyr.layer_ptr);
                    sppf->scale_gradients(scale);
                } else if (lyr.type == layer_type::DETECT) {
                    auto detect = std::static_pointer_cast<layers::detect_head>(lyr.layer_ptr);
                    detect->scale_gradients(scale);
                }
            }
            print(MES::_war, "[weight_update_dag] 梯度裁剪: norm={:.6f} -> {:.6f} (scale={:.6f})",
                   total_norm, max_grad_norm_, scale);
        }
    }

    // 确定线程数：默认使用调度器核心线程数
    if (num_threads <= 0) {
        auto& sched = AI::network::core::ai_scheduler::get_instance();
        num_threads = static_cast<int>(sched.core_threads());
    }

    print(MES::_log, "[weight_update_dag] 开始 num_threads={}", num_threads);

    // 1. 重置 DAG 调度器
    dag_scheduler_.reset();

    // 2. 构建空依赖图（所有层独立，无依赖关系）
    std::vector<std::vector<int>> empty_deps(layers_.size());
    dag_scheduler_.init(static_cast<int>(layers_.size()), empty_deps);

    // 关联位图管理器（用于负载感知的切片数决策）
    { auto& sched = AI::network::core::ai_scheduler::get_instance();
      dag_scheduler_.set_bitmap(&sched.bitmap()); }

    // 3. 初始化 momentum velocity 缓冲区（懒初始化）
    if (velocity_w_.size() != layers_.size()) {
        velocity_w_.resize(layers_.size());
        velocity_b_.resize(layers_.size());
        velocity_bn_gamma_.resize(layers_.size());
        velocity_bn_beta_.resize(layers_.size());
        for (int wi = 0; wi < static_cast<int>(layers_.size()); ++wi) {
            auto& lyr = layers_[static_cast<size_t>(wi)];
            if (lyr.type == layer_type::CONV) {
                auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(lyr.layer_ptr);
                velocity_w_[wi].resize(conv->weights.size(), 0.0f);
                velocity_b_[wi].resize(conv->bias.size(), 0.0f);
                if (conv->use_bn && conv->bn) {
                    velocity_bn_gamma_[wi].resize(conv->bn->gamma.size(), 0.0f);
                    velocity_bn_beta_[wi].resize(conv->bn->beta.size(), 0.0f);
                }
            } else if (lyr.type == layer_type::C2F) {
                auto c2f = std::static_pointer_cast<layers::c2f_layer>(lyr.layer_ptr);
                size_t total = c2f->get_total_param_count();
                velocity_w_[wi].resize(total, 0.0f);
                velocity_b_[wi].resize(total, 0.0f);
            } else if (lyr.type == layer_type::SPPF) {
                auto sppf = std::static_pointer_cast<layers::sppf_layer>(lyr.layer_ptr);
                size_t total = sppf->get_total_param_count();
                velocity_w_[wi].resize(total, 0.0f);
                velocity_b_[wi].resize(total, 0.0f);
            } else if (lyr.type == layer_type::DETECT) {
                auto detect = std::static_pointer_cast<layers::detect_head>(lyr.layer_ptr);
                size_t total = detect->get_total_param_count();
                velocity_w_[wi].resize(total, 0.0f);
                velocity_b_[wi].resize(total, 0.0f);
            }
        }
    }

    // 4. 注册各层为 DAG 权重更新节点（带 momentum）
    print(MES::_log, "[weight_update_dag] [DIAG] 开始注册 {} 层", layers_.size());
    float mom = momentum_;
    for (int wi = 0; wi < static_cast<int>(layers_.size()); ++wi) {
        auto& lyr = layers_[static_cast<size_t>(wi)];

        switch (lyr.type) {
            case layer_type::CONV: {
                auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(lyr.layer_ptr);
                // momentum 无需切片并行（直接遍历即可），单子任务
                auto* vw = &velocity_w_[wi];
                auto* vb = &velocity_b_[wi];
                auto* vbg = &velocity_bn_gamma_[wi];
                auto* vbb = &velocity_bn_beta_[wi];
                float wd = this->weight_decay_;
                dag_scheduler_.set_node_fn(wi, nullptr,
                    [conv, learning_rate, mom, wd, vw, vb, vbg, vbb](int /*sid*/, int /*total*/) {
                        // 权重: v = mom*v + dw + wd*w（L2正则）；w -= lr * v
                        for (size_t i = 0; i < conv->weights.size(); ++i) {
                            (*vw)[i] = mom * (*vw)[i] + conv->dw[i] + wd * conv->weights[i];
                            conv->weights[i] -= learning_rate * (*vw)[i];
                            conv->weights[i] = std::clamp(conv->weights[i], -10.0f, 10.0f);
                        }
                        // 偏置：无 weight_decay
                        for (size_t i = 0; i < conv->bias.size(); ++i) {
                            (*vb)[i] = mom * (*vb)[i] + conv->db[i];
                            conv->bias[i] -= learning_rate * (*vb)[i];
                            conv->bias[i] = std::clamp(conv->bias[i], -10.0f, 10.0f);
                        }
                        // BN 参数 momentum 更新（修复：此前 BN 参数未更新导致冻结）
                        if (conv->use_bn && conv->bn && !vbg->empty()) {
                            for (size_t i = 0; i < conv->bn->gamma.size(); ++i) {
                                (*vbg)[i] = mom * (*vbg)[i] + conv->bn->dgamma[i];
                                conv->bn->gamma[i] -= learning_rate * (*vbg)[i];
                                conv->bn->gamma[i] = std::clamp(conv->bn->gamma[i], -10.0f, 10.0f);
                            }
                            for (size_t i = 0; i < conv->bn->beta.size(); ++i) {
                                (*vbb)[i] = mom * (*vbb)[i] + conv->bn->dbeta[i];
                                conv->bn->beta[i] -= learning_rate * (*vbb)[i];
                                conv->bn->beta[i] = std::clamp(conv->bn->beta[i], -10.0f, 10.0f);
                            }
                        }
                    },
                    1);  // momentum 更新不需切片
                break;
            }
            case layer_type::C2F: {
                auto c2f = std::static_pointer_cast<layers::c2f_layer>(lyr.layer_ptr);
                auto* vw = &velocity_w_[wi];
                auto* vb = &velocity_b_[wi];
                float wd = this->weight_decay_;
                dag_scheduler_.set_node_fn(wi, nullptr,
                    [c2f, learning_rate, mom, wd, vw, vb](int /*sid*/, int /*total*/) {
                        c2f->apply_momentum_update(learning_rate, mom, wd, *vw, *vb);
                    },
                    1);
                break;
            }
            case layer_type::SPPF: {
                auto sppf = std::static_pointer_cast<layers::sppf_layer>(lyr.layer_ptr);
                auto* vw = &velocity_w_[wi];
                auto* vb = &velocity_b_[wi];
                float wd = this->weight_decay_;
                dag_scheduler_.set_node_fn(wi, nullptr,
                    [sppf, learning_rate, mom, wd, vw, vb](int /*sid*/, int /*total*/) {
                        sppf->apply_momentum_update(learning_rate, mom, wd, *vw, *vb);
                    },
                    1);
                break;
            }
            case layer_type::DETECT: {
                auto detect = std::static_pointer_cast<layers::detect_head>(lyr.layer_ptr);
                auto* vw = &velocity_w_[wi];
                auto* vb = &velocity_b_[wi];
                float wd = this->weight_decay_;
                dag_scheduler_.set_node_fn(wi, nullptr,
                    [detect, learning_rate, mom, wd, vw, vb](int /*sid*/, int /*total*/) {
                        detect->apply_momentum_update(learning_rate, mom, wd, *vw, *vb);
                    },
                    1);
                break;
            }
            default: {
                print(MES::_log, "[weight_update_dag] [DIAG] OTHER[{}] type={} (无参数)", wi, static_cast<int>(lyr.type));
                dag_scheduler_.set_node_fn(wi, nullptr, nullptr, 0);
                break;
            }
        }
    }
    print(MES::_log, "[weight_update_dag] [DIAG] 注册完毕, 开始执行");

    // 4. DAG 并行执行权重更新
    dag_scheduler_.execute();
    dag_scheduler_.wait();

    print(MES::_log, "[weight_update_dag] 完成");
}

// ========== GPU 路径决策（不硬编码 backend 类型） ==========

inline bool yolov8_network::use_gpu_backward() const {
    auto& gpu_mgr = AI::network::compatible::compatible_gpu_manager::instance();
    return gpu_mgr.is_initialized() && gpu_mgr.is_gpu_available()
        && gpu_mgr.get_backward_dispatcher().is_ready();
}

inline bool yolov8_network::use_gpu_forward() const {
    auto& gpu_mgr = AI::network::compatible::compatible_gpu_manager::instance();
    return gpu_mgr.is_initialized() && gpu_mgr.is_gpu_available()
        && gpu_mgr.get_forward_dispatcher().is_ready();
}

// ========== network_base 接口实现 ==========

inline AI::network::result<void> yolov8_network::initialize() {
    if (layers_.empty()) {
        return AI::network::result<void>::failure(
            network_error::not_initialized, "网络为空");
    }

    state_ = network_state::INITIALIZED;

    // GPU 模式：预编译 backward 着色器（避免 backward 时首次编译开销）
    if (use_gpu_backward()) {
        auto& gpu_mgr = AI::network::compatible::compatible_gpu_manager::instance();
        gpu_mgr.get_backward_dispatcher().precompile_shaders();
    }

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
                auto c2f = std::static_pointer_cast<layers::c2f_layer>(layer.layer_ptr);
                c2f->init_weights();
                break;
            }
            case layer_type::SPPF: {
                auto sppf = std::static_pointer_cast<layers::sppf_layer>(layer.layer_ptr);
                sppf->init_weights();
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

        // ========== 阶段1：批量前向传播 ==========
        std::vector<std::vector<float>> batch_predictions;
        if (use_gpu_forward()) {
            batch_predictions = forward_gpu_sequential(inputs, batch_size);
        } else {
            batch_predictions = forward_batch(inputs, batch_size, op_threads);
        }

        // === 诊断1: Raw Logits 统计（前向传播数值健康的"金标准"）===
        {
            const auto& raw = batch_predictions.back();
            if (!raw.empty()) {
                float sum = 0.0f, sum_sq = 0.0f, vmin = raw[0], vmax = raw[0];
                size_t nonzero = 0;
                for (float v : raw) {
                    sum += v; sum_sq += v * v;
                    if (v < vmin) vmin = v;
                    if (v > vmax) vmax = v;
                    if (v != 0.0f) nonzero++;
                }
                float mean = sum / raw.size();
                float var = sum_sq / raw.size() - mean * mean;
                float std_val = std::sqrt(std::max(0.0f, var));
                if (debug::show_all_debug())
                    print(MES::_inf, "[DIAG-RAW-LOGITS] size={} mean={:.4f} std={:.4f} min={:.4f} max={:.4f} nonzero={}/{}",
                          raw.size(), mean, std_val, vmin, vmax, nonzero, raw.size());
            }
        }

        // ========== 阶段2：YOLOv8 多任务损失（CIoU + BCE + DFL）==========
        // 获取 Detect 层配置（使用官方标准权重）
        loss_config loss_cfg = loss_config::yolov8_default();
        std::vector<std::tuple<int, int, int>> detect_input_shapes;
        std::vector<int> detect_strides = {8, 16, 32};
        int detect_reg_max = 16;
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

        float current_box_weight = loss_cfg.dynamic_cfg.get_box_weight(epoch, epochs);
        float current_cls_weight = loss_cfg.assign_cfg.cls_weight;
        float current_dfl_weight = loss_cfg.assign_cfg.dfl_weight;

        if (debug::show_all_debug())
            print(MES::_inf, "[Loss Config] box_w={:.2f} cls_w={:.2f} dfl_w={:.2f} | nc={} bs={} | pos_norm=1.0 /batch_size",
                  current_box_weight, current_cls_weight, current_dfl_weight, num_classes_, batch_size);

        std::vector<aligned_vector<float>> batch_grads;
        float batch_loss = 0.0f;
        float batch_box_loss = 0.0f, batch_cls_loss = 0.0f, batch_dfl_loss = 0.0f;
        float batch_box_x_loss = 0.0f, batch_box_y_loss = 0.0f;

        if (detect_input_shapes.empty()) {
            // 回退：无 Detect 层时使用零梯度
            const size_t pred_size = batch_predictions.empty() ? 0 : batch_predictions.back().size();
            const size_t safe_size = std::min(pred_size, static_cast<size_t>(100000000));
            batch_grads.resize(batch_size);
            for (int i = 0; i < batch_size; ++i)
                batch_grads[i].resize(safe_size, 0.0f);
        } else {
            // 转换为 aligned_vector 以匹配 detect_head 接口
            std::vector<aligned_vector<float>> aligned_batch_pred;
            aligned_batch_pred.reserve(batch_predictions.size());
            for (const auto& v : batch_predictions)
                aligned_batch_pred.emplace_back(v.begin(), v.end());
            std::vector<aligned_vector<float>> aligned_targets;
            aligned_targets.reserve(targets.size());
            for (const auto& v : targets)
                aligned_targets.emplace_back(v.begin(), v.end());
            batch_loss = layers::detect_head::compute_yolov8_loss_batch_with_raw(
                aligned_batch_pred,
                detect_input_shapes,
                detect_strides,
                num_classes_,
                detect_reg_max,
                aligned_targets,
                current_box_weight,
                current_cls_weight,
                current_dfl_weight,
                batch_grads,
                loss_cfg.small_obj_cfg,
                0,
                &batch_box_loss,
                &batch_cls_loss,
                &batch_dfl_loss,
                &batch_box_x_loss,
                &batch_box_y_loss,
                loss_cfg.bce_cfg.pos_weight
            );
        }

        // 拼接为完整 batch 梯度向量
        std::vector<float> full_batch_grad;
        if (!batch_grads.empty()) {
            full_batch_grad.reserve(batch_grads.size() * batch_grads[0].size());
            for (const auto& grad : batch_grads)
                full_batch_grad.insert(full_batch_grad.end(), grad.begin(), grad.end());
        } else {
            const size_t pred_size = batch_predictions.empty() ? 0 : batch_predictions.back().size();
            const size_t safe_size = std::min(static_cast<size_t>(batch_size) * pred_size,
                                              static_cast<size_t>(100000000));
            full_batch_grad.resize(safe_size, 0.0f);
        }

        // === 诊断2: Loss 对 raw logits 的初始梯度 dL/dpred ===
        if (debug::show_all_debug()) {
            size_t nonzero = 0;
            float gsum = 0.0f, gmax = 0.0f;
            for (float g : full_batch_grad) {
                if (g != 0.0f) nonzero++;
                gsum += std::abs(g);
                if (std::abs(g) > gmax) gmax = std::abs(g);
            }
            print(MES::_inf, "[DIAG-dL/dpred] loss={:.6f} grad_size={} nonzero={}/{} sum_abs={:.4f} max_abs={:.6f}",
                  batch_loss, full_batch_grad.size(), nonzero, full_batch_grad.size(), gsum, gmax);
            // 按 scale 打印梯度统计
            size_t off = 0;
            for (size_t si = 0; si < detect_input_shapes.size(); ++si) {
                int ch = std::get<0>(detect_input_shapes[si]);
                int h = std::get<1>(detect_input_shapes[si]);
                int w = std::get<2>(detect_input_shapes[si]);
                size_t sz = static_cast<size_t>(batch_size) * ch * h * w;
                if (off + sz > full_batch_grad.size()) break;
                float s = 0.0f, mx = 0.0f; size_t nz = 0;
                for (size_t i = off; i < off + sz; ++i) {
                    s += std::abs(full_batch_grad[i]);
                    if (std::abs(full_batch_grad[i]) > mx) mx = std::abs(full_batch_grad[i]);
                    if (full_batch_grad[i] != 0.0f) nz++;
                }
                print(MES::_inf, "  scale[{}] {}x{}x{} nonzero={}/{} sum_abs={:.4f} max_abs={:.6f}",
                      si, ch, h, w, nz, sz, s, mx);
                off += sz;
            }
        }

        // 梯度裁剪（max_grad_norm_ 由 full_training_config.grad_clip_norm 控制）
        {
            float grad_norm_sq = 0.0f;
            for (float g : full_batch_grad) grad_norm_sq += g * g;
            float grad_norm = std::sqrt(grad_norm_sq);
            print(MES::_log, "[DIAG-TRAIN] epoch={} loss={:.6f} lr={:.6f} grad_norm={:.6f} clip_thresh={:.6f} grad_size={}",
                   epoch, batch_loss, learning_rate, grad_norm, max_grad_norm_, full_batch_grad.size());
            if (max_grad_norm_ > 0.0f && grad_norm > max_grad_norm_) {
                float scale = max_grad_norm_ / grad_norm;
                for (float& g : full_batch_grad) g *= scale;
                print(MES::_war, "[DIAG-TRAIN] 梯度裁剪: {:.6f} -> {:.6f} (scale={:.6f})", grad_norm, max_grad_norm_, scale);
            }
        }

        epoch_loss = batch_loss;
        result.box_loss = batch_box_loss;
        result.box_x_loss = batch_box_x_loss;
        result.box_y_loss = batch_box_y_loss;
        result.cls_loss = batch_cls_loss;
        result.dfl_loss = batch_dfl_loss;

        // ========== 阶段3：反向传播 ==========
        // GPU backward ready → sequential（单线程安全）
        // 否则 → DAG 并行
        if (use_gpu_backward()) {
            backward_sequential(full_batch_grad, batch_size);
        } else {
            backward_dag(full_batch_grad, batch_size);
        }

        // ========== 阶段4：权重更新（使用 momentum + weight_decay）==========
        // 调用 weight_update_dag：SGD + momentum + weight_decay
        // Task 10：权重更新独立第三批（上传/下载统一批尾同步）。
        // 当前 weight_update_dag 为 CPU 侧参数更新（GPU 权重缓存随 backward 末尾清理、
        // 下次 forward 懒重建），本批实际无 dispatch 时 end_batch_submit 走空批次
        // 快速路径（零开销），作为训练链三批边界中的第三批结构占位
        set_current_epoch(epoch);
        {
            auto& wu_disp = AI::network::compatible::compatible_gpu_manager::instance().get_backward_dispatcher();
            wu_disp.begin_batch();
            weight_update_dag(learning_rate);
            wu_disp.end_batch_submit();
        }

        total_loss += epoch_loss;

        auto epoch_end = std::chrono::high_resolution_clock::now();
        float epoch_sec = std::chrono::duration<float>(epoch_end - epoch_start).count();
        float avg_ms = (epoch_sec * 1000.0f) / static_cast<float>(batch_size);

        // 打印实际使用的LR（与weight_update_dag一致：step=epoch+1）
        float actual_lr = lr_scheduler_ ? lr_scheduler_->get_lr(current_epoch_, current_epoch_ + 1) : learning_rate;
        print(MES::_log, "Epoch {}/{} | Loss {:.6f} (box={:.4f} x={:.4f} y={:.4f} cls={:.4f} dfl={:.4f}) | {:.1f}s | lr {:.6f}",
              epoch + 1, epochs, epoch_loss, result.box_loss, result.box_x_loss, result.box_y_loss, result.cls_loss, result.dfl_loss,
              epoch_sec, actual_lr);
        result.loss_history.push_back(epoch_loss);

        // ========== 对拍诊断：打印第一个conv层的 weight[0] / dw / db ==========
        if (AI::network::gpu::is_gpu_cpu_debug_enabled()) {
            for (const auto& lyr : layers_) {
                if (lyr.type == layer_type::CONV) {
                    auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(lyr.layer_ptr);
                    if (!conv->weights.empty()) {
                        float w0 = conv->weights[0];
                        float dw0 = conv->dw.empty() ? 0.0f : conv->dw[0];
                        float db0 = conv->db.empty() ? 0.0f : conv->db[0];
                        print(MES::_inf, "<EPOCH_DIAG> conv weight[0]={:.8f} dw[0]={:.8f} db[0]={:.8f}",
                              w0, dw0, db0);
                    }
                    break;
                }
            }
        }
    }

    result.final_loss = result.loss_history.empty() ? 0.0f : result.loss_history.back();
    result.actual_lr = lr_scheduler_ ? lr_scheduler_->get_lr(current_epoch_, current_epoch_ + 1) : learning_rate;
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

    auto& scheduler = AI::network::core::ai_scheduler::get_instance();
    if (!scheduler.is_initialized()) {
        scheduler.init();
    }
    const int op_threads = static_cast<int>(scheduler.core_threads());

    float total_loss = 0.0f;

    loss_config loss_cfg = loss_config::yolov8_default();

    std::vector<std::tuple<int, int, int>> detect_input_shapes;
    std::vector<int> detect_strides = {8, 16, 32};
    int detect_reg_max = 16;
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

    for (int epoch = 0; epoch < epochs; ++epoch) {
        set_current_epoch(epoch_offset_ + epoch);

        // 每轮诊断：显示当前 epoch 的调度器 LR
        if (lr_scheduler_) {
            int cur = epoch_offset_ + epoch;
            float actual_lr = lr_scheduler_->get_lr(cur, cur + 1);
            print(MES::_inf, "[LR-SCHED] 调度器={} epoch={}: LR={:.6f}",
                  lr_scheduler_->name(), cur, actual_lr);
        }

        float epoch_loss = 0.0f;
        float epoch_box_loss = 0.0f, epoch_cls_loss = 0.0f, epoch_dfl_loss = 0.0f;
        float epoch_box_x_loss = 0.0f, epoch_box_y_loss = 0.0f;
        int actual_batch_count = 0;
        auto epoch_start = std::chrono::high_resolution_clock::now();
        double total_fwd_time = 0.0, total_bwd_time = 0.0;

        float current_box_weight = loss_cfg.dynamic_cfg.get_box_weight(epoch, epochs);
        float current_cls_weight = loss_cfg.assign_cfg.cls_weight;
        float current_dfl_weight = loss_cfg.assign_cfg.dfl_weight;

        if (debug::show_all_debug())
            print(MES::_inf, "[Loss Config] box_w={:.2f} cls_w={:.2f} dfl_w={:.2f} | nc={} bs={} | pos_norm=1.0 /batch_size",
                  current_box_weight, current_cls_weight, current_dfl_weight, num_classes_, batch_size);

        for (int start = 0, batch_idx = 0; start < num_samples; start += batch_size, ++batch_idx) {
            const int end = std::min(start + batch_size, num_samples);
            const int cur_bs = end - start;

            print(MES::_log, "[训练] 开始 batch_idx={} start={} cur_bs={}", batch_idx, start, cur_bs);

            print(MES::_log, "[训练] 阶段1 开始 batch_idx={}", batch_idx);
            auto fwd_start = std::chrono::high_resolution_clock::now();
            std::vector<std::vector<float>> batch_inputs(
                train_inputs.begin() + start,
                train_inputs.begin() + end);

            auto batch_predictions = forward_batch(batch_inputs, cur_bs, op_threads);
            double fwd_time = std::chrono::duration<double>(
                std::chrono::high_resolution_clock::now() - fwd_start).count();

            // === 诊断1: Raw Logits 统计 ===
            {
                const auto& raw = batch_predictions.back();
                if (!raw.empty()) {
                    float sum = 0.0f, sum_sq = 0.0f, vmin = raw[0], vmax = raw[0];
                    size_t nonzero = 0;
                    for (float v : raw) {
                        sum += v; sum_sq += v * v;
                        if (v < vmin) vmin = v;
                        if (v > vmax) vmax = v;
                        if (v != 0.0f) nonzero++;
                    }
                    float mean = sum / raw.size();
                    float var = sum_sq / raw.size() - mean * mean;
                    if (debug::show_all_debug())
                        print(MES::_inf, "[DIAG-RAW-LOGITS] size={} mean={:.4f} std={:.4f} min={:.4f} max={:.4f} nonzero={}/{}",
                              raw.size(), mean, std::sqrt(std::max(0.0f, var)), vmin, vmax, nonzero, raw.size());
                }
            }

            print(MES::_log, "[训练] 阶段2 开始 损失计算");
            const auto& final_pred = batch_predictions.back();
            const size_t pred_size = final_pred.size();

            std::vector<aligned_vector<float>> batch_grads;
            float batch_loss = 0.0f;
            float batch_box_loss = 0.0f, batch_cls_loss = 0.0f, batch_dfl_loss = 0.0f;
            float batch_box_x_loss = 0.0f, batch_box_y_loss = 0.0f;

            if (detect_input_shapes.empty()) {
                print(MES::_log, "警告：detect_input_shapes为空，跳过损失计算");
                batch_loss = 0.0f;
                const size_t MAX_GRAD_SIZE = 100000000;
                size_t safe_size = (std::min)(pred_size, static_cast<size_t>(MAX_GRAD_SIZE));
                batch_grads.resize(cur_bs);
                for (int i = 0; i < cur_bs; ++i)
                    batch_grads[i].resize(safe_size, 0.0f);
            } else {
                // 转换为 aligned_vector 以匹配 detect_head 接口
                std::vector<aligned_vector<float>> aligned_batch_pred;
                aligned_batch_pred.reserve(batch_predictions.size());
                for (const auto& v : batch_predictions)
                    aligned_batch_pred.emplace_back(v.begin(), v.end());
                std::vector<aligned_vector<float>> aligned_targets;
                aligned_targets.reserve(end - start);
                for (size_t i = start; i < end; ++i)
                    aligned_targets.emplace_back(train_targets[i].begin(), train_targets[i].end());
                batch_loss = layers::detect_head::compute_yolov8_loss_batch_with_raw(
                    aligned_batch_pred,
                    detect_input_shapes,
                    detect_strides,
                    num_classes_,
                    detect_reg_max,
                    aligned_targets,
                    current_box_weight,
                    current_cls_weight,
                    current_dfl_weight,
                    batch_grads,
                    loss_cfg.small_obj_cfg,
                    0,
                    &batch_box_loss,
                    &batch_cls_loss,
                    &batch_dfl_loss,
                    &batch_box_x_loss,
                    &batch_box_y_loss,
                    loss_cfg.bce_cfg.pos_weight
                );
            }

            aligned_vector<float> full_batch_grad;
            if (!batch_grads.empty()) {
                full_batch_grad.reserve(batch_grads.size() * batch_grads[0].size());
                for (const auto& grad : batch_grads)
                    full_batch_grad.insert(full_batch_grad.end(), grad.begin(), grad.end());
            } else {
                const size_t MAX_GRAD_SIZE = 100000000;
                size_t safe_grad_size = (std::min)(static_cast<size_t>(cur_bs) * pred_size, MAX_GRAD_SIZE);
                full_batch_grad.resize(safe_grad_size, 0.0f);
            }

            // === 诊断2: Loss 对 raw logits 的初始梯度 dL/dpred ===
            if (debug::show_all_debug()) {
                size_t nonzero = 0;
                float gsum = 0.0f, gmax = 0.0f;
                for (float g : full_batch_grad) {
                    if (g != 0.0f) nonzero++;
                    gsum += std::abs(g);
                    if (std::abs(g) > gmax) gmax = std::abs(g);
                }
                print(MES::_inf, "[DIAG-dL/dpred] loss={:.6f} grad_size={} nonzero={}/{} sum_abs={:.4f} max_abs={:.6f}",
                      batch_loss, full_batch_grad.size(), nonzero, full_batch_grad.size(), gsum, gmax);
                // 按 scale 打印梯度统计
                size_t off = 0;
                for (size_t si = 0; si < detect_input_shapes.size(); ++si) {
                    int ch = std::get<0>(detect_input_shapes[si]);
                    int h = std::get<1>(detect_input_shapes[si]);
                    int w = std::get<2>(detect_input_shapes[si]);
                    size_t sz = static_cast<size_t>(cur_bs) * ch * h * w;
                    if (off + sz > full_batch_grad.size()) break;
                    float s = 0.0f, mx = 0.0f; size_t nz = 0;
                    for (size_t i = off; i < off + sz; ++i) {
                        s += std::abs(full_batch_grad[i]);
                        if (std::abs(full_batch_grad[i]) > mx) mx = std::abs(full_batch_grad[i]);
                        if (full_batch_grad[i] != 0.0f) nz++;
                    }
                    print(MES::_inf, "  scale[{}] {}x{}x{} nonzero={}/{} sum_abs={:.4f} max_abs={:.6f}",
                          si, ch, h, w, nz, sz, s, mx);
                    off += sz;
                }
            }

            // 梯度裁剪（max_grad_norm_ 由 full_training_config.grad_clip_norm 控制）
            {
                float grad_norm_sq = 0.0f;
                for (float g : full_batch_grad) grad_norm_sq += g * g;
                float grad_norm = std::sqrt(grad_norm_sq);
                if (max_grad_norm_ > 0.0f && grad_norm > max_grad_norm_) {
                    float scale = max_grad_norm_ / grad_norm;
                    for (float& g : full_batch_grad) g *= scale;
                }
            }

            auto bwd_start = std::chrono::high_resolution_clock::now();

            if (use_gpu_backward()) {
                backward_sequential(std::vector<float>(full_batch_grad.begin(), full_batch_grad.end()), cur_bs);
            } else {
                backward_dag(std::vector<float>(full_batch_grad.begin(), full_batch_grad.end()), cur_bs);
            }

            print(MES::_log, "反向传播 完成");

            batch_predictions.clear();
            batch_predictions.shrink_to_fit();

            double bwd_time = std::chrono::duration<double>(
                std::chrono::high_resolution_clock::now() - bwd_start).count();

            // === 诊断：权重更新前后 ===
            {
                // 取第一个 conv 层的前5个权重
                for (auto& lyr : layers_) {
                    if (lyr.type == layer_type::CONV) {
                        auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(lyr.layer_ptr);
                        if (debug::show_all_debug()) print(MES::_inf, "[DIAG-WU-BEFORE] conv w[0..4]={:.6f} {:.6f} {:.6f} {:.6f} {:.6f} dw[0..4]={:.6f} {:.6f} {:.6f} {:.6f} {:.6f}",
                               conv->weights[0], conv->weights[1], conv->weights[2], conv->weights[3], conv->weights[4],
                               conv->dw[0], conv->dw[1], conv->dw[2], conv->dw[3], conv->dw[4]);
                        break;
                    }
                }
            }
            // Task 10：权重更新独立第三批（上传/下载统一批尾同步；无 dispatch 时空批次零开销）
            {
                auto& wu_disp = AI::network::compatible::compatible_gpu_manager::instance().get_backward_dispatcher();
                wu_disp.begin_batch();
                weight_update_dag(learning_rate);
                wu_disp.end_batch_submit();
            }
            {
                for (auto& lyr : layers_) {
                    if (lyr.type == layer_type::CONV) {
                        auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(lyr.layer_ptr);
                        if (debug::show_all_debug()) print(MES::_inf, "[DIAG-WU-AFTER]  conv w[0..4]={:.6f} {:.6f} {:.6f} {:.6f} {:.6f}",
                               conv->weights[0], conv->weights[1], conv->weights[2], conv->weights[3], conv->weights[4]);
                        break;
                    }
                }
            }

            // compute_yolov8_loss_batch_with_raw 已返回 per-sample 平均 loss，无需再除
            epoch_loss += batch_loss;
            epoch_box_loss += batch_box_loss;
            epoch_cls_loss += batch_cls_loss;
            epoch_dfl_loss += batch_dfl_loss;
            epoch_box_x_loss += batch_box_x_loss;
            epoch_box_y_loss += batch_box_y_loss;
            ++actual_batch_count;

            total_fwd_time += fwd_time;
            total_bwd_time += bwd_time;
            double avg_batch = (total_fwd_time + total_bwd_time) / actual_batch_count;
            double eta = avg_batch * (total_batches - actual_batch_count);
            // 使用调度器实时计算的LR（与weight_update_dag一致）
            float batch_actual_lr = lr_scheduler_ ? lr_scheduler_->get_lr(current_epoch_, current_epoch_ + 1) : learning_rate;
            if (total_batches > 1)
                print(MES::_inf, "  Batch [{:>3}/{}]  Fwd {:.2f}s  Bwd {:.2f}s  Loss {:.4f}  lr {:.6f}  ETA {:.1f}s",
                      actual_batch_count, total_batches, fwd_time, bwd_time, batch_loss, batch_actual_lr, eta);

            if (on_batch_end) {
                on_batch_end(actual_batch_count, total_batches, batch_loss);
            }
        }

        epoch_loss /= static_cast<float>(actual_batch_count);
        if (actual_batch_count > 0) {
            float inv_bc = 1.0f / static_cast<float>(actual_batch_count);
            epoch_box_loss *= inv_bc;
            epoch_cls_loss *= inv_bc;
            epoch_dfl_loss *= inv_bc;
            epoch_box_x_loss *= inv_bc;
            epoch_box_y_loss *= inv_bc;
        }
        result.box_loss = epoch_box_loss;
        result.box_x_loss = epoch_box_x_loss;
        result.box_y_loss = epoch_box_y_loss;
        result.cls_loss = epoch_cls_loss;
        result.dfl_loss = epoch_dfl_loss;
        total_loss += epoch_loss;

        auto epoch_end = std::chrono::high_resolution_clock::now();
        float epoch_sec = std::chrono::duration<float>(epoch_end - epoch_start).count();
        float avg_ms = (epoch_sec * 1000.0f) / static_cast<float>(num_samples);

        // 打印实际使用的LR（与weight_update_dag一致：step=epoch+1）
        float actual_lr = lr_scheduler_ ? lr_scheduler_->get_lr(current_epoch_, current_epoch_ + 1) : learning_rate;
        print(MES::_log, "Epoch {}/{} | Loss {:.6f} (box={:.4f} x={:.4f} y={:.4f} cls={:.4f} dfl={:.4f}) | Fwd {:.2f}s Bwd {:.2f}s | {:.1f}s | lr {:.6f}",
              epoch + 1, epochs, epoch_loss, epoch_box_loss, epoch_box_x_loss, epoch_box_y_loss, epoch_cls_loss, epoch_dfl_loss,
              total_fwd_time, total_bwd_time, epoch_sec, actual_lr);
        result.loss_history.push_back(epoch_loss);

        // ========== 对拍诊断：打印第一个conv层的 weight[0] / dw / db ==========
        if (AI::network::gpu::is_gpu_cpu_debug_enabled()) {
            for (const auto& lyr : layers_) {
                if (lyr.type == layer_type::CONV) {
                    auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(lyr.layer_ptr);
                    if (!conv->weights.empty()) {
                        float w0 = conv->weights[0];
                        float dw0 = conv->dw.empty() ? 0.0f : conv->dw[0];
                        float db0 = conv->db.empty() ? 0.0f : conv->db[0];
                        print(MES::_inf, "<EPOCH_DIAG> conv weight[0]={:.8f} dw[0]={:.8f} db[0]={:.8f}",
                              w0, dw0, db0);
                    }
                    break;
                }
            }
        }

        // ========== 验证（采集 raw feature map + 实际 YOLOv8 loss）==========
        float val_loss = -1.0f;
        if (!val_inputs.empty() && !val_targets.empty()) {
            val_loss = 0.0f;
            bool prev_training = training_;
            training_ = true;

            const int val_batch_size = std::min(static_cast<int>(val_inputs.size()), batch_size);
            float total_val_loss = 0.0f;
            int val_batch_count = 0;
            for (int vstart = 0; vstart < static_cast<int>(val_inputs.size()); vstart += val_batch_size) {
                int vend = std::min(vstart + val_batch_size, static_cast<int>(val_inputs.size()));
                int vcur_bs = vend - vstart;

                std::vector<std::vector<float>> val_batch_inputs(
                    val_inputs.begin() + vstart, val_inputs.begin() + vend);
                std::vector<std::vector<float>> val_batch_targets(
                    val_targets.begin() + vstart, val_targets.begin() + vend);

                auto val_predictions = forward_batch(val_batch_inputs, vcur_bs, op_threads);

                // DIAG: 验证前向输出形状
                if (vstart == 0) {
                    for (size_t pi = 0; pi < val_predictions.size(); ++pi) {
                        print(MES::_inf, "  [DIAG-VAL-FWD] sample{}: pred_size={} targets_size={}",
                              pi, val_predictions[pi].size(), val_batch_targets.size());
                    }
                }

                std::vector<aligned_vector<float>> val_grads;
                // 转换 forward_batch 输出为 aligned_vector
                std::vector<aligned_vector<float>> aligned_val_pred;
                aligned_val_pred.reserve(val_predictions.size());
                for (const auto& v : val_predictions)
                    aligned_val_pred.emplace_back(v.begin(), v.end());
                std::vector<aligned_vector<float>> aligned_val_targets;
                aligned_val_targets.reserve(val_batch_targets.size());
                for (const auto& v : val_batch_targets)
                    aligned_val_targets.emplace_back(v.begin(), v.end());
                float vb_loss = layers::detect_head::compute_yolov8_loss_batch_with_raw(
                    aligned_val_pred,
                    detect_input_shapes,
                    detect_strides,
                    num_classes_,
                    detect_reg_max,
                    aligned_val_targets,
                    1.0f, 1.0f, 1.0f,
                    val_grads,
                    loss_cfg.small_obj_cfg,
                    0, nullptr, nullptr, nullptr, nullptr, nullptr,
                    loss_cfg.bce_cfg.pos_weight
                );
                total_val_loss += vb_loss;
                ++val_batch_count;
                // DIAG: 验证 loss 详情
                if (vstart == 0) {
                    print(MES::_inf, "  [DIAG-VAL-LOSS] batch_loss={:.6f} targets_per_sample={:.1f}",
                          vb_loss, static_cast<float>(val_batch_targets.size()) / vcur_bs);
                }
            }
            training_ = prev_training;

            if (val_batch_count > 0) {
                val_loss = total_val_loss / static_cast<float>(val_batch_count);
            }
            print(MES::_inf, "  验证 loss: {:.6f} ({} 张)", val_loss, val_inputs.size());

            // DIAG: 推理模式验证输出节点 — 确认取的是 detect head 输出
            {
                training_ = false;
                auto inf_preds = forward_batch(
                    std::vector<std::vector<float>>(val_inputs.begin(),
                        val_inputs.begin() + std::min(2, static_cast<int>(val_inputs.size()))),
                    std::min(2, static_cast<int>(val_inputs.size())), op_threads);
                training_ = prev_training;
                for (size_t pi = 0; pi < inf_preds.size(); ++pi) {
                    print(MES::_inf, "  [DIAG-VAL-INF] sample{}: output_size={} (expect detections, not feature map)",
                          pi, inf_preds[pi].size());
                }
            }
        }

        if (on_epoch_end) {
            on_epoch_end(epoch, epoch_loss, val_loss >= 0 ? val_loss : epoch_loss);
        }
        result.epochs_completed = epoch + 1;
    }

    result.final_loss = result.loss_history.empty() ? 0.0f : result.loss_history.back();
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

        // 转换输入为 aligned_vector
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
        // 根据文件扩展名路由到对应保存格式
        auto ext = std::filesystem::path(path).extension().string();

        if (ext == ".pt") {
            // PyTorch格式：保存权重+元数据
            return save_pytorch(path);
        } else {
            // JSON 主文件 + 伴生二进制权重文件（配合 model_serializer 二进制保留函数）
            // json 保存：元数据 + 网络结构 config + 权重文件引用（轻量、可读）
            // 权重保存：model_serializer::save_weights_binary → 伴生 .weights.bin（高效，特化展平权重）
            std::filesystem::path p(path);
            std::string weights_file = p.stem().string() + ".weights.bin";
            std::filesystem::path weights_path = p.has_parent_path()
                ? (p.parent_path() / weights_file) : std::filesystem::path(weights_file);

            // 1. 二进制权重（AI 模块原生 model_serializer 改造版）
            auto params = get_parameters();
            auto wres = AI::network::api::model_serializer::save_weights_binary(
                weights_path.string(), params.data(), params.size());
            if (!wres.ok()) {
                return AI::network::result<void>::failure(
                    AI::network::network_error::file_write_error,
                    "保存权重文件失败: " + weights_path.string());
            }

            // 2. JSON 主文件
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
            j["parameter_count"] = params.size();
            j["weights_file"] = weights_file;   // 伴生二进制权重文件引用
            j["config"] = model_config_to_json(config_);

            ofs << j.dump(2);
            ofs.close();

            return AI::network::result<void>::success();
        }
    } catch (const std::exception& e) {
        return AI::network::result<void>::failure(
            AI::network::network_error::file_write_error, "保存失败: " + std::string(e.what()));
    }
}

inline AI::network::result<void> yolov8_network::save_pytorch(const std::string& path) {
    try {
        // 收集所有层的权重参数（先存局部变量：避免两次 get_parameters() 得到不同临时容器的迭代器）
        std::vector<float> all_params = get_parameters();
        const aligned_vector<float> aligned_params(all_params.begin(), all_params.end());

        // 构建元数据JSON
        nlohmann::json metadata;
        metadata["type"] = "yolov8";
        metadata["num_classes"] = num_classes_;
        metadata["input_height"] = input_height_;
        metadata["input_width"] = input_width_;
        metadata["num_layers"] = layers_.size();
        metadata["parameter_count"] = all_params.size();
        // 网络结构（YOLOv8 特化字段）：保存后加载时无需外部 YAML 即可重建网络
        metadata["config"] = model_config_to_json(config_);

        // 写入.pt文件（二进制格式）
        std::ofstream ofs(path, std::ios::binary);
        if (!ofs.is_open()) {
            return AI::network::result<void>::failure(
                AI::network::network_error::file_write_error, "无法打开文件: " + path);
        }

        // 写入魔数
        const char magic[] = "YOLOV8PT";
        ofs.write(magic, 8);

        // 写入元数据长度
        std::string meta_str = metadata.dump();
        uint64_t meta_len = meta_str.size();
        ofs.write(reinterpret_cast<const char*>(&meta_len), sizeof(meta_len));

        // 写入元数据
        ofs.write(meta_str.c_str(), meta_len);

        // 写入参数数据
        uint64_t param_count = aligned_params.size();
        ofs.write(reinterpret_cast<const char*>(&param_count), sizeof(param_count));
        ofs.write(reinterpret_cast<const char*>(aligned_params.data()),
                  aligned_params.size() * sizeof(float));

        ofs.close();
        return AI::network::result<void>::success();
    } catch (const std::exception& e) {
        return AI::network::result<void>::failure(
            AI::network::network_error::file_write_error,
            "保存失败: " + std::string(e.what()));
    }
}

inline AI::network::result<void> yolov8_network::load(const std::string& path) {
    try {
        // 根据文件扩展名路由到对应加载格式
        auto ext = std::filesystem::path(path).extension().string();

        if (ext == ".pt") {
            return load_pytorch(path);
        } else {
            // JSON格式加载（保持向后兼容）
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

            num_classes_ = j.value("num_classes", 80);
            input_height_ = j.value("input_height", 640);
            input_width_ = j.value("input_width", 640);

            // 新版自包含 JSON：含网络结构 config + 伴生二进制权重 → 就地重建并加载
            if (j.contains("config")) {
                auto cfg = model_config_from_json(j["config"]);
                auto rebuild = init_from_config(cfg, input_height_, input_width_);
                if (!rebuild.ok()) {
                    return AI::network::result<void>::failure(
                        AI::network::network_error::invalid_dimension,
                        "从 JSON config 重建网络失败");
                }
                // 从伴生二进制权重文件加载（AI 模块原生 model_serializer 改造版）
                if (j.contains("weights_file")) {
                    std::string weights_file = j["weights_file"].get<std::string>();
                    auto weights_path = std::filesystem::path(path).parent_path() / weights_file;
                    std::vector<float> params;
                    auto wres = AI::network::api::model_serializer::load_weights_binary(
                        weights_path.string(), params);
                    if (!wres.ok()) {
                        return AI::network::result<void>::failure(
                            AI::network::network_error::file_not_found,
                            "加载权重文件失败: " + weights_path.string());
                    }
                    set_parameters(params);
                }
            }
            // 旧版 JSON：仅元数据，保持向后兼容（网络结构需外部构建）

            return AI::network::result<void>::success();
        }
    } catch (const std::exception& e) {
        return AI::network::result<void>::failure(
            AI::network::network_error::file_not_found, "加载失败: " + std::string(e.what()));
    }
}

inline AI::network::result<void> yolov8_network::load_pytorch(const std::string& path) {
    try {
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs.is_open()) {
            return AI::network::result<void>::failure(
                AI::network::network_error::file_not_found, "无法打开文件: " + path);
        }

        // 读取魔数
        char magic[8];
        ifs.read(magic, 8);
        if (std::string(magic, 8) != "YOLOV8PT") {
            return AI::network::result<void>::failure(
                AI::network::network_error::invalid_dimension, "不是有效的YOLOv8 .pt文件");
        }

        // 读取元数据长度
        uint64_t meta_len = 0;
        ifs.read(reinterpret_cast<char*>(&meta_len), sizeof(meta_len));

        // 读取元数据
        std::string meta_str(meta_len, '\0');
        ifs.read(&meta_str[0], meta_len);
        nlohmann::json metadata = nlohmann::json::parse(meta_str);

        // 验证类型
        if (metadata["type"] != "yolov8") {
            return AI::network::result<void>::failure(
                AI::network::network_error::invalid_dimension, "不是YOLOv8模型");
        }

        // 读取元数据字段
        num_classes_ = metadata.value("num_classes", 80);
        input_height_ = metadata.value("input_height", 640);
        input_width_ = metadata.value("input_width", 640);

        // 新版自包含 .pt：含网络结构 config → 网络未构建时直接就地重建（无需外部 YAML）
        if (layers_.empty() && metadata.contains("config")) {
            auto cfg = model_config_from_json(metadata["config"]);
            auto rebuild = init_from_config(cfg, input_height_, input_width_);
            if (!rebuild.ok()) {
                return AI::network::result<void>::failure(
                    AI::network::network_error::invalid_dimension,
                    "从 .pt config 重建网络失败");
            }
            print(MES::_inf, "  已从 .pt 内嵌 config 重建网络: {} 层", layers_.size());
        }

        // 读取参数数量
        uint64_t param_count = 0;
        ifs.read(reinterpret_cast<char*>(&param_count), sizeof(param_count));

        // 如果网络层已构建，读取并设置权重
        if (!layers_.empty()) {
            std::vector<float> params(param_count);
            ifs.read(reinterpret_cast<char*>(params.data()), param_count * sizeof(float));
            set_parameters(params);
            print(MES::_inf, "  已加载 {} 个参数", param_count);
        } else {
            // 网络层未构建，跳过权重数据（需要先调用 build_from_config）
            print(MES::_war, "  网络层未构建，跳过权重加载（请先构建网络结构）");
        }

        ifs.close();

        return AI::network::result<void>::success();
    } catch (const std::exception& e) {
        return AI::network::result<void>::failure(
            AI::network::network_error::file_not_found, "加载失败: " + std::string(e.what()));
    }
}

inline std::vector<float> yolov8_network::get_parameters() const {
    aligned_vector<float> params;
    params.reserve(get_parameter_count());
    for (const auto& layer : layers_) {
        switch (layer.type) {
            case layer_type::CONV: {
                auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(layer.layer_ptr);
                params.insert(params.end(), conv->weights.begin(), conv->weights.end());
                params.insert(params.end(), conv->bias.begin(), conv->bias.end());
                break;
            }
            case layer_type::C2F: {
                auto c2f = std::static_pointer_cast<layers::c2f_layer>(layer.layer_ptr);
                c2f->collect_parameters(params);
                break;
            }
            case layer_type::SPPF: {
                auto sppf = std::static_pointer_cast<layers::sppf_layer>(layer.layer_ptr);
                sppf->collect_parameters(params);
                break;
            }
            case layer_type::DETECT: {
                auto detect = std::static_pointer_cast<AI::network::layers::detect_head>(layer.layer_ptr);
                detect->collect_parameters(params);
                break;
            }
            default:
                break;
        }
    }
    return std::vector<float>(params.begin(), params.end());
}

inline void yolov8_network::set_parameters(const std::vector<float>& params) {
    // 转换为 aligned_vector 以匹配层接口
    const aligned_vector<float> aligned_params(params.begin(), params.end());
    size_t offset = 0;
    for (const auto& layer : layers_) {
        switch (layer.type) {
            case layer_type::CONV: {
                auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(layer.layer_ptr);
                auto copy = [&](aligned_vector<float>& dst, size_t n) {
                    if (offset + n > aligned_params.size()) {
                        print(MES::_err, "<yolov8_network> set_parameters 越界");
                        return;
                    }
                    dst.assign(aligned_params.begin() + offset, aligned_params.begin() + offset + n);
                    offset += n;
                };
                copy(conv->weights, conv->weights.size());
                copy(conv->bias, conv->bias.size());
                break;
            }
            case layer_type::C2F: {
                auto c2f = std::static_pointer_cast<layers::c2f_layer>(layer.layer_ptr);
                c2f->load_parameters(aligned_params, offset);
                break;
            }
            case layer_type::SPPF: {
                auto sppf = std::static_pointer_cast<layers::sppf_layer>(layer.layer_ptr);
                sppf->load_parameters(aligned_params, offset);
                break;
            }
            case layer_type::DETECT: {
                auto detect = std::static_pointer_cast<AI::network::layers::detect_head>(layer.layer_ptr);
                detect->load_parameters(aligned_params, offset);
                break;
            }
            default:
                break;
        }
    }
    if (offset != aligned_params.size()) {
        print(MES::_war, "<yolov8_network> set_parameters 参数未完全使用: offset={}, params.size={}", offset, aligned_params.size());
    }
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
                auto c2f = std::static_pointer_cast<layers::c2f_layer>(layer.layer_ptr);
                count += c2f->get_param_count();
                break;
            }
            case layer_type::SPPF: {
                auto sppf = std::static_pointer_cast<layers::sppf_layer>(layer.layer_ptr);
                count += sppf->get_param_count();
                break;
            }
            case layer_type::DETECT: {
                auto detect = std::static_pointer_cast<AI::network::layers::detect_head>(layer.layer_ptr);
                count += detect->get_total_param_count();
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

// [临时诊断] RHI 缓冲池统计摘要（定位显存泄漏用；融合进训练每 epoch 健康输出，
// 走 rhi::buffer_pool 抽象虚接口，后端无关；无池后端返回空串，调用处自动省略）
inline std::string rhi_pool_stats_summary() {
    auto& gpu_mgr = AI::network::compatible::compatible_gpu_manager::instance();
    auto pool = gpu_mgr.get_backend().get_buffer_pool();
    return pool ? pool->stats_summary() : std::string{};
}

} // namespace compatible
} // namespace network
} // namespace AI
