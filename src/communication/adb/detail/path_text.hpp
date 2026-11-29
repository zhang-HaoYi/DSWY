/**
 * @file path_text.hpp
 * @brief adb 子模块内部「UTF-8 文本 ↔ std::filesystem::path」唯一转换入口
 * @details 根因（T10）：`std::filesystem::path(窄串)` 的窄→宽转换跟随 C locale。
 *          进程内一旦有人调用 `setlocale(LC_ALL, "zh_CN.UTF-8")`（message/console.cpp
 *          在首条 MES 日志时就会调），非 ASCII 且非 UTF-8 的路径（例如从 argv /
 *          GetCommandLineA 得到的 GBK 字节）会在窄串→宽串时抛 filesystem_error，
 *          调用点没有 try/catch → std::terminate（0xC0000409，无输出）。
 *
 *          因此 adb 子模块内所有 path 构造都必须经过本入口：
 *          1. 先按 UTF-8 严格解码（MB_ERR_INVALID_CHARS）；
 *          2. 失败则按 CP_ACP 显式解码（等价 CRT 在 C locale 下的 ANSI 语义，与 locale 无关）；
 *          3. 两者都失败返回空 path，由调用方按「无效路径」返回 adb_path_invalid；
 *          4. 全程 try/catch，绝不把 std::exception / filesystem_error 抛给调用方。
 *
 *          约束：本目录（src/communication/adb/**）内禁止再出现
 *          `std::filesystem::path(字符串)` / `fs::path(字符串)` 这种窄串直接构造，
 *          统一走 from_utf8()；路径 → 文本统一走 to_utf8()（禁止裸 `.string()`）。
 */

#pragma once

#include <filesystem>
#include <string>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

namespace comm::adb::detail::path_text {

#ifdef _WIN32
/// 多字节 → 宽字符（显式代码页；失败返回 false，不抛异常）
inline bool wide_from_multibyte(const std::string& text, UINT code_page, DWORD flags,
                                std::wstring& out) {
    if (text.empty()) {
        out.clear();
        return true;
    }
    const int len = ::MultiByteToWideChar(code_page, flags, text.c_str(),
                                          static_cast<int>(text.size()), nullptr, 0);
    if (len <= 0) {
        return false;
    }
    out.assign(static_cast<std::size_t>(len), L'\0');
    const int written = ::MultiByteToWideChar(code_page, flags, text.c_str(),
                                              static_cast<int>(text.size()), out.data(), len);
    if (written <= 0) {
        out.clear();
        return false;
    }
    out.resize(static_cast<std::size_t>(written));
    return true;
}

/// 宽字符 → UTF-8（失败返回空串）
inline std::string utf8_from_wide(const std::wstring& wide) {
    if (wide.empty()) {
        return {};
    }
    const int len = ::WideCharToMultiByte(CP_UTF8, 0, wide.c_str(),
                                          static_cast<int>(wide.size()), nullptr, 0, nullptr,
                                          nullptr);
    if (len <= 0) {
        return {};
    }
    std::string utf8(static_cast<std::size_t>(len), '\0');
    const int written = ::WideCharToMultiByte(CP_UTF8, 0, wide.c_str(),
                                              static_cast<int>(wide.size()), utf8.data(), len,
                                              nullptr, nullptr);
    if (written <= 0) {
        return {};
    }
    utf8.resize(static_cast<std::size_t>(written));
    return utf8;
}
#endif

/**
 * @brief UTF-8 文本 → 文件系统路径（永不抛异常；无法解码返回空 path）
 * @param utf8 UTF-8 文本；非法 UTF-8 时按 CP_ACP（系统 ANSI 代码页）显式解码
 */
inline std::filesystem::path from_utf8(const std::string& utf8) {
    if (utf8.empty()) {
        return {};
    }
    try {
#ifdef _WIN32
        std::wstring wide;
        // 1) 严格 UTF-8
        if (wide_from_multibyte(utf8, CP_UTF8, MB_ERR_INVALID_CHARS, wide)) {
            return std::filesystem::path(wide);
        }
        // 2) 非法 UTF-8：按 CP_ACP 显式解码（不让 CRT 按当前 locale 猜编码）
        if (wide_from_multibyte(utf8, CP_ACP, 0, wide)) {
            return std::filesystem::path(wide);
        }
        // 3) 两条都失败：无效路径
        return {};
#else
        return std::filesystem::path(utf8);
#endif
    } catch (const std::exception&) {
        return {};
    }
}

/// 文件系统路径 → UTF-8 文本（永不抛异常；失败返回空串）
inline std::string to_utf8(const std::filesystem::path& path) {
    if (path.empty()) {
        return {};
    }
    try {
#ifdef _WIN32
        return utf8_from_wide(path.wstring());
#else
        return path.string();
#endif
    } catch (const std::exception&) {
        return {};
    }
}

#ifdef _WIN32
/// 宽字符 → UTF-8 文本（永不抛异常；失败返回空串）
inline std::string to_utf8(const std::wstring& wide) {
    try {
        return utf8_from_wide(wide);
    } catch (const std::exception&) {
        return {};
    }
}
#endif

} // namespace comm::adb::detail::path_text
