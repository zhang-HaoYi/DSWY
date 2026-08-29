// basic_network.cpp - 基础网络实现
// 提供 Network 接口的配置驱动实现

#include "AI/neural_network/basic/basic_network.h"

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
    // 简化实现：返回 JSON 格式的网络名称和版本
    std::string json = R"({"name":")" + name_ + R"(","version":")" + version_
                     + R"(","operator_count":)" + std::to_string(operators_.size()) + "}";
    return mylib::result<std::string>::success(std::move(json));
}

mylib::result<void> BasicNetwork::deserialize(const std::string& /*data*/) {
    // 简化实现：暂不支持
    return mylib::result<void>::failure(
        mylib::error_code::unsupported, "BasicNetwork::deserialize 尚未实现");
}

} // namespace AI::neural_network
