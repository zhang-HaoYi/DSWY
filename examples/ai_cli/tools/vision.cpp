/**
 * @file vision.cpp
 * @brief ai-cli 目标检测常驻工具（vision）
 *
 * 供 ai-cli 服务端通过 ProcessPipe 常驻拉起，经标准输入/输出逐行做实时目标检测。
 *
 * 使用方式（服务端拉起）：
 *   vision --model <模型名> [--device cpu] [--conf 0.5]
 *
 * 输入（stdin，每行一条）：
 *   <图像 base64>    单行 base64 编码图像（jpg/png），置信度由 --conf 固定
 *   exit / quit      退出常驻循环（服务端关闭进程用）
 *
 * 输出（stdout，每行一条，供服务端解析回填）：
 *   [result]<JSON>[result/]
 *       JSON 结构：{"time_ms":<每帧处理耗时ms>,"image":"<标注图base64>",
 *                   "detections":[{"bbox":[x1,y1,x2,y2],"class":"person","confidence":0.92}, ...]}
 *   [error]<message>[error/]   处理失败
 *
 * 日志一律走 stderr（避免污染 stdout 协议流）。推理复用统一黑盒推理框架 AI::inference。
 */

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

// 本库头文件
#include "AI/inference/inference.h"
#include "file/path.hpp"
#include "message/print.hpp"
#include "parser/argparse/argparse.hpp"
#include "parser/json/json_value.h"

#ifdef HAS_OPENCV
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#endif

namespace fs = std::filesystem;
using J = parser::json::json_value;

