// loss_registry.h - 损失函数注册表
// 基于 runtime::registry::TypeRegistry 实现损失函数的插件化注册和创建
//
// 功能：
// - LossRegistry 损失函数全局注册表（单例）
// - register_loss 注册损失函数工厂
// - create 按类型名创建损失函数实例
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
#include "AI/neural_network/core/loss.h"

namespace AI::neural_network::registry {

// 损失函数注册表
class LossRegistry {
public:
    // 获取全局损失函数注册表
    static runtime::registry::TypeRegistry& get_registry();

    // 注册损失函数工厂
    static mylib::result<void> register_loss(const std::string& type,
                                            LossFactory factory);

    // 创建损失函数（返回 shared_ptr，与 TypeRegistry 的 shared_ptr 模型一致）
    static mylib::result<std::shared_ptr<LossBase>> create(const std::string& type);

    // 获取所有已注册的损失函数类型
    static std::vector<std::string> registered_types();

    // 检查损失函数是否已注册
    static bool is_registered(const std::string& type);
};

} // namespace AI::neural_network::registry
