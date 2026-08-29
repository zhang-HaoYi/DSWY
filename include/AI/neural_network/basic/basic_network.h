// basic_network.h - 基础网络实现
// Network 接口的直接实现，用于配置驱动的网络构建
//
// 功能：
// - BasicNetwork 存储算子列表和损失函数
// - 提供 name/version/operator_count 等基础查询
// - 支持 add_operator / set_loss 构建网络

#pragma once

#include <string>
#include <vector>
#include "AI/neural_network/core/network.h"

namespace AI::neural_network {

// 基础网络实现：直接持有配置数据，不做实际计算
class BasicNetwork : public Network {
public:
    explicit BasicNetwork(std::string name, std::string version);

    // Network 接口实现
    mylib::result<void> add_operator(const OperatorConfig& config) override;
    mylib::result<void> set_loss(const LossConfig& config) override;
    size_t operator_count() const override;
    std::string name() const override;
    std::string version() const override;
    mylib::result<std::string> serialize() const override;
    mylib::result<void> deserialize(const std::string& data) override;

private:
    std::string name_;
    std::string version_;
    std::vector<OperatorConfig> operators_;
    LossConfig loss_;
};

} // namespace AI::neural_network
