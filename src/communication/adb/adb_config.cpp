/**
 * @file adb_config.cpp
 * @brief adb 路径解析与序列号校验实现
 */

#include "communication/adb/adb_config.hpp"
#include "message/print.hpp"

#include <cstdlib>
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
#else
/// POSIX 下 adb 可执行文件名
constexpr const char* k_adb_exe_name = "adb";
#endif

/// UTF-8 字符串 → 文件系统路径（Windows 显式 UTF-8 解码）
std::filesystem::path path_from_utf8(const std::string& utf8) {
#ifdef _WIN32
    if (utf8.empty()) {
        return {};
    }
    const int len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.c_str(),
                                        static_cast<int>(utf8.size()), nullptr, 0);
    if (len <= 0) {
        // 非法 UTF-8：退回窄字符解释（按系统 ANSI 代码页）
        return std::filesystem::path(utf8);
    }
    std::wstring wide(static_cast<std::size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), wide.data(), len);
    return std::filesystem::path(wide);
#else
    return std::filesystem::path(utf8);
#endif
}

/// 文件系统路径 → UTF-8 字符串
std::string path_to_utf8(const std::filesystem::path& path) {
#ifdef _WIN32
    const std::wstring wide = path.wstring();
    if (wide.empty()) {
        return {};
    }
    const int len = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()),
                                        nullptr, 0, nullptr, nullptr);
    if (len <= 0) {
        return std::string();
    }
    std::string utf8(static_cast<std::size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), utf8.data(), len,
                        nullptr, nullptr);
    return utf8;
#else
    return path.string();
#endif
}

#ifdef _WIN32
/// 宽字符 → UTF-8
std::string wide_to_utf8(const std::wstring& wide) {
    if (wide.empty()) {
        return {};
    }
    const int len = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()),
                                        nullptr, 0, nullptr, nullptr);
    if (len <= 0) {
        return {};
    }
    std::string utf8(static_cast<std::size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), utf8.data(), len,
                        nullptr, nullptr);
    return utf8;
}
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
    std::size_t start = 0;
    while (start <= path_text.size()) {
        std::size_t end = path_text.find(L';', start);
        if (end == std::wstring::npos) {
            end = path_text.size();
        }
        std::wstring segment = path_text.substr(start, end - start);
        // PATH 中常见带引号的目录项
        if (segment.size() >= 2 && segment.front() == L'"' && segment.back() == L'"') {
            segment = segment.substr(1, segment.size() - 2);
        }
        if (!segment.empty()) {
            entries.emplace_back(segment);
        }
        if (end == path_text.size()) {
            break;
        }
        start = end + 1;
    }
#else
    const char* raw = std::getenv("PATH");
    if (raw == nullptr) {
        return entries;
    }
    const std::string path_text(raw);
    std::size_t start = 0;
    while (start <= path_text.size()) {
        std::size_t end = path_text.find(':', start);
        if (end == std::string::npos) {
            end = path_text.size();
        }
        std::string segment = path_text.substr(start, end - start);
        if (!segment.empty()) {
            entries.emplace_back(segment);
        }
        if (end == path_text.size()) {
            break;
        }
        start = end + 1;
    }
#endif
    return entries;
}

/// 读取 MYLIB_ADB_PATH（UTF-8）；未设置返回空串
std::string read_adb_path_env() {
#ifdef _WIN32
    const wchar_t* raw = _wgetenv(L"MYLIB_ADB_PATH");
    return raw == nullptr ? std::string() : wide_to_utf8(raw);
#else
    const char* raw = std::getenv(k_adb_path_env_var);
    return raw == nullptr ? std::string() : std::string(raw);
#endif
}

} // namespace

adb_result<void> validate_adb_executable(const std::string& path) {
    if (path.empty()) {
        return adb_result<void>::failure(adb_error::adb_path_invalid, "adb 路径为空");
    }
    const std::filesystem::path fs_path = path_from_utf8(path);
    if (!is_regular_file_path(fs_path)) {
        return adb_result<void>::failure(adb_error::adb_path_invalid,
                                         "adb 路径不存在或不是普通文件: " + path);
    }
    return adb_result<void>::success();
}

adb_result<std::string> resolve_adb_path(const std::string& explicit_path) {
    // 1) 显式路径优先；非法即失败，不回退
    if (!explicit_path.empty()) {
        const std::filesystem::path fs_path = path_from_utf8(explicit_path);
        if (!is_regular_file_path(fs_path)) {
            return adb_result<std::string>::failure(
                adb_error::adb_path_invalid, "显式 adb 路径无效: " + explicit_path);
        }
        const std::string resolved = path_to_utf8(fs_path);
        print(MES::_log, "<adb> 使用显式 adb 路径: " + resolved);
        return adb_result<std::string>::success(resolved);
    }

    // 2) 环境变量 MYLIB_ADB_PATH
    const std::string env_path = read_adb_path_env();
    if (!env_path.empty()) {
        const std::filesystem::path fs_path = path_from_utf8(env_path);
        if (!is_regular_file_path(fs_path)) {
            return adb_result<std::string>::failure(
                adb_error::adb_path_invalid,
                "环境变量 MYLIB_ADB_PATH 指向的路径无效: " + env_path);
        }
        const std::string resolved = path_to_utf8(fs_path);
        print(MES::_log, "<adb> 使用环境变量 MYLIB_ADB_PATH: " + resolved);
        return adb_result<std::string>::success(resolved);
    }

    // 3) PATH 搜索
    for (const auto& dir : search_path_entries()) {
        const std::filesystem::path candidate = dir / k_adb_exe_name;
        if (is_regular_file_path(candidate)) {
            const std::string resolved = path_to_utf8(candidate);
            print(MES::_log, "<adb> 在 PATH 中找到 adb: " + resolved);
            return adb_result<std::string>::success(resolved);
        }
    }

    return adb_result<std::string>::failure(
        adb_error::adb_not_found,
        "未找到 adb 可执行文件（显式路径/MYLIB_ADB_PATH/PATH 均未命中）");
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
