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
#include "commands/train_cmd.h"
#include "commands/infer_cmd.h"
#include "commands/model_cmd.h"
#include "commands/image_cmd.h"
#include "commands/camera_cmd.h"
#include "ui_mode.h"

#include <iostream>
#include <string>
#include <vector>
#include <sstream>

using namespace ai_cli;

// 打印帮助信息
void print_help(const char* program_name) {
    print_title("ai_cli - AI 统一命令行工具");
    ::print(MES::_inf, std::string("用法: ") + program_name + " <command> [options]");
    ::print(MES::_inf, "");
    ::print(MES::_inf, "子命令:");
    ::print(MES::_inf, "  test        运行测试（bench/gpu/yolov8/all）");
    ::print(MES::_inf, "  bench       性能基准测试（前向/反向传播吞吐量）");
    ::print(MES::_inf, "  train       神经网络训练（原生/YOLOv8/配置文件）");
    ::print(MES::_inf, "  gpu         GPU 后端测试（缓冲区/矩阵乘法/激活函数）");
    ::print(MES::_inf, "  yolov8      YOLOv8 兼容层测试（算子评估/层测试/NMS）");
    ::print(MES::_inf, "  chat        LLM 客户端对话（流式/非流式）");
    ::print(MES::_inf, "  infer       模型推理（原生网络/YOLOv8）");
    ::print(MES::_inf, "  model       模型管理（list/info/export/convert）");
    ::print(MES::_inf, "  image       图像处理（upscale/interpolate）");
    ::print(MES::_inf, "  camera      相机操作（list/capture/stream）");
    ::print(MES::_inf, "");
    ::print(MES::_inf, "全局选项:");
    ::print(MES::_inf, "  --help              显示帮助信息");
    ::print(MES::_inf, "  --verbose           详细输出");
    ::print(MES::_inf, "  --quiet             最小输出");
    ::print(MES::_inf, "");
    ::print(MES::_inf, std::string("运行 '") + program_name + " <command> --help' 查看命令特定帮助。");
    ::print(MES::_inf, "");
    ::print(MES::_inf, "示例:");
    ::print(MES::_inf, std::string("  ") + program_name + " test bench --layers 784,256,10 --iterations 1000");
    ::print(MES::_inf, std::string("  ") + program_name + " test all");
    ::print(MES::_inf, std::string("  ") + program_name + " bench --layers 784,256,10 --iterations 1000");
    ::print(MES::_inf, std::string("  ") + program_name + " train --dataset xor --epochs 1000 --lr 0.01");
    ::print(MES::_inf, std::string("  ") + program_name + " train --type yolov8 --data ./coco.yaml --epochs 100");
    ::print(MES::_inf, std::string("  ") + program_name + " gpu --backend opengl --test all");
    ::print(MES::_inf, std::string("  ") + program_name + " yolov8 --test-layers --test-nms");
    ::print(MES::_inf, std::string("  ") + program_name + " chat --backend ollama --model llama3 --stream");
    ::print(MES::_inf, std::string("  ") + program_name + " infer --type yolov8 --input ./image.jpg");
    ::print(MES::_inf, std::string("  ") + program_name + " model list");
    ::print(MES::_inf, std::string("  ") + program_name + " image upscale --input ./img.jpg --output ./out.jpg --scale 2.0");
    ::print(MES::_inf, std::string("  ") + program_name + " camera capture --device 0 --output ./capture.jpg");
    ::print(MES::_inf, "");
}

