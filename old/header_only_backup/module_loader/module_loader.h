#pragma once

#include "module_meta.h"
#include "module_exception.h"

#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <algorithm>
#include <sstream>

namespace mylib {

/**
 * @brief 模块加载器（单例）
 * 
 * 提供统一的模块注册、依赖解析、生命周期管理能力。
 * 支持按需加载、循环依赖检测、线程安全操作。
 */
class module_loader {
public:
    /**
     * @brief 获取单例实例
     * @return 模块加载器实例引用
     */
    static module_loader& instance() {
        static module_loader instance;
        return instance;
    }

    // ==================== 注册接口 ====================

    /**
     * @brief 注册模块
     * @param meta 模块元数据
     * @throws module_exception 如果模块已注册
     */
    void register_module(const module_meta& meta) {
        std::lock_guard<std::mutex> lock(mutex_);

        if (registry_.count(meta.name)) {
            throw module_exception(
                module_exception::type::already_loaded,
                "模块已注册: " + meta.name
            );
        }

        module_meta registered = meta;
        registered.state = module_state::registered;
        registry_[meta.name] = std::move(registered);
    }

    /**
     * @brief 检查模块是否已注册
     * @param name 模块名
     * @return 是否已注册
     */
    bool is_registered(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return registry_.count(name) > 0;
    }

    // ==================== 加载控制 ====================

    /**
     * @brief 加载单个模块（含依赖解析）
     * @param name 模块名
     * @throws module_exception 如果模块未注册、循环依赖或初始化失败
     */
    void load(const std::string& name) {
        std::lock_guard<std::mutex> lock(mutex_);

        // 检查注册状态
        if (!registry_.count(name)) {
            throw module_exception(
                module_exception::type::not_registered,
                "模块未注册: " + name
            );
        }

        // 已加载则直接返回
        if (registry_[name].state == module_state::initialized) {
            return;
        }

        // 依赖解析，获取加载顺序
        std::vector<std::string> load_order;
        std::unordered_set<std::string> visiting;
        resolve_dependencies(name, load_order, visiting);

        // 按顺序初始化模块
        std::vector<std::string> initialized;  // 用于异常回滚
        for (const auto& mod_name : load_order) {
            auto& meta = registry_[mod_name];

            // 跳过已初始化的模块
            if (meta.state == module_state::initialized) {
                continue;
            }

            // 执行初始化
            try {
                init_module(meta);
                initialized.push_back(mod_name);
            } catch (...) {
                // 异常回滚：关闭已初始化的模块
                for (auto it = initialized.rbegin(); it != initialized.rend(); ++it) {
                    auto& rollback_meta = registry_[*it];
                    rollback_meta.state = module_state::failed;
                    if (rollback_meta.shutdown) {
                        try { rollback_meta.shutdown(); } catch (...) {}
                    }
                }
                throw;
            }
        }
    }

    /**
     * @brief 加载所有已注册模块
     */
    void load_all() {
        std::lock_guard<std::mutex> lock(mutex_);

        // 收集所有模块名
        std::vector<std::string> all_modules;
        for (const auto& [name, meta] : registry_) {
            all_modules.push_back(name);
        }

        // 按优先级排序
        std::sort(all_modules.begin(), all_modules.end(), [this](const auto& a, const auto& b) {
            return registry_[a].priority > registry_[b].priority;
        });

        // 依赖解析并加载
        std::vector<std::string> load_order;
        std::unordered_set<std::string> visiting;
        std::unordered_set<std::string> processed;

        for (const auto& name : all_modules) {
            if (processed.count(name)) continue;
            resolve_dependencies(name, load_order, visiting);
            for (const auto& mod : load_order) {
                processed.insert(mod);
            }
        }

        // 去重并保持顺序
        std::vector<std::string> unique_order;
        std::unordered_set<std::string> seen;
        for (const auto& mod : load_order) {
            if (!seen.count(mod)) {
                seen.insert(mod);
                unique_order.push_back(mod);
            }
        }

        // 按顺序初始化
        for (const auto& mod_name : unique_order) {
            auto& meta = registry_[mod_name];
            if (meta.state != module_state::initialized) {
                init_module(meta);
            }
        }
    }

    /**
     * @brief 卸载单个模块（含依赖模块）
     * @param name 模块名
     */
    void unload(const std::string& name) {
        std::lock_guard<std::mutex> lock(mutex_);

        if (!registry_.count(name)) {
            return;  // 未注册则忽略
        }

        // 获取依赖该模块的其他模块
        auto dependents = get_dependents_internal(name);

        // 先卸载依赖模块
        for (const auto& dep : dependents) {
            if (registry_[dep].state == module_state::initialized) {
                shutdown_module(registry_[dep]);
            }
        }

        // 再卸载目标模块
        if (registry_[name].state == module_state::initialized) {
            shutdown_module(registry_[name]);
        }
    }

    /**
     * @brief 卸载所有已加载模块
     */
    void unload_all() {
        std::lock_guard<std::mutex> lock(mutex_);

        // 收集已加载模块
        std::vector<std::string> loaded;
        for (const auto& [name, meta] : registry_) {
            if (meta.state == module_state::initialized) {
                loaded.push_back(name);
            }
        }

        // 按加载顺序反序关闭
        for (auto it = loaded.rbegin(); it != loaded.rend(); ++it) {
            shutdown_module(registry_[*it]);
        }
    }

    // ==================== 状态查询 ====================

    /**
     * @brief 检查模块是否已加载
     * @param name 模块名
     * @return 是否已加载
     */
    bool is_loaded(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = registry_.find(name);
        return it != registry_.end() && it->second.state == module_state::initialized;
    }

