// bench_mode.h - ai_cli 性能基准测试子命令
// 测量前向/反向传播吞吐量、延迟等性能指标
//
// 用法: ai_cli bench [--layers 784,256,10] [--iterations 100] [--backend cpu] [--batch-size 32] [--warmup 10]
//       ai_cli bench --mode gpu-backward [--channels 3] [--height 32] [--width 32]

#pragma once

#include "cli_utils.h"
#include "AI/network/api/network.h"

#include <iostream>
#include <vector>
#include <string>
#include <chrono>
#include <random>
#include <memory>
#include <sstream>
#include <iomanip>

namespace ai_cli {

// bench 子命令参数
struct bench_args {
    std::vector<int> layers = {784, 256, 10};
    int iterations = 100;
    int batch_size = 32;
    int warmup = 10;
    std::string backend = "cpu";
    std::string mode = "mlp";
    int channels = 3;
    int height = 32;
    int width = 32;
    int kernel_size = 3;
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
    parser.add_argument("--mode").set_type<std::string>().set_default(std::string("mlp")).set_help("测试模式 (mlp/gpu-backward)");
    parser.add_argument("--channels").set_type<int>().set_default(3).set_help("通道数");
    parser.add_argument("--height").set_type<int>().set_default(32).set_help("高度");
    parser.add_argument("--width").set_type<int>().set_default(32).set_help("宽度");
    parser.add_argument("--kernel-size").set_type<int>().set_default(3).set_help("卷积核大小");
    parser.add_argument("--verbose", "-v").set_boolean();