// 打印子命令帮助
void print_command_help(const std::string& cmd) {
    if (cmd == "test") {
        ai_cli::print_test_help();
    } else if (cmd == "bench") {
        ::print(MES::_inf, "用法: ai_cli bench [options]");
        ::print(MES::_inf, "性能基准测试选项:");
        ::print(MES::_inf, "  --mode <name>         测试模式: mlp, gpu-backward (默认: mlp)");
        ::print(MES::_inf, "  --layers <sizes>      层结构，逗号分隔 (默认: 784,256,10)");
        ::print(MES::_inf, "  --iterations <n>      迭代次数 (默认: 100)");
        ::print(MES::_inf, "  --backend <cpu|gpu>   计算后端 (默认: cpu)");
        ::print(MES::_inf, "  --batch-size <n>      批大小 (默认: 32)");
        ::print(MES::_inf, "  --warmup <n>          预热次数 (默认: 10)");
        ::print(MES::_inf, "  --channels <n>        通道数，gpu-backward模式 (默认: 3)");
        ::print(MES::_inf, "  --height <n>          高度，gpu-backward模式 (默认: 32)");
        ::print(MES::_inf, "  --width <n>           宽度，gpu-backward模式 (默认: 32)");
        ::print(MES::_inf, "  --kernel-size <n>     卷积核大小，gpu-backward模式 (默认: 3)");
        ::print(MES::_inf, "  --verbose             详细输出");
    } else if (cmd == "train") {
        ::print(MES::_inf, "用法: ai_cli train [options]");
        ::print(MES::_inf, "训练选项（P2 增强版）:");
        ::print(MES::_inf, "训练类型:");
        ::print(MES::_inf, "  --type, -t <name>     训练类型: mlp, cnn, yolov8, blackbox (默认: mlp)");
        ::print(MES::_inf, "  --config, -c <path>   训练配置文件路径 (JSON)");
        ::print(MES::_inf, "");
        ::print(MES::_inf, "原生网络参数:");
        ::print(MES::_inf, "  --dataset, -d <name>  数据集: xor, spiral, sin, circle (默认: xor)");
        ::print(MES::_inf, "  --activation <name>   激活函数: tanh, sigmoid, relu (默认: tanh)");
        ::print(MES::_inf, "  --layers, -l <sizes>  层结构 (默认: 2,8,4,1)");
        ::print(MES::_inf, "  --epochs, -e <n>      训练轮数 (默认: 1000)");
        ::print(MES::_inf, "  --lr <float>          学习率 (默认: 0.01)");
        ::print(MES::_inf, "  --optimizer, -o <name> 优化器: sgd, momentum, adam (默认: adam)");
        ::print(MES::_inf, "  --batch-size, -b <n>  批大小 (默认: 4)");
        ::print(MES::_inf, "  --save <path>         保存模型到文件");
        ::print(MES::_inf, "  --log-interval <n>    日志输出间隔 (默认: 100)");
        ::print(MES::_inf, "");
        ::print(MES::_inf, "YOLOv8 参数:");
        ::print(MES::_inf, "  --data <path>         YOLOv8 数据配置文件路径");
        ::print(MES::_inf, "  --model-name <name>   YOLOv8 模型名称 (默认: yolov8n)");
        ::print(MES::_inf, "");
        ::print(MES::_inf, "通用参数:");
        ::print(MES::_inf, "  --device <name>       计算设备: auto, cpu, gpu:dx12, gpu:opengl (默认: auto)");
    } else if (cmd == "gpu") {
        ::print(MES::_inf, "用法: ai_cli gpu [options]");
        ::print(MES::_inf, "GPU测试选项:");
        ::print(MES::_inf, "  --backend <name>      GPU后端: opengl, dx12, auto (默认: auto)");
        ::print(MES::_inf, "  --test <name>         测试项: all, init, buffer, matmul, activation, benchmark");
        ::print(MES::_inf, "  --size <n>            矩阵大小 (默认: 512)");
        ::print(MES::_inf, "  --iterations <n>      基准迭代次数 (默认: 10)");
    } else if (cmd == "yolov8") {
        ::print(MES::_inf, "用法: ai_cli yolov8 [options]");
        ::print(MES::_inf, "YOLOv8测试选项:");
        ::print(MES::_inf, "  --model <path>        YAML配置文件路径");
        ::print(MES::_inf, "  --eval-only           仅评估算子兼容性");
        ::print(MES::_inf, "  --test-layers         测试YOLOv8层");
        ::print(MES::_inf, "  --test-nms            测试NMS算法");
        ::print(MES::_inf, "  --test-silu           测试SiLU激活函数");
        ::print(MES::_inf, "  --benchmark           运行GPU基准测试");
    } else if (cmd == "chat") {
        ::print(MES::_inf, "用法: ai_cli chat [options]");
        ::print(MES::_inf, "对话选项:");
        ::print(MES::_inf, "  --backend <name>      后端: openai, anthropic, ollama, mimo");
        ::print(MES::_inf, "  --model <name>        模型名称 (如: gpt-4o, llama3)");
        ::print(MES::_inf, "  --stream              启用流式输出");
        ::print(MES::_inf, "  --system <prompt>     系统提示词");
        ::print(MES::_inf, "  --temperature <f>     温度 (默认: 0.7)");
        ::print(MES::_inf, "  --max-tokens <n>      最大token数 (默认: 2048)");
    } else if (cmd == "infer") {
        ::print(MES::_inf, "用法: ai_cli infer [options]");
        ::print(MES::_inf, "推理选项:");
        ::print(MES::_inf, "  --type <name>         推理类型: native, yolov8 (默认: yolov8)");
        ::print(MES::_inf, "  --model <path>        模型路径");
        ::print(MES::_inf, "  --input <path>        输入路径");
        ::print(MES::_inf, "  --output <path>       输出路径");
        ::print(MES::_inf, "  --conf-threshold <f>  置信度阈值 (默认: 0.5)");
        ::print(MES::_inf, "  --backend <name>      推理后端: auto, onnx");
        ::print(MES::_inf, "  --batch               批量模式");
    } else if (cmd == "model") {
        ::print(MES::_inf, "用法: ai_cli model <sub-command> [options]");
        ::print(MES::_inf, "模型管理:");
        ::print(MES::_inf, "  list                  列出模型");
        ::print(MES::_inf, "  info <path>           查看模型信息");
        ::print(MES::_inf, "  export <path> --format <fmt>  导出模型");
        ::print(MES::_inf, "  convert <src> <dst>   格式转换");
        ::print(MES::_inf, "  rm <path>             删除模型");
    } else if (cmd == "image") {
        ::print(MES::_inf, "用法: ai_cli image <sub-command> [options]");
        ::print(MES::_inf, "图像处理:");
        ::print(MES::_inf, "  upscale --input <path> --output <path> [--scale 2.0]  图像放大");
        ::print(MES::_inf, "  interpolate --input <f1> <f2> --output <dir> [--factor 2]  帧插值");
    } else if (cmd == "camera") {
        ::print(MES::_inf, "用法: ai_cli camera <sub-command> [options]");
        ::print(MES::_inf, "相机操作:");
        ::print(MES::_inf, "  list                  列出相机设备");
        ::print(MES::_inf, "  capture --device 0 --output ./img.jpg  采集图像");
        ::print(MES::_inf, "  stream --device 0 --model yolov8n [--show]  实时推理流");
    }
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        // 无参数 → 终端 UI 模式
        return run_ui(argc, argv);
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
            command == "yolov8" || command == "chat" ||
            command == "infer" || command == "model" || command == "image" || command == "camera") {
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
        command == "yolov8" || command == "chat" ||
        command == "infer" || command == "model" || command == "image" || command == "camera") {
        for (int i = 2; i < argc; ++i) {
            if (std::string(argv[i]) == "--help") {
                print_command_help(command);
                return 0;
            }
        }
    }

    // 分派子命令
    if (command == "bench") {
        auto args = parse_bench_args(argv_to_vector(argc, argv, 2));
        if (quiet) args.verbose = false;
        return run_bench(args);
    } else if (command == "train") {
        auto args = parse_train_args_v2(argv_to_vector(argc, argv, 2));
        if (quiet) args.verbose = false;
        return run_train_v2(args);
    } else if (command == "gpu") {
        auto args = parse_gpu_args(argv_to_vector(argc, argv, 2));
        if (quiet) args.verbose = false;
        return run_gpu(args);
    } else if (command == "yolov8") {
        auto args = parse_yolov8_args(argv_to_vector(argc, argv, 2));
        if (quiet) args.verbose = false;
        return run_yolov8(args);
    } else if (command == "chat") {
        auto args = parse_chat_args(argv_to_vector(argc, argv, 2));
        return run_chat(args);
    } else if (command == "test") {
        auto args = parse_test_args(argc, argv, 2);
        return run_test(args);
    } else if (command == "infer") {
        auto args = parse_infer_args(argv_to_vector(argc, argv, 2));
        return run_infer(args);
    } else if (command == "model") {
        auto args = parse_model_args(argv_to_vector(argc, argv, 2));
        return run_model(args);
    } else if (command == "image") {
        auto args = parse_image_args(argv_to_vector(argc, argv, 2));
        return run_image(args);
    } else if (command == "camera") {
        auto args = parse_camera_args(argv_to_vector(argc, argv, 2));
        return run_camera(args);
    } else {
        print_error("未知子命令: " + command);
        ::print(MES::_inf, std::string("运行 '") + argv[0] + " --help' 查看帮助信息。");
        return 1;
    }
}