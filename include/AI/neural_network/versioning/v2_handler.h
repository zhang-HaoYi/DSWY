// v2_handler.h - V2 版本模型处理器
// 处理 V2 格式模型文件的加载、保存和转换
//
// 功能：
// - V2Handler V2 格式处理器实现（JSON配置加载/保存/转换）

#pragma once

#include "model_handler.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/network.h"

namespace AI::neural_network::versioning {

/// @brief V2 格式模型处理器（基于 JSON 配置）
class V2Handler : public ModelHandler {
public:
    explicit V2Handler(const ModelVersion& version);
    ~V2Handler() override = default;

    mylib::result<std::unique_ptr<Network>> load(const std::string& model_path) override;
    mylib::result<void> save(const Network& network, const std::string& model_path) override;
    mylib::result<std::unique_ptr<ModelHandler>> convert_to(const ModelVersion& target_version) override;

private:
    ModelVersion version_;
};

} // namespace AI::neural_network::versioning
