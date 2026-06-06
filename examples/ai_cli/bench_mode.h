// bench_mode.h - ai_cli 性能基准测试子命令
// 测量前向/反向传播吞吐量、延迟等性能指标
//
// 用法: ai_cli bench [--layers 784,256,10] [--iterations 100] [--backend cpu] [--batch-size 32] [--warmup 10]

#pragma once

#include "cli_utils.h"
#include "AI/network/api/network.h"
#include "AI/network/core/activate.h"
#include "AI/network/core/loss.h"

#include <iostream>
#include <vector>
#include <string>
#include <chrono>
#include <random>
#include <memory>

namespace ai_cli {

// bench 子命令参数
struct bench_args {
    std::vector<int> layers = {784, 256, 10};
    int iterations = 100;
    int batch_size = 32;
    int warmup = 10;
    std::string backend = "cpu";
    bool verbose = false;
};

// 解析bench参数（使用 argparse）
inline bench_args parse_bench_args(const std::vector<std::string>& args_vec) {
    bench_args ba;
    argparse::ArgumentParser parser("ai_cli bench");
    parser.set_description("性能基准测试 - 测量前向/反向传播吞吐量");
    parser.add_argument("--layers", "-l").set_type<std::string>().set_default(std::string("784,256,10")).set_help("层结构，逗号分隔");
    parser.add_argument("--iterations", "-i").set_type<int>().set_default(100).set_help("迭代次数");
    parser.add_argument("--batch-size", "-b").set_type<int>().set_default(32).set_help("批大小");
    parser.add_argument("--warmup", "-w").set_type<int>().set_default(10).set_help("预热次数");
    parser.add_argument("--backend").set_type<std::string>().set_default(std::string("cpu")).set_help("计算后端 (cpu/gpu)");
    parser.add_argument("--verbose", "-v").set_boolean();

    try {
        auto parsed = parser.parse_args(args_vec);
        try { ba.layers = parse_layer_sizes(parsed.get<std::string>("layers")); } catch (...) {}
        ba.iterations = parsed.get<int>("iterations");
        ba.batch_size = parsed.get<int>("batch-size");
        ba.warmup = parsed.get<int>("warmup");
        ba.backend = parsed.get<std::string>("backend");
        ba.verbose = parsed.has("verbose");
    } catch (const std::exception& e) {
        print_error(std::string("bench 参数解析错误: ") + e.what());
    }
    return ba;
}

// 生成随机输入数据
inline std::vector<std::vector<float>> generate_random_data(int samples, int input_size) {
    std::vector<std::vector<float>> data;
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_real_distribution<float> dist(-1.0f, 1.0f);

    for (int i = 0; i < samples; ++i) {
        std::vector<float> sample(input_size);
        for (int j = 0; j < input_size; ++j) {
            sample[j] = dist(gen);
        }
        data.push_back(sample);
    }
    return data;
}

// bench 子命令入口
inline int run_bench(const bench_args& args) {
    print_title("AI 性能基准测试");

    if (args.layers.size() < 2) {
        print_error("层结构至少需要2层（输入+输出）");
        return 1;
    }

    int input_size = args.layers.front();
    int output_size = args.layers.back();

    std::string layer_info;
    for (size_t i = 0; i < args.layers.size(); ++i) {
        layer_info += std::to_string(args.layers[i]);
        if (i + 1 < args.layers.size()) layer_info += "-";
    }

    print_info("网络结构: " + layer_info);
    print_info("迭代次数: " + std::to_string(args.iterations));
    print_info("批大小: " + std::to_string(args.batch_size));
    print_info("计算后端: " + args.backend);

    // 创建网络
    print_info("正在创建网络...");
    auto model = AI::network::network::create("mlp")
        .layers(args.layers)
        .activation("relu")
        .optimizer("adam")
        .build();

    // 生成测试数据
    auto inputs = generate_random_data(args.batch_size, input_size);
    auto targets = generate_random_data(args.batch_size, output_size);

    // ========== 前向传播基准 ==========
    print_title("前向传播基准");

    // 预热
    for (int i = 0; i < args.warmup; ++i) {
        model.predict(inputs[0]);
    }

    std::vector<double> forward_times;
    for (int i = 0; i < args.iterations; ++i) {
        auto start = std::chrono::high_resolution_clock::now();
        for (int b = 0; b < args.batch_size; ++b) {
            model.predict(inputs[b % inputs.size()]);
        }
        auto end = std::chrono::high_resolution_clock::now();
        double ms = std::chrono::duration<double, std::milli>(end - start).count();
        forward_times.push_back(ms);
    }

    auto forward_stats = perf_stats::compute(forward_times);
    print_perf_stats("前向传播 (" + std::to_string(args.batch_size) + " 样本/批)", forward_stats);
    {
        std::ostringstream oss;
        oss << "  吞吐量: " << std::fixed << std::setprecision(2)
            << (args.batch_size * 1000.0 / forward_stats.avg) << " 样本/秒";
        ::print(MES::_log, oss.str());
    }

    // ========== 训练（前向+反向）基准 ==========
    print_title("训练基准（前向+反向传播）");

    // 预热
    for (int i = 0; i < args.warmup; ++i) {
        model.fit(inputs, targets, 1, 0.001f, args.batch_size);
    }

    std::vector<double> train_times;
    for (int i = 0; i < args.iterations; ++i) {
        auto start = std::chrono::high_resolution_clock::now();
        auto result = model.fit(inputs, targets, 1, 0.001f, args.batch_size);
        auto end = std::chrono::high_resolution_clock::now();
        double ms = std::chrono::duration<double, std::milli>(end - start).count();
        train_times.push_back(ms);

        if (args.verbose) {
            {
                std::ostringstream oss;
                oss << "  迭代 " << (i + 1) << "/" << args.iterations
                    << " - loss: " << result.final_loss;
                ::print(MES::_log, oss.str());
            }
        }
    }

    auto train_stats = perf_stats::compute(train_times);
    print_perf_stats("训练 (" + std::to_string(args.batch_size) + " 样本/批)", train_stats);

    // ========== 总参数统计 ==========
    print_title("模型统计");
    ::print(MES::_log, "  总参数: " + std::to_string(model.get_parameter_count()));
    ::print(MES::_log, "  估算内存: " + format_memory(model.get_parameter_count() * sizeof(float) * 2) + " (权重+梯度)");

    print_info("基准测试完成！");
    return 0;
}

} // namespace ai_cli