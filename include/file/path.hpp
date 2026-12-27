#pragma once

/**
 * @file path.hpp
 * @brief 文件路径操作模块
 *
 * 提供跨平台的文件路径操作，包括目录创建、文件搜索等
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏、DSWY_API 与依赖引入）
// path.hpp 为纯头文件实现（全部 inline，无对应 .cpp），不标注 DSWY_API。
// ==============================================================================

#include <iostream>
#include <filesystem>
#include <string>
#include <vector>
#include <algorithm>
#include <regex>
#include <cerrno>
#include <utility>

#include "../message/print.hpp"
#include "../config.hpp"
#include "dswy/result.hpp"

#ifdef _WIN32
#include <windows.h>
#elif __APPLE__
#include <mach-o/dyld.h>
#include <climits>
#else
#include <unistd.h>
#include <climits>
#endif

// ==============================================================================
// 变量别名向后兼容区（MYLIB_API / MYLIB_EXPORTS 等旧名由 config.hpp 回写；
// mylib::result 旧名由 dswy/result.hpp 别名区提供，模块正文仅用 dswy::result）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 规范类型）
// ==============================================================================

namespace file {

    namespace sf = std::filesystem;

    enum class mkdir_error {
        success,
        path_exists,
        permission_denied,
        invalid_path,
        system_error
    };

    struct dir_entry {
        sf::path path;
        std::string name;
        bool is_directory;
        uintmax_t size;
        std::filesystem::file_time_type last_write_time;
    };

    enum class where_error {
        success,
        not_found,
        permission_denied,
        invalid_path,
        system_error
    };

    // 供 dswy::result 的 error_string() 通过 ADL 调用
    inline std::string error_message(mkdir_error error) {
        switch (error) {
            case mkdir_error::success: return "success";
            case mkdir_error::path_exists: return "path already exists";
            case mkdir_error::permission_denied: return "permission denied";
            case mkdir_error::invalid_path: return "invalid path";
            case mkdir_error::system_error: return "system error";
            default: return "unknown error";
        }
    }

    inline std::string error_message(where_error error) {
        switch (error) {
            case where_error::success: return "success";
            case where_error::not_found: return "not found";
            case where_error::permission_denied: return "permission denied";
            case where_error::invalid_path: return "invalid path";
            case where_error::system_error: return "system error";
            default: return "unknown error";
        }
    }

    // 保留供旧代码兼容，建议改用 result.error_string()
    inline std::string mkdir_error_to_string(mkdir_error error) {
        return error_message(error);
    }

    // 保留供旧代码兼容，建议改用 result.error_string()
    inline std::string where_error_to_string(where_error error) {
        return error_message(error);
    }

    inline sf::path get_current_path() { return sf::current_path(); }

    inline sf::path get_executable_path() {
#ifdef _WIN32
        wchar_t buffer[MAX_PATH];
        GetModuleFileNameW(nullptr, buffer, MAX_PATH);
        return sf::path(buffer);
#elif __APPLE__
        char buffer[PATH_MAX];
        uint32_t size = sizeof(buffer);
        if (_NSGetExecutablePath(buffer, &size) == 0) {
            return sf::path(buffer);
        }
        return sf::path();
#else
        char buffer[PATH_MAX];
        ssize_t len = readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
        if (len != -1) {
            buffer[len] = '\0';
            return sf::path(buffer);
        }
        return sf::path();
#endif
    }

    inline dswy::result<void, mkdir_error> mkdir(const sf::path& path, bool create_parents = false) {
        if (path.empty()) {
            print(MES::_err, "<FILE> mkdir: path is empty");
            return dswy::result<void, mkdir_error>::failure(mkdir_error::invalid_path);
        }

        try {
            if (sf::exists(path)) {
                if (sf::is_directory(path)) {
                    return dswy::result<void, mkdir_error>::failure(mkdir_error::path_exists);
                } else {
                    print(MES::_err, "<FILE> mkdir: path exists but is not a directory: " + path.string());
                    return dswy::result<void, mkdir_error>::failure(mkdir_error::path_exists);
                }
            }

            if (create_parents) {
                sf::create_directories(path);
            } else {
                sf::create_directory(path);
            }

            return dswy::result<void, mkdir_error>::success();
        } catch (const sf::filesystem_error& e) {
#ifdef _WIN32
            if (e.code().value() == ERROR_ACCESS_DENIED || e.code().value() == 5) {
#else
            if (e.code().value() == EACCES) {
#endif
                print(MES::_err, "<FILE> mkdir: permission denied: " + path.string());
                return dswy::result<void, mkdir_error>::failure(mkdir_error::permission_denied);
            }
            print(MES::_err, "<FILE> mkdir: system error: " + std::string(e.what()));
            return dswy::result<void, mkdir_error>::failure(mkdir_error::system_error);
        } catch (const std::exception& e) {
            print(MES::_err, "<FILE> mkdir: system error: " + std::string(e.what()));
            return dswy::result<void, mkdir_error>::failure(mkdir_error::system_error);
        }
    }

    inline std::vector<dir_entry> dir(const sf::path& dir_path, bool recursive = false) {
        std::vector<dir_entry> entries;

        try {
            if (!sf::exists(dir_path)) {
                print(MES::_err, "<FILE> dir: path does not exist: " + dir_path.string());
                return entries;
            }

            if (!sf::is_directory(dir_path)) {
                print(MES::_err, "<FILE> dir: path is not a directory: " + dir_path.string());
                return entries;
            }

            if (recursive) {
                for (const auto& entry : sf::recursive_directory_iterator(dir_path)) {
                    dir_entry e;
                    e.path = entry.path();
                    e.name = entry.path().filename().string();
                    e.is_directory = entry.is_directory();
                    e.size = entry.is_regular_file() ? entry.file_size() : 0;
                    e.last_write_time = entry.last_write_time();
                    entries.push_back(e);
                }
            } else {
                for (const auto& entry : sf::directory_iterator(dir_path)) {
                    dir_entry e;
                    e.path = entry.path();
                    e.name = entry.path().filename().string();
                    e.is_directory = entry.is_directory();
                    e.size = entry.is_regular_file() ? entry.file_size() : 0;
                    e.last_write_time = entry.last_write_time();
                    entries.push_back(e);
                }
            }
        } catch (const sf::filesystem_error& e) {
#ifdef _WIN32
            if (e.code().value() == ERROR_ACCESS_DENIED || e.code().value() == 5) {
#else
            if (e.code().value() == EACCES) {
#endif
                print(MES::_err, "<FILE> dir: permission denied: " + dir_path.string());
            } else {
                print(MES::_err, "<FILE> dir: system error: " + std::string(e.what()));
            }
        } catch (const std::exception& e) {
            print(MES::_err, "<FILE> dir: system error: " + std::string(e.what()));
        }

        return entries;
    }

    struct where_options {
        std::string name_pattern;
        std::vector<std::string> extensions;
        uintmax_t min_size = 0;
        uintmax_t max_size = UINTMAX_MAX;
        bool recursive = true;
        bool case_sensitive = true;

        where_options() = default;
        explicit where_options(const std::string& name) : name_pattern(name) {}
        where_options(const std::string& pattern, const std::vector<std::string>& exts, uintmax_t min, uintmax_t max, bool rec, bool case_sens)
            : name_pattern(pattern), extensions(exts), min_size(min), max_size(max), recursive(rec), case_sensitive(case_sens) {}

        static where_options make(const std::string& pattern, const std::vector<std::string>& exts, uintmax_t min, uintmax_t max, bool rec, bool case_sens) {
            where_options opts;
            opts.name_pattern = pattern;
            opts.extensions = exts;
            opts.min_size = min;
            opts.max_size = max;
            opts.recursive = rec;
            opts.case_sensitive = case_sens;
            return opts;
        }
    };

    inline dswy::result<std::vector<sf::path>, where_error> where(
        const std::string& name_pattern,
        const sf::path& search_path,
        const where_options& options) {
        std::vector<sf::path> results;

        if (search_path.empty()) {
            print(MES::_err, "<FILE> where: search path is empty");
            return dswy::result<std::vector<sf::path>, where_error>::failure(where_error::invalid_path);
        }

        try {
            if (!sf::exists(search_path)) {
                print(MES::_err, "<FILE> where: search path does not exist: " + search_path.string());
                return dswy::result<std::vector<sf::path>, where_error>::failure(where_error::not_found);
            }

            if (!sf::is_directory(search_path)) {
                print(MES::_err, "<FILE> where: search path is not a directory: " + search_path.string());
                return dswy::result<std::vector<sf::path>, where_error>::failure(where_error::invalid_path);
            }

            std::vector<sf::path> paths;
            if (options.recursive) {
                for (const auto& entry : sf::recursive_directory_iterator(search_path)) {
                    if (!entry.is_regular_file()) {
                        continue;
                    }
                    paths.push_back(entry.path());
                }
            } else {
                for (const auto& entry : sf::directory_iterator(search_path)) {
                    if (!entry.is_regular_file()) {
                        continue;
                    }
                    paths.push_back(entry.path());
                }
            }

            for (const auto& entry : paths) {

                std::string filename = entry.filename().string();

                bool name_matches;
                if (options.case_sensitive) {
                    name_matches = (filename == name_pattern);
                } else {
                    std::string lower_filename = filename;
                    std::string lower_pattern = name_pattern;
                    std::transform(lower_filename.begin(), lower_filename.end(), lower_filename.begin(), ::tolower);
                    std::transform(lower_pattern.begin(), lower_pattern.end(), lower_pattern.begin(), ::tolower);
                    name_matches = (lower_filename == lower_pattern);
                }

                if (!name_matches && !options.name_pattern.empty()) {
                    std::string regex_pattern;
                    for (char c : options.name_pattern) {
                        switch (c) {
                            case '.': regex_pattern += "\\."; break;
                            case '*': regex_pattern += ".*"; break;
                            case '?': regex_pattern += "."; break;
                            default: regex_pattern += c; break;
                        }
                    }
                    regex_pattern = "^" + regex_pattern + "$";

                    try {
                        std::regex pattern(regex_pattern, options.case_sensitive ? std::regex::ECMAScript : std::regex::ECMAScript | std::regex::icase);
                        name_matches = std::regex_match(filename, pattern);
                    } catch (const std::regex_error&) {
                        name_matches = false;
                    }
                }

                if (!name_matches && !options.extensions.empty()) {
                    std::string ext = entry.extension().string();
                    if (!ext.empty() && ext[0] == '.') {
                        ext = ext.substr(1);
                    }
                    name_matches = std::any_of(options.extensions.begin(), options.extensions.end(),
                        [&ext, &options](const std::string& e) {
                            if (options.case_sensitive) {
                                return e == ext;
                            } else {
                                std::string lower_ext = ext;
                                std::string lower_e = e;
                                std::transform(lower_ext.begin(), lower_ext.end(), lower_ext.begin(), ::tolower);
                                std::transform(lower_e.begin(), lower_e.end(), lower_e.begin(), ::tolower);
                                return lower_e == lower_ext;
                            }
                        });
                }

                if (name_matches) {
                    try {
                        uintmax_t file_size = sf::file_size(entry);
                        if (file_size >= options.min_size && file_size <= options.max_size) {
                            results.push_back(entry);
                        }
                    } catch (const sf::filesystem_error&) {
                        results.push_back(entry);
                    }
                }
            }

            return dswy::result<std::vector<sf::path>, where_error>::success(std::move(results));
        } catch (const sf::filesystem_error& e) {
#ifdef _WIN32
            if (e.code().value() == ERROR_ACCESS_DENIED || e.code().value() == 5) {
#else
            if (e.code().value() == EACCES) {
#endif
                print(MES::_err, "<FILE> where: permission denied: " + search_path.string());
                return dswy::result<std::vector<sf::path>, where_error>::failure(where_error::permission_denied);
            }
            print(MES::_err, "<FILE> where: system error: " + std::string(e.what()));
            return dswy::result<std::vector<sf::path>, where_error>::failure(where_error::system_error);
        } catch (const std::exception& e) {
            print(MES::_err, "<FILE> where: system error: " + std::string(e.what()));
            return dswy::result<std::vector<sf::path>, where_error>::failure(where_error::system_error);
        }
    }

}
