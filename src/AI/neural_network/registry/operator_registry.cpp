// operator_registry.cpp - 算子注册表实现
// 基于 runtime::registry::TypeRegistry 实现算子的插件化注册和创建

#include "AI/neural_network/registry/operator_registry.h"
#include "runtime/registry/type_registry.hpp"

namespace AI::neural_network::registry {

runtime::registry::TypeRegistry& OperatorRegistry::get_registry() {
    static runtime::registry::TypeRegistry registry;
    return registry;
}

mylib::result<void> OperatorRegistry::register_operator(const std::string& type,
                                                        OperatorFactory factory) {
    // 将 OperatorFactory（返回 unique_ptr）包装为 TypeRegistry 需要的 shared_ptr<void> 工厂
    auto wrapped_factory = [factory = std::move(factory)]() -> std::shared_ptr<void> {
        std::unique_ptr<OperatorBase> ptr = factory();
        return std::shared_ptr<OperatorBase>(ptr.release());
    };

    return get_registry().register_creator(type, wrapped_factory);
}

mylib::result<std::shared_ptr<OperatorBase>> OperatorRegistry::create(const std::string& type) {
    auto result = get_registry().create(type);
    if (!result.ok()) {
        return mylib::result<std::shared_ptr<OperatorBase>>::failure(
            result.error(), result.message());
    }

    auto shared_ptr = std::static_pointer_cast<OperatorBase>(result.value());
    return mylib::result<std::shared_ptr<OperatorBase>>::success(std::move(shared_ptr));
}

std::vector<std::string> OperatorRegistry::registered_types() {
    return get_registry().names();
}

bool OperatorRegistry::is_registered(const std::string& type) {
    return get_registry().has(type);
}

} // namespace AI::neural_network::registry