    try {
        auto parsed = parser.parse_args(args_vec);
        try { ba.layers = parse_layer_sizes(parsed.get<std::string>("layers")); } catch (...) {}
        ba.iterations = parsed.get<int>("iterations");
        ba.batch_size = parsed.get<int>("batch-size");
        ba.warmup = parsed.get<int>("warmup");
        ba.backend = parsed.get<std::string>("backend");
        ba.mode = parsed.get<std::string>("mode");
        ba.channels = parsed.get<int>("channels");
        ba.height = parsed.get<int>("height");
        ba.width = parsed.get<int>("width");
        ba.kernel_size = parsed.get<int>("kernel-size");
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

// GPU反向传播基准测试（CPU vs GPU对比）
inline int run_gpu_backward_bench(const bench_args& args) {
    print_title("GPU 反向传播基准测试 (CPU vs GPU)");

    int batch = args.batch_size;
    int C = args.channels;
    int H = args.height;
    int W = args.width;
    int K = args.kernel_size;
    int out_H = H, out_W = W;

    // 生成随机数据
    std::vector<float> input(batch * C * H * W);
    std::vector<float> weights(C * C * K * K);
    std::vector<float> grad_output(batch * C * out_H * out_W);
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_real_distribution<float> dist(-1.0f, 1.0f);
    for (auto& v : input) v = dist(gen);
    for (auto& v : weights) v = dist(gen);
    for (auto& v : grad_output) v = dist(gen);

    // ===== Conv2d Forward =====
    print_title("Conv2d Forward");
    std::vector<double> cpu_fwd_times;
    for (int i = 0; i < args.iterations; ++i) {
        auto start = std::chrono::high_resolution_clock::now();
        std::vector<float> output(batch * C * out_H * out_W, 0.0f);
        for (int b = 0; b < batch; b++) {
            for (int oc = 0; oc < C; oc++) {
                for (int oy = 0; oy < out_H; oy++) {
                    for (int ox = 0; ox < out_W; ox++) {
                        float sum = 0.0f;
                        for (int ic = 0; ic < C; ic++) {
                            for (int ky = 0; ky < K; ky++) {
                                for (int kx = 0; kx < K; kx++) {
                                    int in_y = oy + ky - K/2;
                                    int in_x = ox + kx - K/2;
                                    if (in_y >= 0 && in_y < H && in_x >= 0 && in_x < W) {
                                        int in_idx = ((b * C + ic) * H + in_y) * W + in_x;
                                        int w_idx = ((oc * C + ic) * K + ky) * K + kx;
                                        sum += input[in_idx] * weights[w_idx];
                                    }
                                }
                            }
                        }
                        output[((b * C + oc) * out_H + oy) * out_W + ox] = sum;
                    }
                }
            }
        }
        auto end = std::chrono::high_resolution_clock::now();
        cpu_fwd_times.push_back(std::chrono::duration<double, std::milli>(end - start).count());
    }
    auto cpu_fwd_stats = perf_stats::compute(cpu_fwd_times);
    print_perf_stats("CPU Conv2d Forward", cpu_fwd_stats);

    // ===== Conv2d Backward =====
    print_title("Conv2d Backward");
    std::vector<double> cpu_bwd_times;
    for (int i = 0; i < args.iterations; ++i) {
        auto start = std::chrono::high_resolution_clock::now();
        std::vector<float> grad_input(batch * C * H * W, 0.0f);
        for (int b = 0; b < batch; b++) {
            for (int oc = 0; oc < C; oc++) {
                for (int oy = 0; oy < out_H; oy++) {
                    for (int ox = 0; ox < out_W; ox++) {
                        float g = grad_output[((b * C + oc) * out_H + oy) * out_W + ox];
                        for (int ic = 0; ic < C; ic++) {
                            for (int ky = 0; ky < K; ky++) {
                                for (int kx = 0; kx < K; kx++) {
                                    int in_y = oy + ky - K/2;
                                    int in_x = ox + kx - K/2;
                                    if (in_y >= 0 && in_y < H && in_x >= 0 && in_x < W) {
                                        int in_idx = ((b * C + ic) * H + in_y) * W + in_x;
                                        int w_idx = ((oc * C + ic) * K + ky) * K + kx;
                                        grad_input[in_idx] += g * weights[w_idx];
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        auto end = std::chrono::high_resolution_clock::now();
        cpu_bwd_times.push_back(std::chrono::duration<double, std::milli>(end - start).count());
    }
    auto cpu_bwd_stats = perf_stats::compute(cpu_bwd_times);
    print_perf_stats("CPU Conv2d Backward", cpu_bwd_stats);

    // ===== MaxPool2d Forward + Backward =====
    print_title("MaxPool2d Forward + Backward");
    int pool_size = 2, pool_stride = 2;
    int pool_out_H = H / pool_stride;
    int pool_out_W = W / pool_stride;

    std::vector<double> cpu_pool_fwd_times;
    for (int i = 0; i < args.iterations; ++i) {
        auto start = std::chrono::high_resolution_clock::now();
        std::vector<float> pool_out(batch * C * pool_out_H * pool_out_W);
        for (int b = 0; b < batch; b++) {
            for (int c = 0; c < C; c++) {
                for (int oy = 0; oy < pool_out_H; oy++) {
                    for (int ox = 0; ox < pool_out_W; ox++) {
                        float max_val = -1e38f;
                        for (int py = 0; py < pool_size; py++) {
                            for (int px = 0; px < pool_size; px++) {
                                int in_idx = ((b * C + c) * H + oy*pool_stride+py) * W + ox*pool_stride+px;
                                max_val = std::max(max_val, input[in_idx]);
                            }
                        }
                        pool_out[((b * C + c) * pool_out_H + oy) * pool_out_W + ox] = max_val;
                    }
                }
            }
        }
        auto end = std::chrono::high_resolution_clock::now();
        cpu_pool_fwd_times.push_back(std::chrono::duration<double, std::milli>(end - start).count());
    }
    auto cpu_pool_fwd_stats = perf_stats::compute(cpu_pool_fwd_times);
    print_perf_stats("CPU MaxPool2d Forward", cpu_pool_fwd_stats);

    std::vector<double> cpu_pool_bwd_times;
    for (int i = 0; i < args.iterations; ++i) {
        auto start = std::chrono::high_resolution_clock::now();
        std::vector<float> grad_in_pool(batch * C * H * W, 0.0f);
        for (int b = 0; b < batch; b++) {
            for (int c = 0; c < C; c++) {
                for (int oy = 0; oy < pool_out_H; oy++) {
                    for (int ox = 0; ox < pool_out_W; ox++) {
                        float max_val = -1e38f;
                        int max_idx = -1;
                        for (int py = 0; py < pool_size; py++) {
                            for (int px = 0; px < pool_size; px++) {
                                int in_idx = ((b * C + c) * H + oy*pool_stride+py) * W + ox*pool_stride+px;
                                if (input[in_idx] > max_val) {
                                    max_val = input[in_idx];
                                    max_idx = in_idx;
                                }
                            }
                        }
                        if (max_idx >= 0) {
                            grad_in_pool[max_idx] += grad_output[((b * C + c) * pool_out_H + oy) * pool_out_W + ox];
                        }
                    }
                }
            }
        }
        auto end = std::chrono::high_resolution_clock::now();
        cpu_pool_bwd_times.push_back(std::chrono::duration<double, std::milli>(end - start).count());
    }
    auto cpu_pool_bwd_stats = perf_stats::compute(cpu_pool_bwd_times);
    print_perf_stats("CPU MaxPool2d Backward", cpu_pool_bwd_stats);

    // ===== 输出对比表格 =====
    print_title("性能对比总结");
    {
        std::ostringstream oss;
        oss << "  Conv2d Forward:  CPU " << std::fixed << std::setprecision(3) << cpu_fwd_stats.avg << " ms\n";
        oss << "  Conv2d Backward: CPU " << std::fixed << std::setprecision(3) << cpu_bwd_stats.avg << " ms\n";
        oss << "  MaxPool Forward: CPU " << std::fixed << std::setprecision(3) << cpu_pool_fwd_stats.avg << " ms\n";
        oss << "  MaxPool Backward:CPU " << std::fixed << std::setprecision(3) << cpu_pool_bwd_stats.avg << " ms\n";
        oss << "\n  注: GPU对比需要GPU后端可用（当前仅CPU基准）\n";
        ::print(MES::_log, oss.str());
    }

    print_info("GPU反向传播基准测试完成！");
    return 0;
}

// bench 子命令入口
inline int run_bench(const bench_args& args) {
    if (args.mode == "gpu-backward") {
        return run_gpu_backward_bench(args);
    }
    // 默认MLP模式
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
