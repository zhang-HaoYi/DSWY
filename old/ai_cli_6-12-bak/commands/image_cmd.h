// image_cmd.h - ai_cli 图像处理子命令
// 支持图像放大、帧插值、批量处理等（基于 CV::gpu 模块）
//
// 用法:
//   ai_cli image upscale --input ./img.jpg --output ./out.jpg --scale 2.0
//   ai_cli image upscale --input ./img.jpg --output ./out.jpg --size 1920x1080
//   ai_cli image interpolate --input ./frame1.jpg ./frame2.jpg --output ./frames/ --factor 2
//   ai_cli image upscale --input ./images/ --output ./output/ --scale 2.0 --batch
//   ai_cli image upscale --input ./img.jpg --output ./out.jpg --scale 2.0 --gpu dx12

#pragma once

#include "../cli_utils.h"

#include <iostream>
#include <vector>
#include <string>
#include <sstream>
#include <fstream>
#include <filesystem>
#include <chrono>

#ifdef CV_FRAME_ENABLED
#include "CV_frame/cv_frame.h"
#include "CV_frame/gpu/gpu.h"
#include "CV_frame/image_scaling.h"
#include "CV_frame/frame_interpolation.h"
#include <opencv2/opencv.hpp>
#else
// 当 CV 模块不可用时提供兼容声明
namespace CV {
    namespace gpu {
        struct scaling_config {
            bool use_lanczos = true;
            bool use_cas = false;
            float sharpness = 0.5f;
            float contrast = 0.1f;
            int lanczos_window = 3;
        };
        struct interpolation_config {
            float pyr_scale = 0.5f;
            int levels = 3;
            int winsize = 21;
            int iterations = 3;
            int poly_n = 5;
            double poly_sigma = 1.1;
            bool use_bidirectional = true;
        };
    }
}
#endif

namespace ai_cli {

// 图像处理子命令
enum class image_subcmd {
    UPSCALE,        // 图像放大
    INTERPOLATE,    // 帧插值
    HELP            // 帮助
};

// image 子命令参数
struct image_args {
    image_subcmd subcmd = image_subcmd::UPSCALE;

    // 输入/输出
    std::string input_path;
    std::string output_path;
    std::vector<std::string> input_files;   // 多输入（帧插值需要两帧）
    bool batch_mode = false;

    // 缩放参数
    float scale = 2.0f;
    int dst_width = 0;
    int dst_height = 0;
    bool use_size = false;                  // 使用绝对尺寸而非比例

    // 插值参数
    int interpolate_factor = 2;

