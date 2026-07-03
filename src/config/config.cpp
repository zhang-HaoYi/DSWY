/**
 * @file config.cpp
 * @brief 配置文件管理模块实现
 *
 * 使用 mylib::result<T, config::error> 统一返回操作结果。
 */

#include "config/config.hpp"

namespace config {

    ConfigManager& ConfigManager::get_instance() {
        static ConfigManager instance;
        return instance;
    }

    ConfigManager::ConfigManager() : loaded_(false) {}

    config_result<void> ConfigManager::load(const std::string& config_path) {
        std::unique_lock<std::shared_mutex> lock(mutex_);

        if (loaded_) {
            print(MES::_war, "<Config> 配置已加载，将重新加载");
            config_data_.clear();
            loaded_ = false;
        }

        config_path_ = config_path;

        if (!sf::exists(config_path)) {
            std::string msg = "<Config> 配置文件不存在: " + config_path;
            print(MES::_err, msg);
            return config_result<void>::failure(error::file_not_found, msg);
        }

        try {
            std::ifstream file(config_path);
            if (!file.is_open()) {
                std::string msg = "<Config> 无法打开配置文件: " + config_path;
                print(MES::_err, msg);
                return config_result<void>::failure(error::cannot_open_file, msg);
            }

            std::stringstream buffer;
            buffer << file.rdbuf();
            std::string content = buffer.str();

            config_data_ = json::parse(content);
            loaded_ = true;

            print(MES::_inf, "<Config> 配置文件加载成功: " + config_path);
            return config_result<void>::success();
        }
        catch (const json::parse_error& e) {
            std::string msg = "<Config> JSON解析失败: " + std::string(e.what());
            print(MES::_err, msg);
            return config_result<void>::failure(error::parse_error, msg);
        }
        catch (const std::exception& e) {
            std::string msg = "<Config> 加载配置文件时发生异常: " + std::string(e.what());
            print(MES::_err, msg);
            return config_result<void>::failure(error::internal_error, msg);
        }
    }

    config_result<void> ConfigManager::load_from_string(const std::string& json_str) {
        std::unique_lock<std::shared_mutex> lock(mutex_);

        try {
            config_data_ = json::parse(json_str);
            loaded_ = true;
            config_path_ = "[string]";
            print(MES::_inf, "<Config> 从字符串加载配置成功");
            return config_result<void>::success();
        }
        catch (const json::parse_error& e) {
            std::string msg = "<Config> JSON解析失败: " + std::string(e.what());
            print(MES::_err, msg);
            return config_result<void>::failure(error::parse_error, msg);
        }
    }

    bool ConfigManager::is_loaded() const {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        return loaded_;
    }

    config_result<bool> ConfigManager::has(const std::string& key) const {
        std::shared_lock<std::shared_mutex> lock(mutex_);

        if (!loaded_) {
            std::string msg = "<Config> 配置尚未加载";
            print(MES::_war, msg);
            return config_result<bool>::failure(error::not_loaded, msg);
        }

        try {
            json value = get_nested_value(key);
            return config_result<bool>::success(!value.is_null());
        }
        catch (const std::exception& e) {
            std::string msg = "<Config> 检查配置项失败: " + key + " - " + e.what();
            print(MES::_war, msg);
            return config_result<bool>::failure(error::internal_error, msg);
        }
    }

    config_result<std::string> ConfigManager::get_string(const std::string& key) const {
        std::shared_lock<std::shared_mutex> lock(mutex_);

        if (!loaded_) {
            std::string msg = "<Config> 配置尚未加载";
            print(MES::_war, msg);
            return config_result<std::string>::failure(error::not_loaded, msg);
        }

        try {
            json value = get_nested_value(key);
            if (value.is_null()) {
                std::string msg = "<Config> 配置项不存在: " + key;
                print(MES::_log, msg);
                return config_result<std::string>::failure(error::key_not_found, msg);
            }
            return config_result<std::string>::success(value.get<std::string>());
        }
        catch (const std::exception& e) {
            std::string msg = "<Config> 获取配置项失败: " + key + " - " + e.what();
            print(MES::_war, msg);
            return config_result<std::string>::failure(error::type_mismatch, msg);
        }
    }

