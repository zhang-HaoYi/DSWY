/**
 * @file adb_config.cpp
 * @brief adb 路径解析与序列号校验实现
 * @details 路径编码纪律（T10）：所有文本 → path 的构造统一走 detail/path_text.hpp 的
 *          from_utf8()（严格 UTF-8 → CP_ACP 显式解码 → 空 path），禁止窄串直接构造
 *          std::filesystem::path（其窄→宽转换跟随 C locale，UTF-8 locale 下会抛
 *          filesystem_error → std::terminate）。解析入口全部 try/catch，绝不向调用方抛出。
 */

#include "communication/adb/adb_config.hpp"
#include "detail/path_text.hpp"
#include "message/print.hpp"
#include "debug/env.hpp"

#include <cstdlib>
#include <exception>
#include <filesystem>
#include <regex>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

namespace comm::adb {
namespace {

#ifdef _WIN32
/// Windows 下 adb 可执行文件名
constexpr const wchar_t* k_adb_exe_name = L"adb.exe";
/// Windows 下 PATH 分隔符
constexpr wchar_t k_path_separator = L';';
#else
/// POSIX 下 adb 可执行文件名
constexpr const char* k_adb_exe_name = "adb";
/// POSIX 下 PATH 分隔符
constexpr char k_path_separator = ':';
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
        const std::size_t end = path_text.find(k_path_separator, start);
        const std::size_t stop = end == std::string::npos ? path_text.size() : end;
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
        if (end == std::string::npos) {
            break;
        }
        start = stop + 1;
    }
    return entries;
}

/// 读取 DSWY_ADB_PATH（UTF-8），未设置或空值时回退 MYLIB_ADB_PATH 旧键；未设置返回空串
std::string read_adb_path_env() {
#ifdef _WIN32
    const wchar_t* raw = _wgetenv(L"DSWY_ADB_PATH");
    if (raw == nullptr || raw[0] == L'\0') {
        raw = _wgetenv(L"MYLIB_ADB_PATH");
    }
    return raw == nullptr ? std::string() : detail::path_text::to_utf8(std::wstring(raw));
#else
    std::string value;
    return mylib::debug::env_on(k_adb_path_env_var, value) ? value : std::string();
#endif
}

/// 解析失败（编码非法/无法解码）时的统一错误构造
adb_result<void> invalid_path_failure(const std::string& what, const std::string& text) {
    return adb_result<void>::failure(adb_error::adb_path_invalid, what + ": " + text);
}

} // namespace

adb_result<void> validate_adb_executable(const std::string& path) {
    if (path.empty()) {
        return adb_result<void>::failure(adb_error::adb_path_invalid, "adb 路径为空");
    }
    try {
        const std::filesystem::path fs_path = detail::path_text::from_utf8(path);
        if (fs_path.empty()) {
            return invalid_path_failure("adb 路径编码非法（UTF-8/ANSI 均无法解码）", path);
        }
        if (!is_regular_file_path(fs_path)) {
            return invalid_path_failure("adb 路径不存在或不是普通文件", path);
        }
    } catch (const std::filesystem::filesystem_error& e) {
        return invalid_path_failure("adb 路径解析失败（文件系统异常: " + std::string(e.what()) +
                                        "）",
                                    path);
    } catch (const std::exception& e) {
        return invalid_path_failure("adb 路径解析失败（" + std::string(e.what()) + "）", path);
    } catch (...) {
        return invalid_path_failure("adb 路径解析失败（未知异常）", path);
    }
    return adb_result<void>::success();
}

