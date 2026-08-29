// operator_registry.h - 神经网络算子注册表
// 基于 runtime::registry::TypeRegistry 实现算子的插件化注册和创建
//
// 功能：
// - OperatorRegistry 算子全局注册表（单例）
// - register_operator 注册算子工厂
// - create 按类型名创建算子实例
// - registered_types / is_registered 查询已注册类型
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
#include "AI/neural_network/core/operator.h"

namespace AI::neural_network::registry {

// 算子注册表
class OperatorRegistry {
public:
    // 获取全局算子注册表
    static runtime::registry::TypeRegistry& get_registry();

    // 注册算子工厂
    static mylib::result<void> register_operator(const std::string& type,
                                                OperatorFactory factory);

    // 创建算子（返回 shared_ptr，与 TypeRegistry 的 shared_ptr 模型一致）
    static mylib::result<std::shared_ptr<OperatorBase>> create(const std::string& type);

    // 获取所有已注册的算子类型
    static std::vector<std::string> registered_types();

    // 检查算子是否已注册
    static bool is_registered(const std::string& type);
};

} // namespace AI::neural_network::registry