    config_result<int> ConfigManager::get_int(const std::string& key) const {
        std::shared_lock<std::shared_mutex> lock(mutex_);

        if (!loaded_) {
            std::string msg = "<Config> 配置尚未加载";
            print(MES::_war, msg);
            return config_result<int>::failure(error::not_loaded, msg);
        }

        try {
            json value = get_nested_value(key);
            if (value.is_null()) {
                std::string msg = "<Config> 配置项不存在: " + key;
                print(MES::_log, msg);
                return config_result<int>::failure(error::key_not_found, msg);
            }
            return config_result<int>::success(value.get<int>());
        }
        catch (const std::exception& e) {
            std::string msg = "<Config> 获取配置项失败: " + key + " - " + e.what();
            print(MES::_war, msg);
            return config_result<int>::failure(error::type_mismatch, msg);
        }
    }

    config_result<int64_t> ConfigManager::get_int64(const std::string& key) const {
        std::shared_lock<std::shared_mutex> lock(mutex_);

        if (!loaded_) {
            std::string msg = "<Config> 配置尚未加载";
            print(MES::_war, msg);
            return config_result<int64_t>::failure(error::not_loaded, msg);
        }

        try {
            json value = get_nested_value(key);
            if (value.is_null()) {
                std::string msg = "<Config> 配置项不存在: " + key;
                print(MES::_log, msg);
                return config_result<int64_t>::failure(error::key_not_found, msg);
            }
            return config_result<int64_t>::success(value.get<int64_t>());
        }
        catch (const std::exception& e) {
            std::string msg = "<Config> 获取配置项失败: " + key + " - " + e.what();
            print(MES::_war, msg);
            return config_result<int64_t>::failure(error::type_mismatch, msg);
        }
    }

    config_result<double> ConfigManager::get_double(const std::string& key) const {
        std::shared_lock<std::shared_mutex> lock(mutex_);

        if (!loaded_) {
            std::string msg = "<Config> 配置尚未加载";
            print(MES::_war, msg);
            return config_result<double>::failure(error::not_loaded, msg);
        }

        try {
            json value = get_nested_value(key);
            if (value.is_null()) {
                std::string msg = "<Config> 配置项不存在: " + key;
                print(MES::_log, msg);
                return config_result<double>::failure(error::key_not_found, msg);
            }
            return config_result<double>::success(value.get<double>());
        }
        catch (const std::exception& e) {
            std::string msg = "<Config> 获取配置项失败: " + key + " - " + e.what();
            print(MES::_war, msg);
            return config_result<double>::failure(error::type_mismatch, msg);
        }
    }

    config_result<bool> ConfigManager::get_bool(const std::string& key) const {
        std::shared_lock<std::shared_mutex> lock(mutex_);

        if (!loaded_) {
            std::string msg = "<Config> 配置尚未加载";
            print(MES::_war, msg);
            return config_result<bool>::failure(error::not_loaded, msg);
        }

        try {
            json value = get_nested_value(key);
            if (value.is_null()) {
                std::string msg = "<Config> 配置项不存在: " + key;
                print(MES::_log, msg);
                return config_result<bool>::failure(error::key_not_found, msg);
            }
            return config_result<bool>::success(value.get<bool>());
        }
        catch (const std::exception& e) {
            std::string msg = "<Config> 获取配置项失败: " + key + " - " + e.what();
            print(MES::_war, msg);
            return config_result<bool>::failure(error::type_mismatch, msg);
        }
    }