    /**
     * @brief 获取模块状态
     * @param name 模块名
     * @return 模块状态
     * @throws module_exception 如果模块未注册
     */
    module_state get_state(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = registry_.find(name);
        if (it == registry_.end()) {
            throw module_exception(
                module_exception::type::not_registered,
                "模块未注册: " + name
            );
        }
        return it->second.state;
    }

    /**
     * @brief 获取所有已加载模块名
     * @return 模块名列表
     */
    std::vector<std::string> get_loaded_modules() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::string> result;
        for (const auto& [name, meta] : registry_) {
            if (meta.state == module_state::initialized) {
                result.push_back(name);
            }
        }
        return result;
    }

    /**
     * @brief 获取所有已注册模块名
     * @return 模块名列表
     */
    std::vector<std::string> get_registered_modules() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::string> result;
        for (const auto& [name, meta] : registry_) {
            result.push_back(name);
        }
        return result;
    }

    /**
     * @brief 获取模块元数据
     * @param name 模块名
     * @return 元数据常引用
     * @throws module_exception 如果模块未注册
     */
    const module_meta& get_meta(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = registry_.find(name);
        if (it == registry_.end()) {
            throw module_exception(
                module_exception::type::not_registered,
                "模块未注册: " + name
            );
        }
        return it->second;
    }

    // ==================== 依赖图分析 ====================

    /**
     * @brief 获取模块的加载顺序（含依赖）
     * @param name 模块名
     * @return 加载顺序列表
     */
    std::vector<std::string> get_dependency_order(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::string> order;
        std::unordered_set<std::string> visiting;
        resolve_dependencies_internal(name, order, visiting);
        return order;
    }

    /**
     * @brief 获取依赖指定模块的其他模块
     * @param name 模块名
     * @return 依赖模块列表
     */
    std::vector<std::string> get_dependents(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return get_dependents_internal(name);
    }

private:
    module_loader() = default;
    ~module_loader() = default;

    module_loader(const module_loader&) = delete;
    module_loader& operator=(const module_loader&) = delete;

    // ==================== 内部实现 ====================

    /**
     * @brief 依赖解析（DFS 拓扑排序）
     * @param name 当前模块名
     * @param order 输出的加载顺序
     * @param visiting 正在访问的模块集合（用于循环依赖检测）
     */
    void resolve_dependencies(const std::string& name,
                              std::vector<std::string>& order,
                              std::unordered_set<std::string>& visiting) {
        resolve_dependencies_internal(name, order, visiting);
    }

    /**
     * @brief 依赖解析内部实现（const 版本）
     */
    void resolve_dependencies_internal(const std::string& name,
                                       std::vector<std::string>& order,
                                       std::unordered_set<std::string>& visiting) const {
        // 循环依赖检测
        if (visiting.count(name)) {
            // 构建循环依赖链信息
            std::string cycle = name;
            for (const auto& mod : order) {
                cycle += " -> " + mod;
            }
            throw module_exception(
                module_exception::type::circular_dependency,
                "检测到循环依赖: " + cycle
            );
        }

        // 检查模块是否存在
        auto it = registry_.find(name);
        if (it == registry_.end()) {
            throw module_exception(
                module_exception::type::not_registered,
                "依赖模块未注册: " + name
            );
        }

        const auto& meta = it->second;

        // 已初始化的模块无需重复解析
        if (meta.state == module_state::initialized) {
            return;
        }

        visiting.insert(name);

        // 递归解析依赖
        for (const auto& dep : meta.deps) {
            resolve_dependencies_internal(dep, order, visiting);
        }

        visiting.erase(name);
        order.push_back(name);
    }

    /**
     * @brief 获取依赖指定模块的其他模块（内部实现）
     */
    std::vector<std::string> get_dependents_internal(const std::string& name) const {
        std::vector<std::string> result;
        for (const auto& [mod_name, meta] : registry_) {
            for (const auto& dep : meta.deps) {
                if (dep == name) {
                    result.push_back(mod_name);
                    break;
                }
            }
        }
        return result;
    }

    /**
     * @brief 初始化单个模块
     * @param meta 模块元数据
     */
    void init_module(module_meta& meta) {
        meta.state = module_state::initializing;

        try {
            if (meta.init) {
                meta.init();
            }
            meta.state = module_state::initialized;
            meta.error_message.clear();
        } catch (const std::exception& e) {
            meta.state = module_state::failed;
            meta.error_message = e.what();
            throw module_exception(
                module_exception::type::init_failed,
                "模块初始化失败 [" + meta.name + "]: " + e.what()
            );
        } catch (...) {
            meta.state = module_state::failed;
            meta.error_message = "未知异常";
            throw module_exception(
                module_exception::type::init_failed,
                "模块初始化失败 [" + meta.name + "]: 未知异常"
            );
        }
    }

    /**
     * @brief 关闭单个模块
     * @param meta 模块元数据
     */
    void shutdown_module(module_meta& meta) {
        meta.state = module_state::shutting_down;

        try {
            if (meta.shutdown) {
                meta.shutdown();
            }
            meta.state = module_state::registered;
            meta.error_message.clear();
        } catch (const std::exception& e) {
            meta.state = module_state::failed;
            meta.error_message = e.what();
            // 关闭失败不抛出异常，仅记录错误
        } catch (...) {
            meta.state = module_state::failed;
            meta.error_message = "关闭时发生未知异常";
        }
    }

    // ==================== 成员变量 ====================

    mutable std::mutex mutex_;                              // 线程安全锁
    std::unordered_map<std::string, module_meta> registry_; // 已注册的模块
};

} // namespace mylib
