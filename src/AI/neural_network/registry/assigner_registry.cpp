// assigner_registry.cpp - 目标分配器注册表实现
// 基于 runtime::registry::TypeRegistry 实现分配器的插件化注册和创建

#include "AI/neural_network/registry/assigner_registry.h"
#include "runtime/registry/type_registry.hpp"

namespace AI::neural_network::registry {

runtime::registry::TypeRegistry& AssignerRegistry::get_registry() {
    static runtime::registry::TypeRegistry registry;
    return registry;
}

mylib::result<void> AssignerRegistry::register_assigner(const std::string& type,
                                                        training::AssignerFactory factory) {
    // 将 AssignerFactory（返回 unique_ptr）包装为 TypeRegistry 需要的 shared_ptr<void> 工厂
    auto wrapped_factory = [factory = std::move(factory)]() -> std::shared_ptr<void> {
        std::unique_ptr<training::AssignerBase> ptr = factory();
        return std::shared_ptr<training::AssignerBase>(ptr.release());
    };

    return get_registry().register_creator(type, wrapped_factory);
}

mylib::result<std::shared_ptr<training::AssignerBase>> AssignerRegistry::create(const std::string& type) {
    auto result = get_registry().create(type);
    if (!result.ok()) {
        return mylib::result<std::shared_ptr<training::AssignerBase>>::failure(
            result.error(), result.message());
    }

    auto shared_ptr = std::static_pointer_cast<training::AssignerBase>(result.value());
    return mylib::result<std::shared_ptr<training::AssignerBase>>::success(std::move(shared_ptr));
}

bool AssignerRegistry::has_assigner(const std::string& type) {
    return get_registry().has(type);
}

std::vector<std::string> AssignerRegistry::registered_types() {
    return get_registry().names();
}

} // namespace AI::neural_network::registry
