// v1_handler.cpp - V1 版本模型处理器实现
// V1 格式的加载、保存和版本转换（预留接口）

#include "AI/neural_network/versioning/v1_handler.h"

namespace AI::neural_network::versioning {

V1Handler::V1Handler(const ModelVersion& version) : version_(version) {}

mylib::result<std::unique_ptr<Network>> V1Handler::load(const std::string& /*model_path*/) {
    // V1 格式加载：预留接口，待后续实现
    return mylib::result<std::unique_ptr<Network>>::failure(
        mylib::error_code::unsupported, "V1格式加载未实现");
}

mylib::result<void> V1Handler::save(const Network& /*network*/, const std::string& /*model_path*/) {
    // V1 格式保存：预留接口，待后续实现
    return mylib::result<void>::failure(
        mylib::error_code::unsupported, "V1格式保存未实现");
}

mylib::result<std::unique_ptr<ModelHandler>> V1Handler::convert_to(const ModelVersion& /*target_version*/) {
    // V1 版本转换：预留接口，待后续实现
    return mylib::result<std::unique_ptr<ModelHandler>>::failure(
        mylib::error_code::unsupported, "版本转换未实现");
}

} // namespace AI::neural_network::versioning
