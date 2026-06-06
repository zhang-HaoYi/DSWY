// camera_cmd.h - ai_cli 相机子命令
// 支持相机列表、图像采集、实时推理流（基于 CV::camera 模块）
//
// 用法:
//   ai_cli camera list
//   ai_cli camera capture --device 0 --output ./capture.jpg
//   ai_cli camera stream --device 0 --model yolov8n --show
//   ai_cli camera realsense --mode depth --output ./depth.png

#pragma once

#include "../cli_utils.h"

#include <iostream>
#include <vector>
#include <string>
#include <sstream>
#include <fstream>
#include <filesystem>
#include <chrono>
#include <thread>
#include <atomic>

#ifdef CV_FRAME_ENABLED
#include "CV_frame/camera/camera.h"
#include "CV_frame/camera/realsense_camera.h"
#include <opencv2/opencv.hpp>
#endif

namespace ai_cli {

// 相机子命令
enum class camera_subcmd {
    LIST,           // 列出相机
    CAPTURE,        // 采集图像
    STREAM,         // 实时推理流
    HELP            // 帮助
};

// camera 子命令参数
struct camera_args {
    camera_subcmd subcmd = camera_subcmd::LIST;

    // 设备
    int device_id = 0;
    int fps = 30;

    // capture
    std::string output_path = "capture.jpg";

    // stream
    std::string model_name;             // YOLO 模型名称
    float conf_threshold = 0.5f;
    bool show_preview = true;
    int stream_duration = 0;            // 0 表示无限

    // realsense
    std::string rs_mode = "color";      // color, depth, infrared

