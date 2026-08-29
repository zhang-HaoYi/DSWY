// v2_handler.cpp - V2 版本模型处理器实现
// V2 格式基于 JSON 配置的加载、保存和版本转换

#include "AI/neural_network/versioning/v2_handler.h"

namespace AI::neural_network::versioning {

V2Handler::V2Handler(const ModelVersion& version) : version_(version) {}

mylib::result<std::unique_ptr<Network>> V2Handler::load(const std::string& model_path) {
    // V2 格式加载：通过 NetworkBuilder 从 JSON 配置构建网络
    // NetworkBuilder::from_config 在 Task 6 中实现，此处作为依赖引用
    return mylib::result<std::unique_ptr<Network>>::failure(
        mylib::error_code::unsupported, "V2格式加载依赖 NetworkBuilder，待集成");
}

mylib::result<void> V2Handler::save(const Network& /*network*/, const std::string& /*model_path*/) {
    // V2 格式保存：预留接口，待后续实现
    return mylib::result<void>::failure(
        mylib::error_code::unsupported, "V2格式保存未实现");
}

mylib::result<std::unique_ptr<ModelHandler>> V2Handler::convert_to(const ModelVersion& target_version) {
    if (target_version.major == 2) {
        return mylib::result<std::unique_ptr<ModelHandler>>::success(
            std::make_unique<V2Handler>(target_version));
    }
    return mylib::result<std::unique_ptr<ModelHandler>>::failure(
        mylib::error_code::unsupported, "版本转换未实现");
}

} // namespace AI::neural_network::versioning
