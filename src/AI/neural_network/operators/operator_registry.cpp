// operator_registry.cpp - 算子注册表实现
// 提供全局算子注册表的单例管理和线程安全操作

#include "AI/neural_network/registry/operator_registry.h"
#include <sstream>

namespace AI::neural_network::registry {

OperatorRegistry& OperatorRegistry::instance() {
    static OperatorRegistry registry;
    return registry;
}

void OperatorRegistry::register_operator(const std::string& type, OperatorFactory factory) {
    auto& inst = instance();
    std::lock_guard<std::mutex> lock(inst.mutex_);
    inst.factories_[type] = std::move(factory);
}

mylib::result<std::unique_ptr<OperatorBase>> OperatorRegistry::create(const std::string& type) {
    auto& inst = instance();
    std::lock_guard<std::mutex> lock(inst.mutex_);

    auto it = inst.factories_.find(type);
    if (it == inst.factories_.end()) {
        return mylib::result<std::unique_ptr<OperatorBase>>::failure(
            mylib::error_code::not_found,
            "算子未注册: " + type);
    }

    return mylib::result<std::unique_ptr<OperatorBase>>::success(it->second());
}

bool OperatorRegistry::has_operator(const std::string& type) {
    auto& inst = instance();
    std::lock_guard<std::mutex> lock(inst.mutex_);
    return inst.factories_.find(type) != inst.factories_.end();
}

std::vector<std::string> OperatorRegistry::registered_types() {
    auto& inst = instance();
    std::lock_guard<std::mutex> lock(inst.mutex_);
    std::vector<std::string> types;
    types.reserve(inst.factories_.size());
    for (const auto& [type, _] : inst.factories_) {
        types.push_back(type);
    }
    return types;
}

void OperatorRegistry::clear() {
    auto& inst = instance();
    std::lock_guard<std::mutex> lock(inst.mutex_);
    inst.factories_.clear();
}

} // namespace AI::neural_network::registry
