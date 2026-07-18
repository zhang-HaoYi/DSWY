// train_mode.h - ai_cli 神经网络训练演示子命令
// 支持 XOR/螺旋/正弦/圆形 等数据集训练演示
//
// 用法: ai_cli train [--dataset xor] [--layers 2,8,4,1] [--epochs 1000] [--lr 0.01] [--optimizer adam] [--batch-size 4]

#pragma once

#include "cli_utils.h"
#include "AI/network/api/network.h"

#include <iostream>
#include <vector>
#include <string>
#include <sstream>

namespace ai_cli {

// train 子命令参数
struct train_args {
    std::string dataset = "xor";
    std::vector<int> layers = {2, 8, 4, 1};
    int epochs = 1000;
    float learning_rate = 0.01f;
    std::string optimizer = "adam";
    int batch_size = 4;
    std::string save_path;
    std::string load_path;
    int log_interval = 100;
    bool verbose = true;
};

// 解析train参数（使用 argparse）
inline train_args parse_train_args(const std::vector<std::string>& args_vec) {
    train_args ta;
    argparse::ArgumentParser parser("ai_cli train");
    parser.set_description("神经网络训练演示 - 支持 XOR/螺旋/正弦/圆形 等数据集");
    parser.add_argument("--dataset", "-d").set_type<std::string>().set_default(std::string("xor")).set_help("数据集: xor, spiral, sin, circle");
    parser.add_argument("--layers", "-l").set_type<std::string>().set_default(std::string("2,8,4,1")).set_help("层结构，逗号分隔");
    parser.add_argument("--epochs", "-e").set_type<int>().set_default(1000).set_help("训练轮数");
    parser.add_argument("--lr").set_type<double>().set_default(0.01).set_help("学习率");
    parser.add_argument("--optimizer", "-o").set_type<std::string>().set_default(std::string("adam")).set_help("优化器: sgd, momentum, adam");
    parser.add_argument("--batch-size", "-b").set_type<int>().set_default(4).set_help("批大小");
    parser.add_argument("--save").set_type<std::string>().set_default(std::string("")).set_help("保存模型路径");
    parser.add_argument("--load").set_type<std::string>().set_default(std::string("")).set_help("加载模型路径");
    parser.add_argument("--log-interval").set_type<int>().set_default(100).set_help("日志输出间隔");
    parser.add_argument("--quiet", "-q").set_boolean();

    try {
        auto parsed = parser.parse_args(args_vec);
        ta.dataset = parsed.get<std::string>("dataset");
        try { ta.layers = parse_layer_sizes(parsed.get<std::string>("layers")); } catch (...) {}
        ta.epochs = parsed.get<int>("epochs");
        ta.learning_rate = static_cast<float>(parsed.get<double>("lr"));
        ta.optimizer = parsed.get<std::string>("optimizer");
        ta.batch_size = parsed.get<int>("batch-size");
        ta.save_path = parsed.get<std::string>("save");
        ta.load_path = parsed.get<std::string>("load");
        ta.log_interval = parsed.get<int>("log-interval");
        ta.verbose = !parsed.has("quiet");
    } catch (const std::exception& e) {
        print_error(std::string("train 参数解析错误: ") + e.what());
    }
    return ta;
}

// 训练回调
inline void print_training_progress(int epoch, int total, float loss, int log_interval) {
    if ((epoch + 1) % log_interval == 0 || epoch == 0 || epoch == total - 1) {
        float progress = static_cast<float>(epoch + 1) / total * 100.0f;
        print_progress_bar(epoch + 1, total);
        std::ostringstream ss;
        ss << "  Epoch " << (epoch + 1) << "/" << total
           << " - loss: " << std::fixed << std::setprecision(6) << loss
           << " (" << std::fixed << std::setprecision(1) << progress << "%)";
        ::print(MES::_inf, ss.str());
    }
}

// train 子命令入口
inline int run_train(const train_args& args) {
    print_title("AI 神经网络训练演示");

    // 显示配置
    std::string layer_info;
    for (size_t i = 0; i < args.layers.size(); ++i) {
        layer_info += std::to_string(args.layers[i]);
        if (i + 1 < args.layers.size()) layer_info += "-";
    }

    print_info("数据集: " + args.dataset);
    print_info("网络结构: " + layer_info);
    print_info("优化器: " + args.optimizer + " | 学习率: " + std::to_string(args.learning_rate));
    print_info("训练轮数: " + std::to_string(args.epochs) + " | 批大小: " + std::to_string(args.batch_size));

    // 加载或创建模型
    AI::network::network model = AI::network::network::create("mlp")
        .layers(args.layers)
        .activation("tanh")  // 使用 tanh 激活函数，避免梯度消失
        .optimizer(args.optimizer)
        .learning_rate(args.learning_rate)
        .build();

    // 设置训练器（启用进度条和可视化）
    AI::network::api::training_config train_config;
    train_config.epochs = args.epochs;
    train_config.learning_rate = args.learning_rate;
    train_config.batch_size = args.batch_size;
    train_config.verbose = args.verbose;
    auto trainer = std::make_unique<AI::network::api::trainer>(train_config);
    model.set_trainer(std::move(trainer));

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
            print_error("未知数据集: " + args.dataset + " (可选: xor, spiral, sin, circle)");
            return 1;
        }
    } catch (const std::exception& e) {
        print_error("数据集生成失败: " + std::string(e.what()));
        return 2;
    } catch (...) {
        print_error("数据集生成失败: 未知异常");
        return 2;
    }

    print_info("数据集大小: " + std::to_string(inputs.size()) + " 样本");

    // 训练
    print_info("开始训练...\n");
    auto start_time = std::chrono::high_resolution_clock::now();

    // 使用回调函数输出训练进度
    AI::network::train_result result;
    try {
        result = model.fit(inputs, targets, args.epochs, args.learning_rate, args.batch_size);
    } catch (const std::exception& e) {
        print_error("训练失败: " + std::string(e.what()));
        return 3;
    } catch (...) {
        print_error("训练失败: 未知异常");
        return 3;
    }

    auto end_time = std::chrono::high_resolution_clock::now();
    float total_time = std::chrono::duration<float>(end_time - start_time).count();

    // 输出训练历史
    if (args.verbose && !result.loss_history.empty()) {
        print_info("训练过程:");
        for (size_t i = 0; i < result.loss_history.size(); ++i) {
            if ((i + 1) % args.log_interval == 0 || i == 0 || i == result.loss_history.size() - 1) {
                std::ostringstream ss;
                ss << "  Epoch " << (i + 1) << "/" << result.loss_history.size()
                   << " - loss: " << std::fixed << std::setprecision(6) << result.loss_history[i];
                ::print(MES::_inf, ss.str());
            }
        }
    }

    // 最终验证
    print_title("训练完成");
    ::print(MES::_inf, std::string("  用时: ") + format_duration(total_time));
    std::ostringstream ss_avg;
    ss_avg << "  平均每轮: " << std::fixed << std::setprecision(2) << (total_time / args.epochs * 1000.0f) << " ms";
    ::print(MES::_inf, ss_avg.str());

    // 测试预测
    if (args.dataset == "xor") {
        print_title("XOR 验证");
        std::vector<std::pair<float, float>> test_cases = {{0.0f,0.0f}, {0.0f,1.0f}, {1.0f,0.0f}, {1.0f,1.0f}};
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
        if (auto r = model.save(args.save_path); r.ok()) {
            print_info("模型已保存到: " + args.save_path);
        } else {
            print_error("模型保存失败: " + r.error_string());
        }
    }

    return 0;
}

} // namespace ai_cli