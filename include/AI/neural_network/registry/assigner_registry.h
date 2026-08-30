// assigner_registry.h - 目标分配器注册表
// 基于 runtime::registry::TypeRegistry 实现分配器的插件化注册和创建
//
// 功能：
// - AssignerRegistry 分配器全局注册表（单例）
// - register_assigner 注册分配器工厂
// - create 按类型名创建分配器实例
// - has_assigner / registered_types 查询已注册类型
//
// 设计约束：
// - 基于 runtime::registry::TypeRegistry 实现类型擦除存储
// - 线程安全（由 TypeRegistry 保证）
// - 跨平台，仅依赖 C++17/20 标准库

#pragma once

#include <string>
#include <memory>
#include <vector>
#include <functional>
#include "mylib/result.hpp"
#include "runtime/registry/type_registry.hpp"
#include "AI/neural_network/training/assigner.h"

namespace AI::neural_network::registry {

// 目标分配器注册表
class AssignerRegistry {
public:
    // 获取全局分配器注册表
    static runtime::registry::TypeRegistry& get_registry();

    // 注册分配器工厂
    static mylib::result<void> register_assigner(const std::string& type,
                                                 training::AssignerFactory factory);

    // 创建分配器（返回 shared_ptr，与 TypeRegistry 的 shared_ptr 模型一致）
    static mylib::result<std::shared_ptr<training::AssignerBase>> create(const std::string& type);

    // 检查分配器是否已注册
    static bool has_assigner(const std::string& type);

    // 获取所有已注册的分配器类型
    static std::vector<std::string> registered_types();
};

} // namespace AI::neural_network::registry
