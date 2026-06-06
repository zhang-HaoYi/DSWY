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
#include <memory>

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

// 解析train参数
inline train_args parse_train_args(int argc, char* argv[], int start_idx) {
    train_args args;
    for (int i = start_idx; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--dataset" && i + 1 < argc)
            args.dataset = argv[++i];
        else if (arg == "--layers" && i + 1 < argc)
            args.layers = parse_layer_sizes(argv[++i]);
        else if (arg == "--epochs" && i + 1 < argc)
            args.epochs = std::stoi(argv[++i]);
        else if (arg == "--lr" && i + 1 < argc)
            args.learning_rate = std::stof(argv[++i]);
        else if (arg == "--optimizer" && i + 1 < argc)
            args.optimizer = argv[++i];
        else if (arg == "--batch-size" && i + 1 < argc)
            args.batch_size = std::stoi(argv[++i]);
        else if (arg == "--save" && i + 1 < argc)
            args.save_path = argv[++i];
        else if (arg == "--load" && i + 1 < argc)
            args.load_path = argv[++i];
        else if (arg == "--log-interval" && i + 1 < argc)
            args.log_interval = std::stoi(argv[++i]);
        else if (arg == "--quiet")
            args.verbose = false;
    }
    return args;
}

// 训练回调
inline void print_training_progress(int epoch, int total, float loss, int log_interval) {
    if ((epoch + 1) % log_interval == 0 || epoch == 0 || epoch == total - 1) {
        float progress = static_cast<float>(epoch + 1) / total * 100.0f;
        print_progress_bar(epoch + 1, total);
        std::cout << "  Epoch " << (epoch + 1) << "/" << total
                  << " - loss: " << std::fixed << std::setprecision(6) << loss
                  << " (" << std::fixed << std::setprecision(1) << progress << "%)" << std::endl;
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
        .activation("relu")
        .optimizer(args.optimizer)
        .learning_rate(args.learning_rate)
        .build();

    // 生成数据集
    print_info("正在生成数据集...");
    std::vector<std::vector<float>> inputs, targets;

    if (args.dataset == "xor") {
        auto data = xor_dataset::create(200);
        inputs = data.inputs;
        targets = data.targets;
    } else if (args.dataset == "spiral") {
        auto data = spiral_dataset::create(150, 3);
        inputs = data.inputs;
        targets = data.targets;
    } else if (args.dataset == "sin") {
        auto data = sin_dataset::create(300);
        inputs = data.inputs;
        targets = data.targets;
    } else if (args.dataset == "circle") {
        auto data = circle_dataset::create(300);
        inputs = data.inputs;
        targets = data.targets;
    } else {
        print_error("未知数据集: " + args.dataset + " (可选: xor, spiral, sin, circle)");
        return 1;
    }

    print_info("数据集大小: " + std::to_string(inputs.size()) + " 样本");

    // 训练
    print_info("开始训练...\n");
    auto start_time = std::chrono::high_resolution_clock::now();

    for (int epoch = 0; epoch < args.epochs; ++epoch) {
        auto result = model.fit(inputs, targets, 1, args.learning_rate, args.batch_size);

        float loss = result.final_loss;
        if (!result.loss_history.empty()) {
            loss = result.loss_history.back();
        }

        if (args.verbose) {
            print_training_progress(epoch, args.epochs, loss, args.log_interval);
        }
    }

    auto end_time = std::chrono::high_resolution_clock::now();
    float total_time = std::chrono::duration<float>(end_time - start_time).count();

    // 最终验证
    print_title("训练完成");
    std::cout << "  用时: " << format_duration(total_time) << std::endl;
    std::cout << "  平均每轮: " << std::fixed << std::setprecision(2) << (total_time / args.epochs * 1000.0f) << " ms" << std::endl;

    // 测试预测
    if (args.dataset == "xor") {
        print_title("XOR 验证");
        std::vector<std::pair<float, float>> test_cases = {{0,0}, {0,1}, {1,0}, {1,1}};
        for (auto [x, y] : test_cases) {
            auto result = model.predict({x, y});
            float pred = result.output.empty() ? 0.0f : result.output[0];
            float expected = (x != y) ? 1.0f : 0.0f;
            std::cout << "  XOR(" << x << ", " << y << ") = "
                      << std::fixed << std::setprecision(4) << pred
                      << " (期望: " << expected << ")"
                      << (std::abs(pred - expected) < 0.5f ? " ✓" : " ✗")
                      << std::endl;
        }
    }

    // 保存模型
    if (!args.save_path.empty()) {
        if (model.save(args.save_path)) {
            print_info("模型已保存到: " + args.save_path);
        } else {
            print_error("模型保存失败: " + args.save_path);
        }
    }

    return 0;
}

} // namespace ai_cli