namespace {

// ==================== base64 编解码（手写，避免额外依赖） ====================
static const char kBase64Chars[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

inline std::string base64_encode(const std::vector<unsigned char>& data) {
    std::string out;
    out.reserve(((data.size() + 2) / 3) * 4);
    for (size_t i = 0; i < data.size(); i += 3) {
        unsigned b0 = data[i];
        unsigned b1 = i + 1 < data.size() ? data[i + 1] : 0;
        unsigned b2 = i + 2 < data.size() ? data[i + 2] : 0;
        out.push_back(kBase64Chars[b0 >> 2]);
        out.push_back(kBase64Chars[((b0 & 3) << 4) | (b1 >> 4)]);
        out.push_back(i + 1 < data.size() ? kBase64Chars[((b1 & 15) << 2) | (b2 >> 6)] : '=');
        out.push_back(i + 2 < data.size() ? kBase64Chars[b2 & 63] : '=');
    }
    return out;
}

inline std::vector<unsigned char> base64_decode(const std::string& in) {
    static int lut[256];
    static bool init_lut = false;
    if (!init_lut) {
        std::fill(lut, lut + 256, -1);
        for (int i = 0; i < 64; ++i) lut[static_cast<unsigned char>(kBase64Chars[i])] = i;
        init_lut = true;
    }
    std::vector<unsigned char> out;
    int val = 0, bits = -8;
    for (unsigned char c : in) {
        if (c == '=') break;
        if (c == '\r' || c == '\n' || c == ' ') continue;
        int d = lut[c];
        if (d < 0) continue;
        val = (val << 6) | d;
        bits += 6;
        if (bits >= 0) {
            out.push_back(static_cast<unsigned char>((val >> bits) & 0xFF));
            bits -= 8;
        }
    }
    return out;
}

inline std::string trim(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

/// 一个检测目标 → JSON 对象
J det_to_json(const AI::inference::detect_result::detection& d) {
    J obj(J::object_type{});
    J bbox(J::array_type{});
    bbox[0] = static_cast<double>(d.x1);
    bbox[1] = static_cast<double>(d.y1);
    bbox[2] = static_cast<double>(d.x2);
    bbox[3] = static_cast<double>(d.y2);
    obj["bbox"] = std::move(bbox);
    obj["class"] = d.label.empty() ? std::to_string(d.class_id) : d.label;
    obj["confidence"] = static_cast<double>(d.confidence);
    return obj;
}

/// 对一张图像执行检测并输出结果协议行
void run_once(const std::string& b64, AI::inference::inference_builder& builder) {
    auto t0 = std::chrono::high_resolution_clock::now();

    // 1. base64 → 字节
    auto bytes = base64_decode(b64);
    if (bytes.empty()) {
        std::cout << "[error]图像 base64 解码为空[error/]" << std::endl;
        return;
    }

#ifdef HAS_OPENCV
    // 解码为 BGR Mat
    cv::Mat img = cv::imdecode(bytes, cv::IMREAD_COLOR);
    if (img.empty()) {
        std::cout << "[error]图像解码失败（非有效 jpg/png）[error/]" << std::endl;
        return;
    }
    int w = img.cols, h = img.rows;

    // BGR(HWC,uchar) → float HWC RGB（0-255）
    cv::Mat rgb;
    cv::cvtColor(img, rgb, cv::COLOR_BGR2RGB);
    std::vector<float> pixels(static_cast<size_t>(w) * h * 3);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            cv::Vec3b p = rgb.at<cv::Vec3b>(y, x);
            size_t idx = (static_cast<size_t>(y) * w + x) * 3;
            pixels[idx + 0] = static_cast<float>(p[0]);
            pixels[idx + 1] = static_cast<float>(p[1]);
            pixels[idx + 2] = static_cast<float>(p[2]);
        }
#else
    std::cout << "[error]此构建未启用 OpenCV，无法解码图像[error/]" << std::endl;
    return;
#endif

    // 2. 推理（统一黑盒入口；首次 run 时加载模型）
    AI::inference::inference_result res = builder.run(pixels, w, h);
    if (!res.ok()) {
        std::cout << "[error]" << res.error() << "[error/]" << std::endl;
        return;
    }
    auto dr = res.as<AI::inference::detect_result>();

    // 3. 绘制标注图 → PNG → base64（无 OpenCV 时为空串）
    std::string annot_b64;
#ifdef HAS_OPENCV
    {
        cv::Mat annotated = img.clone();
        for (const auto& d : dr.detections) {
            std::string label = d.label.empty() ? std::to_string(d.class_id) : d.label;
            cv::rectangle(annotated,
                          cv::Point(static_cast<int>(d.x1), static_cast<int>(d.y1)),
                          cv::Point(static_cast<int>(d.x2), static_cast<int>(d.y2)),
                          cv::Scalar(0, 255, 0), 2);
            float label_y = std::max(d.y1 - 4.0f, 0.0f);
            cv::putText(annotated, label,
                        cv::Point(static_cast<int>(d.x1), static_cast<int>(label_y)),
                        cv::FONT_HERSHEY_SIMPLEX, 0.6, cv::Scalar(0, 255, 0), 1);
        }
        std::vector<unsigned char> buf;
        if (cv::imencode(".png", annotated, buf)) annot_b64 = base64_encode(buf);
    }
#endif

    // 4. 每帧处理耗时
    auto t1 = std::chrono::high_resolution_clock::now();
    double time_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    // 5. 组装结果 JSON 并输出
    J result(J::object_type{});
    result["time_ms"] = time_ms;
    result["image"] = annot_b64;  // 空串表示无标注图
    J dets(J::array_type{});
    for (size_t i = 0; i < dr.detections.size(); ++i)
        dets[static_cast<size_t>(dets.size())] = det_to_json(dr.detections[i]);
    result["detections"] = std::move(dets);

    std::cout << "[result]" << result.serialize() << "[result/]" << std::endl;
}

}  // namespace

int main(int argc, char* argv[]) {
    parser::argparse::ArgumentParser parser("vision");
    parser.set_description("ai-cli 目标检测常驻工具：stdin 传入图像 base64，stdout 返回检测结果");
    parser.add_argument("--model", "-m").set_type<std::string>().set_default("")
        .set_help("模型名称（必填），模型目录为 <exe_dir>/res/models/<模型名>/");
    parser.add_argument("--conf").set_type<double>().set_default(0.5)
        .set_help("置信度阈值（默认 0.5）");
    parser.add_argument("--device").set_type<std::string>().set_default("cpu")
        .set_help("计算设备：cpu / rhi-gl / rhi-dx（默认 cpu）");
    parser.add_argument("--help", "-help").set_boolean().set_help("显示帮助信息");

    parser::argparse::Args args;
    try {
        args = parser.parse_args(argc, argv);
    } catch (const std::exception& e) {
        std::cerr << "[error]参数解析失败: " << e.what() << "[error/]\n";
        return 1;
    }

    std::string model_name = args.get_or<std::string>("--model", "");
    double conf = args.get_or<double>("--conf", 0.5);
    std::string device = args.get_or<std::string>("--device", "cpu");

    if (model_name.empty()) {
        std::cerr << "[error]未指定 --model[error/]\n";
        return 1;
    }

    // 初始化物理线程池（推理算子内部使用；scheduler 首次前向时会自行初始化）
    // 注：不在此显式 init——线程池单例析构与日志静态对象存在析构时序风险（见项目 memory），
    //     yolov8 推理内部 scheduler 足够自行就绪，避免工具进程退出时触发析构践踏。

    // 定位模型目录：<exe_dir>/res/models/<模型名>/
    auto exe_dir = file::get_executable_path().parent_path();
    auto models_dir = exe_dir / "res" / "models" / model_name;
    if (!fs::exists(models_dir) || !fs::is_directory(models_dir)) {
        std::cerr << "[error]模型目录不存在: " << models_dir.string() << "[error/]\n";
        return 2;
    }

    // 在目录内找一个可被推理框架识别的模型文件（.onnx/.pt/.json/.bin）
    std::string model_file;
    for (const auto& entry : fs::directory_iterator(models_dir)) {
        if (!entry.is_regular_file()) continue;
        std::string ext = entry.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char c) { return static_cast<char>(::tolower(c)); });
        if (ext == ".onnx" || ext == ".pt" || ext == ".json" || ext == ".bin") {
            auto probe = AI::inference::from(entry.path().string());
            if (probe.ok()) { model_file = entry.path().string(); break; }
        }
    }
    if (model_file.empty()) {
        std::cerr << "[error]模型目录内未找到可加载模型: " << models_dir.string() << "[error/]\n";
        return 2;
    }
    std::cerr << "[log]解析到模型文件: " << model_file << std::endl;
    std::cerr << "[log]模型: " << model_name << " | device: " << device
              << " | conf: " << conf << std::endl;

    // 构建推理构建器（延迟加载，首次 run 真正加载）
    AI::inference::inference_builder builder = AI::inference::from(model_file);
    builder.device(device).conf_threshold(static_cast<float>(conf));
    std::cerr << "[log]vision 就绪，等待输入图像 base64（空行/exit 退出）" << std::endl;

    // 常驻循环
    std::string line;
    while (std::getline(std::cin, line)) {
        std::string t = trim(line);
        if (t.empty()) continue;
        if (t == "exit" || t == "quit") break;
        run_once(t, builder);
    }

    std::cerr << "[log]vision 退出" << std::endl;
    return 0;
}