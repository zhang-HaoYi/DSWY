// version_router.h - 版本路由器
// 根据模型版本号路由到对应的处理器
//
// 功能：
// - ModelVersionLess 模型版本比较器（用于 std::map 键）
// - VersionRouter 版本路由器（注册/获取处理器，解析版本号）

#pragma once

#include <string>
#include <map>
#include <functional>
#include <memory>
#include "mylib/result.hpp"
#include "AI/neural_network/core/config.h"
#include "model_handler.h"

namespace AI::neural_network::versioning {

// ==============================================================================
// ModelVersion 比较器（用于 std::map 键）
// ==============================================================================

/// @brief ModelVersion 比较函数对象，按 major -> minor -> patch 排序
struct ModelVersionLess {
    bool operator()(const ModelVersion& a, const ModelVersion& b) const {
        if (a.major != b.major) return a.major < b.major;
        if (a.minor != b.minor) return a.minor < b.minor;
        return a.patch < b.patch;
    }
};

/// @brief ModelVersion < 比较（用于直接比较）
inline bool operator<(const ModelVersion& a, const ModelVersion& b) {
    return ModelVersionLess{}(a, b);
}

/// @brief ModelVersion == 比较
inline bool operator==(const ModelVersion& a, const ModelVersion& b) {
    return a.major == b.major && a.minor == b.minor && a.patch == b.patch;
}

// ==============================================================================
// VersionRouter
// ==============================================================================

/// @brief 版本路由器
/// 管理版本 -> 处理器工厂的映射，根据模型版本号获取对应的处理器
class VersionRouter {
public:
    /// @brief 处理器工厂函数类型
    using HandlerFactory = std::function<std::unique_ptr<ModelHandler>(const ModelVersion&)>;

    /// @brief 注册版本处理器
    void register_handler(const ModelVersion& version, HandlerFactory factory);

    /// @brief 获取指定版本的处理器
    mylib::result<std::unique_ptr<ModelHandler>> get_handler(const ModelVersion& version);

    /// @brief 从模型文件路径解析版本号
    static mylib::result<ModelVersion> parse_version(const std::string& model_path);

private:
    std::map<ModelVersion, HandlerFactory, ModelVersionLess> handlers_;
};

} // namespace AI::neural_network::versioning
