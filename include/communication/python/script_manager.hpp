#pragma once

/**
 * @file script_manager.hpp
 * @brief Python 脚本管理器
 * @details 提供脚本扫描、查找功能
 * 
 * 功能特点：
 * - 递归扫描目录中的 Python 脚本
 * - 支持按名称查找脚本
 * - 自动规范化脚本名称（忽略大小写和扩展名）
 * 
 * 使用示例：
 * @code
 * #include <mylib/python/script_manager.hpp>
 * 
 * python::ScriptManager manager;
 * manager.initialize("scripts");
 * 
 * // 查找脚本
 * auto paths = manager.find_script("main");
 * for (const auto& path : paths) {
 *     print(MES::_inf, "找到脚本: " + path.string());
 * }
 * 
 * // 获取所有脚本
 * const auto& all_scripts = manager.get_all_scripts();
 * @endcode
 */

#include "../../config.hpp"
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>
#include <stdexcept>
#include <algorithm>
#include <cctype>

namespace python {

/**
 * @brief 脚本管理器异常类
 * @details 用于报告脚本管理过程中的错误
 */
class ScriptManagerException : public std::exception {
public:
    /**
     * @brief 构造函数
     * @param message 错误消息
     */
    explicit ScriptManagerException(const std::string& message)
        : message_(message) {}

    /**
     * @brief 获取错误消息
     * @return 错误消息字符串
     */
    const char* what() const noexcept override {
        return message_.c_str();
    }

private:
    std::string message_; ///< 错误消息
};

/**
 * @brief Python 脚本管理器
 * @details 扫描目录中的 Python 脚本并提供查找功能
 * 
 * 该类会递归扫描指定目录，建立脚本名称到路径的映射，
 * 支持快速查找和获取所有脚本信息。
 */
class MYLIB_API ScriptManager {
private:
    using PathList = std::vector<std::filesystem::path>;
    std::unordered_map<std::string, PathList> script_map_; ///< 脚本名称到路径列表的映射
    std::filesystem::path base_dir_;                       ///< 基础目录

public:
    ScriptManager() = default;
    ~ScriptManager() = default;

    /**
     * @brief 初始化脚本管理器
     * @param directory 脚本目录路径
     * @throws ScriptManagerException 如果目录不存在或无法访问
     * 
     * 扫描目录并建立脚本索引
     * 
     * @code
     * manager.initialize("scripts");
     * @endcode
     */
    void initialize(const std::filesystem::path& directory) noexcept(false) {
        try {
            base_dir_ = directory;
            script_map_.clear();

            if (!std::filesystem::exists(directory)) {
                if (!std::filesystem::create_directories(directory)) {
                    throw ScriptManagerException("Failed to create directory: " + directory.string());
                }
            } else if (!std::filesystem::is_directory(directory)) {
                throw ScriptManagerException("Path is not a directory: " + directory.string());
            }

            scan_directory(directory);
        } catch (const std::filesystem::filesystem_error& e) {
            throw ScriptManagerException("Filesystem error: " + std::string(e.what()));
        } catch (const ScriptManagerException&) {
            throw;
        } catch (const std::exception& e) {
            throw ScriptManagerException("Unexpected error: " + std::string(e.what()));
        }
    }

    /**
     * @brief 查找脚本
     * @param script_name 脚本名称（不含扩展名，忽略大小写）
     * @return 匹配的脚本路径列表
     * 
     * @code
     * auto paths = manager.find_script("main");
     * @endcode
     */
    PathList find_script(const std::string& script_name) const noexcept(false) {
        try {
            std::string normalized_name = normalize_script_name(script_name);
            auto it = script_map_.find(normalized_name);
            if (it == script_map_.end()) {
                return PathList();
            }
            return it->second;
        } catch (const std::exception& e) {
            throw ScriptManagerException("Error finding script: " + std::string(e.what()));
        }
    }

    /**
     * @brief 获取所有脚本
     * @return 脚本名称到路径列表的映射
     */
    const std::unordered_map<std::string, PathList>& get_all_scripts() const noexcept {
        return script_map_;
    }

private:
    /// 递归扫描目录
    void scan_directory(const std::filesystem::path& directory) noexcept(false) {
        try {
            for (const auto& entry : std::filesystem::recursive_directory_iterator(directory)) {
                if (entry.is_regular_file() && entry.path().extension() == ".py") {
                    std::string filename = entry.path().filename().string();
                    std::string normalized_name = normalize_script_name(filename);
                    std::filesystem::path relative_path = std::filesystem::relative(entry.path(), base_dir_);
                    script_map_[normalized_name].push_back(relative_path);
                }
            }
        } catch (const std::filesystem::filesystem_error& e) {
            throw ScriptManagerException("Error scanning directory: " + std::string(e.what()));
        }
    }

    /// 规范化脚本名称（去除扩展名，转小写）
    std::string normalize_script_name(const std::string& filename) const {
        std::string name = filename;
        if (!name.empty() && name.substr(name.size() - 3) == ".py") {
            name = name.substr(0, name.size() - 3);
        }
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) {
            return std::tolower(c);
        });
        return name;
    }
};

} // namespace python
