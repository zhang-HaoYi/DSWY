/**
 * @file train_models.cpp
 * @brief ai-cli 模型训练工具
 *
 * 独立的模型训练命令行工具，供 ai-cli 服务端通过进程间通信（ProcessPipe）拉起调用。
 * 所有参数均映射至 full_training_config，由黑盒训练器 full_trainer::run() 统一执行。
 *
 * 依赖（全部为本库模块）：
 *   mylib_ai_network（full_trainer 黑盒训练器）
 *   mylib_message（日志系统）
 */

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

// 本库头文件
#include "AI/network/api/network.h"
#include "AI/network/api/full_trainer.h"
#include "parser/argparse/argparse.hpp"
#include "parser/json/json_value.h"
#include "message/print.hpp"

namespace {

/// 结构化训练日志输出前缀（服务端解析依赖此标记）
constexpr const char* TAG_START = "[train][start] ";
constexpr const char* TAG_EPOCH = "[train][epoch] ";
constexpr const char* TAG_DONE  = "[train][done] ";
constexpr const char* TAG_ERROR = "[train][error] ";

/// 手工拼接 JSON 字段（不依赖仓库 JSON 库，保证 stdout 格式干净可解析）
std::string json_field(const std::string& key, const std::string& value) {
    std::ostringstream oss;
    oss << "\"" << key << "\":\"" << value << "\"";
    return oss.str();
}

template <typename T>
std::string json_field(const std::string& key, T value) {
    std::ostringstream oss;
    oss << "\"" << key << "\":" << value;
    return oss.str();
}

std::string json_object(const std::vector<std::string>& fields) {
    std::string out = "{";
    for (size_t i = 0; i < fields.size(); ++i) {
        if (i) out += ",";
        out += fields[i];
    }
    out += "}";
    return out;
}

std::string str_field(const std::string& key, const std::string& value) {
    std::string v = value;
    std::string escaped;
    for (char c : v) {
        if (c == '"' || c == '\\') escaped += '\\';
        escaped += c;
    }
    return json_field(key, escaped);
}

} // namespace

/// 从环境变量读取字符串（备用）
static std::string env_or(const char* env_key, const std::string& fallback) {
    const char* val = std::getenv(env_key);
    return (val && val[0] != '\0') ? std::string(val) : fallback;
}

/// 从 JSON 配置文件加载参数（绕过 Windows Unicode 传参问题）
static bool load_config_from_file(const std::string& path,
                                  AI::network::api::full_training_config& cfg) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) return false;
    std::string content((std::istreambuf_iterator<char>(ifs)),
                         std::istreambuf_iterator<char>());
    auto jv = parser::json::json_value::parse(content);
    if (jv.is_null() || !jv.is_object()) return false;

    auto& obj = jv.as_object();
    auto str = [&](const char* k, const std::string& def) -> std::string {
        auto it = obj.find(k);
        return (it != obj.end() && it->second.is_string()) ? it->second.as_string() : def;
    };
    auto num = [&](const char* k, int def) -> int {
        auto it = obj.find(k);
        return (it != obj.end() && it->second.is_number()) ? static_cast<int>(it->second.as_number()) : def;
    };
    auto fl = [&](const char* k, float def) -> float {
        auto it = obj.find(k);
        return (it != obj.end() && it->second.is_number()) ? static_cast<float>(it->second.as_number()) : def;
    };
    auto bl = [&](const char* k, bool def) -> bool {
        auto it = obj.find(k);
        return (it != obj.end() && it->second.is_boolean()) ? it->second.as_bool() : def;
    };

    cfg.model_name      = str("model_name", cfg.model_name);
    cfg.model_category  = str("model_category", cfg.model_category);
    cfg.yaml_path       = str("yaml_path", cfg.yaml_path);
    cfg.dataset_path    = str("dataset_path", cfg.dataset_path);
    cfg.output_dir      = str("output_dir", cfg.output_dir);
    cfg.device          = str("device", cfg.device);
    cfg.num_classes     = num("num_classes", cfg.num_classes);
    cfg.img_size        = num("img_size", cfg.img_size);
    cfg.epochs          = num("epochs", cfg.epochs);
    cfg.batch_size      = num("batch_size", cfg.batch_size);
    cfg.max_samples     = num("max_samples", cfg.max_samples);
    cfg.warmup_epochs   = num("warmup_epochs", cfg.warmup_epochs);
    cfg.max_detections  = num("max_detections", cfg.max_detections);
    cfg.validation_freq = num("validation_freq", cfg.validation_freq);
    cfg.val_images      = num("val_images", cfg.val_images);
    cfg.learning_rate   = fl("learning_rate", cfg.learning_rate);
    cfg.grad_clip_norm  = fl("grad_clip_norm", cfg.grad_clip_norm);
    cfg.conf_threshold  = fl("conf_threshold", cfg.conf_threshold);
    cfg.iou_threshold   = fl("iou_threshold", cfg.iou_threshold);
    cfg.download_images = bl("download_images", cfg.download_images);
    cfg.cosine_annealing = bl("cosine_annealing", cfg.cosine_annealing);

    std::string fmt_str = str("model_format", "auto");
    if (fmt_str == "json")       cfg.model_format = AI::network::api::save_format::JSON;
    else if (fmt_str == "binary")   cfg.model_format = AI::network::api::save_format::BINARY;
    else if (fmt_str == "onnx")      cfg.model_format = AI::network::api::save_format::ONNX;
    else if (fmt_str == "pytorch")  cfg.model_format = AI::network::api::save_format::PYTORCH;
    else if (fmt_str == "all")      cfg.model_format = AI::network::api::save_format::ALL;
    else                            cfg.model_format = AI::network::api::save_format::AUTO;

    return true;
}

