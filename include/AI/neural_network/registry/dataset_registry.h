// dataset_registry.h - 数据集注册表
// 基于 runtime::registry::TypeRegistry 实现数据集的插件化注册和创建
//
// 功能：
// - DatasetRegistry 数据集全局注册表（单例）
// - register_dataset 注册数据集工厂
// - create 按 DatasetConfig 创建数据集（支持 type + fallback 回退链）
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
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/data/dataset.h"

namespace AI::neural_network::registry {

// 数据集工厂函数类型：接收 DatasetConfig 返回 shared_ptr<Dataset>
// 工厂返回 nullptr 或 size()==0 表示创建失败，触发 fallback
using DatasetFactory = std::function<std::shared_ptr<data::Dataset>(const data::DatasetConfig&)>;

// 数据集注册表
class DatasetRegistry {
public:
    // 获取全局数据集注册表
    static ::runtime::registry::TypeRegistry& get_registry();

    // 注册数据集工厂
    static mylib::result<void> register_dataset(const std::string& type,
                                                DatasetFactory factory);

    // 创建数据集：按 config.type + config.fallback 依次尝试
    // 成功返回 shared_ptr<Dataset>，全部失败返回 error
    static mylib::result<std::shared_ptr<data::Dataset>> create(
        const data::DatasetConfig& config);

    // 获取所有已注册的数据集类型
    static std::vector<std::string> registered_types();

    // 检查数据集类型是否已注册
    static bool is_registered(const std::string& type);
};

} // namespace AI::neural_network::registry
