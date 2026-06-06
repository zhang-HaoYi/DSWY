// main.cpp - ai_cli 统一入口程序
// 仿照 llama.cpp 设计，通过子命令切换功能模式
//
// 支持的子命令:
//   bench    性能基准测试
//   train    神经网络训练演示
//   gpu      GPU后端测试
//   yolov8   YOLOv8兼容层测试
//   chat     LLM客户端对话

#include "cli_utils.h"
#include "bench_mode.h"
#include "train_mode.h"
#include "gpu_mode.h"
#include "yolov8_mode.h"
#include "chat_mode.h"
#include "commands/test_cmd.h"

#include <iostream>
#include <string>
#include <vector>

using namespace ai_cli;

// 打印帮助信息
void print_help(const char* program_name) {
    print_title("ai_cli - AI 统一命令行工具");
    std::cout << "用法: " << program_name << " <command> [options]\n";
    std::cout << std::endl;

    std::cout << ansi::bold << "子命令:" << ansi::reset << std::endl;

    std::cout << "  test        运行测试（bench/gpu/yolov8/all）" << std::endl;
    std::cout << "  bench       性能基准测试（前向/反向传播吞吐量）" << std::endl;
    std::cout << "  train       神经网络训练演示（XOR/螺旋等数据集）" << std::endl;
    std::cout << "  gpu         GPU 后端测试（缓冲区/矩阵乘法/激活函数）" << std::endl;
    std::cout << "  yolov8      YOLOv8 兼容层测试（算子评估/层测试/NMS）" << std::endl;
    std::cout << "  chat        LLM 客户端对话（流式/非流式）" << std::endl;
    std::cout << std::endl;

    std::cout << ansi::bold << "全局选项:" << ansi::reset << std::endl;

    std::cout << "  --help              显示帮助信息" << std::endl;
    std::cout << "  --verbose           详细输出" << std::endl;
    std::cout << "  --quiet             最小输出" << std::endl;
    std::cout << std::endl;

    std::cout << ansi::bold << "运行 '" << program_name << " <command> --help' 查看命令特定帮助。";
    std::cout << ansi::reset << std::endl;

    std::cout << std::endl;
    std::cout << ansi::dim << "示例:" << ansi::reset << std::endl;
    std::cout << "  " << program_name << " test bench --layers 784,256,10 --iterations 1000" << std::endl;
    std::cout << "  " << program_name << " test all" << std::endl;
    std::cout << "  " << program_name << " bench --layers 784,256,10 --iterations 1000" << std::endl;
    std::cout << "  " << program_name << " train --dataset xor --epochs 1000 --lr 0.01" << std::endl;
    std::cout << "  " << program_name << " gpu --backend opengl --test all" << std::endl;
    std::cout << "  " << program_name << " yolov8 --test-layers --test-nms" << std::endl;
    std::cout << "  " << program_name << " chat --backend ollama --model llama3 --stream" << std::endl;
    std::cout << ansi::reset << std::endl;
}

