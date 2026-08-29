// operator.h - 神经网络算子接口定义
// 提供可插拔的算子基类和配置结构
//
// 功能：
// - OperatorConfig 算子配置（类型、参数、名称）
// - OperatorBase 算子抽象基类（有状态前向/反向、参数统一访问、序列化）
// - OperatorFactory 算子工厂函数类型（用于插件注册）
//
// 设计说明（有状态可训练模型）：
// - 算子内建可训练参数（Parameter），不再由 config 传入权重
// - 提供 parameters()/param_grads() 统一访问，供优化器与检查点使用
// - 全程 mylib::result，不抛异常

#pragma once

#include <string>
#include <memory>
#include <map>
#include <any>
#include <vector>
#include <random>
#include <functional>
#include "mylib/result.hpp"
#include "AI/neural_network/basic/parameter.h"

namespace AI::neural_network {

// 前向声明
class Tensor;

// 算子配置（结构/超参，不含学习权重）
struct OperatorConfig {
    std::string type;                           // 算子类型
    std::map<std::string, std::any> params;     // 结构/超参（如 in/out、kernel_size）
    std::string name;                           // 算子名称（可选）
};

// 算子基类（有状态可训练）
class OperatorBase {
public:
    virtual ~OperatorBase() = default;

    // 前向传播（用内部参数）
    virtual mylib::result<Tensor> forward(const Tensor& input) = 0;

    // 反向传播（回填内部参数梯度，返回输入侧梯度）
    virtual mylib::result<Tensor> backward(const Tensor& grad_output) = 0;

    // 参数统一访问：可训练参数列表（含权重+偏置）
    virtual const std::vector<Parameter*>& parameters() = 0;

    // 获取算子类型
    virtual std::string type() const = 0;

    // 获取参数个数（等价于 parameters().size()）
    virtual size_t param_count() const {
        return const_cast<OperatorBase*>(this)->parameters().size();
    }

    // 参数初始化
    virtual mylib::result<void> init_params(std::mt19937& rng) = 0;

    // 序列化/反序列化（保存配置，不含权重——权重走参数接口）
    virtual mylib::result<std::string> serialize() const = 0;
    virtual mylib::result<void> deserialize(const std::string& data) = 0;
};

// 算子工厂函数类型
using OperatorFactory = std::function<std::unique_ptr<OperatorBase>()>;

} // namespace AI::neural_network