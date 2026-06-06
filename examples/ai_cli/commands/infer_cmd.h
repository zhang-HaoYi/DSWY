// infer_cmd.h - ai_cli 推理子命令
// 支持原生网络推理 + YOLOv8 推理（AI 模块优先，CV 模块回退）
//
// 用法:
//   ai_cli infer --type native --model ./model.bin --input ./data.txt
//   ai_cli infer --type yolov8 --model yolov8n --input ./image.jpg
//   ai_cli infer --type yolov8 --model yolov8n.onnx --input ./image.jpg --backend onnx
//   ai_cli infer --type yolov8 --input ./images/ --batch

#pragma once

#include "../cli_utils.h"
#include "AI/network/api/network.h"
#include "AI/network/api/inference.h"
#include "AI/network/Compatible/yolov8/yolov8.h"
#include "AI/network/gpu/gpu_backend.h"

#include <iostream>
#include <vector>
#include <string>
#include <sstream>
#include <fstream>
#include <filesystem>
#include <chrono>

#ifdef CV_FRAME_ENABLED
#include "CV_frame/yolo/yolo.h"
#include "CV_frame/stb_image_frame/image.h"
#endif

namespace ai_cli {

// YOLOv8 检测结果结构（本地定义，避免依赖兼容层类型）
struct detection {
    std::vector<float> bbox;  // [x, y, w, h]
    float confidence = 0.0f;
    int class_id = 0;
    std::string class_name;
};

// 推理类型枚举
enum class infer_type {
    NATIVE,     // 原生网络推理
    YOLOV8      // YOLOv8 推理（AI 模块优先，CV 模块回退）
};

// infer 子命令参数
struct infer_args {
    infer_type type = infer_type::YOLOV8;
    std::string type_str = "yolov8";

    // 模型
    std::string model_path;             // 模型路径

    // 输入/输出
    std::string input_path;             // 输入路径（图像/视频/目录）
    std::string output_path;            // 输出路径
    bool batch_mode = false;            // 批量模式

    // YOLOv8 参数
    float conf_threshold = 0.5f;        // 置信度阈值
    float iou_threshold = 0.45f;        // NMS IOU 阈值
    bool use_onnx_backend = false;      // 强制使用 ONNX Runtime 后端