    config_result<std::vector<std::string>> ConfigManager::get_string_array(const std::string& key) const {
        std::shared_lock<std::shared_mutex> lock(mutex_);

        if (!loaded_) {
            std::string msg = "<Config> 配置尚未加载";
            print(MES::_war, msg);
            return config_result<std::vector<std::string>>::failure(error::not_loaded, msg);
        }

        try {
            json value = get_nested_value(key);
            if (value.is_null()) {
                std::string msg = "<Config> 配置项不存在: " + key;
                print(MES::_log, msg);
                return config_result<std::vector<std::string>>::failure(error::key_not_found, msg);
            }
            return config_result<std::vector<std::string>>::success(value.get<std::vector<std::string>>());
        }
        catch (const std::exception& e) {
            std::string msg = "<Config> 获取配置项失败: " + key + " - " + e.what();
            print(MES::_war, msg);
            return config_result<std::vector<std::string>>::failure(error::type_mismatch, msg);
        }
    }

    config_result<std::vector<int>> ConfigManager::get_int_array(const std::string& key) const {
        std::shared_lock<std::shared_mutex> lock(mutex_);

        if (!loaded_) {
            std::string msg = "<Config> 配置尚未加载";
            print(MES::_war, msg);
            return config_result<std::vector<int>>::failure(error::not_loaded, msg);
        }

        try {
            json value = get_nested_value(key);
            if (value.is_null()) {
                std::string msg = "<Config> 配置项不存在: " + key;
                print(MES::_log, msg);
                return config_result<std::vector<int>>::failure(error::key_not_found, msg);
            }
            return config_result<std::vector<int>>::success(value.get<std::vector<int>>());
        }
        catch (const std::exception& e) {
            std::string msg = "<Config> 获取配置项失败: " + key + " - " + e.what();
            print(MES::_war, msg);
            return config_result<std::vector<int>>::failure(error::type_mismatch, msg);
        }
    }

    config_result<json> ConfigManager::get_json(const std::string& key) const {
        std::shared_lock<std::shared_mutex> lock(mutex_);

        if (!loaded_) {
            std::string msg = "<Config> 配置尚未加载";
            print(MES::_war, msg);
            return config_result<json>::failure(error::not_loaded, msg);
        }

        try {
            json value = get_nested_value(key);
            if (value.is_null()) {
                std::string msg = "<Config> 配置项不存在: " + key;
                print(MES::_log, msg);
                return config_result<json>::failure(error::key_not_found, msg);
            }
            return config_result<json>::success(value);
        }
        catch (const std::exception& e) {
            std::string msg = "<Config> 获取配置项失败: " + key + " - " + e.what();
            print(MES::_war, msg);
            return config_result<json>::failure(error::internal_error, msg);
        }
    }

    config_result<json> ConfigManager::get_all() const {
        std::shared_lock<std::shared_mutex> lock(mutex_);

        if (!loaded_) {
            std::string msg = "<Config> 配置尚未加载";
            print(MES::_war, msg);
            return config_result<json>::failure(error::not_loaded, msg);
        }

        return config_result<json>::success(config_data_);
    }

    std::string ConfigManager::get_config_path() const {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        return config_path_;
    }

    config_result<void> ConfigManager::reload() {
        std::string path;
        {
            std::shared_lock<std::shared_mutex> lock(mutex_);
            path = config_path_;
        }

        if (path.empty() || path == "[string]") {
            std::string msg = "<Config> 无法重载：配置是从字符串加载的或路径为空";
            print(MES::_war, msg);
            return config_result<void>::failure(error::unsupported_operation, msg);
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

    config_result<void> load_config(const std::string& config_path) {
        return ConfigManager::get_instance().load(config_path);
    }

    config_result<bool> config_has(const std::string& key) {
        return ConfigManager::get_instance().has(key);
    }

    config_result<std::string> config_get_string(const std::string& key) {
        return ConfigManager::get_instance().get_string(key);
    }

    config_result<int> config_get_int(const std::string& key) {
        return ConfigManager::get_instance().get_int(key);
    }

    config_result<double> config_get_double(const std::string& key) {
        return ConfigManager::get_instance().get_double(key);
    }

    config_result<bool> config_get_bool(const std::string& key) {
        return ConfigManager::get_instance().get_bool(key);
    }

} // namespace config
