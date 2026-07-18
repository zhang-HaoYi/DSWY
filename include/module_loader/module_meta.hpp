#pragma once

/**
 * @file module_meta.hpp
 * @brief 模块元数据结构
 */

#include "module_state.hpp"

#include <string>
#include <vector>
#include <functional>

namespace mylib {

/**
 * @brief 模块元数据结构
 * 
 * 包含模块的基本信息、依赖关系、生命周期回调和运行时状态
 */
struct module_meta {
    std::string name;                          ///< 模块名（如 "message"、"rhi"）
    std::string version;                       ///< 语义化版本（如 "1.0.0"）
    std::vector<std::string> deps;             ///< 依赖的其他模块名
    int priority = 0;                          ///< 同级依赖时的加载优先级（越大越先加载）

    std::function<void()> init;                ///< 初始化回调（可选）
    std::function<void()> shutdown;            ///< 关闭回调（可选）

    module_state state = module_state::unregistered;  ///< 运行时状态
    std::string error_message;                 ///< 初始化失败时的错误信息

    /**
     * @brief 默认构造函数
     */
    module_meta() = default;

    /**
     * @brief 简化构造函数（无回调）
     * @param n 模块名
     * @param v 版本号
     * @param d 依赖列表
     */
    module_meta(std::string n, std::string v, std::vector<std::string> d = {})
        : name(std::move(n))
        , version(std::move(v))
        , deps(std::move(d))
        , state(module_state::registered) {}
};

} // namespace mylib
