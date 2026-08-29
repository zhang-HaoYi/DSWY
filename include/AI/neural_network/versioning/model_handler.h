// model_handler.h - 模型处理器抽象接口
// 定义模型加载、保存、版本转换的统一接口
//
// 功能：
// - ModelHandler 模型处理器抽象基类（load/save/convert_to）

#pragma once

#include <string>
#include <memory>
#include "mylib/result.hpp"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/network.h"

namespace AI::neural_network::versioning {

/// @brief 模型处理器抽象基类
/// 每个版本对应一个处理器实现，负责该版本格式的加载/保存/转换
class ModelHandler {
public:
    virtual ~ModelHandler() = default;

    /// @brief 加载模型文件并返回 Network 实例
    virtual mylib::result<std::unique_ptr<Network>> load(const std::string& model_path) = 0;

    /// @brief 将 Network 保存到指定路径
    virtual mylib::result<void> save(const Network& network, const std::string& model_path) = 0;

    /// @brief 转换到目标版本，返回目标版本的处理器
    virtual mylib::result<std::unique_ptr<ModelHandler>> convert_to(const ModelVersion& target_version) = 0;
};

} // namespace AI::neural_network::versioning