/**
 * @brief 训练主流程（经 network::train_from_config 转发到黑盒训练器 full_trainer::run）
 */
static int run_training(AI::network::api::full_training_config config) {
    // 图像下载强制开启：数据集以 NDJSON 提供图像地址，若关闭则加载数据集不下载照片，训练无数据可依
    config.download_images = true;

    // 设备名归一化：前端下拉提供的 "rhi-dx" 与训练器契约 "rhi-dx12" 不一致，统一到标准名
    // （覆盖前端/json/CLI 全部来源，避免 init_device 因"未知设备"导致训练失败）
    if (config.device == "rhi-dx") config.device = "rhi-dx12";

    // 输出训练开始信息（保持结构化日志格式）
    std::cout << TAG_START << json_object({
        str_field("model", config.model_name),
        str_field("category", config.model_category),
        str_field("device", config.device),
        json_field("epochs", config.epochs),
        json_field("batch_size", config.batch_size),
        json_field("learning_rate", static_cast<double>(config.learning_rate)),
        json_field("max_samples", config.max_samples),
        str_field("dataset", config.dataset_path),
        str_field("yaml", config.yaml_path)
    }) << std::endl;

    // 调用黑盒训练器（network::train_from_config 为 full_trainer::run 的转发封装）
    auto result = AI::network::network::train_from_config(config);

    if (!result.success) {
        std::cout << TAG_ERROR << json_object({
            str_field("message", result.error_message)
        }) << std::endl;
        LOG_ERROR("训练失败: {}", result.error_message);
        return 1;
    }

    // 输出训练结束信息
    int best_accuracy = result.history.train_accuracy.empty() ? 0
        : static_cast<int>(*std::max_element(result.history.train_accuracy.begin(),
                                              result.history.train_accuracy.end()));
    std::cout << TAG_DONE << json_object({
        str_field("status", "success"),
        json_field("best_accuracy", best_accuracy),
        json_field("total_time_s", result.total_time_seconds),
        str_field("model", config.model_name)
    }) << std::endl;

    LOG_INFO("训练完成，模型: {}, 最终损失: {}", config.model_name, result.final_loss);
    return 0;
}

