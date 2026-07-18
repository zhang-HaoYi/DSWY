#pragma once

/**
 * @file config.hpp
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

#include "../message/print.hpp"
#include "../config.hpp"
#include "config_error.hpp"

namespace config {

    namespace sf = std::filesystem;
    using json = nlohmann::json;

    class MYLIB_API ConfigManager {
    public:
        ConfigManager(const ConfigManager&) = delete;
        ConfigManager& operator=(const ConfigManager&) = delete;
        ConfigManager(ConfigManager&&) = delete;
        ConfigManager& operator=(ConfigManager&&) = delete;

        static ConfigManager& get_instance();

        config_result<void> load(const std::string& config_path = "res/config.json");
        config_result<void> load_from_string(const std::string& json_str);
        bool is_loaded() const;
        config_result<bool> has(const std::string& key) const;

        config_result<std::string> get_string(const std::string& key) const;
        config_result<int> get_int(const std::string& key) const;
        config_result<int64_t> get_int64(const std::string& key) const;
        config_result<double> get_double(const std::string& key) const;
        config_result<bool> get_bool(const std::string& key) const;
        config_result<std::vector<std::string>> get_string_array(const std::string& key) const;
        config_result<std::vector<int>> get_int_array(const std::string& key) const;
        config_result<json> get_json(const std::string& key) const;
        config_result<json> get_all() const;
        std::string get_config_path() const;

        config_result<void> reload();
        void clear();

    private:
        ConfigManager();

        json get_nested_value(const std::string& key) const;
        std::vector<std::string> split_key(const std::string& key) const;

        json config_data_;
        std::string config_path_;
        bool loaded_;
        mutable std::shared_mutex mutex_;
    };

    MYLIB_API ConfigManager& get_config();

    MYLIB_API config_result<void> load_config(const std::string& config_path = "res/config.json");
    MYLIB_API config_result<bool> config_has(const std::string& key);
    MYLIB_API config_result<std::string> config_get_string(const std::string& key);
    MYLIB_API config_result<int> config_get_int(const std::string& key);
    MYLIB_API config_result<double> config_get_double(const std::string& key);
    MYLIB_API config_result<bool> config_get_bool(const std::string& key);

} // namespace config
