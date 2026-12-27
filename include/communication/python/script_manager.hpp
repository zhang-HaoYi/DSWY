#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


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
 * auto init_result = manager.initialize("scripts");
 * if (!init_result.ok()) {
 *     // 处理错误：init_result.error_string()
 * }
 *
 * // 查找脚本
 * auto find_result = manager.find_script("main");
 * if (find_result.ok()) {
 *     for (const auto& path : find_result.value()) {
 *         // 处理脚本路径
 *     }
 * }
 *
 * // 获取所有脚本
 * const auto& all_scripts = manager.get_all_scripts();
 * @endcode
 */

#include "../../mylib/result.hpp"
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>
#include <algorithm>
#include <cctype>

namespace python {

/**
 * @brief 脚本管理器错误码枚举
 * @details 用于报告脚本管理过程中的错误
 */
enum class script_manager_error {
    success = 0,              ///< 成功
    directory_not_found,      ///< 目录不存在
    create_directory_failed,  ///< 创建目录失败
    not_a_directory,          ///< 路径不是目录
    scan_failed,              ///< 扫描目录失败
    invalid_script_name,      ///< 无效的脚本名称
    internal_error            ///< 内部错误
};

/**
 * @brief 获取错误消息
 * @param e 错误码
 * @return 错误消息字符串
 */
inline std::string error_message(script_manager_error e) {
    switch (e) {
        case script_manager_error::success: return "成功";
        case script_manager_error::directory_not_found: return "目录不存在";
        case script_manager_error::create_directory_failed: return "创建目录失败";
        case script_manager_error::not_a_directory: return "路径不是目录";
        case script_manager_error::scan_failed: return "扫描目录失败";
        case script_manager_error::invalid_script_name: return "无效的脚本名称";
        case script_manager_error::internal_error: return "内部错误";
        default: return "未知错误";
    }
}

/**
 * @brief Python 脚本管理器
 * @details 扫描目录中的 Python 脚本并提供查找功能
 * 
 * 该类会递归扫描指定目录，建立脚本名称到路径的映射，
 * 支持快速查找和获取所有脚本信息。
 */
class DSWY_API ScriptManager {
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
     * @return 成功或错误码
     * 
     * 扫描目录并建立脚本索引
     * 
     * @code
     * auto result = manager.initialize("scripts");
     * if (!result.ok()) {
     *     // 处理错误
     * }
     * @endcode
     */
    mylib::result<void, script_manager_error> initialize(const std::filesystem::path& directory) {
        base_dir_ = directory;
        script_map_.clear();

        // 检查目录是否存在
        if (!std::filesystem::exists(directory)) {
            // 尝试创建目录
            std::error_code ec;
            if (!std::filesystem::create_directories(directory, ec)) {
                return mylib::result<void, script_manager_error>::failure(
                    script_manager_error::create_directory_failed,
                    "创建目录失败: " + directory.string() + " (" + ec.message() + ")"
                );
            }
        } else if (!std::filesystem::is_directory(directory)) {
            return mylib::result<void, script_manager_error>::failure(
                script_manager_error::not_a_directory,
                "路径不是目录: " + directory.string()
            );
        }

        // 扫描目录
        auto scan_result = scan_directory(directory);
        if (!scan_result.ok()) {
            return scan_result;
        }

        return mylib::result<void, script_manager_error>::success();
    }

    /**
     * @brief 查找脚本
     * @param script_name 脚本名称（不含扩展名，忽略大小写）
     * @return 匹配的脚本路径列表或错误码
     * 
     * @code
     * auto result = manager.find_script("main");
     * if (result.ok()) {
     *     for (const auto& path : result.value()) {
     *         // 处理脚本路径
     *     }
     * }
     * @endcode
     */
    mylib::result<PathList, script_manager_error> find_script(const std::string& script_name) const {
        std::string normalized_name = normalize_script_name(script_name);
        auto it = script_map_.find(normalized_name);
        if (it == script_map_.end()) {
            // 未找到脚本时返回空列表
            return mylib::result<PathList, script_manager_error>::success(PathList());
        }
        return mylib::result<PathList, script_manager_error>::success(it->second);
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
    mylib::result<void, script_manager_error> scan_directory(const std::filesystem::path& directory) {
        std::error_code ec;
        auto it = std::filesystem::recursive_directory_iterator(directory, ec);
        if (ec) {
            return mylib::result<void, script_manager_error>::failure(
                script_manager_error::scan_failed,
                "扫描目录失败: " + directory.string() + " (" + ec.message() + ")"
            );
        }

        for (const auto& entry : it) {
            if (entry.is_regular_file() && entry.path().extension() == ".py") {
                std::string filename = entry.path().filename().string();
                std::string normalized_name = normalize_script_name(filename);
                std::filesystem::path relative_path = std::filesystem::relative(entry.path(), base_dir_, ec);
                if (ec) {
                    // 相对路径计算失败，使用绝对路径
                    relative_path = entry.path();
                }
                script_map_[normalized_name].push_back(relative_path);
            }
        }

        return mylib::result<void, script_manager_error>::success();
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
