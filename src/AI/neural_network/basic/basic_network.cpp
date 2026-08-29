// basic_network.cpp - 基础网络实现
// 提供 Network 接口的配置驱动实现

#include "AI/neural_network/basic/basic_network.h"
#include <nlohmann/json.hpp>

namespace AI::neural_network {

BasicNetwork::BasicNetwork(std::string name, std::string version)
    : name_(std::move(name))
    , version_(std::move(version)) {}

mylib::result<void> BasicNetwork::add_operator(const OperatorConfig& config) {
    operators_.push_back(config);
    return mylib::result<void>::success();
}

mylib::result<void> BasicNetwork::set_loss(const LossConfig& config) {
    loss_ = config;
    return mylib::result<void>::success();
}

size_t BasicNetwork::operator_count() const {
    return operators_.size();
}

std::string BasicNetwork::name() const {
    return name_;
}

std::string BasicNetwork::version() const {
    return version_;
}

mylib::result<std::string> BasicNetwork::serialize() const {
    // 使用nlohmann::json避免注入漏洞
    nlohmann::json j;
    j["name"] = name_;
    j["version"] = version_;
    j["operator_count"] = operators_.size();

    // 添加算子配置
    nlohmann::json operators_json = nlohmann::json::array();
    for (const auto& op : operators_) {
        nlohmann::json op_json;
        op_json["type"] = op.type;
        op_json["name"] = op.name;
        operators_json.push_back(op_json);
    }
    j["operators"] = operators_json;

    // 添加损失函数配置
    if (!loss_.type.empty()) {
        nlohmann::json loss_json;
        loss_json["type"] = loss_.type;
        j["loss"] = loss_json;
    }

    return mylib::result<std::string>::success(j.dump(4));
}

mylib::result<void> BasicNetwork::deserialize(const std::string& /*data*/) {
    // 简化实现：暂不支持
    return mylib::result<void>::failure(
        mylib::error_code::unsupported, "BasicNetwork::deserialize 尚未实现");
}

} // namespace AI::neural_network
