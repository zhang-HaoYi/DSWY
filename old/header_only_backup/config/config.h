#pragma once

/**
 * @file config.h
 * @brief 配置文件管理模块
 * 
 * 提供配置文件的加载、解析和缓存功能，支持嵌套键名查询，线程安全
 */

#include <string>
#include <vector>
#include <optional>
#include <shared_mutex>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>

#include <nlohmann/json.hpp>
#include "../message/print.h"

namespace config {

    namespace sf = std::filesystem;
    using json = nlohmann::json;

    /**
     * @brief 配置管理器类（单例模式）
     * 
     * 负责配置文件的加载、解析和缓存，提供线程安全的配置查询接口
     */
    class ConfigManager {
    public:
        ConfigManager(const ConfigManager&) = delete;
        ConfigManager& operator=(const ConfigManager&) = delete;
        ConfigManager(ConfigManager&&) = delete;
        ConfigManager& operator=(ConfigManager&&) = delete;

        /**
         * @brief 获取单例实例
         * @return ConfigManager& 单例引用
         */
        static ConfigManager& get_instance() {
            static ConfigManager instance;
            return instance;
        }

        /**
         * @brief 从默认路径加载配置文件
         * @param config_path 配置文件路径（默认：res/config.json）
         * @return true 加载成功
         * @return false 加载失败
         */
        bool load(const std::string& config_path = "res/config.json") {
            std::unique_lock<std::shared_mutex> lock(mutex_);

            if (loaded_) {
                print(MES::_war, "<Config> 配置已加载，将重新加载");
                config_data_.clear();
                loaded_ = false;
            }

            config_path_ = config_path;

            if (!sf::exists(config_path)) {
                print(MES::_err, "<Config> 配置文件不存在: " + config_path);
                return false;
            }

            try {
                std::ifstream file(config_path);
                if (!file.is_open()) {
                    print(MES::_err, "<Config> 无法打开配置文件: " + config_path);
                    return false;
                }

                std::stringstream buffer;
                buffer << file.rdbuf();
                std::string content = buffer.str();

                config_data_ = json::parse(content);
                loaded_ = true;

                print(MES::_inf, "<Config> 配置文件加载成功: " + config_path);
                return true;
            }
            catch (const json::parse_error& e) {
                print(MES::_err, "<Config> JSON解析失败: " + std::string(e.what()));
                return false;
            }
            catch (const std::exception& e) {
                print(MES::_err, "<Config> 加载配置文件时发生异常: " + std::string(e.what()));
                return false;
            }
        }

        /**
         * @brief 从JSON字符串加载配置
         * @param json_str JSON字符串
         * @return true 加载成功
         * @return false 加载失败
         */
        bool load_from_string(const std::string& json_str) {
            std::unique_lock<std::shared_mutex> lock(mutex_);

            try {
                config_data_ = json::parse(json_str);
                loaded_ = true;
                config_path_ = "[string]";
                print(MES::_inf, "<Config> 从字符串加载配置成功");
                return true;
            }
            catch (const json::parse_error& e) {
                print(MES::_err, "<Config> JSON解析失败: " + std::string(e.what()));
                return false;
            }
        }

        /**
         * @brief 检查配置是否已加载
         * @return true 已加载
         * @return false 未加载
         */
        bool is_loaded() const {
            std::shared_lock<std::shared_mutex> lock(mutex_);
            return loaded_;
        }

        /**
         * @brief 检查配置项是否存在
         * @param key 键名（支持嵌套，如"database.host"）
         * @return true 存在
         * @return false 不存在
         */
        bool has(const std::string& key) const {
            std::shared_lock<std::shared_mutex> lock(mutex_);

            if (!loaded_) {
                print(MES::_war, "<Config> 配置尚未加载");
                return false;
            }

            try {
                json value = get_nested_value(key);
                return !value.is_null();
            }
            catch (...) {
                return false;
            }
        }

        /**
         * @brief 获取字符串配置项
         * @param key 键名（支持嵌套）
         * @param default_value 默认值
         * @return std::string 配置值
         */
        std::string get_string(const std::string& key, const std::string& default_value = "") const {
            std::shared_lock<std::shared_mutex> lock(mutex_);

            if (!loaded_) {
                print(MES::_war, "<Config> 配置尚未加载，返回默认值");
                return default_value;
            }

            try {
                json value = get_nested_value(key);
                if (value.is_null()) {
                    print(MES::_log, "<Config> 配置项不存在: " + key + "，返回默认值");
                    return default_value;
                }
                return value.get<std::string>();
            }
            catch (const std::exception& e) {
                print(MES::_war, "<Config> 获取配置项失败: " + key + " - " + e.what());
                return default_value;
            }
        }

