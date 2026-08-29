// network.h - 神经网络接口定义
// 提供网络抽象基类，管理算子链和损失函数
//
// 功能：
// - Network 网络抽象基类（添加算子/设置损失/序列化）
// - NetworkBuilder 网络构建器（从配置/JSON构建网络）

#pragma once

#include <string>
#include <memory>
#include <vector>
#include "mylib/result.hpp"
#include "operator.h"
#include "loss.h"

namespace AI::neural_network {

// 网络接口
class Network {
public:
    virtual ~Network() = default;

    // 添加算子
    virtual mylib::result<void> add_operator(const OperatorConfig& config) = 0;

    // 设置损失函数
    virtual mylib::result<void> set_loss(const LossConfig& config) = 0;

    // 获取算子数量
    virtual size_t operator_count() const = 0;

    // 获取网络名称
    virtual std::string name() const = 0;

    // 获取网络版本
    virtual std::string version() const = 0;

    // 序列化网络配置
    virtual mylib::result<std::string> serialize() const = 0;

    // 反序列化网络配置
    virtual mylib::result<void> deserialize(const std::string& data) = 0;
};

// 网络构建器
class NetworkBuilder {
public:
    static mylib::result<std::unique_ptr<Network>> from_config(const std::string& config_path);
    static mylib::result<std::unique_ptr<Network>> from_json(const std::string& json_str);
    static mylib::result<void> validate_config(const std::string& config_path);
};

} // namespace AI::neural_network
