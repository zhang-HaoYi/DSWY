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
 *   mylib_ai_network（ann_network / dense_layer / loss / optimizer）
 *   mylib_message（日志系统）
 */

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <vector>

// 本库头文件
#include "AI/network/models/ann_network.h"
#include "AI/network/core/loss.h"
#include "parser/argparse/argparse.hpp"
#include "message/print.hpp"

using AI::network::models::ann_network;
namespace core = AI::network::core;   // core::aligned_vector / activate_type
namespace loss  = AI::network::core::loss;  // 损失函数命名空间别名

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

/**
 * @brief 生成合成多分类训练数据
 *
 * 输入 4 维、输出 3 类。标签由输入各维加权和的正负号组合决定，
 * 形成可分但带噪声的分布，用于演示训练与日志输出。
 */
void generate_synthetic_data(int count, int input_dim, int output_dim,
                             std::default_random_engine& rng,
                             std::vector<core::aligned_vector<float>>& xs,
                             std::vector<int>& labels) {
    std::uniform_real_distribution<float> dist(-2.0f, 2.0f);
    std::uniform_real_distribution<float> noise(0.0f, 0.2f);
    // 固定权重，保证标签可学
    std::vector<float> w(input_dim);
    for (int i = 0; i < input_dim; ++i) w[i] = dist(rng);

    xs.resize(static_cast<size_t>(count));
    labels.resize(static_cast<size_t>(count));

    for (int i = 0; i < count; ++i) {
        core::aligned_vector<float> sample(static_cast<size_t>(input_dim));
        float score = 0.0f;
        for (int d = 0; d < input_dim; ++d) {
            sample[static_cast<size_t>(d)] = dist(rng) + noise(rng);
            score += w[static_cast<size_t>(d)] * sample[static_cast<size_t>(d)];
        }
        // 将连续得分映射到 output_dim 个类别
        int label = static_cast<int>((score / (input_dim * 1.0f) + 1.0f) * 0.5f * (output_dim - 1));
        label = std::clamp(label, 0, output_dim - 1);
        xs[static_cast<size_t>(i)] = std::move(sample);
        labels[static_cast<size_t>(i)] = label;
    }
}

/**
 * @brief 计算一行 softmax 交叉熵在单样本上的预测类别（用于准确率）
 */
int argmax(const core::aligned_vector<float>& v) {
    int idx = 0;
    for (size_t i = 1; i < v.size(); ++i)
        if (v[i] > v[idx]) idx = static_cast<int>(i);
    return idx;
}

} // namespace

/**
 * @brief 训练主流程
 * @param model_name  模型名称（决定网络结构与激活函数）
 * @param epochs      训练轮数
 * @param batch_size  批次大小
 * @param learning_rate 学习率
 * @param hidden_size 隐含层神经元数
 * @param sample_count 合成样本数
 * @return 退出码
 */