        /**
         * @brief 获取整数配置项
         * @param key 键名（支持嵌套）
         * @param default_value 默认值
         * @return int 配置值
         */
        int get_int(const std::string& key, int default_value = 0) const {
            std::shared_lock<std::shared_mutex> lock(mutex_);

            if (!loaded_) {
                print(MES::_war, "<Config> 配置尚未加载，返回默认值");
                return default_value;
            }

            try {
                json value = get_nested_value(key);
                if (value.is_null()) {
                    print(MES::_log, "<Config> 配置项不存在: " + key + "，返回默认值");
                    return default_value;
                }
                return value.get<int>();
            }
            catch (const std::exception& e) {
                print(MES::_war, "<Config> 获取配置项失败: " + key + " - " + e.what());
                return default_value;
            }
        }

        /**
         * @brief 获取64位整数配置项
         * @param key 键名（支持嵌套）
         * @param default_value 默认值
         * @return int64_t 配置值
         */
        int64_t get_int64(const std::string& key, int64_t default_value = 0) const {
            std::shared_lock<std::shared_mutex> lock(mutex_);

            if (!loaded_) {
                print(MES::_war, "<Config> 配置尚未加载，返回默认值");
                return default_value;
            }

            try {
                json value = get_nested_value(key);
                if (value.is_null()) {
                    print(MES::_log, "<Config> 配置项不存在: " + key + "，返回默认值");
                    return default_value;
                }
                return value.get<int64_t>();
            }
            catch (const std::exception& e) {
                print(MES::_war, "<Config> 获取配置项失败: " + key + " - " + e.what());
                return default_value;
            }
        }

        /**
         * @brief 获取浮点数配置项
         * @param key 键名（支持嵌套）
         * @param default_value 默认值
         * @return double 配置值
         */
        double get_double(const std::string& key, double default_value = 0.0) const {
            std::shared_lock<std::shared_mutex> lock(mutex_);

            if (!loaded_) {
                print(MES::_war, "<Config> 配置尚未加载，返回默认值");
                return default_value;
            }

            try {
                json value = get_nested_value(key);
                if (value.is_null()) {
                    print(MES::_log, "<Config> 配置项不存在: " + key + "，返回默认值");
                    return default_value;
                }
                return value.get<double>();
            }
            catch (const std::exception& e) {
                print(MES::_war, "<Config> 获取配置项失败: " + key + " - " + e.what());
                return default_value;
            }
        }

        /**
         * @brief 获取布尔值配置项
         * @param key 键名（支持嵌套）
         * @param default_value 默认值
         * @return bool 配置值
         */
        bool get_bool(const std::string& key, bool default_value = false) const {
            std::shared_lock<std::shared_mutex> lock(mutex_);

            if (!loaded_) {
                print(MES::_war, "<Config> 配置尚未加载，返回默认值");
                return default_value;
            }

            try {
                json value = get_nested_value(key);
                if (value.is_null()) {
                    print(MES::_log, "<Config> 配置项不存在: " + key + "，返回默认值");
                    return default_value;
                }
                return value.get<bool>();
            }
            catch (const std::exception& e) {
                print(MES::_war, "<Config> 获取配置项失败: " + key + " - " + e.what());
                return default_value;
            }
        }

        /**
         * @brief 获取字符串数组配置项
         * @param key 键名（支持嵌套）
         * @return std::vector<std::string> 配置值数组
         */
        std::vector<std::string> get_string_array(const std::string& key) const {
            std::shared_lock<std::shared_mutex> lock(mutex_);

            if (!loaded_) {
                print(MES::_war, "<Config> 配置尚未加载，返回空数组");
                return {};
            }

            try {
                json value = get_nested_value(key);
                if (value.is_null()) {
                    print(MES::_log, "<Config> 配置项不存在: " + key + "，返回空数组");
                    return {};
                }
                return value.get<std::vector<std::string>>();
            }
            catch (const std::exception& e) {
                print(MES::_war, "<Config> 获取配置项失败: " + key + " - " + e.what());
                return {};
            }
        }

        /**
         * @brief 获取整数数组配置项
         * @param key 键名（支持嵌套）
         * @return std::vector<int> 配置值数组
         */
        std::vector<int> get_int_array(const std::string& key) const {
            std::shared_lock<std::shared_mutex> lock(mutex_);

            if (!loaded_) {
                print(MES::_war, "<Config> 配置尚未加载，返回空数组");
                return {};
            }

            try {
                json value = get_nested_value(key);
                if (value.is_null()) {
                    print(MES::_log, "<Config> 配置项不存在: " + key + "，返回空数组");
                    return {};
                }
                return value.get<std::vector<int>>();
            }
            catch (const std::exception& e) {
                print(MES::_war, "<Config> 获取配置项失败: " + key + " - " + e.what());
                return {};
            }
        }

