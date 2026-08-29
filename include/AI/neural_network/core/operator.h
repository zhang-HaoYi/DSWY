// operator.h - 神经网络算子接口定义
// 提供可插拔的算子基类和配置结构
//
// 功能：
// - OperatorConfig 算子配置（类型、参数、名称）
// - OperatorBase 算子抽象基类（前向/反向/序列化）
// - OperatorFactory 算子工厂函数类型（用于插件注册）

#pragma once

#include <string>
#include <memory>
#include <map>
#include <any>
#include <vector>
#include <functional>
#include "mylib/result.hpp"

namespace AI::neural_network {

// 前向声明
class Tensor;

// 算子配置
struct OperatorConfig {
    std::string type;                           // 算子类型
    std::map<std::string, std::any> params;     // 参数
    std::string name;                           // 算子名称（可选）
};

// 算子基类
class OperatorBase {
public:
    virtual ~OperatorBase() = default;

    // 前向传播
    virtual mylib::result<Tensor> forward(const Tensor& input, const OperatorConfig& config) = 0;

    // 反向传播
    virtual mylib::result<Tensor> backward(const Tensor& grad, const OperatorConfig& config) = 0;

    // 获取算子类型
    virtual std::string type() const = 0;

    // 获取参数数量
    virtual size_t param_count() const = 0;

    // 序列化/反序列化
    virtual mylib::result<std::string> serialize() const = 0;
    virtual mylib::result<void> deserialize(const std::string& data) = 0;
};

// 算子工厂函数类型
using OperatorFactory = std::function<std::unique_ptr<OperatorBase>()>;

} // namespace AI::neural_network