adb_result<std::string> resolve_adb_path(const std::string& explicit_path) {
    try {
        // 1) 显式路径优先；非法即失败，不回退
        if (!explicit_path.empty()) {
            const std::filesystem::path fs_path = detail::path_text::from_utf8(explicit_path);
            if (fs_path.empty()) {
                return adb_result<std::string>::failure(
                    adb_error::adb_path_invalid,
                    "显式 adb 路径编码非法（UTF-8/ANSI 均无法解码）: " + explicit_path);
            }
            if (!is_regular_file_path(fs_path)) {
                return adb_result<std::string>::failure(
                    adb_error::adb_path_invalid, "显式 adb 路径无效: " + explicit_path);
            }
            const std::string resolved = detail::path_text::to_utf8(fs_path);
            if (resolved.empty()) {
                return adb_result<std::string>::failure(
                    adb_error::adb_path_invalid,
                    "显式 adb 路径无法转换为 UTF-8: " + explicit_path);
            }
            print(MES::_log, "<adb> 使用显式 adb 路径: " + resolved);
            return adb_result<std::string>::success(resolved);
        }

        // 2) 环境变量 DSWY_ADB_PATH
        const std::string env_path = read_adb_path_env();
        if (!env_path.empty()) {
            const std::filesystem::path fs_path = detail::path_text::from_utf8(env_path);
            if (fs_path.empty()) {
                return adb_result<std::string>::failure(
                    adb_error::adb_path_invalid,
                    "环境变量 DSWY_ADB_PATH 指向的路径编码非法: " + env_path);
            }
            if (!is_regular_file_path(fs_path)) {
                return adb_result<std::string>::failure(
                    adb_error::adb_path_invalid,
                    "环境变量 DSWY_ADB_PATH 指向的路径无效: " + env_path);
            }
            const std::string resolved = detail::path_text::to_utf8(fs_path);
            if (resolved.empty()) {
                return adb_result<std::string>::failure(
                    adb_error::adb_path_invalid,
                    "环境变量 DSWY_ADB_PATH 路径无法转换为 UTF-8: " + env_path);
            }
            print(MES::_log, "<adb> 使用环境变量 DSWY_ADB_PATH: " + resolved);
            return adb_result<std::string>::success(resolved);
        }

        // 3) PATH 搜索（PATH 在 Windows 下以宽字符读取，不经过窄串转换）
        for (const auto& dir : search_path_entries()) {
            const std::filesystem::path candidate = dir / k_adb_exe_name;
            if (is_regular_file_path(candidate)) {
                const std::string resolved = detail::path_text::to_utf8(candidate);
                if (resolved.empty()) {
                    continue;
                }
                print(MES::_log, "<adb> 在 PATH 中找到 adb: " + resolved);
                return adb_result<std::string>::success(resolved);
            }
        }
    } catch (const std::filesystem::filesystem_error& e) {
        return adb_result<std::string>::failure(
            adb_error::adb_path_invalid,
            "adb 路径解析失败（文件系统异常）: " + std::string(e.what()));
    } catch (const std::exception& e) {
        return adb_result<std::string>::failure(
            adb_error::internal_error, "adb 路径解析失败: " + std::string(e.what()));
    } catch (...) {
        return adb_result<std::string>::failure(adb_error::internal_error,
                                                "adb 路径解析失败（未知异常）");
    }

    return adb_result<std::string>::failure(
        adb_error::adb_not_found,
        "未找到 adb 可执行文件（显式路径/DSWY_ADB_PATH/PATH 均未命中）");
}

adb_result<void> validate_serial(const std::string& serial) {
    if (serial.empty()) {
        return adb_result<void>::failure(adb_error::serial_invalid, "设备序列号为空");
    }
    if (serial.size() > 64) {
        return adb_result<void>::failure(adb_error::serial_invalid,
                                         "设备序列号过长（上限 64 字节）");
    }
    // 先拒空白/控制字符，再做白名单正则（避免 $ 对行终止符的宽松语义）
    for (char ch : serial) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c < 0x21 || c == 0x7f) {
            return adb_result<void>::failure(adb_error::serial_invalid,
                                             "设备序列号含空白或控制字符");
        }
    }
    static const std::regex k_serial_pattern(R"(^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$)");
    if (!std::regex_match(serial, k_serial_pattern)) {
        return adb_result<void>::failure(adb_error::serial_invalid,
                                         "设备序列号未通过白名单校验: " + serial);
    }
    return adb_result<void>::success();
}

} // namespace comm::adb