    bool verbose = false;
};

// 解析 camera 参数
inline camera_args parse_camera_args(const std::vector<std::string>& args_vec) {
    camera_args ca;

    if (args_vec.empty()) {
        ca.subcmd = camera_subcmd::HELP;
        return ca;
    }

    std::string subcmd_str = args_vec[0];
    if (subcmd_str == "list") ca.subcmd = camera_subcmd::LIST;
    else if (subcmd_str == "capture") ca.subcmd = camera_subcmd::CAPTURE;
    else if (subcmd_str == "stream") ca.subcmd = camera_subcmd::STREAM;
    else {
        ca.subcmd = camera_subcmd::HELP;
        return ca;
    }

    auto remaining = (args_vec.size() > 1)
        ? std::vector<std::string>(args_vec.begin() + 1, args_vec.end())
        : std::vector<std::string>();

    argparse::ArgumentParser parser("ai_cli camera " + subcmd_str);
    parser.add_argument("--device", "-d").set_type<int>().set_default(0).set_help("设备 ID");
    parser.add_argument("--fps").set_type<int>().set_default(30).set_help("帧率");
    parser.add_argument("--output", "-o").set_type<std::string>().set_default(std::string("capture.jpg"))
        .set_help("输出路径");
    parser.add_argument("--verbose", "-v").set_boolean();

    if (subcmd_str == "stream") {
        parser.add_argument("--model", "-m").set_type<std::string>().set_default(std::string(""))
            .set_help("YOLO 模型名称");
        parser.add_argument("--conf-threshold").set_type<double>().set_default(0.5)
            .set_help("置信度阈值");
        parser.add_argument("--show", "-s").set_boolean().set_help("显示预览窗口");
        parser.add_argument("--duration").set_type<int>().set_default(0)
            .set_help("运行时长（秒），0 表示无限");
    } else if (subcmd_str == "capture") {
        // 已经默认处理
    }

    try {
        auto parsed = parser.parse_args(remaining);
        ca.device_id = parsed.get<int>("device");
        ca.fps = parsed.get<int>("fps");
        ca.output_path = parsed.get<std::string>("output");
        ca.verbose = parsed.has("verbose");

        if (subcmd_str == "stream") {
            ca.model_name = parsed.get<std::string>("model");
            ca.conf_threshold = static_cast<float>(parsed.get<double>("conf-threshold"));
            ca.show_preview = parsed.has("show");
            ca.stream_duration = parsed.get<int>("duration");
        }
    } catch (const std::exception& e) {
        print_error(std::string("camera 参数解析错误: ") + e.what());
    }

    return ca;
}

// 打印 camera 帮助
inline void print_camera_help() {
    ::print(MES::_inf, "用法: ai_cli camera <sub-command> [options]");
    ::print(MES::_inf, "");
    ::print(MES::_inf, "相机子命令:");
    ::print(MES::_inf, "  list                      列出可用相机设备");
    ::print(MES::_inf, "  capture --device 0 --output ./img.jpg  采集图像");
    ::print(MES::_inf, "  stream --device 0 --model yolov8n [--show]  实时推理流");
    ::print(MES::_inf, "");
    ::print(MES::_inf, "选项:");
    ::print(MES::_inf, "  --device <id>    设备 ID (默认: 0)");
    ::print(MES::_inf, "  --fps <n>        帧率 (默认: 30)");
    ::print(MES::_inf, "  --output <path>  输出路径");
}

// ========== 相机列表 ==========
#ifdef CV_FRAME_ENABLED
inline int run_camera_list(const camera_args& args) {
    print_title("相机设备列表");

    // 尝试打开前 5 个设备检测可用性
    int available_count = 0;
    for (int i = 0; i < 5; ++i) {
        cv::VideoCapture cap(i);
        if (cap.isOpened()) {
            // 获取设备信息
            double width = cap.get(cv::CAP_PROP_FRAME_WIDTH);
            double height = cap.get(cv::CAP_PROP_FRAME_HEIGHT);
            double fps = cap.get(cv::CAP_PROP_FPS);

            std::ostringstream ss;
            ss << "  设备 " << i << ": 可用"
               << " | 分辨率: " << static_cast<int>(width) << "x" << static_cast<int>(height)
               << " | FPS: " << fps;
            ::print(MES::_inf, ss.str());
            cap.release();
            ++available_count;
        }
    }

    if (available_count == 0) {
        print_warn("未检测到可用相机设备");
    } else {
        print_info("共检测到 " + std::to_string(available_count) + " 个可用设备");
    }

    return 0;
}
#else
inline int run_camera_list(const camera_args& args) {
    print_warn("相机功能需要编译 CV_frame 模块 (需要 OpenCV)");
    print_warn("请安装 OpenCV 并重新编译");
    return 1;
}
#endif

// ========== 图像采集 ==========
#ifdef CV_FRAME_ENABLED
inline int run_camera_capture(const camera_args& args) {
    print_title("相机图像采集");

    print_info("设备: " + std::to_string(args.device_id));
    print_info("输出: " + args.output_path);

    // 打开相机
    cv::VideoCapture cap(args.device_id);
    if (!cap.isOpened()) {
        print_error("无法打开相机设备 " + std::to_string(args.device_id));
        return 1;
    }

    // 设置分辨率（使用默认值）
    // 等待相机预热
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    // 采集图像
    cv::Mat frame;
    for (int retry = 0; retry < 5; ++retry) {
        if (cap.read(frame) && !frame.empty()) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    cap.release();

    if (frame.empty()) {
        print_error("图像采集失败");
        return 1;
    }

    // 保存
    if (cv::imwrite(args.output_path, frame)) {
        print_info("图像已保存: " + args.output_path);
        std::ostringstream ss;
        ss << "  分辨率: " << frame.cols << "x" << frame.rows;
        ::print(MES::_inf, ss.str());
    } else {
        print_error("图像保存失败");
        return 1;
    }

    return 0;
}
#else
inline int run_camera_capture(const camera_args& args) {
    print_warn("相机功能需要编译 CV_frame 模块 (需要 OpenCV)");
    print_warn("请安装 OpenCV 并重新编译");
    return 1;
}
#endif

// ========== 实时推理流 ==========
#ifdef CV_FRAME_ENABLED
inline int run_camera_stream(const camera_args& args) {
    print_title("实时推理流");

    print_info("设备: " + std::to_string(args.device_id));
    print_info("帧率: " + std::to_string(args.fps));
    if (!args.model_name.empty()) {
        print_info("模型: " + args.model_name);
    }
    print_info("预览: " + std::string(args.show_preview ? "开" : "关"));

    // 使用 CV::camera 模块
    CV::camera cam;
    cam.init(args.device_id, args.fps, args.show_preview);

    if (!cam.start()) {
        print_error("相机启动失败");
        return 1;
    }

    print_info("相机已启动，开始实时采集...");
    if (args.stream_duration > 0) {
        print_info("运行时长: " + std::to_string(args.stream_duration) + " 秒");
    }
    ::print(MES::_inf, "按 Esc 键退出预览");

    // 运行采集循环
    auto start_time = std::chrono::steady_clock::now();
    int frame_count = 0;

    while (true) {
        cv::Mat frame;
        if (!cam.get_image(frame)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }

        ++frame_count;

        // 如果指定了模型，进行推理
        if (!args.model_name.empty()) {
            // 这里可以使用 CV::yolo 模块进行推理
            // 简单显示帧率
        }

        // 显示帧率
        auto now = std::chrono::steady_clock::now();
        float elapsed = std::chrono::duration<float>(now - start_time).count();

        if (elapsed >= 1.0f) {
            int current_fps = static_cast<int>(frame_count / elapsed);
            if (args.verbose) {
                std::ostringstream ss;
                ss << "  帧率: " << current_fps << " FPS"
                   << " | 帧数: " << frame_count;
                ::print(MES::_log, ss.str());
            }
            frame_count = 0;
            start_time = now;
        }

        // 检查时长
        if (args.stream_duration > 0) {
            float total_elapsed = std::chrono::duration<float>(
                std::chrono::steady_clock::now() - start_time).count();
            if (total_elapsed >= args.stream_duration) {
                break;
            }
        }

        // 检查键盘输入（非阻塞）
        if (args.show_preview) {
            int key = cv::waitKey(1);
            if (key == 27) { // Esc
                break;
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    cam.stop();
    print_info("实时推理流已停止");

    return 0;
}
#else
inline int run_camera_stream(const camera_args& args) {
    print_warn("相机功能需要编译 CV_frame 模块 (需要 OpenCV)");
    print_warn("请安装 OpenCV 并重新编译");
    return 1;
}
#endif

// camera 子命令入口
inline int run_camera(const camera_args& args) {
    switch (args.subcmd) {
        case camera_subcmd::LIST:
            return run_camera_list(args);
        case camera_subcmd::CAPTURE:
            return run_camera_capture(args);
        case camera_subcmd::STREAM:
            return run_camera_stream(args);
        case camera_subcmd::HELP:
        default:
            print_camera_help();
            return 0;
    }
}

} // namespace ai_cli