    // GPU
    std::string device = "auto";        // auto, cpu, gpu:dx12, gpu:opengl
    bool verbose = false;
};

// 解析 infer 参数
inline infer_args parse_infer_args(const std::vector<std::string>& args_vec) {
    infer_args ia;
    argparse::ArgumentParser parser("ai_cli infer");
    parser.set_description("模型推理 - 支持原生网络 / YOLOv8 推理");

    parser.add_argument("--type", "-t").set_type<std::string>().set_default(std::string("yolov8"))
        .set_help("推理类型: native, yolov8");
    parser.add_argument("--model", "-m").set_type<std::string>().set_default(std::string(""))
        .set_help("模型路径 (原生网络: .bin/.json, YOLOv8: 模型名称或 .onnx)");
    parser.add_argument("--input", "-i").set_type<std::string>().set_default(std::string(""))
        .set_help("输入路径: 图像/视频/数据文件");
    parser.add_argument("--output", "-o").set_type<std::string>().set_default(std::string(""))
        .set_help("输出路径");
    parser.add_argument("--batch", "-b").set_boolean()
        .set_help("批量模式（输入为目录时自动启用）");
    parser.add_argument("--conf-threshold").set_type<double>().set_default(0.5)
        .set_help("置信度阈值 (YOLOv8)");
    parser.add_argument("--iou-threshold").set_type<double>().set_default(0.45)
        .set_help("NMS IOU 阈值 (YOLOv8)");
    parser.add_argument("--backend").set_type<std::string>().set_default(std::string("auto"))
        .set_help("推理后端: auto, onnx (仅 YOLOv8)");
    parser.add_argument("--device").set_type<std::string>().set_default(std::string("auto"))
        .set_help("计算设备: auto, cpu, gpu:dx12, gpu:opengl");
    parser.add_argument("--verbose", "-v").set_boolean();

    try {
        auto parsed = parser.parse_args(args_vec);
        ia.type_str = parsed.get<std::string>("type");
        ia.model_path = parsed.get<std::string>("model");
        ia.input_path = parsed.get<std::string>("input");
        ia.output_path = parsed.get<std::string>("output");
        ia.batch_mode = parsed.has("batch");
        ia.conf_threshold = static_cast<float>(parsed.get<double>("conf-threshold"));
        ia.iou_threshold = static_cast<float>(parsed.get<double>("iou-threshold"));
        ia.device = parsed.get<std::string>("device");
        ia.verbose = parsed.has("verbose");

        std::string backend = parsed.get<std::string>("backend");
        ia.use_onnx_backend = (backend == "onnx");

        if (ia.type_str == "native") ia.type = infer_type::NATIVE;
        else ia.type = infer_type::YOLOV8;

        // 自动检测 ONNX 模型
        if (!ia.model_path.empty()) {
            std::string ext = std::filesystem::path(ia.model_path).extension().string();
            if (ext == ".onnx") {
                ia.use_onnx_backend = true;
            }
        }

    } catch (const std::exception& e) {
        print_error(std::string("infer 参数解析错误: ") + e.what());
    }
    return ia;
}

// ========== 原生网络推理 ==========

inline int run_native_infer(const infer_args& args) {
    print_title("原生网络推理");

    if (args.model_path.empty()) {
        print_error("需要指定模型路径 (--model)");
        return 1;
    }

    // 加载模型
    print_info("加载模型: " + args.model_path);
    AI::network::network model;
    if (!model.load(args.model_path)) {
        print_error("模型加载失败: " + args.model_path);
        return 1;
    }
    print_info("模型加载成功");

    // 处理输入
    if (args.input_path.empty()) {
        print_warn("未指定输入文件，请使用 --input 指定");
        return 1;
    }

    std::ifstream input_file(args.input_path);
    if (!input_file.is_open()) {
        print_error("无法打开输入文件: " + args.input_path);
        return 1;
    }

    // 读取输入数据（CSV 或单行数据）
    std::vector<std::vector<float>> inputs;
    std::string line;
    while (std::getline(input_file, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::stringstream ss(line);
        std::vector<float> sample;
        std::string token;
        while (std::getline(ss, token, ',')) {
            sample.push_back(std::stof(token));
        }
        if (!sample.empty()) {
            inputs.push_back(sample);
        }
    }

    if (inputs.empty()) {
        print_error("输入文件无有效数据");
        return 1;
    }

    print_info("输入样本数: " + std::to_string(inputs.size()));

    // 推理
    print_title("推理结果");
    for (size_t i = 0; i < inputs.size(); ++i) {
        auto result = model.predict(inputs[i]);
        std::ostringstream ss;
        ss << "  样本 " << (i + 1) << ": ";
        for (size_t j = 0; j < result.output.size(); ++j) {
            ss << std::fixed << std::setprecision(6) << result.output[j];
            if (j + 1 < result.output.size()) ss << ", ";
        }
        ::print(MES::_inf, ss.str());
    }

    // 保存输出
    if (!args.output_path.empty()) {
        std::ofstream out_file(args.output_path);
        if (out_file.is_open()) {
            for (size_t i = 0; i < inputs.size(); ++i) {
                auto result = model.predict(inputs[i]);
                for (size_t j = 0; j < result.output.size(); ++j) {
                    out_file << result.output[j];
                    if (j + 1 < result.output.size()) out_file << ",";
                }
                out_file << "\n";
            }
            print_info("结果已保存到: " + args.output_path);
        }
    }

    return 0;
}

// ========== YOLOv8 推理 ==========

// YOLOv8 推理结果
struct yolov8_infer_result {
    std::string image_path;
    std::vector<detection> detections;
    float inference_time_ms = 0.0f;
};

// AI 模块 YOLOv8 推理（当前为阻断点，兼容层推理接口待完善）
inline std::vector<yolov8_infer_result> run_ai_yolov8_infer(
    const std::vector<std::string>& image_paths,
    float conf_threshold,
    float iou_threshold
) {
    print_warn("AI 模块 YOLOv8 推理接口尚未实现");
    print_warn("兼容层当前仅支持算子评估和层测试，推理接口待完善");
    print_info("建议使用 ONNX Runtime 后端 (--backend onnx)");
    return {};
}

// CV 模块 YOLOv8 推理（ONNX Runtime 回退）
#ifdef CV_FRAME_ENABLED
inline std::vector<yolov8_infer_result> run_cv_yolov8_infer(
    const std::vector<std::string>& image_paths,
    float conf_threshold
) {
    std::vector<yolov8_infer_result> results;

    print_info("使用 CV 模块 YOLOv8 推理 (ONNX Runtime)");

    for (const auto& img_path : image_paths) {
        yolov8_infer_result result;
        result.image_path = img_path;

        auto start = std::chrono::high_resolution_clock::now();

        try {
            // 读取图像
            cv::Mat img = cv::imread(img_path);
            if (img.empty()) {
                print_warn("无法读取图像: " + img_path);
                continue;
            }

            // 使用 CV::yolo 进行推理
            // 创建推理 token
            CV::yolo::yolo_task_token token;
            token.init(img_path);
            token.conf_threshold = conf_threshold;

            auto output_tensors = CV::yolo::inference(token);
            if (!output_tensors.empty()) {
                // 解析结果
                auto class_names = CV::COCO_80::names();
                auto detections = CV::yolo::analysis_v8(token, output_tensors, class_names, false);

                // 转换为本地 detection 格式
                for (const auto& det : detections) {
                    detection d;
                    d.bbox = {det.x, det.y, det.w, det.h};
                    d.confidence = det.confidence;
                    d.class_id = det.class_id;
                    d.class_name = det.class_name;
                    result.detections.push_back(d);
                }
            }
        } catch (const std::exception& e) {
            print_warn(std::string("推理失败: ") + e.what());
        }

        auto end = std::chrono::high_resolution_clock::now();
        result.inference_time_ms = std::chrono::duration<float, std::milli>(end - start).count();

        results.push_back(result);
    }

    return results;
}
#else
inline std::vector<yolov8_infer_result> run_cv_yolov8_infer(
    const std::vector<std::string>& image_paths,
    float conf_threshold
) {
    print_warn("CV 模块未编译 (需要 OpenCV + ONNX Runtime)");
    return {};
}
#endif

// 显示 YOLOv8 推理结果
inline void print_yolov8_results(const std::vector<yolov8_infer_result>& results) {
    if (results.empty()) {
        print_warn("无推理结果");
        return;
    }

    print_title("YOLOv8 推理结果");

    int total_detections = 0;
    for (const auto& result : results) {
        std::ostringstream ss;
        ss << "  图像: " << std::filesystem::path(result.image_path).filename().string()
           << " | 检测数: " << result.detections.size()
           << " | 耗时: " << std::fixed << std::setprecision(2) << result.inference_time_ms << " ms";
        ::print(MES::_inf, ss.str());
        total_detections += static_cast<int>(result.detections.size());

        // 显示具体检测结果
        for (size_t i = 0; i < result.detections.size() && i < 5; ++i) {
            const auto& d = result.detections[i];
            std::ostringstream det_ss;
            det_ss << "    [" << (i + 1) << "] " << d.class_name
                   << " conf=" << std::fixed << std::setprecision(3) << d.confidence
                   << " box=(" << d.bbox[0] << "," << d.bbox[1] << ","
                   << d.bbox[2] << "x" << d.bbox[3] << ")";
            ::print(MES::_inf, det_ss.str());
        }
        if (result.detections.size() > 5) {
            ::print(MES::_inf, std::string("    ... 还有 ") + std::to_string(result.detections.size() - 5) + " 个检测");
        }
    }

    print_info("总计: " + std::to_string(static_cast<int>(results.size())) + " 张图像, "
               + std::to_string(total_detections) + " 个检测目标");
}

// 获取输入图像列表
inline std::vector<std::string> collect_input_images(const std::string& input_path, bool batch_mode) {
    std::vector<std::string> image_paths;

    std::filesystem::path fs_path(input_path);
    if (!std::filesystem::exists(fs_path)) {
        print_error("输入路径不存在: " + input_path);
        return image_paths;
    }

    if (std::filesystem::is_regular_file(fs_path)) {
        image_paths.push_back(input_path);
    } else if (std::filesystem::is_directory(fs_path)) {
        for (const auto& entry : std::filesystem::directory_iterator(fs_path)) {
            if (entry.is_regular_file()) {
                std::string ext = entry.path().extension().string();
                if (ext == ".jpg" || ext == ".jpeg" || ext == ".png" || ext == ".bmp") {
                    image_paths.push_back(entry.path().string());
                    if (!batch_mode) break; // 非批量模式只取第一张
                }
            }
        }
    }

    return image_paths;
}

// YOLOv8 推理入口
inline int run_yolov8_infer(const infer_args& args) {
    print_title("YOLOv8 推理");

    if (args.input_path.empty()) {
        print_error("需要指定输入路径 (--input)");
        return 1;
    }

    // 收集输入图像
    auto image_paths = collect_input_images(args.input_path, args.batch_mode);
    if (image_paths.empty()) {
        print_error("未找到可用的输入图像");
        return 1;
    }

    print_info("输入图像数: " + std::to_string(image_paths.size()));
    if (!args.model_path.empty()) {
        print_info("模型: " + args.model_path);
    }
    print_info("置信度阈值: " + std::to_string(args.conf_threshold));

    // 推理优先级: AI 模块 > CV 模块
    std::vector<yolov8_infer_result> results;

    if (args.use_onnx_backend) {
        print_info("使用 ONNX Runtime 后端 (CV 模块)");
        results = run_cv_yolov8_infer(image_paths, args.conf_threshold);
    } else {
        // AI 模块优先
        results = run_ai_yolov8_infer(image_paths, args.conf_threshold, args.iou_threshold);

        // 如果 AI 模块无结果，回退到 CV 模块
        if (results.empty()) {
            print_info("AI 模块无结果，回退到 CV 模块");
            results = run_cv_yolov8_infer(image_paths, args.conf_threshold);
        }
    }

    // 打印结果
    print_yolov8_results(results);

    // 保存结果
    if (!args.output_path.empty() && !results.empty()) {
        std::ofstream out_file(args.output_path);
        if (out_file.is_open()) {
            for (auto& result : results) {
        for (auto& d : result.detections) {
                    out_file << result.image_path << ","
                             << d.class_name << ","
                             << d.confidence << ","
                             << d.bbox[0] << "," << d.bbox[1] << ","
                             << d.bbox[2] << "," << d.bbox[3] << "\n";
                }
            }
            print_info("检测结果已保存到: " + args.output_path);
        }
    }

    return 0;
}

// infer 子命令入口
inline int run_infer(const infer_args& args) {
    print_title("AI 推理子系统");

    switch (args.type) {
        case infer_type::NATIVE:
            return run_native_infer(args);
        case infer_type::YOLOV8:
            return run_yolov8_infer(args);
        default:
            print_error("未知推理类型");
            return 1;
    }
}

} // namespace ai_cli