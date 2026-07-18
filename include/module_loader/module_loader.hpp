#pragma once

/**
 * @file module_loader.hpp
 * @brief 模块加载器（单例）
 * 
 * 提供统一的模块注册、依赖解析、生命周期管理能力。
 * 支持按需加载、循环依赖检测、线程安全操作。
 */

#include "module_meta.hpp"
#include "module_exception.hpp"
#include "../config.hpp"

#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <string>

namespace mylib {

/**
 * @brief 模块加载器（单例）
 * 
 * 提供统一的模块注册、依赖解析、生命周期管理能力。
 * 支持按需加载、循环依赖检测、线程安全操作。
 */
class MYLIB_API module_loader {
public:
    /**
     * @brief 获取单例实例
     * @return 模块加载器实例引用
     */
    static module_loader& instance();

    // ==================== 注册接口 ====================

    /**
     * @brief 注册模块
     * @param meta 模块元数据
     * @throws module_exception 如果模块已注册
     */
    void register_module(const module_meta& meta);

    /**
     * @brief 检查模块是否已注册
     * @param name 模块名
     * @return 是否已注册
     */
    bool is_registered(const std::string& name) const;

    // ==================== 加载控制 ====================

    /**
     * @brief 加载单个模块（含依赖解析）
     * @param name 模块名
     * @throws module_exception 如果模块未注册、循环依赖或初始化失败
     */
    void load(const std::string& name);

    /**
     * @brief 加载所有已注册模块
     */
    void load_all();

    /**
     * @brief 卸载单个模块（含依赖模块）
     * @param name 模块名
     */
    void unload(const std::string& name);

    /**
     * @brief 卸载所有已加载模块
     */
    void unload_all();

    // ==================== 状态查询 ====================

    /**
     * @brief 检查模块是否已加载
     * @param name 模块名
     * @return 是否已加载
     */
    bool is_loaded(const std::string& name) const;

    /**
     * @brief 获取模块状态
     * @param name 模块名
     * @return 模块状态
     * @throws module_exception 如果模块未注册
     */
    module_state get_state(const std::string& name) const;

    /**
     * @brief 获取所有已加载模块名
     * @return 模块名列表
     */
    std::vector<std::string> get_loaded_modules() const;

    /**
     * @brief 获取所有已注册模块名
     * @return 模块名列表
     */
    std::vector<std::string> get_registered_modules() const;

    /**
     * @brief 获取模块元数据
     * @param name 模块名
     * @return 元数据常引用
     * @throws module_exception 如果模块未注册
     */
    const module_meta& get_meta(const std::string& name) const;

    // ==================== 依赖图分析 ====================

    /**
     * @brief 获取模块的加载顺序（含依赖）
     * @param name 模块名
     * @return 加载顺序列表
     */
    std::vector<std::string> get_dependency_order(const std::string& name) const;

    /**
     * @brief 获取依赖指定模块的其他模块
     * @param name 模块名
     * @return 依赖模块列表
     */
    std::vector<std::string> get_dependents(const std::string& name) const;

private:
    module_loader() = default;
    ~module_loader() = default;

    module_loader(const module_loader&) = delete;
    module_loader& operator=(const module_loader&) = delete;

    /**
     * @brief 依赖解析内部实现（DFS 拓扑排序）
     */
    void resolve_dependencies_internal(const std::string& name,
                                       std::vector<std::string>& order,
                                       std::unordered_set<std::string>& visiting) const;

    /**
     * @brief 获取依赖指定模块的其他模块（内部实现）
     */
    std::vector<std::string> get_dependents_internal(const std::string& name) const;

    /**
     * @brief 初始化单个模块
     */
    void init_module(module_meta& meta);

    /**
     * @brief 关闭单个模块
     */
    void shutdown_module(module_meta& meta);

    // ==================== 成员变量 ====================

    mutable std::mutex mutex_;                              ///< 线程安全锁
    std::unordered_map<std::string, module_meta> registry_; ///< 已注册的模块
};

} // namespace mylib
