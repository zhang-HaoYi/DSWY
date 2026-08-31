// operator_registry.cpp - 算子注册表实现
// 基于 runtime::registry::TypeRegistry 实现算子的插件化注册和创建

#include "AI/neural_network/registry/operator_registry.h"
#include "runtime/registry/type_registry.hpp"
#include <mutex>
#include <unordered_map>

namespace AI::neural_network::registry {

runtime::registry::TypeRegistry& OperatorRegistry::get_registry() {
    static runtime::registry::TypeRegistry registry;
    return registry;
}

// 布局映射表：注册时记录的类型 → 布局（注册表为唯一可信来源）
static std::mutex& layout_mutex() {
    static std::mutex m;
    return m;
}

static std::unordered_map<std::string, LayoutKind>& layout_map() {
    static std::unordered_map<std::string, LayoutKind> m;
    return m;
}

mylib::result<void> OperatorRegistry::register_operator(const std::string& type,
                                                        OperatorFactory factory) {
    // 无布局声明时默认 image
    return register_operator(type, std::move(factory), LayoutKind::image);
}

mylib::result<void> OperatorRegistry::register_operator(const std::string& type,
                                                        OperatorFactory factory,
                                                        LayoutKind layout) {
    // 将 OperatorFactory（返回 unique_ptr）包装为 TypeRegistry 需要的 shared_ptr<void> 工厂
    auto wrapped_factory = [factory = std::move(factory)]() -> std::shared_ptr<void> {
        std::unique_ptr<OperatorBase> ptr = factory();
        return std::shared_ptr<OperatorBase>(ptr.release());
    };

    auto result = get_registry().register_creator(type, wrapped_factory);
    if (result.ok()) {
        std::lock_guard<std::mutex> lock(layout_mutex());
        layout_map()[type] = layout;
    }
    return result;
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

mylib::result<LayoutKind> OperatorRegistry::get_layout(const std::string& type) {
    std::lock_guard<std::mutex> lock(layout_mutex());
    auto it = layout_map().find(type);
    if (it == layout_map().end()) {
        // 未显式注册布局的算子，默认 image（向后兼容）
        return mylib::result<LayoutKind>::success(LayoutKind::image);
    }
    return mylib::result<LayoutKind>::success(it->second);
}

} // namespace AI::neural_network::registry
