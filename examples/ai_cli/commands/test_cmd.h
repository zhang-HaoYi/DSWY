// test_cmd.h - ai_cli test 子命令统一入口
// 整合 bench/gpu/yolov8 等测试功能，作为 test 的子命令
//
// 用法:
//   ai_cli test bench --layers 784,256,10
//   ai_cli test gpu --backend auto
//   ai_cli test yolov8 --test-all
//   ai_cli test all

#pragma once

#include "../bench_mode.h"
#include "../gpu_mode.h"
#include "../yolov8_mode.h"

#include <iostream>
#include <string>
#include <vector>

namespace ai_cli {

// test 子命令参数
struct test_args {
    std::string sub_command;       // bench, gpu, yolov8, all
    bench_args bench_opt;          // bench 子参数
    gpu_args gpu_opt;              // gpu 子参数
    yolov8_args yolov8_opt;        // yolov8 子参数
    bool verbose = false;
};

// 解析 test 参数
inline test_args parse_test_args(int argc, char* argv[], int start_idx) {
    test_args args;
    if (start_idx >= argc) {
        args.sub_command = "help";
        return args;
    }

    args.sub_command = argv[start_idx];

    // 收集剩余参数，分别传递给各子命令解析
    auto sub_args = argv_to_vector(argc, argv, start_idx + 1);
    if (args.sub_command == "bench") {
        args.bench_opt = parse_bench_args(sub_args);
    } else if (args.sub_command == "gpu") {
        args.gpu_opt = parse_gpu_args(sub_args);
    } else if (args.sub_command == "yolov8") {
        args.yolov8_opt = parse_yolov8_args(sub_args);
    }
    // "all" 不需要额外参数

    return args;
}

// 打印 test 帮助
inline void print_test_help() {
    ::print(MES::_inf, "用法: ai_cli test <sub-command> [options]");
    ::print(MES::_inf, "测试子命令:");
    ::print(MES::_inf, "  bench       性能基准测试（前向/反向传播吞吐量）");
    ::print(MES::_inf, "  gpu         GPU 后端测试（缓冲区/矩阵乘法/激活函数）");
    ::print(MES::_inf, "  yolov8      YOLOv8 兼容层测试（算子评估/层测试/NMS）");
    ::print(MES::_inf, "  all         运行所有测试");
    ::print(MES::_inf, "运行 'ai_cli test <sub-command> --help' 查看子命令特定帮助。");
}

// test 子命令入口
inline int run_test(const test_args& args) {
    if (args.sub_command == "help") {
        print_test_help();
        return 0;
    }

    if (args.sub_command == "bench") {
        return run_bench(args.bench_opt);
    } else if (args.sub_command == "gpu") {
        return run_gpu(args.gpu_opt);
    } else if (args.sub_command == "yolov8") {
        return run_yolov8(args.yolov8_opt);
    } else if (args.sub_command == "all") {
        print_title("运行所有测试");
        int result = 0;

        // 运行 bench
        bench_args bench_default;
        result |= run_bench(bench_default);

        // 运行 gpu
        gpu_args gpu_default;
        result |= run_gpu(gpu_default);

        // 运行 yolov8
        yolov8_args yolov8_default;
        yolov8_default.eval_only = true;  // 默认仅评估算子
        result |= run_yolov8(yolov8_default);

        print_title("所有测试完成");
        return result;
    } else {
        print_error("未知测试子命令: " + args.sub_command);
        print_test_help();
        return 1;
    }
}

} // namespace ai_cli