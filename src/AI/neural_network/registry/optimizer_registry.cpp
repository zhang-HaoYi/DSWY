// optimizer_registry.cpp - 优化器注册表实现
// 基于 runtime::registry::TypeRegistry 实现优化器的插件化注册和创建

#include "AI/neural_network/registry/optimizer_registry.h"
#include "runtime/registry/type_registry.hpp"

namespace AI::neural_network::registry {

runtime::registry::TypeRegistry& OptimizerRegistry::get_registry() {
    static runtime::registry::TypeRegistry registry;
    return registry;
}

mylib::result<void> OptimizerRegistry::register_optimizer(const std::string& type,
                                                          OptimizerFactory factory) {
    // 将 OptimizerFactory（接收 config）包装为 TypeRegistry 需要的无参工厂
    // 存储方式：将 OptimizerFactory 作为 shared_ptr<void> 存入 TypeRegistry
    auto wrapped_factory = [factory = std::move(factory)]() -> std::shared_ptr<void> {
        auto factory_ptr = std::make_shared<OptimizerFactory>(std::move(factory));
        return std::static_pointer_cast<void>(factory_ptr);
    };

    return get_registry().register_creator(type, wrapped_factory);
}

mylib::result<std::shared_ptr<training::Optimizer>> OptimizerRegistry::create(
        const std::string& type,
        const training::OptimizerConfig& config) {
    // 从 TypeRegistry 获取存储的 OptimizerFactory
    auto result = get_registry().create(type);
    if (!result.ok()) {
        return mylib::result<std::shared_ptr<training::Optimizer>>::failure(
            result.error(), result.message());
    }

    // 还原 OptimizerFactory 并用 config 创建 Optimizer
    auto factory_ptr = std::static_pointer_cast<OptimizerFactory>(result.value());
    std::unique_ptr<training::Optimizer> optimizer = (*factory_ptr)(config);

    // 将 unique_ptr 转换为 shared_ptr（与 TypeRegistry 的 shared_ptr 模型一致）
    return mylib::result<std::shared_ptr<training::Optimizer>>::success(
        std::shared_ptr<training::Optimizer>(optimizer.release()));
}

std::vector<std::string> OptimizerRegistry::registered_types() {
    return get_registry().names();
}

bool OptimizerRegistry::is_registered(const std::string& type) {
    return get_registry().has(type);
}

// ==============================================================================
// 内置优化器静态注册
// ==============================================================================

namespace {
// 通过 OptimizerKind 枚举创建对应的 Optimizer 实例
std::unique_ptr<training::Optimizer> create_optimizer_by_kind(
        training::OptimizerKind kind,
        const training::OptimizerConfig& config) {
    training::OptimizerConfig cfg = config;
    cfg.kind = kind;
    return std::make_unique<training::Optimizer>(cfg);
}

// 静态注册器：确保内置优化器在程序启动时注册
struct BuiltInOptimizerRegistrar {
    BuiltInOptimizerRegistrar() {
        // "sgd" -> SGD
        OptimizerRegistry::register_optimizer("sgd",
            [](const training::OptimizerConfig& config) -> std::unique_ptr<training::Optimizer> {
                return create_optimizer_by_kind(training::OptimizerKind::SGD, config);
            });

        // "adam" -> Adam
        OptimizerRegistry::register_optimizer("adam",
            [](const training::OptimizerConfig& config) -> std::unique_ptr<training::Optimizer> {
                return create_optimizer_by_kind(training::OptimizerKind::Adam, config);
            });

        // "adamw" -> AdamW
        OptimizerRegistry::register_optimizer("adamw",
            [](const training::OptimizerConfig& config) -> std::unique_ptr<training::Optimizer> {
                return create_optimizer_by_kind(training::OptimizerKind::AdamW, config);
            });
    }
} built_in_optimizer_registrar;  // NOLINT

} // anonymous namespace

} // namespace AI::neural_network::registry
