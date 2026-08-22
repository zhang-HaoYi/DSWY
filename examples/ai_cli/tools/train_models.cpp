/**
 * @file train_models.cpp
 * @brief ai-cli 模型训练工具
 *
 * 独立的模型训练命令行工具，供 ai-cli 服务端通过进程间通信（ProcessPipe）拉起调用。
 *
 * 功能：
 * - 支持传入训练模型名称（--model-name）
 * - 提供完整可配置参数体系（训练轮数、批次大小、学习率、隐含层等）
 * - 所有参数均设置合理默认值，未指定参数时仍可正常启动训练
 * - 输出结构化的可解析训练日志：`[train][事件] {json}`，
 *   供服务端训练输出解析服务转换为结构化数据
 *
 * 依赖（全部为本库模块）：
 *   mylib_ai_network（full_trainer 黑盒训练器）
 *   mylib_message（日志系统）
 */

#include <algorithm>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

// 本库头文件
#include "AI/network/api/network.h"
#include "AI/network/api/full_trainer.h"
#include "parser/argparse/argparse.hpp"
#include "message/print.hpp"

namespace {

/// 结构化训练日志输出前缀（服务端解析依赖此标记）
constexpr const char* TAG_START = "[train][start] ";
constexpr const char* TAG_EPOCH = "[train][epoch] ";
constexpr const char* TAG_DONE  = "[train][done] ";
constexpr const char* TAG_ERROR = "[train][error] ";

/**
 * @brief 生成一个可被服务端解析的 JSON 对象（仅整/浮点/字符串/数组字段）
 *
 * 此处不使用仓库 JSON 库，改用手工拼接，保证发送到 stdout 的格式绝对干净可解析，
 * 且不依赖额外链接（避免训练工具引入解析器依赖）。
 */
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

/// 拼接一组字段为 JSON 对象
std::string json_object(const std::vector<std::string>& fields) {
    std::string out = "{";
    for (size_t i = 0; i < fields.size(); ++i) {
        if (i) out += ",";
        out += fields[i];
    }
    out += "}";
    return out;
}

/// 带引号转义的字符串字段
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

/**
 * @brief 训练主流程（调用黑盒训练器 full_trainer::run）
 * @param model_name  模型名称（决定网络结构与激活函数）
 * @param epochs      训练轮数
 * @param batch_size  批次大小
 * @param learning_rate 学习率
 * @param hidden_size 隐含层神经元数
 * @param sample_count 合成样本数
 * @return 退出码
 */
static int run_training(const std::string& model_name, const std::string& model_category,
                        int epochs, int batch_size,
                        float learning_rate, int hidden_size, int sample_count) {
    // 输出训练开始信息（保持结构化日志格式）
    std::cout << TAG_START << json_object({
        str_field("model", model_name),
        json_field("epochs", epochs),
        json_field("batch_size", batch_size),
        json_field("learning_rate", learning_rate),
        json_field("hidden_size", hidden_size),
        json_field("samples", sample_count),
        json_field("input_dim", 4),
        json_field("output_dim", 3)
    }) << std::endl;

    // 构建黑盒训练配置
    AI::network::api::full_training_config config;
    config.model_name = model_name;
    config.model_category = model_category;  // "auto" / "mlp" / "yolov8"
    config.epochs = epochs;
    config.batch_size = batch_size;
    config.learning_rate = learning_rate;
    config.max_samples = sample_count;
    config.num_classes = 3;
    config.device = "cpu";
    config.model_format = AI::network::api::save_format::JSON;

    // 调用黑盒训练器
    auto result = AI::network::api::full_trainer::run(config);

    if (!result.success) {
        std::cout << TAG_ERROR << json_object({
            str_field("message", result.error_message)
        }) << std::endl;
        LOG_ERROR("训练失败: {}", result.error_message);
        return 1;
    }

    // 输出训练结束信息（保持结构化日志格式）
    int best_accuracy = result.history.train_accuracy.empty() ? 0
        : static_cast<int>(*std::max_element(result.history.train_accuracy.begin(),
                                              result.history.train_accuracy.end()));
    std::cout << TAG_DONE << json_object({
        str_field("status", "success"),
        json_field("best_accuracy", best_accuracy),
        json_field("total_time_s", result.total_time_seconds),
        str_field("model", model_name)
    }) << std::endl;

    LOG_INFO("训练完成，模型: {}, 最终损失: {}", model_name, result.final_loss);
    return 0;
}

/**
 * @brief 主函数
 */
int main(int argc, char* argv[]) {
    parser::argparse::ArgumentParser parser("train_models");
    parser.set_description("ai-cli 模型训练工具：支持 MLP/YOLOv8 黑盒训练");

    // 训练模型名称
    parser.add_argument("--model-name", "-m")
        .set_type<std::string>()
        .set_default("mlp")
        .set_help("训练模型名称（mlp/xor，默认 mlp）");

    // 训练轮数
    parser.add_argument("--epochs", "-e")
        .set_type<int>()
        .set_default(20)
        .set_help("训练轮数（默认 20）");

    // 批次大小
    parser.add_argument("--batch-size", "-b")
        .set_type<int>()
        .set_default(8)
        .set_help("批次大小（默认 8）");

    // 学习率
    parser.add_argument("--learning-rate", "--lr")
        .set_type<double>()
        .set_default(0.01)
        .set_help("学习率（默认 0.01）");

    // 隐含层神经元数
    parser.add_argument("--hidden-size", "-h")
        .set_type<int>()
        .set_default(16)
        .set_help("隐含层神经元数（默认 16）");

    // 样本数量
    parser.add_argument("--samples", "-s")
        .set_type<int>()
        .set_default(200)
        .set_help("合成样本数量（默认 200）");

    // 模型类别（传给黑盒训练器路由）
    parser.add_argument("--model-category")
        .set_type<std::string>()
        .set_default("auto")
        .set_help("模型类别：auto/mlp/yolov8（默认 auto）");

    // 帮助
    parser.add_argument("--help", "-help")
        .set_boolean()
        .set_help("显示帮助信息");

    parser::argparse::Args args;
    try {
        args = parser.parse_args(argc, argv);
    } catch (const std::exception& e) {
        std::cerr << "参数解析失败: " << e.what() << "\n";
        parser.print_help(std::cerr);
        return 1;
    }

    std::string model_name = args.get_or<std::string>("--model-name", "mlp");
    int epochs      = args.get_or<int>("--epochs", 20);
    int batch_size  = args.get_or<int>("--batch-size", 8);
    double lr       = args.get_or<double>("--learning-rate", 0.01);
    int hidden      = args.get_or<int>("--hidden-size", 16);
    int samples     = args.get_or<int>("--samples", 200);
    std::string model_category = args.get_or<std::string>("--model-category", "auto");

    // 参数校验与保护性默认
    if (epochs < 1)     epochs = 1;
    if (batch_size < 1) batch_size = 1;
    if (lr <= 0.0)      lr = 0.01;
    if (hidden < 4)     hidden = 4;
    if (samples < batch_size) samples = batch_size;

    return run_training(model_name, model_category, epochs, batch_size, static_cast<float>(lr),
                        hidden, samples);
}
