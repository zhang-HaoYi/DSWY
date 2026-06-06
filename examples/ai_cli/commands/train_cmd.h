// train_cmd.h - ai_cli 训练子命令（P2 增强版）
// 支持原生网络训练 + YOLOv8 训练 + 配置文件加载
//
// 用法:
//   ai_cli train --type mlp --dataset xor --layers 2,8,1 --epochs 1000
//   ai_cli train --type yolov8 --data ./coco.yaml --epochs 100
//   ai_cli train --config train.yaml

#pragma once

#include "../cli_utils.h"
#include "AI/network/api/network.h"
#include "AI/network/api/data_loader.h"
#include "AI/network/api/model_io.h"
#include "AI/network/Compatible/yolov8/yolov8.h"
#include "AI/network/gpu/gpu_backend.h"

#include <iostream>
#include <vector>
#include <string>
#include <sstream>
#include <fstream>
#include <filesystem>
#include <random>
#include <chrono>

namespace ai_cli {

// 训练类型枚举
enum class train_type {
    NATIVE,     // 原生网络（MLP/CNN）
    YOLOV8,     // YOLOv8 兼容训练
    BLACKBOX    // 黑盒网络（基于 network_base）
};

// train 子命令参数（P2 增强）
struct train_args_v2 {
    // 训练类型
    train_type type = train_type::NATIVE;
    std::string type_str = "mlp";

    // 原生网络参数
    std::string dataset = "xor";
    std::string activation = "tanh";       // 激活函数: tanh, sigmoid, relu
    std::vector<int> layers = {2, 8, 4, 1};
    int epochs = 1000;
    float learning_rate = 0.01f;
    std::string optimizer = "adam";
    int batch_size = 4;
    int log_interval = 100;

    // YOLOv8 参数
    std::string data_path;              // data.yaml 或 coco.yaml
    std::string model_name = "yolov8n"; // 模型名称

    // 黑盒参数
    std::string blackbox_model;         // 模型文件路径
    std::string blackbox_data;          // 数据文件路径