// 打印子命令帮助
void print_command_help(const std::string& cmd) {
    if (cmd == "bench") {
        std::cout << "用法: ai_cli bench [options]\n";
        std::cout << "\n性能基准测试选项:\n";
        std::cout << "  --layers <sizes>      层结构，逗号分隔 (默认: 784,256,10)\n";
        std::cout << "  --iterations <n>      迭代次数 (默认: 100)\n";
        std::cout << "  --backend <cpu|gpu>   计算后端 (默认: cpu)\n";
        std::cout << "  --batch-size <n>      批大小 (默认: 32)\n";
        std::cout << "  --warmup <n>          预热次数 (默认: 10)\n";
        std::cout << "  --verbose             详细输出\n";
    } else if (cmd == "train") {
        std::cout << "用法: ai_cli train [options]\n";
        std::cout << "\n训练演示选项:\n";
        std::cout << "  --dataset <name>      数据集: xor, spiral, sin, circle (默认: xor)\n";
        std::cout << "  --layers <sizes>      层结构 (默认: 2,8,4,1)\n";
        std::cout << "  --epochs <n>          训练轮数 (默认: 1000)\n";
        std::cout << "  --lr <float>          学习率 (默认: 0.01)\n";
        std::cout << "  --optimizer <name>    优化器: sgd, momentum, adam (默认: adam)\n";
        std::cout << "  --batch-size <n>      批大小 (默认: 4)\n";
        std::cout << "  --save <path>         保存模型到文件\n";
        std::cout << "  --load <path>         从文件加载模型\n";
        std::cout << "  --log-interval <n>    日志输出间隔 (默认: 100)\n";
    } else if (cmd == "gpu") {
        std::cout << "用法: ai_cli gpu [options]\n";
        std::cout << "\nGPU测试选项:\n";
        std::cout << "  --backend <name>      GPU后端: opengl, dx12, auto (默认: auto)\n";
        std::cout << "  --test <name>         测试项: all, init, buffer, matmul, activation, benchmark\n";
        std::cout << "  --size <n>            矩阵大小 (默认: 512)\n";
        std::cout << "  --iterations <n>      基准迭代次数 (默认: 10)\n";
    } else if (cmd == "yolov8") {
        std::cout << "用法: ai_cli yolov8 [options]\n";
        std::cout << "\nYOLOv8测试选项:\n";
        std::cout << "  --model <path>        YAML配置文件路径\n";
        std::cout << "  --eval-only           仅评估算子兼容性\n";
        std::cout << "  --test-layers         测试YOLOv8层\n";
        std::cout << "  --test-nms            测试NMS算法\n";
        std::cout << "  --test-silu           测试SiLU激活函数\n";
        std::cout << "  --benchmark           运行GPU基准测试\n";
    } else if (cmd == "chat") {
        std::cout << "用法: ai_cli chat [options]\n";
        std::cout << "\n对话选项:\n";
        std::cout << "  --backend <name>      后端: openai, anthropic, ollama, mimo\n";
        std::cout << "  --model <name>        模型名称 (如: gpt-4o, llama3)\n";
        std::cout << "  --stream              启用流式输出\n";
        std::cout << "  --system <prompt>     系统提示词\n";
        std::cout << "  --temperature <f>     温度 (默认: 0.7)\n";
        std::cout << "  --max-tokens <n>      最大token数 (默认: 2048)\n";
    }
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        print_help(argv[0]);
        return 1;
    }

    std::string command = argv[1];

    // 处理全局 --help
    if (command == "--help" || command == "-h") {
        print_help(argv[0]);
        return 0;
    }

    // 处理子命令帮助
    if (command == "--verbose") {
        // 如果第一个参数是 --verbose，取第二个作为命令
        if (argc < 3) {
            print_help(argv[0]);
            return 1;
        }
        command = argv[2];
        // 检查子命令帮助
        if (command == "test" || command == "bench" || command == "train" || command == "gpu" ||
            command == "yolov8" || command == "chat") {
            // 检查 --help
            for (int i = 3; i < argc; ++i) {
                if (std::string(argv[i]) == "--help") {
                    print_command_help(command);
                    return 0;
                }
            }
        }
        print_error("未知子命令: " + command);
        return 1;
    }

    // 最低 verbose 级别
    bool quiet = false;
    for (int i = 2; i < argc; ++i) {
        if (std::string(argv[i]) == "--quiet") quiet = true;
    }

    // 子命令帮助检查
    if (command == "test" || command == "bench" || command == "train" || command == "gpu" ||
        command == "yolov8" || command == "chat") {
        for (int i = 2; i < argc; ++i) {
            if (std::string(argv[i]) == "--help") {
                print_command_help(command);
                return 0;
            }
        }
    }

    // 分派子命令
    if (command == "bench") {
        auto args = parse_bench_args(argc, argv, 2);
        if (quiet) args.verbose = false;
        return run_bench(args);
    } else if (command == "train") {
        auto args = parse_train_args(argc, argv, 2);
        if (quiet) args.verbose = false;
        return run_train(args);
    } else if (command == "gpu") {
        auto args = parse_gpu_args(argc, argv, 2);
        if (quiet) args.verbose = false;
        return run_gpu(args);
    } else if (command == "yolov8") {
        auto args = parse_yolov8_args(argc, argv, 2);
        if (quiet) args.verbose = false;
        return run_yolov8(args);
    } else if (command == "chat") {
        auto args = parse_chat_args(argc, argv, 2);
        return run_chat(args);
    } else {
        print_error("未知子命令: " + command);
        std::cout << "运行 '" << argv[0] << " --help' 查看帮助信息。" << std::endl;
        return 1;
    }
}