#pragma once

/**
 * @file language.h
 * @brief 语言通配功能模块
 * 
 * 提供多语言支持，允许通过[中文文本]格式的占位符获取对应语言的翻译文本
 * 支持语言文件加载、缓存、线程安全，与message模块原生适配
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏与依赖引入）
// language.h 为纯头文件实现（全部 inline，无对应 .cpp），不标注 DSWY_API。
// ==============================================================================

#include <string>
#include <unordered_map>
#include <shared_mutex>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <regex>
#include <optional>

#include <nlohmann/json.hpp>

#include "../config.hpp"
#include "../message/print.hpp"
#include "../file/path.hpp"
#include "config_error.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_API -> DSWY_API；mylib::result 兼容别名由
// dswy/result.hpp 别名区提供，模块正文仅用 dswy:: 规范名）
// ==============================================================================

#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_API 与 DSWY_* 规范名）
// ==============================================================================

namespace config {

    namespace sf = std::filesystem;
    using json = nlohmann::json;

    /**
     * @brief 语言管理器类（单例模式）
     * 
     * 负责语言文件的加载、解析和缓存，提供线程安全的语言文本查询接口
     */
    class LanguageManager {
    public:
        LanguageManager(const LanguageManager&) = delete;
        LanguageManager& operator=(const LanguageManager&) = delete;
        LanguageManager(LanguageManager&&) = delete;
        LanguageManager& operator=(LanguageManager&&) = delete;

        /**
         * @brief 获取单例实例
         * @return LanguageManager& 单例引用
         */
        static LanguageManager& get_instance() {
            static LanguageManager instance;
            return instance;
        }

        /**
         * @brief 从默认路径加载语言文件
         * @param language_name 语言名称（如"zh_CN"、"en_US"）
         * @param file_path 语言文件路径（默认：res/language/{language_name}.json）
         * @return config_result<void> 加载结果
         */
        config_result<void> load_language(const std::string& language_name, const std::string& file_path = "") {
            std::unique_lock<std::shared_mutex> lock(mutex_);

            std::string actual_path = file_path;
            if (actual_path.empty()) {
                sf::path exe_path = file::get_executable_path();
                sf::path exe_dir = exe_path.parent_path();
                actual_path = (exe_dir / "res" / "language" / (language_name + ".json")).string();
            }

            if (!sf::exists(actual_path)) {
                std::string msg = "<Language> 语言文件不存在: " + actual_path;
                print(MES::_err, msg);
                return config_result<void>::failure(error::file_not_found, msg);
            }

            try {
                std::ifstream file(actual_path);
                if (!file.is_open()) {
                    std::string msg = "<Language> 无法打开语言文件: " + actual_path;
                    print(MES::_err, msg);
                    return config_result<void>::failure(error::cannot_open_file, msg);
                }

                std::stringstream buffer;
                buffer << file.rdbuf();
                std::string content = buffer.str();

                json lang_data = json::parse(content);

                if (!lang_data.is_object()) {
                    std::string msg = "<Language> 语言文件格式错误，根节点必须是JSON对象: " + actual_path;
                    print(MES::_err, msg);
                    return config_result<void>::failure(error::parse_error, msg);
                }

                LanguageData data;
                data.language_name_ = language_name;
                data.file_path_ = actual_path;

                for (auto& [key, value] : lang_data.items()) {
                    if (value.is_string()) {
                        data.translations_[key] = value.get<std::string>();
                    }
                }

                languages_[language_name] = std::move(data);

                print(MES::_inf, "<Language> 语言文件加载成功: " + language_name + " (" + actual_path + ")");
                return config_result<void>::success();
            }
            catch (const json::parse_error& e) {
                std::string msg = "<Language> JSON解析失败: " + std::string(e.what());
                print(MES::_err, msg);
                return config_result<void>::failure(error::parse_error, msg);
            }
            catch (const std::exception& e) {
                std::string msg = "<Language> 加载语言文件时发生异常: " + std::string(e.what());
                print(MES::_err, msg);
                return config_result<void>::failure(error::internal_error, msg);
            }
        }

        /**
         * @brief 设置当前语言
         * @param language_name 语言名称
         * @return config_result<void> 设置结果
         */
        config_result<void> set_current_language(const std::string& language_name) {
            std::unique_lock<std::shared_mutex> lock(mutex_);

            // 如果设置为中文（默认语言），直接设置并清空其他语言
            if (language_name == "zh_CN") {
                current_language_ = "zh_CN";
                languages_.clear();
                print(MES::_inf, "<Language> 当前语言已切换为: zh_CN（默认语言），已清空其他语言文件");
                return config_result<void>::success();
            }

            // 其他语言需要先加载
            if (languages_.find(language_name) == languages_.end()) {
                std::string msg = "<Language> 语言未加载: " + language_name;
                print(MES::_war, msg);
                return config_result<void>::failure(error::language_not_loaded, msg);
            }

            current_language_ = language_name;
            print(MES::_inf, "<Language> 当前语言已切换为: " + language_name);
            return config_result<void>::success();
        }

        /**
         * @brief 获取当前语言
         * @return std::string 当前语言名称
         */
        std::string get_current_language() const {
            std::shared_lock<std::shared_mutex> lock(mutex_);
            return current_language_;
        }

        /**
         * @brief 获取翻译文本
         * @param chinese_text 中文文本
         * @return std::string 翻译后的文本（如果当前语言是中文或翻译不存在，返回原始中文文本）
         */
        std::string get_text(const std::string& chinese_text) const {
            std::shared_lock<std::shared_mutex> lock(mutex_);

            if (current_language_ == "zh_CN" || current_language_.empty()) {
                return chinese_text;
            }

            auto lang_it = languages_.find(current_language_);
            if (lang_it == languages_.end()) {
                print(MES::_log, "<Language> 当前语言未加载: " + current_language_);
                return chinese_text;
            }

            auto trans_it = lang_it->second.translations_.find(chinese_text);
            if (trans_it == lang_it->second.translations_.end()) {
                print(MES::_log, "<Language> 翻译不存在: [" + chinese_text + "]");
                return chinese_text;
            }

            return trans_it->second;
        }

        /**
         * @brief 格式化包含占位符的文本
         * @param text 包含[中文文本]占位符的文本
         * @return std::string 格式化后的文本
         * 
         * 示例：
         * 输入: "欢迎来到[世界]！"
         * 输出: "Welcome to World!"（如果当前语言是英语）
         */
        std::string format_text(const std::string& text) const {
            std::shared_lock<std::shared_mutex> lock(mutex_);

            std::string result = text;
            std::regex pattern(R"(\[([^\]]+)\])");
            std::smatch match;
            
            std::string formatted;
            std::string::const_iterator search_start = text.cbegin();
            
            while (std::regex_search(search_start, text.cend(), match, pattern)) {
                formatted += match.prefix().str();
                
                std::string chinese_text = match[1].str();
                formatted += get_text_internal(chinese_text);
                
                search_start = match.suffix().first;
            }
            
            formatted += std::string(search_start, text.cend());
            
            return formatted;
        }

        /**
         * @brief 检查语言是否已加载
         * @param language_name 语言名称
         * @return true 已加载
         * @return false 未加载
         */
        bool has_language(const std::string& language_name) const {
            std::shared_lock<std::shared_mutex> lock(mutex_);
            // zh_CN 是默认语言，始终返回 true
            if (language_name == "zh_CN") {
                return true;
            }
            return languages_.find(language_name) != languages_.end();
        }

        /**
         * @brief 检查翻译是否存在
         * @param chinese_text 中文文本
         * @param language_name 语言名称（可选，默认使用当前语言）
         * @return true 存在
         * @return false 不存在
         */
        bool has_translation(const std::string& chinese_text, const std::string& language_name = "") const {
            std::shared_lock<std::shared_mutex> lock(mutex_);

            std::string lang = language_name.empty() ? current_language_ : language_name;
            
            if (lang == "zh_CN" || lang.empty()) {
                return true;
            }

            auto lang_it = languages_.find(lang);
            if (lang_it == languages_.end()) {
                return false;
            }

            return lang_it->second.translations_.find(chinese_text) != lang_it->second.translations_.end();
        }

        /**
         * @brief 获取所有已加载的语言列表
         * @return std::vector<std::string> 语言名称列表
         */
        std::vector<std::string> get_loaded_languages() const {
            std::shared_lock<std::shared_mutex> lock(mutex_);
            
            std::vector<std::string> languages;
            // 始终包含默认语言 zh_CN
            languages.push_back("zh_CN");
            
            for (const auto& [name, data] : languages_) {
                if (name != "zh_CN") {
                    languages.push_back(name);
                }
            }
            return languages;
        }

        /**
         * @brief 清空所有语言数据
         */
        void clear() {
            std::unique_lock<std::shared_mutex> lock(mutex_);
            languages_.clear();
            current_language_ = "zh_CN";
            print(MES::_inf, "<Language> 所有语言数据已清空");
        }

        /**
         * @brief 重新加载指定语言文件
         * @param language_name 语言名称
         * @return config_result<void> 重载结果
         */
        config_result<void> reload_language(const std::string& language_name) {
            std::shared_lock<std::shared_mutex> lock(mutex_);

            auto it = languages_.find(language_name);
            if (it == languages_.end()) {
                std::string msg = "<Language> 语言未加载，无法重载: " + language_name;
                print(MES::_war, msg);
                return config_result<void>::failure(error::language_not_loaded, msg);
            }

            std::string file_path = it->second.file_path_;
            lock.unlock();

            return load_language(language_name, file_path);
        }

    private:
        LanguageManager() : current_language_("zh_CN") {
            print(MES::_inf, "<Language> 语言管理器初始化完成，默认语言：中文");
        }

        /**
         * @brief 内部获取文本函数（不加锁，用于format_text内部调用）
         * @param chinese_text 中文文本
         * @return std::string 翻译后的文本
         */
        std::string get_text_internal(const std::string& chinese_text) const {
            if (current_language_ == "zh_CN" || current_language_.empty()) {
                return chinese_text;
            }

            auto lang_it = languages_.find(current_language_);
            if (lang_it == languages_.end()) {
                return chinese_text;
            }

            auto trans_it = lang_it->second.translations_.find(chinese_text);
            if (trans_it == lang_it->second.translations_.end()) {
                return chinese_text;
            }

            return trans_it->second;
        }

    private:
        struct LanguageData {
            std::string language_name_;
            std::string file_path_;
            std::unordered_map<std::string, std::string> translations_;
        };

        std::unordered_map<std::string, LanguageData> languages_;
        std::string current_language_;
        mutable std::shared_mutex mutex_;
    };

    inline LanguageManager& language = LanguageManager::get_instance();

    /**
     * @brief 加载语言文件
     * @param language_name 语言名称
     * @param file_path 语言文件路径（可选）
     * @return config_result<void> 加载结果
     */
    inline config_result<void> load_language(const std::string& language_name, const std::string& file_path = "") {
        return LanguageManager::get_instance().load_language(language_name, file_path);
    }

    /**
     * @brief 设置当前语言
     * @param language_name 语言名称
     * @return config_result<void> 设置结果
     */
    inline config_result<void> set_language(const std::string& language_name) {
        return LanguageManager::get_instance().set_current_language(language_name);
    }

    /**
     * @brief 获取当前语言
     * @return std::string 当前语言名称
     */
    inline std::string get_language() {
        return LanguageManager::get_instance().get_current_language();
    }

    /**
     * @brief 获取翻译文本
     * @param chinese_text 中文文本
     * @return std::string 翻译后的文本
     */
    inline std::string lang(const std::string& chinese_text) {
        return LanguageManager::get_instance().get_text(chinese_text);
    }

    /**
     * @brief 格式化包含占位符的文本
     * @param text 包含[中文文本]占位符的文本
     * @return std::string 格式化后的文本
     */
    inline std::string lang_format(const std::string& text) {
        return LanguageManager::get_instance().format_text(text);
    }

    /**
     * @brief 检查语言是否已加载
     * @param language_name 语言名称
     * @return true 已加载
     * @return false 未加载
     */
    inline bool has_language(const std::string& language_name) {
        return LanguageManager::get_instance().has_language(language_name);
    }

    /**
     * @brief 检查翻译是否存在
     * @param chinese_text 中文文本
     * @param language_name 语言名称（可选）
     * @return true 存在
     * @return false 不存在
     */
    inline bool has_translation(const std::string& chinese_text, const std::string& language_name = "") {
        return LanguageManager::get_instance().has_translation(chinese_text, language_name);
    }

} // namespace config
