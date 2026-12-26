#pragma once

#include "../../config.hpp"

// registry.hpp - 通用线程安全键值注册表
//
// 功能：
// - 提供 value_type 值类型枚举与 RegistryValue 多态值容器（基于 std::variant）
// - 提供线程安全的 KeyValueRegistry 键值注册表
// - 提供全局默认注册表 registry(pattern) 与线程局部注册表 thread_registry()
// - 提供 dump() 文本序列化便于调试
//
// 设计约束：
// - 跨平台，仅依赖 C++17/20 标准库，无第三方库
// - 类名驼峰，变量/函数/方法 snake_case
// - 错误统一用 mylib::result<void> / mylib::result<T> 返回

#include "mylib/result.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace runtime::registry {

using mylib::result;  // 统一错误返回类型

// ==============================================================================
// 值类型枚举
// ==============================================================================
enum class value_type {
    null,      // 空值
    boolean,   // 布尔
    integer,   // 64 位整数
    number,    // 浮点数
    string,    // 字符串
    blob       // 二进制数据
};

// ==============================================================================
// RegistryValue - 多态值容器
// ==============================================================================
class DSWY_API RegistryValue {
public:
    // 底层存储类型
    using storage_type = std::variant<std::monostate, bool, int64_t, double,
                                      std::string, std::vector<uint8_t>>;

    // 默认构造为空值
    RegistryValue() = default;

    // 便捷构造（值语义，内部整体拷贝/移动）
    explicit RegistryValue(bool v) : storage_(v) {}
    explicit RegistryValue(int v) : storage_(static_cast<int64_t>(v)) {}
    explicit RegistryValue(int64_t v) : storage_(v) {}
    explicit RegistryValue(double v) : storage_(v) {}
    explicit RegistryValue(const std::string& v) : storage_(v) {}
    RegistryValue(std::string&& v) : storage_(std::move(v)) {}
    explicit RegistryValue(const char* v) : storage_(std::string(v)) {}
    explicit RegistryValue(const std::vector<uint8_t>& v) : storage_(v) {}
    RegistryValue(std::vector<uint8_t>&& v) : storage_(std::move(v)) {}

    // 静态构造辅助
    static RegistryValue from_bool(bool v) { return RegistryValue(v); }
    static RegistryValue from_integer(int64_t v) { return RegistryValue(v); }
    static RegistryValue from_number(double v) { return RegistryValue(v); }
    static RegistryValue from_string(std::string v) { return RegistryValue(std::move(v)); }
    static RegistryValue from_blob(std::vector<uint8_t> v) { return RegistryValue(std::move(v)); }

    // 获取当前值类型
    value_type type() const noexcept {
        switch (storage_.index()) {
            case 0: return value_type::null;
            case 1: return value_type::boolean;
            case 2: return value_type::integer;
            case 3: return value_type::number;
            case 4: return value_type::string;
            case 5: return value_type::blob;
            default: return value_type::null;
        }
    }

    // 是否为空值
    bool is_null() const noexcept { return std::holds_alternative<std::monostate>(storage_); }

    // 通用类型化取值，类型不匹配返回 invalid_argument
    template<typename T>
    mylib::result<T> get_t() const {
        if (const T* p = std::get_if<T>(&storage_)) {
            return mylib::result<T>::success(*p);
        }
        return mylib::result<T>::failure(mylib::error_code::invalid_argument,
                                         "值类型不匹配");
    }

    // 便于调试的文本表示
    std::string to_string() const {
        if (const auto* v = std::get_if<bool>(&storage_))
            return *v ? "true" : "false";
        if (const auto* v = std::get_if<int64_t>(&storage_))
            return std::to_string(*v);
        if (const auto* v = std::get_if<double>(&storage_))
            return std::to_string(*v);
        if (const auto* v = std::get_if<std::string>(&storage_))
            return *v;
        if (const auto* v = std::get_if<std::vector<uint8_t>>(&storage_)) {
            std::ostringstream oss;
            oss << "[blob:" << v->size() << "B]";
            return oss.str();
        }
        return "null";
    }

    // 值语义比较
    bool operator==(const RegistryValue& other) const noexcept {
        return storage_ == other.storage_;
    }
    bool operator!=(const RegistryValue& other) const noexcept {
        return !(*this == other);
    }

