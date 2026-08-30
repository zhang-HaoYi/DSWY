// optimizer_registry.h - 优化器注册表
// 基于 runtime::registry::TypeRegistry 实现优化器的插件化注册和创建
//
// 功能：
// - OptimizerRegistry 优化器全局注册表（单例）
// - register_optimizer 注册优化器工厂
// - create 按类型名创建优化器实例（接收 OptimizerConfig 参数）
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
#include "AI/neural_network/training/optimizer.h"

namespace AI::neural_network::registry {

// 优化器工厂函数类型：接收 OptimizerConfig 返回 unique_ptr<Optimizer>
using OptimizerFactory = std::function<std::unique_ptr<training::Optimizer>(const training::OptimizerConfig&)>;

// 优化器注册表
class OptimizerRegistry {
public:
    // 获取全局优化器注册表
    static runtime::registry::TypeRegistry& get_registry();

    // 注册优化器工厂
    static mylib::result<void> register_optimizer(const std::string& type,
                                                  OptimizerFactory factory);

    // 创建优化器（返回 shared_ptr，与 TypeRegistry 的 shared_ptr 模型一致）
    // 接收 OptimizerConfig 参数传递给工厂函数
    static mylib::result<std::shared_ptr<training::Optimizer>> create(const std::string& type,
                                                                      const training::OptimizerConfig& config);

    // 获取所有已注册的优化器类型
    static std::vector<std::string> registered_types();

    // 检查优化器是否已注册
    static bool is_registered(const std::string& type);
};

} // namespace AI::neural_network::registry
