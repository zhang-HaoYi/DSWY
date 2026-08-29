// loss_registry.cpp - 损失函数注册表实现
// 基于 runtime::registry::TypeRegistry 实现损失函数的插件化注册和创建

#include "AI/neural_network/registry/loss_registry.h"
#include "runtime/registry/type_registry.hpp"

namespace AI::neural_network::registry {

runtime::registry::TypeRegistry& LossRegistry::get_registry() {
    static runtime::registry::TypeRegistry registry;
    return registry;
}

mylib::result<void> LossRegistry::register_loss(const std::string& type,
                                                LossFactory factory) {
    // 将 LossFactory（返回 unique_ptr）包装为 TypeRegistry 需要的 shared_ptr<void> 工厂
    auto wrapped_factory = [factory = std::move(factory)]() -> std::shared_ptr<void> {
        std::unique_ptr<LossBase> ptr = factory();
        return std::shared_ptr<LossBase>(ptr.release());
    };

    return get_registry().register_creator(type, wrapped_factory);
}

mylib::result<std::shared_ptr<LossBase>> LossRegistry::create(const std::string& type) {
    auto result = get_registry().create(type);
    if (!result.ok()) {
        return mylib::result<std::shared_ptr<LossBase>>::failure(
            result.error(), result.message());
    }

    auto shared_ptr = std::static_pointer_cast<LossBase>(result.value());
    return mylib::result<std::shared_ptr<LossBase>>::success(std::move(shared_ptr));
}

std::vector<std::string> LossRegistry::registered_types() {
    return get_registry().names();
}

bool LossRegistry::is_registered(const std::string& type) {
    return get_registry().has(type);
}

} // namespace AI::neural_network::registry
