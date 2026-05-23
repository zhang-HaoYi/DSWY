/**
 * @file config.cpp
 * @brief 配置文件管理模块实现
 */

#include "mylib/config/config.hpp"

namespace config {

    ConfigManager& ConfigManager::get_instance() {
        static ConfigManager instance;
        return instance;
    }

    ConfigManager::ConfigManager() : loaded_(false) {}

    bool ConfigManager::load(const std::string& config_path) {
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

    bool ConfigManager::load_from_string(const std::string& json_str) {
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

    bool ConfigManager::is_loaded() const {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        return loaded_;
    }

    bool ConfigManager::has(const std::string& key) const {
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

    std::string ConfigManager::get_string(const std::string& key, const std::string& default_value) const {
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

    int ConfigManager::get_int(const std::string& key, int default_value) const {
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

    int64_t ConfigManager::get_int64(const std::string& key, int64_t default_value) const {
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

    double ConfigManager::get_double(const std::string& key, double default_value) const {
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

    bool ConfigManager::get_bool(const std::string& key, bool default_value) const {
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

    std::vector<std::string> ConfigManager::get_string_array(const std::string& key) const {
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

    std::vector<int> ConfigManager::get_int_array(const std::string& key) const {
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

    std::optional<json> ConfigManager::get_json(const std::string& key) const {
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

    std::optional<json> ConfigManager::get_all() const {
        std::shared_lock<std::shared_mutex> lock(mutex_);

        if (!loaded_) {
            print(MES::_war, "<Config> 配置尚未加载");
            return std::nullopt;
        }

        return std::optional<json>{config_data_};
    }

    std::string ConfigManager::get_config_path() const {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        return config_path_;
    }

    bool ConfigManager::reload() {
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

    void ConfigManager::clear() {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        config_data_.clear();
        loaded_ = false;
        print(MES::_inf, "<Config> 配置已清空");
    }

    json ConfigManager::get_nested_value(const std::string& key) const {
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

    std::vector<std::string> ConfigManager::split_key(const std::string& key) const {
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

    ConfigManager& get_config() {
        return ConfigManager::get_instance();
    }

    bool load_config(const std::string& config_path) {
        return ConfigManager::get_instance().load(config_path);
    }

    bool config_has(const std::string& key) {
        return ConfigManager::get_instance().has(key);
    }

    std::string config_get_string(const std::string& key, const std::string& default_value) {
        return ConfigManager::get_instance().get_string(key, default_value);
    }

    int config_get_int(const std::string& key, int default_value) {
        return ConfigManager::get_instance().get_int(key, default_value);
    }

    double config_get_double(const std::string& key, double default_value) {
        return ConfigManager::get_instance().get_double(key, default_value);
    }

    bool config_get_bool(const std::string& key, bool default_value) {
        return ConfigManager::get_instance().get_bool(key, default_value);
    }

} // namespace config
