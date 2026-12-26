#pragma once

#include "../../config.hpp"

// type_registry.hpp - 通用类型/工厂注册表
//
// 功能：
// - 提供 TypeRegistry 运行时类型/工厂注册表，按名称注册无参构造器
// - 弥补 C++ 缺乏原生运行时类型映射的不足，供插件扩展使用
// - 提供便捷模板 register_type<T> / create_typed<T>
// - 提供全局单例 type_registry_index()
//
// 设计约束：
// - 跨平台，仅依赖 C++17/20 标准库
// - 类名驼峰，变量/函数/方法 snake_case
// - 线程安全（内部 std::mutex）

#include "mylib/result.hpp"

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace runtime::registry {

using mylib::result;  // 统一错误返回类型

// ==============================================================================
// TypeRegistry - 通用类型/工厂注册表
// ==============================================================================
class DSWY_API TypeRegistry {
public:
    // 无参构造器工厂函数类型：返回类型擦除的可构造对象
    using creator_fn = std::function<std::shared_ptr<void>()>;

    // 注册构造器；重名时默认返回 already_exists，overwrite=true 可覆盖
    result<void> register_creator(const std::string& name, creator_fn fn,
                                  bool overwrite = false) {
        if (!fn) {
            return result<void>::failure(mylib::error_code::invalid_argument,
                                         "构造器不能为空");
        }
        std::lock_guard<std::mutex> lock(mutex_);
        if (!overwrite && creators_.find(name) != creators_.end()) {
            return result<void>::failure(mylib::error_code::already_exists,
                                         "类型已注册: " + name);
        }
        creators_[name] = std::move(fn);
        return result<void>::success();
    }

    // 便捷注册：为类型 T 注册无参构造器
    template<typename T>
    result<void> register_type(const std::string& name, bool overwrite = false) {
        return register_creator(name,
                                []() { return std::make_shared<T>(); },
                                overwrite);
    }

    // 按名称创建对象，未知类型返回 not_found
    result<std::shared_ptr<void>> create(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = creators_.find(name);
        if (it == creators_.end()) {
            return result<std::shared_ptr<void>>::failure(
                mylib::error_code::not_found, "类型未注册: " + name);
        }
        return result<std::shared_ptr<void>>::success((it->second)());
    }

    // 便捷创建：按名称创建指定类型 T 的对象（通过 static_pointer_cast 转换）
    template<typename T>
    result<std::shared_ptr<T>> create_typed(const std::string& name) const {
        auto created = create(name);
        if (!created.ok()) {
            return result<std::shared_ptr<T>>::failure(
                created.error(), created.message());
        }
        return result<std::shared_ptr<T>>::success(
            std::static_pointer_cast<T>(created.value()));
    }

    // 注销类型，注销成功返回 true
    bool unregister(const std::string& name) {
        std::lock_guard<std::mutex> lock(mutex_);
        return creators_.erase(name) > 0;
    }

    // 是否存在指定类型
    bool has(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return creators_.find(name) != creators_.end();
    }

    // 返回所有已注册类型名（无序）
    std::vector<std::string> names() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::string> result_names;
        result_names.reserve(creators_.size());
        for (const auto& [name, fn] : creators_) {
            (void)fn;
            result_names.push_back(name);
        }
        return result_names;
    }

    // 清空注册表
    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        creators_.clear();
    }

    // 已注册类型的数量
    size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return creators_.size();
    }

private:
    mutable std::mutex mutex_;                                  // 线程安全锁
    std::unordered_map<std::string, creator_fn> creators_;      // 工厂表
};

// 全局类型注册表单例
inline TypeRegistry& type_registry_index() {
    static TypeRegistry registry;
    return registry;
}

}  // namespace runtime::registry