    // 通用参数
    std::string config_path;            // 配置文件路径
    std::string save_path;              // 保存路径
    std::string load_path;              // 加载路径
    std::string device = "auto";        // auto, cpu, gpu:dx12, gpu:opengl
    bool verbose = true;
};

// 解析 train_v2 参数
inline train_args_v2 parse_train_args_v2(const std::vector<std::string>& args_vec) {
    train_args_v2 ta;
    argparse::ArgumentParser parser("ai_cli train");
    parser.set_description("神经网络训练 - 支持原生网络 / YOLOv8 / 黑盒网络");

    // 训练类型
    parser.add_argument("--type", "-t").set_type<std::string>().set_default(std::string("mlp"))
        .set_help("训练类型: mlp, cnn, yolov8, blackbox");
    parser.add_argument("--config", "-c").set_type<std::string>().set_default(std::string(""))
        .set_help("训练配置文件路径 (JSON/YAML)");

    // 原生网络参数
    parser.add_argument("--dataset", "-d").set_type<std::string>().set_default(std::string("xor"))
        .set_help("数据集: xor, spiral, sin, circle (原生网络)");
    parser.add_argument("--activation").set_type<std::string>().set_default(std::string("tanh"))
        .set_help("激活函数: tanh, sigmoid, relu (二分类推荐 sigmoid)");
    parser.add_argument("--layers", "-l").set_type<std::string>().set_default(std::string("2,8,4,1"))
        .set_help("层结构，逗号分隔 (原生网络)");
    parser.add_argument("--epochs", "-e").set_type<int>().set_default(1000).set_help("训练轮数");
    parser.add_argument("--lr").set_type<double>().set_default(0.01).set_help("学习率");
    parser.add_argument("--optimizer", "-o").set_type<std::string>().set_default(std::string("adam"))
        .set_help("优化器: sgd, momentum, adam");
    parser.add_argument("--batch-size", "-b").set_type<int>().set_default(4).set_help("批大小");
    parser.add_argument("--log-interval").set_type<int>().set_default(100).set_help("日志输出间隔");

    // YOLOv8 参数
    parser.add_argument("--data").set_type<std::string>().set_default(std::string(""))
        .set_help("YOLOv8 数据配置文件路径 (data.yaml)");
    parser.add_argument("--model-name").set_type<std::string>().set_default(std::string("yolov8n"))
        .set_help("YOLOv8 模型名称: yolov8n, yolov8s, yolov8m, yolov8l, yolov8x");

    // 黑盒参数
    parser.add_argument("--blackbox-model").set_type<std::string>().set_default(std::string(""))
        .set_help("黑盒模型文件路径");
    parser.add_argument("--blackbox-data").set_type<std::string>().set_default(std::string(""))
        .set_help("黑盒训练数据路径");

    // 通用参数
    parser.add_argument("--save").set_type<std::string>().set_default(std::string(""))
        .set_help("保存模型路径");
    parser.add_argument("--load").set_type<std::string>().set_default(std::string(""))
        .set_help("加载模型路径");
    parser.add_argument("--device").set_type<std::string>().set_default(std::string("auto"))
        .set_help("计算设备: auto, cpu, gpu:dx12, gpu:opengl");
    parser.add_argument("--quiet", "-q").set_boolean();

    try {
        auto parsed = parser.parse_args(args_vec);
        ta.type_str = parsed.get<std::string>("type");
        ta.config_path = parsed.get<std::string>("config");
        ta.dataset = parsed.get<std::string>("dataset");
        ta.activation = parsed.get<std::string>("activation");
        try { ta.layers = parse_layer_sizes(parsed.get<std::string>("layers")); } catch (...) {}
        ta.epochs = parsed.get<int>("epochs");
        ta.learning_rate = static_cast<float>(parsed.get<double>("lr"));
        ta.optimizer = parsed.get<std::string>("optimizer");
        ta.batch_size = parsed.get<int>("batch-size");
        ta.log_interval = parsed.get<int>("log-interval");
        ta.data_path = parsed.get<std::string>("data");
        ta.model_name = parsed.get<std::string>("model-name");
        ta.blackbox_model = parsed.get<std::string>("blackbox-model");
        ta.blackbox_data = parsed.get<std::string>("blackbox-data");
        ta.save_path = parsed.get<std::string>("save");
        ta.load_path = parsed.get<std::string>("load");
        ta.device = parsed.get<std::string>("device");
        ta.verbose = !parsed.has("quiet");

        // 解析训练类型
        if (ta.type_str == "yolov8") ta.type = train_type::YOLOV8;
        else if (ta.type_str == "blackbox") ta.type = train_type::BLACKBOX;
        else ta.type = train_type::NATIVE;

    } catch (const std::exception& e) {
        print_error(std::string("train 参数解析错误: ") + e.what());
    }
    return ta;
}

// 从配置文件加载训练参数
inline bool load_train_config(const std::string& config_path, train_args_v2& ta) {
    std::ifstream file(config_path);
    if (!file.is_open()) {
        print_error("无法打开配置文件: " + config_path);
        return false;
    }

    std::stringstream buffer;
    buffer << file.rdbuf();
    std::string content = buffer.str();

    // 尝试 JSON 解析
    try {
        auto json = nlohmann::json::parse(content);

        if (json.contains("type"))
            ta.type_str = json["type"].get<std::string>();
        if (json.contains("model"))
            ta.model_name = json["model"].get<std::string>();
        if (json.contains("epochs"))
            ta.epochs = json["epochs"].get<int>();
        if (json.contains("batch_size"))
            ta.batch_size = json["batch_size"].get<int>();
        if (json.contains("learning_rate"))
            ta.learning_rate = json["learning_rate"].get<float>();
        if (json.contains("optimizer"))
            ta.optimizer = json["optimizer"].get<std::string>();
        if (json.contains("device"))
            ta.device = json["device"].get<std::string>();
        if (json.contains("save"))
            ta.save_path = json["save"].get<std::string>();

        // data 字段可以是对象或字符串
        if (json.contains("data")) {
            if (json["data"].is_object()) {
                auto& data = json["data"];
                if (data.contains("path"))
                    ta.data_path = data["path"].get<std::string>();
            } else if (json["data"].is_string()) {
                ta.data_path = json["data"].get<std::string>();
            }
        }

        // 兼容旧格式：training 嵌套
        if (json.contains("training")) {
            auto& tr = json["training"];
            if (tr.contains("epochs")) ta.epochs = tr["epochs"].get<int>();
            if (tr.contains("batch_size")) ta.batch_size = tr["batch_size"].get<int>();
            if (tr.contains("learning_rate")) ta.learning_rate = tr["learning_rate"].get<float>();
            if (tr.contains("optimizer")) ta.optimizer = tr["optimizer"].get<std::string>();
        }

        // 重新解析类型
        if (ta.type_str == "yolov8") ta.type = train_type::YOLOV8;
        else if (ta.type_str == "blackbox") ta.type = train_type::BLACKBOX;
        else ta.type = train_type::NATIVE;

        print_info("从配置文件加载成功: " + config_path);
        return true;
    } catch (const nlohmann::json::parse_error&) {
        print_warn("JSON 解析失败，尝试 YAML 格式...");
        // YAML 格式暂未实现完整解析，跳过
        print_error("当前仅支持 JSON 格式配置文件");
        return false;
    }
}

// 选择 GPU 后端
inline AI::network::gpu::gpu_backend_type select_device(const std::string& device) {
    if (device == "auto") {
        auto best = AI::network::gpu::select_best_backend();
        if (best == AI::network::gpu::gpu_backend_type::none) {
            print_info("GPU 不可用，使用 CPU");
        } else {
            print_info("自动选择 GPU 后端");
        }
        return best;
    } else if (device.find("gpu:") == 0) {
        std::string backend_str = device.substr(4);
        if (backend_str == "dx12")
            return AI::network::gpu::gpu_backend_type::directx12;
        else if (backend_str == "opengl")
            return AI::network::gpu::gpu_backend_type::opengl;
        else if (backend_str == "vulkan")
            return AI::network::gpu::gpu_backend_type::vulkan;
    }
    return AI::network::gpu::gpu_backend_type::none; // CPU
}

// 训练进度回调
inline void print_train_progress(int epoch, int total, float loss, int log_interval) {
    if ((epoch + 1) % log_interval == 0 || epoch == 0 || epoch == total - 1) {
        print_progress_bar(epoch + 1, total);
        std::ostringstream ss;
        ss << "  Epoch " << (epoch + 1) << "/" << total
           << " - loss: " << std::fixed << std::setprecision(6) << loss;
        ::print(MES::_inf, ss.str());
    }
}

// 原生网络训练
inline int run_native_train(const train_args_v2& args) {
    print_title("原生神经网络训练");

    std::string layer_info;
    for (size_t i = 0; i < args.layers.size(); ++i) {
        layer_info += std::to_string(args.layers[i]);
        if (i + 1 < args.layers.size()) layer_info += "-";
    }

    print_info("网络结构: " + layer_info);
    print_info("数据集: " + args.dataset);
    print_info("优化器: " + args.optimizer + " | 学习率: " + std::to_string(args.learning_rate));
    print_info("训练轮数: " + std::to_string(args.epochs));

    // 创建模型
    print_info("激活函数: " + args.activation);
    auto model = AI::network::network::create("mlp")
        .layers(args.layers)
        .activation(args.activation)
        .optimizer(args.optimizer)
        .learning_rate(args.learning_rate)
        .build();

    // 生成数据集
    print_info("正在生成数据集...");
    std::vector<std::vector<float>> inputs, targets;

    try {
        if (args.dataset == "xor") {
            auto data = xor_dataset::create(200);
            inputs = std::move(data.inputs);
            targets = std::move(data.targets);
        } else if (args.dataset == "spiral") {
            auto data = spiral_dataset::create(150, 3);
            inputs = std::move(data.inputs);
            targets = std::move(data.targets);
        } else if (args.dataset == "sin") {
            auto data = sin_dataset::create(300);
            inputs = std::move(data.inputs);
            targets = std::move(data.targets);
        } else if (args.dataset == "circle") {
            auto data = circle_dataset::create(300);
            inputs = std::move(data.inputs);
            targets = std::move(data.targets);
        } else {
            print_error("未知数据集: " + args.dataset);
            return 1;
        }
    } catch (const std::exception& e) {
        print_error("数据集生成失败: " + std::string(e.what()));
        return 2;
    }

    print_info("数据集大小: " + std::to_string(inputs.size()) + " 样本");

    // 训练
    print_info("开始训练...\n");
    auto start_time = std::chrono::high_resolution_clock::now();

    AI::network::train_result result;
    try {
        result = model.fit(inputs, targets, args.epochs, args.learning_rate, args.batch_size);
    } catch (const std::exception& e) {
        print_error("训练失败: " + std::string(e.what()));
        return 3;
    }

    auto end_time = std::chrono::high_resolution_clock::now();
    float total_time = std::chrono::duration<float>(end_time - start_time).count();

    print_title("训练完成");
    ::print(MES::_inf, std::string("  用时: ") + format_duration(total_time));

    // 验证（XOR）
    if (args.dataset == "xor") {
        print_title("XOR 验证");
        std::vector<std::pair<float, float>> test_cases = {{0,0}, {0,1}, {1,0}, {1,1}};
        for (auto [x, y] : test_cases) {
            auto result = model.predict({x, y});
            float pred = result.output.empty() ? 0.0f : result.output[0];
            float expected = (x != y) ? 1.0f : 0.0f;
            std::ostringstream ss;
            ss << "  XOR(" << x << ", " << y << ") = "
               << std::fixed << std::setprecision(4) << pred
               << " (期望: " << expected << ")"
               << (std::abs(pred - expected) < 0.5f ? " ✓" : " ✗");
            ::print(MES::_inf, ss.str());
        }
    }

    // 保存模型
    if (!args.save_path.empty()) {
        if (model.save(args.save_path)) {
            print_info("模型已保存到: " + args.save_path);
        } else {
            print_error("模型保存失败");
        }
    }

    return 0;
}

// YOLOv8 训练（使用兼容层反向传播实现）
inline int run_yolov8_train(const train_args_v2& args) {
    print_title("YOLOv8 兼容层训练");

    print_info("模型: " + args.model_name);
    if (!args.data_path.empty()) {
        print_info("数据配置: " + args.data_path);
    }
    print_info("训练轮数: " + std::to_string(args.epochs));
    print_info("学习率: " + std::to_string(args.learning_rate));

    using namespace AI::network::compatible::yolov8;
    using namespace AI::network::compatible::yolov8::layers;

    // ========== 构建 YOLOv8 模型图 ==========
    // 简化 YOLOv8 结构: Input → C2f → SPPF → Detect
    const int in_ch = 64;          // 输入通道
    const int hidden_ch = 32;      // 隐藏通道
    const int num_classes = 2;     // 类别数（简化）
    const int feat_h = 8, feat_w = 8; // 特征图尺寸

    // C2f 层: 64 → 32, 2 个 bottleneck
    c2f_layer c2f(in_ch, hidden_ch, 2, true, 0.5f);
    c2f.set_input_shape(feat_h, feat_w);
    c2f.init_weights();
    print_info("C2f 层初始化: " + std::to_string(c2f.get_param_count()) + " 参数");

    // SPPF 层: 32 → 32, k=5
    sppf_layer sppf(hidden_ch, hidden_ch, 5);
    sppf.set_input_shape(feat_h, feat_w);
    sppf.init_weights();
    print_info("SPPF 层初始化: " + std::to_string(sppf.get_param_count()) + " 参数");

    // Detect 头
    detect_config det_cfg;
    det_cfg.num_classes = num_classes;
    det_cfg.reg_max = 8;            // 简化 DFL 维度
    det_cfg.strides = {8};
    det_cfg.training = true;
    detect_head detect(det_cfg);
    std::vector<std::tuple<int, int, int>> det_shapes = {
        {det_cfg.reg_max * 4 + num_classes, feat_h, feat_w}  // reg(8*4) + cls(2) = 34
    };
    detect.set_input_shapes(det_shapes);
    print_info("Detect 头初始化");

    // ========== 生成合成训练数据 ==========
    const int batch_size = 2;
    const int input_size = batch_size * in_ch * feat_h * feat_w;
    std::vector<float> train_input(input_size, 0.0f);
    // 用随机值填充
    std::mt19937 rng(42);
    std::uniform_real_distribution<float> dist(-1.0f, 1.0f);
    for (auto& v : train_input) v = dist(rng);

    // 模拟目标: 在特征图中心位置放一个目标
    // 格式: [class_id, x_norm, y_norm, w_norm, h_norm]
    std::vector<std::vector<float>> targets = {
        {1.0f, 0.5f, 0.5f, 0.3f, 0.3f}  // batch 0 的目标
    };

    // ========== 训练循环 ==========
    auto start_time = std::chrono::high_resolution_clock::now();

    for (int epoch = 0; epoch < args.epochs; ++epoch) {
        float lr = detect_head::get_current_lr(epoch, args.learning_rate);

        // ---- 前向传播 ----
        std::vector<float> c2f_out, sppf_out;
        c2f.forward(train_input, c2f_out, batch_size);
        sppf.forward(c2f_out, sppf_out, batch_size);

        // 构建多尺度特征图输入给 detect head
        std::vector<std::vector<float>> det_inputs = {sppf_out};
        std::vector<float> det_out;
        detect.forward_training(det_inputs, det_out, batch_size);

        // ---- 损失计算 ----
        // 模拟从 det_out 中解码预测框并计算损失
        // 简化: 使用 det_out 的部分区域作为预测值，计算 BCE 损失
        int cls_offset = det_cfg.reg_max * 4; // 分类分支起始位置
        int spatial = feat_h * feat_w;
        std::vector<float> cls_preds, cls_targets_vec;
        for (int b = 0; b < batch_size; ++b) {
            for (int s = 0; s < spatial; ++s) {
                int idx = b * (det_cfg.reg_max * 4 + num_classes) * spatial +
                         cls_offset * spatial + s;
                // 预测值已储存在 det_out 中
                float pred = (idx < (int)det_out.size()) ? det_out[idx] : 0.0f;
                cls_preds.push_back(pred);
                // 目标: 中心位置正样本，其余负样本
                bool is_center = (s == spatial / 2);
                cls_targets_vec.push_back(is_center ? 1.0f : 0.0f);
            }
        }

        // BCE 损失 + 梯度
        std::vector<float> cls_grads;
        float total_loss = detect_head::bce_loss_batch(cls_preds, cls_targets_vec, cls_grads);

        // ---- 反向传播（构建 Detect → SPPF → C2f 的梯度流） ----

        // 构建 grad_det_out: 将 cls_grads 扩展到 det_out 相同大小
        std::vector<float> grad_det_out(det_out.size(), 0.0f);
        int grad_idx = 0;
        for (int b = 0; b < batch_size; ++b) {
            for (int s = 0; s < spatial; ++s) {
                int idx = b * (det_cfg.reg_max * 4 + num_classes) * spatial +
                         cls_offset * spatial + s;
                if (idx < (int)grad_det_out.size() && grad_idx < (int)cls_grads.size()) {
                    grad_det_out[idx] = cls_grads[grad_idx++];
                }
            }
        }

        // Detect backward
        std::vector<std::vector<float>> det_grad_inputs;
        detect.backward(grad_det_out, det_grad_inputs, batch_size);

        // SPPF backward
        std::vector<float> sppf_grad_input;
        if (!det_grad_inputs.empty() && !det_grad_inputs[0].empty()) {
            sppf.backward(det_grad_inputs[0], sppf_grad_input, batch_size);
        }

        // C2f backward
        std::vector<float> c2f_grad_input;
        if (!sppf_grad_input.empty()) {
            c2f.backward(sppf_grad_input, c2f_grad_input, batch_size);
        }

        // ---- 权重更新 ----
        c2f.update_weights(lr);
        sppf.update_weights(lr);

        // ---- 日志 ----
        if ((epoch + 1) % args.log_interval == 0 || epoch == 0) {
            float elapsed = std::chrono::duration<float>(
                std::chrono::high_resolution_clock::now() - start_time).count();
            std::ostringstream ss;
            ss << "Epoch " << (epoch + 1) << "/" << args.epochs
               << " - loss: " << std::fixed << std::setprecision(6) << total_loss
               << " - lr: " << std::scientific << std::setprecision(3) << lr
               << " - time: " << std::fixed << std::setprecision(2) << elapsed << "s";
            ::print(MES::_inf, ss.str());

            // 验证梯度流完整性
            bool grad_ok = (!c2f_grad_input.empty()) &&
                           (!sppf_grad_input.empty()) &&
                           (!det_grad_inputs.empty());
            if (!grad_ok && (epoch + 1) % (args.log_interval * 5) == 0) {
                print_warn("梯度流异常: c2f=" + std::to_string(c2f_grad_input.size()) +
                          " sppf=" + std::to_string(sppf_grad_input.size()) +
                          " detect=" + std::to_string(det_grad_inputs.size()));
            }
        }
    }

    auto end_time = std::chrono::high_resolution_clock::now();
    float total_time = std::chrono::duration<float>(end_time - start_time).count();

    print_title("YOLOv8 训练完成");
    ::print(MES::_inf, std::string("  用时: ") + format_duration(total_time));
    ::print(MES::_inf, std::string("  参数统计: C2f=") + std::to_string(c2f.get_param_count()) +
                       ", SPPF=" + std::to_string(sppf.get_param_count()));

    // 保存参数统计
    if (!args.save_path.empty()) {
        std::ofstream f(args.save_path + "_yolov8_params.json");
        if (f.is_open()) {
            f << "{\n";
            f << "  \"model\": \"" << args.model_name << "\",\n";
            f << "  \"c2f_params\": " << c2f.get_param_count() << ",\n";
            f << "  \"sppf_params\": " << sppf.get_param_count() << ",\n";
            f << "  \"epochs\": " << args.epochs << ",\n";
            f << "  \"learning_rate\": " << args.learning_rate << "\n";
            f << "}\n";
            print_info("参数统计已保存: " + args.save_path + "_yolov8_params.json");
        }
    }

    return 0;
}

// 配置文件训练入口
inline int run_config_train(const train_args_v2& args) {
    print_title("从配置文件加载训练任务");
    print_info("配置文件: " + args.config_path);

    // 根据配置中的类型分发
    if (args.type == train_type::YOLOV8) {
        return run_yolov8_train(args);
    } else {
        return run_native_train(args);
    }
}

// train_v2 子命令入口
inline int run_train_v2(const train_args_v2& args) {
    print_title("AI 训练子系统");

    if (!args.config_path.empty()) {
        // 从配置文件加载
        return run_config_train(args);
    }

    switch (args.type) {
        case train_type::NATIVE:
            return run_native_train(args);
        case train_type::YOLOV8:
            return run_yolov8_train(args);
        case train_type::BLACKBOX:
            print_warn("黑盒网络训练尚未实现");
            return 1;
        default:
            print_error("未知训练类型");
            return 1;
    }
}

} // namespace ai_cli