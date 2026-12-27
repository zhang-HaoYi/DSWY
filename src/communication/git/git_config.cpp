/**
 * @file git_config.cpp
 * @brief git 路径解析与校验实现
 * @details 路径编码纪律：所有文本 → path 的构造统一走 detail/path_text.hpp 的
 *          from_utf8()（严格 UTF-8 → CP_ACP 显式解码 → 空 path），禁止窄串直接构造
 *          std::filesystem::path。解析入口全部 try/catch，绝不向调用方抛出。
 */

#include "communication/git/git_config.hpp"
#include "communication/git/detail/path_text.hpp"
#include "message/print.hpp"
#include "debug/env.hpp"

#include <cstdlib>
#include <exception>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

namespace comm::git {
namespace {

/// 环境变量名（git 路径覆盖）
constexpr const char* kGitPathEnvVar = "DSWY_GIT_PATH";

#ifdef _WIN32
/// Windows 下 git 可执行文件名
constexpr const wchar_t* kGitExeName = L"git.exe";
/// Windows 下 PATH 分隔符
constexpr wchar_t kPathSeparator = L';';
#else
/// POSIX 下 git 可执行文件名
constexpr const char* kGitExeName = "git";
/// POSIX 下 PATH 分隔符
constexpr char kPathSeparator = ':';
#endif

/// 是否普通文件（本地文件名避免与 std::filesystem::is_regular_file 在 ADL 下二义）
bool is_regular_file_path(const std::filesystem::path& path) {
    if (path.empty()) {
        return false;
    }
    std::error_code ec;
    const bool ok = std::filesystem::is_regular_file(path, ec);
    return ok && !ec;
}

/// 枚举 PATH 搜索目录
std::vector<std::filesystem::path> search_path_entries() {
    std::vector<std::filesystem::path> entries;
#ifdef _WIN32
    const wchar_t* raw = _wgetenv(L"PATH");
    if (raw == nullptr) {
        return entries;
    }
    const std::wstring path_text(raw);
#else
    const char* raw = std::getenv("PATH");
    if (raw == nullptr) {
        return entries;
    }
    const std::string path_text(raw);
#endif
    std::size_t start = 0;
    while (start <= path_text.size()) {
        const std::size_t end = path_text.find(kPathSeparator, start);
        const std::size_t stop = end == std::wstring::npos ? path_text.size() : end;
#ifdef _WIN32
        std::wstring segment = path_text.substr(start, stop - start);
        // PATH 中常见带引号的目录项
        if (segment.size() >= 2 && segment.front() == L'"' && segment.back() == L'"') {
            segment = segment.substr(1, segment.size() - 2);
        }
        if (!segment.empty()) {
            entries.emplace_back(segment);
        }
#else
        const std::string segment = path_text.substr(start, stop - start);
        if (!segment.empty()) {
            entries.emplace_back(segment);
        }
#endif
        if (end == path_text.npos) {
            break;
        }
        start = stop + 1;
    }
    return entries;
}

/// 读取 DSWY_GIT_PATH（UTF-8），未设置或空值时回退 MYLIB_GIT_PATH 旧键；未设置返回空串
std::string read_git_path_env() {
#ifdef _WIN32
    const wchar_t* raw = _wgetenv(L"DSWY_GIT_PATH");
    if (raw == nullptr || raw[0] == L'\0') {
        raw = _wgetenv(L"MYLIB_GIT_PATH");
    }
    return raw == nullptr ? std::string() : detail::path_text::to_utf8(std::wstring(raw));
#else
    std::string value;
    return mylib::debug::env_on(kGitPathEnvVar, value) ? value : std::string();
#endif
}

/// 解析失败（编码非法/无法解码）时的统一错误构造
GitResult<void> invalid_path_failure(const std::string& what, const std::string& text) {
    return GitResult<void>::failure(GitError::git_path_invalid, what + ": " + text);
}

} // namespace

GitResult<void> validate_git_executable(const std::string& path) {
    if (path.empty()) {
        return GitResult<void>::failure(GitError::git_path_invalid, "git 路径为空");
    }
    try {
        const std::filesystem::path fs_path = detail::path_text::from_utf8(path);
        if (fs_path.empty()) {
            return invalid_path_failure("git 路径编码非法（UTF-8/ANSI 均无法解码）", path);
        }
        if (!is_regular_file_path(fs_path)) {
            return invalid_path_failure("git 路径不存在或不是普通文件", path);
        }
    } catch (const std::filesystem::filesystem_error& e) {
        return invalid_path_failure("git 路径解析失败（文件系统异常: " + std::string(e.what()) +
                                        "）",
                                    path);
    } catch (const std::exception& e) {
        return invalid_path_failure("git 路径解析失败（" + std::string(e.what()) + "）", path);
    } catch (...) {
        return invalid_path_failure("git 路径解析失败（未知异常）", path);
    }
    return GitResult<void>::success();
}

GitResult<std::string> resolve_git_path(const std::string& explicit_path) {
    try {
        // 1) 显式路径优先；非法即失败，不回退
        if (!explicit_path.empty()) {
            auto validated = validate_git_executable(explicit_path);
            if (!validated.ok()) {
                return GitResult<std::string>::failure(validated.error(), validated.message());
            }
            const std::filesystem::path fs_path = detail::path_text::from_utf8(explicit_path);
            const std::string resolved = detail::path_text::to_utf8(fs_path);
            if (resolved.empty()) {
                return GitResult<std::string>::failure(
                    GitError::git_path_invalid,
                    "显式 git 路径无法转换为 UTF-8: " + explicit_path);
            }
            print(MES::_log, "<git> 使用显式 git 路径: " + resolved);
            return GitResult<std::string>::success(resolved);
        }

        // 2) 环境变量 DSWY_GIT_PATH
        const std::string env_path = read_git_path_env();
        if (!env_path.empty()) {
            auto validated = validate_git_executable(env_path);
            if (!validated.ok()) {
                return GitResult<std::string>::failure(validated.error(),
                                                        "环境变量 DSWY_GIT_PATH: " +
                                                            validated.message());
            }
            const std::filesystem::path fs_path = detail::path_text::from_utf8(env_path);
            const std::string resolved = detail::path_text::to_utf8(fs_path);
            if (resolved.empty()) {
                return GitResult<std::string>::failure(
                    GitError::git_path_invalid,
                    "环境变量 DSWY_GIT_PATH 路径无法转换为 UTF-8: " + env_path);
            }
            print(MES::_log, "<git> 使用环境变量 DSWY_GIT_PATH: " + resolved);
            return GitResult<std::string>::success(resolved);
        }

        // 3) PATH 搜索（Windows 下以宽字符读取，不经过窄串转换）
        for (const auto& dir : search_path_entries()) {
            const std::filesystem::path candidate = dir / kGitExeName;
            if (is_regular_file_path(candidate)) {
                const std::string resolved = detail::path_text::to_utf8(candidate);
                if (resolved.empty()) {
                    continue;
                }
                print(MES::_log, "<git> 在 PATH 中找到 git: " + resolved);
                return GitResult<std::string>::success(resolved);
            }
        }
    } catch (const std::filesystem::filesystem_error& e) {
        return GitResult<std::string>::failure(
            GitError::git_path_invalid,
            "git 路径解析失败（文件系统异常）: " + std::string(e.what()));
    } catch (const std::exception& e) {
        return GitResult<std::string>::failure(GitError::internal_error,
                                                "git 路径解析失败: " + std::string(e.what()));
    } catch (...) {
        return GitResult<std::string>::failure(GitError::internal_error,
                                                "git 路径解析失败（未知异常）");
    }

    return GitResult<std::string>::failure(
        GitError::git_not_found,
        "未找到 git 可执行文件（显式路径/DSWY_GIT_PATH/PATH 均未命中）");
}

} // namespace comm::git