static int run_training(const std::string& model_name, int epochs, int batch_size,
                        float learning_rate, int hidden_size, int sample_count) {
    const int input_dim = 4;
    const int output_dim = 3;

    std::default_random_engine rng(42u);

    // 1. 生成数据
    std::vector<core::aligned_vector<float>> xs;
    std::vector<int> labels;
    generate_synthetic_data(sample_count, input_dim, output_dim, rng, xs, labels);

    // 2. 构建网络（依据模型名称选择结构）
    using AI::network::core::activate_type;
    auto net = std::make_unique<ann_network>();
    if (model_name == "mlp") {
        net->add_dense_layer(input_dim, hidden_size, activate_type::_RELU);
        net->add_dense_layer(hidden_size, output_dim, activate_type::_LINEAR);
    } else if (model_name == "xor") {
        net->add_dense_layer(input_dim, 16, activate_type::_RELU);
        net->add_dense_layer(16, output_dim, activate_type::_LINEAR);
    } else {
        // 未知模型默认回退到 mlp
        net->add_dense_layer(input_dim, hidden_size, activate_type::_RELU);
        net->add_dense_layer(hidden_size, output_dim, activate_type::_LINEAR);
    }
    net->init_weights();
    net->set_optimizer(ann_network::_ADAM);

    // 3. 输出训练开始信息
    std::cout << TAG_START << json_object({
        str_field("model", model_name),
        json_field("epochs", epochs),
        json_field("batch_size", batch_size),
        json_field("learning_rate", learning_rate),
        json_field("hidden_size", hidden_size),
        json_field("samples", sample_count),
        json_field("input_dim", input_dim),
        json_field("output_dim", output_dim)
    }) << std::endl;

    const int num_batches = (sample_count + batch_size - 1) / batch_size;
    int best_accuracy = 0;
    auto train_begin = std::chrono::high_resolution_clock::now();

    // 4. 训练循环
    for (int epoch = 0; epoch < epochs; ++epoch) {
        float total_loss = 0.0f;
        int total_correct = 0;
        int processed = 0;

        for (int b = 0; b < num_batches; ++b) {
            int start_idx = b * batch_size;
            int cur_batch = std::min(batch_size, sample_count - start_idx);

            // 组装当前批次输入
            core::aligned_vector<float> batch_input;
            batch_input.reserve(static_cast<size_t>(cur_batch) * input_dim);
            std::vector<int> batch_labels;
            batch_labels.reserve(static_cast<size_t>(cur_batch));
            for (int s = 0; s < cur_batch; ++s) {
                const auto& sample = xs[static_cast<size_t>(start_idx + s)];
                batch_input.insert(batch_input.end(), sample.begin(), sample.end());
                batch_labels.push_back(labels[static_cast<size_t>(start_idx + s)]);
            }

            // 前向
            core::aligned_vector<float> logits =
                net->forward(batch_input, cur_batch);  // 尺寸 = cur_batch * output_dim

            // 计算损失与梯度（逐样本）
            core::aligned_vector<float> grad;
            grad.resize(static_cast<size_t>(cur_batch) * output_dim, 0.0f);
            float batch_loss = 0.0f;
            int batch_correct = 0;
            for (int s = 0; s < cur_batch; ++s) {
                auto begin = logits.begin() + s * output_dim;
                core::aligned_vector<float> sample_logits(begin, begin + output_dim);
                int target = batch_labels[static_cast<size_t>(s)];

                batch_loss += loss::cross_entropy_softmax(sample_logits, target);
                auto sg = loss::cross_entropy_softmax_grad(sample_logits, target);
                std::copy(sg.begin(), sg.end(), grad.begin() + s * output_dim);

                if (argmax(sample_logits) == target) ++batch_correct;
            }

            // 反向传播 + 权重更新
            net->backward(grad, cur_batch);
            net->update_weights(learning_rate);

            total_loss += batch_loss;
            total_correct += batch_correct;
            processed += cur_batch;
        }

        float avg_loss = total_loss / std::max(1, processed);
        int accuracy = static_cast<int>((static_cast<float>(total_correct) / std::max(1, processed)) * 100.0f);
        best_accuracy = std::max(best_accuracy, accuracy);

        // 5. 输出每轮结构化日志（含字段依赖：accuracy 依赖本轮 total_correct/processed）
        std::cout << TAG_EPOCH << json_object({
            json_field("epoch", epoch),
            json_field("total_epochs", epochs),
            json_field("loss", avg_loss),
            json_field("accuracy", accuracy),
            json_field("samples_processed", processed),
            json_field("lr", learning_rate)
        }) << std::endl;
    }

    auto train_end = std::chrono::high_resolution_clock::now();
    float total_time_s = std::chrono::duration<float>(train_end - train_begin).count();

    // 6. 输出训练结束信息
    std::cout << TAG_DONE << json_object({
        str_field("status", "success"),
        json_field("best_accuracy", best_accuracy),
        json_field("total_time_s", total_time_s),
        str_field("model", model_name)
    }) << std::endl;

    LOG_INFO("训练完成，模型: {}, 最佳准确率: {}%", model_name, best_accuracy);
    return 0;
}

/**
 * @brief 主函数
 */
int main(int argc, char* argv[]) {
    parser::argparse::ArgumentParser parser("train_models");
    parser.set_description("ai-cli 模型训练工具：合成数据 + 多层感知机(MLP)");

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

    // 参数校验与保护性默认
    if (epochs < 1)     epochs = 1;
    if (batch_size < 1) batch_size = 1;
    if (lr <= 0.0)      lr = 0.01;
    if (hidden < 4)     hidden = 4;
    if (samples < batch_size) samples = batch_size;

    return run_training(model_name, epochs, batch_size, static_cast<float>(lr),
                        hidden, samples);
}