int main(int argc, char* argv[]) {
    parser::argparse::ArgumentParser parser("train_models");
    parser.set_description("ai-cli 模型训练工具：支持 MLP/YOLOv8 黑盒训练");

    // ═══════════════ 模型 ═══════════════
    parser.add_argument("--model-name", "-m")
        .set_type<std::string>().set_default("mlp")
        .set_help("模型名称（用于输出目录命名，默认 mlp）");
    parser.add_argument("--model-category")
        .set_type<std::string>().set_default("auto")
        .set_help("模型类别：auto/mlp/yolov8（默认 auto，auto 按 YAML 有无自动推断）");
    parser.add_argument("--yaml-path")
        .set_type<std::string>().set_default("")
        .set_help("YOLOv8 YAML 配置文件路径（yolov8 模式必需）");
    parser.add_argument("--num-classes")
        .set_type<int>().set_default(0)
        .set_help("类别数（0=由 YAML/模型自动决定，默认 0）");
    parser.add_argument("--img-size")
        .set_type<int>().set_default(640)
        .set_help("输入图像尺寸（YOLOv8 letterbox 目标大小，默认 640）");

    // ═══════════════ 数据集 ═══════════════
    parser.add_argument("--dataset-path")
        .set_type<std::string>().set_default("")
        .set_help("NDJSON 数据集文件路径（YOLOv8 模式必需）");
    parser.add_argument("--download-images")
        .set_boolean().set_help("是否下载远程图像（默认 true）");

    // ═══════════════ 训练 ═══════════════
    parser.add_argument("--epochs", "-e")
        .set_type<int>().set_default(50)
        .set_help("训练轮数（默认 50）");
    parser.add_argument("--batch-size", "-b")
        .set_type<int>().set_default(16)
        .set_help("批次大小（默认 16）");
    parser.add_argument("--learning-rate", "--lr")
        .set_type<double>().set_default(0.01)
        .set_help("学习率（默认 0.01）");
    parser.add_argument("--max-samples")
        .set_type<int>().set_default(0)
        .set_help("最大训练样本数（0=不限制，默认 0）");
    parser.add_argument("--warmup-epochs")
        .set_type<int>().set_default(0)
        .set_help("学习率预热轮数（0=不预热，默认 0）");
    parser.add_argument("--cosine-annealing")
        .set_boolean().set_help("启用余弦退火学习率调度（默认 true）");
    parser.add_argument("--grad-clip-norm")
        .set_type<double>().set_default(100.0)
        .set_help("梯度裁剪阈值（0=禁用，默认 100）");

    // ═══════════════ 设备 ═══════════════
    parser.add_argument("--device")
        .set_type<std::string>().set_default("cpu")
        .set_help("计算设备：cpu / rhi-gl / rhi-dx12（默认 cpu）");

    // ═══════════════ 后处理（YOLOv8 推理） ═══════════════
    parser.add_argument("--conf-threshold")
        .set_type<double>().set_default(0.25)
        .set_help("置信度阈值（默认 0.25）");
    parser.add_argument("--iou-threshold")
        .set_type<double>().set_default(0.45)
        .set_help("NMS IoU 阈值（默认 0.45）");
    parser.add_argument("--max-detections")
        .set_type<int>().set_default(300)
        .set_help("最大检测数 Top-K（默认 300）");

    // ═══════════════ 验证 ═══════════════
    parser.add_argument("--validation-freq")
        .set_type<int>().set_default(5)
        .set_help("验证间隔，每 N 轮验证一次（0=不验证，默认 5）");
    parser.add_argument("--val-images")
        .set_type<int>().set_default(0)
        .set_help("验证图片数量（0=自动随机抽取，默认 0）");

    // ═══════════════ 输出 ═══════════════
    parser.add_argument("--output-dir")
        .set_type<std::string>().set_default("")
        .set_help("输出目录（空=自动，位于 exe_dir/res/models/<model_name>/）");

    // ═══════════════ 模型保存 ═══════════════
    parser.add_argument("--model-format")
        .set_type<std::string>().set_default("auto")
        .set_help("模型保存格式：auto/json/binary/onnx/pytorch/all（默认 auto）");

    // MLP 专用
    parser.add_argument("--hidden-size", "-h")
        .set_type<int>().set_default(16)
        .set_help("MLP 隐含层神经元数（仅 MLP 模式，默认 16）");
    parser.add_argument("--samples", "-s")
        .set_type<int>().set_default(200)
        .set_help("MLP 合成样本数量（仅 MLP 模式，默认 200）");

    parser.add_argument("--help", "-help")
        .set_boolean().set_help("显示帮助信息");

    // ═══════════════ 配置文件（绕过 Unicode 传参问题） ═══════════════
    parser.add_argument("--config")
        .set_type<std::string>().set_default("")
        .set_help("JSON 配置文件路径（覆盖所有命令行参数）");

    // ── 解析参数 ──
    parser::argparse::Args args;
    try {
        args = parser.parse_args(argc, argv);
    } catch (const std::exception& e) {
        std::cerr << "参数解析失败: " << e.what() << "\n";
        parser.print_help(std::cerr);
        return 1;
    }

    // 初始化物理线程池
    auto& pool = thread::get_pool();
    if (!pool.is_initialized()) {
            pool.init();  // 使用默认参数：hardware_concurrency() 核心线程，allow_expand=true
            print(MES::_inf, "<test_yolov8> 物理线程池已初始化，核心线程数: {}", pool.core_threads());
    }
    // ── 构建 full_training_config ──
    AI::network::api::full_training_config config;

    // 优先从配置文件加载（绕过 Windows Unicode 传参问题）
    std::string config_file = args.get_or<std::string>("--config", "");
    if (!config_file.empty()) {
        if (!load_config_from_file(config_file, config)) {
            std::cerr << "配置文件加载失败: " << config_file << "\n";
            return 1;
        }
        // 读取完毕，删除临时配置文件
        std::error_code ec;
        std::filesystem::remove(config_file, ec);

        // 固定值
        config.grad_clip_norm = 7000.0f;

    }

    // CLI 参数覆盖配置文件（仅 --config 未使用时生效，避免默认值覆盖配置文件）
    if (config_file.empty()) {
        if (args.has("--model-name"))       config.model_name      = args.get_or<std::string>("--model-name", "mlp");
        if (args.has("--model-category"))   config.model_category  = args.get_or<std::string>("--model-category", "auto");
        if (args.has("--yaml-path"))        config.yaml_path       = args.get_or<std::string>("--yaml-path", "");
        if (args.has("--num-classes"))      config.num_classes     = args.get_or<int>("--num-classes", 0);
        if (args.has("--img-size"))         config.img_size        = args.get_or<int>("--img-size", 640);
        if (args.has("--dataset-path"))     config.dataset_path    = args.get_or<std::string>("--dataset-path", "");
        if (args.has("--download-images"))  config.download_images = true;
        if (args.has("--epochs"))           config.epochs          = args.get_or<int>("--epochs", 50);
        if (args.has("--batch-size"))       config.batch_size      = args.get_or<int>("--batch-size", 16);
        if (args.has("--learning-rate"))    config.learning_rate   = static_cast<float>(args.get_or<double>("--learning-rate", 0.01));
        if (args.has("--max-samples"))      config.max_samples     = args.get_or<int>("--max-samples", 0);
        if (args.has("--warmup-epochs"))    config.warmup_epochs   = args.get_or<int>("--warmup-epochs", 0);
        if (args.has("--cosine-annealing")) config.cosine_annealing = true;
        if (args.has("--grad-clip-norm"))   config.grad_clip_norm  = static_cast<float>(args.get_or<double>("--grad-clip-norm", 7000.0));
        if (args.has("--device"))           config.device          = args.get_or<std::string>("--device", "cpu");
        if (args.has("--conf-threshold"))   config.conf_threshold  = static_cast<float>(args.get_or<double>("--conf-threshold", 0.25));
        if (args.has("--iou-threshold"))    config.iou_threshold   = static_cast<float>(args.get_or<double>("--iou-threshold", 0.45));
        if (args.has("--max-detections"))   config.max_detections  = args.get_or<int>("--max-detections", 300);
        if (args.has("--validation-freq"))  config.validation_freq = args.get_or<int>("--validation-freq", 5);
        if (args.has("--val-images"))       config.val_images      = args.get_or<int>("--val-images", 0);
        if (args.has("--output-dir"))       config.output_dir      = args.get_or<std::string>("--output-dir", "");
    }

    // 模型保存格式
    std::string fmt_str = args.get_or<std::string>("--model-format", "auto");
    if (fmt_str == "json")       config.model_format = AI::network::api::save_format::JSON;
    else if (fmt_str == "binary")   config.model_format = AI::network::api::save_format::BINARY;
    else if (fmt_str == "onnx")     config.model_format = AI::network::api::save_format::ONNX;
    else if (fmt_str == "pytorch")  config.model_format = AI::network::api::save_format::PYTORCH;
    else if (fmt_str == "all")      config.model_format = AI::network::api::save_format::ALL;
    else                            config.model_format = AI::network::api::save_format::AUTO;

    return run_training(config);
}