    // GPU
    std::string gpu_backend = "auto";
    bool verbose = false;
};

// 解析 image 参数
inline image_args parse_image_args(const std::vector<std::string>& args_vec) {
    image_args ia;

    if (args_vec.empty()) {
        ia.subcmd = image_subcmd::HELP;
        return ia;
    }

    std::string subcmd_str = args_vec[0];
    if (subcmd_str == "upscale") ia.subcmd = image_subcmd::UPSCALE;
    else if (subcmd_str == "interpolate") ia.subcmd = image_subcmd::INTERPOLATE;
    else {
        ia.subcmd = image_subcmd::HELP;
        return ia;
    }

    auto remaining = (args_vec.size() > 1)
        ? std::vector<std::string>(args_vec.begin() + 1, args_vec.end())
        : std::vector<std::string>();

    argparse::ArgumentParser parser("ai_cli image " + subcmd_str);
    parser.add_argument("--input", "-i").set_type<std::string>().set_default(std::string(""))
        .set_help("输入路径（图像或目录）");
    parser.add_argument("--output", "-o").set_type<std::string>().set_default(std::string(""))
        .set_help("输出路径");
    parser.add_argument("--batch", "-b").set_boolean();

    if (subcmd_str == "upscale") {
        parser.add_argument("--scale", "-s").set_type<double>().set_default(2.0)
            .set_help("缩放比例 (例如 2.0 表示放大2倍)");
        parser.add_argument("--size").set_type<std::string>().set_default(std::string(""))
            .set_help("目标尺寸 (例如 1920x1080)");
        parser.add_argument("--gpu").set_type<std::string>().set_default(std::string("auto"))
            .set_help("GPU 后端: auto, dx12, opengl");
    } else if (subcmd_str == "interpolate") {
        parser.add_argument("--factor", "-f").set_type<int>().set_default(2)
            .set_help("插帧倍率 (2 表示在两帧间插入1帧)");
    }

    parser.add_argument("--verbose", "-v").set_boolean();

    try {
        auto parsed = parser.parse_args(remaining);
        ia.input_path = parsed.get<std::string>("input");
        ia.output_path = parsed.get<std::string>("output");
        ia.batch_mode = parsed.has("batch");

        if (subcmd_str == "upscale") {
            ia.scale = static_cast<float>(parsed.get<double>("scale"));
            std::string size_str = parsed.get<std::string>("size");
            if (!size_str.empty()) {
                auto pos = size_str.find('x');
                if (pos != std::string::npos) {
                    ia.dst_width = std::stoi(size_str.substr(0, pos));
                    ia.dst_height = std::stoi(size_str.substr(pos + 1));
                    ia.use_size = true;
                }
            }
            ia.gpu_backend = parsed.get<std::string>("gpu");
        } else if (subcmd_str == "interpolate") {
            ia.interpolate_factor = parsed.get<int>("factor");
        }

        ia.verbose = parsed.has("verbose");
    } catch (const std::exception& e) {
        print_error(std::string("image 参数解析错误: ") + e.what());
    }

    return ia;
}

// 打印 image 帮助
inline void print_image_help() {
    ::print(MES::_inf, "用法: ai_cli image <sub-command> [options]");
    ::print(MES::_inf, "");
    ::print(MES::_inf, "图像处理子命令:");
    ::print(MES::_inf, "  upscale --input <path> --output <path> [--scale 2.0]  图像放大");
    ::print(MES::_inf, "  interpolate --input <f1> <f2> --output <dir> [--factor 2]  帧插值");
    ::print(MES::_inf, "");
    ::print(MES::_inf, "选项:");
    ::print(MES::_inf, "  --batch          批量处理模式");
    ::print(MES::_inf, "  --gpu <backend>  GPU 后端: auto, dx12, opengl");
}

// ========== 图像放大 ==========
#ifdef CV_FRAME_ENABLED
inline int run_image_upscale(const image_args& args) {
    print_title("图像放大");

    if (args.input_path.empty()) {
        print_error("需要指定输入路径 (--input)");
        return 1;
    }

    if (args.output_path.empty()) {
        print_error("需要指定输出路径 (--output)");
        return 1;
    }

    // 初始化 GPU（如果启用了 GPU 后端）
    if (args.gpu_backend != "cpu") {
        CV::gpu::gpu_backend_type preferred = CV::gpu::gpu_backend_type::none;
        if (args.gpu_backend == "dx12") preferred = CV::gpu::gpu_backend_type::directx12;
        else if (args.gpu_backend == "opengl") preferred = CV::gpu::gpu_backend_type::opengl;

        if (CV::gpu::initialize(preferred)) {
            print_info("GPU 后端已初始化: " + CV::gpu::get_backend_info());
        } else {
            print_info("GPU 不可用，使用 CPU 回退");
        }
    }

    // 收集输入图像
    std::vector<std::string> input_images;
    std::filesystem::path fs_path(args.input_path);

    if (std::filesystem::is_regular_file(fs_path)) {
        input_images.push_back(args.input_path);
    } else if (std::filesystem::is_directory(fs_path)) {
        for (const auto& entry : std::filesystem::directory_iterator(fs_path)) {
            std::string ext = entry.path().extension().string();
            if (ext == ".jpg" || ext == ".jpeg" || ext == ".png" || ext == ".bmp") {
                input_images.push_back(entry.path().string());
                if (!args.batch_mode) break;
            }
        }
    } else {
        print_error("输入路径无效: " + args.input_path);
        return 1;
    }

    if (input_images.empty()) {
        print_error("未找到可处理的图像");
        return 1;
    }

    print_info("待处理图像数: " + std::to_string(input_images.size()));

    // 配置缩放参数
    CV::gpu::scaling_config config;
    config.use_lanczos = true;
    config.sharpness = 0.5f;
    config.contrast = 0.1f;
    config.use_cas = true;

    int processed = 0;
    for (const auto& img_path : input_images) {
        print_info("处理: " + std::filesystem::path(img_path).filename().string());

        cv::Mat img = cv::imread(img_path);
        if (img.empty()) {
            print_warn("无法读取图像，跳过: " + img_path);
            continue;
        }

        cv::Mat result;
        auto start = std::chrono::high_resolution_clock::now();

        if (args.use_size) {
            result = CV::gpu::upscale(img, args.dst_width, args.dst_height, config);
        } else {
            result = CV::gpu::upscale_by_ratio(img, args.scale, config);
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed = std::chrono::duration<float, std::milli>(end - start).count();

        if (result.empty()) {
            print_warn("处理失败，跳过");
            continue;
        }

        // 确定输出路径
        std::string out_path;
        if (input_images.size() == 1) {
            out_path = args.output_path;
        } else {
            auto out_dir = std::filesystem::path(args.output_path);
            std::filesystem::create_directories(out_dir);
            auto filename = std::filesystem::path(img_path).filename();
            out_path = (out_dir / filename).string();
            // 在文件名前加前缀
            auto stem = std::filesystem::path(out_path).stem();
            auto ext = std::filesystem::path(out_path).extension();
            out_path = (out_dir / (stem.string() + "_upscaled" + ext.string())).string();
        }

        cv::imwrite(out_path, result);

        std::ostringstream ss;
        ss << "  ✓ " << std::filesystem::path(img_path).filename().string()
           << " → " << std::filesystem::path(out_path).filename().string()
           << " (" << img.cols << "x" << img.rows << " → " << result.cols << "x" << result.rows
           << ", 耗时: " << std::fixed << std::setprecision(1) << elapsed << " ms)";
        ::print(MES::_inf, ss.str());
        ++processed;
    }

    // 关闭 GPU
    if (CV::gpu::is_initialized()) {
        CV::gpu::shutdown();
    }

    print_info("处理完成: " + std::to_string(processed) + "/" + std::to_string(input_images.size()) + " 张图像");
    return 0;
}
#else
inline int run_image_upscale(const image_args& args) {
    print_warn("图像处理需要编译 CV_frame 模块 (需要 OpenCV)");
    print_warn("请安装 OpenCV 并重新编译");
    return 1;
}
#endif

// ========== 帧插值 ==========
#ifdef CV_FRAME_ENABLED
inline int run_image_interpolate(const image_args& args) {
    print_title("帧插值");

    if (args.input_path.empty()) {
        print_error("需要指定输入路径 (--input)");
        return 1;
    }

    if (args.output_path.empty()) {
        print_error("需要指定输出路径 (--output)");
        return 1;
    }

    // 收集输入帧（需要两帧）
    std::vector<std::string> input_frames;
    std::filesystem::path fs_path(args.input_path);

    if (std::filesystem::is_regular_file(fs_path)) {
        input_frames.push_back(args.input_path);
    } else if (std::filesystem::is_directory(fs_path)) {
        for (const auto& entry : std::filesystem::directory_iterator(fs_path)) {
            std::string ext = entry.path().extension().string();
            if (ext == ".jpg" || ext == ".jpeg" || ext == ".png" || ext == ".bmp") {
                input_frames.push_back(entry.path().string());
                if (input_frames.size() >= 2) break;
            }
        }
    }

    if (input_frames.size() < 2) {
        print_error("帧插值需要至少 2 个输入帧");
        return 1;
    }

    print_info("源帧1: " + std::filesystem::path(input_frames[0]).filename().string());
    print_info("源帧2: " + std::filesystem::path(input_frames[1]).filename().string());
    print_info("插帧倍率: " + std::to_string(args.interpolate_factor));

    // 读取帧
    cv::Mat frame1 = cv::imread(input_frames[0]);
    cv::Mat frame2 = cv::imread(input_frames[1]);

    if (frame1.empty() || frame2.empty()) {
        print_error("帧读取失败");
        return 1;
    }

    // 确保输出目录存在
    std::filesystem::create_directories(std::filesystem::path(args.output_path));

    // 执行帧插值
    print_info("正在计算光流并生成中间帧...");
    auto start = std::chrono::high_resolution_clock::now();

    CV::gpu::interpolation_config config;
    config.use_bidirectional = true;

    // 使用 GPU 或 CPU 插值
    std::vector<cv::Mat> intermediate_frames;

    if (CV::gpu::initialize()) {
        print_info("使用 GPU 加速帧插值");
        intermediate_frames = CV::gpu::interpolate_frames(
            frame1, frame2, args.interpolate_factor, config);
        CV::gpu::shutdown();
    } else {
        print_info("使用 CPU 帧插值");
        intermediate_frames = CV::interpolate_frames_fixed(
            frame1, frame2, args.interpolate_factor, config);
    }

    auto end = std::chrono::high_resolution_clock::now();
    float elapsed = std::chrono::duration<float, std::milli>(end - start).count();

    if (intermediate_frames.empty()) {
        print_warn("帧插值未生成任何结果");
        return 1;
    }

    // 保存结果
    auto out_dir = std::filesystem::path(args.output_path);
    auto base_name = "interpolated";

    for (size_t i = 0; i < intermediate_frames.size(); ++i) {
        std::ostringstream filename;
        filename << base_name << "_" << std::setw(2) << std::setfill('0') << (i + 1) << ".png";
        std::string out_path = (out_dir / filename.str()).string();
        cv::imwrite(out_path, intermediate_frames[i]);
        ::print(MES::_inf, std::string("  生成: ") + filename.str());
    }

    std::ostringstream ss;
    ss << "帧插值完成: 生成 " << intermediate_frames.size() << " 帧中间帧"
       << " (耗时: " << std::fixed << std::setprecision(1) << elapsed << " ms)";
    ::print(MES::_inf, ss.str());

    return 0;
}
#else
inline int run_image_interpolate(const image_args& args) {
    print_warn("帧插值需要编译 CV_frame 模块 (需要 OpenCV)");
    print_warn("请安装 OpenCV 并重新编译");
    return 1;
}
#endif

// image 子命令入口
inline int run_image(const image_args& args) {
    switch (args.subcmd) {
        case image_subcmd::UPSCALE:
            return run_image_upscale(args);
        case image_subcmd::INTERPOLATE:
            return run_image_interpolate(args);
        case image_subcmd::HELP:
        default:
            print_image_help();
            return 0;
    }
}

} // namespace ai_cli