        /**
         * @brief 获取JSON对象配置项
         * @param key 键名（支持嵌套）
         * @return std::optional<json> 配置值（如果不存在返回std::nullopt）
         */
        std::optional<json> get_json(const std::string& key) const {
            std::shared_lock<std::shared_mutex> lock(mutex_);

            if (!loaded_) {
                print(MES::_war, "<Config> 配置尚未加载");
                return std::nullopt;
            }

            try {
                json value = get_nested_value(key);
                if (value.is_null()) {
                    print(MES::_log, "<Config> 配置项不存在: " + key);
                    return std::nullopt;
                }
                return value;
            }
            catch (const std::exception& e) {
                print(MES::_war, "<Config> 获取配置项失败: " + key + " - " + e.what());
                return std::nullopt;
            }
        }

        /**
         * @brief 获取整个配置JSON对象
         * @return std::optional<json> 配置对象（如果未加载返回std::nullopt）
         */
        std::optional<json> get_all() const {
            std::shared_lock<std::shared_mutex> lock(mutex_);

            if (!loaded_) {
                print(MES::_war, "<Config> 配置尚未加载");
                return std::nullopt;
            }

            return std::optional<json>{config_data_};
        }

        /**
         * @brief 获取配置文件路径
         * @return std::string 配置文件路径
         */
        std::string get_config_path() const {
            std::shared_lock<std::shared_mutex> lock(mutex_);
            return config_path_;
        }

        /**
         * @brief 重新加载配置文件
         * @return true 重载成功
         * @return false 重载失败
         */
        bool reload() {
            std::string path;
            {
                std::shared_lock<std::shared_mutex> lock(mutex_);
                path = config_path_;
            }

            if (path.empty() || path == "[string]") {
                print(MES::_war, "<Config> 无法重载：配置是从字符串加载的或路径为空");
                return false;
            }

            return load(path);
        }

        /**
         * @brief 清空配置
         */
        void clear() {
            std::unique_lock<std::shared_mutex> lock(mutex_);
            config_data_.clear();
            loaded_ = false;
            print(MES::_inf, "<Config> 配置已清空");
        }

    private:
        ConfigManager() : loaded_(false) {}

        /**
         * @brief 获取嵌套键名的值
         * @param key 键名（支持嵌套，如"database.host"）
         * @return json 值（如果不存在返回null）
         */
        json get_nested_value(const std::string& key) const {
            std::vector<std::string> keys = split_key(key);
            
            json current = config_data_;
            for (const auto& k : keys) {
                if (current.is_object() && current.contains(k)) {
                    current = current[k];
                }
                else {
                    return json();
                }
            }
            
            return current;
        }

        /**
         * @brief 分割键名
         * @param key 键名（支持嵌套）
         * @return std::vector<std::string> 键名列表
         */
        std::vector<std::string> split_key(const std::string& key) const {
            std::vector<std::string> keys;
            std::string current;
            
            for (char c : key) {
                if (c == '.') {
                    if (!current.empty()) {
                        keys.push_back(current);
                        current.clear();
                    }
                }
                else {
                    current += c;
                }
            }
            
            if (!current.empty()) {
                keys.push_back(current);
            }
            
            return keys;
        }

    private:
        json config_data_;                  // 配置数据
        std::string config_path_;           // 配置文件路径
        bool loaded_;                       // 是否已加载
        mutable std::shared_mutex mutex_;   // 读写锁（mutable允许在const方法中使用）
    };

    // 全局便捷访问函数
    inline ConfigManager& config = ConfigManager::get_instance();

    /**
     * @brief 加载配置文件
     * @param config_path 配置文件路径（默认：res/config.json）
     * @return true 加载成功
     * @return false 加载失败
     */
    inline bool load_config(const std::string& config_path = "res/config.json") {
        return ConfigManager::get_instance().load(config_path);
    }

    /**
     * @brief 检查配置项是否存在
     * @param key 键名
     * @return true 存在
     * @return false 不存在
     */
    inline bool config_has(const std::string& key) {
        return ConfigManager::get_instance().has(key);
    }

    /**
     * @brief 获取字符串配置项
     * @param key 键名
     * @param default_value 默认值
     * @return std::string 配置值
     */
    inline std::string config_get_string(const std::string& key, const std::string& default_value = "") {
        return ConfigManager::get_instance().get_string(key, default_value);
    }

    /**
     * @brief 获取整数配置项
     * @param key 键名
     * @param default_value 默认值
     * @return int 配置值
     */
    inline int config_get_int(const std::string& key, int default_value = 0) {
        return ConfigManager::get_instance().get_int(key, default_value);
    }

    /**
     * @brief 获取浮点数配置项
     * @param key 键名
     * @param default_value 默认值
     * @return double 配置值
     */
    inline double config_get_double(const std::string& key, double default_value = 0.0) {
        return ConfigManager::get_instance().get_double(key, default_value);
    }

    /**
     * @brief 获取布尔值配置项
     * @param key 键名
     * @param default_value 默认值
     * @return bool 配置值
     */
    inline bool config_get_bool(const std::string& key, bool default_value = false) {
        return ConfigManager::get_instance().get_bool(key, default_value);
    }

} // namespace config
