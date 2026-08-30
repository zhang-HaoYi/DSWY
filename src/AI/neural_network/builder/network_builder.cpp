// network_builder.cpp - 网络构建器实现
// 从配置文件或 JSON 字符串构建神经网络
//
// 流程：
// 1. 通过 ConfigParser 解析配置
// 2. 验证配置合法性
// 3. 创建 BasicNetwork 实例
// 4. 逐个添加算子和损失函数

#include "AI/neural_network/builder/network_builder.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/basic/basic_network.h"

namespace AI::neural_network::builder {

mylib::result<std::unique_ptr<Network>> NetworkBuilder::from_config(const std::string& config_path) {
    auto config_result = ConfigParser::parse_network(config_path);
    if (!config_result.ok()) {
        return mylib::result<std::unique_ptr<Network>>::failure(
            config_result.error(), "解析配置文件失败: " + config_result.message());
    }

    auto& config = config_result.value();

    // 验证配置
    auto validate_result = ConfigParser::validate(config);
    if (!validate_result.ok()) {
        return mylib::result<std::unique_ptr<Network>>::failure(
            validate_result.error(), "配置验证失败: " + validate_result.message());
    }

    // 创建网络
    auto network = std::make_unique<BasicNetwork>(config.name, config.version);

    // 添加算子
    for (const auto& op_config : config.operators) {
        auto add_result = network->add_operator(op_config);
        if (!add_result.ok()) {
            return mylib::result<std::unique_ptr<Network>>::failure(
                add_result.error(), "添加算子 \"" + op_config.name + "\" 失败: " + add_result.message());
        }
    }

    // 设置损失函数
    if (!config.loss.type.empty()) {
        auto loss_result = network->set_loss(config.loss);
        if (!loss_result.ok()) {
            return mylib::result<std::unique_ptr<Network>>::failure(
                loss_result.error(), "设置损失函数 \"" + config.loss.type + "\" 失败: " + loss_result.message());
        }
    }

    return mylib::result<std::unique_ptr<Network>>::success(std::move(network));
}

mylib::result<std::unique_ptr<Network>> NetworkBuilder::from_json(const std::string& json_str) {
    // 解析 JSON 配置
    auto config_result = ConfigParser::parse_json(json_str);
    if (!config_result.ok()) {
        return mylib::result<std::unique_ptr<Network>>::failure(
            config_result.error(), "解析 JSON 配置失败: " + config_result.message());
    }

    auto& config = config_result.value();

    // 验证配置
    auto validate_result = ConfigParser::validate(config);
    if (!validate_result.ok()) {
        return mylib::result<std::unique_ptr<Network>>::failure(
            validate_result.error(), "配置验证失败: " + validate_result.message());
    }

    // 创建网络
    auto network = std::make_unique<BasicNetwork>(config.name, config.version);

    // 添加算子
    for (const auto& op_config : config.operators) {
        auto add_result = network->add_operator(op_config);
        if (!add_result.ok()) {
            return mylib::result<std::unique_ptr<Network>>::failure(
                add_result.error(), "添加算子 \"" + op_config.name + "\" 失败: " + add_result.message());
        }
    }

    // 设置损失函数
    if (!config.loss.type.empty()) {
        auto loss_result = network->set_loss(config.loss);
        if (!loss_result.ok()) {
            return mylib::result<std::unique_ptr<Network>>::failure(
                loss_result.error(), "设置损失函数 \"" + config.loss.type + "\" 失败: " + loss_result.message());
        }
    }

    return mylib::result<std::unique_ptr<Network>>::success(std::move(network));
}

mylib::result<void> NetworkBuilder::validate_config(const std::string& config_path) {
    auto config_result = ConfigParser::parse_network(config_path);
    if (!config_result.ok()) {
        return mylib::result<void>::failure(
            config_result.error(), config_result.message());
    }

    return ConfigParser::validate(config_result.value());
}

} // namespace AI::neural_network::builder