    // 底层存储访问（必要时直接操作）
    const storage_type& storage() const noexcept { return storage_; }
    storage_type& storage() noexcept { return storage_; }

private:
    storage_type storage_{};
};

// ==============================================================================
// KeyValueRegistry - 线程安全键值注册表
// ==============================================================================
class DSWY_API KeyValueRegistry {
public:
    using value_t = RegistryValue;

    // ---- 写入 ----
    result<void> set_value(const std::string& key, const RegistryValue& value) {
        std::lock_guard<std::mutex> lock(mutex_);
        map_[key] = value;
        return result<void>::success();
    }
    result<void> set_value(const std::string& key, RegistryValue&& value) {
        std::lock_guard<std::mutex> lock(mutex_);
        map_[key] = std::move(value);
        return result<void>::success();
    }

    // 便捷绑定写重载
    result<void> set_int(const std::string& key, int64_t v)     { return set_value(key, RegistryValue(v)); }
    result<void> set_double(const std::string& key, double v)   { return set_value(key, RegistryValue(v)); }
    result<void> set_string(const std::string& key, const std::string& v) {
        return set_value(key, RegistryValue(v));
    }
    result<void> set_bool(const std::string& key, bool v)       { return set_value(key, RegistryValue(v)); }
    result<void> set_blob(const std::string& key, std::vector<uint8_t> v) {
        return set_value(key, RegistryValue(std::move(v)));
    }

    // ---- 读取 ----
    // 获取值，键不存在返回 not_found
    result<RegistryValue> get_value(const std::string& key) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = map_.find(key);
        if (it == map_.end())
            return result<RegistryValue>::failure(mylib::error_code::not_found,
                                                  "键不存在: " + key);
        return result<RegistryValue>::success(it->second);
    }

    // 类型化读取，类型不匹配返回 invalid_argument
    template<typename T>
    result<T> get(const std::string& key) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = map_.find(key);
        if (it == map_.end())
            return result<T>::failure(mylib::error_code::not_found,
                                      "键不存在: " + key);
        return it->second.template get_t<T>();
    }

    // 是否存在键
    bool has_key(const std::string& key) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return map_.find(key) != map_.end();
    }
    bool contains(const std::string& key) const { return has_key(key); }

    // 删除键，删除成功返回 true
    bool remove(const std::string& key) {
        std::lock_guard<std::mutex> lock(mutex_);
        return map_.erase(key) > 0;
    }

    // 清空注册表
    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        map_.clear();
    }

    // 条目数量
    size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return map_.size();
    }

    // 返回所有键（无序）
    std::vector<std::string> keys() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::string> result_keys;
        result_keys.reserve(map_.size());
        for (const auto& [key, value] : map_) {
            (void)value;
            result_keys.push_back(key);
        }
        return result_keys;
    }

    // 文本序列化（平坦键值，键内含 '.' 表示层级），供调试使用
    std::string dump() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::string> sorted;
        sorted.reserve(map_.size());
        for (const auto& [key, value] : map_) {
            (void)value;
            sorted.push_back(key);
        }
        std::sort(sorted.begin(), sorted.end());
        std::string out;
        for (const auto& key : sorted)
            out += key + " = " + map_.at(key).to_string() + "\n";
        return out;
    }

private:
    mutable std::mutex mutex_;                                  // 线程安全锁
    std::unordered_map<std::string, RegistryValue> map_;        // 底层存储
};

// ==============================================================================
// 全局默认注册表与线程局部注册表
// ==============================================================================
// 按 pattern 返回命名全局注册表（懒创建），pattern 默认为 "default"
inline KeyValueRegistry& registry(const std::string& pattern = "default") {
    static std::mutex map_mutex;
    static std::unordered_map<std::string, std::unique_ptr<KeyValueRegistry>> registries;
    std::lock_guard<std::mutex> lock(map_mutex);
    auto& ref = registries[pattern];
    if (!ref)
        ref = std::make_unique<KeyValueRegistry>();
    return *ref;
}

// 返回当前线程独立的局部注册表
inline KeyValueRegistry& thread_registry() {
    static thread_local KeyValueRegistry registry;
    return registry;
}

}  // namespace runtime::registry