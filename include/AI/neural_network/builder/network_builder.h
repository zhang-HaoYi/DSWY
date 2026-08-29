// network_builder.h - 网络构建器接口
// 从配置文件或 JSON 字符串构建神经网络
//
// 功能：
// - from_config 从配置文件路径构建网络
// - from_json 从 JSON 字符串构建网络
// - validate_config 验证配置文件合法性

#pragma once

#include <string>
#include <memory>
#include "mylib/result.hpp"
#include "AI/neural_network/core/network.h"

namespace AI::neural_network::builder {

// 网络构建器
class NetworkBuilder {
public:
    // 从配置文件构建网络
    static mylib::result<std::unique_ptr<Network>> from_config(const std::string& config_path);

    // 从 JSON 字符串构建网络
    static mylib::result<std::unique_ptr<Network>> from_json(const std::string& json_str);

    // 验证配置文件
    static mylib::result<void> validate_config(const std::string& config_path);
};

} // namespace AI::neural_network::builder
